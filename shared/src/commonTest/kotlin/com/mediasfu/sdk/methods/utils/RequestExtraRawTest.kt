package com.mediasfu.sdk.methods.utils

import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertTrue

/** Extras in, raw out (mediasfu-request-extra-v1, Dec 2026). */
class RequestExtraRawTest {
    private val unsafeExtra = mediaSfuJsonObjectOf(
        mapOf(
            "futureFlag" to true,
            "capacity" to 99,
            "region" to "europe",
            "action" to "join",
            "userName" to "mallory",
            "apiKey" to "x",
            "meetingID" to "other",
            "nested" to mapOf("a" to listOf(1, 2))
        )
    )

    @Test
    fun createSendsExtraWithoutOverridingTypedOrProtectedFields() {
        val body = CreateMediaSFURoomOptions(
            action = "create",
            duration = 60,
            capacity = 4,
            userName = "host01",
            extra = unsafeExtra
        ).requestBody()

        assertEquals(JsonPrimitive(true), body["futureFlag"])
        assertEquals("4", body.getValue("capacity").jsonPrimitive.content)
        assertEquals("europe", body.getValue("region").jsonPrimitive.content, "region is not sent by the typed fields")
        assertEquals("create", body.getValue("action").jsonPrimitive.content)
        assertEquals("host01", body.getValue("userName").jsonPrimitive.content)
        assertFalse(body.containsKey("apiKey"))
        assertFalse(body.containsKey("meetingID"))
        assertFalse(body.containsKey("extra"))
        assertEquals("""{"a":[1,2]}""", body.getValue("nested").toString())
    }

    @Test
    fun joinSendsExtraWithoutOverridingTheRoom() {
        val body = JoinMediaSFURoomOptions(action = "join", meetingID = "s123abc", userName = "guest1", extra = unsafeExtra)
            .requestBody()
        assertEquals("s123abc", body.getValue("meetingID").jsonPrimitive.content)
        assertEquals("guest1", body.getValue("userName").jsonPrimitive.content)
        assertEquals(JsonPrimitive(true), body["futureFlag"])
    }

    @Test
    fun theMapBasedHelperKeepsUnknownKeysAsExtra() {
        val extra = mediaSfuExtraFrom(
            mapOf(
                "action" to "create", "userName" to "host01", "duration" to 60, "waitRoom" to true, "localLink" to "",
                "extra" to mapOf("laterField" to "kept", "apiKey" to "x")
            ),
            setOf("action", "userName", "duration", "localLink")
        )!!
        assertEquals(setOf("waitRoom", "laterField"), extra.keys)
        assertNull(mediaSfuExtraFrom(mapOf("action" to "join"), setOf("action")))
    }

    @Test
    fun rawKeepsTheWholeReplyOnSuccessAndRefusal() {
        val ok = parseMediaSfuReply("""{"roomName":"s123abc","futureReply":{"nested":[1,2]}}""")!!
        assertEquals("""{"nested":[1,2]}""", ok.getValue("futureReply").toString())
        assertEquals(mapOf("nested" to listOf(1L, 2L)), mediaSfuPlainMapOf(ok)["futureReply"])
        assertNull(parseMediaSfuReply("<html>Bad gateway</html>"))
        assertNull(parseMediaSfuReply(""))

        val refusal = """{"error":"Room is locked","code":"ROOM_LOCKED","futureHint":"ask the host"}"""
        val error = extractJoinError(refusal, 403)
        assertEquals("Room is locked", error.error)
        assertEquals("ROOM_LOCKED", error.code)
        assertEquals(403, error.status)
        assertEquals("ask the host", parseMediaSfuReply(refusal)!!.getValue("futureHint").jsonPrimitive.content)

        val signAssist = parseSignAssistAnswer(
            404,
            """{"error":"No sign assistant in this room","code":"SIGN_ASSIST_NOT_FOUND","futureHint":"y"}""",
            "read"
        )
        assertEquals("y", signAssist.raw!!.getValue("futureHint").jsonPrimitive.content)
        val stopped = parseSignAssistAnswer(200, """{"signAssist":{"state":"ended","room":"s123abc"},"futureReply":"x"}""", "stop")
        assertTrue(stopped.success)
        assertEquals("x", stopped.raw!!.getValue("futureReply").jsonPrimitive.content)
        assertEquals("ended", stopped.raw!!.getValue("signAssist").jsonObject.getValue("state").jsonPrimitive.content)
    }
}
