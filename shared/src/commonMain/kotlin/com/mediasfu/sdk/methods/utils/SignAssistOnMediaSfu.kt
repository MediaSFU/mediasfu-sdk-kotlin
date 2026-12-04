package com.mediasfu.sdk.methods.utils

import com.mediasfu.sdk.network.httpClient
import com.mediasfu.sdk.network.mediaSfuJson
import io.ktor.client.request.get
import io.ktor.client.request.header
import io.ktor.client.request.post
import io.ktor.client.request.setBody
import io.ktor.http.ContentType
import io.ktor.http.contentType
import io.ktor.client.statement.bodyAsText
import io.ktor.http.HttpHeaders
import io.ktor.http.encodeURLPathPart
import io.ktor.http.isSuccess
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.decodeFromJsonElement
import kotlinx.serialization.json.jsonPrimitive

/**
 * What a room create may ask of the sign-language assistant (MediaSFU Cloud, sign-assist-developer-v1).
 *
 * `SignAssistOptions()` with nothing set is the same as `signAssist: true` in the REST API: read the creating user's
 * signing, with the avatar on. Billed per started minute from the account's sign credit only.
 *
 * @property signers Participant names (2-10 letters or digits, starting with a letter; at most 4) whose signing is read.
 *   Defaults to the creating `userName`. An empty list with the avatar on is avatar-only.
 * @property avatar Show the signing avatar. Default true.
 * @property voice Speak what the signers sign into the room as the assistant's own audio. Needs a signer. Default false.
 * @property required Refuse the whole create when the assistant cannot come. Default true; false opens the room without it.
 */
@Serializable
data class SignAssistOptions(
    val signers: List<String>? = null,
    val avatar: Boolean? = null,
    val voice: Boolean? = null,
    val required: Boolean? = null
)

/** Codes MediaSFU answers when it refuses sign assist (a refused create's `code`, or [SignAssistCreateResult.reason]). */
object SignAssistRefusalCode {
    const val INVALID = "SIGN_ASSIST_INVALID"
    const val UNAVAILABLE = "SIGN_ASSIST_UNAVAILABLE"
    const val BUSY = "SIGN_ASSIST_BUSY"
    const val KEY_NOT_ALLOWED = "SIGN_ASSIST_KEY_NOT_ALLOWED"
    const val PRODUCTION_ONLY = "SIGN_ASSIST_PRODUCTION_ONLY"
    const val NOT_ENABLED = "SIGN_ASSIST_NOT_ENABLED"
    const val SUBSCRIPTION_REQUIRED = "SIGN_ASSIST_SUBSCRIPTION_REQUIRED"
    const val NAME_RESERVED = "SIGN_ASSIST_NAME_RESERVED"
    const val CREDITS_REQUIRED = "SIGN_CREDITS_REQUIRED"
    const val NOT_FOUND = "SIGN_ASSIST_NOT_FOUND"
}

/**
 * `signAssist` in a create answer, as MediaSFU returns it. A refused assistant carries only [state] and [reason].
 *
 * @property state "joining", "joined", "ended" or "refused".
 * @property ratePerMinuteUsd Per started minute, in US dollars, from sign credit.
 * @property reason Why the assistant did not come (state "refused"), for example [SignAssistRefusalCode.CREDITS_REQUIRED].
 */
@Serializable
data class SignAssistCreateResult(
    val state: String,
    val member: String? = null,
    val ratePerMinuteUsd: Double? = null,
    val maxMinutes: Int? = null,
    val avatar: Boolean? = null,
    val signers: List<String>? = null,
    val voice: Boolean? = null,
    val reason: String? = null
)

/** Where to read the assistant's captions: send [token] as a Bearer header, never in the URL. [expiresAt] is ISO time. */
@Serializable
data class SignAssistCaptionStream(
    val url: String,
    val token: String,
    val expiresAt: String
)

/**
 * The assistant in a room, from `GET /v1/rooms/:roomName/sign-assist` or `.../sign-assist/stop`.
 *
 * @property state "starting", "joining", "joined" or "ended".
 * @property minutes Minutes billed so far.
 * @property captions Present on the status read while the assistant is in the room; null once it has ended.
 */
@Serializable
data class SignAssistStatus(
    val state: String,
    val room: String,
    val minutes: Int = 0,
    val chargedUsd: Double = 0.0,
    val ratePerMinuteUsd: Double = 0.0,
    val maxMinutes: Int = 0,
    val avatar: Boolean = false,
    val signers: List<String> = emptyList(),
    val voice: Boolean = false,
    val stopReason: String? = null,
    val startedAt: String? = null,
    val endedAt: String? = null,
    val captions: SignAssistCaptionStream? = null
)

/**
 * Options for [getSignAssistOnMediaSfu] and [stopSignAssistOnMediaSfu].
 *
 * @property roomName The room's name, as the create answered it.
 * @property cloudRoomsEndpoint The MediaSFU Cloud rooms endpoint. Community Edition servers have no sign assistant.
 */
data class SignAssistOnMediaSfuOptions(
    val roomName: String,
    val apiUserName: String,
    val apiKey: String,
    val cloudRoomsEndpoint: String = MEDIA_SFU_CLOUD_ROOMS_ENDPOINT,
    /** Stop only: fields to send in the request body, for server fields this SDK does not type yet. */
    val extra: JsonObject? = null
)

/** The answer of a sign assist call: [data] on success, else [error] (with the server's `code` when it sent one). */
data class SignAssistOnMediaSfuResult(
    val success: Boolean,
    val data: SignAssistStatus? = null,
    val error: CreateJoinRoomError? = null,
    /** The server's whole JSON reply, as received, on success and on refusal. */
    val raw: JsonObject? = null
)

private val SIGN_ASSIST_ROOM_NAME = Regex("^[a-z0-9_-]{4,80}$", RegexOption.IGNORE_CASE)

/** The sign-assist URL for a room on the given MediaSFU Cloud rooms endpoint. */
fun resolveSignAssistEndpoint(
    roomName: String,
    stop: Boolean = false,
    cloudRoomsEndpoint: String = MEDIA_SFU_CLOUD_ROOMS_ENDPOINT
): String = "${normalizeCloudRoomsEndpoint(cloudRoomsEndpoint)}/${roomName.encodeURLPathPart()}/sign-assist" +
    if (stop) "/stop" else ""

/** Reads a sign assist answer: `{ signAssist }` on a 2xx, else the refusal with the server's message and code. */
internal fun parseSignAssistAnswer(statusCode: Int, bodyText: String?, verb: String): SignAssistOnMediaSfuResult {
    val body = parseMediaSfuReply(bodyText)
    val block = body?.get("signAssist") as? JsonObject
    if (statusCode in 200..299 && block != null) {
        val status = runCatching { mediaSfuJson.decodeFromJsonElement<SignAssistStatus>(block) }.getOrNull()
        if (status != null) return SignAssistOnMediaSfuResult(success = true, data = status, raw = body)
    }
    val message = body?.text("error") ?: body?.text("message") ?: "HTTP error! Status: $statusCode"
    return SignAssistOnMediaSfuResult(
        success = false,
        error = CreateJoinRoomError(
            error = "Unable to $verb sign assist, $message",
            success = false,
            code = body?.text("code"),
            status = statusCode
        ),
        raw = body
    )
}

private fun JsonObject.text(key: String): String? =
    runCatching { this[key]?.jsonPrimitive?.contentOrNull }.getOrNull()?.takeIf { it.isNotBlank() }

private fun signAssistRefusal(error: String, code: String? = null) = SignAssistOnMediaSfuResult(
    success = false,
    error = CreateJoinRoomError(error = error, success = false, code = code)
)

private suspend fun callSignAssist(options: SignAssistOnMediaSfuOptions, stop: Boolean): SignAssistOnMediaSfuResult {
    val verb = if (stop) "stop" else "read"
    if (options.apiUserName.length < 6 || options.apiKey.length != 64 ||
        options.apiUserName == "yourAPIUSERNAME" || options.apiKey == "yourAPIKEY"
    ) {
        return signAssistRefusal("Invalid credentials")
    }
    if (!SIGN_ASSIST_ROOM_NAME.matches(options.roomName)) return signAssistRefusal("Invalid room name")
    val url = resolveSignAssistEndpoint(options.roomName, stop, options.cloudRoomsEndpoint)
    return runCatching {
        val response = if (stop) {
            val sent = withMediaSfuExtra(JsonObject(emptyMap()), options.extra)
            httpClient.post(url) {
                header(HttpHeaders.Authorization, "Bearer ${options.apiUserName}:${options.apiKey}")
                if (sent.isNotEmpty()) {
                    contentType(ContentType.Application.Json)
                    setBody(sent)
                }
            }
        } else {
            httpClient.get(url) { header(HttpHeaders.Authorization, "Bearer ${options.apiUserName}:${options.apiKey}") }
        }
        parseSignAssistAnswer(response.status.value, response.bodyAsText(), verb)
    }.getOrElse { error ->
        signAssistRefusal("Unable to $verb sign assist, ${error.message ?: "unknown error"}")
    }
}

/**
 * Reads the sign-language assistant in a room the account created with `signAssist`: its state, minutes and charge so
 * far, and [SignAssistStatus.captions] for reading its captions in your own player while it is in the room. A room
 * without an assistant answers code [SignAssistRefusalCode.NOT_FOUND].
 *
 * ```kotlin
 * val status = getSignAssistOnMediaSfu(SignAssistOnMediaSfuOptions(roomName, apiUserName, apiKey))
 * if (status.success) println("${status.data?.state} ${status.data?.minutes}")
 * ```
 */
suspend fun getSignAssistOnMediaSfu(options: SignAssistOnMediaSfuOptions): SignAssistOnMediaSfuResult =
    callSignAssist(options, stop = false)

/** Stops the sign-language assistant in a room now; billing stops with it. Answers the final state ("ended"). */
suspend fun stopSignAssistOnMediaSfu(options: SignAssistOnMediaSfuOptions): SignAssistOnMediaSfuResult =
    callSignAssist(options, stop = true)
