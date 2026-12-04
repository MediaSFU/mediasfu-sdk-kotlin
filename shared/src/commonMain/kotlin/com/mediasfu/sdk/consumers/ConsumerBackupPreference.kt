package com.mediasfu.sdk.consumers

import com.mediasfu.sdk.socket.SocketManager

/**
 * Consumer backup preference (server feature consumer-backup-v1).
 *
 * When a consuming node gets busy, the server attaches a backup node and sends every listener
 * `alt_domains: { <busy node>: <backup node> }`. Streams already received stay on the busy node, but a stream
 * announced after that is taken from the backup: when the busy node announces it and the backup is connected, the
 * client waits briefly for the backup's own announcement (the backup gets each new stream a moment later) and falls
 * back to the busy node if it does not come. Consumption is de-duplicated by producer id, so the first one wins.
 *
 * The request is never sent to the backup for a stream the backup has not announced: a consume the backup cannot
 * serve fails without an error, and the de-duplication would then skip the busy node's copy.
 */
object MediasfuConsumerBackups {
    /** How long a busy node's announcement waits for the backup's, in milliseconds. */
    var preferDelayMs: Long = 1_500L

    private val backupByParent = mutableMapOf<String, String>()

    /** Records the server's `{ busy node: backup node }` map. */
    fun remember(altDomains: Map<String, Any?>?) {
        altDomains?.forEach { (parent, value) ->
            val backup = value as? String ?: return@forEach
            if (parent.isNotEmpty() && backup.isNotEmpty() && parent != backup) backupByParent[parent] = backup
        }
    }

    fun forgetAll() = backupByParent.clear()

    /** The connected backup to prefer over [ip], or null. */
    fun preferredBackup(ip: String, consumeSockets: List<Map<String, SocketManager>>?): String? {
        val backup = backupByParent[ip] ?: return null
        val connected = (consumeSockets ?: emptyList()).any { entry -> entry[backup]?.isConnected() == true }
        return if (connected) backup else null
    }

    /** Delay before consuming a stream announced by [ip]: non-zero only when a connected backup should win. */
    fun delayFor(ip: String, consumeSockets: List<Map<String, SocketManager>>?): Long =
        if (preferredBackup(ip, consumeSockets) != null) preferDelayMs else 0L
}
