package com.mediasfu.sdk.socket

import com.mediasfu.sdk.model.SocketConfig
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.datetime.Clock

/**
 * Reasons a media node sends with `connection-rejected { reason, stage }` (media admission v2) just before it closes
 * a refused handshake.
 */
val MEDIA_CONNECTION_REJECTION_REASONS: List<String> = listOf(
    "invalid-credentials",
    "meeting-minutes-unavailable",
    "api-check-failed",
    "invalid-request",
    "rejected-before-connection-success"
)

private val PERMANENT_REJECTIONS = setOf(
    "invalid-credentials",
    "meeting-minutes-unavailable",
    "invalid-request"
)

/** How long [connectMediaSocket] waits for `connection-success` (or a refusal) by default. */
const val MEDIA_SOCKET_CONNECT_TIMEOUT_MS: Long = 12_000L

/** Where a media socket connection attempt stopped. */
enum class MediaSocketConnectPhase(val wireName: String) {
    /** The transport never opened (offline, DNS, TLS, firewall, server down). */
    BEFORE_OPEN("before-open"),

    /** The transport opened but closed or errored before `connection-success`. */
    AFTER_OPEN("after-open"),

    /** The server refused the handshake and said why ([MediaSocketConnectException.reason]). */
    REJECTED("rejected"),

    /** Nothing settled in time. */
    TIMEOUT("timeout")
}

/** Maps any reason from the server onto a known one (unknown values become `rejected-before-connection-success`). */
fun normalizeRejectionReason(reason: Any?): String {
    val value = reason?.toString()
    return if (value != null && value in MEDIA_CONNECTION_REJECTION_REASONS) value else "rejected-before-connection-success"
}

/**
 * Thrown when a media socket cannot be used.
 *
 * [phase] says where the attempt stopped, [reason]/[stage] carry the server's `connection-rejected` verdict,
 * [elapsedMs] and [online] help tell a device/network problem from a refusal, and [retryable] is false for
 * rejections that cannot succeed with the same credentials. [userMessage] is a sentence for an end user.
 */
class MediaSocketConnectException(
    val phase: MediaSocketConnectPhase,
    val reason: String? = null,
    val stage: String? = null,
    val elapsedMs: Long = 0,
    val online: Boolean? = null,
    val transportError: String? = null,
    val link: String? = null
) : Exception() {

    val retryable: Boolean
        get() = !(phase == MediaSocketConnectPhase.REJECTED && reason != null && reason in PERMANENT_REJECTIONS)

    /** Technical one-liner for logs (never carries credentials). */
    override val message: String
        get() {
            val facts = buildList {
                add("phase: ${phase.wireName}")
                add("after ${if (elapsedMs < 0) 0 else elapsedMs} ms")
                online?.let { add("online: $it") }
                stage?.takeIf { it.isNotEmpty() }?.let { add("stage: $it") }
            }
            val tail = " (${facts.joinToString(", ")})"
            return when (phase) {
                MediaSocketConnectPhase.REJECTED ->
                    "Media server rejected the connection: ${reason ?: "rejected-before-connection-success"}$tail"
                MediaSocketConnectPhase.TIMEOUT -> "Timed out connecting to media socket$tail"
                MediaSocketConnectPhase.AFTER_OPEN ->
                    "Media socket closed before the room was ready: ${transportError ?: "unknown"}$tail"
                MediaSocketConnectPhase.BEFORE_OPEN ->
                    "Error connecting to media socket: ${transportError ?: "unknown"}$tail"
            }
        }

    /** A sentence suitable for an alert shown to the person joining. */
    val userMessage: String
        get() {
            if (phase == MediaSocketConnectPhase.REJECTED) {
                return when (reason) {
                    "invalid-credentials" ->
                        "The room did not accept these credentials. Check the room ID and your access, or rejoin the room."
                    "meeting-minutes-unavailable" ->
                        "This room cannot start because its account has no meeting minutes left. Contact the room host."
                    "invalid-request" ->
                        "The connection request was incomplete or invalid. Check the room details and try again."
                    "api-check-failed" ->
                        "The media server could not verify this room right now. Please try again shortly."
                    else -> "The media server closed the connection before the room was ready. Please try again."
                }
            }
            if (online == false) return "You appear to be offline. Check your internet connection and try again."
            return when (phase) {
                MediaSocketConnectPhase.BEFORE_OPEN ->
                    "Could not reach the media server. Check your network or firewall and try again."
                MediaSocketConnectPhase.TIMEOUT -> "Connecting to the media server timed out. Please try again."
                else -> "The media server closed the connection before the room was ready. Please try again."
            }
        }

    override fun toString(): String = "MediaSocketConnectException: $message"
}

/** User-facing text for any connection error; [fallback] for errors that are not [MediaSocketConnectException]. */
fun describeMediaSocketError(
    error: Throwable?,
    fallback: String = "Unable to connect. Check your credentials and try again."
): String = (error as? MediaSocketConnectException)?.userMessage ?: fallback

/** False only for rejections that cannot succeed on retry with the same credentials. */
fun isRetryableMediaSocketError(error: Throwable?): Boolean =
    (error as? MediaSocketConnectException)?.retryable ?: true

/**
 * Connects [socket] to a media node and waits for its admission verdict (media admission v2).
 *
 * The node emits `connection-success` once it has checked the credentials, or `connection-rejected { reason, stage }`
 * and closes. The listeners are registered before the transport opens, so a fast refusal is never missed. Throws a
 * [MediaSocketConnectException] that says where the attempt stopped; on any failure the socket is disconnected once.
 *
 * The socket's own connect/disconnect/error handlers are used during the handshake; callers set their own after
 * this returns.
 */
suspend fun connectMediaSocket(
    socket: SocketManager,
    url: String,
    config: SocketConfig = SocketConfig(transports = listOf("websocket")),
    link: String? = null,
    timeoutMs: Long = MEDIA_SOCKET_CONNECT_TIMEOUT_MS
) {
    val started = Clock.System.now().toEpochMilliseconds()
    fun elapsed() = Clock.System.now().toEpochMilliseconds() - started

    val verdict = CompletableDeferred<MediaSocketConnectException?>()
    var opened = false
    var lastTransportError: String? = null

    socket.on("connection-success") { verdict.complete(null) }
    socket.on("connection-rejected") { data ->
        verdict.complete(
            MediaSocketConnectException(
                phase = MediaSocketConnectPhase.REJECTED,
                reason = normalizeRejectionReason(data["reason"]),
                stage = data["stage"]?.toString(),
                elapsedMs = elapsed(),
                link = link
            )
        )
    }
    socket.onConnect { opened = true }
    socket.onDisconnect { why ->
        // A refusal is followed by a close; give the refusal a moment to land first.
        if (!verdict.isCompleted) {
            kotlinx.coroutines.delay(150)
            verdict.complete(
                MediaSocketConnectException(
                    phase = if (opened) MediaSocketConnectPhase.AFTER_OPEN else MediaSocketConnectPhase.BEFORE_OPEN,
                    elapsedMs = elapsed(),
                    transportError = why,
                    link = link
                )
            )
        }
    }
    socket.onError { error ->
        lastTransportError = error.message ?: error.toString()
        if (!opened && !verdict.isCompleted) {
            verdict.complete(
                MediaSocketConnectException(
                    phase = MediaSocketConnectPhase.BEFORE_OPEN,
                    elapsedMs = elapsed(),
                    transportError = lastTransportError,
                    link = link
                )
            )
        }
    }

    // The platform must not wait for connection-success itself: this function does, and it also hears refusals.
    val connectScope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    connectScope.launch {
        val result = runCatching { socket.connect(url, config.copy(waitForConnectionSuccess = false)) }
            .getOrElse { Result.failure(it) }
        result.exceptionOrNull()?.let { error ->
            lastTransportError = error.message ?: error.toString()
            if (!opened && !verdict.isCompleted) {
                verdict.complete(
                    MediaSocketConnectException(
                        phase = MediaSocketConnectPhase.BEFORE_OPEN,
                        elapsedMs = elapsed(),
                        transportError = lastTransportError,
                        link = link
                    )
                )
            }
        }
    }

    val failure: MediaSocketConnectException? = try {
        // Wrapped, so a success (null verdict) is told apart from the timeout (null result).
        val settled = withTimeoutOrNull(timeoutMs) { listOf(verdict.await()) }
        settled?.first() ?: if (settled != null) null else MediaSocketConnectException(
            phase = MediaSocketConnectPhase.TIMEOUT,
            elapsedMs = elapsed(),
            transportError = lastTransportError,
            link = link
        )
    } finally {
        socket.off("connection-success")
        socket.off("connection-rejected")
        socket.onConnect { }
        socket.onDisconnect { }
        socket.onError { }
    }

    if (failure != null) {
        connectScope.cancel()
        runCatching { socket.disconnect() }
        throw failure
    }
}
