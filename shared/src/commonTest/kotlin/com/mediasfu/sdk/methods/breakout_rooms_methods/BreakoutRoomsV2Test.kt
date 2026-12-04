package com.mediasfu.sdk.methods.breakout_rooms_methods

import com.mediasfu.sdk.consumers.OnScreenChangesOptions
import com.mediasfu.sdk.consumers.RePortOptions
import com.mediasfu.sdk.methods.MediasfuParameters
import com.mediasfu.sdk.model.BreakoutParticipant
import com.mediasfu.sdk.model.ShowAlert
import com.mediasfu.sdk.model.fromMap
import com.mediasfu.sdk.socket.TestSocketManager
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withContext
import kotlin.test.AfterTest
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertTrue

/** Spec DSFU2 docs/sdk-parity/README.md §15.3 (breakout-rooms-v2). */
class BreakoutRoomsV2Test {

    private class Harness(val base: MediasfuParameters = MediasfuParameters()) :
        BreakoutRoomUpdatedParameters by base {
        val alerts = mutableListOf<String>()
        val opened = mutableListOf<Pair<Int, Int>>()
        var rePorts = 0
        var screenChanges = 0
        var page = 0

        override val onScreenChanges: suspend (OnScreenChangesOptions) -> Unit = { screenChanges++ }
        override val rePort: suspend (RePortOptions) -> Unit = { rePorts++ }
        override val breakoutAlert: ShowAlert = ShowAlert { message, _, _ -> alerts += message }
        override val breakoutPages: BreakoutPageHooks
            get() = BreakoutPageHooks(
                member = base.member,
                currentUserPage = page,
                mainRoomsLength = 1,
                pageCount = 4,
                openPage = { p, room -> opened += p to room; page = p },
            )

        override fun getUpdatedAllParams(): BreakoutRoomUpdatedParameters = this
    }

    private fun rooms(vararg names: List<String>) =
        names.mapIndexed { index, room -> room.map { BreakoutParticipant(name = it, breakRoom = index) } }

    private suspend fun update(h: Harness, data: BreakoutRoomUpdatedData) =
        breakoutRoomUpdated(BreakoutRoomUpdatedOptions(data = data, parameters = h))

    @AfterTest
    fun reset() = BreakoutTimer.clear()

    @Test
    fun displayTypeIsKeptOnTheFirstStartOnlyAndRestoredOnEnd() = runTest {
        val h = Harness()
        h.base.islevel = "1"
        h.base.member = "ann"
        h.base.meetingDisplayType = "video"
        val plan = rooms(listOf("ann"), listOf("bob"))

        update(h, BreakoutRoomUpdatedData(status = "started", breakoutRooms = plan))
        assertEquals("video", h.base.prevMeetingDisplayType)
        assertEquals("all", h.base.meetingDisplayType)

        // A later "started" (edit of running rooms) must not overwrite the kept type with "all".
        update(h, BreakoutRoomUpdatedData(status = "started", breakoutRooms = plan))
        assertEquals("video", h.base.prevMeetingDisplayType)

        update(h, BreakoutRoomUpdatedData(status = "ended", breakoutRooms = plan))
        assertEquals("video", h.base.meetingDisplayType)
        assertTrue(h.base.breakOutRoomEnded)
    }

    @Test
    fun participantOpensTheirOwnRoomPageOnStartAndMoveAndPageZeroOnEnd() = runTest {
        val h = Harness()
        h.base.islevel = "1"
        h.base.member = "bob"
        update(h, BreakoutRoomUpdatedData(status = "started", breakoutRooms = rooms(listOf("ann"), listOf("bob"))))
        assertEquals(listOf(2 to 1), h.opened)

        // Moved to room 1 while rooms run.
        update(h, BreakoutRoomUpdatedData(status = "started", breakoutRooms = rooms(listOf("ann", "bob"), listOf())))
        assertEquals(1 to 0, h.opened.last())

        update(h, BreakoutRoomUpdatedData(status = "ended", breakoutRooms = rooms(listOf("ann", "bob"))))
        assertEquals(0 to -1, h.opened.last())
    }

    @Test
    fun timerOnlyUpdateChangesNothingElse() = runTest {
        val h = Harness()
        h.base.islevel = "1"
        h.base.member = "ann"
        val plan = rooms(listOf("ann"))
        h.base.breakoutRooms = plan
        h.base.breakOutRoomStarted = true
        val now = breakoutNowMs()
        update(h, BreakoutRoomUpdatedData(timerOnly = true, endsAt = now + 600_000, serverNow = now, timerSeconds = 900))
        assertEquals(plan, h.base.breakoutRooms)
        assertEquals(0, h.screenChanges)
        assertTrue(h.opened.isEmpty())
        assertEquals(900, BreakoutTimer.current.timerSeconds)
        assertTrue((BreakoutTimer.remainingMs() ?: 0) > 590_000)
    }

    @Test
    fun timeUpShowsTheSentenceAndClearsTheCountdown() = runTest {
        val h = Harness()
        h.base.islevel = "1"
        BreakoutTimer.set(endsAt = breakoutNowMs() + 120_000)
        update(h, BreakoutRoomUpdatedData(status = "ended", endReason = "timer"))
        assertEquals(listOf(BREAKOUT_TIME_UP_MESSAGE), h.alerts)
        assertNull(BreakoutTimer.current.endsAt)
        assertNull(BreakoutTimer.remainingMs())
    }

    @Test
    fun hostRoomComesFromHostBreakoutRoomAndForHost() = runTest {
        val h = Harness()
        h.base.islevel = "2"
        h.base.hostNewRoom = -1
        update(h, BreakoutRoomUpdatedData(status = "started", hostBreakoutRoom = 1, breakoutRooms = rooms(listOf("a"), listOf("b"))))
        assertEquals(1, h.base.hostNewRoom)
        assertEquals(1, h.rePorts)

        update(h, BreakoutRoomUpdatedData(forHost = true, newRoom = 0))
        assertEquals(0, h.base.hostNewRoom)

        // A host's room is not taken from an "ended" update.
        update(h, BreakoutRoomUpdatedData(status = "ended", hostBreakoutRoom = 1))
        assertEquals(0, h.base.hostNewRoom)
    }

    @Test
    fun endsAtIsMovedOntoThisClockWithServerNow() {
        // Server clock 5 s behind this device.
        val state = BreakoutTimer.set(endsAt = 1_000_000L, serverNow = 995_000L, timerSeconds = 300, now = 1_000_000L)
        assertEquals(1_005_000L, state.endsAt)
        assertEquals(300, state.timerSeconds)
        assertEquals(5_000L, BreakoutTimer.remainingMs(now = 1_000_000L))
        assertEquals(0L, BreakoutTimer.remainingMs(now = 2_000_000L))
        // No serverNow: taken as is. Junk values: no timer.
        assertEquals(1_000_000L, BreakoutTimer.set(endsAt = 1_000_000L, now = 5L).endsAt)
        assertNull(BreakoutTimer.set(endsAt = "soon", now = 5L).endsAt)
        assertNull(BreakoutTimer.set(endsAt = -3, now = 5L).endsAt)
    }

    @Test
    fun warningIsScheduledOnceAndNotInsideTheLastMinute() = runTest {
        val now = 1_000_000L
        BreakoutTimer.set(endsAt = now + 30_000L, now = now)
        assertNull(BreakoutTimer.scheduleWarning(now = now) {})
        assertFalse(BreakoutTimer.hasScheduledWarning)

        BreakoutTimer.set(endsAt = now + 300_000L, now = now)
        assertEquals(240_000L, BreakoutTimer.scheduleWarning(now = now) {})
        assertTrue(BreakoutTimer.hasScheduledWarning)

        // A new deadline replaces the old warning: it fires once, for the new deadline.
        var fired = 0
        val real = breakoutNowMs()
        BreakoutTimer.set(endsAt = real + BREAKOUT_WARNING_BEFORE_MS + 50, now = real)
        BreakoutTimer.scheduleWarning(now = real) { fired++ }
        withContext(Dispatchers.Default) { delay(600) }
        assertEquals(1, fired)
        assertFalse(BreakoutTimer.hasScheduledWarning)

        BreakoutTimer.clear()
        assertFalse(BreakoutTimer.hasScheduledWarning)
    }

    @Test
    fun remainingTimeFormat() {
        assertEquals("", formatBreakoutRemaining(null))
        assertEquals("0:00", formatBreakoutRemaining(0))
        assertEquals("0:01", formatBreakoutRemaining(1))
        assertEquals("4:05", formatBreakoutRemaining(245_000))
        assertEquals("1:02:03", formatBreakoutRemaining(3_723_000))
    }

    @Test
    fun validationUsesTheServerSentences() {
        assertEquals("Add at least one breakout room", validateBreakoutRoomPlan(emptyList()).reason)
        assertEquals("Room 2 is empty", validateBreakoutRoomPlan(listOf(listOf("ann"), emptyList())).reason)
        assertEquals("ann is in both Room 1 and Room 2", validateBreakoutRoomPlan(listOf(listOf("ann"), listOf("ann"))).reason)
        assertEquals("ann is listed twice in Room 1", validateBreakoutRoomPlan(listOf(listOf("ann", "ann"))).reason)
        assertEquals(
            "Room 1 has more than 2 participants",
            validateBreakoutRoomPlan(listOf(listOf("a", "b", "c")), itemPageLimit = 2).reason
        )
        assertTrue(validateBreakoutRoomPlan(listOf(listOf("ann"), listOf("bob"))).ok)
        // An edit of running rooms may leave a room empty; a start may not.
        assertTrue(validateBreakoutRoomPlan(listOf(listOf("ann"), emptyList()), allowEmptyRooms = true).ok)
    }

    @Test
    fun durationSecondsGoesOnlyOnStartBreakout() {
        val rooms = listOf(listOf(mapOf<String, Any?>("name" to "ann", "breakRoom" to 0)))
        val start = breakoutStartPayload("startBreakout", rooms, "manualAssign", "s123", durationSeconds = 600)
        assertEquals(600, start["durationSeconds"])
        assertEquals("s123", start["roomName"])
        assertFalse(breakoutStartPayload("startBreakout", rooms, "manualAssign", "s123", 0).containsKey("durationSeconds"))
        assertFalse(breakoutStartPayload("updateBreakout", rooms, "manualAssign", "s123", 600).containsKey("durationSeconds"))
        assertEquals(listOf(0, 300, 600, 900, 1200, 1800, 2700, 3600), BREAKOUT_DURATION_CHOICES.map { it.second })
    }

    @Test
    fun plusFiveMinutesEmitsUpdateBreakoutTimer() {
        val sent = mutableListOf<Pair<String, Map<String, Any?>>>()
        val socket = object : TestSocketManager() {
            override fun emitWithAck(event: String, data: Map<String, Any?>, callback: (Any?) -> Unit) {
                sent += event to data
                callback(mapOf("success" to true, "endsAt" to 2_000_000L, "serverNow" to breakoutNowMs()))
            }
        }
        extendBreakoutTimer(socket, "s123")
        assertEquals("updateBreakoutTimer", sent.single().first)
        assertEquals(mapOf<String, Any?>("roomName" to "s123", "addSeconds" to 300), sent.single().second)
        assertEquals(2_000_000L, BreakoutTimer.current.endsAt)

        val alerts = mutableListOf<String>()
        val refusing = object : TestSocketManager() {
            override fun emitWithAck(event: String, data: Map<String, Any?>, callback: (Any?) -> Unit) {
                callback(mapOf("success" to false, "reason" to "No breakout timer is running"))
            }
        }
        extendBreakoutTimer(refusing, "s123", showAlert = ShowAlert { message, _, _ -> alerts += message })
        assertEquals(listOf("No breakout timer is running"), alerts)
    }

    @Test
    fun socketPayloadParsesTheTimerFields() {
        val data = com.mediasfu.sdk.model.BreakoutRoomUpdatedData.fromMap(
            mapOf(
                "status" to "ended", "endsAt" to 1_700_000_000_000L, "serverNow" to 1_699_999_999_000L,
                "timerSeconds" to 600, "endReason" to "timer", "timerOnly" to false, "hostBreakoutRoom" to -1,
            )
        )
        assertEquals(1_700_000_000_000L, data.endsAt)
        assertEquals(1_699_999_999_000L, data.serverNow)
        assertEquals(600, data.timerSeconds)
        assertEquals("timer", data.endReason)
        assertEquals(false, data.timerOnly)
        assertEquals(-1, data.hostBreakoutRoom)
        // Older servers: no timer fields.
        assertNull(com.mediasfu.sdk.model.BreakoutRoomUpdatedData.fromMap(mapOf("status" to "started")).endsAt)
    }
}
