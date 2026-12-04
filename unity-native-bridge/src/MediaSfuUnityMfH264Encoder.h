// H264 encoding through Windows Media Foundation for the Unity desktop bridge.
//
// The bridge's libwebrtc is built without OpenH264 (rtc_use_h264 = false), so
// the DLL carries no H264 encoder of its own. This file sends H264 with the
// encoder Windows provides: a hardware encoder transform when the GPU has one
// (NVIDIA NVENC, Intel Quick Sync, AMD AMF), otherwise the Microsoft software
// H264 encoder. Windows supplies the codec licence.
//
// Output: constrained baseline, Annex B, packetization-mode 1, low-latency
// mode, rate control driven by SetRates, key frames on request.
//
// At first use the bridge checks, on a thread of its own, that an encoder
// transform opens and encodes a test frame. When none does (N editions
// without the Media Feature Pack, or a broken driver), H264 is not used for
// sending: the desktop backend keeps VP8 ahead of H264 when it loads the
// router's capabilities, and H264 is still received through the decoder.
//
// MEDIASFU_UNITY_H264_ENCODER (environment, read once):
//   auto (default)  hardware encoders first, then the software encoder
//   hardware        hardware encoders only
//   software        the Microsoft software encoder only
//   off             never send H264 (as if no encoder were installed)
//   anything else   only encoders whose name contains it, e.g. "intel"

#pragma once

#include <memory>
#include <vector>

#include "api/video_codecs/sdp_video_format.h"
#include "api/video_codecs/video_encoder.h"
#include "api/video_codecs/video_encoder_factory.h"

namespace mediasfu_unity {

// Starts the encoder check in the background, so a later
// IsMediaFoundationH264EncoderAvailable() call does not wait for it.
void PrewarmMediaFoundationH264Encoder();

// True when at least one H264 encoder transform opened and encoded a test
// frame. Waits for the check the first time; the result is cached.
bool IsMediaFoundationH264EncoderAvailable();

std::unique_ptr<webrtc::VideoEncoder> CreateMediaFoundationH264Encoder(const webrtc::SdpVideoFormat& format);

// Wraps libwebrtc's encoder factory (VP8, VP9, AV1) and adds H264.
// H264 is listed whenever it can be received, because libmediasoupclient
// reads the device's codecs from a send-and-receive offer and libwebrtc puts
// only codecs it can both send and receive there. It is encoded through
// Media Foundation; when no encoder transform works, the encoder returned
// refuses to start, so nothing is sent on that track rather than the player
// crashing (libwebrtc treats a null encoder as fatal).
class MediaFoundationH264EncoderFactory : public webrtc::VideoEncoderFactory {
public:
    explicit MediaFoundationH264EncoderFactory(std::unique_ptr<webrtc::VideoEncoderFactory> base);
    ~MediaFoundationH264EncoderFactory() override;

    std::vector<webrtc::SdpVideoFormat> GetSupportedFormats() const override;
    CodecInfo QueryVideoEncoder(const webrtc::SdpVideoFormat& format) const override;
    std::unique_ptr<webrtc::VideoEncoder> CreateVideoEncoder(const webrtc::SdpVideoFormat& format) override;

private:
    std::unique_ptr<webrtc::VideoEncoderFactory> base_;
};

} // namespace mediasfu_unity
