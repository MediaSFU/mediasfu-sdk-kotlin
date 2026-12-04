package com.mediasfu.sdk.methods.breakout_rooms_methods

import com.mediasfu.sdk.socket.SocketManager
import com.mediasfu.sdk.util.Logger
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.datetime.Clock
import kotlin.math.ceil

// breakout-rooms-v2 (Nov 28 2026): the client side of the server-owned breakout timer.
// The server owns the deadline (endsAt, epoch ms) and ends the rooms itself; clients only show it. serverNow (the
// server's clock when it sent the update) corrects for a client clock that is off. One store per app: a meeting joins
// one room at a time.

/** The "returning to the main room" warning comes this long before the end. */
const val BREAKOUT_WARNING_BEFORE_MS: Long = 60_000L

/** Shown once per deadline, [BREAKOUT_WARNING_BEFORE_MS] before the end. */
const val BREAKOUT_WARNING_MESSAGE = "Returning to the main room in 60 seconds"

/** Shown when the server ends the rooms because the timer ran out. */
const val BREAKOUT_TIME_UP_MESSAGE = "Breakout rooms have ended: time is up"

/** Seconds the host's **+5 min** adds. */
const val BREAKOUT_EXTEND_SECONDS = 300

/** Timer lengths offered when starting breakout rooms (label to seconds; 0 = no timer). Server bounds: 60 s to 8 h. */
val BREAKOUT_DURATION_CHOICES: List<Pair<String, Int>> = listOf(
    "No timer" to 0,
    "5 min" to 300,
    "10 min" to 600,
    "15 min" to 900,
    "20 min" to 1200,
    "30 min" to 1800,
    "45 min" to 2700,
    "60 min" to 3600,
)

/**
 * The breakout timer as this device sees it.
 *
 * @property endsAt Deadline on this device's clock (ms since epoch), or null when no timer runs.
 * @property timerSeconds The timer's length as the host set it (seconds), when known.
 */
data class BreakoutTimerState(
    val endsAt: Long? = null,
    val timerSeconds: Int? = null,
)

private fun positiveLong(value: Any?): Long? {
    val number = when (value) {
        is Number -> value.toDouble()
        is String -> value.toDoubleOrNull()
        else -> null
    } ?: return null
    if (number.isNaN() || number.isInfinite() || number <= 0) return null
    return kotlin.math.round(number).toLong()
}

internal fun breakoutNowMs(): Long = Clock.System.now().toEpochMilliseconds()

/** The page-wide breakout timer. Collect [state]; apply server updates with [set]. */
object BreakoutTimer {
    private val _state = MutableStateFlow(BreakoutTimerState())
    val state: StateFlow<BreakoutTimerState> = _state.asStateFlow()

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private var warning: Job? = null

    /** Current value of [state]. */
    val current: BreakoutTimerState get() = _state.value

    /**
     * Apply a server update: [endsAt] moves onto this device's clock with [serverNow] (`endsAt + (now - serverNow)`).
     * A new deadline replaces the old one. [now] is for tests.
     */
    fun set(endsAt: Any?, serverNow: Any? = null, timerSeconds: Any? = null, now: Long = breakoutNowMs()): BreakoutTimerState {
        val serverEndsAt = positiveLong(endsAt)
        val server = positiveLong(serverNow)
        val skew = if (server != null) now - server else 0L
        val next = BreakoutTimerState(
            endsAt = serverEndsAt?.let { it + skew },
            timerSeconds = positiveLong(timerSeconds)?.toInt(),
        )
        _state.value = next
        return next
    }

    /** No timer: clears the countdown and any scheduled warning. */
    fun clear() {
        warning?.cancel()
        warning = null
        if (_state.value.endsAt == null && _state.value.timerSeconds == null) return
        _state.value = BreakoutTimerState()
    }

    /** Milliseconds left (0 when over), or null when no timer runs. */
    fun remainingMs(now: Long = breakoutNowMs()): Long? {
        val endsAt = _state.value.endsAt ?: return null
        val left = endsAt - now
        return if (left < 0) 0 else left
    }

    /**
     * Schedule the "returning to the main room" warning for the current deadline (a new deadline replaces it).
     * Nothing is scheduled when the deadline is already inside the warning window. Returns the delay in ms, or null
     * when nothing was scheduled.
     */
    fun scheduleWarning(now: Long = breakoutNowMs(), warn: () -> Unit): Long? {
        warning?.cancel()
        warning = null
        val endsAt = _state.value.endsAt ?: return null
        val delayMs = endsAt - BREAKOUT_WARNING_BEFORE_MS - now
        if (delayMs <= 0) return null
        warning = scope.launch {
            delay(delayMs)
            warning = null
            try {
                warn()
            } catch (error: Throwable) {
                Logger.e("BreakoutTimer", "Breakout warning failed: ${error.message}")
            }
        }
        return delayMs
    }

    /** True while a warning is scheduled (for tests). */
    internal val hasScheduledWarning: Boolean get() = warning?.isActive == true
}

/** "4:05", "1:02:03"; empty when no timer runs. */
fun formatBreakoutRemaining(ms: Long?): String {
    if (ms == null) return ""
    val total = ceil(ms / 1000.0).toLong()
    val h = total / 3600
    val m = (total % 3600) / 60
    val s = (total % 60).toString().padStart(2, '0')
    return if (h > 0) "$h:${m.toString().padStart(2, '0')}:$s" else "$m:$s"
}

/** Result of [validateBreakoutRoomPlan]: [reason] is the server's own sentence when [ok] is false. */
data class BreakoutValidationResult(val ok: Boolean, val reason: String? = null)

/**
 * The host's room plan, checked before it is sent, with the server's own reasons (the server checks again).
 * Starting needs at least one assigned participant and no empty room; an edit of running rooms ([allowEmptyRooms])
 * may leave rooms empty. A name may be in one room only.
 */
fun validateBreakoutRoomPlan(
    rooms: List<List<String>>,
    itemPageLimit: Int? = null,
    allowEmptyRooms: Boolean = false,
): BreakoutValidationResult {
    if (rooms.isEmpty()) return BreakoutValidationResult(false, "Add at least one breakout room")
    val limit = itemPageLimit?.takeIf { it > 0 }
    val seen = mutableMapOf<String, Int>()
    var assigned = 0
    rooms.forEachIndexed { index, room ->
        val label = "Room ${index + 1}"
        if (room.isEmpty() && !allowEmptyRooms) return BreakoutValidationResult(false, "$label is empty")
        if (limit != null && room.size > limit) {
            return BreakoutValidationResult(false, "$label has more than $limit participants")
        }
        for (name in room) {
            if (name.isEmpty()) return BreakoutValidationResult(false, "$label has a participant without a valid name")
            val other = seen[name]
            if (other != null) {
                return BreakoutValidationResult(
                    false,
                    if (other == index + 1) "$name is listed twice in $label" else "$name is in both Room $other and $label"
                )
            }
            seen[name] = index + 1
            assigned++
        }
    }
    if (!allowEmptyRooms && assigned == 0) return BreakoutValidationResult(false, "Assign at least one participant")
    return BreakoutValidationResult(true)
}

/**
 * The start (or edit) payload for breakout rooms. `durationSeconds` goes only on `startBreakout`, and only for a
 * timer (0 or less means no timer).
 */
fun breakoutStartPayload(
    emitName: String,
    breakoutRooms: List<List<Map<String, Any?>>>,
    newParticipantAction: String,
    roomName: String,
    durationSeconds: Int = 0,
): Map<String, Any?> {
    val payload = mutableMapOf<String, Any?>(
        "breakoutRooms" to breakoutRooms,
        "newParticipantAction" to newParticipantAction,
        "roomName" to roomName,
    )
    if (emitName == "startBreakout" && durationSeconds > 0) payload["durationSeconds"] = durationSeconds
    return payload
}

/**
 * The host's **+5 min** (or any [addSeconds]): emits `updateBreakoutTimer { roomName, addSeconds }`. On success the
 * ack's deadline replaces the timer; on refusal [showAlert] gets the server's reason.
 */
fun extendBreakoutTimer(
    socket: SocketManager?,
    roomName: String,
    addSeconds: Int = BREAKOUT_EXTEND_SECONDS,
    showAlert: com.mediasfu.sdk.model.ShowAlert? = null,
) {
    if (socket == null) {
        showAlert?.invoke("Could not change the timer", "danger", 3000)
        return
    }
    socket.emitWithAck("updateBreakoutTimer", mapOf("roomName" to roomName, "addSeconds" to addSeconds)) { ack ->
        @Suppress("UNCHECKED_CAST")
        val response = ack as? Map<String, Any?>
        val success = response?.get("success") == true || response?.get("success")?.toString() == "true"
        if (success) {
            if (response?.get("endsAt") != null) {
                BreakoutTimer.set(
                    endsAt = response["endsAt"],
                    serverNow = response["serverNow"],
                    timerSeconds = BreakoutTimer.current.timerSeconds,
                )
            }
        } else {
            val reason = (response?.get("reason") as? String)?.takeIf { it.isNotBlank() } ?: "Could not change the timer"
            showAlert?.invoke(reason, "danger", 3000)
        }
    }
}
