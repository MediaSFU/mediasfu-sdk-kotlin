// H264 encoding through Windows Media Foundation. See the header for why.

#include "MediaSfuUnityMfH264Encoder.h"
#include "MediaSfuUnityMfCommon.h"
#include "MediaSfuUnityMfH264Decoder.h"

#include <codecapi.h>
#include <mferror.h>
#include <strmif.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "absl/types/optional.h"
#include "api/video/encoded_image.h"
#include "api/video/i420_buffer.h"
#include "api/video/video_frame.h"
#include "api/video/video_frame_buffer.h"
#include "api/video_codecs/video_codec.h"
#include "common_video/h264/h264_bitstream_parser.h"
#include "media/base/media_constants.h"
#include "modules/video_coding/codecs/h264/include/h264_globals.h"
#include "modules/video_coding/codecs/interface/common_constants.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "rtc_base/logging.h"
#include "rtc_base/time_utils.h"
#include "third_party/libyuv/include/libyuv/convert_from.h"
#include "third_party/libyuv/include/libyuv/planar_functions.h"

namespace mediasfu_unity {
namespace {

using Microsoft::WRL::ComPtr;

// QP thresholds libwebrtc uses for H264 quality scaling (as for OpenH264).
constexpr int kLowH264QpThreshold = 24;
constexpr int kHighH264QpThreshold = 37;
// How long one Encode call waits for an asynchronous (hardware) encoder.
constexpr auto kInputWait = std::chrono::milliseconds(200);
constexpr auto kOutputWait = std::chrono::milliseconds(60);

std::string Utf8(const std::wstring& text)
{
    if (text.empty())
    {
        return std::string();
    }
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<size_t>(std::max(size, 0)), '\0');
    if (size > 0)
    {
        ::WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
    }
    return result;
}

std::string Lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    return text;
}

// Which encoders MEDIASFU_UNITY_H264_ENCODER allows. Read once.
struct EncoderChoice {
    bool off = false;
    bool hardware = true;
    bool software = true;
    std::string nameFilter; // lower case; empty = any
};

const EncoderChoice& Choice()
{
    static const EncoderChoice choice = [] {
        EncoderChoice result;
        char* value = nullptr;
        size_t length = 0;
        std::string text;
        if (_dupenv_s(&value, &length, "MEDIASFU_UNITY_H264_ENCODER") == 0 && value)
        {
            text = Lower(value);
            std::free(value);
        }
        if (text.empty() || text == "auto")
        {
            return result;
        }
        if (text == "off" || text == "none" || text == "0")
        {
            result.off = true;
        }
        else if (text == "hardware")
        {
            result.software = false;
        }
        else if (text == "software")
        {
            result.hardware = false;
        }
        else
        {
            result.nameFilter = text;
        }
        return result;
    }();
    return choice;
}

// One encoder transform Windows lists. Activation objects are not reused:
// each session enumerates again and activates a fresh one.
struct EncoderCandidate {
    CLSID clsid = {};
    std::wstring name;
    std::string vendor; // e.g. VEN_10DE for hardware encoders
    bool hardware = false;
};

std::vector<ComPtr<IMFActivate>> EnumerateActivates(MediaFoundationApi* api, bool hardware)
{
    MFT_REGISTER_TYPE_INFO input = { MFMediaType_Video, MFVideoFormat_NV12 };
    MFT_REGISTER_TYPE_INFO output = { MFMediaType_Video, MFVideoFormat_H264 };
    const UINT32 flags = hardware
        ? (MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER)
        : (MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER);
    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    std::vector<ComPtr<IMFActivate>> result;
    if (SUCCEEDED(api->enumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, &input, &output, &activates, &count)))
    {
        for (UINT32 i = 0; i < count; ++i)
        {
            ComPtr<IMFActivate> activate;
            activate.Attach(activates[i]);
            result.push_back(activate);
        }
        ::CoTaskMemFree(activates);
    }
    return result;
}

EncoderCandidate DescribeActivate(IMFActivate* activate, bool hardware)
{
    EncoderCandidate candidate;
    candidate.hardware = hardware;
    activate->GetGUID(MFT_TRANSFORM_CLSID_Attribute, &candidate.clsid);
    WCHAR* name = nullptr;
    UINT32 nameLength = 0;
    if (SUCCEEDED(activate->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &nameLength)) && name)
    {
        candidate.name.assign(name, nameLength);
        ::CoTaskMemFree(name);
    }
    WCHAR* vendor = nullptr;
    UINT32 vendorLength = 0;
    if (hardware &&
        SUCCEEDED(activate->GetAllocatedString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, &vendor, &vendorLength)) && vendor)
    {
        candidate.vendor = Utf8(std::wstring(vendor, vendorLength));
        ::CoTaskMemFree(vendor);
    }
    if (candidate.name.empty())
    {
        candidate.name = hardware ? L"Hardware H264 encoder" : L"Software H264 encoder";
    }
    return candidate;
}

// Every encoder this machine lists, hardware first, filtered by
// MEDIASFU_UNITY_H264_ENCODER.
std::vector<EncoderCandidate> ListCandidates(MediaFoundationApi* api)
{
    const EncoderChoice& choice = Choice();
    std::vector<EncoderCandidate> result;
    if (choice.off)
    {
        return result;
    }
    for (const bool hardware : { true, false })
    {
        if ((hardware && !choice.hardware) || (!hardware && !choice.software))
        {
            continue;
        }
        for (const ComPtr<IMFActivate>& activate : EnumerateActivates(api, hardware))
        {
            EncoderCandidate candidate = DescribeActivate(activate.Get(), hardware);
            if (!choice.nameFilter.empty() &&
                Lower(Utf8(candidate.name)).find(choice.nameFilter) == std::string::npos &&
                Lower(candidate.vendor).find(choice.nameFilter) == std::string::npos)
            {
                continue;
            }
            // Windows can list the same encoder once per adapter it serves.
            const bool listed = std::any_of(result.begin(), result.end(), [&](const EncoderCandidate& other) {
                return other.clsid == candidate.clsid && other.name == candidate.name &&
                    other.hardware == candidate.hardware;
            });
            if (!listed)
            {
                result.push_back(candidate);
            }
        }
    }
    return result;
}

ComPtr<IMFTransform> ActivateCandidate(MediaFoundationApi* api, const EncoderCandidate& candidate)
{
    for (const ComPtr<IMFActivate>& activate : EnumerateActivates(api, candidate.hardware))
    {
        const EncoderCandidate listed = DescribeActivate(activate.Get(), candidate.hardware);
        if (listed.clsid != candidate.clsid || listed.name != candidate.name)
        {
            continue;
        }
        ComPtr<IMFTransform> transform;
        if (SUCCEEDED(activate->ActivateObject(IID_PPV_ARGS(&transform))))
        {
            return transform;
        }
    }
    return nullptr;
}

HRESULT SetCodecUInt(ICodecAPI* codec, const GUID& key, UINT32 value)
{
    VARIANT variant = {};
    variant.vt = VT_UI4;
    variant.ulVal = value;
    return codec->SetValue(&key, &variant);
}

HRESULT SetCodecBool(ICodecAPI* codec, const GUID& key, bool value)
{
    VARIANT variant = {};
    variant.vt = VT_BOOL;
    variant.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    return codec->SetValue(&key, &variant);
}

// H264 NAL unit types the encoder output is checked for.
constexpr uint8_t kNalIdr = 5;
constexpr uint8_t kNalSps = 7;

bool StartsWithStartCode(const uint8_t* data, size_t size)
{
    return (size >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1) ||
        (size >= 3 && data[0] == 0 && data[1] == 0 && data[2] == 1);
}

// Rewrites 4-byte length-prefixed NAL units (AVCC) as Annex B. Returns false
// if the data is not a valid AVCC chain.
bool AvccToAnnexB(std::vector<uint8_t>* data)
{
    std::vector<uint8_t> out;
    out.reserve(data->size() + 16);
    size_t offset = 0;
    while (offset + 4 <= data->size())
    {
        const uint32_t length = (static_cast<uint32_t>((*data)[offset]) << 24) |
            (static_cast<uint32_t>((*data)[offset + 1]) << 16) | (static_cast<uint32_t>((*data)[offset + 2]) << 8) |
            static_cast<uint32_t>((*data)[offset + 3]);
        offset += 4;
        if (length == 0 || offset + length > data->size())
        {
            return false;
        }
        static const uint8_t kStartCode[] = { 0, 0, 0, 1 };
        out.insert(out.end(), kStartCode, kStartCode + 4);
        out.insert(out.end(), data->begin() + offset, data->begin() + offset + length);
        offset += length;
    }
    if (offset != data->size())
    {
        return false;
    }
    data->swap(out);
    return true;
}

// The NAL unit types in an Annex B buffer.
std::vector<uint8_t> NalTypes(const uint8_t* data, size_t size)
{
    std::vector<uint8_t> types;
    for (size_t i = 0; i + 3 < size; ++i)
    {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
        {
            types.push_back(data[i + 3] & 0x1F);
            i += 2;
        }
    }
    return types;
}

struct EncodedOutput {
    std::vector<uint8_t> data;
    LONGLONG sampleTime = 0;
};

struct SessionConfig {
    int width = 0;
    int height = 0;
    int fps = 30;
    uint32_t bitrateBps = 0;
    int gopFrames = 0;
    // > 0 for packetization-mode 0: each NAL unit must fit one RTP packet.
    size_t maxSliceBytes = 0;
};

// One configured encoder transform. Not thread-safe: libwebrtc calls the
// encoder from a single task queue.
class MfEncoderSession {
public:
    ~MfEncoderSession() { Close(); }

    static std::unique_ptr<MfEncoderSession> Open(
        MediaFoundationApi* api, const EncoderCandidate& candidate, const SessionConfig& config, std::string* error)
    {
        std::unique_ptr<MfEncoderSession> session(new MfEncoderSession(api, candidate, config));
        if (!session->Start(error))
        {
            return nullptr;
        }
        return session;
    }

    const EncoderCandidate& candidate() const { return candidate_; }
    const SessionConfig& config() const { return config_; }

    void SetBitrate(uint32_t bitrateBps)
    {
        if (bitrateBps == 0 || !codec_)
        {
            return;
        }
        const double change = std::abs(static_cast<double>(bitrateBps) - static_cast<double>(config_.bitrateBps));
        if (change < 0.05 * static_cast<double>(config_.bitrateBps))
        {
            return;
        }
        if (SUCCEEDED(SetCodecUInt(codec_.Get(), CODECAPI_AVEncCommonMeanBitRate, bitrateBps)))
        {
            config_.bitrateBps = bitrateBps;
        }
    }

    // Feeds one frame. Finished pictures are appended to `outputs`; with a
    // hardware encoder they may arrive in a later call. Returns false on an
    // encoder error.
    bool Encode(const webrtc::VideoFrameBuffer& buffer, bool keyFrame, LONGLONG sampleTime,
                std::vector<EncodedOutput>* outputs, bool* dropped)
    {
        *dropped = false;
        ComPtr<IMFSample> sample = MakeInputSample(buffer, sampleTime);
        if (!sample)
        {
            return false;
        }
        if (keyFrame && codec_)
        {
            SetCodecUInt(codec_.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1);
        }
        return async_ ? EncodeAsync(sample.Get(), outputs, dropped) : EncodeSync(sample.Get(), outputs);
    }

    void Close()
    {
        if (!transform_)
        {
            return;
        }
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        if (shutdown_)
        {
            // Wakes the event thread: GetEvent returns MF_E_SHUTDOWN.
            shutdown_->Shutdown();
        }
        if (event_thread_.joinable())
        {
            event_thread_.join();
        }
        codec_.Reset();
        events_.Reset();
        shutdown_.Reset();
        transform_.Reset();
    }

private:
    MfEncoderSession(MediaFoundationApi* api, const EncoderCandidate& candidate, const SessionConfig& config)
        : api_(api), candidate_(candidate), config_(config)
    {
    }

    bool Start(std::string* error)
    {
        transform_ = ActivateCandidate(api_, candidate_);
        if (!transform_)
        {
            *error = "could not activate";
            return false;
        }

        ComPtr<IMFAttributes> attributes;
        if (SUCCEEDED(transform_->GetAttributes(&attributes)) && attributes)
        {
            UINT32 isAsync = FALSE;
            if (SUCCEEDED(attributes->GetUINT32(MF_TRANSFORM_ASYNC, &isAsync)) && isAsync)
            {
                async_ = true;
                if (FAILED(attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE)))
                {
                    *error = "could not unlock the asynchronous transform";
                    return false;
                }
            }
            attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
        }
        if (async_)
        {
            // An asynchronous transform reports through events and must
            // support IMFShutdown, which is how the event thread is stopped.
            if (FAILED(transform_.As(&events_)) || FAILED(transform_.As(&shutdown_)))
            {
                *error = "asynchronous transform without events or shutdown";
                return false;
            }
        }
        transform_.As(&codec_);

        // Some encoders read these only before the media types are set,
        // others only after; set them both times.
        ConfigureCodec();
        if (!SetOutputType(error) || !SetInputType(error))
        {
            return false;
        }
        ConfigureCodec();

        HRESULT hr = transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        if (SUCCEEDED(hr))
        {
            hr = transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        }
        if (FAILED(hr))
        {
            *error = "could not start streaming, hr=" + HrText(hr);
            return false;
        }
        if (async_)
        {
            event_thread_ = std::thread([this] { EventLoop(); });
        }
        return true;
    }

    void ConfigureCodec()
    {
        if (!codec_)
        {
            return;
        }
        ICodecAPI* codec = codec_.Get();
        SetCodecUInt(codec, CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
        SetCodecUInt(codec, CODECAPI_AVEncCommonMeanBitRate, config_.bitrateBps);
        SetCodecBool(codec, CODECAPI_AVLowLatencyMode, true);
        SetCodecUInt(codec, CODECAPI_AVEncMPVDefaultBPictureCount, 0);
        SetCodecUInt(codec, CODECAPI_AVEncMPVGOPSize, static_cast<UINT32>(config_.gopFrames));
        SetCodecBool(codec, CODECAPI_AVEncH264CABACEnable, false);
        if (config_.maxSliceBytes > 0)
        {
            // Slice size control in bits, so every NAL unit fits a packet.
            SetCodecUInt(codec, CODECAPI_AVEncSliceControlMode, 1);
            SetCodecUInt(codec, CODECAPI_AVEncSliceControlSize, static_cast<UINT32>(config_.maxSliceBytes * 8));
        }
    }

    bool SetOutputType(std::string* error)
    {
        HRESULT hr = E_FAIL;
        // Constrained baseline first; encoders that do not know it get
        // baseline, which the Windows encoders write without the features
        // constrained baseline excludes.
        for (const UINT32 profile : { static_cast<UINT32>(eAVEncH264VProfile_ConstrainedBase),
                                      static_cast<UINT32>(eAVEncH264VProfile_Base) })
        {
            ComPtr<IMFMediaType> type;
            if (FAILED(api_->createMediaType(&type)))
            {
                *error = "could not create a media type";
                return false;
            }
            type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
            type->SetUINT32(MF_MT_AVG_BITRATE, config_.bitrateBps);
            MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, config_.width, config_.height);
            MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, config_.fps, 1);
            MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
            type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            type->SetUINT32(MF_MT_MPEG2_PROFILE, profile);
            hr = transform_->SetOutputType(0, type.Get(), 0);
            if (SUCCEEDED(hr))
            {
                return true;
            }
        }
        *error = "refused the H264 output type, hr=" + HrText(hr);
        return false;
    }

    bool SetInputType(std::string* error)
    {
        ComPtr<IMFMediaType> type;
        if (FAILED(api_->createMediaType(&type)))
        {
            *error = "could not create a media type";
            return false;
        }
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, config_.width, config_.height);
        MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, config_.fps, 1);
        MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        type->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(config_.width));
        HRESULT hr = transform_->SetInputType(0, type.Get(), 0);
        if (SUCCEEDED(hr))
        {
            return true;
        }
        // Some encoders want their own NV12 type, filled in.
        for (DWORD index = 0;; ++index)
        {
            ComPtr<IMFMediaType> offered;
            if (FAILED(transform_->GetInputAvailableType(0, index, &offered)))
            {
                break;
            }
            GUID subtype = {};
            if (FAILED(offered->GetGUID(MF_MT_SUBTYPE, &subtype)) || subtype != MFVideoFormat_NV12)
            {
                continue;
            }
            MFSetAttributeSize(offered.Get(), MF_MT_FRAME_SIZE, config_.width, config_.height);
            MFSetAttributeRatio(offered.Get(), MF_MT_FRAME_RATE, config_.fps, 1);
            offered->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            hr = transform_->SetInputType(0, offered.Get(), 0);
            if (SUCCEEDED(hr))
            {
                return true;
            }
        }
        *error = "refused the NV12 input type, hr=" + HrText(hr);
        return false;
    }

    ComPtr<IMFSample> MakeInputSample(const webrtc::VideoFrameBuffer& source, LONGLONG sampleTime)
    {
        const int width = config_.width;
        const int height = config_.height;
        const DWORD size = static_cast<DWORD>(width * height * 3 / 2);
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(api_->createMemoryBuffer(size, &buffer)))
        {
            return nullptr;
        }
        BYTE* data = nullptr;
        if (FAILED(buffer->Lock(&data, nullptr, nullptr)))
        {
            return nullptr;
        }
        uint8_t* dstY = data;
        uint8_t* dstUV = data + static_cast<size_t>(width) * height;
        int result = -1;
        if (source.type() == webrtc::VideoFrameBuffer::Type::kNV12)
        {
            const webrtc::NV12BufferInterface* nv12 = source.GetNV12();
            libyuv::CopyPlane(nv12->DataY(), nv12->StrideY(), dstY, width, width, height);
            libyuv::CopyPlane(nv12->DataUV(), nv12->StrideUV(), dstUV, width, width, height / 2);
            result = 0;
        }
        else
        {
            rtc::scoped_refptr<webrtc::I420BufferInterface> i420 =
                const_cast<webrtc::VideoFrameBuffer&>(source).ToI420();
            if (i420)
            {
                result = libyuv::I420ToNV12(
                    i420->DataY(), i420->StrideY(),
                    i420->DataU(), i420->StrideU(),
                    i420->DataV(), i420->StrideV(),
                    dstY, width,
                    dstUV, width,
                    width, height);
            }
        }
        buffer->Unlock();
        if (result != 0)
        {
            return nullptr;
        }
        buffer->SetCurrentLength(size);

        ComPtr<IMFSample> sample;
        if (FAILED(api_->createSample(&sample)) || FAILED(sample->AddBuffer(buffer.Get())))
        {
            return nullptr;
        }
        sample->SetSampleTime(sampleTime);
        sample->SetSampleDuration(10000000LL / std::max(config_.fps, 1));
        return sample;
    }

    bool EncodeSync(IMFSample* sample, std::vector<EncodedOutput>* outputs)
    {
        HRESULT hr = transform_->ProcessInput(0, sample, 0);
        if (hr == MF_E_NOTACCEPTING)
        {
            if (!DrainSync(outputs))
            {
                return false;
            }
            hr = transform_->ProcessInput(0, sample, 0);
        }
        if (FAILED(hr))
        {
            NativeDiagnosticLog("H264 encoder input failed, hr=" + HrText(hr));
            return false;
        }
        return DrainSync(outputs);
    }

    bool DrainSync(std::vector<EncodedOutput>* outputs)
    {
        for (int guard = 0; guard < 8; ++guard)
        {
            const int result = ProcessOneOutput(outputs);
            if (result <= 0)
            {
                return result == 0;
            }
        }
        return true;
    }

    bool EncodeAsync(IMFSample* sample, std::vector<EncodedOutput>* outputs, bool* dropped)
    {
        if (!CollectAsyncOutputs(outputs, std::chrono::milliseconds(0)))
        {
            return false;
        }
        {
            std::unique_lock<std::mutex> lock(event_mutex_);
            event_cv_.wait_for(lock, kInputWait, [this] { return need_input_ > 0 || event_error_; });
            if (event_error_)
            {
                return false;
            }
            if (need_input_ == 0)
            {
                // The encoder is still busy: skip this frame rather than stall
                // the capture pipeline.
                *dropped = true;
                return true;
            }
            --need_input_;
        }
        const HRESULT hr = transform_->ProcessInput(0, sample, 0);
        if (FAILED(hr))
        {
            NativeDiagnosticLog("H264 encoder input failed, hr=" + HrText(hr));
            return false;
        }
        return CollectAsyncOutputs(outputs, kOutputWait);
    }

    // Takes every picture the asynchronous encoder has announced, waiting up
    // to `wait` for the first one when none is ready.
    bool CollectAsyncOutputs(std::vector<EncodedOutput>* outputs, std::chrono::milliseconds wait)
    {
        const size_t before = outputs->size();
        for (int guard = 0; guard < 8; ++guard)
        {
            {
                std::unique_lock<std::mutex> lock(event_mutex_);
                if (wait.count() > 0 && outputs->size() == before)
                {
                    event_cv_.wait_for(lock, wait, [this] { return have_output_ > 0 || event_error_; });
                }
                if (event_error_)
                {
                    return false;
                }
                if (have_output_ == 0)
                {
                    return true;
                }
                --have_output_;
            }
            if (ProcessOneOutput(outputs) < 0)
            {
                return false;
            }
        }
        return true;
    }

    void EventLoop()
    {
        EnsureComOnThisThread();
        for (;;)
        {
            ComPtr<IMFMediaEvent> event;
            const HRESULT hr = events_->GetEvent(0, &event);
            if (FAILED(hr))
            {
                if (hr != MF_E_SHUTDOWN)
                {
                    NativeDiagnosticLog("H264 encoder events stopped, hr=" + HrText(hr));
                    std::lock_guard<std::mutex> lock(event_mutex_);
                    event_error_ = true;
                    event_cv_.notify_all();
                }
                return;
            }
            MediaEventType type = MEUnknown;
            event->GetType(&type);
            HRESULT status = S_OK;
            event->GetStatus(&status);
            std::lock_guard<std::mutex> lock(event_mutex_);
            if (type == METransformNeedInput)
            {
                ++need_input_;
            }
            else if (type == METransformHaveOutput)
            {
                ++have_output_;
            }
            else if (type == MEError || FAILED(status))
            {
                NativeDiagnosticLog("H264 encoder reported an error, hr=" + HrText(status));
                event_error_ = true;
            }
            event_cv_.notify_all();
        }
    }

    // Returns 1 when a picture was taken, 0 when the encoder needs more
    // input, -1 on error.
    int ProcessOneOutput(std::vector<EncodedOutput>* outputs)
    {
        MFT_OUTPUT_STREAM_INFO info = {};
        if (FAILED(transform_->GetOutputStreamInfo(0, &info)))
        {
            return -1;
        }
        const bool encoderAllocates =
            (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
        ComPtr<IMFSample> ownSample;
        if (!encoderAllocates)
        {
            const DWORD size = std::max<DWORD>(
                info.cbSize, static_cast<DWORD>(config_.width * config_.height * 3 / 2 + 4096));
            ComPtr<IMFMediaBuffer> buffer;
            if (FAILED(api_->createSample(&ownSample)) || FAILED(api_->createMemoryBuffer(size, &buffer)) ||
                FAILED(ownSample->AddBuffer(buffer.Get())))
            {
                return -1;
            }
        }

        MFT_OUTPUT_DATA_BUFFER output = {};
        output.dwStreamID = 0;
        output.pSample = ownSample.Get();
        DWORD status = 0;
        const HRESULT hr = transform_->ProcessOutput(0, 1, &output, &status);
        if (output.pEvents)
        {
            output.pEvents->Release();
        }
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
        {
            return 0;
        }
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
        {
            // The encoder changed its output type: take what it offers.
            ComPtr<IMFMediaType> type;
            if (SUCCEEDED(transform_->GetOutputAvailableType(0, 0, &type)))
            {
                transform_->SetOutputType(0, type.Get(), 0);
            }
            return async_ ? 0 : 1;
        }
        if (FAILED(hr))
        {
            NativeDiagnosticLog("H264 encoder output failed, hr=" + HrText(hr));
            return -1;
        }

        ComPtr<IMFSample> produced;
        if (encoderAllocates)
        {
            // The encoder handed us a sample with a reference we now own.
            produced.Attach(output.pSample);
        }
        else
        {
            produced = ownSample;
        }
        if (!produced)
        {
            return 1;
        }
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(produced->ConvertToContiguousBuffer(&buffer)))
        {
            return -1;
        }
        BYTE* data = nullptr;
        DWORD length = 0;
        if (FAILED(buffer->Lock(&data, nullptr, &length)))
        {
            return -1;
        }
        EncodedOutput encoded;
        encoded.data.assign(data, data + length);
        buffer->Unlock();
        produced->GetSampleTime(&encoded.sampleTime);
        if (!encoded.data.empty())
        {
            outputs->push_back(std::move(encoded));
        }
        return 1;
    }

public:
    // The SPS and PPS from the current output type, in Annex B, or empty.
    std::vector<uint8_t> SequenceHeader()
    {
        std::vector<uint8_t> header;
        ComPtr<IMFMediaType> type;
        if (FAILED(transform_->GetOutputCurrentType(0, &type)))
        {
            return header;
        }
        UINT32 size = 0;
        if (FAILED(type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size)) || size == 0)
        {
            return header;
        }
        header.resize(size);
        if (FAILED(type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header.data(), size, &size)))
        {
            header.clear();
        }
        header.resize(size);
        return header;
    }

private:
    MediaFoundationApi* api_;
    EncoderCandidate candidate_;
    SessionConfig config_;
    ComPtr<IMFTransform> transform_;
    ComPtr<ICodecAPI> codec_;
    ComPtr<IMFMediaEventGenerator> events_;
    ComPtr<IMFShutdown> shutdown_;
    bool async_ = false;

    std::thread event_thread_;
    std::mutex event_mutex_;
    std::condition_variable event_cv_;
    int need_input_ = 0;
    int have_output_ = 0;
    bool event_error_ = false;
};

// Opens the encoder and encodes a few grey frames; true when a picture with
// an IDR comes out.
bool ProbeCandidate(MediaFoundationApi* api, const EncoderCandidate& candidate, std::string* detail)
{
    SessionConfig config;
    config.width = 640;
    config.height = 360;
    config.fps = 30;
    config.bitrateBps = 600000;
    config.gopFrames = 300;
    std::string error;
    std::unique_ptr<MfEncoderSession> session = MfEncoderSession::Open(api, candidate, config, &error);
    if (!session)
    {
        *detail = error;
        return false;
    }
    rtc::scoped_refptr<webrtc::I420Buffer> grey = webrtc::I420Buffer::Create(config.width, config.height);
    webrtc::I420Buffer::SetBlack(grey.get());
    std::vector<EncodedOutput> outputs;
    for (int frame = 0; frame < 6 && outputs.empty(); ++frame)
    {
        bool dropped = false;
        if (!session->Encode(*grey, frame == 0, frame * (10000000LL / config.fps), &outputs, &dropped))
        {
            *detail = "encode failed";
            return false;
        }
    }
    if (outputs.empty())
    {
        *detail = "no output";
        return false;
    }
    *detail = std::to_string(outputs.front().data.size()) + " bytes";
    return true;
}

struct ProbeResult {
    // The first encoder that encoded the test frame, then the ones after it
    // in preference order, untested; an encoder that fails to start later
    // is skipped then.
    std::vector<EncoderCandidate> usable;
};

ProbeResult RunProbe()
{
    ProbeResult result;
    MediaFoundationApi* api = LoadMediaFoundation();
    if (!api)
    {
        return result;
    }
    if (Choice().off)
    {
        NativeDiagnosticLog("H264 send is off (MEDIASFU_UNITY_H264_ENCODER=off); VP8 is sent.");
        return result;
    }
    // On a thread of our own, so the caller's COM state is untouched.
    std::thread probe([&] {
        EnsureComOnThisThread();
        const std::vector<EncoderCandidate> candidates = ListCandidates(api);
        for (size_t index = 0; index < candidates.size(); ++index)
        {
            const EncoderCandidate& candidate = candidates[index];
            std::string detail;
            const bool ok = ProbeCandidate(api, candidate, &detail);
            NativeDiagnosticLog(std::string("H264 encoder ") + (ok ? "usable: " : "not usable: ") +
                                Utf8(candidate.name) + (candidate.hardware ? " (hardware " + candidate.vendor + ")" : " (software)") +
                                ", " + detail);
            if (ok)
            {
                // Checking one is enough; opening a hardware encoder takes
                // about a second. The rest stay as fallbacks.
                result.usable.assign(candidates.begin() + static_cast<std::ptrdiff_t>(index), candidates.end());
                break;
            }
        }
    });
    probe.join();
    if (result.usable.empty())
    {
        RTC_LOG(LS_WARNING) << "No Media Foundation H264 encoder works here; Unity sends VP8.";
        NativeDiagnosticLog("No Media Foundation H264 encoder works here; Unity sends VP8.");
    }
    return result;
}

std::shared_future<ProbeResult>& ProbeFuture()
{
    static std::shared_future<ProbeResult> future;
    static std::once_flag once;
    std::call_once(once, [] { future = std::async(std::launch::async, RunProbe).share(); });
    return future;
}

const ProbeResult& Probe()
{
    return ProbeFuture().get();
}

class MediaFoundationH264Encoder final : public webrtc::VideoEncoder {
public:
    explicit MediaFoundationH264Encoder(const webrtc::SdpVideoFormat& format)
    {
        const auto mode = format.parameters.find(cricket::kH264FmtpPacketizationMode);
        packetization_mode_ = (mode != format.parameters.end() && mode->second == "0")
            ? webrtc::H264PacketizationMode::SingleNalUnit
            : webrtc::H264PacketizationMode::NonInterleaved;
    }

    ~MediaFoundationH264Encoder() override { Release(); }

    int InitEncode(const webrtc::VideoCodec* codec, const webrtc::VideoEncoder::Settings& settings) override
    {
        if (!codec || codec->codecType != webrtc::kVideoCodecH264 || codec->width < 2 || codec->height < 2 ||
            codec->maxFramerate == 0)
        {
            return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
        }
        if (codec->numberOfSimulcastStreams > 1)
        {
            return WEBRTC_VIDEO_CODEC_ERR_SIMULCAST_PARAMETERS_NOT_SUPPORTED;
        }
        Release();
        EnsureComOnThisThread();
        api_ = LoadMediaFoundation();
        if (!api_)
        {
            return WEBRTC_VIDEO_CODEC_ERROR;
        }
        codec_ = *codec;
        max_payload_size_ = settings.max_payload_size;
        target_bps_ = std::max<uint32_t>(codec->startBitrate, 100) * 1000;
        framerate_ = static_cast<int>(codec->maxFramerate);
        candidates_ = Probe().usable;
        next_candidate_ = 0;
        if (!OpenSession(codec->width, codec->height))
        {
            RTC_LOG(LS_ERROR) << "No Media Foundation H264 encoder could start.";
            return WEBRTC_VIDEO_CODEC_ERROR;
        }
        return WEBRTC_VIDEO_CODEC_OK;
    }

    int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback* callback) override
    {
        callback_ = callback;
        return WEBRTC_VIDEO_CODEC_OK;
    }

    int32_t Release() override
    {
        EnsureComOnThisThread();
        if (session_)
        {
            LogStats("closed");
        }
        session_.reset();
        pending_.clear();
        return WEBRTC_VIDEO_CODEC_OK;
    }

    void SetRates(const RateControlParameters& parameters) override
    {
        const uint32_t bps = parameters.bitrate.get_sum_bps();
        paused_ = bps == 0;
        if (parameters.framerate_fps > 0)
        {
            framerate_ = std::max(1, static_cast<int>(parameters.framerate_fps + 0.5));
        }
        if (bps == 0)
        {
            return;
        }
        target_bps_ = bps;
        if (session_)
        {
            EnsureComOnThisThread();
            ApplyBitrate();
        }
    }

    EncoderInfo GetEncoderInfo() const override
    {
        EncoderInfo info;
        std::lock_guard<std::mutex> lock(info_mutex_);
        info.implementation_name = implementation_name_;
        info.is_hardware_accelerated = hardware_;
        info.supports_native_handle = false;
        info.has_internal_source = false;
        info.supports_simulcast = false;
        info.has_trusted_rate_controller = false;
        info.requested_resolution_alignment = 2;
        info.scaling_settings = VideoEncoder::ScalingSettings(kLowH264QpThreshold, kHighH264QpThreshold);
        info.preferred_pixel_formats = { webrtc::VideoFrameBuffer::Type::kI420 };
        return info;
    }

    int32_t Encode(const webrtc::VideoFrame& frame, const std::vector<webrtc::VideoFrameType>* frameTypes) override
    {
        if (!callback_)
        {
            return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
        }
        if (paused_)
        {
            return WEBRTC_VIDEO_CODEC_OK;
        }
        EnsureComOnThisThread();
        rtc::scoped_refptr<webrtc::VideoFrameBuffer> buffer = frame.video_frame_buffer();
        const int width = buffer->width() & ~1;
        const int height = buffer->height() & ~1;
        if (!session_ || session_->config().width != width || session_->config().height != height)
        {
            next_candidate_ = 0;
            if (!OpenSession(width, height))
            {
                return WEBRTC_VIDEO_CODEC_ERROR;
            }
        }

        bool keyFrame = force_key_frame_;
        if (frameTypes)
        {
            for (const webrtc::VideoFrameType type : *frameTypes)
            {
                keyFrame = keyFrame || type == webrtc::VideoFrameType::kVideoFrameKey;
            }
        }

        if (buffer->width() != width || buffer->height() != height)
        {
            // Odd sizes: drop the last column or row.
            rtc::scoped_refptr<webrtc::I420BufferInterface> i420 = buffer->ToI420();
            if (!i420)
            {
                return WEBRTC_VIDEO_CODEC_ENCODER_FAILURE;
            }
            rtc::scoped_refptr<webrtc::I420Buffer> even = webrtc::I420Buffer::Create(width, height);
            libyuv::I420Copy(i420->DataY(), i420->StrideY(), i420->DataU(), i420->StrideU(), i420->DataV(),
                             i420->StrideV(), even->MutableDataY(), even->StrideY(), even->MutableDataU(),
                             even->StrideU(), even->MutableDataV(), even->StrideV(), width, height);
            buffer = even;
        }

        // Media Foundation time is in 100 ns units; keep it increasing.
        LONGLONG sampleTime = frame.timestamp_us() * 10;
        if (sampleTime <= last_sample_time_)
        {
            sampleTime = last_sample_time_ + 1;
        }
        last_sample_time_ = sampleTime;
        frame_times_us_.push_back(frame.timestamp_us());
        while (frame_times_us_.size() > 2 && frame_times_us_.back() - frame_times_us_.front() > 2000000)
        {
            frame_times_us_.pop_front();
        }
        if (++frames_since_rate_check_ >= 15)
        {
            frames_since_rate_check_ = 0;
            ApplyBitrate();
        }

        PendingFrame pending;
        pending.sampleTime = sampleTime;
        pending.rtpTimestamp = frame.timestamp();
        pending.ntpTimeMs = frame.ntp_time_ms();
        pending.captureTimeMs = frame.render_time_ms();
        pending.rotation = frame.rotation();
        pending.colorSpace = frame.color_space();
        pending.encodeStartMs = rtc::TimeMillis();
        pending_.push_back(pending);
        while (pending_.size() > 32)
        {
            pending_.pop_front();
        }

        std::vector<EncodedOutput> outputs;
        bool dropped = false;
        const int64_t startUs = rtc::TimeMicros();
        const bool ok = session_->Encode(*buffer, keyFrame, sampleTime, &outputs, &dropped);
        encode_us_total_ += rtc::TimeMicros() - startUs;
        if (!ok)
        {
            // A hardware encoder can fail mid-call (driver reset, GPU lost):
            // move on to the next one and start with a key frame.
            NativeDiagnosticLog("H264 encoder failed; trying the next one: " + Utf8(session_->candidate().name));
            ++next_candidate_;
            if (!OpenSession(width, height))
            {
                return WEBRTC_VIDEO_CODEC_ERROR;
            }
            pending_.push_back(pending);
            outputs.clear();
            keyFrame = true;
            if (!session_->Encode(*buffer, true, sampleTime, &outputs, &dropped))
            {
                return WEBRTC_VIDEO_CODEC_ERROR;
            }
        }
        // Pictures from earlier frames can come out of a hardware encoder
        // now, even when this frame is skipped.
        for (EncodedOutput& output : outputs)
        {
            Deliver(&output, width, height);
        }
        if (dropped)
        {
            pending_.erase(std::remove_if(pending_.begin(), pending_.end(),
                                          [&](const PendingFrame& p) { return p.sampleTime == sampleTime; }),
                           pending_.end());
            ++frames_dropped_;
            return WEBRTC_VIDEO_CODEC_OK;
        }
        if (keyFrame)
        {
            force_key_frame_ = false;
        }
        ++frames_in_;
        if (frames_in_ % 900 == 0)
        {
            LogStats("running");
        }
        return WEBRTC_VIDEO_CODEC_OK;
    }

private:
    // The input frame rate over the last two seconds, or 0 before there is
    // enough to tell.
    double MeasuredFps() const
    {
        if (frame_times_us_.size() < 10)
        {
            return 0.0;
        }
        const int64_t span = frame_times_us_.back() - frame_times_us_.front();
        return span > 0 ? (frame_times_us_.size() - 1) * 1e6 / static_cast<double>(span) : 0.0;
    }

    // Windows encoders spend the mean bitrate as bits per frame at the frame
    // rate they were opened with, and some ignore sample times. When frames
    // arrive slower (a camera in low light, a 15 fps capture), scale the
    // bitrate they are given so the stream still meets libwebrtc's target.
    void ApplyBitrate()
    {
        if (!session_ || target_bps_ == 0)
        {
            return;
        }
        double fps = MeasuredFps();
        if (fps <= 0.0)
        {
            fps = std::min<double>(framerate_, session_->config().fps);
        }
        const double scale = std::min(2.0, std::max(0.5, session_->config().fps / std::max(1.0, fps)));
        effective_bps_ = static_cast<uint32_t>(target_bps_ * scale);
        session_->SetBitrate(effective_bps_);
    }

    struct PendingFrame {
        LONGLONG sampleTime = 0;
        uint32_t rtpTimestamp = 0;
        int64_t ntpTimeMs = 0;
        int64_t captureTimeMs = 0;
        webrtc::VideoRotation rotation = webrtc::kVideoRotation_0;
        absl::optional<webrtc::ColorSpace> colorSpace;
        int64_t encodeStartMs = 0;
    };

    // Opens the first usable encoder from `next_candidate_` on.
    bool OpenSession(int width, int height)
    {
        session_.reset();
        pending_.clear();
        SessionConfig config;
        config.width = width;
        config.height = height;
        config.fps = std::max(1, std::min(framerate_, 30));
        config.bitrateBps = target_bps_;
        config.gopFrames = codec_.H264()->keyFrameInterval > 0 ? codec_.H264()->keyFrameInterval : 3000;
        if (packetization_mode_ == webrtc::H264PacketizationMode::SingleNalUnit && max_payload_size_ > 100)
        {
            config.maxSliceBytes = max_payload_size_ - 100;
        }
        for (; next_candidate_ < candidates_.size(); ++next_candidate_)
        {
            const EncoderCandidate& candidate = candidates_[next_candidate_];
            std::string error;
            session_ = MfEncoderSession::Open(api_, candidate, config, &error);
            if (session_)
            {
                {
                    std::lock_guard<std::mutex> lock(info_mutex_);
                    implementation_name_ = "MediaFoundationH264 (" + Utf8(candidate.name) + ")";
                    hardware_ = candidate.hardware;
                }
                NativeDiagnosticLog("H264 encoder started: " + Utf8(candidate.name) + " " + std::to_string(width) +
                                    "x" + std::to_string(height) + " " + std::to_string(config.fps) + " fps " +
                                    std::to_string(config.bitrateBps / 1000) + " kbps, packetization-mode " +
                                    (config.maxSliceBytes > 0 ? "0" : "1"));
                force_key_frame_ = true;
                frames_in_ = 0;
                frames_out_ = 0;
                frames_dropped_ = 0;
                key_frames_ = 0;
                bytes_out_ = 0;
                encode_us_total_ = 0;
                effective_bps_ = config.bitrateBps;
                session_start_us_ = rtc::TimeMicros();
                return true;
            }
            NativeDiagnosticLog("H264 encoder did not start: " + Utf8(candidate.name) + ", " + error);
        }
        return false;
    }

    void Deliver(EncodedOutput* output, int width, int height)
    {
        if (!StartsWithStartCode(output->data.data(), output->data.size()) && !AvccToAnnexB(&output->data))
        {
            NativeDiagnosticLog("H264 encoder output is neither Annex B nor AVCC; dropped.");
            return;
        }
        std::vector<uint8_t> types = NalTypes(output->data.data(), output->data.size());
        const bool idr = std::find(types.begin(), types.end(), kNalIdr) != types.end();
        if (idr && std::find(types.begin(), types.end(), kNalSps) == types.end())
        {
            // Receivers need SPS and PPS ahead of every IDR.
            std::vector<uint8_t> header = session_->SequenceHeader();
            if (!header.empty() && StartsWithStartCode(header.data(), header.size()))
            {
                output->data.insert(output->data.begin(), header.begin(), header.end());
            }
        }

        // Match the picture to the frame it came from.
        PendingFrame meta;
        bool found = false;
        while (!pending_.empty())
        {
            PendingFrame front = pending_.front();
            pending_.pop_front();
            if (front.sampleTime == output->sampleTime)
            {
                meta = front;
                found = true;
                break;
            }
            if (front.sampleTime > output->sampleTime)
            {
                pending_.push_front(front);
                break;
            }
        }
        if (!found)
        {
            if (pending_.empty())
            {
                return;
            }
            meta = pending_.front();
            pending_.pop_front();
        }

        webrtc::EncodedImage image;
        image.SetEncodedData(webrtc::EncodedImageBuffer::Create(output->data.data(), output->data.size()));
        image._encodedWidth = static_cast<uint32_t>(width);
        image._encodedHeight = static_cast<uint32_t>(height);
        image.SetTimestamp(meta.rtpTimestamp);
        image.ntp_time_ms_ = meta.ntpTimeMs;
        image.capture_time_ms_ = meta.captureTimeMs;
        image.rotation_ = meta.rotation;
        image.SetColorSpace(meta.colorSpace);
        image.content_type_ = codec_.mode == webrtc::VideoCodecMode::kScreensharing
            ? webrtc::VideoContentType::SCREENSHARE
            : webrtc::VideoContentType::UNSPECIFIED;
        image._frameType = idr ? webrtc::VideoFrameType::kVideoFrameKey : webrtc::VideoFrameType::kVideoFrameDelta;
        image.SetEncodeTime(meta.encodeStartMs, rtc::TimeMillis());
        parser_->ParseBitstream(rtc::ArrayView<const uint8_t>(image.data(), image.size()));
        image.qp_ = parser_->GetLastSliceQp().value_or(-1);

        webrtc::CodecSpecificInfo info;
        info.codecType = webrtc::kVideoCodecH264;
        info.codecSpecific.H264.packetization_mode = packetization_mode_;
        info.codecSpecific.H264.temporal_idx = webrtc::kNoTemporalIdx;
        info.codecSpecific.H264.base_layer_sync = false;
        info.codecSpecific.H264.idr_frame = idr;

        ++frames_out_;
        bytes_out_ += image.size();
        if (idr)
        {
            ++key_frames_;
        }
        callback_->OnEncodedImage(image, &info);
    }

    void LogStats(const char* when)
    {
        if (!session_)
        {
            return;
        }
        const double avgMs = frames_in_ > 0 ? (encode_us_total_ / 1000.0) / static_cast<double>(frames_in_) : 0.0;
        const double seconds = (rtc::TimeMicros() - session_start_us_) / 1e6;
        const double sentKbps = seconds > 1.0 ? (bytes_out_ * 8.0 / 1000.0) / seconds : 0.0;
        char line[400];
        std::snprintf(line, sizeof(line),
                      "H264 encoder %s: %s, frames in %llu out %llu dropped %llu, key frames %llu, %.1f KB, "
                      "%.2f ms per frame in Encode, target %u kbps, given %u kbps, sent %.0f kbps at %.1f fps",
                      when, Utf8(session_->candidate().name).c_str(), static_cast<unsigned long long>(frames_in_),
                      static_cast<unsigned long long>(frames_out_), static_cast<unsigned long long>(frames_dropped_),
                      static_cast<unsigned long long>(key_frames_), bytes_out_ / 1024.0, avgMs, target_bps_ / 1000,
                      effective_bps_ / 1000, sentKbps, MeasuredFps());
        NativeDiagnosticLog(line);
    }

    MediaFoundationApi* api_ = nullptr;
    webrtc::VideoCodec codec_ = {};
    webrtc::H264PacketizationMode packetization_mode_ = webrtc::H264PacketizationMode::NonInterleaved;
    size_t max_payload_size_ = 0;
    webrtc::EncodedImageCallback* callback_ = nullptr;
    std::vector<EncoderCandidate> candidates_;
    size_t next_candidate_ = 0;
    std::unique_ptr<MfEncoderSession> session_;
    std::deque<PendingFrame> pending_;
    // Called through the BitstreamParser interface: libwebrtc is built with
    // Chromium's libc++ namespace, so its functions that return std types
    // cannot be linked directly, only reached through the vtable.
    std::unique_ptr<webrtc::BitstreamParser> parser_ = std::make_unique<webrtc::H264BitstreamParser>();
    uint32_t target_bps_ = 300000;
    int framerate_ = 30;
    bool paused_ = false;
    bool force_key_frame_ = true;
    LONGLONG last_sample_time_ = -1;
    std::deque<int64_t> frame_times_us_;
    int frames_since_rate_check_ = 0;
    uint32_t effective_bps_ = 0;
    int64_t session_start_us_ = 0;

    uint64_t frames_in_ = 0;
    uint64_t frames_out_ = 0;
    uint64_t frames_dropped_ = 0;
    uint64_t key_frames_ = 0;
    uint64_t bytes_out_ = 0;
    int64_t encode_us_total_ = 0;

    mutable std::mutex info_mutex_;
    std::string implementation_name_ = "MediaFoundationH264";
    bool hardware_ = false;
};

// Stands in when no encoder transform works. It never starts, so the track
// sends nothing; libwebrtc treats a null encoder as fatal. The desktop
// backend keeps VP8 first in that case, so this is not normally reached.
class UnavailableH264Encoder final : public webrtc::VideoEncoder {
public:
    int InitEncode(const webrtc::VideoCodec*, const webrtc::VideoEncoder::Settings&) override
    {
        RTC_LOG(LS_ERROR) << "No Media Foundation H264 encoder works on this PC; send VP8 or VP9.";
        NativeDiagnosticLog("Asked to send H264, but no Media Foundation H264 encoder works on this PC.");
        return WEBRTC_VIDEO_CODEC_ERROR;
    }
    int32_t RegisterEncodeCompleteCallback(webrtc::EncodedImageCallback*) override { return WEBRTC_VIDEO_CODEC_OK; }
    int32_t Release() override { return WEBRTC_VIDEO_CODEC_OK; }
    int32_t Encode(const webrtc::VideoFrame&, const std::vector<webrtc::VideoFrameType>*) override
    {
        return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
    }
    void SetRates(const RateControlParameters&) override {}
};

bool IsH264(const webrtc::SdpVideoFormat& format)
{
    return _stricmp(format.name.c_str(), cricket::kH264CodecName) == 0;
}

} // namespace

void PrewarmMediaFoundationH264Encoder()
{
    ProbeFuture();
}

bool IsMediaFoundationH264EncoderAvailable()
{
    return !Probe().usable.empty();
}

std::unique_ptr<webrtc::VideoEncoder> CreateMediaFoundationH264Encoder(const webrtc::SdpVideoFormat& format)
{
    if (!IsMediaFoundationH264EncoderAvailable())
    {
        return std::make_unique<UnavailableH264Encoder>();
    }
    return std::make_unique<MediaFoundationH264Encoder>(format);
}

MediaFoundationH264EncoderFactory::MediaFoundationH264EncoderFactory(
    std::unique_ptr<webrtc::VideoEncoderFactory> base)
    : base_(std::move(base))
{
    PrewarmMediaFoundationH264Encoder();
}

// The check runs inside the GPU driver for about a second. If the process exits while it is there, Windows kills
// the thread mid-call and the process never finishes exiting (seen with NVENC: one thread left, unkillable). So the
// engine's teardown waits for the check this factory started, for at most 15 seconds.
MediaFoundationH264EncoderFactory::~MediaFoundationH264EncoderFactory()
{
    if (ProbeFuture().wait_for(std::chrono::seconds(15)) != std::future_status::ready)
    {
        NativeDiagnosticLog("The H264 encoder check was still running at engine teardown after 15 s.");
    }
}

std::vector<webrtc::SdpVideoFormat> MediaFoundationH264EncoderFactory::GetSupportedFormats() const
{
    std::vector<webrtc::SdpVideoFormat> formats = base_->GetSupportedFormats();
    if (IsMediaFoundationH264DecoderAvailable())
    {
        // After libwebrtc's own encoders, so VP8 and VP9 keep their places.
        for (const webrtc::SdpVideoFormat& format : MediaFoundationH264Formats())
        {
            if (!format.IsCodecInList(formats))
            {
                formats.push_back(format);
            }
        }
    }
    return formats;
}

webrtc::VideoEncoderFactory::CodecInfo MediaFoundationH264EncoderFactory::QueryVideoEncoder(
    const webrtc::SdpVideoFormat& format) const
{
    if (IsH264(format))
    {
        return CodecInfo();
    }
    return base_->QueryVideoEncoder(format);
}

std::unique_ptr<webrtc::VideoEncoder> MediaFoundationH264EncoderFactory::CreateVideoEncoder(
    const webrtc::SdpVideoFormat& format)
{
    if (IsH264(format))
    {
        return CreateMediaFoundationH264Encoder(format);
    }
    return base_->CreateVideoEncoder(format);
}

} // namespace mediasfu_unity
