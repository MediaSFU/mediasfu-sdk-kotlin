package com.mediasfu.sdk.ui.components.display

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.VolumeOff
import androidx.compose.material.icons.automirrored.filled.VolumeUp
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.mediasfu.sdk.consumers.MediasfuScreenAudio
import com.mediasfu.sdk.ui.MediaSfuUIComponent
import com.mediasfu.sdk.webrtc.WebRtcConsumer

/** Teal accent of the screen-audio card (neutral + teal, no purple). */
val ScreenAudioTeal = Color(0xFF0D9488)

/**
 * The card a listener sees for someone's screen-share audio (screen-audio-v1): "<owner> · Screen audio".
 *
 * It plays apart from the sharer's voice and takes no part in names, the active speaker or the grid. Tapping it mutes
 * or unmutes the sound locally (only for this listener; the sharer and other listeners are not affected).
 */
class ScreenAudioCard(
    val remoteProducerId: String,
    val ownerName: String,
    private val consumer: WebRtcConsumer?
) : MediaSfuUIComponent {
    override val id: String get() = "screen-audio-$remoteProducerId"
    override val isVisible: Boolean get() = true
    override val isEnabled: Boolean get() = true
    override fun show() {}
    override fun hide() {}
    override fun enable() {}
    override fun disable() {}
    override fun dispose() {}

    val label: String get() = MediasfuScreenAudio.cardLabel(ownerName)

    /** Mutes ([muted] = true) or unmutes this sound on this device only. */
    fun setLocallyMuted(muted: Boolean) {
        runCatching { consumer?.track?.setEnabled(!muted) }
    }

    @Composable
    fun Render(modifier: Modifier = Modifier) {
        var muted by remember(remoteProducerId) { mutableStateOf(consumer?.track?.enabled == false) }
        val description = if (muted) "$label, muted for you. Tap to unmute." else "$label. Tap to mute for you."
        Row(
            modifier = modifier
                .widthIn(max = 220.dp)
                .background(Color(0xFF0B1F1D), RoundedCornerShape(10.dp))
                .border(1.dp, ScreenAudioTeal, RoundedCornerShape(10.dp))
                .clickable {
                    muted = !muted
                    setLocallyMuted(muted)
                }
                .semantics { contentDescription = description }
                .padding(horizontal = 10.dp, vertical = 8.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Icon(
                imageVector = if (muted) Icons.AutoMirrored.Filled.VolumeOff else Icons.AutoMirrored.Filled.VolumeUp,
                contentDescription = null,
                tint = if (muted) Color(0xFF9CA3AF) else ScreenAudioTeal,
                modifier = Modifier.size(18.dp)
            )
            Text(
                text = label,
                color = Color.White,
                fontSize = 13.sp,
                fontWeight = FontWeight.SemiBold,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis
            )
        }
    }
}
