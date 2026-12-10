package dev.vorlie.iotastudio

object IotaNative {
    init {
        System.loadLibrary("iota_android")
    }

    external fun nativeInit(): Boolean
    external fun nativeResize(width: Int, height: Int)
    external fun nativeSetRenderQuality(maxEdge: Int)
    external fun nativeSetPerfOptions(
        targetFps: Int,
        fxaa: Boolean,
        precompScale: Float,
        forceSdr: Boolean,
        cubemapInterval: Int,
        cubemapMaxFace: Int,
    )

    /**
     * Renders one frame and returns 8 floats:
     * [0] smoothedFps
     * [1] activeParticles
     * [2] drawCalls
     * [3] currentTimeSec
     * [4] durationSec
     * [5] isPlaying (1f / 0f)
     * [6] renderWidth
     * [7] renderHeight
     */
    external fun nativeRenderFrame(): FloatArray

    /** Returns empty string on success, or an error description. */
    external fun nativeLoadProjectBytes(bytes: ByteArray): String

    /** Returns empty string on success, or an error description. */
    external fun nativeLoadAudioFile(path: String): String

    /** Loads interleaved float PCM decoded by Android MediaCodec. Returns empty string on success. */
    external fun nativeLoadAudioPcm(
        pcm: FloatArray,
        sampleRate: Int,
        channels: Int,
        title: String,
    ): String

    external fun nativeSetPlaying(playing: Boolean)
    external fun nativeSeek(timeSec: Double)

    /** Returns JSON snapshot of compositions, layers, inline effects, and editable properties. */
    external fun nativeGetSceneJson(): String

    external fun nativeSetLayerVisible(compIdx: Int, elemIdx: Int, effectIdx: Int, visible: Boolean)
    external fun nativeSetPropertyFloat(compIdx: Int, elemIdx: Int, effectIdx: Int, key: String, value: Float)
    external fun nativeSetPropertyInt(compIdx: Int, elemIdx: Int, effectIdx: Int, key: String, value: Int)
    external fun nativeSetPropertyBool(compIdx: Int, elemIdx: Int, effectIdx: Int, key: String, value: Boolean)
    external fun nativeSetPropertyColor(compIdx: Int, elemIdx: Int, effectIdx: Int, key: String, argb: Int)

    external fun nativeOrbitCamera(deltaYawDeg: Float, deltaPitchDeg: Float)
    external fun nativeGetGpuInfo(): String
    external fun nativeShutdown()
}
