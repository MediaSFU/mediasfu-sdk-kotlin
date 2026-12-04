package com.mediasfu.sdk.consumers

import com.mediasfu.sdk.model.Participant
import com.mediasfu.sdk.socket.SocketManager

/** `mediaTag` the server puts on a screen-share audio producer (in `new-pipe-producer` and piped producer lists). */
const val SCREEN_AUDIO_MEDIA_TAG: String = "screen-audio"

/**
 * Screen-share audio, listen side (server feature screen-audio-v1).
 *
 * A browser that shares a tab or screen with its sound publishes that sound as its own audio producer, tagged
 * [SCREEN_AUDIO_MEDIA_TAG]. Listeners play it with its own card and never treat it as the sharer's voice: it takes no
 * part in names, the active speaker or the grid. The producer is known from the tag on its announcement, or from the
 * sharer's `ScreenAudioID`.
 */
object MediasfuScreenAudio {
    // Producer ids announced as screen audio (ids are globally unique).
    private val screenAudioProducerIds = mutableSetOf<String>()
    private val supportBySocketId = mutableMapOf<String, Boolean>()

    /** Records the room's `supportsScreenAudio` flag from the join answer of [socket]. */
    fun rememberSupport(socket: SocketManager?, supported: Boolean) {
        val id = socket?.id ?: return
        supportBySocketId[id] = supported
    }

    fun isSupported(socket: SocketManager?): Boolean = socket?.id?.let { supportBySocketId[it] } ?: false

    /** Remembers [producerId] as screen audio when its announcement carries the screen-audio tag. */
    fun markProducer(producerId: String?, mediaTag: Any?) {
        if (!producerId.isNullOrEmpty() && mediaTag == SCREEN_AUDIO_MEDIA_TAG) screenAudioProducerIds.add(producerId)
    }

    fun forgetProducer(producerId: String?) {
        if (producerId != null) screenAudioProducerIds.remove(producerId)
    }

    fun forgetAll() {
        screenAudioProducerIds.clear()
        supportBySocketId.clear()
    }

    fun isScreenAudioProducer(producerId: String, participants: List<Participant> = emptyList()): Boolean =
        producerId.isNotEmpty() &&
            (producerId in screenAudioProducerIds || participants.any { it.ScreenAudioID == producerId })

    /** The label of whoever shares [producerId]: its owner by `ScreenAudioID`, else the current sharer. */
    fun ownerName(producerId: String, participants: List<Participant>): String {
        participants.firstOrNull { it.ScreenAudioID == producerId }?.let { return it.label }
        participants.firstOrNull { it.ScreenOn && !it.ScreenID.isNullOrEmpty() }?.let { return it.label }
        return ""
    }

    /** Card text: "<owner> · Screen audio", or "Screen audio" when the owner is not known yet. */
    fun cardLabel(ownerName: String): String =
        if (ownerName.isBlank()) "Screen audio" else "$ownerName · Screen audio"
}
