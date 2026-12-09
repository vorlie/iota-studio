package dev.vorlie.iotastudio

import android.content.Context
import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import android.net.Uri
import java.nio.ByteOrder

data class DecodedAudioPcm(
    val interleavedStereo: FloatArray,
    val sampleRate: Int,
    val channels: Int,
)

/**
 * Decodes any Android-supported audio container/codec (AAC, M4A, Opus, OGG, MP3, FLAC, WAV,
 * or audio track from MP4/MKV) into normalized interleaved stereo float PCM [-1, 1]
 * using the platform MediaExtractor + MediaCodec APIs.
 */
object AndroidAudioDecoder {
    private const val MAX_DURATION_SEC = 720 // 12 minutes safety cap (~250 MB stereo float max)

    fun decodeUri(context: Context, uri: Uri): DecodedAudioPcm {
        val extractor = MediaExtractor()
        var codec: MediaCodec? = null
        try {
            extractor.setDataSource(context, uri, null)

            var audioTrackIndex = -1
            var inputFormat: MediaFormat? = null
            for (i in 0 until extractor.trackCount) {
                val fmt = extractor.getTrackFormat(i)
                val mime = fmt.getString(MediaFormat.KEY_MIME) ?: continue
                if (mime.startsWith("audio/")) {
                    audioTrackIndex = i
                    inputFormat = fmt
                    break
                }
            }
            require(audioTrackIndex >= 0 && inputFormat != null) {
                "No audio track found in selected file"
            }

            extractor.selectTrack(audioTrackIndex)
            val mime = inputFormat.getString(MediaFormat.KEY_MIME)!!
            var sampleRate = inputFormat.getInteger(MediaFormat.KEY_SAMPLE_RATE)
            var channels = inputFormat.getInteger(MediaFormat.KEY_CHANNEL_COUNT).coerceAtLeast(1)

            val maxFrames = sampleRate.toLong() * MAX_DURATION_SEC
            val chunks = ArrayList<FloatArray>(128)
            var totalStereoSamples = 0

            codec = MediaCodec.createDecoderByType(mime)
            codec.configure(inputFormat, null, null, 0)
            codec.start()

            val bufferInfo = MediaCodec.BufferInfo()
            var inputDone = false
            var outputDone = false

            while (!outputDone) {
                if (!inputDone) {
                    val inIdx = codec.dequeueInputBuffer(10_000L)
                    if (inIdx >= 0) {
                        val inBuf = codec.getInputBuffer(inIdx)!!
                        val sampleSize = extractor.readSampleData(inBuf, 0)
                        if (sampleSize < 0) {
                            codec.queueInputBuffer(inIdx, 0, 0, 0L, MediaCodec.BUFFER_FLAG_END_OF_STREAM)
                            inputDone = true
                        } else {
                            val pts = extractor.sampleTime.coerceAtLeast(0L)
                            codec.queueInputBuffer(inIdx, 0, sampleSize, pts, 0)
                            extractor.advance()
                        }
                    }
                }

                val outIdx = codec.dequeueOutputBuffer(bufferInfo, 10_000L)
                when {
                    outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                        val outFmt = codec.outputFormat
                        if (outFmt.containsKey(MediaFormat.KEY_SAMPLE_RATE)) {
                            sampleRate = outFmt.getInteger(MediaFormat.KEY_SAMPLE_RATE)
                        }
                        if (outFmt.containsKey(MediaFormat.KEY_CHANNEL_COUNT)) {
                            channels = outFmt.getInteger(MediaFormat.KEY_CHANNEL_COUNT).coerceAtLeast(1)
                        }
                    }
                    outIdx >= 0 -> {
                        val outBuf = codec.getOutputBuffer(outIdx)
                        if (outBuf != null && bufferInfo.size > 0) {
                            outBuf.position(bufferInfo.offset)
                            outBuf.limit(bufferInfo.offset + bufferInfo.size)
                            val shortBuf = outBuf.slice().order(ByteOrder.LITTLE_ENDIAN).asShortBuffer()
                            val sampleCount = shortBuf.remaining()
                            val frameCount = sampleCount / channels
                            if (frameCount > 0) {
                                val stereo = FloatArray(frameCount * 2)
                                val invScale = 1.0f / 32768.0f
                                if (channels == 1) {
                                    for (f in 0 until frameCount) {
                                        val s = shortBuf.get(f) * invScale
                                        stereo[f * 2] = s
                                        stereo[f * 2 + 1] = s
                                    }
                                } else {
                                    for (f in 0 until frameCount) {
                                        val base = f * channels
                                        stereo[f * 2] = shortBuf.get(base) * invScale
                                        stereo[f * 2 + 1] = shortBuf.get(base + 1) * invScale
                                    }
                                }
                                chunks.add(stereo)
                                totalStereoSamples += stereo.size
                            }
                        }
                        codec.releaseOutputBuffer(outIdx, false)
                        if ((bufferInfo.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0 ||
                            (totalStereoSamples / 2L) >= maxFrames
                        ) {
                            outputDone = true
                        }
                    }
                }
            }

            require(totalStereoSamples > 0) { "Decoded audio stream was empty" }
            val merged = FloatArray(totalStereoSamples)
            var offset = 0
            for (chunk in chunks) {
                chunk.copyInto(merged, destinationOffset = offset)
                offset += chunk.size
            }
            return DecodedAudioPcm(
                interleavedStereo = merged,
                sampleRate = sampleRate,
                channels = 2,
            )
        } finally {
            try {
                codec?.stop()
                codec?.release()
            } catch (_: Exception) {
            }
            try {
                extractor.release()
            } catch (_: Exception) {
            }
        }
    }
}
