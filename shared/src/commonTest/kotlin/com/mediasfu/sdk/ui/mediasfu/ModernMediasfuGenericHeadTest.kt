package com.mediasfu.sdk.ui.mediasfu

import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import kotlin.test.Test
import kotlin.test.assertNotNull

class ModernMediasfuGenericHeadTest {
    @Test
    fun headRendererIsAStateDrivenComposable() {
        // A lambda, not a function reference: references to @Composable functions do not link on Kotlin/Native.
        val renderer: @Composable (MediasfuGenericState, Modifier, Boolean?) -> Unit =
            { state, modifier, useModernTheme -> ModernMediasfuGenericHead(state, modifier, useModernTheme) }

        assertNotNull(renderer)
    }
}
