package com.daw.ui.studio

/** Measured Spec 017 register statistics, separate from portable profile bands. */
@ConsistentCopyVisibility
data class M5RegisterStatistics private constructor(
    val medians: List<Double>,
    val scales: List<Double>,
) {
    companion object {
        private const val FEATURES = 4
        internal const val PACKED_SIZE = 2 * FEATURES

        internal fun decode(values: DoubleArray): M5RegisterStatistics? {
            if (values.size != PACKED_SIZE || values.any { !it.isFinite() }) return null
            val scales = values.takeLast(FEATURES)
            if (scales.any { it <= 0.0 }) return null
            return M5RegisterStatistics(values.take(FEATURES), scales)
        }
    }
}

data class M5RegisterEligibility internal constructor(val frames: Long, val spanSamples: Long) {
    internal companion object {
        fun decode(frames: Long, spanSamples: Long): M5RegisterEligibility? =
            if (frames >= 100 && spanSamples >= PROJECT_SAMPLE_RATE) M5RegisterEligibility(frames, spanSamples)
            else null
    }
}

internal data class M5VoiceRegisterMeasurement(
    val pcmFingerprint: Long,
    val statistics: M5RegisterStatistics,
    val eligibility: M5RegisterEligibility,
) {
    companion object {
        fun decode(values: LongArray): M5VoiceRegisterMeasurement? {
            val features = M5RegisterStatistics.PACKED_SIZE
            if (values.size != 3 + features) return null
            val statistics = M5RegisterStatistics.decode(DoubleArray(features) {
                Double.fromBits(values[it + 1])
            }) ?: return null
            val eligibility = M5RegisterEligibility.decode(values[1 + features], values[2 + features]) ?: return null
            return M5VoiceRegisterMeasurement(values[0], statistics, eligibility)
        }
    }
}
