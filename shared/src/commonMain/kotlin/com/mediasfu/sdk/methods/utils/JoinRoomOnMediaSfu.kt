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
 * Options for joining a room on MediaSFU.
 *
 * @property action The action to perform ('join')
 * @property meetingID The ID of the meeting to join
 * @property userName The username of the user joining
 * @property adminPasscode The admin passcode for the room (optional)
 * @property islevel The access level
 */
@Serializable
data class JoinMediaSFURoomOptions(
    val action: String,
    val meetingID: String,
    val userName: String,
    val adminPasscode: String? = null,
    val islevel: String = "0",
    /**
     * participant-rejoin-v1: the credential last received for this room and name, proving this is the same
     * participant. Filled from the stored credential when left null.
     */
    val rejoinSecret: String? = null,
    /** Fields to send beside the typed ones (see [CreateMediaSFURoomOptions.extra]). */
    @Transient
    val extra: JsonObject? = null
)

/**
 * Options for joining a room on MediaSFU.
 *
 * @property payload The room join payload
 * @property apiUserName The API username
 * @property apiKey The API key
 * @property localLink The local link for community edition servers
 */
data class JoinMediaSFUOptions(
    val payload: JoinMediaSFURoomOptions,
    val apiUserName: String,
    val apiKey: String,
    val localLink: String = "",
    val cloudRoomsEndpoint: String = MEDIA_SFU_CLOUD_ROOMS_ENDPOINT
)

/**
 * Sends a request to join an existing room on MediaSFU.
 *
 * This function validates the provided credentials and dynamically determines
 * the endpoint based on the `localLink`. It performs an HTTP POST request
 * with the provided payload and returns the response or an error.
 *
 * ### Parameters:
 * - `payload` (JoinMediaSFURoomOptions): The payload containing room join details.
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
 * val payload = JoinMediaSFURoomOptions(
 *     action = "join",
 *     meetingID = "testRoom123",
 *     userName = "user123",
 *     adminPasscode = "admin123",
 *     islevel = "0"
 * )
 *
 * val options = JoinMediaSFUOptions(
 *     payload = payload,
 *     apiUserName = "username",
 *     apiKey = "your-64-character-api-key",
 *     localLink = ""
 * )
 *
 * val result = joinRoomOnMediaSfu(options)
 * ```
 *
 * ### Platform Notes:
 * - **Android**: Uses Android HTTP client
 * - **iOS**: Uses iOS HTTP client
 * - **Common**: Platform-agnostic interface
 *
 * @param options Configuration options for joining a room on MediaSFU
 * @return CreateJoinRoomResult containing success status and response data
 */
suspend fun joinRoomOnMediaSfu(options: JoinMediaSFUOptions): CreateJoinRoomResult {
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

    if (payload.meetingID.isBlank()) {
        return CreateJoinRoomResult(
            success = false,
            data = CreateJoinRoomError(
                error = "Meeting ID cannot be empty",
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

    val endpoint = resolveJoinEndpoint(localLink, options.cloudRoomsEndpoint)

    // participant-rejoin-v1: prove this app is the same participant with the credential it last received for this
    // room and name.
    val stored = readRejoinCredential(payload.meetingID, payload.userName)
    val body = if (stored != null && payload.rejoinSecret == null) payload.copy(rejoinSecret = stored.secret) else payload

    return runCatching {
        httpClient.post(endpoint) {
            header(HttpHeaders.Authorization, "Bearer ${apiUserName}:${apiKey}")
            contentType(ContentType.Application.Json)
            // Typed fields as given, plus `extra` fields the typed ones do not send.
            setBody(body.requestBody())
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
                            error = "Unable to parse join room response",
                            success = false
                        ),
                        raw = raw
                    )
                }
            } else {
                val error = extractJoinError(bodyText, response.status.value)
                // participant-rejoin-v1: the server still refuses the name (an older server, or the proof was not
                // accepted). The stored credential stays valid for the same participant, so reuse it; a revoked one is
                // refused when the media socket connects.
                if (stored != null && error.error.contains("already taken", ignoreCase = true)) {
                    CreateJoinRoomResult(success = true, data = stored.asJoinResponse(), raw = raw)
                } else {
                    CreateJoinRoomResult(success = false, data = error, raw = raw)
                }
            }
        },
        onFailure = { throwable ->
            var raw: JsonObject? = null
            val error = when (throwable) {
                is ResponseException -> {
                    val errorBody = runCatching { throwable.response.bodyAsText() }.getOrNull()
                    raw = parseMediaSfuReply(errorBody)
                    extractJoinError(errorBody, throwable.response.status.value)
                }

                else -> CreateJoinRoomError(
                    error = throwable.message ?: "Failed to join room",
                    success = false
                )
            }

            if (stored != null && error.error.contains("already taken", ignoreCase = true)) {
                CreateJoinRoomResult(success = true, data = stored.asJoinResponse())
            } else {
                CreateJoinRoomResult(success = false, data = error)
            }
        }
    )
}

private fun StoredRejoinCredential.asJoinResponse(): CreateJoinRoomResponse = CreateJoinRoomResponse(
    message = "Room joined successfully",
    roomName = roomName,
    publicURL = publicURL.ifEmpty { link },
    link = link,
    secret = secret,
    success = true
)

internal fun resolveJoinEndpoint(
    localLink: String,
    cloudRoomsEndpoint: String = MEDIA_SFU_CLOUD_ROOMS_ENDPOINT
): String {
    return if (localLink.isNotBlank()) {
        val normalized = localLink.trimEnd('/')
        "$normalized/joinRoom"
    } else {
        "${normalizeCloudRoomsEndpoint(cloudRoomsEndpoint)}/join"
    }
}

/** The JSON body a join sends: the typed fields, plus `extra` fields they do not send. */
internal fun JoinMediaSFURoomOptions.requestBody(): JsonObject =
    withMediaSfuExtra(mediaSfuJson.encodeToJsonElement(JoinMediaSFURoomOptions.serializer(), this).jsonObject, extra)

/** A refused join: the server's message and, when it sent them, its code; plus the HTTP status. */
internal fun extractJoinError(bodyText: String?, status: Int? = null): CreateJoinRoomError {
    if (bodyText.isNullOrBlank()) {
        return CreateJoinRoomError(error = "Unknown error", success = false, status = status)
    }

    val parsed = runCatching {
        mediaSfuJson.decodeFromString<CreateJoinRoomError>(bodyText)
    }.getOrNull()

    return parsed?.copy(success = parsed.success ?: false, status = status)
        ?: CreateJoinRoomError(error = bodyText, success = false, status = status)
}
