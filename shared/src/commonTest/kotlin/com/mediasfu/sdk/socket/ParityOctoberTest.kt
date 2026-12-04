package com.mediasfu.sdk.socket

import com.mediasfu.sdk.consumers.CONSUME_REJECTION_COOLDOWN_MS
import com.mediasfu.sdk.consumers.MediasfuConsumerBackups
import com.mediasfu.sdk.consumers.MediasfuScreenAudio
import com.mediasfu.sdk.consumers.SCREEN_AUDIO_MEDIA_TAG
import com.mediasfu.sdk.consumers.consumeEndpointRecentlyRejected
import com.mediasfu.sdk.consumers.extractProducerEntries
import com.mediasfu.sdk.consumers.forgetConsumeEndpointRejections
import com.mediasfu.sdk.consumers.rememberConsumeEndpointRejection
import com.mediasfu.sdk.methods.utils.InMemoryKeyValueStorage
import com.mediasfu.sdk.methods.utils.MediasfuRejoinCredentials
import com.mediasfu.sdk.methods.utils.forgetRejoinCredential
import com.mediasfu.sdk.methods.utils.readRejoinCredential
import com.mediasfu.sdk.methods.utils.rememberRejoinCredential
import com.mediasfu.sdk.model.Participant
import com.mediasfu.sdk.model.ShowAlert
import com.mediasfu.sdk.model.SocketConfig
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withContext
import kotlin.test.AfterTest
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertFalse
import kotlin.test.assertNotNull
import kotlin.test.assertNull
import kotlin.test.assertTrue

/** A socket whose handshake follows [script] once connect() is called. */
private class AdmissionFakeSocket(
    private val connectResult: Result<Unit> = Result.success(Unit),
    private val script: suspend AdmissionFakeSocket.() -> Unit = {}
) : TestSocketManager() {
    val handlers = mutableMapOf<String, suspend (Map<String, Any?>) -> Unit>()
    var connectHandler: (suspend () -> Unit)? = null
    var disconnectHandler: (suspend (String) -> Unit)? = null
    var errorHandler: (suspend (Throwable) -> Unit)? = null
    var connectConfig: SocketConfig? = null
    var disconnects = 0

    init { setConnected(false) }

    override suspend fun connect(url: String, config: SocketConfig): Result<Unit> {
        connectConfig = config
        if (connectResult.isSuccess) {
            CoroutineScope(Dispatchers.Default).launch { script() }
        }
        return connectResult
    }

    override suspend fun disconnect(): Result<Unit> {
        disconnects++
        return super.disconnect()
    }

    override fun on(event: String, handler: suspend (Map<String, Any?>) -> Unit) { handlers[event] = handler }
    override fun off(event: String) { handlers.remove(event) }
    override fun onConnect(handler: suspend () -> Unit) { connectHandler = handler }
    override fun onDisconnect(handler: suspend (String) -> Unit) { disconnectHandler = handler }
    override fun onError(handler: suspend (Throwable) -> Unit) { errorHandler = handler }

    suspend fun open() { setConnected(true); connectHandler?.invoke() }
    suspend fun fire(event: String, data: Map<String, Any?> = emptyMap()) { handlers[event]?.invoke(data) }
}

class ParityOctoberTest {

    @AfterTest
    fun cleanUp() {
        MediasfuConsumerBackups.forgetAll()
        MediasfuScreenAudio.forgetAll()
        forgetConsumeEndpointRejections()
        clearSessionReplaced()
        MediasfuRejoinCredentials.storage = InMemoryKeyValueStorage()
    }

    // ---- §3/§4 media admission ----

    @Test
    fun rejectionReasonsAreNormalised() {
        assertEquals("invalid-credentials", normalizeRejectionReason("invalid-credentials"))
        assertEquals("rejected-before-connection-success", normalizeRejectionReason("something-new"))
        assertEquals("rejected-before-connection-success", normalizeRejectionReason(null))
    }

    @Test
    fun permanentRefusalsAreNotRetryable() {
        listOf("invalid-credentials", "meeting-minutes-unavailable", "invalid-request").forEach { reason ->
            val error = MediaSocketConnectException(MediaSocketConnectPhase.REJECTED, reason = reason)
            assertFalse(error.retryable, reason)
            assertFalse(isRetryableMediaSocketError(error))
        }
        assertTrue(MediaSocketConnectException(MediaSocketConnectPhase.REJECTED, reason = "api-check-failed").retryable)
        assertTrue(MediaSocketConnectException(MediaSocketConnectPhase.TIMEOUT).retryable)
        assertTrue(isRetryableMediaSocketError(IllegalStateException("x")))
    }

    @Test
    fun messagesSayWhereTheAttemptStopped() {
        val refused = MediaSocketConnectException(
            MediaSocketConnectPhase.REJECTED, reason = "meeting-minutes-unavailable", stage = "api-check", elapsedMs = 40
        )
        assertEquals(
            "Media server rejected the connection: meeting-minutes-unavailable (phase: rejected, after 40 ms, stage: api-check)",
            refused.message
        )
        assertEquals(
            "This room cannot start because its account has no meeting minutes left. Contact the room host.",
            refused.userMessage
        )
        val offline = MediaSocketConnectException(MediaSocketConnectPhase.BEFORE_OPEN, online = false, transportError = "xhr")
        assertTrue(offline.message.startsWith("Error connecting to media socket: xhr"))
        assertEquals("You appear to be offline. Check your internet connection and try again.", offline.userMessage)
        assertEquals(
            "Could not reach the media server. Check your network or firewall and try again.",
            describeMediaSocketError(MediaSocketConnectException(MediaSocketConnectPhase.BEFORE_OPEN))
        )
        assertEquals("fallback", describeMediaSocketError(RuntimeException("x"), fallback = "fallback"))
    }

    @Test
    fun admissionWaitsForConnectionSuccess() = runTest {
        withContext(Dispatchers.Default) {
            val socket = AdmissionFakeSocket { open(); delay(30); fire("connection-success", mapOf("socketId" to "s1")) }
            connectMediaSocket(socket, "https://node.example/media", timeoutMs = 2_000)
            assertEquals(false, socket.connectConfig?.waitForConnectionSuccess)
            assertEquals(0, socket.disconnects)
            assertFalse(socket.handlers.containsKey("connection-success"))
            assertFalse(socket.handlers.containsKey("connection-rejected"))
        }
    }

    @Test
    fun admissionRefusalThrowsWithTheReason() = runTest {
        withContext(Dispatchers.Default) {
            val socket = AdmissionFakeSocket {
                open()
                fire("connection-rejected", mapOf("reason" to "invalid-credentials", "stage" to "auth"))
                disconnectHandler?.invoke("io server disconnect")
            }
            val error = assertFailsWith<MediaSocketConnectException> {
                connectMediaSocket(socket, "https://node.example/media", timeoutMs = 2_000)
            }
            assertEquals(MediaSocketConnectPhase.REJECTED, error.phase)
            assertEquals("invalid-credentials", error.reason)
            assertEquals("auth", error.stage)
            assertFalse(error.retryable)
            assertEquals(1, socket.disconnects)
        }
    }

    @Test
    fun admissionCloseAfterOpenIsAfterOpen() = runTest {
        withContext(Dispatchers.Default) {
            val socket = AdmissionFakeSocket { open(); disconnectHandler?.invoke("transport close") }
            val error = assertFailsWith<MediaSocketConnectException> {
                connectMediaSocket(socket, "https://node.example/media", timeoutMs = 2_000)
            }
            assertEquals(MediaSocketConnectPhase.AFTER_OPEN, error.phase)
            assertEquals("transport close", error.transportError)
        }
    }

    @Test
    fun admissionTransportFailureIsBeforeOpen() = runTest {
        withContext(Dispatchers.Default) {
            val socket = AdmissionFakeSocket(connectResult = Result.failure(IllegalStateException("dns")))
            val error = assertFailsWith<MediaSocketConnectException> {
                connectMediaSocket(socket, "https://node.example/media", timeoutMs = 2_000)
            }
            assertEquals(MediaSocketConnectPhase.BEFORE_OPEN, error.phase)
            assertEquals("dns", error.transportError)
            assertTrue(error.retryable)
        }
    }

    @Test
    fun admissionTimesOut() = runTest {
        withContext(Dispatchers.Default) {
            val socket = AdmissionFakeSocket { open() }
            val error = assertFailsWith<MediaSocketConnectException> {
                connectMediaSocket(socket, "https://node.example/media", timeoutMs = 300)
            }
            assertEquals(MediaSocketConnectPhase.TIMEOUT, error.phase)
            assertEquals(1, socket.disconnects)
        }
    }

    @Test
    fun refusedConsumeEndpointIsSkippedForAMinute() {
        val now = 1_000_000L
        assertFalse(consumeEndpointRecentlyRejected("room1", "c1", now))
        rememberConsumeEndpointRejection("room1", "C1.", now)
        assertTrue(consumeEndpointRecentlyRejected("room1", "c1", now + 1_000))
        assertFalse(consumeEndpointRecentlyRejected("room2", "c1", now + 1_000))
        assertFalse(consumeEndpointRecentlyRejected("room1", "c1", now + CONSUME_REJECTION_COOLDOWN_MS))
    }

    // ---- §2 consumer backup ----

    @Test
    fun busyNodeWaitsForAConnectedBackup() {
        val backup = TestSocketManager()
        MediasfuConsumerBackups.remember(mapOf("busy" to "backup", "self" to "self", "x" to 3))
        assertNull(MediasfuConsumerBackups.preferredBackup("busy", emptyList()))
        assertEquals(0L, MediasfuConsumerBackups.delayFor("busy", emptyList()))
        val sockets = listOf(mapOf("backup" to backup as SocketManager))
        assertEquals("backup", MediasfuConsumerBackups.preferredBackup("busy", sockets))
        assertEquals(1_500L, MediasfuConsumerBackups.delayFor("busy", sockets))
        assertEquals(0L, MediasfuConsumerBackups.delayFor("self", sockets))
        backup.setConnected(false)
        assertEquals(0L, MediasfuConsumerBackups.delayFor("busy", sockets))
    }

    // ---- §3 screen audio, listen side ----

    @Test
    fun screenAudioIsKnownByTagOrScreenAudioId() {
        val sharer = Participant(name = "ann", displayName = "Ann", ScreenOn = true, ScreenID = "scr1", ScreenAudioID = "sa2")
        MediasfuScreenAudio.markProducer("sa1", SCREEN_AUDIO_MEDIA_TAG)
        MediasfuScreenAudio.markProducer("mic1", "camera")
        assertTrue(MediasfuScreenAudio.isScreenAudioProducer("sa1"))
        assertFalse(MediasfuScreenAudio.isScreenAudioProducer("mic1"))
        assertTrue(MediasfuScreenAudio.isScreenAudioProducer("sa2", listOf(sharer)))
        assertEquals("Ann", MediasfuScreenAudio.ownerName("sa2", listOf(sharer)))
        assertEquals("Ann", MediasfuScreenAudio.ownerName("sa1", listOf(sharer)))
        assertEquals("Ann · Screen audio", MediasfuScreenAudio.cardLabel("Ann"))
        assertEquals("Screen audio", MediasfuScreenAudio.cardLabel(""))
        MediasfuScreenAudio.forgetProducer("sa1")
        assertFalse(MediasfuScreenAudio.isScreenAudioProducer("sa1"))
    }

    @Test
    fun pipedProducerEntriesKeepTheMediaTag() {
        val entries = extractProducerEntries(
            listOf(mapOf("producerId" to "p1"), mapOf("producerId" to "p2", "mediaTag" to SCREEN_AUDIO_MEDIA_TAG))
        )
        assertEquals(listOf(null, SCREEN_AUDIO_MEDIA_TAG), entries.map { it.mediaTag })
    }

    // ---- §10 session replaced + rejoin credential ----

    @Test
    fun sessionReplacedPromptsAndNeverRejoinsByItself() {
        var prompted = false
        var rejoined = false
        var alerted: String? = null
        sessionReplaced(
            SessionReplacedOptions(
                showPrompt = { useThisOne -> prompted = useThisOne != null },
                useThisOne = { rejoined = true },
                showAlert = ShowAlert { message, _, _ -> alerted = message },
                now = 10_000
            )
        )
        assertTrue(prompted)
        assertFalse(rejoined)
        assertNull(alerted)
        assertTrue(wasSessionReplaced(now = 20_000))
        assertFalse(wasSessionReplaced(now = 30_000))
        clearSessionReplaced()
        assertFalse(wasSessionReplaced(now = 10_001))
    }

    @Test
    fun sessionReplacedFallsBackToAnAlert() {
        var alerted: String? = null
        sessionReplaced(SessionReplacedOptions(showAlert = ShowAlert { message, _, _ -> alerted = message }))
        assertEquals(SESSION_REPLACED_MESSAGE, alerted)
        assertEquals("You joined from another tab or device.", SESSION_REPLACED_MESSAGE)
    }

    @Test
    fun rejoinCredentialIsKeptForADay() {
        val secret = "a".repeat(64)
        rememberRejoinCredential("Room1", "Ann", secret, link = "https://n.example", now = 1_000)
        val stored = readRejoinCredential("room1", " ann ", now = 2_000)
        assertNotNull(stored)
        assertEquals(secret, stored.secret)
        assertEquals("https://n.example", stored.link)
        assertNull(readRejoinCredential("room1", "ann", now = 1_000 + MediasfuRejoinCredentials.MAX_AGE_MS + 1))
        assertNull(readRejoinCredential("room1", "ann", now = 2_000), "an expired credential is removed")
    }

    @Test
    fun rejoinCredentialNeedsA64HexSecret() {
        rememberRejoinCredential("room1", "ann", "not-a-secret")
        assertNull(readRejoinCredential("room1", "ann"))
        rememberRejoinCredential("room1", "ann", "b".repeat(64))
        assertNotNull(readRejoinCredential("room1", "ann"))
        forgetRejoinCredential("room1", "ann")
        assertNull(readRejoinCredential("room1", "ann"))
    }
}
