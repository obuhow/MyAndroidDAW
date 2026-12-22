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
