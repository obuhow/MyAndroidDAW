package com.daw.ui.studio

import java.io.File
import java.io.RandomAccessFile

/**
 * Peak envelope of a recorded take, calculated from the WAV file outside the audio thread.
 *
 * The canvas never reads PCM: the envelope is prepared on a background dispatcher and the
 * UI only receives the resulting bins (`0f..1f`). Supported containers are the ones the
 * recorder writes: 24-bit PCM and 32-bit IEEE float, mono or interleaved stereo.
 */
object WaveformPeaks {
    /** Number of bins of the prepared envelope. */
    const val DefaultBinCount = 256

    /** Source frames read per disk block. */
    private const val FramesPerBlock = 4096

    /**
     * Upper bound of the scanned frames. Longer takes are decimated with a stride so the
     * calculation stays bounded; normal takes are scanned frame by frame.
     */
    private const val MaxScannedFrames = 8_000_000L

    private const val Pcm24Scale = 8_388_608.0f

    /**
     * Calculates the peak envelope of [file].
     *
     * Returns an empty list when the file is missing, truncated or uses an unsupported
     * sample format.
     */
    fun compute(file: File, binCount: Int = DefaultBinCount): List<Float> {
        if (!file.isFile || file.length() <= 44L) return emptyList()
        val bins = binCount.coerceIn(1, 1024)
        return runCatching { computeInternal(file, bins) }.getOrDefault(emptyList())
    }

    private fun computeInternal(file: File, bins: Int): List<Float> {
        RandomAccessFile(file, "r").use { input ->
            val header = readHeader(input) ?: return emptyList()
            val totalFrames = header.dataBytes / header.blockAlign
            if (totalFrames <= 0L) return emptyList()

            val peakByBin = FloatArray(bins)
            val effectiveBins = minOf(bins.toLong(), totalFrames).toInt()
            val stride = if (totalFrames > MaxScannedFrames) {
                (totalFrames + MaxScannedFrames - 1) / MaxScannedFrames
            } else {
                1L
            }
            val bytesPerFrame = header.blockAlign
            val buffer = ByteArray(FramesPerBlock * bytesPerFrame)

            var frameIndex = 0L
            while (frameIndex < totalFrames) {
                val framesInBlock = minOf(FramesPerBlock.toLong(), totalFrames - frameIndex).toInt()
                val bytesToRead = framesInBlock * bytesPerFrame
                input.seek(header.dataOffset + frameIndex * bytesPerFrame)
                input.readFully(buffer, 0, bytesToRead)

                var offset = 0
                var sourceFrame = frameIndex
                while (offset < bytesToRead) {
                    if (sourceFrame % stride == 0L) {
                        val bin = ((sourceFrame * effectiveBins) / totalFrames).toInt()
                            .coerceIn(0, effectiveBins - 1)
                        for (channel in 0 until header.channels) {
                            val sampleOffset = offset + channel * header.bytesPerSample
                            val amplitude = kotlin.math.abs(
                                decodeSample(header, buffer, sampleOffset),
                            )
                            if (amplitude > peakByBin[bin]) {
                                peakByBin[bin] = amplitude.coerceIn(0f, 1f)
                            }
                        }
                    }
                    offset += bytesPerFrame
                    sourceFrame++
                }
                frameIndex += framesInBlock
            }
            return peakByBin.toList()
        }
    }

    private fun decodeSample(header: WavHeader, bytes: ByteArray, offset: Int): Float {
        return if (header.floatSamples) {
            decodeFloat32(bytes, offset)
        } else {
            decodePcm24(bytes, offset)
        }
    }

    private fun decodePcm24(bytes: ByteArray, offset: Int): Float {
        var value = bytes[offset].toInt() and 0xFF
        value = value or ((bytes[offset + 1].toInt() and 0xFF) shl 8)
        value = value or ((bytes[offset + 2].toInt() and 0xFF) shl 16)
        if (value and 0x0080_0000 != 0) {
            value -= 0x0100_0000
        }
        return value / Pcm24Scale
    }

    private fun decodeFloat32(bytes: ByteArray, offset: Int): Float {
        val bits = (bytes[offset].toInt() and 0xFF) or
            ((bytes[offset + 1].toInt() and 0xFF) shl 8) or
            ((bytes[offset + 2].toInt() and 0xFF) shl 16) or
            ((bytes[offset + 3].toInt() and 0xFF) shl 24)
        return java.lang.Float.intBitsToFloat(bits)
    }

    private fun readHeader(input: RandomAccessFile): WavHeader? {
        if (input.length() < 12L) return null
        val riff = ByteArray(12)
        input.readFully(riff)
        if (String(riff, 0, 4, Charsets.US_ASCII) != "RIFF" ||
            String(riff, 8, 4, Charsets.US_ASCII) != "WAVE"
        ) {
            return null
        }

        var audioFormat = 0
        var channels = 0
        var bitsPerSample = 0
        var blockAlign = 0
        var dataOffset = -1L
        var dataBytes = 0L

        var chunkPosition = 12L
        val fileLength = input.length()
        val chunkHeader = ByteArray(8)
        while (chunkPosition + 8 <= fileLength) {
            input.seek(chunkPosition)
            input.readFully(chunkHeader)
            val chunkId = String(chunkHeader, 0, 4, Charsets.US_ASCII)
            val chunkSize = readLittleEndianUInt(chunkHeader, 4).toLong()
            val payloadOffset = chunkPosition + 8

            if (chunkId == "fmt " && chunkSize >= 16L) {
                val formatChunk = ByteArray(16)
                input.seek(payloadOffset)
                input.readFully(formatChunk)
                audioFormat = readLittleEndianUShort(formatChunk, 0)
                channels = readLittleEndianUShort(formatChunk, 2)
                blockAlign = readLittleEndianUShort(formatChunk, 12)
                bitsPerSample = readLittleEndianUShort(formatChunk, 14)
            } else if (chunkId == "data" && dataOffset < 0L) {
                dataOffset = payloadOffset
                dataBytes = chunkSize
            }

            chunkPosition = payloadOffset + chunkSize + (chunkSize and 1L)
        }

        if (dataOffset < 0L || channels <= 0 || blockAlign <= 0) return null
        val floatSamples = audioFormat == 3 && bitsPerSample == 32
        val pcmSamples = audioFormat == 1 && bitsPerSample == 24
        if (!floatSamples && !pcmSamples) return null
        val bytesPerSample = if (floatSamples) 4 else 3
        if (blockAlign != channels * bytesPerSample) return null

        return WavHeader(
            channels = channels,
            blockAlign = blockAlign,
            bytesPerSample = bytesPerSample,
            floatSamples = floatSamples,
            dataOffset = dataOffset,
            dataBytes = minOf(dataBytes, fileLength - dataOffset),
        )
    }

    private fun readLittleEndianUInt(bytes: ByteArray, offset: Int): Long {
        var value = bytes[offset].toLong() and 0xFFL
        value = value or ((bytes[offset + 1].toLong() and 0xFFL) shl 8)
        value = value or ((bytes[offset + 2].toLong() and 0xFFL) shl 16)
        value = value or ((bytes[offset + 3].toLong() and 0xFFL) shl 24)
        return value
    }

    private fun readLittleEndianUShort(bytes: ByteArray, offset: Int): Int {
        return (bytes[offset].toInt() and 0xFF) or ((bytes[offset + 1].toInt() and 0xFF) shl 8)
    }

    private data class WavHeader(
        val channels: Int,
        val blockAlign: Int,
        val bytesPerSample: Int,
        val floatSamples: Boolean,
        val dataOffset: Long,
        val dataBytes: Long,
    )
}
