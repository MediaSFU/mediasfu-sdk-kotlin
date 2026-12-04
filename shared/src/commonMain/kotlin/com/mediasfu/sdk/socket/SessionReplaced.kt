package com.mediasfu.sdk.socket

import com.mediasfu.sdk.model.ShowAlert
import kotlinx.datetime.Clock

/** participant-rejoin-v1: what a replaced connection tells its user. */
const val SESSION_REPLACED_MESSAGE: String = "You joined from another tab or device."

/** The longer explanation under [SESSION_REPLACED_MESSAGE]. */
const val SESSION_REPLACED_DETAIL: String = "This window left the room so the other one could stay."

private var replacedAtMs: Long? = null

private fun nowMs(): Long = Clock.System.now().toEpochMilliseconds()

/**
 * True when `session-replaced` arrived in the last [withinMs] ms: the disconnect that follows is expected and is not
 * reported as a lost connection, and nothing rejoins on its own.
 */
fun wasSessionReplaced(withinMs: Long = 15_000L, now: Long = nowMs()): Boolean {
    val at = replacedAtMs ?: return false
    return now - at < withinMs
}

/** Forgets a replacement (after "Use this one"). */
fun clearSessionReplaced() {
    replacedAtMs = null
}

/**
 * Options for [sessionReplaced].
 *
 * [showPrompt] shows "You joined from another tab or device." with **Close** and **Use this one**; without it,
 * [showAlert] says the same. [useThisOne] reconnects with the credentials this connection used.
 */
data class SessionReplacedOptions(
    val data: Map<String, Any?>? = null,
    val showAlert: ShowAlert? = null,
    val showPrompt: ((useThisOne: (suspend () -> Unit)?) -> Unit)? = null,
    val useThisOne: (suspend () -> Unit)? = null,
    val now: Long = nowMs()
)

/**
 * Handles `session-replaced`: a newer connection of this participant took over the room (another tab or device).
 * It says so and never rejoins by itself; the person may choose **Use this one**.
 */
fun sessionReplaced(options: SessionReplacedOptions) {
    replacedAtMs = options.now
    val prompt = options.showPrompt
    if (prompt != null) {
        prompt(options.useThisOne)
    } else {
        options.showAlert?.invoke(SESSION_REPLACED_MESSAGE, "danger", 8_000)
    }
}
