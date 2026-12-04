#ifndef MEDIASFU_UNITY_BRIDGE_H
#define MEDIASFU_UNITY_BRIDGE_H

#if defined(_WIN32)
    #if defined(MEDIASFU_UNITY_BRIDGE_EXPORTS)
        #define MEDIASFU_UNITY_BRIDGE_API __declspec(dllexport)
    #else
        #define MEDIASFU_UNITY_BRIDGE_API __declspec(dllimport)
    #endif
#else
    #define MEDIASFU_UNITY_BRIDGE_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

MEDIASFU_UNITY_BRIDGE_API void* MediaSfuUnityCreateWebRtcEngine(const char* payloadJson);
MEDIASFU_UNITY_BRIDGE_API void MediaSfuUnityDestroyWebRtcEngine(void* engineHandle);
MEDIASFU_UNITY_BRIDGE_API char* MediaSfuUnityInvokeWebRtcEngine(void* engineHandle, const char* operationName, const char* payloadJson);
MEDIASFU_UNITY_BRIDGE_API int MediaSfuUnityCopyRemoteVideoFrame(
    void* engineHandle,
    const char* remoteProducerId,
    void* destinationBuffer,
    int destinationCapacity);
/*
 * Copies the newest frame of the engine's own camera, in the BGRA32 layout of
 * MediaSfuUnityCopyRemoteVideoFrame. trackKind is "video"; NULL or "" also mean "video".
 * Returns the byte count, 0 when there is no frame, or -requiredBytes when the buffer is too small.
 * Call getLocalVideoFrameMetadata first for the size. Backends that do not report
 * supportsLocalVideoFrames in describeBackend return 0.
 */
MEDIASFU_UNITY_BRIDGE_API int MediaSfuUnityCopyLocalVideoFrame(
    void* engineHandle,
    const char* trackKind,
    void* destinationBuffer,
    int destinationCapacity);
MEDIASFU_UNITY_BRIDGE_API void MediaSfuUnityFreeString(char* responsePointer);

#ifdef __cplusplus
}
#endif

#endif
