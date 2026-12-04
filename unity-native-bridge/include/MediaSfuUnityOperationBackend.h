#ifndef MEDIASFU_UNITY_OPERATION_BACKEND_H
#define MEDIASFU_UNITY_OPERATION_BACKEND_H

#include "MediaSfuUnityBridgeBackend.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void* (*MediaSfuUnityOperationBackendCreateEngineFn)(
    void* installContext,
    const char* createPayloadJson,
    char** errorDetailOut);

typedef void (*MediaSfuUnityOperationBackendDestroyEngineFn)(
    void* installContext,
    void* backendEngine);

typedef int (*MediaSfuUnityOperationBackendVoidOperationFn)(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut);

/*
 * Result callbacks must return a heap-allocated UTF-8 JSON object string.
 * MediaSfuUnityDuplicateString(...) is the easiest way to allocate small results.
 */
typedef char* (*MediaSfuUnityOperationBackendJsonOperationFn)(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut);

typedef const char* (*MediaSfuUnityOperationBackendDescribeFn)(
    void* installContext);

typedef int (*MediaSfuUnityOperationBackendCopyRemoteVideoFrameFn)(
    void* installContext,
    void* backendEngine,
    const char* remoteProducerId,
    void* destinationBuffer,
    int destinationCapacity);

typedef int (*MediaSfuUnityOperationBackendCopyLocalVideoFrameFn)(
    void* installContext,
    void* backendEngine,
    const char* trackKind,
    void* destinationBuffer,
    int destinationCapacity);

/*
 * New fields go at the end. A backend that leaves an operation NULL answers it with
 * native_bridge_unimplemented_operation (a copy callback left NULL returns 0).
 */
typedef struct MediaSfuUnityOperationBackend
{
    MediaSfuUnityOperationBackendCreateEngineFn create_engine;
    MediaSfuUnityOperationBackendDestroyEngineFn destroy_engine;
    MediaSfuUnityOperationBackendVoidOperationFn load_device_rtp_capabilities;
    MediaSfuUnityOperationBackendJsonOperationFn get_loaded_device_rtp_capabilities;
    MediaSfuUnityOperationBackendVoidOperationFn initialize_send_transport;
    MediaSfuUnityOperationBackendJsonOperationFn create_send_transport_connect_parameters;
    MediaSfuUnityOperationBackendVoidOperationFn complete_send_transport_connect;
    MediaSfuUnityOperationBackendJsonOperationFn create_produce_request;
    MediaSfuUnityOperationBackendVoidOperationFn bind_producer;
    MediaSfuUnityOperationBackendVoidOperationFn pause_producer;
    MediaSfuUnityOperationBackendVoidOperationFn resume_producer;
    MediaSfuUnityOperationBackendVoidOperationFn close_producer;
    MediaSfuUnityOperationBackendVoidOperationFn initialize_receive_transport;
    MediaSfuUnityOperationBackendJsonOperationFn create_receive_transport_connect_parameters;
    MediaSfuUnityOperationBackendVoidOperationFn complete_receive_transport_connect;
    MediaSfuUnityOperationBackendVoidOperationFn bind_consumer;
    MediaSfuUnityOperationBackendVoidOperationFn close_consumer;
    MediaSfuUnityOperationBackendDescribeFn describe;
    MediaSfuUnityOperationBackendJsonOperationFn describe_backend;
    MediaSfuUnityOperationBackendJsonOperationFn get_remote_video_frame_metadata;
    MediaSfuUnityOperationBackendCopyRemoteVideoFrameFn copy_remote_video_frame;
    /* Device selection and the local camera picture. */
    MediaSfuUnityOperationBackendJsonOperationFn list_devices;
    MediaSfuUnityOperationBackendJsonOperationFn set_video_device;
    MediaSfuUnityOperationBackendJsonOperationFn set_audio_input_device;
    MediaSfuUnityOperationBackendJsonOperationFn set_audio_output_device;
    MediaSfuUnityOperationBackendJsonOperationFn get_local_video_frame_metadata;
    MediaSfuUnityOperationBackendCopyLocalVideoFrameFn copy_local_video_frame;
} MediaSfuUnityOperationBackend;

MEDIASFU_UNITY_BRIDGE_API void MediaSfuUnityInstallOperationBackend(
    const MediaSfuUnityOperationBackend* backend,
    void* installContext);

#ifdef __cplusplus
}
#endif

#endif
