package com.mediasfu.sdk.methods.utils

import com.mediasfu.sdk.network.mediaSfuJson
import kotlinx.datetime.Clock
import kotlinx.serialization.Serializable

/**
 * participant-rejoin-v1: the credential this app last received for a room and name.
 *
 * A REST join sends it as `rejoinSecret` to prove it is the same participant (so a reload or restart rejoins instead of
 * being told the name is taken), and when an older server still answers "Name is already taken" the stored credential
 * is reused; a revoked one is refused when the media socket connects.
 */
@Serializable
data class StoredRejoinCredential(
    val roomName: String,
    val userName: String,
    val secret: String,
    val link: String = "",
    val publicURL: String = "",
    val storedAt: Long = 0
)

/** Small string store the rejoin credential is kept in. */
interface MediasfuKeyValueStorage {
    fun get(key: String): String?
    fun set(key: String, value: String)
    fun remove(key: String)
}

/** Process-lifetime storage (the default where the platform installs none). */
class InMemoryKeyValueStorage : MediasfuKeyValueStorage {
    private val values = mutableMapOf<String, String>()
    override fun get(key: String): String? = values[key]
    override fun set(key: String, value: String) { values[key] = value }
    override fun remove(key: String) { values.remove(key) }
}

/**
 * Where rejoin credentials live. Android installs a SharedPreferences store when its WebRTC device starts; an app may
 * set its own (for example an encrypted store) before joining.
 */
object MediasfuRejoinCredentials {
    var storage: MediasfuKeyValueStorage = InMemoryKeyValueStorage()

    /** Credentials older than this are dropped. */
    const val MAX_AGE_MS: Long = 24L * 60 * 60 * 1000

    internal var installedPlatformStorage = false

    /** Installs [platformStorage] unless an app already set its own store. */
    fun installPlatformStorage(platformStorage: MediasfuKeyValueStorage) {
        if (installedPlatformStorage || storage !is InMemoryKeyValueStorage) return
        storage = platformStorage
        installedPlatformStorage = true
    }
}

private const val REJOIN_PREFIX = "mediasfu:rejoin:"
private val SECRET_PATTERN = Regex("^[a-fA-F0-9]{64}$")

private fun rejoinKey(roomName: String, userName: String): String =
    "$REJOIN_PREFIX${roomName.trim().lowercase()}:${userName.trim().lowercase()}"

private fun nowMs(): Long = Clock.System.now().toEpochMilliseconds()

/** Keeps the credential of [roomName] + [userName] (only a 64-hex secret is kept). */
fun rememberRejoinCredential(
    roomName: String,
    userName: String,
    secret: String,
    link: String = "",
    publicURL: String = "",
    now: Long = nowMs()
) {
    if (roomName.isBlank() || userName.isBlank() || !SECRET_PATTERN.matches(secret)) return
    runCatching {
        MediasfuRejoinCredentials.storage.set(
            rejoinKey(roomName, userName),
            mediaSfuJson.encodeToString(
                StoredRejoinCredential.serializer(),
                StoredRejoinCredential(roomName, userName, secret, link, publicURL, now)
            )
        )
    }
}

/** The stored credential of [roomName] + [userName], or null (missing, unreadable or older than 24 h). */
fun readRejoinCredential(roomName: String, userName: String, now: Long = nowMs()): StoredRejoinCredential? {
    if (roomName.isBlank() || userName.isBlank()) return null
    return runCatching {
        val key = rejoinKey(roomName, userName)
        val raw = MediasfuRejoinCredentials.storage.get(key) ?: return null
        val value = runCatching { mediaSfuJson.decodeFromString(StoredRejoinCredential.serializer(), raw) }.getOrNull()
        if (value == null || value.secret.isEmpty() || now - value.storedAt > MediasfuRejoinCredentials.MAX_AGE_MS) {
            MediasfuRejoinCredentials.storage.remove(key)
            null
        } else {
            value
        }
    }.getOrNull()
}

fun forgetRejoinCredential(roomName: String, userName: String) {
    runCatching { MediasfuRejoinCredentials.storage.remove(rejoinKey(roomName, userName)) }
}
