package com.mediasfu.sdk.methods.utils

import com.mediasfu.sdk.network.mediaSfuJson
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonObject
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertTrue

/** Sign assist on room create (sign-assist-developer-v1, Dec 2026). */
class SignAssistTest {
    private fun create(signAssist: SignAssistOptions? = null) = CreateMediaSFURoomOptions(
        action = "create",
        duration = 60,
        capacity = 4,
        userName = "host01",
        signAssist = signAssist
    )

    private fun sent(options: CreateMediaSFURoomOptions): JsonObject =
        mediaSfuJson.parseToJsonElement(mediaSfuJson.encodeToString(options)).jsonObject

    @Test
    fun signAssistIsSentOnlyWhenAskedAndWithOnlyTheFieldsSet() {
        assertFalse(sent(create()).containsKey("signAssist"))
        // An empty object means the same as `true` to the rooms API: read the creating user's signing.
        assertEquals("{}", sent(create(SignAssistOptions())).getValue("signAssist").toString())
        assertEquals(
            """{"signers":["host01","ann"],"avatar":false,"required":false}""",
            sent(create(SignAssistOptions(signers = listOf("host01", "ann"), avatar = false, required = false)))
                .getValue("signAssist").toString()
        )
    }

    @Test
    fun theCreateAnswerCarriesTheAssistantBlock() {
        val body = """{"message":"Room created successfully","roomName":"s123abc","publicURL":"https://meeting.mediasfu.com/meet/s123abc",
            "link":"https://sp00001.mediasfu.com","secret":"x","success":true,
            "signAssist":{"state":"joining","member":"capsign","ratePerMinuteUsd":0.22,"maxMinutes":60,"avatar":true,"signers":["host01"],"voice":false}}"""
        val answer = mediaSfuJson.decodeFromString(CreateJoinRoomResponse.serializer(), body)
        assertEquals("joining", answer.signAssist?.state)
        assertEquals(0.22, answer.signAssist?.ratePerMinuteUsd)
        assertEquals(listOf("host01"), answer.signAssist?.signers)

        val refused = mediaSfuJson.decodeFromString(
            CreateJoinRoomResponse.serializer(),
            body.substringBefore("\"signAssist\"") + "\"signAssist\":{\"state\":\"refused\",\"reason\":\"SIGN_CREDITS_REQUIRED\"}}"
        )
        assertEquals("refused", refused.signAssist?.state)
        assertEquals(SignAssistRefusalCode.CREDITS_REQUIRED, refused.signAssist?.reason)
    }

    @Test
    fun aRefusedCreateKeepsTheServerMessageCodeAndStatus() {
        val error = extractError("""{"error":"Not enough sign credit.","code":"SIGN_CREDITS_REQUIRED"}""", 402)
        assertEquals("Not enough sign credit.", error.error)
        assertEquals("SIGN_CREDITS_REQUIRED", error.code)
        assertEquals(402, error.status)
        assertEquals(false, error.success)

        val bare = extractError("", 503)
        assertEquals("HTTP error! Status: 503", bare.error)
        assertNull(bare.code)
        assertEquals(503, bare.status)
    }

    @Test
    fun statusAnswersAndRefusalsAreRead() {
        val ok = parseSignAssistAnswer(
            200,
            """{"signAssist":{"state":"joined","room":"s123abc","minutes":3,"chargedUsd":0.66,"ratePerMinuteUsd":0.22,
                "maxMinutes":60,"avatar":true,"signers":["host01"],"voice":false,"stopReason":null,"startedAt":"2026-12-04T10:00:00.000Z",
                "endedAt":null,"captions":{"url":"https://bridge.example/captions","token":"tok","expiresAt":"2026-12-04T11:00:00.000Z"}}}""",
            "read"
        )
        assertTrue(ok.success)
        assertEquals("joined", ok.data?.state)
        assertEquals(3, ok.data?.minutes)
        assertEquals("tok", ok.data?.captions?.token)

        val missing = parseSignAssistAnswer(404, """{"error":"No sign assistant in this room","code":"SIGN_ASSIST_NOT_FOUND"}""", "read")
        assertFalse(missing.success)
        assertEquals("Unable to read sign assist, No sign assistant in this room", missing.error?.error)
        assertEquals(SignAssistRefusalCode.NOT_FOUND, missing.error?.code)
        assertEquals(404, missing.error?.status)

        val down = parseSignAssistAnswer(503, "", "stop")
        assertEquals("Unable to stop sign assist, HTTP error! Status: 503", down.error?.error)
    }

    @Test
    fun endpointsAndLooseCreatePayloads() {
        assertEquals("https://mediasfu.com/v1/rooms/s123abc/sign-assist", resolveSignAssistEndpoint("s123abc")) // ENDPOINT_TOGGLE
        assertEquals("https://mediasfu.com/v1/rooms/s123abc/sign-assist/stop", resolveSignAssistEndpoint("s123abc", stop = true)) // ENDPOINT_TOGGLE

        assertEquals(SignAssistOptions(), mapOf<String, Any?>("signAssist" to true).signAssistValue("signAssist"))
        assertEquals(
            SignAssistOptions(signers = listOf("ann"), voice = true),
            mapOf<String, Any?>("signAssist" to mapOf("signers" to listOf("ann"), "voice" to true)).signAssistValue("signAssist")
        )
        assertNull(mapOf<String, Any?>("signAssist" to false).signAssistValue("signAssist"))
    }
}
