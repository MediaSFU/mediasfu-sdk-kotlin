package com.mediasfu.sdk.methods.utils

import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonObject

/**
 * Represents the successful response from creating or joining a room.
 */
@Serializable
data class CreateJoinRoomResponse(
    val message: String,
    val roomName: String,
    val secureCode: String? = null,
    val publicURL: String,
    val link: String,
    val secret: String,
    val success: Boolean,
    /** The sign-language assistant's state, when the create asked for `signAssist`. */
    val signAssist: SignAssistCreateResult? = null
)

/**
 * Represents the error response from creating or joining a room.
 */
@Serializable
data class CreateJoinRoomError(
    val error: String,
    val success: Boolean? = null,
    /** The server's refusal code, when it sent one (for example "SIGN_CREDITS_REQUIRED" or "region-unavailable"). */
    val code: String? = null,
    /** The HTTP status of a refused request. */
    val status: Int? = null
)

/**
 * Aggregates the result from attempting to create or join a room.
 * Mirrors the Flutter SDK where the payload may be either a success
 * response, an error response, or `null` when the request fails early.
 */
data class CreateJoinRoomResult(
    val data: Any? = null,
    val success: Boolean,
    /**
     * The server's whole JSON reply, as received, on success and on refusal: read reply fields this SDK does not type
     * yet (as a plain map with [mediaSfuPlainMapOf]). Null when the request never reached the server or the reply was
     * not a JSON object.
     */
    val raw: JsonObject? = null
)

/**
 * Signature for functions that create or join a MediaSFU room.
 *
 * @param payload Request body sent to the MediaSFU service.
 * @param apiUserName MediaSFU API username credential.
 * @param apiKey MediaSFU API key credential.
 */
typealias CreateJoinRoomType = suspend (
    payload: Map<String, Any?>,
    apiUserName: String,
    apiKey: String
) -> CreateJoinRoomResult

/**
 * Resolves the loosely typed payload into the correct REST helper call. This mirrors
 * the behaviour of the Flutter SDK by accepting dynamic maps and normalising the
 * values before delegating to [createRoomOnMediaSfu] or [joinRoomOnMediaSfu].
 */
suspend fun createJoinRoom(
    payload: Map<String, Any?>,
    apiUserName: String,
    apiKey: String
): CreateJoinRoomResult {
    val trimmedUser = apiUserName.trim()
    val trimmedKey = apiKey.trim()
    if (trimmedUser.isEmpty() || trimmedKey.isEmpty()) {
        return errorResult("API credentials are required")
    }

    val action = payload.stringValue("action")?.lowercase()
    if (action.isNullOrEmpty()) {
        return errorResult("Payload must include an action of either 'create' or 'join'")
    }

    val localLink = payload.stringValue("localLink")
        ?: payload.stringValue("link")
        ?: ""
    val cloudRoomsEndpoint = payload.stringValue("cloudRoomsEndpoint")
        ?: payload.stringValue("roomsEndpoint")
        ?: MEDIA_SFU_CLOUD_ROOMS_ENDPOINT

    return try {
        when (action) {
            "create" -> {
                val userName = payload.stringValue("userName")
                if (userName.isNullOrBlank()) {
                    return errorResult("Creating a room requires userName")
                }

                val duration = payload.intValue("duration")?.coerceAtLeast(1) ?: 30
                val capacity = payload.intValue("capacity")?.coerceAtLeast(1) ?: 10
                val scheduledDate = payload.longValue("scheduledDate")
                val secureCode = payload.stringValue("secureCode")?.ifBlank { null }
                val eventType = payload.stringValue("eventType")?.ifBlank { null } ?: "meeting"
                val recordOnly = payload.boolValue("recordOnly") ?: false
                val safeRoom = payload.boolValue("safeRoom") ?: false
                val autoStartSafeRoom = payload.boolValue("autoStartSafeRoom") ?: false
                val safeRoomAction = payload.stringValue("safeRoomAction")?.ifBlank { null } ?: "kick"
                val dataBuffer = payload.boolValue("dataBuffer") ?: false
                val bufferType = payload.stringValue("bufferType")?.ifBlank { null } ?: "all"
                val signAssist = payload.signAssistValue("signAssist")

                val createOptions = CreateMediaSFURoomOptions(
                    action = "create",
                    duration = duration,
                    capacity = capacity,
                    userName = userName,
                    scheduledDate = scheduledDate,
                    secureCode = secureCode,
                    eventType = eventType.lowercase(),
                    recordOnly = recordOnly,
                    safeRoom = safeRoom,
                    autoStartSafeRoom = autoStartSafeRoom,
                    safeRoomAction = safeRoomAction,
                    dataBuffer = dataBuffer,
                    bufferType = bufferType,
                    signAssist = signAssist,
                    // Fields this mapping does not read (and a nested `extra` map) are sent as they are.
                    extra = mediaSfuExtraFrom(payload, CREATE_PAYLOAD_KEYS)
                )

                createRoomOnMediaSfu(
                    CreateMediaSFUOptions(
                        payload = createOptions,
                        apiUserName = trimmedUser,
                        apiKey = trimmedKey,
                        localLink = localLink,
                        cloudRoomsEndpoint = cloudRoomsEndpoint
                    )
                )
            }

            "join" -> {
                val userName = payload.stringValue("userName")
                val meetingId = payload.stringValue("meetingID")
                    ?: payload.stringValue("roomName")
                if (meetingId.isNullOrBlank() || userName.isNullOrBlank()) {
                    return errorResult("Joining a room requires both meetingID and userName")
                }

                val isLevel = payload.stringValue("islevel")?.ifBlank { null } ?: "0"
                val adminPasscode = payload.stringValue("adminPasscode")?.ifBlank { null }

                val joinOptions = JoinMediaSFURoomOptions(
                    action = "join",
                    meetingID = meetingId,
                    userName = userName,
                    adminPasscode = adminPasscode,
                    islevel = isLevel,
                    extra = mediaSfuExtraFrom(payload, JOIN_PAYLOAD_KEYS)
                )

                joinRoomOnMediaSfu(
                    JoinMediaSFUOptions(
                        payload = joinOptions,
                        apiUserName = trimmedUser,
                        apiKey = trimmedKey,
                        localLink = localLink,
                        cloudRoomsEndpoint = cloudRoomsEndpoint
                    )
                )
            }

            else -> errorResult("Unsupported action '$action'")
        }
    } catch (error: Throwable) {
        errorResult("Failed to ${action} room: ${error.message ?: "Unknown error"}")
    }
}

/** Keys [createJoinRoom] reads itself, or that only steer the client (where to send the request). */
private val CLIENT_PAYLOAD_KEYS = setOf("localLink", "link", "cloudRoomsEndpoint", "roomsEndpoint")
private val CREATE_PAYLOAD_KEYS = CLIENT_PAYLOAD_KEYS + setOf(
    "action", "userName", "duration", "capacity", "scheduledDate", "secureCode", "eventType", "recordOnly", "safeRoom",
    "autoStartSafeRoom", "safeRoomAction", "dataBuffer", "bufferType", "signAssist"
)
private val JOIN_PAYLOAD_KEYS = CLIENT_PAYLOAD_KEYS + setOf("action", "userName", "meetingID", "roomName", "islevel", "adminPasscode")

internal fun Map<String, Any?>.stringValue(key: String): String? {
    val raw = this[key] ?: return null
    val value = when (raw) {
        is String -> raw
        is Number -> {
            val doubleValue = raw.toDouble()
            if (doubleValue % 1.0 == 0.0) {
                doubleValue.toLong().toString()
            } else {
                doubleValue.toString()
            }
        }
        is Boolean -> raw.toString()
        else -> null
    }

    return value?.trim()?.takeIf { it.isNotEmpty() }
}

internal fun Map<String, Any?>.intValue(key: String): Int? {
    val raw = this[key] ?: return null
    return when (raw) {
        is Number -> raw.toInt()
        is String -> raw.trim().toDoubleOrNull()?.toInt()
        else -> null
    }
}

private fun Map<String, Any?>.longValue(key: String): Long? {
    val raw = this[key] ?: return null
    return when (raw) {
        is Number -> raw.toLong()
        is String -> raw.trim().toDoubleOrNull()?.toLong()
        else -> null
    }
}

/** `true` or a map of { signers, avatar, voice, required }, as the REST API takes it; anything else is not asked. */
internal fun Map<String, Any?>.signAssistValue(key: String): SignAssistOptions? {
    return when (val raw = this[key]) {
        true -> SignAssistOptions()
        is SignAssistOptions -> raw
        is Map<*, *> -> {
            @Suppress("UNCHECKED_CAST")
            val map = raw as Map<String, Any?>
            SignAssistOptions(
                signers = (map["signers"] as? List<*>)?.map { it.toString() },
                avatar = map["avatar"] as? Boolean,
                voice = map["voice"] as? Boolean,
                required = map["required"] as? Boolean
            )
        }
        else -> null
    }
}

internal fun Map<String, Any?>.boolValue(key: String): Boolean? {
    val raw = this[key] ?: return null
    return when (raw) {
        is Boolean -> raw
        is Number -> raw.toInt() != 0
        is String -> {
            when (raw.trim().lowercase()) {
                "true", "1", "yes", "y" -> true
                "false", "0", "no", "n" -> false
                else -> null
            }
        }
        else -> null
    }
}

private fun errorResult(message: String): CreateJoinRoomResult = CreateJoinRoomResult(
    data = CreateJoinRoomError(error = message, success = false),
    success = false
)

internal fun CreateJoinRoomResponse.normalizedForEndpoint(endpoint: String): CreateJoinRoomResponse {
    val origin = endpoint.trimEnd('/')
    val correctedLink = if (link.contains(".mediasfu.com") && link.startsWith("https://.")) {
        origin
    } else if (link == "https://mediasfu.com" || link == "https://mediasfu.com") { // ENDPOINT_TOGGLE
        origin
    } else {
        link
    }
    
    val basePublicHost = "https://.mediasfu.com"
    var correctedPublicUrl = publicURL
    
    if (publicURL.startsWith(basePublicHost)) {
        correctedPublicUrl = publicURL.replace(basePublicHost, origin)
    } else if (publicURL.startsWith("https://mediasfu.com/meet/")) { // ENDPOINT_TOGGLE
        correctedPublicUrl = publicURL.replace("https://mediasfu.com/meet/", "$origin/meet/") // ENDPOINT_TOGGLE
    } else if (publicURL.startsWith("https://mediasfu.com/meet/")) {
        correctedPublicUrl = publicURL.replace("https://mediasfu.com/meet/", "$origin/meet/")
    }
    
    return copy(link = correctedLink, publicURL = correctedPublicUrl)
}
