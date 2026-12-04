#include "MediaSfuUnityOperationBackend.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct MediaSfuUnitySmokeTestEngine
{
    char* create_payload_json;
    int bind_producer_calls;
} MediaSfuUnitySmokeTestEngine;

static void* media_sfu_smoke_test_create_engine(
    void* installContext,
    const char* createPayloadJson,
    char** errorDetailOut)
{
    MediaSfuUnitySmokeTestEngine* engine;

    (void)installContext;

    if (errorDetailOut != NULL)
    {
        *errorDetailOut = NULL;
    }

    engine = (MediaSfuUnitySmokeTestEngine*)calloc(1u, sizeof(MediaSfuUnitySmokeTestEngine));
    if (engine == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Out of memory while creating smoke test engine.");
        }

        return NULL;
    }

    engine->create_payload_json = MediaSfuUnityDuplicateString(createPayloadJson != NULL ? createPayloadJson : "");
    if (engine->create_payload_json == NULL)
    {
        free(engine);
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Out of memory while storing smoke test create payload.");
        }

        return NULL;
    }

    return engine;
}

static void media_sfu_smoke_test_destroy_engine(
    void* installContext,
    void* backendEngine)
{
    MediaSfuUnitySmokeTestEngine* engine = (MediaSfuUnitySmokeTestEngine*)backendEngine;

    (void)installContext;

    if (engine == NULL)
    {
        return;
    }

    free(engine->create_payload_json);
    free(engine);
}

static int media_sfu_smoke_test_load_device_rtp_capabilities(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    MediaSfuUnitySmokeTestEngine* engine = (MediaSfuUnitySmokeTestEngine*)backendEngine;

    (void)installContext;

    if (errorDetailOut != NULL)
    {
        *errorDetailOut = NULL;
    }

    if (engine == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Smoke test engine was null during loadDeviceRtpCapabilities.");
        }

        return 0;
    }

    if (payloadJson == NULL || strstr(payloadJson, "roomRtpCapabilitiesJson") == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Smoke test loadDeviceRtpCapabilities payload was missing roomRtpCapabilitiesJson.");
        }

        return 0;
    }

    return 1;
}

static int media_sfu_smoke_test_complete_send_transport_connect(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    MediaSfuUnitySmokeTestEngine* engine = (MediaSfuUnitySmokeTestEngine*)backendEngine;

    (void)installContext;

    if (errorDetailOut != NULL)
    {
        *errorDetailOut = NULL;
    }

    if (engine == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Smoke test engine was null during completeSendTransportConnect.");
        }

        return 0;
    }

    if (payloadJson == NULL || strstr(payloadJson, "success") == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Smoke test completeSendTransportConnect payload was missing success.");
        }

        return 0;
    }

    return 1;
}

static int media_sfu_smoke_test_bind_producer(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    MediaSfuUnitySmokeTestEngine* engine = (MediaSfuUnitySmokeTestEngine*)backendEngine;

    (void)installContext;

    if (errorDetailOut != NULL)
    {
        *errorDetailOut = NULL;
    }

    if (engine == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Smoke test engine was null during bindProducer.");
        }

        return 0;
    }

    if (payloadJson == NULL || strstr(payloadJson, "producerId") == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Smoke test bindProducer payload was missing producerId.");
        }

        return 0;
    }

    engine->bind_producer_calls += 1;
    return 1;
}

static char* media_sfu_smoke_test_create_send_transport_connect_parameters(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    MediaSfuUnitySmokeTestEngine* engine = (MediaSfuUnitySmokeTestEngine*)backendEngine;

    (void)installContext;
    (void)payloadJson;

    if (errorDetailOut != NULL)
    {
        *errorDetailOut = NULL;
    }

    if (engine == NULL || engine->create_payload_json == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Smoke test engine was not initialized before createSendTransportConnectParameters.");
        }

        return NULL;
    }

    return MediaSfuUnityDuplicateString(
        "{\"dtlsParametersJson\":\"{\\\"role\\\":\\\"auto\\\"}\",\"source\":\"operation-backend-smoke-test\"}");
}

static char* media_sfu_smoke_test_get_loaded_device_rtp_capabilities(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    (void)installContext;
    (void)backendEngine;
    (void)payloadJson;
    (void)errorDetailOut;

    return MediaSfuUnityDuplicateString(
        "{\"rtpCapabilitiesJson\":\"{\\\"codecs\\\":[],\\\"headerExtensions\\\":[]}\"}");
}

static int media_sfu_smoke_test_complete_receive_transport_connect(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    MediaSfuUnitySmokeTestEngine* engine = (MediaSfuUnitySmokeTestEngine*)backendEngine;

    (void)installContext;

    if (errorDetailOut != NULL)
    {
        *errorDetailOut = NULL;
    }

    if (engine == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Smoke test engine was null during completeReceiveTransportConnect.");
        }

        return 0;
    }

    if (payloadJson == NULL ||
        strstr(payloadJson, "success") == NULL ||
        strstr(payloadJson, "remoteProducer") == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Smoke test completeReceiveTransportConnect payload was missing success or remoteProducer.");
        }

        return 0;
    }

    return 1;
}

static const char* media_sfu_smoke_test_describe(
    void* installContext)
{
    (void)installContext;
    return "MediaSFU Unity operation backend smoke test";
}

static char* media_sfu_smoke_test_describe_backend(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    (void)installContext;
    (void)backendEngine;
    (void)payloadJson;

    if (errorDetailOut != NULL)
    {
        *errorDetailOut = NULL;
    }

    return MediaSfuUnityDuplicateString(
        "{\"description\":\"MediaSFU Unity operation backend smoke test\",\"backendKind\":\"smoke-test\",\"isPlaceholder\":false,\"platform\":\"native-smoke\",\"supportsReceive\":true}");
}

static char* media_sfu_smoke_test_get_remote_video_frame_metadata(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    (void)installContext;
    (void)backendEngine;

    if (errorDetailOut != NULL)
    {
        *errorDetailOut = NULL;
    }

    if (payloadJson == NULL || strstr(payloadJson, "remoteProducerId") == NULL)
    {
        if (errorDetailOut != NULL)
        {
            *errorDetailOut = MediaSfuUnityDuplicateString("Smoke test remote frame metadata payload was missing remoteProducerId.");
        }

        return NULL;
    }

    return MediaSfuUnityDuplicateString(
        "{\"available\":true,\"sequence\":7,\"width\":1,\"height\":1,\"rotation\":0,\"timestampNs\":42,\"byteCount\":4,\"resolvedBy\":\"operation-backend-smoke-test\",\"remoteProducerId\":\"producer-1\",\"consumerId\":\"consumer-1\",\"trackId\":\"track-1\",\"consumerKind\":\"video\",\"rendererAttached\":true,\"consumerPaused\":false,\"consumerStatsJson\":\"{}\"}");
}

static int media_sfu_smoke_test_copy_remote_video_frame(
    void* installContext,
    void* backendEngine,
    const char* remoteProducerId,
    void* destinationBuffer,
    int destinationCapacity)
{
    unsigned char* destination = (unsigned char*)destinationBuffer;

    (void)installContext;
    (void)backendEngine;

    if (remoteProducerId == NULL ||
        strcmp(remoteProducerId, "producer-1") != 0 ||
        destination == NULL)
    {
        return 0;
    }

    if (destinationCapacity < 4)
    {
        return -4;
    }

    destination[0] = 0x11u;
    destination[1] = 0x22u;
    destination[2] = 0x33u;
    destination[3] = 0x44u;
    return 4;
}

static char* media_sfu_smoke_test_list_devices(
    void* installContext,
    void* backendEngine,
    const char* payloadJson,
    char** errorDetailOut)
{
    (void)installContext;
    (void)backendEngine;
    (void)payloadJson;

    if (errorDetailOut != NULL)
    {
        *errorDetailOut = NULL;
    }

    return MediaSfuUnityDuplicateString(
        "{\"videoInputs\":[{\"id\":\"camera-1\",\"name\":\"Smoke Camera\",\"index\":0,\"selected\":true}],\"audioInputs\":[],\"audioOutputs\":[]}");
}

static int media_sfu_smoke_test_copy_local_video_frame(
    void* installContext,
    void* backendEngine,
    const char* trackKind,
    void* destinationBuffer,
    int destinationCapacity)
{
    unsigned char* destination = (unsigned char*)destinationBuffer;

    (void)installContext;
    (void)backendEngine;

    if (trackKind != NULL && trackKind[0] != '\0' && strcmp(trackKind, "video") != 0)
    {
        return 0;
    }

    if (destinationCapacity < 4)
    {
        return -4;
    }

    destination[0] = 0x55u;
    destination[1] = 0x66u;
    destination[2] = 0x77u;
    destination[3] = 0x88u;
    return 4;
}

static const MediaSfuUnityOperationBackend MEDIA_SFU_SMOKE_TEST_BACKEND =
{
    media_sfu_smoke_test_create_engine,
    media_sfu_smoke_test_destroy_engine,
    media_sfu_smoke_test_load_device_rtp_capabilities,
    media_sfu_smoke_test_get_loaded_device_rtp_capabilities,
    NULL,
    media_sfu_smoke_test_create_send_transport_connect_parameters,
    media_sfu_smoke_test_complete_send_transport_connect,
    NULL,
    media_sfu_smoke_test_bind_producer,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    media_sfu_smoke_test_complete_receive_transport_connect,
    NULL,
    NULL,
    media_sfu_smoke_test_describe,
    media_sfu_smoke_test_describe_backend,
    media_sfu_smoke_test_get_remote_video_frame_metadata,
    media_sfu_smoke_test_copy_remote_video_frame,
    media_sfu_smoke_test_list_devices,
    NULL,
    NULL,
    NULL,
    NULL,
    media_sfu_smoke_test_copy_local_video_frame
};

static void media_sfu_assert_response_contains(
    const char* responseJson,
    const char* expectedFragment)
{
    assert(responseJson != NULL);
    assert(expectedFragment != NULL);
    assert(strstr(responseJson, expectedFragment) != NULL);
}

int main(void)
{
    void* engine;
    char* response_json;
    unsigned char frame_buffer[4] = { 0u, 0u, 0u, 0u };

    MediaSfuUnityInstallOperationBackend(&MEDIA_SFU_SMOKE_TEST_BACKEND, NULL);

    engine = MediaSfuUnityCreateWebRtcEngine("{\"integrationMode\":\"smoke-test\"}");
    assert(engine != NULL);

    response_json = MediaSfuUnityInvokeWebRtcEngine(
        engine,
        "describeBackend",
        "{}");
    media_sfu_assert_response_contains(response_json, "\"success\":true");
    media_sfu_assert_response_contains(response_json, "\"backendKind\":\"smoke-test\"");
    media_sfu_assert_response_contains(response_json, "\"supportsReceive\":true");
    MediaSfuUnityFreeString(response_json);

    response_json = MediaSfuUnityInvokeWebRtcEngine(
        engine,
        "loadDeviceRtpCapabilities",
        "{\"roomRtpCapabilitiesJson\":\"{}\"}");
    media_sfu_assert_response_contains(response_json, "\"success\":true");
    media_sfu_assert_response_contains(response_json, "\"result\":null");
    MediaSfuUnityFreeString(response_json);

    response_json = MediaSfuUnityInvokeWebRtcEngine(
        engine,
        "getLoadedDeviceRtpCapabilities",
        "{}");
    media_sfu_assert_response_contains(response_json, "\"success\":true");
    media_sfu_assert_response_contains(response_json, "\"rtpCapabilitiesJson\"");
    MediaSfuUnityFreeString(response_json);

    response_json = MediaSfuUnityInvokeWebRtcEngine(
        engine,
        "createSendTransportConnectParameters",
        "{}");
    media_sfu_assert_response_contains(response_json, "\"success\":true");
    media_sfu_assert_response_contains(response_json, "operation-backend-smoke-test");
    MediaSfuUnityFreeString(response_json);

    response_json = MediaSfuUnityInvokeWebRtcEngine(
        engine,
        "completeSendTransportConnect",
        "{\"success\":true,\"errorDetail\":\"\"}");
    media_sfu_assert_response_contains(response_json, "\"success\":true");
    media_sfu_assert_response_contains(response_json, "\"result\":null");
    MediaSfuUnityFreeString(response_json);

    response_json = MediaSfuUnityInvokeWebRtcEngine(
        engine,
        "bindProducer",
        "{\"trackKind\":1,\"producerId\":\"producer-1\"}");
    media_sfu_assert_response_contains(response_json, "\"success\":true");
    media_sfu_assert_response_contains(response_json, "\"result\":null");
    MediaSfuUnityFreeString(response_json);

    response_json = MediaSfuUnityInvokeWebRtcEngine(
        engine,
        "completeReceiveTransportConnect",
        "{\"remoteProducer\":{\"producerId\":\"producer-1\"},\"success\":true,\"errorDetail\":\"\"}");
    media_sfu_assert_response_contains(response_json, "\"success\":true");
    media_sfu_assert_response_contains(response_json, "\"result\":null");
    MediaSfuUnityFreeString(response_json);

    response_json = MediaSfuUnityInvokeWebRtcEngine(
        engine,
        "bindConsumer",
        "{}");
    media_sfu_assert_response_contains(response_json, "native_bridge_unimplemented_operation");
    media_sfu_assert_response_contains(response_json, "MediaSFU Unity operation backend smoke test");
    MediaSfuUnityFreeString(response_json);

    response_json = MediaSfuUnityInvokeWebRtcEngine(
        engine,
        "getRemoteVideoFrameMetadata",
        "{\"remoteProducerId\":\"producer-1\"}");
    media_sfu_assert_response_contains(response_json, "\"success\":true");
    media_sfu_assert_response_contains(response_json, "\"available\":true");
    media_sfu_assert_response_contains(response_json, "\"byteCount\":4");
    MediaSfuUnityFreeString(response_json);

    assert(MediaSfuUnityCopyRemoteVideoFrame(engine, "producer-1", frame_buffer, 2) == -4);
    assert(MediaSfuUnityCopyRemoteVideoFrame(engine, "producer-1", frame_buffer, (int)sizeof(frame_buffer)) == 4);
    assert(frame_buffer[0] == 0x11u);
    assert(frame_buffer[1] == 0x22u);
    assert(frame_buffer[2] == 0x33u);
    assert(frame_buffer[3] == 0x44u);

    response_json = MediaSfuUnityInvokeWebRtcEngine(engine, "listDevices", "{}");
    media_sfu_assert_response_contains(response_json, "\"success\":true");
    media_sfu_assert_response_contains(response_json, "\"Smoke Camera\"");
    MediaSfuUnityFreeString(response_json);

    response_json = MediaSfuUnityInvokeWebRtcEngine(engine, "setVideoDevice", "{\"deviceId\":\"camera-1\"}");
    media_sfu_assert_response_contains(response_json, "native_bridge_unimplemented_operation");
    MediaSfuUnityFreeString(response_json);

    response_json = MediaSfuUnityInvokeWebRtcEngine(engine, "getLocalVideoFrameMetadata", "{}");
    media_sfu_assert_response_contains(response_json, "native_bridge_unimplemented_operation");
    MediaSfuUnityFreeString(response_json);

    assert(MediaSfuUnityCopyLocalVideoFrame(engine, "video", frame_buffer, 2) == -4);
    assert(MediaSfuUnityCopyLocalVideoFrame(engine, NULL, frame_buffer, (int)sizeof(frame_buffer)) == 4);
    assert(frame_buffer[0] == 0x55u);
    assert(frame_buffer[3] == 0x88u);
    assert(MediaSfuUnityCopyLocalVideoFrame(engine, "screen", frame_buffer, (int)sizeof(frame_buffer)) == 0);
    assert(MediaSfuUnityCopyLocalVideoFrame(NULL, "video", frame_buffer, (int)sizeof(frame_buffer)) == 0);

    response_json = MediaSfuUnityInvokeWebRtcEngine(
        engine,
        "unknownOperation",
        "{}");
    media_sfu_assert_response_contains(response_json, "native_bridge_unknown_operation");
    MediaSfuUnityFreeString(response_json);

    MediaSfuUnityDestroyWebRtcEngine(engine);
    MediaSfuUnityResetWebRtcBackend();
    return 0;
}
