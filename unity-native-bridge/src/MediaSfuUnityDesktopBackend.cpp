#include "MediaSfuUnityOperationBackend.h"

#include "Consumer.hpp"
#include "Device.hpp"
#include "PeerConnection.hpp"
#include "Producer.hpp"
#include "Transport.hpp"

#include <json.hpp>

#include "api/audio_codecs/builtin_audio_decoder_factory.h"
#include "api/audio_codecs/builtin_audio_encoder_factory.h"
#include "api/audio_options.h"
#include "api/create_peerconnection_factory.h"
#include "api/media_stream_interface.h"
#include "api/scoped_refptr.h"
#include "api/task_queue/default_task_queue_factory.h"
#include "api/video/i420_buffer.h"
#include "api/video/video_frame.h"
#include "api/video/video_source_interface.h"
#include "common_video/libyuv/include/webrtc_libyuv.h"
#include "media/base/adapted_video_track_source.h"
#include "media/engine/internal_decoder_factory.h"
#include "media/engine/internal_encoder_factory.h"
#include "media/engine/multiplex_codec_factory.h"
#include "modules/audio_device/include/audio_device.h"
#include "modules/video_capture/video_capture_factory.h"
#include "pc/test/fake_audio_capture_module.h"
#include "pc/video_track_source.h"
#include "rtc_base/location.h"
#include "rtc_base/ref_counted_object.h"
#include "rtc_base/thread.h"
#include "rtc_base/time_utils.h"
#include "test/vcm_capturer.h"

#if defined(MEDIASFU_UNITY_MF_H264)
// H264 through Windows Media Foundation; libwebrtc is built without its
// FFmpeg H264 decoder and without OpenH264.
#include "MediaSfuUnityMfH264Decoder.h"
#include "MediaSfuUnityMfCommon.h"
#include "MediaSfuUnityMfH264Encoder.h"
#endif

#define MSC_CLASS "MediaSfuUnityDesktopBackend"
#include "Logger.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
using json = nlohmann::json;
using namespace std::chrono_literals;

class UnityDesktopError : public std::runtime_error
{
public:
    explicit UnityDesktopError(const std::string& message)
        : std::runtime_error(message)
    {
    }
};

enum class UnityTrackKind : int
{
    Audio = 0,
    Video = 1,
    Screen = 2,
    Whiteboard = 3
};

const char* TrackKindToMediaTag(UnityTrackKind trackKind)
{
    switch (trackKind)
    {
        case UnityTrackKind::Audio:
            return "audio";
        case UnityTrackKind::Video:
            return "video";
        case UnityTrackKind::Screen:
            return "screen";
        case UnityTrackKind::Whiteboard:
            return "whiteboard";
        default:
            return "unknown";
    }
}

const char* TrackKindExpectedNativeKind(UnityTrackKind trackKind)
{
    switch (trackKind)
    {
        case UnityTrackKind::Audio:
            return "audio";
        case UnityTrackKind::Video:
        case UnityTrackKind::Screen:
        case UnityTrackKind::Whiteboard:
            return "video";
        default:
            return "video";
    }
}

UnityTrackKind ParseTrackKindFromMediaTag(const std::string& value)
{
    if (value == "audio")
    {
        return UnityTrackKind::Audio;
    }
    if (value == "video")
    {
        return UnityTrackKind::Video;
    }
    if (value == "screen")
    {
        return UnityTrackKind::Screen;
    }
    if (value == "whiteboard")
    {
        return UnityTrackKind::Whiteboard;
    }

    throw UnityDesktopError("Unsupported Unity track kind: " + value + ".");
}

template <typename T>
class PendingSignalBox
{
public:
    void Resolve(T value)
    {
        Complete(std::move(value), nullptr);
    }

    void Reject(const std::string& message)
    {
        Complete(std::nullopt, std::make_exception_ptr(UnityDesktopError(message)));
    }

    T Await(std::chrono::milliseconds timeout, const std::string& timeoutMessage)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!completed_)
        {
            if (!condition_.wait_for(lock, timeout, [this]() { return completed_; }))
            {
                throw UnityDesktopError(timeoutMessage);
            }
        }

        if (error_ != nullptr)
        {
            std::rethrow_exception(error_);
        }

        if (!value_.has_value())
        {
            throw UnityDesktopError(timeoutMessage);
        }

        return *value_;
    }

    bool TryGet(T* valueOut) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!completed_ || error_ != nullptr || !value_.has_value())
        {
            return false;
        }

        if (valueOut != nullptr)
        {
            *valueOut = *value_;
        }
        return true;
    }

private:
    void Complete(std::optional<T> value, std::exception_ptr error)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (completed_)
        {
            return;
        }

        completed_ = true;
        value_ = std::move(value);
        error_ = error;
        condition_.notify_all();
    }

    mutable std::mutex mutex_;
    std::condition_variable condition_;
    bool completed_{ false };
    std::optional<T> value_;
    std::exception_ptr error_;
};

void TrySetPromiseSuccess(const std::shared_ptr<std::promise<void>>& promise)
{
    if (!promise)
    {
        return;
    }

    try
    {
        promise->set_value();
    }
    catch (const std::future_error&)
    {
    }
}

void TrySetPromiseFailure(
    const std::shared_ptr<std::promise<void>>& promise,
    const std::string& message)
{
    if (!promise)
    {
        return;
    }

    try
    {
        promise->set_exception(std::make_exception_ptr(UnityDesktopError(message)));
    }
    catch (const std::future_error&)
    {
    }
}

void TrySetPromiseSuccess(
    const std::shared_ptr<std::promise<std::string>>& promise,
    const std::string& value)
{
    if (!promise)
    {
        return;
    }

    try
    {
        promise->set_value(value);
    }
    catch (const std::future_error&)
    {
    }
}

void TrySetPromiseFailure(
    const std::shared_ptr<std::promise<std::string>>& promise,
    const std::string& message)
{
    if (!promise)
    {
        return;
    }

    try
    {
        promise->set_exception(std::make_exception_ptr(UnityDesktopError(message)));
    }
    catch (const std::future_error&)
    {
    }
}

json ParsePayloadObject(const char* payloadJson, const char* operationName)
{
    const std::string normalized = (payloadJson != nullptr && payloadJson[0] != '\0')
        ? payloadJson
        : "{}";

    try
    {
        json payload = json::parse(normalized);
        if (!payload.is_object())
        {
            throw UnityDesktopError(
                std::string(operationName) + " received invalid JSON payload: expected an object.");
        }

        return payload;
    }
    catch (const std::exception& error)
    {
        throw UnityDesktopError(
            std::string(operationName) + " received invalid JSON payload: " + error.what());
    }
}

const json& RequireObject(const json& payload, const char* key, const char* message)
{
    const auto iterator = payload.find(key);
    if (iterator == payload.end() || !iterator->is_object())
    {
        throw UnityDesktopError(message);
    }

    return *iterator;
}

std::string RequiredNonEmptyString(const json& payload, const char* key, const char* message)
{
    const auto iterator = payload.find(key);
    if (iterator == payload.end() || !iterator->is_string())
    {
        throw UnityDesktopError(message);
    }

    const std::string value = iterator->get<std::string>();
    if (value.empty())
    {
        throw UnityDesktopError(message);
    }

    return value;
}

std::optional<std::string> OptionalString(const json& payload, const char* key)
{
    const auto iterator = payload.find(key);
    if (iterator == payload.end() || iterator->is_null() || !iterator->is_string())
    {
        return std::nullopt;
    }

    return iterator->get<std::string>();
}

bool BoolValue(const json& payload, const char* key)
{
    const auto iterator = payload.find(key);
    if (iterator == payload.end() || !iterator->is_boolean())
    {
        return false;
    }

    return iterator->get<bool>();
}

std::string CanonicalizeJson(const std::string& input)
{
    return json::parse(input).dump();
}

std::string CanonicalizeJsonIfPossible(const std::string& input)
{
    try
    {
        return CanonicalizeJson(input);
    }
    catch (const std::exception&)
    {
        return input;
    }
}

UnityTrackKind ParseTrackKindValue(const json& payload, const char* key, const char* operationName)
{
    const auto iterator = payload.find(key);
    if (iterator == payload.end() || !iterator->is_number_integer())
    {
        throw UnityDesktopError(
            std::string(operationName) + " requires a numeric " + key + " value.");
    }

    const int rawValue = iterator->get<int>();
    switch (rawValue)
    {
        case 0:
            return UnityTrackKind::Audio;
        case 1:
            return UnityTrackKind::Video;
        case 2:
            return UnityTrackKind::Screen;
        case 3:
            return UnityTrackKind::Whiteboard;
        default:
            throw UnityDesktopError(
                std::string(operationName) + " received unsupported trackKind value " +
                std::to_string(rawValue) + ".");
    }
}

UnityTrackKind ResolveTrackKind(const std::string& kind, const std::string& appDataJson)
{
    if (!appDataJson.empty())
    {
        try
        {
            json appData = json::parse(appDataJson);
            const auto trackKindIterator = appData.find("trackKind");
            if (trackKindIterator != appData.end() && trackKindIterator->is_number_integer())
            {
                const int rawValue = trackKindIterator->get<int>();
                switch (rawValue)
                {
                    case 0:
                        return UnityTrackKind::Audio;
                    case 1:
                        return UnityTrackKind::Video;
                    case 2:
                        return UnityTrackKind::Screen;
                    case 3:
                        return UnityTrackKind::Whiteboard;
                    default:
                        break;
                }
            }

            const auto mediaTagIterator = appData.find("mediaTag");
            if (mediaTagIterator != appData.end() && mediaTagIterator->is_string())
            {
                return ParseTrackKindFromMediaTag(mediaTagIterator->get<std::string>());
            }
        }
        catch (const std::exception&)
        {
        }
    }

    return ParseTrackKindFromMediaTag(kind);
}

std::string BuildProduceAppDataJson(UnityTrackKind trackKind)
{
    json appData = {
        { "mediaTag", TrackKindToMediaTag(trackKind) },
        { "trackKind", static_cast<int>(trackKind) }
    };
    return appData.dump();
}

std::optional<json> ExtractAppDataFromRawPayload(const std::optional<std::string>& rawPayload)
{
    if (!rawPayload.has_value() || rawPayload->empty())
    {
        return std::nullopt;
    }

    try
    {
        json root = json::parse(*rawPayload);
        const auto iterator = root.find("appData");
        if (iterator == root.end())
        {
            return std::nullopt;
        }

        return *iterator;
    }
    catch (const std::exception&)
    {
        return std::nullopt;
    }
}

class CapturerTrackSource : public webrtc::VideoTrackSource
{
public:
    static rtc::scoped_refptr<CapturerTrackSource> Create(
        size_t width,
        size_t height,
        size_t targetFps,
        size_t captureDeviceIndex)
    {
        std::unique_ptr<webrtc::test::VcmCapturer> capturer(
            webrtc::test::VcmCapturer::Create(width, height, targetFps, captureDeviceIndex));
        if (!capturer)
        {
            return nullptr;
        }

        return new rtc::RefCountedObject<CapturerTrackSource>(std::move(capturer));
    }

protected:
    explicit CapturerTrackSource(std::unique_ptr<webrtc::test::VcmCapturer> capturer)
        : webrtc::VideoTrackSource(false), capturer_(std::move(capturer))
    {
    }

private:
    rtc::VideoSourceInterface<webrtc::VideoFrame>* source() override
    {
        return capturer_.get();
    }

    std::unique_ptr<webrtc::test::VcmCapturer> capturer_;
};

class TestPatternTrackSource : public rtc::AdaptedVideoTrackSource
{
public:
    static rtc::scoped_refptr<TestPatternTrackSource> Create(
        int width,
        int height,
        int targetFps)
    {
        return new rtc::RefCountedObject<TestPatternTrackSource>(width, height, targetFps);
    }

    TestPatternTrackSource(int width, int height, int targetFps)
        : width_(width), height_(height), target_fps_(targetFps <= 0 ? 30 : targetFps)
    {
        render_thread_ = std::thread([this]() { RenderLoop(); });
    }

    ~TestPatternTrackSource() override
    {
        running_.store(false);
        if (render_thread_.joinable())
        {
            render_thread_.join();
        }
    }

    bool is_screencast() const override
    {
        return false;
    }

    absl::optional<bool> needs_denoising() const override
    {
        return false;
    }

    SourceState state() const override
    {
        return webrtc::MediaSourceInterface::kLive;
    }

    bool remote() const override
    {
        return false;
    }

private:
    void RenderLoop()
    {
        const int frameIntervalMs = target_fps_ <= 0 ? 33 : 1000 / target_fps_;
        int frameIndex = 0;
        while (running_.load())
        {
            PushFrame(frameIndex++);
            std::this_thread::sleep_for(std::chrono::milliseconds(frameIntervalMs));
        }
    }

    void PushFrame(int frameIndex)
    {
        int outWidth = 0;
        int outHeight = 0;
        int cropWidth = 0;
        int cropHeight = 0;
        int cropX = 0;
        int cropY = 0;
        const int64_t timestampUs = rtc::TimeMicros();
        if (!AdaptFrame(
                width_,
                height_,
                timestampUs,
                &outWidth,
                &outHeight,
                &cropWidth,
                &cropHeight,
                &cropX,
                &cropY))
        {
            return;
        }

        auto buffer = webrtc::I420Buffer::Create(width_, height_);
        FillPattern(buffer.get(), frameIndex);

        webrtc::VideoFrame frame = webrtc::VideoFrame::Builder()
            .set_video_frame_buffer(buffer)
            .set_timestamp_us(timestampUs)
            .set_rotation(webrtc::kVideoRotation_0)
            .build();
        OnFrame(frame);
    }

    void FillPattern(webrtc::I420Buffer* buffer, int frameIndex)
    {
        const int yStride = buffer->StrideY();
        const int uStride = buffer->StrideU();
        const int vStride = buffer->StrideV();
        uint8_t* yPlane = buffer->MutableDataY();
        uint8_t* uPlane = buffer->MutableDataU();
        uint8_t* vPlane = buffer->MutableDataV();

        const int movingBand = (frameIndex * 12) % width_;
        for (int row = 0; row < height_; ++row)
        {
            for (int col = 0; col < width_; ++col)
            {
                const bool inBand = col >= movingBand && col < movingBand + width_ / 8;
                const int gradient = (col * 120 / width_) + (row * 60 / height_);
                yPlane[row * yStride + col] = static_cast<uint8_t>(inBand ? 224 : 48 + gradient);
            }
        }

        const int chromaWidth = (width_ + 1) / 2;
        const int chromaHeight = (height_ + 1) / 2;
        for (int row = 0; row < chromaHeight; ++row)
        {
            for (int col = 0; col < chromaWidth; ++col)
            {
                const int segment = (col * 4) / chromaWidth;
                uint8_t u = 90;
                uint8_t v = 200;
                if (segment == 1)
                {
                    u = 54;
                    v = 34;
                }
                else if (segment == 2)
                {
                    u = 240;
                    v = 110;
                }
                else if (segment >= 3)
                {
                    u = 128;
                    v = 128;
                }

                uPlane[row * uStride + col] = u;
                vPlane[row * vStride + col] = v;
            }
        }
    }

    const int width_;
    const int height_;
    const int target_fps_;
    std::atomic<bool> running_{ true };
    std::thread render_thread_;
};

struct RemoteVideoFrameSnapshot
{
    int64_t sequence{ 0 };
    int width{ 0 };
    int height{ 0 };
    int rotation{ 0 };
    int64_t timestamp_ns{ 0 };
    int byte_count{ 0 };
    std::vector<uint8_t> bgra_bytes;
};

class RemoteVideoFrameRenderer : public rtc::VideoSinkInterface<webrtc::VideoFrame>
{
public:
    void OnFrame(const webrtc::VideoFrame& frame) override
    {
        const int width = frame.width();
        const int height = frame.height();
        if (width <= 0 || height <= 0)
        {
            return;
        }

        std::vector<uint8_t> bgraBytes(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
        // Unity's TextureFormat.BGRA32 wants bytes B,G,R,A in memory. That is libyuv's "ARGB" (kARGB);
        // libyuv's "BGRA" (kBGRA) is A,R,G,B in memory, which showed red as teal and used blue as alpha.
        const int convertResult = webrtc::ConvertFromI420(
            frame,
            webrtc::VideoType::kARGB,
            0,
            bgraBytes.data());
        if (convertResult != 0)
        {
            return;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        latest_frame_.sequence = next_sequence_++;
        latest_frame_.width = width;
        latest_frame_.height = height;
        latest_frame_.rotation = static_cast<int>(frame.rotation());
        latest_frame_.timestamp_ns = static_cast<int64_t>(frame.timestamp_us()) * 1000LL;
        latest_frame_.byte_count = static_cast<int>(bgraBytes.size());
        latest_frame_.bgra_bytes = std::move(bgraBytes);
    }

    json MetadataJson() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (latest_frame_.byte_count <= 0)
        {
            return json{ { "available", false } };
        }

        return json{
            { "available", true },
            { "sequence", latest_frame_.sequence },
            { "width", latest_frame_.width },
            { "height", latest_frame_.height },
            { "rotation", latest_frame_.rotation },
            { "timestampNs", latest_frame_.timestamp_ns },
            { "byteCount", latest_frame_.byte_count }
        };
    }

    void Clear()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        latest_frame_ = RemoteVideoFrameSnapshot{};
    }

    int CopyLatestFrame(void* destinationBuffer, int destinationCapacity) const
    {
        if (destinationBuffer == nullptr || destinationCapacity <= 0)
        {
            return 0;
        }

        std::lock_guard<std::mutex> lock(mutex_);
        if (latest_frame_.byte_count <= 0)
        {
            return 0;
        }

        if (destinationCapacity < latest_frame_.byte_count)
        {
            return -latest_frame_.byte_count;
        }

        memcpy(
            destinationBuffer,
            latest_frame_.bgra_bytes.data(),
            static_cast<size_t>(latest_frame_.byte_count));
        return latest_frame_.byte_count;
    }

private:
    mutable std::mutex mutex_;
    RemoteVideoFrameSnapshot latest_frame_;
    int64_t next_sequence_{ 1 };
};

struct LocalTrackResource
{
    rtc::scoped_refptr<webrtc::MediaStreamTrackInterface> track;
    rtc::scoped_refptr<webrtc::AudioSourceInterface> audio_source;
    rtc::scoped_refptr<webrtc::VideoTrackSourceInterface> video_source;
    // The camera's unique id (listDevices "id"), or "testPattern".
    std::string device_id;
};

void DeviceLog(const std::string& line)
{
    MSC_WARN("%s", line.c_str());
#if defined(MEDIASFU_UNITY_MF_H264)
    mediasfu_unity::NativeDiagnosticLog(line);
#endif
}

std::string LowerAscii(std::string value)
{
    for (char& c : value)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return value;
}

struct VideoInputDevice
{
    std::string id;
    std::string name;
    uint32_t index{ 0 };
};

// The capture device list initialises COM on the thread that reads it, so it is read on a
// short-lived thread of its own: the caller's thread (Unity's main thread) may already be an STA.
std::vector<VideoInputDevice> EnumerateVideoInputDevices()
{
    std::vector<VideoInputDevice> devices;
    std::thread(
        [&devices]()
        {
            std::unique_ptr<webrtc::VideoCaptureModule::DeviceInfo> info(
                webrtc::VideoCaptureFactory::CreateDeviceInfo());
            if (!info)
            {
                return;
            }
            const uint32_t count = info->NumberOfDevices();
            for (uint32_t index = 0; index < count; ++index)
            {
                char name[256] = {};
                char uniqueId[256] = {};
                if (info->GetDeviceName(index, name, sizeof(name), uniqueId, sizeof(uniqueId)) != 0)
                {
                    continue;
                }
                devices.push_back(VideoInputDevice{ uniqueId[0] != '\0' ? uniqueId : name, name, index });
            }
        })
        .join();
    return devices;
}

const VideoInputDevice* FindVideoInputDevice(const std::vector<VideoInputDevice>& devices, const std::string& id)
{
    for (const VideoInputDevice& device : devices)
    {
        if (device.id == id)
        {
            return &device;
        }
    }
    for (const VideoInputDevice& device : devices)
    {
        if (device.name == id)
        {
            return &device;
        }
    }
    const std::string needle = LowerAscii(id);
    for (const VideoInputDevice& device : devices)
    {
        if (!needle.empty() && LowerAscii(device.name).find(needle) != std::string::npos)
        {
            return &device;
        }
    }
    return nullptr;
}

struct AudioDeviceEntry
{
    std::string id;
    std::string name;
    uint16_t index{ 0 };
};

struct AudioDeviceList
{
    std::vector<AudioDeviceEntry> devices;
    std::string communications_id;
    std::string communications_name;
};

// The platform audio device module with the Windows built-in echo canceller (the voice-capture DMO) hidden.
// libwebrtc turns the DMO on whenever it is available, and in that mode Windows records nothing until playout
// runs, so a microphone stayed silent in any call where no one else was sending audio. libwebrtc's own echo
// canceller (AEC3) runs instead, and capture goes through WASAPI like any other device.
class NoBuiltInAecAudioDeviceModule : public webrtc::AudioDeviceModule
{
public:
    explicit NoBuiltInAecAudioDeviceModule(rtc::scoped_refptr<webrtc::AudioDeviceModule> inner)
        : inner_(std::move(inner))
    {
    }

    int32_t ActiveAudioLayer(AudioLayer* audioLayer) const override { return inner_->ActiveAudioLayer(audioLayer); }
    int32_t RegisterAudioCallback(webrtc::AudioTransport* audioCallback) override { return inner_->RegisterAudioCallback(audioCallback); }
    int32_t Init() override { return inner_->Init(); }
    int32_t Terminate() override { return inner_->Terminate(); }
    bool Initialized() const override { return inner_->Initialized(); }
    int16_t PlayoutDevices() override { return inner_->PlayoutDevices(); }
    int16_t RecordingDevices() override { return inner_->RecordingDevices(); }
    int32_t PlayoutDeviceName(uint16_t index, char name[webrtc::kAdmMaxDeviceNameSize], char guid[webrtc::kAdmMaxGuidSize]) override { return inner_->PlayoutDeviceName(index, name, guid); }
    int32_t RecordingDeviceName(uint16_t index, char name[webrtc::kAdmMaxDeviceNameSize], char guid[webrtc::kAdmMaxGuidSize]) override { return inner_->RecordingDeviceName(index, name, guid); }
    int32_t SetPlayoutDevice(uint16_t index) override { return inner_->SetPlayoutDevice(index); }
    int32_t SetPlayoutDevice(WindowsDeviceType device) override { return inner_->SetPlayoutDevice(device); }
    int32_t SetRecordingDevice(uint16_t index) override { return inner_->SetRecordingDevice(index); }
    int32_t SetRecordingDevice(WindowsDeviceType device) override { return inner_->SetRecordingDevice(device); }
    int32_t PlayoutIsAvailable(bool* available) override { return inner_->PlayoutIsAvailable(available); }
    int32_t InitPlayout() override { return inner_->InitPlayout(); }
    bool PlayoutIsInitialized() const override { return inner_->PlayoutIsInitialized(); }
    int32_t RecordingIsAvailable(bool* available) override { return inner_->RecordingIsAvailable(available); }
    int32_t InitRecording() override { return inner_->InitRecording(); }
    bool RecordingIsInitialized() const override { return inner_->RecordingIsInitialized(); }
    int32_t StartPlayout() override { return inner_->StartPlayout(); }
    int32_t StopPlayout() override { return inner_->StopPlayout(); }
    bool Playing() const override { return inner_->Playing(); }
    int32_t StartRecording() override { return inner_->StartRecording(); }
    int32_t StopRecording() override { return inner_->StopRecording(); }
    bool Recording() const override { return inner_->Recording(); }
    int32_t InitSpeaker() override { return inner_->InitSpeaker(); }
    bool SpeakerIsInitialized() const override { return inner_->SpeakerIsInitialized(); }
    int32_t InitMicrophone() override { return inner_->InitMicrophone(); }
    bool MicrophoneIsInitialized() const override { return inner_->MicrophoneIsInitialized(); }
    int32_t SpeakerVolumeIsAvailable(bool* available) override { return inner_->SpeakerVolumeIsAvailable(available); }
    int32_t SetSpeakerVolume(uint32_t volume) override { return inner_->SetSpeakerVolume(volume); }
    int32_t SpeakerVolume(uint32_t* volume) const override { return inner_->SpeakerVolume(volume); }
    int32_t MaxSpeakerVolume(uint32_t* maxVolume) const override { return inner_->MaxSpeakerVolume(maxVolume); }
    int32_t MinSpeakerVolume(uint32_t* minVolume) const override { return inner_->MinSpeakerVolume(minVolume); }
    int32_t MicrophoneVolumeIsAvailable(bool* available) override { return inner_->MicrophoneVolumeIsAvailable(available); }
    int32_t SetMicrophoneVolume(uint32_t volume) override { return inner_->SetMicrophoneVolume(volume); }
    int32_t MicrophoneVolume(uint32_t* volume) const override { return inner_->MicrophoneVolume(volume); }
    int32_t MaxMicrophoneVolume(uint32_t* maxVolume) const override { return inner_->MaxMicrophoneVolume(maxVolume); }
    int32_t MinMicrophoneVolume(uint32_t* minVolume) const override { return inner_->MinMicrophoneVolume(minVolume); }
    int32_t SpeakerMuteIsAvailable(bool* available) override { return inner_->SpeakerMuteIsAvailable(available); }
    int32_t SetSpeakerMute(bool enable) override { return inner_->SetSpeakerMute(enable); }
    int32_t SpeakerMute(bool* enabled) const override { return inner_->SpeakerMute(enabled); }
    int32_t MicrophoneMuteIsAvailable(bool* available) override { return inner_->MicrophoneMuteIsAvailable(available); }
    int32_t SetMicrophoneMute(bool enable) override { return inner_->SetMicrophoneMute(enable); }
    int32_t MicrophoneMute(bool* enabled) const override { return inner_->MicrophoneMute(enabled); }
    int32_t StereoPlayoutIsAvailable(bool* available) const override { return inner_->StereoPlayoutIsAvailable(available); }
    int32_t SetStereoPlayout(bool enable) override { return inner_->SetStereoPlayout(enable); }
    int32_t StereoPlayout(bool* enabled) const override { return inner_->StereoPlayout(enabled); }
    int32_t StereoRecordingIsAvailable(bool* available) const override { return inner_->StereoRecordingIsAvailable(available); }
    int32_t SetStereoRecording(bool enable) override { return inner_->SetStereoRecording(enable); }
    int32_t StereoRecording(bool* enabled) const override { return inner_->StereoRecording(enabled); }
    int32_t PlayoutDelay(uint16_t* delayMS) const override { return inner_->PlayoutDelay(delayMS); }
    bool BuiltInAECIsAvailable() const override { return false; }
    bool BuiltInAGCIsAvailable() const override { return inner_->BuiltInAGCIsAvailable(); }
    bool BuiltInNSIsAvailable() const override { return inner_->BuiltInNSIsAvailable(); }
    int32_t EnableBuiltInAEC(bool enable) override { return enable ? -1 : 0; }
    int32_t EnableBuiltInAGC(bool enable) override { return inner_->EnableBuiltInAGC(enable); }
    int32_t EnableBuiltInNS(bool enable) override { return inner_->EnableBuiltInNS(enable); }
    int32_t GetPlayoutUnderrunCount() const override { return inner_->GetPlayoutUnderrunCount(); }

private:
    rtc::scoped_refptr<webrtc::AudioDeviceModule> inner_;
};

// Audio device ids: a device's endpoint id from listDevices, or one of these two.
constexpr const char* kAudioDeviceCommunications = "communications"; // Windows' default communications device (the default)
constexpr const char* kAudioDeviceDefault = "default";               // Windows' default device

std::string RequestedDeviceId(const json& payload)
{
    std::string id = OptionalString(payload, "deviceId").value_or(std::string());
    if (id.empty())
    {
        id = OptionalString(payload, "id").value_or(std::string());
    }
    return id;
}

struct PendingConnectData
{
    std::string dtls_parameters_json;
    std::shared_ptr<std::promise<void>> promise;
};

struct PendingProduceData
{
    std::string kind;
    std::string rtp_parameters_json;
    std::string app_data_json;
    std::shared_ptr<std::promise<std::string>> promise;
};

class ProducerListenerImpl : public mediasoupclient::Producer::Listener
{
public:
    void OnTransportClose(mediasoupclient::Producer* /*producer*/) override
    {
    }
};

class ConsumerListenerImpl : public mediasoupclient::Consumer::Listener
{
public:
    void OnTransportClose(mediasoupclient::Consumer* /*consumer*/) override
    {
    }
};

struct PendingProduceState
{
    UnityTrackKind track_kind;
    std::string participant_name;
    std::string participant_is_level;
    std::shared_ptr<LocalTrackResource> track_resource;
    PendingSignalBox<PendingProduceData> produce_data;
    PendingSignalBox<bool> producer_ready;
    std::optional<PendingProduceData> active_produce_data;
};

struct ActiveProducerState
{
    std::unique_ptr<ProducerListenerImpl> listener;
    std::unique_ptr<mediasoupclient::Producer> producer;
    std::shared_ptr<LocalTrackResource> track_resource;
};

// VP8, VP9 and AV1 from libwebrtc; H264 through Media Foundation when the
// bridge is built for it and Windows has the decoder.
std::unique_ptr<webrtc::VideoDecoderFactory> CreateVideoDecoderFactory()
{
    std::unique_ptr<webrtc::VideoDecoderFactory> factory =
        std::make_unique<webrtc::InternalDecoderFactory>();
#if defined(MEDIASFU_UNITY_MF_H264)
    factory = std::make_unique<mediasfu_unity::MediaFoundationH264DecoderFactory>(std::move(factory));
#endif
    return factory;
}

// libwebrtc's VP8 and VP9 encoders. With the Media Foundation build, H264 is
// added and encoded by the Windows H264 encoder (see
// MediaFoundationH264EncoderFactory).
std::unique_ptr<webrtc::VideoEncoderFactory> CreateVideoEncoderFactory()
{
    std::unique_ptr<webrtc::VideoEncoderFactory> factory =
        std::make_unique<webrtc::InternalEncoderFactory>();
#if defined(MEDIASFU_UNITY_MF_H264)
    factory = std::make_unique<mediasfu_unity::MediaFoundationH264EncoderFactory>(std::move(factory));
#endif
    return factory;
}

class UnityDesktopEngine;

struct SendTransportState;
struct ReceiveTransportState;

class SendTransportListenerImpl : public mediasoupclient::SendTransport::Listener
{
public:
    explicit SendTransportListenerImpl(UnityDesktopEngine* engine)
        : engine_(engine)
    {
    }

    std::future<void> OnConnect(
        mediasoupclient::Transport* transport,
        const json& dtlsParameters) override;

    void OnConnectionStateChange(
        mediasoupclient::Transport* transport,
        const std::string& connectionState) override;

    std::future<std::string> OnProduce(
        mediasoupclient::SendTransport* transport,
        const std::string& kind,
        json rtpParameters,
        const json& appData) override;

    std::future<std::string> OnProduceData(
        mediasoupclient::SendTransport* /*transport*/,
        const json& /*sctpStreamParameters*/,
        const std::string& /*label*/,
        const std::string& /*protocol*/,
        const json& /*appData*/) override
    {
        std::promise<std::string> promise;
        promise.set_exception(
            std::make_exception_ptr(UnityDesktopError("Data producer is not supported by the Unity desktop backend.")));
        return promise.get_future();
    }

    std::weak_ptr<SendTransportState> state;

private:
    UnityDesktopEngine* engine_;
};

class RecvTransportListenerImpl : public mediasoupclient::RecvTransport::Listener
{
public:
    explicit RecvTransportListenerImpl(UnityDesktopEngine* engine)
        : engine_(engine)
    {
    }

    std::future<void> OnConnect(
        mediasoupclient::Transport* transport,
        const json& dtlsParameters) override;

    void OnConnectionStateChange(
        mediasoupclient::Transport* transport,
        const std::string& connectionState) override;

    std::weak_ptr<ReceiveTransportState> state;

private:
    UnityDesktopEngine* engine_;
};

struct SendTransportState
{
    std::string transport_id;
    std::string connection_state = "new";
    std::unique_ptr<SendTransportListenerImpl> listener;
    std::unique_ptr<mediasoupclient::SendTransport> transport;
    PendingSignalBox<PendingConnectData> pending_connect_data;
    std::optional<PendingConnectData> active_connect_data;
    std::map<UnityTrackKind, std::shared_ptr<PendingProduceState>> pending_produce_states;
    std::map<UnityTrackKind, std::unique_ptr<ActiveProducerState>> active_producers;

    void Close(const std::string& reason)
    {
        if (active_connect_data.has_value())
        {
            TrySetPromiseFailure(active_connect_data->promise, reason);
        }
        pending_connect_data.Reject(reason);

        for (auto& entry : pending_produce_states)
        {
            const std::shared_ptr<PendingProduceState>& pendingState = entry.second;
            if (pendingState->active_produce_data.has_value())
            {
                TrySetPromiseFailure(pendingState->active_produce_data->promise, reason);
            }
            pendingState->produce_data.Reject(reason);
            pendingState->producer_ready.Reject(reason);
        }

        // Close the transport first: its producers then close as "transport closed", without the SDP
        // renegotiation that Producer::Close() runs, which can throw. Nothing here may throw, because this also
        // runs from the engine destructor.
        if (transport)
        {
            try
            {
                transport->Close();
            }
            catch (const std::exception& /*error*/)
            {
            }
        }

        pending_produce_states.clear();
        active_producers.clear();
        transport.reset();
    }
};

struct ReceiveTransportState
{
    std::string remote_producer_id;
    std::string transport_id;
    std::string connection_state = "new";
    std::unique_ptr<RecvTransportListenerImpl> listener;
    std::unique_ptr<mediasoupclient::RecvTransport> transport;
    PendingSignalBox<PendingConnectData> pending_connect_data;
    std::optional<PendingConnectData> active_connect_data;
    std::unique_ptr<ConsumerListenerImpl> consumer_listener;
    std::unique_ptr<mediasoupclient::Consumer> active_consumer;
    std::shared_ptr<RemoteVideoFrameRenderer> video_renderer;

    // Guards active_consumer for calls that block on a WebRTC thread (GetStats), which must not run under the
    // engine's state_mutex_: WebRTC callbacks take state_mutex_ on the signaling thread, so holding it while
    // waiting for that thread deadlocks. Nothing on a WebRTC thread takes this mutex.
    std::mutex consumer_mutex;

    void Close()
    {
        std::lock_guard<std::mutex> consumerLock(consumer_mutex);
        if (active_connect_data.has_value())
        {
            TrySetPromiseFailure(
                active_connect_data->promise,
                "Receive transport " + transport_id + " for remote producer " + remote_producer_id +
                    " was closed before connect completion.");
        }
        pending_connect_data.Reject(
            "Receive transport " + transport_id + " for remote producer " + remote_producer_id +
            " was closed before connect completion.");

        if (video_renderer && active_consumer && active_consumer->GetTrack() != nullptr)
        {
            if (active_consumer->GetTrack()->kind() == webrtc::MediaStreamTrackInterface::kVideoKind)
            {
                auto* videoTrack = static_cast<webrtc::VideoTrackInterface*>(active_consumer->GetTrack());
                videoTrack->RemoveSink(video_renderer.get());
            }
        }
        video_renderer.reset();

        // Each receive transport carries one remote producer, so closing the consumer means closing the
        // transport. Close the transport first: the consumer then closes as "transport closed", without the
        // StopReceiving() renegotiation that Consumer::Close() runs. That renegotiation failed with "A BUNDLE
        // group contains a MID='' matching no m= section", and it threw from the engine destructor on leave.
        if (transport)
        {
            try
            {
                transport->Close();
            }
            catch (const std::exception& /*error*/)
            {
            }
        }

        active_consumer.reset();
        consumer_listener.reset();
        transport.reset();
    }
};

struct TransportPayload
{
    std::string id;
    std::string ice_parameters_json;
    std::string ice_candidates_json;
    std::string dtls_parameters_json;
    std::optional<std::string> sctp_parameters_json;
    std::optional<std::string> raw_payload;
};

TransportPayload ParseTransportPayload(const json& payload, const char* operationName)
{
    const json& transportPayload = RequireObject(
        payload,
        "transport",
        (std::string(operationName) + " requires a transport payload.").c_str());

    TransportPayload transport;
    transport.id = RequiredNonEmptyString(
        transportPayload,
        "id",
        (std::string(operationName) + " requires a non-empty transport.id value.").c_str());
    transport.ice_parameters_json = RequiredNonEmptyString(
        transportPayload,
        "iceParametersJson",
        (std::string(operationName) + " requires a non-empty transport.iceParametersJson value.").c_str());
    transport.ice_candidates_json = RequiredNonEmptyString(
        transportPayload,
        "iceCandidatesJson",
        (std::string(operationName) + " requires a non-empty transport.iceCandidatesJson value.").c_str());
    transport.dtls_parameters_json = RequiredNonEmptyString(
        transportPayload,
        "dtlsParametersJson",
        (std::string(operationName) + " requires a non-empty transport.dtlsParametersJson value.").c_str());
    transport.sctp_parameters_json = OptionalString(transportPayload, "sctpParametersJson");
    transport.raw_payload = OptionalString(transportPayload, "rawPayload");
    return transport;
}

// The device sends with the first video codec it shares with the router. When
// H264 comes first (the caller prefers it) but no Windows H264 encoder works
// here, move H264 and its RTX entries after the other video codecs, so the
// player sends VP8 or VP9 instead of a track that never starts. H264 stays in
// the list, so it is still received.
void KeepH264OutOfFirstPlaceWithoutEncoder(json& capabilities)
{
#if defined(MEDIASFU_UNITY_MF_H264)
    if (!capabilities.is_object() || !capabilities.contains("codecs") || !capabilities["codecs"].is_array())
    {
        return;
    }
    json& codecs = capabilities["codecs"];
    auto mimeOf = [](const json& codec) {
        std::string mime = codec.is_object() && codec.contains("mimeType") && codec["mimeType"].is_string()
            ? codec["mimeType"].get<std::string>()
            : std::string();
        for (char& c : mime)
        {
            c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
        }
        return mime;
    };
    const json* firstVideo = nullptr;
    for (const json& codec : codecs)
    {
        const std::string mime = mimeOf(codec);
        if (mime.rfind("video/", 0) == 0 && mime != "video/rtx")
        {
            firstVideo = &codec;
            break;
        }
    }
    if (!firstVideo || mimeOf(*firstVideo) != "video/h264" ||
        mediasfu_unity::IsMediaFoundationH264EncoderAvailable())
    {
        return;
    }
    std::vector<int> h264PayloadTypes;
    for (const json& codec : codecs)
    {
        if (mimeOf(codec) == "video/h264" && codec.contains("preferredPayloadType") &&
            codec["preferredPayloadType"].is_number_integer())
        {
            h264PayloadTypes.push_back(codec["preferredPayloadType"].get<int>());
        }
    }
    auto isH264Group = [&](const json& codec) {
        const std::string mime = mimeOf(codec);
        if (mime == "video/h264")
        {
            return true;
        }
        if (mime == "video/rtx" && codec.contains("parameters") && codec["parameters"].is_object() &&
            codec["parameters"].contains("apt") && codec["parameters"]["apt"].is_number_integer())
        {
            const int apt = codec["parameters"]["apt"].get<int>();
            return std::find(h264PayloadTypes.begin(), h264PayloadTypes.end(), apt) != h264PayloadTypes.end();
        }
        return false;
    };
    json reordered = json::array();
    for (const json& codec : codecs)
    {
        if (!isH264Group(codec))
        {
            reordered.push_back(codec);
        }
    }
    for (const json& codec : codecs)
    {
        if (isH264Group(codec))
        {
            reordered.push_back(codec);
        }
    }
    codecs = std::move(reordered);
    MSC_WARN("H264 is first in the send order, but no Windows H264 encoder works here; sending VP8 or VP9 instead.");
    mediasfu_unity::NativeDiagnosticLog(
        "H264 is first in the send order, but no Windows H264 encoder works here; sending VP8 or VP9 instead.");
#else
    (void)capabilities;
#endif
}

class UnityDesktopEngine
{
public:
    explicit UnityDesktopEngine(const std::string& createPayloadJson)
    {
        json createPayload = ParsePayloadObject(createPayloadJson.c_str(), "createEngine");
        const bool enableVerboseLogging = BoolValue(createPayload, "enableVerboseLogging");
        const std::string configurationJson = OptionalString(createPayload, "configurationJson").value_or(std::string());
        // Devices to use from the start (configurationJson videoDeviceId / audioInputDeviceId / audioOutputDeviceId),
        // the same values the set*Device operations take.
        std::string initialVideoDeviceId;
        std::string initialAudioInputDeviceId;
        std::string initialAudioOutputDeviceId;
        if (!configurationJson.empty())
        {
            try
            {
                json configuration = json::parse(configurationJson);
                const std::string videoSource = OptionalString(configuration, "videoSource").value_or(std::string());
                const std::string audioSource = OptionalString(configuration, "audioSource").value_or(std::string());
                initialVideoDeviceId = OptionalString(configuration, "videoDeviceId").value_or(std::string());
                initialAudioInputDeviceId = OptionalString(configuration, "audioInputDeviceId").value_or(std::string());
                initialAudioOutputDeviceId = OptionalString(configuration, "audioOutputDeviceId").value_or(std::string());
                use_test_pattern_video_source_ =
                    BoolValue(configuration, "useTestPatternVideoSource") ||
                    BoolValue(configuration, "testPatternVideoSource") ||
                    videoSource == "testPattern" ||
                    videoSource == "test-pattern";
                use_test_audio_source_ =
                    BoolValue(configuration, "useTestAudioSource") ||
                    BoolValue(configuration, "testAudioSource") ||
                    audioSource == "testTone" ||
                    audioSource == "test-tone" ||
                    audioSource == "fake";
            }
            catch (const std::exception&)
            {
                use_test_pattern_video_source_ = false;
                use_test_audio_source_ = false;
            }
        }

        mediasoupclient::Logger::SetDefaultHandler();
        mediasoupclient::Logger::SetLogLevel(
            enableVerboseLogging
                ? mediasoupclient::Logger::LogLevel::LOG_DEBUG
                : mediasoupclient::Logger::LogLevel::LOG_ERROR);

        network_thread_ = rtc::Thread::CreateWithSocketServer();
        worker_thread_ = rtc::Thread::Create();
        signaling_thread_ = rtc::Thread::Create();
        if (!network_thread_ || !worker_thread_ || !signaling_thread_)
        {
            throw UnityDesktopError("MediaSFU Unity desktop backend could not create WebRTC threads.");
        }

        network_thread_->SetName("mediasfu_network_thread", nullptr);
        worker_thread_->SetName("mediasfu_worker_thread", nullptr);
        signaling_thread_->SetName("mediasfu_signaling_thread", nullptr);

        network_thread_->Start();
        worker_thread_->Start();
        signaling_thread_->Start();

        if (use_test_audio_source_)
        {
            audio_device_module_ = FakeAudioCaptureModule::Create();
            if (!audio_device_module_)
            {
                throw UnityDesktopError(
                    "MediaSFU Unity desktop backend could not create the validation audio source.");
            }
        }
        else
        {
            // The engine makes the platform audio device module itself, on the worker thread as libwebrtc
            // would, so it can choose the microphone and speaker. libwebrtc still selects Windows' default
            // communications devices when the factory starts. If this fails the factory makes its own and
            // audio device selection is off.
            adm_task_queue_factory_ = webrtc::CreateDefaultTaskQueueFactory();
            audio_device_module_ = worker_thread_->Invoke<rtc::scoped_refptr<webrtc::AudioDeviceModule>>(
                RTC_FROM_HERE,
                [this]()
                {
                    rtc::scoped_refptr<webrtc::AudioDeviceModule> platform = webrtc::AudioDeviceModule::Create(
                        webrtc::AudioDeviceModule::kPlatformDefaultAudio,
                        adm_task_queue_factory_.get());
                    if (!platform)
                    {
                        return rtc::scoped_refptr<webrtc::AudioDeviceModule>();
                    }
                    return rtc::scoped_refptr<webrtc::AudioDeviceModule>(
                        new rtc::RefCountedObject<NoBuiltInAecAudioDeviceModule>(std::move(platform)));
                });
            owns_audio_device_module_ = audio_device_module_ != nullptr;
            if (!owns_audio_device_module_)
            {
                DeviceLog("Could not create the audio device module; microphone and speaker selection are off.");
            }
        }

        factory_ = webrtc::CreatePeerConnectionFactory(
            network_thread_.get(),
            worker_thread_.get(),
            signaling_thread_.get(),
            audio_device_module_,
            webrtc::CreateBuiltinAudioEncoderFactory(),
            webrtc::CreateBuiltinAudioDecoderFactory(),
            std::make_unique<webrtc::MultiplexEncoderFactory>(CreateVideoEncoderFactory()),
            std::make_unique<webrtc::MultiplexDecoderFactory>(CreateVideoDecoderFactory()),
            nullptr,
            nullptr);

        if (!factory_)
        {
            throw UnityDesktopError(
                "MediaSFU Unity desktop backend could not create the WebRTC peer connection factory.");
        }

        peer_connection_options_.factory = factory_.get();
        device_ = std::make_unique<mediasoupclient::Device>();

        // A device that is missing or refused is logged and the default is kept: the engine still starts.
        const auto applyInitial = [this](const char* what, const std::string& id, const std::function<void(const std::string&)>& apply)
        {
            if (id.empty())
            {
                return;
            }
            try
            {
                apply(json{ { "deviceId", id } }.dump());
            }
            catch (const std::exception& error)
            {
                DeviceLog(std::string("configurationJson ") + what + " not applied: " + error.what());
            }
        };
        applyInitial("videoDeviceId", initialVideoDeviceId, [this](const std::string& p) { SetVideoDevice(p); });
        if (owns_audio_device_module_)
        {
            applyInitial("audioInputDeviceId", initialAudioInputDeviceId, [this](const std::string& p) { SetAudioDevice(true, p); });
            applyInitial("audioOutputDeviceId", initialAudioOutputDeviceId, [this](const std::string& p) { SetAudioDevice(false, p); });
        }
    }

    ~UnityDesktopEngine()
    {
        try
        {
            DetachLocalVideoSink(nullptr);
        }
        catch (...)
        {
        }

        std::shared_ptr<SendTransportState> sendState;
        std::map<std::string, std::shared_ptr<ReceiveTransportState>> receiveStates;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            sendState = send_transport_state_;
            send_transport_state_.reset();
            receiveStates.swap(receive_transport_states_);
        }

        // A destructor must not throw: an exception here ends the host process.
        for (auto& entry : receiveStates)
        {
            if (entry.second)
            {
                try
                {
                    entry.second->Close();
                }
                catch (...)
                {
                }
            }
        }
        receiveStates.clear();

        if (sendState)
        {
            try
            {
                sendState->Close("MediaSFU Unity desktop backend is shutting down.");
            }
            catch (...)
            {
            }
            sendState.reset();
        }

        device_.reset();
        factory_ = nullptr;
        if (owns_audio_device_module_ && audio_device_module_ && worker_thread_)
        {
            try
            {
                worker_thread_->Invoke<void>(RTC_FROM_HERE, [this]() { audio_device_module_ = nullptr; });
            }
            catch (...)
            {
            }
        }
        if (signaling_thread_)
        {
            signaling_thread_->Stop();
        }
        if (worker_thread_)
        {
            worker_thread_->Stop();
        }
        if (network_thread_)
        {
            network_thread_->Stop();
        }
        signaling_thread_.reset();
        worker_thread_.reset();
        network_thread_.reset();
        if (owns_audio_device_module_)
        {
            audio_device_module_ = nullptr;
        }
        adm_task_queue_factory_.reset();
    }

    std::string Describe() const
    {
        return "MediaSFU Unity desktop mediasoup backend";
    }

    json DescribeBackend() const
    {
        return json{
            { "description", Describe() },
            { "backendKind", "installed" },
            { "isPlaceholder", false },
#if defined(_WIN32)
            { "platform", "windows" },
#elif defined(__linux__)
            { "platform", "linux" },
#else
            { "platform", "desktop" },
#endif
            { "supportsAudio", true },
            { "supportsVideo", true },
            { "supportsScreenShare", false },
            { "supportsWhiteboard", false },
            { "supportsReceive", true },
            { "supportsDeviceSelection", true },
            { "supportsAudioDeviceSelection", owns_audio_device_module_ },
            { "supportsLocalVideoFrames", true }
        };
    }

    // listDevices: {} -> cameras, microphones and speakers, each { id, name, index, selected }.
    json ListDevices(const std::string& payloadJson)
    {
        ParsePayloadObject(payloadJson.c_str(), "listDevices");
        std::lock_guard<std::mutex> deviceLock(device_mutex_);

        const std::vector<VideoInputDevice> cameras = EnumerateVideoInputDevices();
        const std::string selectedCamera = SelectedVideoDeviceIdLocked(cameras);
        json videoInputs = json::array();
        for (const VideoInputDevice& camera : cameras)
        {
            videoInputs.push_back(json{
                { "id", camera.id },
                { "name", camera.name },
                { "index", camera.index },
                { "isDefault", !cameras.empty() && camera.id == cameras.front().id },
                { "selected", camera.id == selectedCamera } });
        }

        json result{
            { "videoInputs", videoInputs },
            { "selectedVideoInputId", selectedCamera },
            { "videoUsesTestPattern", use_test_pattern_video_source_ },
            { "audioDeviceSelection", owns_audio_device_module_ },
            { "audioUsesTestTone", use_test_audio_source_ } };

        const auto audioJson = [](const AudioDeviceList& list, const std::string& selected)
        {
            json devices = json::array();
            for (const AudioDeviceEntry& device : list.devices)
            {
                const bool isCommunications = !list.communications_id.empty() && device.id == list.communications_id;
                devices.push_back(json{
                    { "id", device.id },
                    { "name", device.name },
                    { "index", device.index },
                    { "isCommunicationsDefault", isCommunications },
                    { "isDefault", isCommunications },
                    { "selected", device.id == selected || (selected == kAudioDeviceCommunications && isCommunications) } });
            }
            return devices;
        };
        const AudioDeviceList microphones = EnumerateAudioDevices(true);
        const AudioDeviceList speakers = EnumerateAudioDevices(false);
        result["audioInputs"] = audioJson(microphones, selected_audio_input_id_);
        result["audioOutputs"] = audioJson(speakers, selected_audio_output_id_);
        result["selectedAudioInputId"] = selected_audio_input_id_;
        result["selectedAudioOutputId"] = selected_audio_output_id_;
        // Whether Windows is recording from the microphone and playing to the speaker right now.
        bool recording = false;
        bool playing = false;
        if (owns_audio_device_module_ && audio_device_module_)
        {
            worker_thread_->Invoke<void>(
                RTC_FROM_HERE,
                [&]()
                {
                    recording = audio_device_module_->Recording();
                    playing = audio_device_module_->Playing();
                });
        }
        result["audioInputRunning"] = recording;
        result["audioOutputRunning"] = playing;
        return result;
    }

    // setVideoDevice: { deviceId } (an id or name from listDevices; "" or "default" = the first camera).
    // A camera that is sending switches at once, through the producer's replaceTrack; otherwise the choice
    // applies to the next camera track.
    json SetVideoDevice(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "setVideoDevice");
        const std::string requested = RequestedDeviceId(payload);
        std::lock_guard<std::mutex> deviceLock(device_mutex_);

        const std::vector<VideoInputDevice> cameras = EnumerateVideoInputDevices();
        const VideoInputDevice* chosen = nullptr;
        if (requested.empty() || requested == "default")
        {
            chosen = cameras.empty() ? nullptr : &cameras.front();
        }
        else
        {
            chosen = FindVideoInputDevice(cameras, requested);
            if (chosen == nullptr)
            {
                throw UnityDesktopError("setVideoDevice: no camera has the id or name '" + requested +
                                        "'. listDevices gives the ids.");
            }
        }
        {
            std::lock_guard<std::mutex> lock(local_video_mutex_);
            // "" follows the first camera.
            selected_video_device_id_ = requested.empty() || requested == "default" || chosen == nullptr ? std::string() : chosen->id;
        }

        json result{
            { "deviceId", chosen != nullptr ? chosen->id : std::string() },
            { "name", chosen != nullptr ? chosen->name : std::string() },
            { "appliedToLiveTrack", false } };
        if (use_test_pattern_video_source_)
        {
            result["videoUsesTestPattern"] = true;
            return result;
        }

        mediasoupclient::Producer* producer = nullptr;
        std::shared_ptr<LocalTrackResource> previous;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (send_transport_state_)
            {
                auto iterator = send_transport_state_->active_producers.find(UnityTrackKind::Video);
                if (iterator != send_transport_state_->active_producers.end() && iterator->second &&
                    iterator->second->producer)
                {
                    producer = iterator->second->producer.get();
                    previous = iterator->second->track_resource;
                }
            }
        }
        if (producer == nullptr)
        {
            return result;
        }
        if (previous && chosen != nullptr && previous->device_id == chosen->id)
        {
            result["appliedToLiveTrack"] = true;
            return result;
        }

        std::shared_ptr<LocalTrackResource> next = CreateLocalTrackResource(UnityTrackKind::Video);
        try
        {
            producer->ReplaceTrack(next->track.get());
        }
        catch (...)
        {
            if (previous)
            {
                AttachLocalVideoSink(previous->track, previous->device_id);
            }
            throw;
        }
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (send_transport_state_)
            {
                auto iterator = send_transport_state_->active_producers.find(UnityTrackKind::Video);
                if (iterator != send_transport_state_->active_producers.end() && iterator->second &&
                    iterator->second->producer.get() == producer)
                {
                    iterator->second->track_resource = next;
                }
            }
        }
        DeviceLog("Camera switched to " + next->device_id + ".");
        previous.reset(); // the old camera closes with its last reference
        result["appliedToLiveTrack"] = true;
        return result;
    }

    // setAudioInputDevice / setAudioOutputDevice: { deviceId } (an id from listDevices, "communications"
    // (Windows' default communications device, the default) or "default" (Windows' default device)).
    // A microphone or speaker in use restarts on the new device.
    json SetAudioDevice(bool input, const std::string& payloadJson)
    {
        const char* operationName = input ? "setAudioInputDevice" : "setAudioOutputDevice";
        json payload = ParsePayloadObject(payloadJson.c_str(), operationName);
        std::string requested = RequestedDeviceId(payload);
        if (requested.empty())
        {
            requested = kAudioDeviceCommunications;
        }
        if (!owns_audio_device_module_ || !audio_device_module_)
        {
            throw UnityDesktopError(
                std::string(operationName) +
                (use_test_audio_source_ ? ": the engine sends the test tone, so it opens no audio devices."
                                        : ": the engine has no audio device module of its own."));
        }

        std::lock_guard<std::mutex> deviceLock(device_mutex_);
        bool inUse = false;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (input)
            {
                inUse = send_transport_state_ &&
                        send_transport_state_->active_producers.find(UnityTrackKind::Audio) !=
                            send_transport_state_->active_producers.end();
            }
            else
            {
                for (const auto& entry : receive_transport_states_)
                {
                    if (entry.second && entry.second->active_consumer && entry.second->active_consumer->GetKind() == "audio")
                    {
                        inUse = true;
                        break;
                    }
                }
            }
        }
        std::string error;
        std::string warning;
        std::string chosenName;
        std::string chosenId = requested;
        bool restarted = false;
        bool wasRunning = false;
        worker_thread_->Invoke<void>(
            RTC_FROM_HERE,
            [&]() { error = ApplyAudioDeviceOnWorker(input, requested, inUse, &chosenId, &chosenName, &restarted, &warning, &wasRunning); });
        if (!error.empty())
        {
            throw UnityDesktopError(std::string(operationName) + ": " + error);
        }
        // A name or part of a name is stored as the device's id, so listDevices marks it selected.
        (input ? selected_audio_input_id_ : selected_audio_output_id_) = chosenId;
        DeviceLog(std::string(input ? "Microphone" : "Speaker") + " set to " + chosenId + " (" + chosenName + ").");
        json result{ { "deviceId", chosenId }, { "name", chosenName }, { "inUse", inUse }, { "wasRunning", wasRunning }, { "restartedLiveAudio", restarted } };
        if (!warning.empty())
        {
            result["warning"] = warning;
            DeviceLog(warning);
        }
        return result;
    }

    // getLocalVideoFrameMetadata: { trackKind: "video" } -> the remote-frame metadata shape, read from the
    // engine's own camera track while it exists (from createProduceRequest for video until closeProducer).
    json GetLocalVideoFrameMetadata(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "getLocalVideoFrameMetadata");
        const std::string trackKind = OptionalString(payload, "trackKind").value_or("video");
        if (trackKind != "video")
        {
            throw UnityDesktopError("getLocalVideoFrameMetadata supports trackKind 'video' only.");
        }
        json result = local_video_renderer_->MetadataJson();
        std::lock_guard<std::mutex> lock(local_video_mutex_);
        result["trackKind"] = "video";
        result["active"] = local_video_sink_track_ != nullptr;
        result["deviceId"] = local_video_device_id_;
        return result;
    }

    int CopyLocalVideoFrame(const char* trackKind, void* destinationBuffer, int destinationCapacity) const
    {
        if (trackKind != nullptr && trackKind[0] != '\0' && std::string(trackKind) != "video")
        {
            return 0;
        }
        return local_video_renderer_->CopyLatestFrame(destinationBuffer, destinationCapacity);
    }

    void LoadDeviceRtpCapabilities(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "loadDeviceRtpCapabilities");
        const std::string roomRtpCapabilitiesJson = RequiredNonEmptyString(
            payload,
            "roomRtpCapabilitiesJson",
            "loadDeviceRtpCapabilities requires a non-empty roomRtpCapabilitiesJson payload.");

        const std::string canonicalJson = CanonicalizeJson(roomRtpCapabilitiesJson);
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (!loaded_capabilities_canonical_json_.empty())
            {
                if (loaded_capabilities_canonical_json_ == canonicalJson)
                {
                    return;
                }

                throw UnityDesktopError(
                    "MediaSFU Unity desktop backend cannot reload different router RTP capabilities on the same backend instance.");
            }
        }

        json routerCapabilities = json::parse(roomRtpCapabilitiesJson);
        KeepH264OutOfFirstPlaceWithoutEncoder(routerCapabilities);
        device_->Load(routerCapabilities, &peer_connection_options_);

        std::lock_guard<std::mutex> lock(state_mutex_);
        loaded_capabilities_canonical_json_ = canonicalJson;
    }

    json GetLoadedDeviceRtpCapabilities() const
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (loaded_capabilities_canonical_json_.empty())
        {
            throw UnityDesktopError(
                "getLoadedDeviceRtpCapabilities requires loadDeviceRtpCapabilities to succeed first.");
        }

        return json{
            { "rtpCapabilitiesJson", CanonicalizeJsonIfPossible(device_->GetRtpCapabilities().dump()) }
        };
    }

    void InitializeSendTransport(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "initializeSendTransport");
        const TransportPayload transportPayload = ParseTransportPayload(payload, "initializeSendTransport");

        std::shared_ptr<SendTransportState> previousState;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            previousState = send_transport_state_;
            send_transport_state_.reset();
        }
        if (previousState)
        {
            previousState->Close("initializeSendTransport replaced the existing transport.");
        }

        auto nextState = std::make_shared<SendTransportState>();
        nextState->transport_id = transportPayload.id;
        nextState->listener = std::make_unique<SendTransportListenerImpl>(this);
        nextState->listener->state = nextState;

        const json iceParameters = json::parse(transportPayload.ice_parameters_json);
        const json iceCandidates = json::parse(transportPayload.ice_candidates_json);
        const json dtlsParameters = json::parse(transportPayload.dtls_parameters_json);
        const json appData = ExtractAppDataFromRawPayload(transportPayload.raw_payload).value_or(json::object());

        if (transportPayload.sctp_parameters_json.has_value() &&
            !transportPayload.sctp_parameters_json->empty())
        {
            nextState->transport.reset(device_->CreateSendTransport(
                nextState->listener.get(),
                transportPayload.id,
                iceParameters,
                iceCandidates,
                dtlsParameters,
                json::parse(*transportPayload.sctp_parameters_json),
                &peer_connection_options_,
                appData));
        }
        else
        {
            nextState->transport.reset(device_->CreateSendTransport(
                nextState->listener.get(),
                transportPayload.id,
                iceParameters,
                iceCandidates,
                dtlsParameters,
                &peer_connection_options_,
                appData));
        }

        std::lock_guard<std::mutex> lock(state_mutex_);
        send_transport_state_ = nextState;
    }

    json CreateSendTransportConnectParameters()
    {
        const std::shared_ptr<SendTransportState> state = RequireSendTransportState(
            "createSendTransportConnectParameters");
        PendingConnectData connectData;

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (state->active_connect_data.has_value())
            {
                connectData = *state->active_connect_data;
            }
        }

        if (!connectData.promise)
        {
            connectData = state->pending_connect_data.Await(
                5000ms,
                "createSendTransportConnectParameters timed out waiting for desktop mediasoup connect parameters.");
            std::lock_guard<std::mutex> lock(state_mutex_);
            state->active_connect_data = connectData;
        }

        return json{ { "dtlsParametersJson", connectData.dtls_parameters_json } };
    }

    void CompleteSendTransportConnect(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "completeSendTransportConnect");
        const std::shared_ptr<SendTransportState> state = RequireSendTransportState(
            "completeSendTransportConnect");

        PendingConnectData connectData;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (state->active_connect_data.has_value())
            {
                connectData = *state->active_connect_data;
                state->active_connect_data.reset();
            }
        }

        if (!connectData.promise)
        {
            connectData = state->pending_connect_data.Await(
                5000ms,
                "completeSendTransportConnect could not find pending desktop mediasoup connect data.");
        }

        if (BoolValue(payload, "success"))
        {
            TrySetPromiseSuccess(connectData.promise);
            return;
        }

        const std::string detail = OptionalString(payload, "errorDetail").value_or("Send transport connect failed.");
        TrySetPromiseFailure(connectData.promise, detail);
    }

    json CreateProduceRequest(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "createProduceRequest");
        const UnityTrackKind trackKind = ParseTrackKindValue(payload, "trackKind", "createProduceRequest");
        const std::shared_ptr<SendTransportState> state = RequireSendTransportState("createProduceRequest");

        std::shared_ptr<PendingProduceState> pendingState = std::make_shared<PendingProduceState>();
        pendingState->track_kind = trackKind;
        pendingState->participant_name = OptionalString(payload, "participantName").value_or(
            OptionalString(payload, "localUserName").value_or(std::string()));
        pendingState->participant_is_level = OptionalString(payload, "participantIslevel").value_or(
            OptionalString(payload, "localIsLevel").value_or(std::string()));
        {
            std::lock_guard<std::mutex> deviceLock(device_mutex_);
            pendingState->track_resource = CreateLocalTrackResource(trackKind);
        }

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (state->active_producers.find(trackKind) != state->active_producers.end())
            {
                throw UnityDesktopError(
                    std::string("createProduceRequest cannot start a second ") +
                    TrackKindToMediaTag(trackKind) + " producer while one is already active.");
            }

            if (state->pending_produce_states.find(trackKind) != state->pending_produce_states.end())
            {
                throw UnityDesktopError(
                    std::string("createProduceRequest already has a pending ") +
                    TrackKindToMediaTag(trackKind) + " producer handshake.");
            }

            state->pending_produce_states[trackKind] = pendingState;
        }

        std::thread(
            [this, state, pendingState, trackKind]()
            {
                try
                {
                    auto listener = std::make_unique<ProducerListenerImpl>();
                    auto producer = std::unique_ptr<mediasoupclient::Producer>(state->transport->Produce(
                        listener.get(),
                        pendingState->track_resource->track.get(),
                        nullptr,
                        nullptr,
                        nullptr,
                        json::parse(BuildProduceAppDataJson(trackKind))));

                    {
                        std::lock_guard<std::mutex> lock(state_mutex_);
                        auto activeState = std::make_unique<ActiveProducerState>();
                        activeState->listener = std::move(listener);
                        activeState->producer = std::move(producer);
                        activeState->track_resource = pendingState->track_resource;
                        state->active_producers[trackKind] = std::move(activeState);
                    }

                    pendingState->producer_ready.Resolve(true);
                }
                catch (const std::exception& error)
                {
                    if (pendingState->track_resource)
                    {
                        DetachLocalVideoSink(pendingState->track_resource->track.get());
                    }
                    {
                        std::lock_guard<std::mutex> lock(state_mutex_);
                        auto iterator = state->pending_produce_states.find(trackKind);
                        if (iterator != state->pending_produce_states.end() &&
                            iterator->second == pendingState)
                        {
                            state->pending_produce_states.erase(iterator);
                        }
                    }

                    if (pendingState->active_produce_data.has_value())
                    {
                        TrySetPromiseFailure(pendingState->active_produce_data->promise, error.what());
                    }
                    pendingState->produce_data.Reject(error.what());
                    pendingState->producer_ready.Reject(error.what());
                }
            })
            .detach();

        PendingProduceData produceData = pendingState->produce_data.Await(
            5000ms,
            std::string("createProduceRequest timed out waiting for desktop mediasoup produce parameters for ") +
                TrackKindToMediaTag(trackKind) + ".");

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            pendingState->active_produce_data = produceData;
        }

        return json{
            { "produceRequest",
              {
                  { "kind", produceData.kind.empty() ? TrackKindExpectedNativeKind(trackKind) : produceData.kind },
                  { "rtpParametersJson", produceData.rtp_parameters_json },
                  { "appDataJson", produceData.app_data_json },
                  { "name", pendingState->participant_name },
                  { "isLevel", pendingState->participant_is_level }
              } }
        };
    }

    void BindProducer(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "bindProducer");
        const UnityTrackKind trackKind = ParseTrackKindValue(payload, "trackKind", "bindProducer");
        const std::string producerId = RequiredNonEmptyString(
            payload,
            "producerId",
            "bindProducer requires a non-empty producerId.");
        const std::shared_ptr<SendTransportState> state = RequireSendTransportState("bindProducer");

        std::shared_ptr<PendingProduceState> pendingState;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            auto iterator = state->pending_produce_states.find(trackKind);
            if (iterator == state->pending_produce_states.end())
            {
                throw UnityDesktopError(
                    std::string("bindProducer requires an in-flight ") +
                    TrackKindToMediaTag(trackKind) + " produce handshake.");
            }
            pendingState = iterator->second;
        }

        PendingProduceData produceData;
        if (pendingState->active_produce_data.has_value())
        {
            produceData = *pendingState->active_produce_data;
        }
        else
        {
            produceData = pendingState->produce_data.Await(
                5000ms,
                std::string("bindProducer could not find pending desktop mediasoup produce callback data for ") +
                    TrackKindToMediaTag(trackKind) + ".");
        }

        TrySetPromiseSuccess(produceData.promise, producerId);
        pendingState->producer_ready.Await(
            5000ms,
            std::string("bindProducer timed out waiting for desktop mediasoup producer creation for ") +
                TrackKindToMediaTag(trackKind) + ".");

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            auto iterator = state->pending_produce_states.find(trackKind);
            if (iterator != state->pending_produce_states.end() &&
                iterator->second == pendingState)
            {
                state->pending_produce_states.erase(iterator);
            }
        }
    }

    void PauseProducer(const std::string& payloadJson)
    {
        const UnityTrackKind trackKind = ParseTrackKindValue(
            ParsePayloadObject(payloadJson.c_str(), "pauseProducer"),
            "trackKind",
            "pauseProducer");
        RequireActiveProducerState(trackKind, "pauseProducer")->producer->Pause();
    }

    void ResumeProducer(const std::string& payloadJson)
    {
        const UnityTrackKind trackKind = ParseTrackKindValue(
            ParsePayloadObject(payloadJson.c_str(), "resumeProducer"),
            "trackKind",
            "resumeProducer");
        RequireActiveProducerState(trackKind, "resumeProducer")->producer->Resume();
    }

    void CloseProducer(const std::string& payloadJson)
    {
        const UnityTrackKind trackKind = ParseTrackKindValue(
            ParsePayloadObject(payloadJson.c_str(), "closeProducer"),
            "trackKind",
            "closeProducer");

        std::lock_guard<std::mutex> deviceLock(device_mutex_);
        std::unique_ptr<ActiveProducerState> activeState;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (!send_transport_state_)
            {
                throw UnityDesktopError("closeProducer requires initializeSendTransport to succeed first.");
            }

            auto iterator = send_transport_state_->active_producers.find(trackKind);
            if (iterator == send_transport_state_->active_producers.end())
            {
                throw UnityDesktopError(
                    std::string("closeProducer requires an active ") +
                    TrackKindToMediaTag(trackKind) + " producer.");
            }

            activeState = std::move(iterator->second);
            send_transport_state_->active_producers.erase(iterator);
        }

        if (activeState && activeState->producer)
        {
            activeState->producer->Close();
        }
        if (activeState && activeState->track_resource)
        {
            DetachLocalVideoSink(activeState->track_resource->track.get());
        }
    }

    void InitializeReceiveTransport(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "initializeReceiveTransport");
        const std::string remoteProducerId = ParseRemoteProducerId(payload, "initializeReceiveTransport");
        const TransportPayload transportPayload = ParseTransportPayload(payload, "initializeReceiveTransport");

        std::shared_ptr<ReceiveTransportState> previousState;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            auto iterator = receive_transport_states_.find(remoteProducerId);
            if (iterator != receive_transport_states_.end())
            {
                previousState = iterator->second;
                receive_transport_states_.erase(iterator);
            }
        }
        if (previousState)
        {
            previousState->Close();
        }

        auto nextState = std::make_shared<ReceiveTransportState>();
        nextState->remote_producer_id = remoteProducerId;
        nextState->transport_id = transportPayload.id;
        nextState->listener = std::make_unique<RecvTransportListenerImpl>(this);
        nextState->listener->state = nextState;

        const json iceParameters = json::parse(transportPayload.ice_parameters_json);
        const json iceCandidates = json::parse(transportPayload.ice_candidates_json);
        const json dtlsParameters = json::parse(transportPayload.dtls_parameters_json);
        const json appData = ExtractAppDataFromRawPayload(transportPayload.raw_payload).value_or(json::object());

        if (transportPayload.sctp_parameters_json.has_value() &&
            !transportPayload.sctp_parameters_json->empty())
        {
            nextState->transport.reset(device_->CreateRecvTransport(
                nextState->listener.get(),
                transportPayload.id,
                iceParameters,
                iceCandidates,
                dtlsParameters,
                json::parse(*transportPayload.sctp_parameters_json),
                &peer_connection_options_,
                appData));
        }
        else
        {
            nextState->transport.reset(device_->CreateRecvTransport(
                nextState->listener.get(),
                transportPayload.id,
                iceParameters,
                iceCandidates,
                dtlsParameters,
                &peer_connection_options_,
                appData));
        }

        std::lock_guard<std::mutex> lock(state_mutex_);
        receive_transport_states_[remoteProducerId] = nextState;
    }

    json CreateReceiveTransportConnectParameters(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "createReceiveTransportConnectParameters");
        const std::string remoteProducerId = ParseRemoteProducerId(payload, "createReceiveTransportConnectParameters");
        const std::shared_ptr<ReceiveTransportState> state = RequireReceiveTransportState(
            remoteProducerId,
            "createReceiveTransportConnectParameters");

        PendingConnectData connectData;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (state->active_connect_data.has_value())
            {
                connectData = *state->active_connect_data;
            }
        }

        if (!connectData.promise)
        {
            connectData = state->pending_connect_data.Await(
                5000ms,
                "createReceiveTransportConnectParameters timed out waiting for desktop mediasoup receive connect parameters.");
            std::lock_guard<std::mutex> lock(state_mutex_);
            state->active_connect_data = connectData;
        }

        return json{ { "dtlsParametersJson", connectData.dtls_parameters_json } };
    }

    void CompleteReceiveTransportConnect(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "completeReceiveTransportConnect");
        const std::string remoteProducerId = ParseRemoteProducerId(payload, "completeReceiveTransportConnect");
        const std::shared_ptr<ReceiveTransportState> state = RequireReceiveTransportState(
            remoteProducerId,
            "completeReceiveTransportConnect");

        PendingConnectData connectData;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (state->active_connect_data.has_value())
            {
                connectData = *state->active_connect_data;
                state->active_connect_data.reset();
            }
        }

        if (!connectData.promise)
        {
            connectData = state->pending_connect_data.Await(
                5000ms,
                "completeReceiveTransportConnect could not find pending desktop mediasoup receive connect data.");
        }

        if (BoolValue(payload, "success"))
        {
            TrySetPromiseSuccess(connectData.promise);
            return;
        }

        const std::string detail = OptionalString(payload, "errorDetail").value_or("Receive transport connect failed.");
        TrySetPromiseFailure(connectData.promise, detail);
    }

    void BindConsumer(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "bindConsumer");
        const std::string remoteProducerId = ParseRemoteProducerId(payload, "bindConsumer");
        const json& consumeResponse = RequireObject(
            payload,
            "consumeResponse",
            "bindConsumer requires a consumeResponse payload.");
        const std::shared_ptr<ReceiveTransportState> state = RequireReceiveTransportState(
            remoteProducerId,
            "bindConsumer");

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (state->active_consumer)
            {
                throw UnityDesktopError(
                    "bindConsumer already has an active consumer for remote producer " + remoteProducerId + ".");
            }
        }

        const std::string consumerId = RequiredNonEmptyString(
            consumeResponse,
            "consumerId",
            "bindConsumer requires a non-empty consumeResponse.consumerId.");
        const std::string producerId = OptionalString(consumeResponse, "producerId").value_or(remoteProducerId);
        std::string kind = RequiredNonEmptyString(
            consumeResponse,
            "kind",
            "bindConsumer requires a non-empty consumeResponse.kind.");
        const std::string rtpParametersJson = RequiredNonEmptyString(
            consumeResponse,
            "rtpParametersJson",
            "bindConsumer requires a non-empty consumeResponse.rtpParametersJson.");

        for (char& character : kind)
        {
            character = static_cast<char>(tolower(character));
        }

        json rtpParameters = json::parse(rtpParametersJson);
        auto consumerListener = std::make_unique<ConsumerListenerImpl>();
        std::unique_ptr<mediasoupclient::Consumer> consumer;
        consumer.reset(state->transport->Consume(
            consumerListener.get(),
            consumerId,
            producerId,
            kind,
            &rtpParameters,
            json::object()));

        std::shared_ptr<RemoteVideoFrameRenderer> renderer;
        if (kind == "video" && consumer->GetTrack() != nullptr)
        {
            auto* videoTrack = dynamic_cast<webrtc::VideoTrackInterface*>(consumer->GetTrack());
            if (videoTrack != nullptr)
            {
                renderer = std::make_shared<RemoteVideoFrameRenderer>();
                videoTrack->AddOrUpdateSink(renderer.get(), rtc::VideoSinkWants());
            }
        }

        std::scoped_lock lock(state_mutex_, state->consumer_mutex);
        state->consumer_listener = std::move(consumerListener);
        state->active_consumer = std::move(consumer);
        state->video_renderer = renderer;
    }

    json GetRemoteVideoFrameMetadata(const std::string& payloadJson) const
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "getRemoteVideoFrameMetadata");
        const std::string lookupId = RequiredNonEmptyString(
            payload,
            "remoteProducerId",
            "getRemoteVideoFrameMetadata requires a non-empty remoteProducerId.");
        // Stats cost a round trip to the signaling thread, so callers that poll every frame leave them out.
        const bool includeStats = BoolValue(payload, "includeStats");

        std::shared_ptr<ReceiveTransportState> state;
        std::shared_ptr<RemoteVideoFrameRenderer> renderer;
        std::string resolvedBy = "none";
        std::string remoteProducerId;
        std::string consumerId;
        std::string trackId;
        std::string consumerKind;
        bool rendererAttached = false;
        bool consumerPaused = false;
        std::string connectionState;
        std::string consumerStatsJson;

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            const auto resolution = ResolveReceiveTransportStateLocked(lookupId);
            if (!resolution.has_value())
            {
                return json{
                    { "available", false },
                    { "resolvedBy", "none" },
                    { "remoteProducerId", "" },
                    { "consumerId", "" },
                    { "trackId", "" },
                    { "consumerKind", "" },
                    { "rendererAttached", false },
                    { "consumerPaused", false },
                    { "connectionState", "" },
                    { "consumerStatsJson", "" }
                };
            }

            state = resolution->state;
            resolvedBy = resolution->resolved_by;
            renderer = state->video_renderer;
            rendererAttached = renderer != nullptr;
            remoteProducerId = state->remote_producer_id;
            connectionState = state->connection_state;

            if (state->active_consumer)
            {
                consumerId = state->active_consumer->GetId();
                consumerKind = state->active_consumer->GetKind();
                consumerPaused = state->active_consumer->IsPaused();
                if (state->active_consumer->GetTrack() != nullptr)
                {
                    trackId = state->active_consumer->GetTrack()->id();
                }
            }
        }

        // Outside state_mutex_: GetStats waits for the signaling thread, whose callbacks take state_mutex_.
        if (includeStats && state)
        {
            std::lock_guard<std::mutex> consumerLock(state->consumer_mutex);
            if (state->active_consumer)
            {
                try
                {
                    consumerStatsJson = state->active_consumer->GetStats().dump();
                }
                catch (const std::exception& error)
                {
                    consumerStatsJson = json{ { "statsError", error.what() } }.dump();
                }
            }
        }

        json metadata = renderer ? renderer->MetadataJson() : json{ { "available", false } };
        metadata["resolvedBy"] = resolvedBy;
        metadata["remoteProducerId"] = remoteProducerId;
        metadata["consumerId"] = consumerId;
        metadata["trackId"] = trackId;
        metadata["consumerKind"] = consumerKind;
        metadata["rendererAttached"] = rendererAttached;
        metadata["consumerPaused"] = consumerPaused;
        metadata["connectionState"] = connectionState;
        metadata["consumerStatsJson"] = consumerStatsJson;
        return metadata;
    }

    int CopyRemoteVideoFrame(
        const std::string& lookupId,
        void* destinationBuffer,
        int destinationCapacity) const
    {
        std::shared_ptr<RemoteVideoFrameRenderer> renderer;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            const auto resolution = ResolveReceiveTransportStateLocked(lookupId);
            if (!resolution.has_value())
            {
                return 0;
            }

            renderer = resolution->state->video_renderer;
        }

        if (!renderer)
        {
            return 0;
        }

        return renderer->CopyLatestFrame(destinationBuffer, destinationCapacity);
    }

    void CloseConsumer(const std::string& payloadJson)
    {
        json payload = ParsePayloadObject(payloadJson.c_str(), "closeConsumer");
        const std::string remoteProducerId = RequiredNonEmptyString(
            payload,
            "remoteProducerId",
            "closeConsumer requires a non-empty remoteProducerId.");

        std::shared_ptr<ReceiveTransportState> state;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            auto iterator = receive_transport_states_.find(remoteProducerId);
            if (iterator != receive_transport_states_.end())
            {
                state = iterator->second;
                receive_transport_states_.erase(iterator);
            }
        }

        if (state)
        {
            state->Close();
        }
    }

    PendingConnectData RegisterSendConnectData(
        const std::shared_ptr<SendTransportState>& state,
        const json& dtlsParameters)
    {
        PendingConnectData data;
        data.dtls_parameters_json = CanonicalizeJsonIfPossible(dtlsParameters.dump());
        data.promise = std::make_shared<std::promise<void>>();

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            state->active_connect_data = data;
        }
        state->pending_connect_data.Resolve(data);
        return data;
    }

    PendingConnectData RegisterReceiveConnectData(
        const std::shared_ptr<ReceiveTransportState>& state,
        const json& dtlsParameters)
    {
        PendingConnectData data;
        data.dtls_parameters_json = CanonicalizeJsonIfPossible(dtlsParameters.dump());
        data.promise = std::make_shared<std::promise<void>>();

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            state->active_connect_data = data;
        }
        state->pending_connect_data.Resolve(data);
        return data;
    }

    PendingProduceData RegisterProduceData(
        const std::shared_ptr<SendTransportState>& state,
        const std::string& kind,
        const json& rtpParameters,
        const json& appData)
    {
        const std::string appDataJson = appData.is_null() ? std::string() : appData.dump();
        const UnityTrackKind trackKind = ResolveTrackKind(kind, appDataJson);

        std::shared_ptr<PendingProduceState> pendingState;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            auto iterator = state->pending_produce_states.find(trackKind);
            if (iterator == state->pending_produce_states.end())
            {
                throw UnityDesktopError(
                    std::string("createProduceRequest could not find pending produce callback data for ") +
                    TrackKindToMediaTag(trackKind) + ".");
            }
            pendingState = iterator->second;
        }

        PendingProduceData data;
        data.kind = kind.empty() ? TrackKindExpectedNativeKind(trackKind) : kind;
        data.rtp_parameters_json = CanonicalizeJsonIfPossible(rtpParameters.dump());
        data.app_data_json = appDataJson;
        data.promise = std::make_shared<std::promise<std::string>>();

        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            pendingState->active_produce_data = data;
        }
        pendingState->produce_data.Resolve(data);
        return data;
    }

    void OnSendConnectionStateChange(
        const std::shared_ptr<SendTransportState>& state,
        const std::string& connectionState)
    {
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            state->connection_state = connectionState;
        }

        if (connectionState == "failed" || connectionState == "closed")
        {
            std::optional<PendingConnectData> activeConnectData;
            {
                std::lock_guard<std::mutex> lock(state_mutex_);
                activeConnectData = state->active_connect_data;
            }

            if (activeConnectData.has_value())
            {
                TrySetPromiseFailure(
                    activeConnectData->promise,
                    "Send transport " + state->transport_id + " entered " + connectionState +
                        " before connect completion.");
            }

            state->pending_connect_data.Reject(
                "Send transport " + state->transport_id + " entered " + connectionState +
                " before connect completion.");
        }
    }

    void OnReceiveConnectionStateChange(
        const std::shared_ptr<ReceiveTransportState>& state,
        const std::string& connectionState)
    {
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            state->connection_state = connectionState;
        }

        if (connectionState == "failed" || connectionState == "closed")
        {
            std::optional<PendingConnectData> activeConnectData;
            {
                std::lock_guard<std::mutex> lock(state_mutex_);
                activeConnectData = state->active_connect_data;
            }

            if (activeConnectData.has_value())
            {
                TrySetPromiseFailure(
                    activeConnectData->promise,
                    "Receive transport " + state->transport_id + " for remote producer " +
                        state->remote_producer_id + " entered " + connectionState +
                        " before connect completion.");
            }

            state->pending_connect_data.Reject(
                "Receive transport " + state->transport_id + " for remote producer " +
                state->remote_producer_id + " entered " + connectionState +
                " before connect completion.");
        }
    }

private:
    struct ReceiveLookupResolution
    {
        std::shared_ptr<ReceiveTransportState> state;
        std::string resolved_by;
    };

    std::shared_ptr<SendTransportState> RequireSendTransportState(const char* operationName) const
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (!send_transport_state_)
        {
            throw UnityDesktopError(
                std::string(operationName) + " requires initializeSendTransport to succeed first.");
        }

        return send_transport_state_;
    }

    std::shared_ptr<ReceiveTransportState> RequireReceiveTransportState(
        const std::string& remoteProducerId,
        const char* operationName) const
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        auto iterator = receive_transport_states_.find(remoteProducerId);
        if (iterator == receive_transport_states_.end())
        {
            throw UnityDesktopError(
                std::string(operationName) +
                " requires initializeReceiveTransport to succeed first for remote producer " +
                remoteProducerId + ".");
        }

        return iterator->second;
    }

    ActiveProducerState* RequireActiveProducerState(
        UnityTrackKind trackKind,
        const char* operationName) const
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (!send_transport_state_)
        {
            throw UnityDesktopError(
                std::string(operationName) + " requires initializeSendTransport to succeed first.");
        }

        auto iterator = send_transport_state_->active_producers.find(trackKind);
        if (iterator == send_transport_state_->active_producers.end())
        {
            throw UnityDesktopError(
                std::string(operationName) + " requires an active " +
                TrackKindToMediaTag(trackKind) + " producer.");
        }

        return iterator->second.get();
    }

    std::string ParseRemoteProducerId(const json& payload, const char* operationName) const
    {
        const json& remoteProducer = RequireObject(
            payload,
            "remoteProducer",
            (std::string(operationName) + " requires a remoteProducer with a non-empty producerId.").c_str());
        return RequiredNonEmptyString(
            remoteProducer,
            "producerId",
            (std::string(operationName) + " requires a remoteProducer with a non-empty producerId.").c_str());
    }

    std::shared_ptr<LocalTrackResource> CreateLocalTrackResource(UnityTrackKind trackKind)
    {
        const uint64_t nextTrackId = next_track_id_.fetch_add(1);
        auto resource = std::make_shared<LocalTrackResource>();

        switch (trackKind)
        {
            case UnityTrackKind::Audio:
            {
                cricket::AudioOptions audioOptions;
                resource->audio_source = factory_->CreateAudioSource(audioOptions);
                if (!resource->audio_source)
                {
                    throw UnityDesktopError(
                        "MediaSFU Unity desktop backend could not create an audio source.");
                }

                resource->track = factory_->CreateAudioTrack(
                    "mediasfu_unity_audio_" + std::to_string(nextTrackId),
                    resource->audio_source.get());
                break;
            }

            case UnityTrackKind::Video:
            {
                if (use_test_pattern_video_source_)
                {
                    resource->video_source = TestPatternTrackSource::Create(1280, 720, 30);
                    resource->device_id = "testPattern";
                }
                else
                {
                    const std::vector<VideoInputDevice> cameras = EnumerateVideoInputDevices();
                    std::string selected;
                    {
                        std::lock_guard<std::mutex> lock(local_video_mutex_);
                        selected = selected_video_device_id_;
                    }
                    const VideoInputDevice* camera = selected.empty() ? nullptr : FindVideoInputDevice(cameras, selected);
                    if (!selected.empty() && camera == nullptr)
                    {
                        DeviceLog("The chosen camera " + selected + " is gone; using the first camera.");
                    }
                    if (camera == nullptr && !cameras.empty())
                    {
                        camera = &cameras.front();
                    }
                    resource->device_id = camera != nullptr ? camera->id : std::string();
                    resource->video_source = CapturerTrackSource::Create(1280, 720, 30, camera != nullptr ? camera->index : 0);
                }
                if (!resource->video_source)
                {
                    throw UnityDesktopError(
                        "MediaSFU Unity desktop backend could not start the camera capturer.");
                }

                resource->track = factory_->CreateVideoTrack(
                    "mediasfu_unity_video_" + std::to_string(nextTrackId),
                    resource->video_source.get());
                if (resource->track)
                {
                    AttachLocalVideoSink(resource->track, resource->device_id);
                }
                break;
            }

            case UnityTrackKind::Screen:
                throw UnityDesktopError(
                    "MediaSFU Unity desktop backend does not yet support screen-share capture.");

            case UnityTrackKind::Whiteboard:
                throw UnityDesktopError(
                    "MediaSFU Unity desktop backend does not yet support whiteboard track production.");
        }

        if (!resource->track)
        {
            throw UnityDesktopError(
                std::string("MediaSFU Unity desktop backend could not create a local ") +
                TrackKindToMediaTag(trackKind) + " track.");
        }

        return resource;
    }

    std::optional<ReceiveLookupResolution> ResolveReceiveTransportStateLocked(
        const std::string& lookupId) const
    {
        auto directIterator = receive_transport_states_.find(lookupId);
        if (directIterator != receive_transport_states_.end())
        {
            return ReceiveLookupResolution{ directIterator->second, "remoteProducerId" };
        }

        for (const auto& entry : receive_transport_states_)
        {
            const std::shared_ptr<ReceiveTransportState>& state = entry.second;
            if (state->active_consumer && state->active_consumer->GetId() == lookupId)
            {
                return ReceiveLookupResolution{ state, "consumerId" };
            }
        }

        for (const auto& entry : receive_transport_states_)
        {
            const std::shared_ptr<ReceiveTransportState>& state = entry.second;
            if (state->active_consumer &&
                state->active_consumer->GetTrack() != nullptr &&
                state->active_consumer->GetTrack()->id() == lookupId)
            {
                return ReceiveLookupResolution{ state, "trackId" };
            }
        }

        return std::nullopt;
    }

    std::string SelectedVideoDeviceIdLocked(const std::vector<VideoInputDevice>& cameras) const
    {
        std::string selected;
        {
            std::lock_guard<std::mutex> lock(local_video_mutex_);
            selected = selected_video_device_id_;
        }
        const VideoInputDevice* camera = selected.empty() ? nullptr : FindVideoInputDevice(cameras, selected);
        if (camera == nullptr && !cameras.empty())
        {
            camera = &cameras.front();
        }
        return camera != nullptr ? camera->id : std::string();
    }

    AudioDeviceList EnumerateAudioDevices(bool input) const
    {
        if (!owns_audio_device_module_ || !audio_device_module_)
        {
            return AudioDeviceList{};
        }
        return worker_thread_->Invoke<AudioDeviceList>(
            RTC_FROM_HERE,
            [&]() { return EnumerateAudioDevicesOnWorker(input); });
    }

    // Runs on the worker thread. Returns an error, or "" when the device is in use.
    // inUse: the call has an audio producer (input) or an audio consumer (output), so the device should run even
    // if the previous one never started (Camo's microphone, for one, opens but does not record without its app).
    std::string ApplyAudioDeviceOnWorker(
        bool input,
        const std::string& requested,
        bool inUse,
        std::string* idOut,
        std::string* nameOut,
        bool* restartedOut,
        std::string* warningOut,
        bool* wasRunningOut)
    {
        webrtc::AudioDeviceModule* adm = audio_device_module_.get();
        enum class Choice { Index, Communications, Default } choice = Choice::Index;
        uint16_t index = 0;
        const AudioDeviceList list = EnumerateAudioDevicesOnWorker(input);
        if (requested == kAudioDeviceCommunications)
        {
            choice = Choice::Communications;
            *nameOut = list.communications_name;
        }
        else if (requested == kAudioDeviceDefault)
        {
            choice = Choice::Default;
            *nameOut = "Windows default device";
        }
        else
        {
            const AudioDeviceEntry* found = nullptr;
            for (const AudioDeviceEntry& device : list.devices)
            {
                if (device.id == requested || device.name == requested)
                {
                    found = &device;
                    break;
                }
            }
            const std::string needle = LowerAscii(requested);
            for (const AudioDeviceEntry& device : list.devices)
            {
                if (found == nullptr && LowerAscii(device.name).find(needle) != std::string::npos)
                {
                    found = &device;
                }
            }
            if (found == nullptr)
            {
                return "no " + std::string(input ? "microphone" : "speaker") + " has the id or name '" + requested +
                       "'. listDevices gives the ids.";
            }
            index = found->index;
            *idOut = found->id;
            *nameOut = found->name;
        }

        const auto select = [&](Choice which) -> int32_t
        {
#if defined(_WIN32)
            if (which == Choice::Communications)
            {
                return input ? adm->SetRecordingDevice(webrtc::AudioDeviceModule::kDefaultCommunicationDevice)
                             : adm->SetPlayoutDevice(webrtc::AudioDeviceModule::kDefaultCommunicationDevice);
            }
            if (which == Choice::Default)
            {
                return input ? adm->SetRecordingDevice(webrtc::AudioDeviceModule::kDefaultDevice)
                             : adm->SetPlayoutDevice(webrtc::AudioDeviceModule::kDefaultDevice);
            }
#else
            if (which != Choice::Index)
            {
                return input ? adm->SetRecordingDevice(static_cast<uint16_t>(0)) : adm->SetPlayoutDevice(static_cast<uint16_t>(0));
            }
#endif
            return input ? adm->SetRecordingDevice(index) : adm->SetPlayoutDevice(index);
        };

        // Windows refuses a new device while the stream is initialised: stop, switch, then start again.
        const bool wasActive = input ? adm->Recording() : adm->Playing();
        *wasRunningOut = wasActive;
        const bool active = wasActive || inUse;
        const bool initialized = (input ? adm->RecordingIsInitialized() : adm->PlayoutIsInitialized()) || inUse;
        if (initialized)
        {
            if (input)
            {
                adm->StopRecording();
            }
            else
            {
                adm->StopPlayout();
            }
        }

        std::string error;
        if (select(choice) != 0)
        {
            error = "Windows would not open " + *nameOut + "; the default communications device is in use instead.";
            select(Choice::Communications);
        }

        bool stereo = false;
        if (input)
        {
            adm->InitMicrophone();
            if (adm->StereoRecordingIsAvailable(&stereo) == 0)
            {
                adm->SetStereoRecording(stereo);
            }
        }
        else
        {
            adm->InitSpeaker();
            if (adm->StereoPlayoutIsAvailable(&stereo) == 0)
            {
                adm->SetStereoPlayout(stereo);
            }
        }

        int32_t initResult = 0;
        if (initialized)
        {
            initResult = input ? adm->InitRecording() : adm->InitPlayout();
        }
        if (active)
        {
            const int32_t started = input ? adm->StartRecording() : adm->StartPlayout();
            *restartedOut = started == 0 && (input ? adm->Recording() : adm->Playing());
            if (!*restartedOut)
            {
                *warningOut = "Windows opened " + *nameOut + " but it does not " + (input ? "record" : "play") +
                              " (init " + std::to_string(initResult) + ", start " + std::to_string(started) +
                              ", was " + (wasActive ? "running" : "idle") + ", initialised " +
                              ((input ? adm->RecordingIsInitialized() : adm->PlayoutIsInitialized()) ? "yes" : "no") + ").";
            }
        }
        return error;
    }

    AudioDeviceList EnumerateAudioDevicesOnWorker(bool input) const
    {
        AudioDeviceList list;
        webrtc::AudioDeviceModule* adm = audio_device_module_.get();
        const int16_t count = input ? adm->RecordingDevices() : adm->PlayoutDevices();
        for (int16_t index = 0; index < count; ++index)
        {
            char name[webrtc::kAdmMaxDeviceNameSize] = {};
            char guid[webrtc::kAdmMaxGuidSize] = {};
            if ((input ? adm->RecordingDeviceName(static_cast<uint16_t>(index), name, guid)
                       : adm->PlayoutDeviceName(static_cast<uint16_t>(index), name, guid)) == 0)
            {
                list.devices.push_back(AudioDeviceEntry{ guid[0] != '\0' ? guid : name, name, static_cast<uint16_t>(index) });
            }
        }
#if defined(_WIN32)
        char name[webrtc::kAdmMaxDeviceNameSize] = {};
        char guid[webrtc::kAdmMaxGuidSize] = {};
        const uint16_t communications = static_cast<uint16_t>(-1);
        if ((input ? adm->RecordingDeviceName(communications, name, guid)
                   : adm->PlayoutDeviceName(communications, name, guid)) == 0)
        {
            list.communications_id = guid;
            list.communications_name = name;
        }
#endif
        return list;
    }

    // The self-view follows the engine's current camera track.
    void AttachLocalVideoSink(const rtc::scoped_refptr<webrtc::MediaStreamTrackInterface>& track, const std::string& deviceId = std::string())
    {
        if (!track || track->kind() != webrtc::MediaStreamTrackInterface::kVideoKind)
        {
            return;
        }
        auto* videoTrack = static_cast<webrtc::VideoTrackInterface*>(track.get());
        std::lock_guard<std::mutex> lock(local_video_mutex_);
        if (local_video_sink_track_.get() == videoTrack)
        {
            return;
        }
        if (local_video_sink_track_)
        {
            local_video_sink_track_->RemoveSink(local_video_renderer_.get());
        }
        local_video_sink_track_ = rtc::scoped_refptr<webrtc::VideoTrackInterface>(videoTrack);
        if (!deviceId.empty())
        {
            local_video_device_id_ = deviceId;
        }
        videoTrack->AddOrUpdateSink(local_video_renderer_.get(), rtc::VideoSinkWants());
    }

    // nullptr detaches whatever track has the sink; otherwise only that track.
    void DetachLocalVideoSink(const webrtc::MediaStreamTrackInterface* track)
    {
        std::lock_guard<std::mutex> lock(local_video_mutex_);
        if (!local_video_sink_track_ ||
            (track != nullptr && static_cast<const webrtc::MediaStreamTrackInterface*>(local_video_sink_track_.get()) != track))
        {
            return;
        }
        local_video_sink_track_->RemoveSink(local_video_renderer_.get());
        local_video_sink_track_ = nullptr;
        local_video_device_id_.clear();
        local_video_renderer_->Clear();
    }

    mutable std::mutex state_mutex_;
    // Serialises device operations, camera track creation and closeProducer. Taken before state_mutex_.
    std::mutex device_mutex_;
    mutable std::mutex local_video_mutex_;
    std::shared_ptr<RemoteVideoFrameRenderer> local_video_renderer_{ std::make_shared<RemoteVideoFrameRenderer>() };
    rtc::scoped_refptr<webrtc::VideoTrackInterface> local_video_sink_track_;
    std::string local_video_device_id_;
    std::string selected_video_device_id_;
    std::string selected_audio_input_id_{ kAudioDeviceCommunications };
    std::string selected_audio_output_id_{ kAudioDeviceCommunications };
    std::unique_ptr<webrtc::TaskQueueFactory> adm_task_queue_factory_;
    bool owns_audio_device_module_{ false };
    std::unique_ptr<rtc::Thread> network_thread_;
    std::unique_ptr<rtc::Thread> worker_thread_;
    std::unique_ptr<rtc::Thread> signaling_thread_;
    rtc::scoped_refptr<webrtc::PeerConnectionFactoryInterface> factory_;
    rtc::scoped_refptr<webrtc::AudioDeviceModule> audio_device_module_;
    mediasoupclient::PeerConnection::Options peer_connection_options_;
    std::unique_ptr<mediasoupclient::Device> device_;
    bool use_test_pattern_video_source_{ false };
    bool use_test_audio_source_{ false };
    std::string loaded_capabilities_canonical_json_;
    std::shared_ptr<SendTransportState> send_transport_state_;
    std::map<std::string, std::shared_ptr<ReceiveTransportState>> receive_transport_states_;
    std::atomic<uint64_t> next_track_id_{ 1 };
};

std::future<void> SendTransportListenerImpl::OnConnect(
    mediasoupclient::Transport* /*transport*/,
    const json& dtlsParameters)
{
    const std::shared_ptr<SendTransportState> sharedState = state.lock();
    if (!sharedState)
    {
        std::promise<void> promise;
        promise.set_exception(
            std::make_exception_ptr(UnityDesktopError("Send transport state is no longer available.")));
        return promise.get_future();
    }

    PendingConnectData data = engine_->RegisterSendConnectData(sharedState, dtlsParameters);
    return data.promise->get_future();
}

void SendTransportListenerImpl::OnConnectionStateChange(
    mediasoupclient::Transport* /*transport*/,
    const std::string& connectionState)
{
    const std::shared_ptr<SendTransportState> sharedState = state.lock();
    if (sharedState)
    {
        engine_->OnSendConnectionStateChange(sharedState, connectionState);
    }
}

std::future<std::string> SendTransportListenerImpl::OnProduce(
    mediasoupclient::SendTransport* /*transport*/,
    const std::string& kind,
    json rtpParameters,
    const json& appData)
{
    const std::shared_ptr<SendTransportState> sharedState = state.lock();
    if (!sharedState)
    {
        std::promise<std::string> promise;
        promise.set_exception(
            std::make_exception_ptr(UnityDesktopError("Send transport state is no longer available.")));
        return promise.get_future();
    }

    PendingProduceData data = engine_->RegisterProduceData(sharedState, kind, rtpParameters, appData);
    return data.promise->get_future();
}

std::future<void> RecvTransportListenerImpl::OnConnect(
    mediasoupclient::Transport* /*transport*/,
    const json& dtlsParameters)
{
    const std::shared_ptr<ReceiveTransportState> sharedState = state.lock();
    if (!sharedState)
    {
        std::promise<void> promise;
        promise.set_exception(
            std::make_exception_ptr(UnityDesktopError("Receive transport state is no longer available.")));
        return promise.get_future();
    }

    PendingConnectData data = engine_->RegisterReceiveConnectData(sharedState, dtlsParameters);
    return data.promise->get_future();
}

void RecvTransportListenerImpl::OnConnectionStateChange(
    mediasoupclient::Transport* /*transport*/,
    const std::string& connectionState)
{
    const std::shared_ptr<ReceiveTransportState> sharedState = state.lock();
    if (sharedState)
    {
        engine_->OnReceiveConnectionStateChange(sharedState, connectionState);
    }
}

void* DesktopBackendCreateEngine(
    void* /*installContext*/,
    const char* createPayloadJson,
    char** errorDetailOut)
{
    if (errorDetailOut)
    {
        *errorDetailOut = nullptr;
    }

    try
    {
        return new UnityDesktopEngine(createPayloadJson != nullptr ? createPayloadJson : "");
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return nullptr;
    }
}

void DesktopBackendDestroyEngine(void* /*installContext*/, void* backendEngine)
{
    // Called straight from managed code: never let a C++ exception cross back into the host.
    try
    {
        delete static_cast<UnityDesktopEngine*>(backendEngine);
    }
    catch (...)
    {
    }
}

int DesktopBackendLoadDeviceRtpCapabilities(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->LoadDeviceRtpCapabilities(
            payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

int DesktopBackendInitializeSendTransport(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->InitializeSendTransport(
            payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

char* DesktopBackendCreateSendTransportConnectParameters(
    void* /*installContext*/,
    void* backendEngine,
    const char* /*payloadJson*/,
    char** errorDetailOut)
{
    try
    {
        return MediaSfuUnityDuplicateString(
            static_cast<UnityDesktopEngine*>(backendEngine)
                ->CreateSendTransportConnectParameters()
                .dump()
                .c_str());
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return nullptr;
    }
}

char* DesktopBackendGetLoadedDeviceRtpCapabilities(
    void* /*installContext*/,
    void* backendEngine,
    const char* /*payloadJson*/,
    char** errorDetailOut)
{
    try
    {
        return MediaSfuUnityDuplicateString(
            static_cast<UnityDesktopEngine*>(backendEngine)
                ->GetLoadedDeviceRtpCapabilities()
                .dump()
                .c_str());
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return nullptr;
    }
}

int DesktopBackendCompleteSendTransportConnect(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->CompleteSendTransportConnect(
            payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

char* DesktopBackendCreateProduceRequest(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        return MediaSfuUnityDuplicateString(
            static_cast<UnityDesktopEngine*>(backendEngine)
                ->CreateProduceRequest(payloadJson != nullptr ? payloadJson : "")
                .dump()
                .c_str());
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return nullptr;
    }
}

int DesktopBackendBindProducer(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->BindProducer(payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

int DesktopBackendPauseProducer(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->PauseProducer(payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

int DesktopBackendResumeProducer(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->ResumeProducer(payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

int DesktopBackendCloseProducer(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->CloseProducer(payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

int DesktopBackendInitializeReceiveTransport(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->InitializeReceiveTransport(
            payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

char* DesktopBackendCreateReceiveTransportConnectParameters(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        return MediaSfuUnityDuplicateString(
            static_cast<UnityDesktopEngine*>(backendEngine)
                ->CreateReceiveTransportConnectParameters(payloadJson != nullptr ? payloadJson : "")
                .dump()
                .c_str());
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return nullptr;
    }
}

int DesktopBackendCompleteReceiveTransportConnect(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->CompleteReceiveTransportConnect(
            payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

int DesktopBackendBindConsumer(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->BindConsumer(payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

char* DesktopBackendGetRemoteVideoFrameMetadata(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        return MediaSfuUnityDuplicateString(
            static_cast<UnityDesktopEngine*>(backendEngine)
                ->GetRemoteVideoFrameMetadata(payloadJson != nullptr ? payloadJson : "")
                .dump()
                .c_str());
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return nullptr;
    }
}

int DesktopBackendCloseConsumer(
    void* /*installContext*/,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    try
    {
        static_cast<UnityDesktopEngine*>(backendEngine)->CloseConsumer(payloadJson != nullptr ? payloadJson : "");
        return 1;
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return 0;
    }
}

char* DesktopBackendDescribeBackend(
    void* /*installContext*/,
    void* backendEngine,
    const char* /*payloadJson*/,
    char** errorDetailOut)
{
    try
    {
        return MediaSfuUnityDuplicateString(
            static_cast<UnityDesktopEngine*>(backendEngine)->DescribeBackend().dump().c_str());
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return nullptr;
    }
}

int DesktopBackendCopyRemoteVideoFrame(
    void* /*installContext*/,
    void* backendEngine,
    const char* remoteProducerId,
    void* destinationBuffer,
    int destinationCapacity)
{
    if (backendEngine == nullptr || remoteProducerId == nullptr || remoteProducerId[0] == '\0')
    {
        return 0;
    }

    return static_cast<UnityDesktopEngine*>(backendEngine)->CopyRemoteVideoFrame(
        remoteProducerId,
        destinationBuffer,
        destinationCapacity);
}

template <typename Operation>
char* DesktopBackendJsonCall(void* backendEngine, char** errorDetailOut, Operation operation)
{
    try
    {
        if (backendEngine == nullptr)
        {
            throw UnityDesktopError("MediaSFU Unity desktop backend has no engine.");
        }
        return MediaSfuUnityDuplicateString(operation(static_cast<UnityDesktopEngine*>(backendEngine)).dump().c_str());
    }
    catch (const std::exception& error)
    {
        if (errorDetailOut)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString(error.what());
        }
        return nullptr;
    }
}

char* DesktopBackendListDevices(void* /*installContext*/, void* backendEngine, const char* payloadJson, char** errorDetailOut)
{
    const std::string payload = payloadJson != nullptr ? payloadJson : "";
    return DesktopBackendJsonCall(backendEngine, errorDetailOut, [&](UnityDesktopEngine* engine) { return engine->ListDevices(payload); });
}

char* DesktopBackendSetVideoDevice(void* /*installContext*/, void* backendEngine, const char* payloadJson, char** errorDetailOut)
{
    const std::string payload = payloadJson != nullptr ? payloadJson : "";
    return DesktopBackendJsonCall(backendEngine, errorDetailOut, [&](UnityDesktopEngine* engine) { return engine->SetVideoDevice(payload); });
}

char* DesktopBackendSetAudioInputDevice(void* /*installContext*/, void* backendEngine, const char* payloadJson, char** errorDetailOut)
{
    const std::string payload = payloadJson != nullptr ? payloadJson : "";
    return DesktopBackendJsonCall(backendEngine, errorDetailOut, [&](UnityDesktopEngine* engine) { return engine->SetAudioDevice(true, payload); });
}

char* DesktopBackendSetAudioOutputDevice(void* /*installContext*/, void* backendEngine, const char* payloadJson, char** errorDetailOut)
{
    const std::string payload = payloadJson != nullptr ? payloadJson : "";
    return DesktopBackendJsonCall(backendEngine, errorDetailOut, [&](UnityDesktopEngine* engine) { return engine->SetAudioDevice(false, payload); });
}

char* DesktopBackendGetLocalVideoFrameMetadata(void* /*installContext*/, void* backendEngine, const char* payloadJson, char** errorDetailOut)
{
    const std::string payload = payloadJson != nullptr ? payloadJson : "";
    return DesktopBackendJsonCall(backendEngine, errorDetailOut, [&](UnityDesktopEngine* engine) { return engine->GetLocalVideoFrameMetadata(payload); });
}

int DesktopBackendCopyLocalVideoFrame(
    void* /*installContext*/,
    void* backendEngine,
    const char* trackKind,
    void* destinationBuffer,
    int destinationCapacity)
{
    if (backendEngine == nullptr)
    {
        return 0;
    }
    return static_cast<UnityDesktopEngine*>(backendEngine)->CopyLocalVideoFrame(trackKind, destinationBuffer, destinationCapacity);
}

const char* DesktopBackendDescribe(void* /*installContext*/)
{
    return "MediaSFU Unity desktop mediasoup backend";
}

const MediaSfuUnityOperationBackend kDesktopBackend = {
    DesktopBackendCreateEngine,
    DesktopBackendDestroyEngine,
    DesktopBackendLoadDeviceRtpCapabilities,
    DesktopBackendGetLoadedDeviceRtpCapabilities,
    DesktopBackendInitializeSendTransport,
    DesktopBackendCreateSendTransportConnectParameters,
    DesktopBackendCompleteSendTransportConnect,
    DesktopBackendCreateProduceRequest,
    DesktopBackendBindProducer,
    DesktopBackendPauseProducer,
    DesktopBackendResumeProducer,
    DesktopBackendCloseProducer,
    DesktopBackendInitializeReceiveTransport,
    DesktopBackendCreateReceiveTransportConnectParameters,
    DesktopBackendCompleteReceiveTransportConnect,
    DesktopBackendBindConsumer,
    DesktopBackendCloseConsumer,
    DesktopBackendDescribe,
    DesktopBackendDescribeBackend,
    DesktopBackendGetRemoteVideoFrameMetadata,
    DesktopBackendCopyRemoteVideoFrame,
    DesktopBackendListDevices,
    DesktopBackendSetVideoDevice,
    DesktopBackendSetAudioInputDevice,
    DesktopBackendSetAudioOutputDevice,
    DesktopBackendGetLocalVideoFrameMetadata,
    DesktopBackendCopyLocalVideoFrame
};

struct DesktopBackendInstaller
{
    DesktopBackendInstaller()
    {
        MediaSfuUnityInstallOperationBackend(&kDesktopBackend, nullptr);
    }

    ~DesktopBackendInstaller()
    {
        MediaSfuUnityResetWebRtcBackend();
    }
};

DesktopBackendInstaller g_desktop_backend_installer;
} // namespace
