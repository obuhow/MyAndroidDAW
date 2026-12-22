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

internal data class M5VoiceRegisterMeasurement(val pcmFingerprint: Long, val statistics: M5RegisterStatistics) {
    companion object {
        fun decode(values: LongArray): M5VoiceRegisterMeasurement? {
            if (values.size != 1 + M5RegisterStatistics.PACKED_SIZE) return null
            val statistics = M5RegisterStatistics.decode(DoubleArray(values.size - 1) {
                Double.fromBits(values[it + 1])
            }) ?: return null
            return M5VoiceRegisterMeasurement(values[0], statistics)
        }
    }
}
