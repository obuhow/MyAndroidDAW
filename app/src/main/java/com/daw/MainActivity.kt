package com.daw

import android.graphics.Color
import android.os.Bundle
import android.os.StrictMode
import com.daw.BuildConfig
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import com.daw.ui.StudioApp
import com.daw.ui.theme.StudioTheme

/**
 * Thin entry point: the studio UI lives in `com.daw.ui` (docs/specs/004).
 *
 * The window draws edge to edge (mandatory from Android 15 on); the studio shell applies
 * the safe drawing insets, so the transport bar never hides behind the status bar.
 */
class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        if (BuildConfig.DEBUG) {
            StrictMode.setThreadPolicy(
                StrictMode.ThreadPolicy.Builder().detectAll().penaltyLog().build(),
            )
            StrictMode.setVmPolicy(
                StrictMode.VmPolicy.Builder().detectAll().penaltyLog().build(),
            )
        }
        super.onCreate(savedInstanceState)
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.dark(Color.TRANSPARENT),
            navigationBarStyle = SystemBarStyle.dark(Color.TRANSPARENT),
        )
        setContent {
            StudioTheme {
                StudioApp()
            }
        }
    }
}
