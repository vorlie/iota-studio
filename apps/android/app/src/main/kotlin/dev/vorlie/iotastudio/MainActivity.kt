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
import androidx.activity.compose.BackHandler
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
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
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
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.HorizontalDivider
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
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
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
private val StudioModalBg = Color(0xF510141E)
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

private enum class ActiveView {
    Studio,
    AudioLibrary,
    Settings,
}

private data class BundledTemplate(
    val id: String,
    val label: String,
    val subtitle: String,
    val assetFile: String,
)

private val BundledTemplates = listOf(
    BundledTemplate("particle_form", "Particle Form", "3D GPU particle field + HDR bloom", "particle_form.iota"),
    BundledTemplate("black_hole", "Black Hole", "Relativistic raymarch + 360° lensing (heavy)", "black_hole.iota"),
    BundledTemplate("beyond_sdr", "Beyond SDR", "HDR bloom & audio-reactive showcase", "beyond_sdr.iota"),
    BundledTemplate("blaze_halo", "Blaze Halo", "Radial audio spectrum halo", "blaze_halo.iota"),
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
    val configuration = LocalConfiguration.current
    val isLandscape = configuration.orientation == Configuration.ORIENTATION_LANDSCAPE
    val screenWidthDp = configuration.screenWidthDp
    val screenHeightDp = configuration.screenHeightDp
    val isCompactWidth = screenWidthDp < 420
    val landscapeInspectorWidth = (screenWidthDp * 0.38f).dp.coerceIn(240.dp, 330.dp)

    var settings by remember { mutableStateOf(SettingsStore.load(context)) }
    var activeView by remember { mutableStateOf(ActiveView.Studio) }
    var hudVisible by remember { mutableStateOf(true) }
    var inspectorOpen by remember { mutableStateOf(false) }
    var projectsModalOpen by remember { mutableStateOf(false) }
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
    var wasPlayingBeforeBg by remember { mutableStateOf(false) }
    var isScrubbing by remember { mutableStateOf(false) }
    var scrubPosition by remember { mutableFloatStateOf(0f) }

    val glViewRef = remember { mutableStateOf<GLSurfaceView?>(null) }

    fun pushNativePerfSettings(s: AppSettings) {
        val qIdx = s.qualityIndex.coerceIn(0, QualityPresets.lastIndex)
        IotaNative.nativeSetRenderQuality(QualityPresets[qIdx].maxEdge)
        IotaNative.nativeSetPerfOptions(
            targetFps = s.resolvedTargetFps(),
            fxaa = s.fxaaEnabled,
            precompScale = s.resolvedPrecompScale(),
            forceSdr = s.fastSdrMode,
            cubemapInterval = 6,
            cubemapMaxFace = 256,
        )
    }

    fun applySettings(updated: AppSettings) {
        settings = updated
        SettingsStore.save(context, updated)
        pushNativePerfSettings(updated)
    }

    // Apply persisted screen-on flag dynamically
    LaunchedEffect(settings.keepScreenOn) {
        val win = activity?.window ?: return@LaunchedEffect
        if (settings.keepScreenOn) {
            win.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        } else {
            win.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }
    }

    // Immersive fullscreen in Studio landscape / hidden HUD; normal bars in Audio Library & Settings
    LaunchedEffect(hudVisible, isLandscape, activeView) {
        val win = activity?.window ?: return@LaunchedEffect
        val controller = WindowCompat.getInsetsController(win, win.decorView)
        controller.systemBarsBehavior =
            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        if (activeView == ActiveView.Studio && (!hudVisible || isLandscape)) {
            controller.hide(WindowInsetsCompat.Type.systemBars())
        } else {
            controller.show(WindowInsetsCompat.Type.systemBars())
        }
    }

    // System back button returns to Studio view or closes Inspector
    BackHandler(enabled = activeView != ActiveView.Studio || inspectorOpen) {
        if (activeView != ActiveView.Studio) {
            activeView = ActiveView.Studio
        } else if (inspectorOpen) {
            inspectorOpen = false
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

    fun decodeAndLoadAudio(uri: Uri, displayName: String) {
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
            activeView = ActiveView.Studio
            decodeAndLoadAudio(uri, displayName)
        }
    }

    DisposableEffect(lifecycleOwner, settings.pauseAudioInBackground) {
        val observer = LifecycleEventObserver { _, event ->
            when (event) {
                Lifecycle.Event.ON_RESUME -> {
                    glViewRef.value?.onResume()
                    if (settings.pauseAudioInBackground && wasPlayingBeforeBg) {
                        wasPlayingBeforeBg = false
                        IotaNative.nativeSetPlaying(true)
                    }
                }
                Lifecycle.Event.ON_PAUSE -> {
                    glViewRef.value?.onPause()
                    if (settings.pauseAudioInBackground && isPlaying) {
                        wasPlayingBeforeBg = true
                        IotaNative.nativeSetPlaying(false)
                    }
                }
                else -> Unit
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose {
            lifecycleOwner.lifecycle.removeObserver(observer)
        }
    }

    // Projects & Media Modal
    if (projectsModalOpen) {
        ProjectsModal(
            activePresetLabel = activePresetLabel,
            activeAudioLabel = activeAudioLabel,
            onSelectTemplate = { tpl ->
                loadAssetTemplate(tpl)
                projectsModalOpen = false
            },
            onOpenProject = {
                projectsModalOpen = false
                openProjectLauncher.launch(arrayOf("*/*"))
            },
            onOpenAudioLibrary = {
                projectsModalOpen = false
                activeView = ActiveView.AudioLibrary
            },
            onOpenSettings = {
                projectsModalOpen = false
                activeView = ActiveView.Settings
            },
            onDismiss = { projectsModalOpen = false }
        )
    }

    Box(modifier = Modifier.fillMaxSize().background(StudioBg)) {
        // Primary Studio Viewport (always mounted so EGL context stays warm!)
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
                                        pushNativePerfSettings(settings)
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
                    visible = hudVisible && activeView == ActiveView.Studio,
                    enter = fadeIn(),
                    exit = fadeOut(),
                    modifier = Modifier.fillMaxSize()
                ) {
                    Box(modifier = Modifier.fillMaxSize()) {
                        // Unified single-row studio top bar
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
                                        Modifier.statusBarsPadding().padding(
                                            horizontal = if (isCompactWidth) 10.dp else 14.dp,
                                            vertical = 10.dp
                                        )
                                    }
                                )
                        ) {
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.SpaceBetween
                            ) {
                                // Project selector pill (opens Projects & Media modal)
                                Surface(
                                    onClick = { projectsModalOpen = true },
                                    color = StudioSurface,
                                    shape = RoundedCornerShape(8.dp),
                                    border = BorderStroke(1.dp, StudioBorder),
                                    modifier = Modifier.weight(1f, fill = false)
                                ) {
                                    Row(
                                        verticalAlignment = Alignment.CenterVertically,
                                        modifier = Modifier.padding(horizontal = 9.dp, vertical = 6.dp)
                                    ) {
                                        Box(
                                            modifier = Modifier
                                                .size(7.dp)
                                                .clip(CircleShape)
                                                .background(StudioAccent)
                                        )
                                        Spacer(modifier = Modifier.width(7.dp))
                                        Text(
                                            text = activePresetLabel,
                                            color = StudioText,
                                            fontSize = 11.sp,
                                            fontWeight = FontWeight.SemiBold,
                                            maxLines = 1,
                                            overflow = TextOverflow.Ellipsis,
                                            modifier = Modifier.weight(1f, fill = false)
                                        )
                                        Spacer(modifier = Modifier.width(4.dp))
                                        Text(
                                            text = "▾",
                                            color = StudioMuted,
                                            fontSize = 10.sp
                                        )
                                    }
                                }

                                Spacer(modifier = Modifier.width(5.dp))

                                // Right-hand studio controls: Rotate, Quality, Inspect, Settings, FPS
                                Row(
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.spacedBy(4.dp)
                                ) {
                                    Surface(
                                        onClick = {
                                            activity?.requestedOrientation = if (isLandscape) {
                                                ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                                            } else {
                                                ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                                            }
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

                                    val qIdx = settings.qualityIndex.coerceIn(0, QualityPresets.lastIndex)
                                    val qPreset = QualityPresets[qIdx]
                                    Surface(
                                        onClick = {
                                            val nextIdx = (qIdx + 1) % QualityPresets.size
                                            applySettings(settings.copy(qualityIndex = nextIdx))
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
                                        onClick = { activeView = ActiveView.Settings },
                                        color = StudioSurface,
                                        shape = RoundedCornerShape(8.dp),
                                        border = BorderStroke(1.dp, StudioBorder)
                                    ) {
                                        Text(
                                            text = "⚙",
                                            color = StudioText,
                                            fontSize = 12.sp,
                                            modifier = Modifier.padding(horizontal = 7.dp, vertical = 4.dp)
                                        )
                                    }

                                    if (settings.showFps) {
                                        Surface(
                                            color = StudioSurface,
                                            shape = RoundedCornerShape(8.dp),
                                            border = BorderStroke(1.dp, StudioBorder)
                                        ) {
                                            Text(
                                                text = "${fps.roundToInt()}",
                                                color = StudioAccent,
                                                fontFamily = FontFamily.Monospace,
                                                fontSize = 11.sp,
                                                fontWeight = FontWeight.SemiBold,
                                                modifier = Modifier.padding(horizontal = 7.dp, vertical = 5.dp)
                                            )
                                        }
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

                        // Portrait Inspector bottom drawer
                        if (!isLandscape) {
                            androidx.compose.animation.AnimatedVisibility(
                                visible = inspectorOpen,
                                enter = slideInVertically(initialOffsetY = { it }),
                                exit = slideOutVertically(targetOffsetY = { it }),
                                modifier = Modifier
                                    .align(Alignment.BottomCenter)
                                    .navigationBarsPadding()
                                    .padding(
                                        start = if (isCompactWidth) 8.dp else 12.dp,
                                        end = if (isCompactWidth) 8.dp else 12.dp,
                                        bottom = 88.dp
                                    )
                                    .fillMaxWidth()
                                    .fillMaxHeight(if (screenHeightDp < 680) 0.42f else 0.38f)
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
                                        Modifier.navigationBarsPadding().padding(
                                            horizontal = if (isCompactWidth) 10.dp else 14.dp,
                                            vertical = 10.dp
                                        )
                                    }
                                )
                        ) {
                            Column(
                                modifier = Modifier.padding(
                                    horizontal = 12.dp,
                                    vertical = if (isLandscape) 6.dp else 9.dp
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
                                        modifier = Modifier.size(if (isLandscape) 30.dp else 34.dp)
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
                                            .height(if (isLandscape) 24.dp else 30.dp)
                                    )

                                    Text(
                                        text = "${formatTime(if (isScrubbing) scrubPosition else currentTimeSec)} / ${formatTime(durationSec)}",
                                        color = StudioText,
                                        fontFamily = FontFamily.Monospace,
                                        fontSize = 11.sp
                                    )

                                    if (isLandscape) {
                                        Surface(
                                            onClick = { activeView = ActiveView.AudioLibrary },
                                            color = StudioSurfaceSolid,
                                            shape = RoundedCornerShape(6.dp),
                                            border = BorderStroke(1.dp, StudioBorder)
                                        ) {
                                            Text(
                                                text = "♫",
                                                color = StudioAccent,
                                                fontSize = 11.sp,
                                                modifier = Modifier.padding(horizontal = 8.dp, vertical = 4.dp)
                                            )
                                        }
                                    }
                                }

                                if (!isLandscape) {
                                    Spacer(modifier = Modifier.height(3.dp))
                                    Row(
                                        modifier = Modifier.fillMaxWidth(),
                                        horizontalArrangement = Arrangement.SpaceBetween,
                                        verticalAlignment = Alignment.CenterVertically
                                    ) {
                                        Text(
                                            text = "♫ $activeAudioLabel ▸",
                                            color = StudioAccent,
                                            fontSize = 10.sp,
                                            maxLines = 1,
                                            overflow = TextOverflow.Ellipsis,
                                            modifier = Modifier
                                                .weight(1f)
                                                .clickable { activeView = ActiveView.AudioLibrary }
                                        )
                                        Spacer(modifier = Modifier.width(8.dp))
                                        Text(
                                            text = if (renderW > 0 && renderH > 0) {
                                                "${renderW}×${renderH} • ${drawCalls}d"
                                            } else {
                                                gpuInfo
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

            // Landscape dedicated right-hand Inspector dock
            if (isLandscape) {
                AnimatedVisibility(
                    visible = inspectorOpen && hudVisible && activeView == ActiveView.Studio,
                    enter = expandHorizontally(expandFrom = Alignment.End),
                    exit = shrinkHorizontally(shrinkTowards = Alignment.End),
                    modifier = Modifier
                        .fillMaxHeight()
                        .width(landscapeInspectorWidth)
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

        // Full-screen Audio Library view
        androidx.compose.animation.AnimatedVisibility(
            visible = activeView == ActiveView.AudioLibrary,
            enter = fadeIn(),
            exit = fadeOut(),
            modifier = Modifier.fillMaxSize()
        ) {
            AudioLibraryScreen(
                activeAudioLabel = activeAudioLabel,
                onSelectTrack = { uri, title ->
                    activeView = ActiveView.Studio
                    decodeAndLoadAudio(uri, title)
                },
                onBrowseFiles = { openAudioLauncher.launch(arrayOf("audio/*")) },
                onBack = { activeView = ActiveView.Studio }
            )
        }

        // Full-screen Settings & Credits view
        androidx.compose.animation.AnimatedVisibility(
            visible = activeView == ActiveView.Settings,
            enter = fadeIn(),
            exit = fadeOut(),
            modifier = Modifier.fillMaxSize()
        ) {
            SettingsScreen(
                settings = settings,
                gpuInfo = gpuInfo,
                renderResolution = if (renderW > 0 && renderH > 0) "${renderW}×${renderH}" else "Initializing",
                onSettingsChanged = { applySettings(it) },
                onBack = { activeView = ActiveView.Studio }
            )
        }
    }
}

@Composable
private fun ProjectsModal(
    activePresetLabel: String,
    activeAudioLabel: String,
    onSelectTemplate: (BundledTemplate) -> Unit,
    onOpenProject: () -> Unit,
    onOpenAudioLibrary: () -> Unit,
    onOpenSettings: () -> Unit,
    onDismiss: () -> Unit,
) {
    Dialog(
        onDismissRequest = onDismiss,
        properties = DialogProperties(usePlatformDefaultWidth = false)
    ) {
        Surface(
            color = StudioModalBg,
            shape = RoundedCornerShape(16.dp),
            border = BorderStroke(1.dp, StudioBorder),
            modifier = Modifier
                .fillMaxWidth(0.92f)
                .padding(vertical = 20.dp)
        ) {
            Column(
                modifier = Modifier
                    .padding(14.dp)
                    .verticalScroll(rememberScrollState())
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Box(
                            modifier = Modifier
                                .size(8.dp)
                                .clip(CircleShape)
                                .background(StudioAccent)
                        )
                        Spacer(modifier = Modifier.width(8.dp))
                        Text(
                            text = "PROJECTS & MEDIA",
                            color = StudioText,
                            fontSize = 12.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 1.4.sp
                        )
                    }
                    Surface(
                        onClick = onDismiss,
                        color = StudioSurfaceSolid,
                        shape = RoundedCornerShape(6.dp),
                        border = BorderStroke(1.dp, StudioBorder)
                    ) {
                        Text(
                            text = "✕",
                            color = StudioMuted,
                            fontSize = 11.sp,
                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 4.dp)
                        )
                    }
                }

                Spacer(modifier = Modifier.height(10.dp))

                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    OutlinedButton(
                        onClick = onOpenProject,
                        shape = RoundedCornerShape(9.dp),
                        border = BorderStroke(1.dp, StudioAccent.copy(alpha = 0.7f)),
                        colors = ButtonDefaults.outlinedButtonColors(
                            containerColor = StudioAccent.copy(alpha = 0.12f),
                            contentColor = StudioAccent
                        ),
                        contentPadding = PaddingValues(horizontal = 8.dp, vertical = 8.dp),
                        modifier = Modifier.weight(1f)
                    ) {
                        Text("Open .iota", fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
                    }

                    OutlinedButton(
                        onClick = onOpenAudioLibrary,
                        shape = RoundedCornerShape(9.dp),
                        border = BorderStroke(1.dp, StudioBorder),
                        colors = ButtonDefaults.outlinedButtonColors(
                            containerColor = StudioSurfaceSolid,
                            contentColor = StudioText
                        ),
                        contentPadding = PaddingValues(horizontal = 8.dp, vertical = 8.dp),
                        modifier = Modifier.weight(1f)
                    ) {
                        Text("Audio Library", fontSize = 12.sp, fontWeight = FontWeight.Medium)
                    }
                }

                Spacer(modifier = Modifier.height(6.dp))
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        text = "♫ $activeAudioLabel",
                        color = StudioMuted,
                        fontSize = 10.sp,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f)
                    )
                    Spacer(modifier = Modifier.width(8.dp))
                    Text(
                        text = "Settings ▸",
                        color = StudioAccent,
                        fontSize = 10.sp,
                        fontWeight = FontWeight.Medium,
                        modifier = Modifier.clickable(onClick = onOpenSettings)
                    )
                }

                Spacer(modifier = Modifier.height(10.dp))
                HorizontalDivider(color = StudioBorder, thickness = 1.dp)
                Spacer(modifier = Modifier.height(10.dp))

                Text(
                    text = "BUNDLED TEMPLATES",
                    color = StudioMuted,
                    fontSize = 10.sp,
                    fontWeight = FontWeight.SemiBold,
                    letterSpacing = 1.1.sp
                )

                Spacer(modifier = Modifier.height(8.dp))

                Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    BundledTemplates.forEach { tpl ->
                        val selected = activePresetLabel == tpl.label
                        Surface(
                            onClick = { onSelectTemplate(tpl) },
                            color = if (selected) StudioAccent.copy(alpha = 0.14f) else StudioSurfaceSolid,
                            shape = RoundedCornerShape(10.dp),
                            border = BorderStroke(1.dp, if (selected) StudioAccent else StudioBorder),
                            modifier = Modifier.fillMaxWidth()
                        ) {
                            Row(
                                modifier = Modifier.padding(horizontal = 12.dp, vertical = 10.dp),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.SpaceBetween
                            ) {
                                Column(modifier = Modifier.weight(1f)) {
                                    Text(
                                        text = tpl.label,
                                        color = if (selected) StudioAccent else StudioText,
                                        fontSize = 13.sp,
                                        fontWeight = FontWeight.SemiBold
                                    )
                                    Text(
                                        text = tpl.subtitle,
                                        color = StudioMuted,
                                        fontSize = 11.sp,
                                        maxLines = 1,
                                        overflow = TextOverflow.Ellipsis
                                    )
                                }
                                if (selected) {
                                    Text(
                                        text = "ACTIVE",
                                        color = StudioAccent,
                                        fontFamily = FontFamily.Monospace,
                                        fontSize = 10.sp,
                                        fontWeight = FontWeight.Bold
                                    )
                                }
                            }
                        }
                    }
                }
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
