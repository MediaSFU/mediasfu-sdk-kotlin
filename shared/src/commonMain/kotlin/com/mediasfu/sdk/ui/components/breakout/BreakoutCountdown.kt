package com.mediasfu.sdk.ui.components.breakout

import androidx.compose.material3.LocalTextStyle
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import com.mediasfu.sdk.methods.breakout_rooms_methods.BREAKOUT_WARNING_BEFORE_MS
import com.mediasfu.sdk.methods.breakout_rooms_methods.BreakoutTimer
import com.mediasfu.sdk.methods.breakout_rooms_methods.breakoutNowMs
import com.mediasfu.sdk.methods.breakout_rooms_methods.formatBreakoutRemaining
import kotlinx.coroutines.delay

/** Red used for the last minute of a breakout timer. */
val BreakoutCountdownWarningColor = Color(0xFFD64545)

/**
 * Time left on the breakout timer (breakout-rooms-v2), ticking once a second; nothing when no timer runs.
 * The last 60 seconds show bold in [warningColor].
 *
 * @param prefix Text before the time, for example "Ends in".
 * @param warningColor Colour for the last minute (a coloured background may need another one to stay readable).
 */
@Composable
fun BreakoutCountdown(
    modifier: Modifier = Modifier,
    style: TextStyle = LocalTextStyle.current,
    color: Color = Color.Unspecified,
    prefix: String? = null,
    warningColor: Color = BreakoutCountdownWarningColor,
) {
    val timer by BreakoutTimer.state.collectAsState()
    var now by remember { mutableLongStateOf(breakoutNowMs()) }
    val endsAt = timer.endsAt
    LaunchedEffect(endsAt) {
        while (endsAt != null) {
            now = breakoutNowMs()
            delay(1000)
        }
    }
    if (endsAt == null) return
    val left = (endsAt - now).coerceAtLeast(0)
    val warning = left <= BREAKOUT_WARNING_BEFORE_MS
    val time = formatBreakoutRemaining(left)
    Text(
        text = if (prefix != null) "$prefix $time" else time,
        modifier = modifier.semantics {
            contentDescription = "Breakout rooms end in $time"
            if (warning) liveRegion = LiveRegionMode.Polite
        },
        style = style.copy(fontWeight = if (warning) FontWeight.Bold else style.fontWeight),
        color = if (warning) warningColor else color,
    )
}
