package dev.vorlie.iotastudio

object IotaNative {
    init {
        System.loadLibrary("iota_android")
    }

    external fun nativeInit(): Boolean
    external fun nativeResize(width: Int, height: Int)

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

    external fun nativeSetPlaying(playing: Boolean)
    external fun nativeSeek(timeSec: Double)
    external fun nativeGetGpuInfo(): String
    external fun nativeShutdown()
}
