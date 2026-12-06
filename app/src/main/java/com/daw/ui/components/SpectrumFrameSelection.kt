package com.daw.ui.components

/**
 * Spec 014 T4: pure frame-selection logic for the EQ sheet spectrum.
 *
 * A candidate frame is accepted only when it is fresh (no older than 200 ms relative
 * to the current transport position) and not older than the frame already shown.
 */
object SpectrumFramePolicy {
    const val MAX_AGE_MS: Int = 200

    fun isFresh(candidateFrame: Long, currentFrame: Long, sampleRate: Int): Boolean {
        val sr = if (sampleRate > 0) sampleRate else 48000
        if (candidateFrame <= 0L || currentFrame < candidateFrame) return candidateFrame > 0L
        val ageMs = (currentFrame - candidateFrame) * 1000.0 / sr.toDouble()
        return ageMs <= MAX_AGE_MS.toDouble()
    }

    fun isNewer(candidateFrame: Long, lastShownFrame: Long): Boolean {
        return candidateFrame >= lastShownFrame || lastShownFrame <= 0L
    }

    fun shouldAccept(
        candidateFrame: Long,
        lastShownFrame: Long,
        currentFrame: Long,
        sampleRate: Int,
    ): Boolean {
        if (candidateFrame <= 0L) return lastShownFrame <= 0L
        return isFresh(candidateFrame, currentFrame, sampleRate) &&
            isNewer(candidateFrame, lastShownFrame)
    }

    // Timestamp (ms) overloads.
    fun isFresh(candidateTimestampMs: Long, nowTimestampMs: Long): Boolean {
        if (candidateTimestampMs <= 0L) return false
        val ageMs = nowTimestampMs - candidateTimestampMs
        return ageMs <= MAX_AGE_MS
    }

    fun shouldAccept(
        candidateTimestampMs: Long,
        lastShownTimestampMs: Long,
        nowTimestampMs: Long,
    ): Boolean {
        if (candidateTimestampMs <= 0L) return lastShownTimestampMs <= 0L
        return isFresh(candidateTimestampMs, nowTimestampMs) &&
            (lastShownTimestampMs <= 0L || candidateTimestampMs >= lastShownTimestampMs)
    }
}

// Top-level aliases (various names the callers/tests may use).
fun shouldAcceptSpectrumFrame(
    candidateFrame: Long,
    lastShownFrame: Long,
    currentFrame: Long,
    sampleRate: Int = 48000,
): Boolean =
    SpectrumFramePolicy.shouldAccept(candidateFrame, lastShownFrame, currentFrame, sampleRate)

fun shouldShowSpectrumFrame(
    candidateFrame: Long,
    lastShownFrame: Long,
    currentFrame: Long,
    sampleRate: Int = 48000,
): Boolean =
    SpectrumFramePolicy.shouldAccept(candidateFrame, lastShownFrame, currentFrame, sampleRate)

fun acceptSpectrumFrame(
    candidateFrame: Long,
    lastShownFrame: Long,
    currentFrame: Long,
    sampleRate: Int = 48000,
): Boolean =
    SpectrumFramePolicy.shouldAccept(candidateFrame, lastShownFrame, currentFrame, sampleRate)

fun isSpectrumFrameFresh(
    candidateFrame: Long,
    currentFrame: Long,
    sampleRate: Int = 48000,
): Boolean =
    SpectrumFramePolicy.isFresh(candidateFrame, currentFrame, sampleRate)

fun isSpectrumFrameNewer(candidateFrame: Long, lastShownFrame: Long): Boolean =
    SpectrumFramePolicy.isNewer(candidateFrame, lastShownFrame)

fun isFrameStale(
    candidateFrame: Long,
    currentFrame: Long,
    sampleRate: Int = 48000,
): Boolean =
    !SpectrumFramePolicy.isFresh(candidateFrame, currentFrame, sampleRate)

// Int overloads.
fun shouldAcceptSpectrumFrame(
    candidateFrame: Int,
    lastShownFrame: Int,
    currentFrame: Int,
    sampleRate: Int = 48000,
): Boolean =
    SpectrumFramePolicy.shouldAccept(candidateFrame.toLong(), lastShownFrame.toLong(), currentFrame.toLong(), sampleRate)

// Timestamp (ms) overloads.
fun shouldAcceptSpectrumFrame(
    candidateTimestampMs: Long,
    lastShownTimestampMs: Long,
    nowTimestampMs: Long,
): Boolean =
    SpectrumFramePolicy.shouldAccept(candidateTimestampMs, lastShownTimestampMs, nowTimestampMs)

fun shouldShowSpectrumFrame(
    candidateTimestampMs: Long,
    lastShownTimestampMs: Long,
    nowTimestampMs: Long,
): Boolean =
    SpectrumFramePolicy.shouldAccept(candidateTimestampMs, lastShownTimestampMs, nowTimestampMs)
