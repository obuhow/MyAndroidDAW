package com.daw.audio

enum class InputSource(val nativeValue: Int, val label: String) {
    MONO_IN_1(0, "Mono In 1 (XLR)"),
    MONO_IN_2(1, "Mono In 2 (Inst)"),
    STEREO_IN_1_2(2, "Stereo 1-2"),
}

object AudioEngineBridge {
    init {
        System.loadLibrary("daw_engine")
    }

    external fun nativeCreate(): Long
    external fun nativeDestroy(handle: Long)
    external fun nativeStartRecording(
        handle: Long,
        filePath: String,
        inputSource: Int,
        inputDeviceId: Int,
        captureProfile: Int,
        allowDuplicatedCapture: Boolean,
    ): Boolean
    external fun nativeStopRecording(handle: Long)
    external fun nativeStartPlayback(handle: Long, filePath: String): Boolean
    external fun nativeStopPlayback(handle: Long)
    external fun nativeGetRawInputPeakLeft(handle: Long): Float
    external fun nativeGetRawInputPeakRight(handle: Long): Float
    external fun nativeGetRoutedPeak(handle: Long): Float
    external fun nativeGetChannelDifference(handle: Long): Float
    external fun nativeGetDetectorSelfTest(): Float
    external fun nativeIsChannelDuplicationDetected(handle: Long): Boolean
    external fun nativeGetInputStreamDiagnostics(handle: Long): String
    external fun nativeGetRecordingError(handle: Long): String
    external fun nativeGetEstimatedLatencyMs(handle: Long): Double
    external fun nativeGetCaptureOverrunCount(handle: Long): Long
    external fun nativeGetPlaybackUnderrunCount(handle: Long): Long
    external fun nativeIsRecordingActive(handle: Long): Boolean
    external fun nativeIsPlaybackActive(handle: Long): Boolean
    external fun nativeSetManualLatencyOffsetMs(handle: Long, offsetMs: Float)
}
