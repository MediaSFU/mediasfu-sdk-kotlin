# MediaSFU Unity Native Bridge Scaffold

This folder contains a compile-ready placeholder native bridge that matches the exported `MediaSfuUnity*` ABI used by `MediaSfuNativePluginWebRtcEngine` in the Unity package.

## What it is

- a native bridge scaffold with the exact exported symbol names expected by the Unity runtime
- a placeholder shared library target that can be built for editor smoke tests or as the starting point for real Android or iOS bridge work
- a stable C ABI boundary for adapting the existing Android and iOS mediasoup or WebRTC work into Unity

## What it is not

- not a real mediasoup implementation yet
- not a complete Android JNI bridge or iOS static-library packaging flow yet
- not enough by itself to publish or consume real media
- not a production Linux WebRTC backend by itself

## Files

- `CMakeLists.txt` - minimal shared-library build
- `include/MediaSfuUnityBridge.h` - exported C ABI contract
- `include/MediaSfuUnityBridgeBackend.h` - optional backend-registration contract and response helpers for real native engines
- `include/MediaSfuUnityOperationBackend.h` - typed per-operation backend adapter for real Android or iOS bridge implementations
- `src/MediaSfuUnityOperationBackend.c` - shared operation dispatcher that maps fixed Unity engine operations onto typed backend callbacks
- `src/MediaSfuUnityBridgeStub.c` - placeholder implementation that keeps engine creation and destruction working and returns explicit failure envelopes for real media operations
- `tests/MediaSfuUnityOperationBackendSmokeTest.c` - native smoke test that validates the typed operation adapter through the public bridge ABI

## Current Behavior

- `MediaSfuUnityCreateWebRtcEngine` allocates and returns an opaque engine handle.
- `MediaSfuUnityDestroyWebRtcEngine` frees that engine handle.
- `MediaSfuUnityInvokeWebRtcEngine` returns a JSON failure envelope explaining that the placeholder bridge must be replaced with a real native implementation.
- `MediaSfuUnityCopyRemoteVideoFrame` is exported for managed ABI parity and returns `0` in the scaffold because no decoded remote frame is available.
- `MediaSfuUnityFreeString` frees the UTF-8 response buffer returned by `MediaSfuUnityInvokeWebRtcEngine`.

That makes the bridge suitable for attachment and binary-load smoke tests while still failing fast if real media flows are attempted.

When the same bridge is built on Android, it now also compiles an Android-specific JNI backend source that can install a raw bridge backend at `JNI_OnLoad` and forward `create`, `destroy`, and `invoke` calls into the Kotlin-side `AndroidUnityWebRtcJniBridge`. That keeps the exported C ABI stable while moving Android toward a real backend.

## Install-Ready Backend Mode

The scaffold now supports two native integration styles:

1. replace `src/MediaSfuUnityBridgeStub.c` outright with your real bridge implementation
2. keep the exported ABI file in place and install a real backend through `MediaSfuUnityInstallWebRtcBackend(...)` from `include/MediaSfuUnityBridgeBackend.h`

The second option is useful when you want one stable exported ABI layer and a separate Android or iOS backend module behind it.

`MediaSfuUnityBridgeBackend.h` currently provides:

- `MediaSfuUnityInstallWebRtcBackend(...)`
- `MediaSfuUnityResetWebRtcBackend()`
- `MediaSfuUnityDuplicateString(...)`
- `MediaSfuUnityCreateFailureResponse(...)`
- `MediaSfuUnityCreateSuccessResponse(...)`

Those helpers let a backend implementation return responses with the exact JSON envelope the managed Unity runtime already expects.

If your native backend already targets the fixed Unity engine operation set and you do not want to implement raw `invoke(operationName, payloadJson)` dispatch yourself, prefer `MediaSfuUnityInstallOperationBackend(...)` from `include/MediaSfuUnityOperationBackend.h`.

That adapter lets a backend register typed callbacks for:

- `loadDeviceRtpCapabilities`
- `initializeSendTransport`
- `createSendTransportConnectParameters`
- `completeSendTransportConnect`
- `createProduceRequest`
- `bindProducer`
- `pauseProducer`
- `resumeProducer`
- `closeProducer`
- `initializeReceiveTransport`
- `createReceiveTransportConnectParameters`
- `completeReceiveTransportConnect`
- `bindConsumer`
- `closeConsumer`
- `listDevices`, `setVideoDevice`, `setAudioInputDevice`, `setAudioOutputDevice`
- `getLocalVideoFrameMetadata`, plus `copy_local_video_frame` behind `MediaSfuUnityCopyLocalVideoFrame`

New callbacks are appended to the end of the struct. A callback left `NULL` answers its operation with
`native_bridge_unimplemented_operation`.

The shared bridge layer then owns the outer operation switch plus success/failure response envelopes.

The intended use is to load router RTP capabilities before send or receive transport creation so Android or iOS mediasoup-backed devices can be initialized in the same order their native SDKs already expect.

The adapter also now exposes explicit connect-completion callbacks so a backend can hold the native mediasoup `onConnect` callback until Unity has emitted the matching `transport-connect` or `transport-recv-connect` signal.

Real receive backends can also implement `get_remote_video_frame_metadata` plus
`copy_remote_video_frame`. The public `MediaSfuUnityCopyRemoteVideoFrame(...)`
export delegates to that installed backend hook, so decoded remote frames no
longer have to pass through a platform-specific side channel.

## Build

Example local build:

```sh
cmake -S unity-native-bridge -B unity-native-bridge/build
cmake --build unity-native-bridge/build
```

The resulting shared library is named `MediaSFUNativeBridge` so it matches the managed Unity import name on non-iOS targets.

Example local smoke test run:

```sh
ctest --test-dir unity-native-bridge/build --output-on-failure
```

That smoke test installs a typed operation backend through `MediaSfuUnityInstallOperationBackend(...)` and verifies create/invoke/destroy behavior through the exported `MediaSfuUnity*` symbols.

## Desktop status

The repo now includes a real Windows desktop backend implementation behind the
stable `MediaSfuUnity*` ABI. The matching Windows x86_64 lane builds:

- a real `MediaSFUNativeBridge.dll`
- matching M137 desktop `libwebrtc`
- matching desktop `libmediasoupclient`
- remote-frame copy support through `MediaSfuUnityCopyRemoteVideoFrame`

Linux is not a supported production-media target for this bridge package. Its
build script prepares native dependencies, but it does not provide the complete
Linux transport, capture, decode, and Unity packaging backend required for a
shipping player.

To build the real desktop dependency lane, run the platform script from the repo
root:

```powershell
.\scripts\build_unity_desktop_webrtc.ps1
```

```sh
./scripts/build_unity_desktop_webrtc.sh
```

These scripts stage full native desktop `libwebrtc`, `libmediasoupclient`, and
`libsdptransform` outputs under `../tmp/unity-native-desktop/`. The Windows
desktop backend owns transports, tracks, and decoded-frame copies behind the
existing `MediaSfuUnity*` ABI. Treat the Linux output as dependency-build
material only.

### H264 on Windows

The Windows bridge ships no H264 code of its own: libwebrtc is built with
`rtc_use_h264=false` (no FFmpeg, no OpenH264), and H264 goes through the codecs
Windows provides, through Media Foundation. That is the default,
`-DMEDIASFU_UNITY_DESKTOP_H264_DECODER=mediafoundation`.

- **Receive** (`src/MediaSfuUnityMfH264Decoder.cpp`): the Microsoft H264
  decoder, low-latency mode, NV12 converted to I420.
- **Send** (`src/MediaSfuUnityMfH264Encoder.cpp`): a hardware encoder when the
  GPU has one (NVIDIA NVENC, Intel Quick Sync, AMD AMF), otherwise the Microsoft
  software encoder. The output is constrained baseline in Annex B, with
  packetization-mode 1 and low-latency mode. Rate control follows `SetRates`,
  and key frames come on request.
- At first use the bridge checks, on a thread of its own, that an encoder opens
  and encodes a test frame. If none does (Windows N without the Media Feature
  Pack, or a broken driver), the backend moves H264 behind VP8 when it loads the
  router capabilities. The player then sends VP8 and still receives H264.
  - The check starts when the engine is created and takes about a second
    with a hardware encoder. Destroying the engine waits for it, for at most
    15 s, because a process that exits while the check is inside the GPU
    driver never finishes exiting.
- Unity sends VP8 by default (`PreferredSendVideoCodecs`). Put `video/H264`
  first to send H264, for example to receivers whose hardware decodes only
  H264 well.

Diagnostics, read once from the player's environment:

- `MEDIASFU_UNITY_H264_ENCODER`: `auto` (default: hardware first, then
  software), `hardware`, `software`, `off` (never send H264), or part of an
  encoder's name or vendor id, such as `intel`, `nvidia` or `VEN_1002`.
- `MEDIASFU_UNITY_NATIVE_LOG`: a file the bridge appends its codec choices and
  encoder statistics to. The Unity player log does not capture the bridge's
  own output.

### Devices and self-view on Windows

`describeBackend` reports `supportsDeviceSelection`,
`supportsAudioDeviceSelection` and `supportsLocalVideoFrames`. Check them
before you call these operations, because other backends (Android, iOS) don't
have them yet.

- `listDevices` `{}` returns three lists: `videoInputs`, `audioInputs` and
  `audioOutputs`.
  - Each entry has `{ id, name, index, isDefault, selected }`. `isDefault` marks
    the device used when nothing is chosen: the first camera, and the Windows
    default communications microphone and speaker. Audio entries also have
    `isCommunicationsDefault`, which is the same as `isDefault`.
  - The result also has `selectedVideoInputId`, `selectedAudioInputId` and
    `selectedAudioOutputId`.
  - A camera's `id` is its device path. A microphone's or speaker's `id` is its
    Windows endpoint id.
- `setVideoDevice` `{ deviceId }`: `deviceId` is an id, a name or part of a
  name (case does not matter). `""` or `"default"` means the first camera.
  The result's `deviceId` is the chosen camera's id.
  - If the camera is already sending, it switches at once through the
    producer's `replaceTrack`, and the result has `appliedToLiveTrack: true`.
  - Otherwise the choice applies to the next camera track.
  - With the test pattern, the call only records the choice.
- `setAudioInputDevice` and `setAudioOutputDevice` `{ deviceId }`: `deviceId`
  is an id, a name, part of a name, `"communications"` or `"default"`. `""`
  means `"communications"`. A name is stored as the device's id, so the
  result's `deviceId` and `listDevices` show the id.
  - `"communications"` is Windows' default communications device. It is the
    starting choice, and the device libwebrtc picks on Windows.
  - `"default"` is Windows' default device.
  - If the device is in use, it stops, switches and starts again, and the
    result has `restartedLiveAudio: true`.
  - With the test tone (`audioSource: "testTone"`), these calls fail, because
    no device is open.
  - If Windows opens the device but will not start it, the call succeeds with a
    `warning`.
- To choose devices before the call, put `videoDeviceId`,
  `audioInputDeviceId` and `audioOutputDeviceId` in `configurationJson`
  when you create the engine. They take the same values as the set operations.
  A device that is missing is logged in the native log and the default is
  kept, so the engine still starts.
- `getLocalVideoFrameMetadata` `{ trackKind: "video" }` returns the same shape
  as `getRemoteVideoFrameMetadata`, plus `active` and `deviceId`.
  - Frames come from the engine's own camera track, so the self-view needs no
    second capture.
  - The track exists from `createProduceRequest` for video until
    `closeProducer`.
  - While the producer is paused, the frames are black.
- `MediaSfuUnityCopyLocalVideoFrame(engine, "video", buffer, capacity)` copies
  the newest local frame as BGRA32. It returns values the same way as
  `MediaSfuUnityCopyRemoteVideoFrame`.

To pick the microphone and speaker, the engine makes the platform audio device
module itself, on the WebRTC worker thread, where libwebrtc would make it. Until
a device is chosen, it opens the same devices as before.

The engine's audio device module hides the Windows built-in echo canceller (the
voice-capture DMO). libwebrtc used to turn it on, and in that mode Windows
records only while playout runs, so the microphone sent nothing in a call where
no one else sent audio. Now libwebrtc's own echo canceller (AEC3) runs, and
capture goes through WASAPI. `listDevices` reports `audioInputRunning` and
`audioOutputRunning`. The set calls report `wasRunning`, and add a `warning`
when Windows opens a device that then doesn't start.

## Package Into mediasfu-unity

To copy built bridge outputs into the Unity package plugin folders, run from the repo root:

```sh
./scripts/build_unity_native_bridge_package.sh
```

That script keeps the bridge packaging standalone from the KMP Android library build. On macOS it copies the editor plugin from this repo into `mediasfu-unity/Runtime/Plugins/macOS/`, stages the real iOS `MediaSFUNativeBridge.xcframework` plus companion `WebRTC.xcframework` into `mediasfu-unity/Runtime/Plugins/iOS/`, and when an Android NDK is available it also builds Android `.so` outputs into `mediasfu-unity/Runtime/Plugins/Android/<abi>/`.

## Implement a platform backend

Replace `src/MediaSfuUnityBridgeStub.c`, or register a real backend behind it,
when adding a platform that this package does not already support. The backend
must:

1. create and own a real native media-engine handle;
2. map `MediaSfuUnityInvokeWebRtcEngine` operations onto the platform's
   mediasoup/WebRTC calls;
3. return the documented success envelopes for transport connection,
   production, producer binding, and consumer binding; and
4. package the final binary for the intended Unity Editor and player targets
   behind the same ABI.

The Android JNI source demonstrates backend registration, Kotlin registry
forwarding, and Android plugin packaging.

The payload and response envelope expected by the managed Unity runtime are documented in [../mediasfu-unity/Documentation~/NATIVE_PLUGIN_CONTRACT.md](../mediasfu-unity/Documentation~/NATIVE_PLUGIN_CONTRACT.md).
