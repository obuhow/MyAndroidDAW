package com.daw.ui.studio

/** Measured Spec 017 register statistics, separate from portable profile bands. */
internal class M5RegisterStatistics private constructor(
    val medians: List<Double>,
    val scales: List<Double>,
) {
    companion object {
        private const val FEATURES = 4

        fun decode(values: DoubleArray): M5RegisterStatistics? {
            if (values.size != 2 * FEATURES || values.any { !it.isFinite() }) return null
            val scales = values.takeLast(FEATURES)
            if (scales.any { it <= 0.0 }) return null
            return M5RegisterStatistics(values.take(FEATURES), scales)
        }
    }
}
