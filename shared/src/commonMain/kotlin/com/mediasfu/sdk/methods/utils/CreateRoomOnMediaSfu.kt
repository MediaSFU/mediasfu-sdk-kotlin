package com.mediasfu.sdk.methods.utils

import com.mediasfu.sdk.network.httpClient
import com.mediasfu.sdk.network.mediaSfuJson
import io.ktor.client.plugins.ResponseException
import io.ktor.client.request.header
import io.ktor.client.request.post
import io.ktor.client.request.setBody
import io.ktor.client.statement.bodyAsText
import io.ktor.http.ContentType
import io.ktor.http.HttpHeaders
import io.ktor.http.contentType
import io.ktor.http.isSuccess
import kotlinx.serialization.Serializable
import kotlinx.serialization.Transient
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.decodeFromString

/**
 * Options for creating a room on MediaSFU.
 *
 * @property action The action to perform ('create')
 * @property duration The duration of the room in minutes
 * @property capacity The maximum capacity of the room
 * @property userName The username of the room creator
 * @property scheduledDate Unix timestamp (in milliseconds) for the scheduled date (optional)
 * @property secureCode Secure code for the room host (optional)
 * @property eventType The type of event (optional)
 * @property recordOnly Whether the room is for media production only (optional)
 * @property safeRoom Whether the room is a safe room (optional)
 * @property autoStartSafeRoom Automatically start the safe room feature (optional)
 * @property safeRoomAction Action for the safe room (optional)
 * @property dataBuffer Whether to return data buffer (optional)
 * @property bufferType Type of buffer data (optional)
 * @property signAssist Ask for the sign-language assistant (MediaSFU Cloud, production API key). `SignAssistOptions()`
 *   reads the creating user's signing. Billed per started minute from the account's sign credit only. Without enough
 *   credit the create is refused (`CreateJoinRoomError.code` "SIGN_CREDITS_REQUIRED") unless `required = false`, in
 *   which case the room opens and `CreateJoinRoomResponse.signAssist.state` is "refused" with the reason.
 */
@Serializable
data class CreateMediaSFURoomOptions(
    val action: String,
    val duration: Int,
    val capacity: Int,
    val userName: String,
    val scheduledDate: Long? = null,
    val secureCode: String? = null,
    val eventType: String? = null,
    val roomName: String? = null,
    val adminPasscode: String? = null,
    val islevel: String? = null,
    val recordOnly: Boolean? = false,
    val safeRoom: Boolean? = false,
    val autoStartSafeRoom: Boolean? = false,
    val safeRoomAction: String? = "kick",
    val dataBuffer: Boolean? = false,
    val bufferType: String? = "all",
    /** Preferred media continent: "asia", "europe", "us" or "general". Best-effort unless [regionStrict] is true. */
    val region: String? = null,
    /**
     * With a continent [region], place media only there; the create fails (HTTP 503, code "region-unavailable") instead
     * of falling back. Older servers refuse it with "region-strict-unsupported".
     */
    val regionStrict: Boolean? = null,
    /** Turn the room's waiting room on: participants wait until the host admits them. */
    val waitRoom: Boolean? = null,
    /** The sign-language assistant for this room; see [SignAssistOptions]. */
    val signAssist: SignAssistOptions? = null,
    /**
     * Fields to send beside the typed ones, for server fields this SDK does not type yet (build one with
     * [mediaSfuJsonObjectOf]). A typed field that is sent wins; `action`, `userName`, `meetingID` and the credentials
     * can never be set here. The server validates them.
     */
    @Transient
    val extra: JsonObject? = null
)

/**
 * Options for creating a room on MediaSFU.
 *
 * @property payload The room creation payload
 * @property apiUserName The API username
 * @property apiKey The API key
 * @property localLink The local link for community edition servers
 */
data class CreateMediaSFUOptions(
    val payload: CreateMediaSFURoomOptions,
    val apiUserName: String,
    val apiKey: String,
    val localLink: String = "",
    val cloudRoomsEndpoint: String = MEDIA_SFU_CLOUD_ROOMS_ENDPOINT
)

/**
 * Sends a request to create a new room on MediaSFU.
 *
 * This function validates the provided credentials and dynamically determines
 * the endpoint based on the `localLink`. It performs an HTTP POST request
 * with the given payload and returns the response or an error.
 *
 * ### Parameters:
 * - `payload` (CreateMediaSFURoomOptions): The payload containing room creation details.
 * - `apiUserName` (String): The API username used for authentication.
 * - `apiKey` (String): The API key for authentication (must be exactly 64 characters).
 * - `localLink` (String, optional): A local link for community edition servers.
 *
 * ### Returns:
 * - A `CreateJoinRoomResult` containing:
 *   - `success` (Boolean): Indicates whether the request was successful.
 *   - `data` (CreateJoinRoomResponse | CreateJoinRoomError): The response data or error details.
 *
 * ### Example Usage:
 * ```kotlin
 * val payload = CreateMediaSFURoomOptions(
 *     action = "create",
 *     duration = 60,
 *     capacity = 10,
 *     userName = "hostUser",
 *     roomName = "my-room",
 *     adminPasscode = "admin123",
 *     islevel = "0",
 *     eventType = "conference"
 * )
 *
 * val options = CreateMediaSFUOptions(
 *     payload = payload,
 *     apiUserName = "username",
 *     apiKey = "your-64-character-api-key",
 *     localLink = ""
 * )
 *
 * val result = createRoomOnMediaSfu(options)
 *
 * // With the sign-language assistant (MediaSFU Cloud, paid from sign credit):
 * val signed = createRoomOnMediaSfu(options.copy(payload = payload.copy(signAssist = SignAssistOptions(required = false))))
 * when (val data = signed.data) {
 *     is CreateJoinRoomError -> println(data.code) // e.g. SIGN_CREDITS_REQUIRED (HTTP 402)
 *     is CreateJoinRoomResponse -> println(data.signAssist?.state) // joining, joined or refused
 * }
 * ```
 *
 * ### Platform Notes:
 * - **Android**: Uses Android HTTP client
 * - **iOS**: Uses iOS HTTP client
 * - **Common**: Platform-agnostic interface
 *
 * @param options Configuration options for creating a room on MediaSFU
 * @return CreateJoinRoomResult containing success status and response data
 */
suspend fun createRoomOnMediaSfu(options: CreateMediaSFUOptions): CreateJoinRoomResult {
    val payload = options.payload
    val apiUserName = options.apiUserName
    val apiKey = options.apiKey
    val localLink = options.localLink

    if (apiKey.length != 64) {
        return CreateJoinRoomResult(
            success = false,
            data = CreateJoinRoomError(
                error = "API key must be exactly 64 characters",
                success = false
            )
        )
    }

    if (payload.userName.isBlank()) {
        return CreateJoinRoomResult(
            success = false,
            data = CreateJoinRoomError(
                error = "User name cannot be empty",
                success = false
            )
        )
    }

    val endpoint = resolveCreateEndpoint(localLink, options.cloudRoomsEndpoint)

    return runCatching {
        httpClient.post(endpoint) {
            header(HttpHeaders.Authorization, "Bearer ${apiUserName}:${apiKey}")
            contentType(ContentType.Application.Json)
            // Typed fields as given, plus `extra` fields the typed ones do not send.
            setBody(payload.requestBody())
        }
    }.fold(
        onSuccess = { response ->
            val bodyText = response.bodyAsText()
            // The server's whole reply, as received (mediasfu-request-extra-v1).
            val raw = parseMediaSfuReply(bodyText)
            if (response.status.isSuccess()) {
                val data = runCatching {
                    mediaSfuJson.decodeFromString<CreateJoinRoomResponse>(bodyText)
                }.getOrNull()

                if (data != null) {
                    val normalizedData = data.normalizedForEndpoint(endpoint)
                    // participant-rejoin-v1: the host's own credential, so a reload or restart rejoins as the same host.
                    rememberRejoinCredential(
                        roomName = normalizedData.roomName,
                        userName = payload.userName,
                        secret = normalizedData.secret,
                        link = normalizedData.link,
                        publicURL = normalizedData.publicURL
                    )
                    CreateJoinRoomResult(success = true, data = normalizedData, raw = raw)
                } else {
                    CreateJoinRoomResult(
                        success = false,
                        data = CreateJoinRoomError(
                            error = "Unable to parse create room response",
                            success = false
                        ),
                        raw = raw
                    )
                }
            } else {
                // The server's own message and code (for example 402 SIGN_CREDITS_REQUIRED) reach the app.
                CreateJoinRoomResult(
                    success = false,
                    data = extractError(bodyText, response.status.value),
                    raw = raw
                )
            }
        },
        onFailure = { throwable ->
            var raw: JsonObject? = null
            val error = when (throwable) {
                is ResponseException -> {
                    val errorBody = runCatching { throwable.response.bodyAsText() }.getOrNull()
                    raw = parseMediaSfuReply(errorBody)
                    extractError(errorBody, throwable.response.status.value)
                }

                else -> CreateJoinRoomError(
                    error = throwable.message ?: "Failed to create room",
                    success = false
                )
            }

            CreateJoinRoomResult(success = false, data = error, raw = raw)
        }
    )
}

/** The JSON body a create sends: the typed fields, plus `extra` fields they do not send. */
internal fun CreateMediaSFURoomOptions.requestBody(): JsonObject =
    withMediaSfuExtra(mediaSfuJson.encodeToJsonElement(CreateMediaSFURoomOptions.serializer(), this).jsonObject, extra)

internal fun resolveCreateEndpoint(
    localLink: String,
    cloudRoomsEndpoint: String = MEDIA_SFU_CLOUD_ROOMS_ENDPOINT
): String {
    return if (localLink.isNotBlank()) {
        val normalized = localLink.trimEnd('/')
        "$normalized/createRoom"
    } else {
        normalizeCloudRoomsEndpoint(cloudRoomsEndpoint)
    }
}

internal fun extractError(bodyText: String?, status: Int? = null): CreateJoinRoomError {
    if (bodyText.isNullOrBlank()) {
        return CreateJoinRoomError(
            error = if (status != null) "HTTP error! Status: $status" else "Unknown error",
            success = false,
            status = status
        )
    }

    val parsed = runCatching {
        mediaSfuJson.decodeFromString<CreateJoinRoomError>(bodyText)
    }.getOrNull()

    return parsed?.copy(success = parsed.success ?: false, status = status)
        ?: CreateJoinRoomError(error = bodyText, success = false, status = status)
}
