// H264 decoding through Windows Media Foundation for the Unity desktop bridge.
//
// The bridge's libwebrtc is built without its FFmpeg H264 decoder
// (rtc_use_h264 = false). This file adds H264 receive back on Windows by
// decoding with the H264 decoder that ships with Windows, so the DLL carries
// no H264 decoder code of its own.
//
// Media Foundation is loaded at run time. On Windows editions without it
// (N editions without the Media Feature Pack) the factory advertises no H264
// formats, so the player still loads and receives VP8 and VP9.

#pragma once

#include <memory>
#include <vector>

#include "api/video_codecs/sdp_video_format.h"
#include "api/video_codecs/video_decoder.h"
#include "api/video_codecs/video_decoder_factory.h"

namespace mediasfu_unity {

// True when Media Foundation and a synchronous H264 decoder are installed.
// The probe runs once and its result is cached.
bool IsMediaFoundationH264DecoderAvailable();

// The H264 formats the Media Foundation decoder receives.
std::vector<webrtc::SdpVideoFormat> MediaFoundationH264Formats();

std::unique_ptr<webrtc::VideoDecoder> CreateMediaFoundationH264Decoder();

// Wraps another decoder factory (VP8, VP9, AV1) and adds H264 through Media
// Foundation when it is available.
class MediaFoundationH264DecoderFactory : public webrtc::VideoDecoderFactory {
public:
    explicit MediaFoundationH264DecoderFactory(
        std::unique_ptr<webrtc::VideoDecoderFactory> base);
    ~MediaFoundationH264DecoderFactory() override;

    std::vector<webrtc::SdpVideoFormat> GetSupportedFormats() const override;
    std::unique_ptr<webrtc::VideoDecoder> CreateVideoDecoder(
        const webrtc::SdpVideoFormat& format) override;

private:
    std::unique_ptr<webrtc::VideoDecoderFactory> base_;
};

} // namespace mediasfu_unity
