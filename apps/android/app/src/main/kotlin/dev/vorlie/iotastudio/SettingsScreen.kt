package dev.vorlie.iotastudio

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.displayCutoutPadding
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.scale
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

private val SetBg = Color(0xFF0B0D12)
private val SetCard = Color(0xFF141824)
private val SetBorder = Color(0xFF283146)
private val SetAccent = Color(0xFF38D4FF)
private val SetText = Color(0xFFF1F5F9)
private val SetMuted = Color(0xFF94A3B8)

data class AppSettings(
    val qualityIndex: Int = 0,
    val fpsCapIndex: Int = 1,          // 0=30, 1=60, 2=Max
    val precompScaleIndex: Int = 1,    // 0=0.5x, 1=0.75x, 2=1.0x
    val fxaaEnabled: Boolean = false,
    val fastSdrMode: Boolean = false,
    val showFps: Boolean = true,
    val keepScreenOn: Boolean = true,
    val pauseAudioInBackground: Boolean = true,
) {
    fun resolvedTargetFps(): Int = when (fpsCapIndex) {
        0 -> 30
        1 -> 60
        else -> 0
    }

    fun resolvedPrecompScale(): Float = when (precompScaleIndex) {
        0 -> 0.5f
        1 -> 0.75f
        else -> 1.0f
    }
}

object SettingsStore {
    private const val PREFS_NAME = "iota_studio_prefs"
    private const val KEY_QUALITY = "quality_index"
    private const val KEY_FPS_CAP = "fps_cap_index"
    private const val KEY_PRECOMP_SCALE = "precomp_scale_index"
    private const val KEY_FXAA = "fxaa_enabled"
    private const val KEY_FAST_SDR = "fast_sdr_mode"
    private const val KEY_SHOW_FPS = "show_fps"
    private const val KEY_KEEP_SCREEN_ON = "keep_screen_on"
    private const val KEY_PAUSE_BG = "pause_audio_bg"

    fun load(context: Context): AppSettings {
        val p = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        return AppSettings(
            qualityIndex = p.getInt(KEY_QUALITY, 0).coerceIn(0, 3),
            fpsCapIndex = p.getInt(KEY_FPS_CAP, 1).coerceIn(0, 2),
            precompScaleIndex = p.getInt(KEY_PRECOMP_SCALE, 1).coerceIn(0, 2),
            fxaaEnabled = p.getBoolean(KEY_FXAA, false),
            fastSdrMode = p.getBoolean(KEY_FAST_SDR, false),
            showFps = p.getBoolean(KEY_SHOW_FPS, true),
            keepScreenOn = p.getBoolean(KEY_KEEP_SCREEN_ON, true),
            pauseAudioInBackground = p.getBoolean(KEY_PAUSE_BG, true),
        )
    }

    fun save(context: Context, settings: AppSettings) {
        context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).edit()
            .putInt(KEY_QUALITY, settings.qualityIndex)
            .putInt(KEY_FPS_CAP, settings.fpsCapIndex)
            .putInt(KEY_PRECOMP_SCALE, settings.precompScaleIndex)
            .putBoolean(KEY_FXAA, settings.fxaaEnabled)
            .putBoolean(KEY_FAST_SDR, settings.fastSdrMode)
            .putBoolean(KEY_SHOW_FPS, settings.showFps)
            .putBoolean(KEY_KEEP_SCREEN_ON, settings.keepScreenOn)
            .putBoolean(KEY_PAUSE_BG, settings.pauseAudioInBackground)
            .apply()
    }
}

private data class CreditEntry(val name: String, val role: String)

private val OpenSourceCredits = listOf(
    CreditEntry("GLM", "OpenGL Mathematics (MIT)"),
    CreditEntry("nlohmann/json", "JSON for Modern C++ (MIT)"),
    CreditEntry("miniaudio", "Audio playback & decoding (Public Domain / MIT-0)"),
    CreditEntry("KissFFT", "Fast Fourier Transform DSP (BSD-3-Clause)"),
    CreditEntry("miniz", "ZIP / .iota archive compression (MIT)"),
    CreditEntry("stb_image & stb_truetype", "Image & font rasterization (Public Domain / MIT)"),
    CreditEntry("Jetpack Compose & AndroidX", "Android declarative UI (Apache-2.0)"),
)

@Composable
fun SettingsScreen(
    settings: AppSettings,
    gpuInfo: String,
    renderResolution: String,
    onSettingsChanged: (AppSettings) -> Unit,
    onBack: () -> Unit,
) {
    val context = LocalContext.current
    var copiedDiag by remember { mutableStateOf(false) }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(SetBg)
            .statusBarsPadding()
            .navigationBarsPadding()
            .displayCutoutPadding()
            .padding(horizontal = 14.dp, vertical = 10.dp)
    ) {
        // Header
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Surface(
                onClick = onBack,
                color = SetCard,
                shape = RoundedCornerShape(8.dp),
                border = BorderStroke(1.dp, SetBorder)
            ) {
                Text(
                    text = "←",
                    color = SetText,
                    fontSize = 14.sp,
                    fontWeight = FontWeight.Bold,
                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp)
                )
            }
            Spacer(modifier = Modifier.width(10.dp))
            Column {
                Text(
                    text = "SETTINGS",
                    color = SetText,
                    fontSize = 13.sp,
                    fontWeight = FontWeight.Bold,
                    letterSpacing = 1.3.sp
                )
                Text(
                    text = "Rendering, playback, diagnostics & credits",
                    color = SetMuted,
                    fontSize = 11.sp
                )
            }
        }

        Spacer(modifier = Modifier.height(12.dp))

        Column(
            modifier = Modifier
                .fillMaxSize()
                .verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            // Rendering section
            SectionHeader("RENDERING")
            Surface(
                color = SetCard,
                shape = RoundedCornerShape(12.dp),
                border = BorderStroke(1.dp, SetBorder),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(modifier = Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    Text("Default Render Resolution", color = SetText, fontSize = 12.sp, fontWeight = FontWeight.Medium)
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(6.dp)
                    ) {
                        val labels = listOf("720p", "480p", "1080p", "Native")
                        labels.forEachIndexed { idx, label ->
                            val selected = settings.qualityIndex == idx
                            Surface(
                                onClick = { onSettingsChanged(settings.copy(qualityIndex = idx)) },
                                color = if (selected) SetAccent.copy(alpha = 0.18f) else SetBg,
                                shape = RoundedCornerShape(8.dp),
                                border = BorderStroke(1.dp, if (selected) SetAccent else SetBorder),
                                modifier = Modifier.weight(1f)
                            ) {
                                Text(
                                    text = label,
                                    color = if (selected) SetAccent else SetMuted,
                                    fontFamily = FontFamily.Monospace,
                                    fontSize = 11.sp,
                                    fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                                    modifier = Modifier.padding(vertical = 8.dp).padding(horizontal = 4.dp),
                                    textAlign = androidx.compose.ui.text.style.TextAlign.Center
                                )
                            }
                        }
                    }

                    HorizontalDivider(color = SetBorder, thickness = 1.dp)

                    Text("Frame Rate Cap (Thermal Control)", color = SetText, fontSize = 12.sp, fontWeight = FontWeight.Medium)
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(6.dp)
                    ) {
                        val fpsLabels = listOf("30 FPS", "60 FPS", "Max")
                        fpsLabels.forEachIndexed { idx, label ->
                            val selected = settings.fpsCapIndex == idx
                            Surface(
                                onClick = { onSettingsChanged(settings.copy(fpsCapIndex = idx)) },
                                color = if (selected) SetAccent.copy(alpha = 0.18f) else SetBg,
                                shape = RoundedCornerShape(8.dp),
                                border = BorderStroke(1.dp, if (selected) SetAccent else SetBorder),
                                modifier = Modifier.weight(1f)
                            ) {
                                Text(
                                    text = label,
                                    color = if (selected) SetAccent else SetMuted,
                                    fontFamily = FontFamily.Monospace,
                                    fontSize = 11.sp,
                                    fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                                    modifier = Modifier.padding(vertical = 8.dp, horizontal = 4.dp),
                                    textAlign = androidx.compose.ui.text.style.TextAlign.Center
                                )
                            }
                        }
                    }

                    Text("Nested Precomp Resolution", color = SetText, fontSize = 12.sp, fontWeight = FontWeight.Medium)
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(6.dp)
                    ) {
                        val scaleLabels = listOf("0.5× Fast", "0.75× Balanced", "1.0× Full")
                        scaleLabels.forEachIndexed { idx, label ->
                            val selected = settings.precompScaleIndex == idx
                            Surface(
                                onClick = { onSettingsChanged(settings.copy(precompScaleIndex = idx)) },
                                color = if (selected) SetAccent.copy(alpha = 0.18f) else SetBg,
                                shape = RoundedCornerShape(8.dp),
                                border = BorderStroke(1.dp, if (selected) SetAccent else SetBorder),
                                modifier = Modifier.weight(1f)
                            ) {
                                Text(
                                    text = label,
                                    color = if (selected) SetAccent else SetMuted,
                                    fontSize = 10.sp,
                                    fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                                    modifier = Modifier.padding(vertical = 8.dp, horizontal = 4.dp),
                                    textAlign = androidx.compose.ui.text.style.TextAlign.Center
                                )
                            }
                        }
                    }

                    HorizontalDivider(color = SetBorder, thickness = 1.dp)

                    SettingsToggleRow(
                        title = "Fast SDR Mode (RGBA8)",
                        subtitle = "Halves GPU memory bandwidth across multi-comp projects (disables HDR bloom)",
                        checked = settings.fastSdrMode,
                        onCheckedChange = { onSettingsChanged(settings.copy(fastSdrMode = it)) }
                    )

                    SettingsToggleRow(
                        title = "FXAA Anti-Aliasing",
                        subtitle = "Extra fullscreen pass (off by default on high-DPI phones)",
                        checked = settings.fxaaEnabled,
                        onCheckedChange = { onSettingsChanged(settings.copy(fxaaEnabled = it)) }
                    )

                    SettingsToggleRow(
                        title = "Show FPS Counter",
                        subtitle = "Display live frame rate in the top HUD bar",
                        checked = settings.showFps,
                        onCheckedChange = { onSettingsChanged(settings.copy(showFps = it)) }
                    )

                    SettingsToggleRow(
                        title = "Keep Screen On",
                        subtitle = "Prevent display sleep while previewing visuals",
                        checked = settings.keepScreenOn,
                        onCheckedChange = { onSettingsChanged(settings.copy(keepScreenOn = it)) }
                    )
                }
            }

            // Playback section
            SectionHeader("PLAYBACK")
            Surface(
                color = SetCard,
                shape = RoundedCornerShape(12.dp),
                border = BorderStroke(1.dp, SetBorder),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(modifier = Modifier.padding(12.dp)) {
                    SettingsToggleRow(
                        title = "Pause Audio in Background",
                        subtitle = "Automatically pause playback when switching apps",
                        checked = settings.pauseAudioInBackground,
                        onCheckedChange = { onSettingsChanged(settings.copy(pauseAudioInBackground = it)) }
                    )
                }
            }

            // Diagnostics section
            SectionHeader("DEVICE & GPU DIAGNOSTICS")
            Surface(
                color = SetCard,
                shape = RoundedCornerShape(12.dp),
                border = BorderStroke(1.dp, SetBorder),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(modifier = Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    DiagLine("Device", "${Build.MANUFACTURER} ${Build.MODEL}")
                    DiagLine("Android", "${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})")
                    DiagLine("ABI", Build.SUPPORTED_ABIS.firstOrNull() ?: "arm64-v8a")
                    DiagLine("Render", renderResolution)
                    DiagLine("GPU", gpuInfo)

                    Spacer(modifier = Modifier.height(4.dp))
                    Surface(
                        onClick = {
                            val summary = buildString {
                                appendLine("Iota Studio Android 0.1.0-alpha (Engine v2.4.0)")
                                appendLine("Device: ${Build.MANUFACTURER} ${Build.MODEL}")
                                appendLine("Android: ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})")
                                appendLine("GPU: $gpuInfo")
                                appendLine("Render: $renderResolution")
                            }
                            val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                            cm.setPrimaryClip(ClipData.newPlainText("Iota Diagnostics", summary))
                            copiedDiag = true
                        },
                        color = SetBg,
                        shape = RoundedCornerShape(8.dp),
                        border = BorderStroke(1.dp, if (copiedDiag) SetAccent else SetBorder)
                    ) {
                        Text(
                            text = if (copiedDiag) "Copied Diagnostics ✓" else "Copy Diagnostics for Bug Report",
                            color = if (copiedDiag) SetAccent else SetText,
                            fontSize = 11.sp,
                            fontWeight = FontWeight.Medium,
                            modifier = Modifier.padding(horizontal = 10.dp, vertical = 7.dp)
                        )
                    }
                }
            }

            // About & Credits section
            SectionHeader("ABOUT & CREDITS")
            Surface(
                color = SetCard,
                shape = RoundedCornerShape(12.dp),
                border = BorderStroke(1.dp, SetBorder),
                modifier = Modifier.fillMaxWidth()
            ) {
                Column(modifier = Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Column {
                            Text(
                                text = "Iota Studio",
                                color = SetText,
                                fontSize = 15.sp,
                                fontWeight = FontWeight.Bold
                            )
                            Text(
                                text = "Engine v2.4.0 • Android 0.1.0-alpha",
                                color = SetAccent,
                                fontFamily = FontFamily.Monospace,
                                fontSize = 11.sp
                            )
                        }
                        Surface(
                            onClick = {
                                try {
                                    val intent = Intent(
                                        Intent.ACTION_VIEW,
                                        Uri.parse("https://github.com/vorlie/iota-studio")
                                    )
                                    context.startActivity(intent)
                                } catch (_: Exception) {
                                }
                            },
                            color = SetAccent.copy(alpha = 0.14f),
                            shape = RoundedCornerShape(8.dp),
                            border = BorderStroke(1.dp, SetAccent.copy(alpha = 0.7f))
                        ) {
                            Text(
                                text = "GitHub ↗",
                                color = SetAccent,
                                fontSize = 11.sp,
                                fontWeight = FontWeight.SemiBold,
                                modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp)
                            )
                        }
                    }

                    Text(
                        text = "Created by Vorlie. Licensed under GNU General Public License v3.0 or later (GPL-3.0-or-later).",
                        color = SetMuted,
                        fontSize = 11.sp,
                        lineHeight = 16.sp
                    )

                    HorizontalDivider(color = SetBorder, thickness = 1.dp)

                    Text(
                        text = "OPEN SOURCE LIBRARIES",
                        color = SetMuted,
                        fontSize = 10.sp,
                        fontWeight = FontWeight.SemiBold,
                        letterSpacing = 1.0.sp
                    )

                    OpenSourceCredits.forEach { credit ->
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Text(
                                text = credit.name,
                                color = SetText,
                                fontSize = 11.sp,
                                fontWeight = FontWeight.Medium
                            )
                            Text(
                                text = credit.role,
                                color = SetMuted,
                                fontSize = 10.sp
                            )
                        }
                    }
                }
            }

            Spacer(modifier = Modifier.height(12.dp))
        }
    }
}

@Composable
private fun SectionHeader(title: String) {
    Text(
        text = title,
        color = SetMuted,
        fontSize = 10.sp,
        fontWeight = FontWeight.Bold,
        letterSpacing = 1.2.sp,
        modifier = Modifier.padding(start = 2.dp)
    )
}

@Composable
private fun SettingsToggleRow(
    title: String,
    subtitle: String,
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Column(modifier = Modifier.weight(1f)) {
            Text(title, color = SetText, fontSize = 12.sp, fontWeight = FontWeight.Medium)
            Text(subtitle, color = SetMuted, fontSize = 10.sp)
        }
        Spacer(modifier = Modifier.width(8.dp))
        Switch(
            checked = checked,
            onCheckedChange = onCheckedChange,
            colors = SwitchDefaults.colors(
                checkedThumbColor = Color(0xFF04131A),
                checkedTrackColor = SetAccent,
                uncheckedTrackColor = SetBorder
            ),
            modifier = Modifier.scale(0.8f)
        )
    }
}

@Composable
private fun DiagLine(label: String, value: String) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Text(label, color = SetMuted, fontSize = 11.sp)
        Spacer(modifier = Modifier.width(12.dp))
        Text(
            text = value,
            color = SetText,
            fontFamily = FontFamily.Monospace,
            fontSize = 10.sp,
            modifier = Modifier.weight(1f),
            textAlign = androidx.compose.ui.text.style.TextAlign.End
        )
    }
}
