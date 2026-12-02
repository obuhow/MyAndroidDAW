package com.daw

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import com.daw.ui.StudioApp
import com.daw.ui.theme.StudioTheme

/**
 * Thin entry point: the studio UI lives in `com.daw.ui` (docs/specs/004).
 */
class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            StudioTheme {
                StudioApp()
            }
        }
    }
}
