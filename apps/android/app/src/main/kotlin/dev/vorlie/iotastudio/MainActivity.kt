package dev.vorlie.iotastudio

import android.app.Activity
import android.content.Context
import android.content.pm.ActivityInfo
import android.content.res.Configuration
import android.net.Uri
import android.opengl.GLSurfaceView
import android.os.Bundle
import android.provider.OpenableColumns
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandHorizontally
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkHorizontally
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.displayCutoutPadding
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import kotlin.math.roundToInt

private val StudioBg = Color(0xFF0B0D12)
private val StudioSurface = Color(0xD4121620)
private val StudioSurfaceSolid = Color(0xFF151A26)
private val StudioBorder = Color(0xFF283146)
private val StudioAccent = Color(0xFF38D4FF)
private val StudioText = Color(0xFFF1F5F9)
private val StudioMuted = Color(0xFF94A3B8)
private val StudioError = Color(0xFFFF6B6B)

private val IotaDarkColorScheme = darkColorScheme(
    primary = StudioAccent,
    onPrimary = Color(0xFF04131A),
    background = StudioBg,
    onBackground = StudioText,
    surface = StudioSurfaceSolid,
    onSurface = StudioText,
    outline = StudioBorder,
    error = StudioError,
)

private data class BundledTemplate(
    val id: String,
    val label: String,
    val assetFile: String,
)

private val BundledTemplates = listOf(
    BundledTemplate("particle_form", "Particle Form", "particle_form.iota"),
    BundledTemplate("black_hole", "Black Hole", "black_hole.iota"),
    BundledTemplate("beyond_sdr", "Beyond SDR", "beyond_sdr.iota"),
    BundledTemplate("blaze_halo", "Blaze Halo", "blaze_halo.iota"),
)

private data class QualityPreset(val label: String, val maxEdge: Int)

private val QualityPresets = listOf(
    QualityPreset("720p", 1280),
    QualityPreset("480p", 854),
    QualityPreset("1080p", 1920),
    QualityPreset("Native", 0),
)

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.dark(android.graphics.Color.TRANSPARENT),
            navigationBarStyle = SystemBarStyle.dark(android.graphics.Color.TRANSPARENT),
        )
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        setContent {
            MaterialTheme(colorScheme = IotaDarkColorScheme) {
                IotaPlayerScreen()
            }
        }
    }
}

@Composable
private fun IotaPlayerScreen() {
    val context = LocalContext.current
    val activity = context as? Activity
    val lifecycleOwner = LocalLifecycleOwner.current
    val scope = rememberCoroutineScope()
    val isLandscape = LocalConfiguration.current.orientation == Configuration.ORIENTATION_LANDSCAPE

    var hudVisible by remember { mutableStateOf(true) }
    var inspectorOpen by remember { mutableStateOf(false) }
    var qualityIndex by remember { mutableIntStateOf(0) }
    var sceneSnapshot by remember { mutableStateOf(SceneSnapshot(0, emptyList())) }

    var activePresetLabel by remember { mutableStateOf(BundledTemplates.first().label) }
    var activeAudioLabel by remember { mutableStateOf("65 Hz Synth Pulse (Muted)") }
    var statusMessage by remember { mutableStateOf<String?>(null) }
    var gpuInfo by remember { mutableStateOf("Initializing OpenGL ES 3.0...") }

    var fps by remember { mutableFloatStateOf(0f) }
    var activeParticles by remember { mutableIntStateOf(0) }
    var drawCalls by remember { mutableIntStateOf(0) }
    var renderW by remember { mutableIntStateOf(0) }
    var renderH by remember { mutableIntStateOf(0) }
    var currentTimeSec by remember { mutableFloatStateOf(0f) }
    var durationSec by remember { mutableFloatStateOf(16f) }
    var isPlaying by remember { mutableStateOf(true) }
    var isScrubbing by remember { mutableStateOf(false) }
    var scrubPosition by remember { mutableFloatStateOf(0f) }

    val glViewRef = remember { mutableStateOf<GLSurfaceView?>(null) }

    // True immersive fullscreen in landscape or when HUD is hidden
    LaunchedEffect(hudVisible, isLandscape) {
        val win = activity?.window ?: return@LaunchedEffect
        val controller = WindowCompat.getInsetsController(win, win.decorView)
        controller.systemBarsBehavior =
            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        if (!hudVisible || isLandscape) {
            controller.hide(WindowInsetsCompat.Type.systemBars())
        } else {
            controller.show(WindowInsetsCompat.Type.systemBars())
        }
    }

    fun refreshInspector() {
        try {
            sceneSnapshot = parseSceneSnapshot(IotaNative.nativeGetSceneJson())
        } catch (_: Exception) {
        }
    }

    fun loadAssetTemplate(tpl: BundledTemplate) {
        try {
            val bytes = context.assets.open(tpl.assetFile).use { it.readBytes() }
            val err = IotaNative.nativeLoadProjectBytes(bytes)
            if (err.isEmpty()) {
                activePresetLabel = tpl.label
                statusMessage = null
                refreshInspector()
            } else {
                statusMessage = "Load failed: $err"
            }
        } catch (e: Exception) {
            statusMessage = "Missing asset ${tpl.assetFile}: ${e.message}"
        }
    }

    val openProjectLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenDocument()
    ) { uri: Uri? ->
        if (uri != null) {
            try {
                val bytes = context.contentResolver.openInputStream(uri)?.use { it.readBytes() }
                if (bytes != null) {
                    val err = IotaNative.nativeLoadProjectBytes(bytes)
                    if (err.isEmpty()) {
                        activePresetLabel = queryDisplayName(context, uri) ?: "Custom .iota"
                        statusMessage = null
                        refreshInspector()
                    } else {
                        statusMessage = "Project error: $err"
                    }
                }
            } catch (e: Exception) {
                statusMessage = "Failed to read file: ${e.message}"
            }
        }
    }

    val openAudioLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenDocument()
    ) { uri: Uri? ->
        if (uri != null) {
            val displayName = queryDisplayName(context, uri) ?: "Audio Track"
            statusMessage = "Decoding $displayName..."
            scope.launch {
                val err = withContext(Dispatchers.IO) {
                    try {
                        val decoded = AndroidAudioDecoder.decodeUri(context, uri)
                        IotaNative.nativeLoadAudioPcm(
                            decoded.interleavedStereo,
                            decoded.sampleRate,
                            decoded.channels,
                            displayName
                        )
                    } catch (_: Exception) {
                        try {
                            val ext = displayName.substringAfterLast('.', "mp3").take(8)
                            val cached = File(context.cacheDir, "picked_audio.$ext")
                            context.contentResolver.openInputStream(uri)?.use { input ->
                                cached.outputStream().use { output -> input.copyTo(output) }
                            }
                            IotaNative.nativeLoadAudioFile(cached.absolutePath)
                        } catch (fallbackEx: Exception) {
                            fallbackEx.message ?: "Failed to decode audio"
                        }
                    }
                }
                if (err.isEmpty()) {
                    activeAudioLabel = displayName
                    statusMessage = null
                } else {
                    statusMessage = "Audio error: $err"
                }
            }
        }
    }

    DisposableEffect(lifecycleOwner) {
        val observer = LifecycleEventObserver { _, event ->
            when (event) {
                Lifecycle.Event.ON_RESUME -> glViewRef.value?.onResume()
                Lifecycle.Event.ON_PAUSE -> glViewRef.value?.onPause()
                else -> Unit
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose {
            lifecycleOwner.lifecycle.removeObserver(observer)
        }
    }

    // In Landscape, use a true split-pane studio Row so the docked Inspector never overlaps the canvas!
    Row(
        modifier = Modifier
            .fillMaxSize()
            .background(StudioBg)
    ) {
        Box(
            modifier = Modifier
                .weight(1f)
                .fillMaxHeight()
        ) {
            // OpenGL ES 3.0 live viewport (automatically resizes cleanly when side Inspector opens/closes)
            AndroidView(
                modifier = Modifier
                    .fillMaxSize()
                    .pointerInput(Unit) {
                        detectTapGestures(onTap = { hudVisible = !hudVisible })
                    }
                    .pointerInput(Unit) {
                        detectDragGestures { change, dragAmount ->
                            change.consume()
                            IotaNative.nativeOrbitCamera(
                                deltaYawDeg = dragAmount.x * 0.28f,
                                deltaPitchDeg = dragAmount.y * 0.22f
                            )
                        }
                    },
                factory = { ctx ->
                    GLSurfaceView(ctx).apply {
                        setEGLContextClientVersion(3)
                        setEGLConfigChooser(8, 8, 8, 8, 0, 0)
                        preserveEGLContextOnPause = true
                        setRenderer(object : GLSurfaceView.Renderer {
                            private var lastUiUpdateMs = 0L
                            private var loadedInitialTemplate = false

                            override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) {
                                val ok = IotaNative.nativeInit()
                                if (ok) {
                                    val info = IotaNative.nativeGetGpuInfo()
                                    post { gpuInfo = info }
                                    if (!loadedInitialTemplate) {
                                        loadedInitialTemplate = true
                                        try {
                                            val first = BundledTemplates.first()
                                            val bytes = ctx.assets.open(first.assetFile).use { it.readBytes() }
                                            val err = IotaNative.nativeLoadProjectBytes(bytes)
                                            post {
                                                if (err.isNotEmpty()) {
                                                    statusMessage = "Initial preset error: $err"
                                                } else {
                                                    refreshInspector()
                                                }
                                            }
                                        } catch (e: Exception) {
                                            post { statusMessage = "Asset error: ${e.message}" }
                                        }
                                    }
                                } else {
                                    post { statusMessage = "OpenGL ES 3.0 initialization failed" }
                                }
                            }

                            override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) {
                                IotaNative.nativeResize(width, height)
                            }

                            override fun onDrawFrame(gl: GL10?) {
                                val stats = IotaNative.nativeRenderFrame()
                                val now = System.currentTimeMillis()
                                if (now - lastUiUpdateMs >= 100L && stats.size >= 8) {
                                    lastUiUpdateMs = now
                                    post {
                                        fps = stats[0]
                                        activeParticles = stats[1].roundToInt()
                                        drawCalls = stats[2].roundToInt()
                                        if (!isScrubbing) {
                                            currentTimeSec = stats[3]
                                        }
                                        durationSec = stats[4].coerceAtLeast(0.1f)
                                        isPlaying = stats[5] > 0.5f
                                        renderW = stats[6].roundToInt()
                                        renderH = stats[7].roundToInt()
                                    }
                                }
                            }
                        })
                        renderMode = GLSurfaceView.RENDERMODE_CONTINUOUSLY
                        glViewRef.value = this
                    }
                }
            )

            // Translucent Studio HUD Overlay
            androidx.compose.animation.AnimatedVisibility(
                visible = hudVisible,
                enter = fadeIn(),
                exit = fadeOut(),
                modifier = Modifier.fillMaxSize()
            ) {
                Box(modifier = Modifier.fillMaxSize()) {
                    // Top Bar: single compact toolbar in Landscape, 2-row studio header in Portrait
                    Column(
                        modifier = Modifier
                            .align(Alignment.TopCenter)
                            .fillMaxWidth()
                            .background(
                                Brush.verticalGradient(
                                    listOf(Color(0xD9090B10), Color(0x70090B10), Color.Transparent)
                                )
                            )
                            .then(
                                if (isLandscape) {
                                    Modifier.displayCutoutPadding().padding(horizontal = 12.dp, vertical = 8.dp)
                                } else {
                                    Modifier.statusBarsPadding().padding(horizontal = 14.dp, vertical = 10.dp)
                                }
                            )
                    ) {
                        if (isLandscape) {
                            // Ultra-clean single-row landscape toolbar
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(8.dp)
                            ) {
                                Box(
                                    modifier = Modifier
                                        .size(8.dp)
                                        .clip(CircleShape)
                                        .background(StudioAccent)
                                )
                                Text(
                                    text = "IOTA",
                                    color = StudioText,
                                    fontSize = 12.sp,
                                    fontWeight = FontWeight.Bold,
                                    letterSpacing = 1.4.sp
                                )

                                // Scrollable templates + file buttons in the middle
                                Row(
                                    modifier = Modifier
                                        .weight(1f)
                                        .horizontalScroll(rememberScrollState()),
                                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                                    verticalAlignment = Alignment.CenterVertically
                                ) {
                                    BundledTemplates.forEach { tpl ->
                                        val selected = activePresetLabel == tpl.label
                                        Surface(
                                            onClick = { loadAssetTemplate(tpl) },
                                            color = if (selected) StudioAccent.copy(alpha = 0.18f) else StudioSurface,
                                            shape = RoundedCornerShape(7.dp),
                                            border = BorderStroke(1.dp, if (selected) StudioAccent else StudioBorder)
                                        ) {
                                            Text(
                                                text = tpl.label,
                                                color = if (selected) StudioAccent else StudioText,
                                                fontSize = 11.sp,
                                                fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Medium,
                                                modifier = Modifier.padding(horizontal = 9.dp, vertical = 5.dp)
                                            )
                                        }
                                    }

                                    OutlinedButton(
                                        onClick = { openProjectLauncher.launch(arrayOf("*/*")) },
                                        shape = RoundedCornerShape(7.dp),
                                        border = BorderStroke(1.dp, StudioBorder),
                                        colors = ButtonDefaults.outlinedButtonColors(
                                            containerColor = StudioSurface,
                                            contentColor = StudioText
                                        ),
                                        contentPadding = PaddingValues(horizontal = 9.dp, vertical = 3.dp),
                                        modifier = Modifier.height(28.dp)
                                    ) {
                                        Text(".iota", fontSize = 11.sp)
                                    }

                                    OutlinedButton(
                                        onClick = { openAudioLauncher.launch(arrayOf("audio/*")) },
                                        shape = RoundedCornerShape(7.dp),
                                        border = BorderStroke(1.dp, StudioBorder),
                                        colors = ButtonDefaults.outlinedButtonColors(
                                            containerColor = StudioSurface,
                                            contentColor = StudioText
                                        ),
                                        contentPadding = PaddingValues(horizontal = 9.dp, vertical = 3.dp),
                                        modifier = Modifier.height(28.dp)
                                    ) {
                                        Text("Audio", fontSize = 11.sp)
                                    }
                                }

                                // Right-hand studio controls: Rotate, Quality, Inspect, FPS
                                Surface(
                                    onClick = {
                                        activity?.requestedOrientation =
                                            ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                                    },
                                    color = StudioSurface,
                                    shape = RoundedCornerShape(7.dp),
                                    border = BorderStroke(1.dp, StudioBorder)
                                ) {
                                    Text(
                                        text = "↻",
                                        color = StudioText,
                                        fontSize = 12.sp,
                                        modifier = Modifier.padding(horizontal = 8.dp, vertical = 4.dp)
                                    )
                                }

                                val qPreset = QualityPresets[qualityIndex]
                                Surface(
                                    onClick = {
                                        qualityIndex = (qualityIndex + 1) % QualityPresets.size
                                        IotaNative.nativeSetRenderQuality(QualityPresets[qualityIndex].maxEdge)
                                    },
                                    color = StudioSurface,
                                    shape = RoundedCornerShape(7.dp),
                                    border = BorderStroke(1.dp, StudioBorder)
                                ) {
                                    Text(
                                        text = qPreset.label,
                                        color = StudioText,
                                        fontFamily = FontFamily.Monospace,
                                        fontSize = 11.sp,
                                        modifier = Modifier.padding(horizontal = 8.dp, vertical = 5.dp)
                                    )
                                }

                                Surface(
                                    onClick = {
                                        if (!inspectorOpen) refreshInspector()
                                        inspectorOpen = !inspectorOpen
                                    },
                                    color = if (inspectorOpen) StudioAccent.copy(alpha = 0.2f) else StudioSurface,
                                    shape = RoundedCornerShape(7.dp),
                                    border = BorderStroke(1.dp, if (inspectorOpen) StudioAccent else StudioBorder)
                                ) {
                                    Text(
                                        text = "Inspect",
                                        color = if (inspectorOpen) StudioAccent else StudioText,
                                        fontSize = 11.sp,
                                        fontWeight = FontWeight.SemiBold,
                                        modifier = Modifier.padding(horizontal = 9.dp, vertical = 5.dp)
                                    )
                                }

                                Surface(
                                    color = StudioSurface,
                                    shape = RoundedCornerShape(7.dp),
                                    border = BorderStroke(1.dp, StudioBorder)
                                ) {
                                    Text(
                                        text = "${fps.roundToInt()} FPS",
                                        color = StudioAccent,
                                        fontFamily = FontFamily.Monospace,
                                        fontSize = 11.sp,
                                        fontWeight = FontWeight.SemiBold,
                                        modifier = Modifier.padding(horizontal = 8.dp, vertical = 5.dp)
                                    )
                                }
                            }
                        } else {
                            // Portrait 2-row studio header
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.SpaceBetween
                            ) {
                                Row(
                                    verticalAlignment = Alignment.CenterVertically,
                                    modifier = Modifier.weight(1f)
                                ) {
                                    Box(
                                        modifier = Modifier
                                            .size(8.dp)
                                            .clip(CircleShape)
                                            .background(StudioAccent)
                                    )
                                    Spacer(modifier = Modifier.width(8.dp))
                                    Column {
                                        Text(
                                            text = "IOTA STUDIO",
                                            color = StudioText,
                                            fontSize = 12.sp,
                                            fontWeight = FontWeight.Bold,
                                            letterSpacing = 1.4.sp
                                        )
                                        Text(
                                            text = activePresetLabel,
                                            color = StudioMuted,
                                            fontSize = 11.sp,
                                            maxLines = 1,
                                            overflow = TextOverflow.Ellipsis
                                        )
                                    }
                                }

                                Row(
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(5.dp)
                                ) {
                                    Surface(
                                        onClick = {
                                            activity?.requestedOrientation =
                                                ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                                        },
                                        color = StudioSurface,
                                        shape = RoundedCornerShape(8.dp),
                                        border = BorderStroke(1.dp, StudioBorder)
                                    ) {
                                        Text(
                                            text = "↻",
                                            color = StudioText,
                                            fontSize = 12.sp,
                                            modifier = Modifier.padding(horizontal = 7.dp, vertical = 4.dp)
                                        )
                                    }

                                    val qPreset = QualityPresets[qualityIndex]
                                    Surface(
                                        onClick = {
                                            qualityIndex = (qualityIndex + 1) % QualityPresets.size
                                            IotaNative.nativeSetRenderQuality(QualityPresets[qualityIndex].maxEdge)
                                        },
                                        color = StudioSurface,
                                        shape = RoundedCornerShape(8.dp),
                                        border = BorderStroke(1.dp, StudioBorder)
                                    ) {
                                        Text(
                                            text = qPreset.label,
                                            color = StudioText,
                                            fontFamily = FontFamily.Monospace,
                                            fontSize = 11.sp,
                                            fontWeight = FontWeight.Medium,
                                            modifier = Modifier.padding(horizontal = 7.dp, vertical = 5.dp)
                                        )
                                    }

                                    Surface(
                                        onClick = {
                                            if (!inspectorOpen) refreshInspector()
                                            inspectorOpen = !inspectorOpen
                                        },
                                        color = if (inspectorOpen) StudioAccent.copy(alpha = 0.2f) else StudioSurface,
                                        shape = RoundedCornerShape(8.dp),
                                        border = BorderStroke(
                                            1.dp,
                                            if (inspectorOpen) StudioAccent else StudioBorder
                                        )
                                    ) {
                                        Text(
                                            text = "Inspect",
                                            color = if (inspectorOpen) StudioAccent else StudioText,
                                            fontSize = 11.sp,
                                            fontWeight = FontWeight.SemiBold,
                                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 5.dp)
                                        )
                                    }

                                    Surface(
                                        color = StudioSurface,
                                        shape = RoundedCornerShape(8.dp),
                                        border = BorderStroke(1.dp, StudioBorder)
                                    ) {
                                        Row(
                                            modifier = Modifier.padding(horizontal = 7.dp, vertical = 5.dp),
                                            verticalAlignment = Alignment.CenterVertically,
                                            horizontalArrangement = Arrangement.spacedBy(5.dp)
                                        ) {
                                            Text(
                                                text = "${fps.roundToInt()} FPS",
                                                color = StudioAccent,
                                                fontFamily = FontFamily.Monospace,
                                                fontSize = 11.sp,
                                                fontWeight = FontWeight.SemiBold
                                            )
                                            if (renderW > 0 && renderH > 0) {
                                                Text(
                                                    text = "${renderW}×${renderH}",
                                                    color = StudioMuted,
                                                    fontFamily = FontFamily.Monospace,
                                                    fontSize = 10.sp
                                                )
                                            }
                                        }
                                    }
                                }
                            }

                            Spacer(modifier = Modifier.height(10.dp))

                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .horizontalScroll(rememberScrollState()),
                                horizontalArrangement = Arrangement.spacedBy(7.dp),
                                verticalAlignment = Alignment.CenterVertically
                            ) {
                                BundledTemplates.forEach { tpl ->
                                    val selected = activePresetLabel == tpl.label
                                    Surface(
                                        onClick = { loadAssetTemplate(tpl) },
                                        color = if (selected) StudioAccent.copy(alpha = 0.18f) else StudioSurface,
                                        shape = RoundedCornerShape(8.dp),
                                        border = BorderStroke(
                                            1.dp,
                                            if (selected) StudioAccent else StudioBorder
                                        )
                                    ) {
                                        Text(
                                            text = tpl.label,
                                            color = if (selected) StudioAccent else StudioText,
                                            fontSize = 11.sp,
                                            fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Medium,
                                            modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp)
                                        )
                                    }
                                }

                                OutlinedButton(
                                    onClick = { openProjectLauncher.launch(arrayOf("*/*")) },
                                    shape = RoundedCornerShape(8.dp),
                                    border = BorderStroke(1.dp, StudioBorder),
                                    colors = ButtonDefaults.outlinedButtonColors(
                                        containerColor = StudioSurface,
                                        contentColor = StudioText
                                    ),
                                    contentPadding = PaddingValues(horizontal = 10.dp, vertical = 4.dp),
                                    modifier = Modifier.height(30.dp)
                                ) {
                                    Text("Open .iota", fontSize = 11.sp)
                                }

                                OutlinedButton(
                                    onClick = { openAudioLauncher.launch(arrayOf("audio/*")) },
                                    shape = RoundedCornerShape(8.dp),
                                    border = BorderStroke(1.dp, StudioBorder),
                                    colors = ButtonDefaults.outlinedButtonColors(
                                        containerColor = StudioSurface,
                                        contentColor = StudioText
                                    ),
                                    contentPadding = PaddingValues(horizontal = 10.dp, vertical = 4.dp),
                                    modifier = Modifier.height(30.dp)
                                ) {
                                    Text("Pick Audio", fontSize = 11.sp)
                                }
                            }
                        }

                        statusMessage?.let { msg ->
                            Spacer(modifier = Modifier.height(6.dp))
                            val isInfo = msg.startsWith("Decoding ")
                            Surface(
                                color = (if (isInfo) StudioAccent else StudioError).copy(alpha = 0.16f),
                                shape = RoundedCornerShape(8.dp),
                                border = BorderStroke(
                                    1.dp,
                                    (if (isInfo) StudioAccent else StudioError).copy(alpha = 0.6f)
                                )
                            ) {
                                Text(
                                    text = msg,
                                    color = if (isInfo) StudioAccent else StudioError,
                                    fontSize = 11.sp,
                                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp)
                                )
                            }
                        }
                    }

                    // Portrait Inspector bottom drawer (below the 16:9 canvas)
                    if (!isLandscape) {
                        androidx.compose.animation.AnimatedVisibility(
                            visible = inspectorOpen,
                            enter = slideInVertically(initialOffsetY = { it }),
                            exit = slideOutVertically(targetOffsetY = { it }),
                            modifier = Modifier
                                .align(Alignment.BottomCenter)
                                .navigationBarsPadding()
                                .padding(start = 12.dp, end = 12.dp, bottom = 94.dp)
                                .fillMaxWidth()
                                .fillMaxHeight(0.36f)
                        ) {
                            InspectorPanel(
                                scene = sceneSnapshot,
                                onSceneMutated = { refreshInspector() },
                                onClose = { inspectorOpen = false }
                            )
                        }
                    }

                    // Bottom playback transport bar
                    Surface(
                        color = StudioSurface,
                        shape = RoundedCornerShape(12.dp),
                        border = BorderStroke(1.dp, StudioBorder),
                        modifier = Modifier
                            .align(Alignment.BottomCenter)
                            .fillMaxWidth()
                            .then(
                                if (isLandscape) {
                                    Modifier.displayCutoutPadding().padding(horizontal = 12.dp, vertical = 8.dp)
                                } else {
                                    Modifier.navigationBarsPadding().padding(horizontal = 14.dp, vertical = 12.dp)
                                }
                            )
                    ) {
                        Column(
                            modifier = Modifier.padding(
                                horizontal = 12.dp,
                                vertical = if (isLandscape) 6.dp else 10.dp
                            )
                        ) {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(10.dp)
                            ) {
                                Surface(
                                    onClick = {
                                        val next = !isPlaying
                                        isPlaying = next
                                        IotaNative.nativeSetPlaying(next)
                                    },
                                    color = StudioAccent,
                                    shape = CircleShape,
                                    modifier = Modifier.size(if (isLandscape) 30.dp else 36.dp)
                                ) {
                                    Box(contentAlignment = Alignment.Center) {
                                        Text(
                                            text = if (isPlaying) "❚❚" else "▶",
                                            color = Color(0xFF04131A),
                                            fontSize = 12.sp,
                                            fontWeight = FontWeight.Bold
                                        )
                                    }
                                }

                                Slider(
                                    value = (if (isScrubbing) scrubPosition else currentTimeSec)
                                        .coerceIn(0f, durationSec),
                                    onValueChange = {
                                        isScrubbing = true
                                        scrubPosition = it
                                    },
                                    onValueChangeFinished = {
                                        isScrubbing = false
                                        currentTimeSec = scrubPosition
                                        IotaNative.nativeSeek(scrubPosition.toDouble())
                                    },
                                    valueRange = 0f..durationSec,
                                    colors = SliderDefaults.colors(
                                        thumbColor = StudioAccent,
                                        activeTrackColor = StudioAccent,
                                        inactiveTrackColor = StudioBorder
                                    ),
                                    modifier = Modifier
                                        .weight(1f)
                                        .height(if (isLandscape) 24.dp else 32.dp)
                                )

                                Text(
                                    text = "${formatTime(if (isScrubbing) scrubPosition else currentTimeSec)} / ${formatTime(durationSec)}",
                                    color = StudioText,
                                    fontFamily = FontFamily.Monospace,
                                    fontSize = 11.sp
                                )

                                if (isLandscape && renderW > 0 && renderH > 0) {
                                    Text(
                                        text = "${renderW}×${renderH}",
                                        color = StudioMuted,
                                        fontFamily = FontFamily.Monospace,
                                        fontSize = 10.sp
                                    )
                                }
                            }

                            if (!isLandscape) {
                                Spacer(modifier = Modifier.height(4.dp))
                                Row(
                                    modifier = Modifier.fillMaxWidth(),
                                    horizontalArrangement = Arrangement.SpaceBetween,
                                    verticalAlignment = Alignment.CenterVertically
                                ) {
                                    Text(
                                        text = "♫ $activeAudioLabel",
                                        color = StudioMuted,
                                        fontSize = 11.sp,
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis,
                                        modifier = Modifier.weight(1f)
                                    )
                                    Spacer(modifier = Modifier.width(8.dp))
                                    Text(
                                        text = if (activeParticles > 0) {
                                            "$activeParticles pts • ${drawCalls}d • $gpuInfo"
                                        } else {
                                            "${drawCalls}d • $gpuInfo"
                                        },
                                        color = StudioMuted,
                                        fontFamily = FontFamily.Monospace,
                                        fontSize = 10.sp,
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis
                                    )
                                }
                            }
                        }
                    }
                }
            }
        }

        // Landscape dedicated right-hand Inspector dock (zero overlap with the GL viewport!)
        if (isLandscape) {
            AnimatedVisibility(
                visible = inspectorOpen && hudVisible,
                enter = expandHorizontally(expandFrom = Alignment.End),
                exit = shrinkHorizontally(shrinkTowards = Alignment.End),
                modifier = Modifier
                    .fillMaxHeight()
                    .width(320.dp)
                    .background(StudioBg)
                    .displayCutoutPadding()
                    .padding(top = 8.dp, bottom = 8.dp, end = 8.dp, start = 4.dp)
            ) {
                InspectorPanel(
                    scene = sceneSnapshot,
                    onSceneMutated = { refreshInspector() },
                    onClose = { inspectorOpen = false }
                )
            }
        }
    }
}

private fun formatTime(seconds: Float): String {
    val total = seconds.coerceAtLeast(0f).toInt()
    val mins = total / 60
    val secs = total % 60
    return "%02d:%02d".format(mins, secs)
}

private fun queryDisplayName(context: Context, uri: Uri): String? {
    return context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
        ?.use { cursor ->
            if (cursor.moveToFirst()) cursor.getString(0) else null
        }
}
