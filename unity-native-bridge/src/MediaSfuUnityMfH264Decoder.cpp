// H264 decoding through Windows Media Foundation. See the header for why.

#include "MediaSfuUnityMfH264Decoder.h"
#include "MediaSfuUnityMfCommon.h"

#include <windows.h>
#include <objbase.h>
#include <initguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <mutex>
#include <thread>

#include "absl/types/optional.h"
#include "api/video/i420_buffer.h"
#include "api/video/video_frame.h"
#include "api/video_codecs/h264_profile_level_id.h"
#include "media/base/media_constants.h"
#include "modules/video_coding/codecs/h264/include/h264.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "rtc_base/logging.h"
#include "third_party/libyuv/include/libyuv/convert.h"

namespace mediasfu_unity {
namespace {

using Microsoft::WRL::ComPtr;

ComPtr<IMFTransform> CreateH264Transform(MediaFoundationApi* api)
{
    MFT_REGISTER_TYPE_INFO input = { MFMediaType_Video, MFVideoFormat_H264 };
    IMFActivate** activates = nullptr;
    UINT32 count = 0;
    // Synchronous, in-box software decoders only: the Microsoft H264 decoder.
    // Hardware decoders are asynchronous and would need a D3D device.
    HRESULT hr = api->enumEx(
        MFT_CATEGORY_VIDEO_DECODER,
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
        &input,
        nullptr,
        &activates,
        &count);
    ComPtr<IMFTransform> transform;
    if (SUCCEEDED(hr))
    {
        for (UINT32 i = 0; i < count; ++i)
        {
            if (!transform)
            {
                activates[i]->ActivateObject(IID_PPV_ARGS(&transform));
            }
            activates[i]->Release();
        }
        ::CoTaskMemFree(activates);
    }
    return transform;
}

bool ProbeMediaFoundationH264()
{
    MediaFoundationApi* api = LoadMediaFoundation();
    if (!api)
    {
        return false;
    }
    bool available = false;
    // Probe on a thread of our own, so the caller's COM state is untouched.
    std::thread probe([&] {
        EnsureComOnThisThread();
        available = CreateH264Transform(api) != nullptr;
    });
    probe.join();
    if (!available)
    {
        RTC_LOG(LS_WARNING) << "No Media Foundation H264 decoder is installed; H264 receive is off.";
    }
    return available;
}

class MediaFoundationH264Decoder final : public webrtc::VideoDecoder {
public:
    ~MediaFoundationH264Decoder() override { Release(); }

    bool Configure(const Settings&) override { return true; }

    int32_t InitDecode(const webrtc::VideoCodec*, int32_t) override { return WEBRTC_VIDEO_CODEC_OK; }

    int32_t RegisterDecodeCompleteCallback(webrtc::DecodedImageCallback* callback) override
    {
        callback_ = callback;
        return WEBRTC_VIDEO_CODEC_OK;
    }

    int32_t Release() override
    {
        if (transform_)
        {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
            transform_.Reset();
        }
        output_configured_ = false;
        return WEBRTC_VIDEO_CODEC_OK;
    }

    DecoderInfo GetDecoderInfo() const override
    {
        DecoderInfo info;
        info.implementation_name = "MediaFoundationH264";
        info.is_hardware_accelerated = false;
        return info;
    }

    const char* ImplementationName() const override { return "MediaFoundationH264"; }

    int32_t Decode(const webrtc::EncodedImage& image, bool, int64_t) override
    {
        if (!callback_)
        {
            return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
        }
        if (!image.data() || image.size() == 0)
        {
            return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
        }
        if (!EnsureTransform())
        {
            return WEBRTC_VIDEO_CODEC_ERROR;
        }

        ComPtr<IMFSample> sample = MakeInputSample(image);
        if (!sample)
        {
            return WEBRTC_VIDEO_CODEC_MEMORY;
        }

        HRESULT hr = transform_->ProcessInput(0, sample.Get(), 0);
        if (hr == MF_E_NOTACCEPTING)
        {
            // The decoder still holds output; take it, then feed this frame.
            if (DrainOutput() < 0)
            {
                return WEBRTC_VIDEO_CODEC_ERROR;
            }
            hr = transform_->ProcessInput(0, sample.Get(), 0);
        }
        if (FAILED(hr))
        {
            RTC_LOG(LS_WARNING) << "Media Foundation H264 rejected a frame, hr=" << HrText(hr);
            return WEBRTC_VIDEO_CODEC_ERROR;
        }
        return DrainOutput() < 0 ? WEBRTC_VIDEO_CODEC_ERROR : WEBRTC_VIDEO_CODEC_OK;
    }

private:
    bool EnsureTransform()
    {
        if (transform_)
        {
            return true;
        }
        api_ = LoadMediaFoundation();
        if (!api_)
        {
            return false;
        }
        EnsureComOnThisThread();
        transform_ = CreateH264Transform(api_);
        if (!transform_)
        {
            RTC_LOG(LS_ERROR) << "Could not create the Media Foundation H264 decoder.";
            return false;
        }

        ComPtr<IMFAttributes> attributes;
        if (SUCCEEDED(transform_->GetAttributes(&attributes)) && attributes)
        {
            // One frame in, one frame out: no reorder buffering for calls.
            attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
        }

        ComPtr<IMFMediaType> inputType;
        if (FAILED(api_->createMediaType(&inputType)) ||
            FAILED(inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
            FAILED(inputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264)) ||
            FAILED(inputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive)) ||
            FAILED(transform_->SetInputType(0, inputType.Get(), 0)))
        {
            RTC_LOG(LS_ERROR) << "The Media Foundation H264 decoder refused the input type.";
            transform_.Reset();
            return false;
        }
        if (!ConfigureOutputType())
        {
            transform_.Reset();
            return false;
        }
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        return true;
    }

    // Picks NV12 output and records the picture size and stride.
    bool ConfigureOutputType()
    {
        output_configured_ = false;
        for (DWORD index = 0;; ++index)
        {
            ComPtr<IMFMediaType> type;
            const HRESULT hr = transform_->GetOutputAvailableType(0, index, &type);
            if (hr == MF_E_NO_MORE_TYPES)
            {
                break;
            }
            if (FAILED(hr))
            {
                // Before the first frame some decoders list no types yet.
                return hr == MF_E_TRANSFORM_TYPE_NOT_SET;
            }
            GUID subtype = {};
            if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) || subtype != MFVideoFormat_NV12)
            {
                continue;
            }
            if (FAILED(transform_->SetOutputType(0, type.Get(), 0)))
            {
                continue;
            }
            ReadOutputGeometry(type.Get());
            output_configured_ = true;
            return true;
        }
        RTC_LOG(LS_ERROR) << "The Media Foundation H264 decoder offers no NV12 output.";
        return false;
    }

    void ReadOutputGeometry(IMFMediaType* type)
    {
        UINT32 width = 0;
        UINT32 height = 0;
        MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height);
        coded_width_ = static_cast<int>(width);
        coded_height_ = static_cast<int>(height);

        UINT32 stride = 0;
        default_stride_ = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride))
            ? static_cast<int>(static_cast<INT32>(stride))
            : coded_width_;
        if (default_stride_ <= 0)
        {
            default_stride_ = coded_width_;
        }

        // The visible picture: the coded size is padded to whole macroblocks
        // (180 lines are coded as 192).
        display_x_ = 0;
        display_y_ = 0;
        display_width_ = coded_width_;
        display_height_ = coded_height_;
        MFVideoArea area = {};
        UINT32 areaSize = 0;
        if (SUCCEEDED(type->GetBlob(
                MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof(area), &areaSize)) &&
            areaSize == sizeof(area) && area.Area.cx > 0 && area.Area.cy > 0)
        {
            display_x_ = area.OffsetX.value;
            display_y_ = area.OffsetY.value;
            display_width_ = static_cast<int>(area.Area.cx);
            display_height_ = static_cast<int>(area.Area.cy);
        }
    }

    ComPtr<IMFSample> MakeInputSample(const webrtc::EncodedImage& image)
    {
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(api_->createMemoryBuffer(static_cast<DWORD>(image.size()), &buffer)))
        {
            return nullptr;
        }
        BYTE* data = nullptr;
        if (FAILED(buffer->Lock(&data, nullptr, nullptr)))
        {
            return nullptr;
        }
        std::memcpy(data, image.data(), image.size());
        buffer->Unlock();
        buffer->SetCurrentLength(static_cast<DWORD>(image.size()));

        ComPtr<IMFSample> sample;
        if (FAILED(api_->createSample(&sample)) || FAILED(sample->AddBuffer(buffer.Get())))
        {
            return nullptr;
        }
        // The RTP timestamp rides through the decoder as the sample time.
        sample->SetSampleTime(static_cast<LONGLONG>(image.Timestamp()));
        sample->SetSampleDuration(0);
        if (image._frameType == webrtc::VideoFrameType::kVideoFrameKey)
        {
            sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        }
        return sample;
    }

    // Takes every finished picture out of the decoder. Returns how many it
    // delivered, or -1 on a decoder error.
    int DrainOutput()
    {
        int delivered = 0;
        for (int guard = 0; guard < 16; ++guard)
        {
            if (!output_configured_ && !ConfigureOutputType())
            {
                return -1;
            }

            MFT_OUTPUT_STREAM_INFO info = {};
            if (FAILED(transform_->GetOutputStreamInfo(0, &info)))
            {
                return -1;
            }
            ComPtr<IMFSample> outSample;
            const bool decoderAllocates =
                (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
            if (!decoderAllocates)
            {
                ComPtr<IMFMediaBuffer> buffer;
                if (FAILED(api_->createSample(&outSample)) ||
                    FAILED(api_->createMemoryBuffer(info.cbSize, &buffer)) ||
                    FAILED(outSample->AddBuffer(buffer.Get())))
                {
                    return -1;
                }
            }

            MFT_OUTPUT_DATA_BUFFER output = {};
            output.dwStreamID = 0;
            output.pSample = outSample.Get();
            DWORD status = 0;
            const HRESULT hr = transform_->ProcessOutput(0, 1, &output, &status);
            if (output.pEvents)
            {
                output.pEvents->Release();
            }
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
            {
                return delivered;
            }
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
            {
                // The picture size or format changed: choose NV12 again.
                output_configured_ = false;
                continue;
            }
            if (FAILED(hr))
            {
                RTC_LOG(LS_WARNING) << "Media Foundation H264 output failed, hr=" << HrText(hr);
                return -1;
            }

            ComPtr<IMFSample> produced;
            if (decoderAllocates)
            {
                // The decoder handed us a sample with a reference we now own.
                produced.Attach(output.pSample);
            }
            else
            {
                produced = outSample;
            }
            if (produced && DeliverPicture(produced.Get()))
            {
                ++delivered;
            }
        }
        return delivered;
    }

    bool DeliverPicture(IMFSample* sample)
    {
        if (display_width_ <= 1 || display_height_ <= 1 || coded_height_ <= 0)
        {
            return false;
        }
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer)))
        {
            return false;
        }

        BYTE* base = nullptr;
        LONG pitch = 0;
        ComPtr<IMF2DBuffer> buffer2d;
        bool locked2d = false;
        DWORD length = 0;
        if (SUCCEEDED(buffer.As(&buffer2d)) && SUCCEEDED(buffer2d->Lock2D(&base, &pitch)))
        {
            locked2d = true;
            buffer->GetCurrentLength(&length);
        }
        else
        {
            if (FAILED(buffer->Lock(&base, nullptr, &length)))
            {
                return false;
            }
            pitch = default_stride_;
        }

        bool ok = false;
        const size_t needed = static_cast<size_t>(pitch) * static_cast<size_t>(coded_height_) * 3 / 2;
        // NV12: the Y plane, then interleaved UV at half height, both at `pitch`.
        if (pitch > 0 && (length == 0 || length >= needed))
        {
            const int x = display_x_ & ~1;
            const int y = display_y_ & ~1;
            const int width = display_width_ & ~1;
            const int height = display_height_ & ~1;
            const uint8_t* srcY = base + static_cast<size_t>(y) * pitch + x;
            const uint8_t* srcUV =
                base + static_cast<size_t>(pitch) * coded_height_ + static_cast<size_t>(y / 2) * pitch + x;

            rtc::scoped_refptr<webrtc::I420Buffer> i420 = webrtc::I420Buffer::Create(width, height);
            ok = libyuv::NV12ToI420(
                     srcY, pitch,
                     srcUV, pitch,
                     i420->MutableDataY(), i420->StrideY(),
                     i420->MutableDataU(), i420->StrideU(),
                     i420->MutableDataV(), i420->StrideV(),
                     width, height) == 0;
            if (ok)
            {
                LONGLONG sampleTime = 0;
                sample->GetSampleTime(&sampleTime);
                webrtc::VideoFrame frame = webrtc::VideoFrame::Builder()
                                               .set_video_frame_buffer(i420)
                                               .set_timestamp_rtp(static_cast<uint32_t>(sampleTime))
                                               .build();
                callback_->Decoded(frame, absl::nullopt, absl::nullopt);
            }
        }

        if (locked2d)
        {
            buffer2d->Unlock2D();
        }
        else
        {
            buffer->Unlock();
        }
        return ok;
    }

    MediaFoundationApi* api_ = nullptr;
    ComPtr<IMFTransform> transform_;
    webrtc::DecodedImageCallback* callback_ = nullptr;
    bool output_configured_ = false;
    int coded_width_ = 0;
    int coded_height_ = 0;
    int default_stride_ = 0;
    int display_x_ = 0;
    int display_y_ = 0;
    int display_width_ = 0;
    int display_height_ = 0;
};

} // namespace

bool IsMediaFoundationH264DecoderAvailable()
{
    static const bool available = ProbeMediaFoundationH264();
    return available;
}

std::vector<webrtc::SdpVideoFormat> MediaFoundationH264Formats()
{
    using webrtc::H264Level;
    using webrtc::H264Profile;
    std::vector<webrtc::SdpVideoFormat> formats;
    // The Windows decoder handles Baseline through High. Advertising Main and
    // High too lets Unity receive H264 from senders that use them.
    for (const H264Profile profile : { H264Profile::kProfileBaseline,
                                       H264Profile::kProfileConstrainedBaseline,
                                       H264Profile::kProfileMain,
                                       H264Profile::kProfileConstrainedHigh,
                                       H264Profile::kProfileHigh })
    {
        for (const char* packetization : { "1", "0" })
        {
            formats.push_back(webrtc::CreateH264Format(profile, H264Level::kLevel3_1, packetization));
        }
    }
    return formats;
}

std::unique_ptr<webrtc::VideoDecoder> CreateMediaFoundationH264Decoder()
{
    return std::make_unique<MediaFoundationH264Decoder>();
}

MediaFoundationH264DecoderFactory::MediaFoundationH264DecoderFactory(
    std::unique_ptr<webrtc::VideoDecoderFactory> base)
    : base_(std::move(base))
{
}

MediaFoundationH264DecoderFactory::~MediaFoundationH264DecoderFactory() = default;

std::vector<webrtc::SdpVideoFormat> MediaFoundationH264DecoderFactory::GetSupportedFormats() const
{
    std::vector<webrtc::SdpVideoFormat> formats = base_->GetSupportedFormats();
    if (IsMediaFoundationH264DecoderAvailable())
    {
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

std::unique_ptr<webrtc::VideoDecoder> MediaFoundationH264DecoderFactory::CreateVideoDecoder(
    const webrtc::SdpVideoFormat& format)
{
    if (_stricmp(format.name.c_str(), cricket::kH264CodecName) == 0)
    {
        if (!IsMediaFoundationH264DecoderAvailable())
        {
            return nullptr;
        }
        return CreateMediaFoundationH264Decoder();
    }
    return base_->CreateVideoDecoder(format);
}

} // namespace mediasfu_unity
