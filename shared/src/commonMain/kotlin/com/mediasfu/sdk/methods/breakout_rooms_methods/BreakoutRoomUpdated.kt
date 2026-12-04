package com.mediasfu.sdk.methods.breakout_rooms_methods
import com.mediasfu.sdk.util.Logger

import com.mediasfu.sdk.consumers.OnScreenChangesOptions
import com.mediasfu.sdk.consumers.OnScreenChangesParameters
import com.mediasfu.sdk.consumers.RePortOptions
import com.mediasfu.sdk.consumers.RePortParameters
import com.mediasfu.sdk.consumers.RePortType
import com.mediasfu.sdk.model.BreakoutParticipant
import com.mediasfu.sdk.model.OnScreenChangesType
import com.mediasfu.sdk.model.Participant
import com.mediasfu.sdk.model.ShowAlert

/**
 * Data class representing breakout room update information.
 */
data class BreakoutRoomUpdatedData(
    val forHost: Boolean? = null,
    val newRoom: Int? = null,
    val members: List<Participant>? = null,
    val breakoutRooms: List<List<BreakoutParticipant>>? = null,
    val status: String? = null, // "started", "ended", etc.
    /** breakout-rooms-v2: the server's deadline (epoch ms on the server's clock); absent without a timer. */
    val endsAt: Long? = null,
    /** The server's clock when it sent the update (corrects a client clock that is off). */
    val serverNow: Long? = null,
    /** The timer's length as the host set it (seconds). */
    val timerSeconds: Int? = null,
    /** Why the rooms ended: "host" or "timer" (on "ended"). */
    val endReason: String? = null,
    /** Only the timer changed: touch nothing else. */
    val timerOnly: Boolean? = null,
    /** The host's current room (-1 for the main room); a reconnecting host takes it back. */
    val hostBreakoutRoom: Int? = null,
)

/**
 * breakout-rooms-v2 page hooks: the member's own room page on start or move, page 0 on end. Implementers that
 * predate v2 return null from [BreakoutRoomUpdatedParameters.breakoutPages] and keep today's behaviour.
 *
 * @property member This participant's member name.
 * @property currentUserPage The page on screen.
 * @property mainRoomsLength Pages before the first breakout room page.
 * @property pageCount Pages available.
 * @property openPage Shows a page; breakRoom is the breakout room it belongs to (-1 for the main room).
 */
class BreakoutPageHooks(
    val member: String,
    val currentUserPage: Int,
    val mainRoomsLength: Int,
    val pageCount: Int,
    val openPage: suspend (page: Int, breakRoom: Int) -> Unit,
)

/**
 * Type definitions for breakout room updates.
 */
typealias UpdateBreakoutRooms = (List<List<BreakoutParticipant>>) -> Unit
typealias UpdateBreakOutRoomStarted = (Boolean) -> Unit
typealias UpdateBreakOutRoomEnded = (Boolean) -> Unit
typealias UpdateHostNewRoom = (Int) -> Unit
typealias UpdateMeetingDisplayType = (String) -> Unit
typealias UpdateParticipantsAll = (List<Participant>) -> Unit
typealias UpdateParticipants = (List<Participant>) -> Unit

/**
 * Abstract class for parameters.
 */
interface BreakoutRoomUpdatedParameters :
    OnScreenChangesParameters,
    RePortParameters {
    
    val breakOutRoomStarted: Boolean
    val breakOutRoomEnded: Boolean
    val breakoutRooms: List<List<BreakoutParticipant>>
    val hostNewRoom: Int
    override val islevel: String
    val participantsAll: List<Participant>
    override val participants: List<Participant>
    val meetingDisplayType: String
    val prevMeetingDisplayType: String
    
    val updateBreakoutRooms: UpdateBreakoutRooms
    val updateBreakOutRoomStarted: UpdateBreakOutRoomStarted
    val updateBreakOutRoomEnded: UpdateBreakOutRoomEnded
    val updateHostNewRoom: UpdateHostNewRoom
    val updateMeetingDisplayType: UpdateMeetingDisplayType
    val updateParticipantsAll: UpdateParticipantsAll
    val updateParticipants: UpdateParticipants
    
    val onScreenChanges: OnScreenChangesType
    val rePort: RePortType

    /** Keeps the display type in state when rooms start, so it can be restored when they end (breakout v2). */
    val updatePrevMeetingDisplayType: (String) -> Unit get() = {}

    /** Shows the breakout warning and time-up sentences (breakout v2). */
    val breakoutAlert: ShowAlert? get() = null

    /** Page hooks for the member's own room page (breakout v2); null keeps today's paging. */
    val breakoutPages: BreakoutPageHooks? get() = null
    
    override fun getUpdatedAllParams(): BreakoutRoomUpdatedParameters
}

/**
 * Options for breakout room updated.
 */
data class BreakoutRoomUpdatedOptions(
    val data: BreakoutRoomUpdatedData,
    val parameters: BreakoutRoomUpdatedParameters
)

/**
 * Type definition for breakout room updated function.
 */
typealias BreakoutRoomUpdatedType = suspend (BreakoutRoomUpdatedOptions) -> Unit

/**
 * Handles breakout room updates based on the received data and parameters.
 * 
 * ### Parameters:
 * - `options` (`BreakoutRoomUpdatedOptions`): Contains:
 *   - `data`: Breakout room update data with information like room status and participants.
 *   - `parameters`: Provides access to state and update functions, including:
 *     - `breakOutRoomStarted`, `breakOutRoomEnded`: Track breakout room states.
 *     - `islevel`: Indicates the user's permission level (e.g., host, participant).
 *     - `participantsAll`, `participants`: Lists of all and active participants in the room.
 *     - Update functions to change room states, participants, and meeting display type.
 * 
 * ### Workflow:
 * 1. **Host Room Update**:
 *    - If the data is for the host (`data.forHost`), it updates the host's room and triggers a screen update.
 * 
 * 2. **Participant Updates for Level 2 (Host/Moderator)**:
 *    - Updates the participant list if the user has a level 2 role and data for members is available.
 * 
 * 3. **Room Status Change**:
 *    - If the room `status` is "started":
 *      - Sets `breakOutRoomStarted` to true and updates display to show all participants.
 *      - Triggers a port restart for level 2 users.
 *    - If the room `status` is "ended":
 *      - Sets `breakOutRoomEnded` to true and restores the previous meeting display type.
 * 
 * ### Example Usage:
 * ```kotlin
 * val data = BreakoutRoomUpdatedData(
 *     forHost = true,
 *     newRoom = 1,
 *     status = "started",
 *     breakoutRooms = emptyList(),
 *     members = listOf(
 *         Participant(name = "John", audioID = "a1", videoID = "v1", isBanned = false)
 *     )
 * )
 * 
 * val parameters = object : BreakoutRoomUpdatedParameters {
 *     override val breakOutRoomStarted: Boolean = false
 *     override val breakOutRoomEnded: Boolean = false
 *     override val meetingDisplayType: String = "individual"
 *     // Additional required updates and properties...
 * }
 * 
 * val options = BreakoutRoomUpdatedOptions(data = data, parameters = parameters)
 * 
 * breakoutRoomUpdated(options)
 * ```
 * 
 * ### Error Handling:
 * - If an error occurs during the update process, it prints the error message in debug mode.
 */
suspend fun breakoutRoomUpdated(options: BreakoutRoomUpdatedOptions) {
    val parameters = options.parameters.getUpdatedAllParams()

    var breakOutRoomStarted = parameters.breakOutRoomStarted
    var breakOutRoomEnded = parameters.breakOutRoomEnded
    val islevel = parameters.islevel
    var participantsAll: List<Participant>
    var participants: List<Participant>
    var meetingDisplayType = parameters.meetingDisplayType
    var prevMeetingDisplayType = parameters.prevMeetingDisplayType

    val updateBreakoutRooms = parameters.updateBreakoutRooms
    val updateBreakOutRoomStarted = parameters.updateBreakOutRoomStarted
    val updateBreakOutRoomEnded = parameters.updateBreakOutRoomEnded
    val updateHostNewRoom = parameters.updateHostNewRoom
    val updateMeetingDisplayType = parameters.updateMeetingDisplayType
    val updateParticipantsAll = parameters.updateParticipantsAll
    val updateParticipants = parameters.updateParticipants
    val onScreenChanges = parameters.onScreenChanges
    val rePort = parameters.rePort
    val showAlert = parameters.breakoutAlert

    val data = options.data
    val previousMemberRoom = parameters.breakoutPages?.let { roomOf(parameters.breakoutRooms, it.member) } ?: -1

    // breakout-rooms-v2: the server-owned timer (countdown and the 60 s warning; the server ends the rooms).
    fun applyTimer() {
        if (data.status == "ended") {
            BreakoutTimer.clear()
            return
        }
        if (data.endsAt == null && data.timerSeconds == null && data.timerOnly != true) return
        BreakoutTimer.set(endsAt = data.endsAt, serverNow = data.serverNow, timerSeconds = data.timerSeconds)
        BreakoutTimer.scheduleWarning { showAlert?.invoke(BREAKOUT_WARNING_MESSAGE, "info", 6000) }
    }

    try {
        if (data.forHost == true) {
            if (data.newRoom != null) {
                updateHostNewRoom(data.newRoom)
            }
            applyTimer()
            onScreenChanges(OnScreenChangesOptions(
                changed = true,
                parameters = parameters
            ))
            return
        }

        if (data.timerOnly == true) {
            applyTimer()
            return
        }
        applyTimer()

        // The server's record of the host's room (a reconnecting host gets it back).
        if (islevel == "2" && data.hostBreakoutRoom != null && data.status != "ended" &&
            data.hostBreakoutRoom != parameters.hostNewRoom
        ) {
            updateHostNewRoom(data.hostBreakoutRoom)
        }

        if (islevel == "2" && data.members != null) {
            participantsAll = data.members.map { participant ->
                Participant(
                    isBanned = participant.isBanned,
                    name = participant.name,
                    audioID = participant.audioID,
                    videoID = participant.videoID
                )
            }
            updateParticipantsAll(participantsAll)

            participants = data.members.filter { !it.isBanned }
            updateParticipants(participants)
        }

        updateBreakoutRooms(data.breakoutRooms ?: emptyList())

        // Only the first "started" keeps the display type. The test used to read (started || !ended), so every later
        // update overwrote the kept type with "all"; the kept type now also goes to state, not only a local copy.
        if (data.status == "started" && (!breakOutRoomStarted || breakOutRoomEnded)) {
            breakOutRoomStarted = true
            breakOutRoomEnded = false
            updateBreakOutRoomStarted(true)
            updateBreakOutRoomEnded(false)

            prevMeetingDisplayType = meetingDisplayType
            parameters.updatePrevMeetingDisplayType(prevMeetingDisplayType)
            if (meetingDisplayType != "all") {
                meetingDisplayType = "all"
                updateMeetingDisplayType("all")
            }
            onScreenChanges(OnScreenChangesOptions(
                changed = true,
                parameters = parameters
            ))
            if (islevel == "2") {
                rePort(RePortOptions(restart = true, parameters = parameters))
            } else {
                openOwnRoomPage(options.parameters)
            }
        } else if (data.status == "ended") {
            breakOutRoomEnded = true
            updateBreakOutRoomEnded(true)
            // A participant goes back to the main room's first page, not whichever main page is last.
            val pages = parameters.breakoutPages
            if (islevel != "2" && pages != null && pages.currentUserPage != 0) {
                runCatching { pages.openPage(0, -1) }
                    .onFailure { Logger.e("BreakoutRoomUpdated", "Error returning to the main page: $it") }
            }

            if (prevMeetingDisplayType.isNotEmpty() && meetingDisplayType != prevMeetingDisplayType) {
                updateMeetingDisplayType(prevMeetingDisplayType)
            }
            if (data.endReason == "timer") {
                showAlert?.invoke(BREAKOUT_TIME_UP_MESSAGE, "info", 5000)
            }
            onScreenChanges(OnScreenChangesOptions(
                changed = true,
                parameters = parameters
            ))
            if (islevel == "2") {
                rePort(RePortOptions(restart = true, parameters = parameters))
            }
        } else if (data.status == "started" && breakOutRoomStarted) {
            breakOutRoomStarted = true
            breakOutRoomEnded = false
            updateBreakOutRoomStarted(true)
            updateBreakOutRoomEnded(false)
            onScreenChanges(OnScreenChangesOptions(
                changed = true,
                parameters = parameters
            ))
            if (islevel == "2") {
                rePort(RePortOptions(restart = true, parameters = parameters))
            } else {
                val member = parameters.breakoutPages?.member
                if (member != null && roomOf(data.breakoutRooms ?: emptyList(), member) != previousMemberRoom) {
                    // Moved to another room while the rooms run: follow them there.
                    openOwnRoomPage(options.parameters)
                }
            }
        }
    } catch (error: Exception) {
        Logger.e("BreakoutRoomUpdated", "Error in breakoutRoomUpdated: $error")
    }
}

/** Index of the breakout room holding [member], or -1. */
internal fun roomOf(rooms: List<List<BreakoutParticipant>>, member: String): Int =
    rooms.indexOfFirst { room -> room.any { it.name == member } }

/** The page of [member]'s own breakout room (main page 0 when in none), paired with the room index. */
internal fun ownBreakoutRoomPage(
    rooms: List<List<BreakoutParticipant>>,
    member: String,
    mainRoomsLength: Int,
): Pair<Int, Int> {
    val room = roomOf(rooms, member)
    return (if (room < 0) 0 else mainRoomsLength + room) to room
}

private suspend fun openOwnRoomPage(stale: BreakoutRoomUpdatedParameters) {
    try {
        val parameters = stale.getUpdatedAllParams()
        val pages = parameters.breakoutPages ?: return
        val (page, room) = ownBreakoutRoomPage(parameters.breakoutRooms, pages.member, pages.mainRoomsLength)
        if (page == pages.currentUserPage || page >= pages.pageCount) return
        pages.openPage(page, room)
    } catch (error: Exception) {
        Logger.e("BreakoutRoomUpdated", "Error opening the breakout room page: $error")
    }
}
