package com.daw.audio

enum class InputSource(val nativeValue: Int, val label: String) {
    MONO_IN_1(0, "Mono In 1 (XLR)"),
    MONO_IN_2(1, "Mono In 2 (Inst)"),
    STEREO_IN_1_2(2, "Stereo 1-2"),
}

/**
 * Oboe capture profiles of the M1 diagnostics harness.
 *
 * Profiles P4-P7 select the Android input source (`oboe::InputPreset`) and are the
 * documented presets of ADR-004; P6 (`VoiceRecognition`) is the default for HyperOS.
 */
enum class CaptureProfile(val nativeValue: Int, val label: String, val shortLabel: String) {
    NATIVE_PCM(0, "P0 · Native PCM", "P0"),
    NATIVE_PCM_FAST(1, "P1 · Native PCM+Fast", "P1"),
    OPENSL_ES(2, "P2 · OpenSL ES", "P2"),
    LEGACY(3, "P3 · Legacy A/B", "P3"),
    UNPROCESSED(4, "P4 · Unprocessed", "P4"),
    CAMCORDER(5, "P5 · Camcorder", "P5"),
    VOICE_RECOGNITION(6, "P6 · VoiceRecognition", "P6"),
    VOICE_PERFORMANCE(7, "P7 · VoicePerformance", "P7"),
    ;

    companion object {
        /** Input presets P4-P7 (ADR-004). */
        val inputPresets: List<CaptureProfile> = listOf(
            UNPROCESSED,
            CAMCORDER,
            VOICE_RECOGNITION,
            VOICE_PERFORMANCE,
        )

        /** Legacy A/B profiles of the M1 harness. */
        val advancedProfiles: List<CaptureProfile> = listOf(
            NATIVE_PCM,
            NATIVE_PCM_FAST,
            OPENSL_ES,
            LEGACY,
        )

        /** ADR-004: P6 VoiceRecognition is the default preset. */
        val default: CaptureProfile = VOICE_RECOGNITION
    }
}

object AudioEngineBridge {
    init {
        System.loadLibrary("daw_engine")
    }

    external fun nativeCreate(): Long
    external fun nativeDestroy(handle: Long)
    external fun nativeBeginM5ResourceUpdate(handle: Long, preserveBackings: Boolean): Boolean
    external fun nativeFinishM5ResourceUpdate(handle: Long, coherent: Boolean, replacedProject: Boolean)
    external fun nativePublishM5ProjectContext(handle: Long, projectId: String, sessionGeneration: Long): Boolean
    external fun nativeM5ConfigurationRevisions(handle: Long): LongArray?
    external fun nativeMeasureM5VoiceRegister(
        handle: Long,
        projectId: String,
        generation: Long,
        epoch: Long,
        sourceRevision: Long,
        settingsRevision: Long,
        trackIndex: Int,
        clipId: Long,
        profile: Int,
    ): LongArray?

    external fun nativeSetM5Configuration(
        handle: Long,
        projectId: String,
        generation: Long,
        epoch: Long,
        sourceRevision: Long,
        settingsRevision: Long,
        wireVersion: Int,
        algorithmVersion: Int,
        cacheVersion: Int,
        enabled: Boolean,
        keysTailEnabled: Boolean,
        keysTailFollow: Float,
        keysTailMaxShift: Float,
        keysTailHoldMs: Int,
        keysTailLevelDb: Float,
        glueEnabled: Boolean,
        glueDrive: Float,
        glueBias: Float,
        glueMix: Float,
        glueOversample: Boolean,
        breathEnabled: Boolean,
        breathMaxDuck: Float,
        breathBellows: Boolean,
        tremoloDepth: Float,
        tremoloDivision: Int,
        tremoloPhase: Int,
        microDetuneMs: Float,
        ghostEnabled: Boolean,
        ghostLevel: Float,
        ghostLpf: Float,
        ghostSustain: Int,
        ghostJi: Boolean,
        ghostSixths: Boolean,
        ghostIntervalMask: Int,
        tunerFollow: Float,
        tunerFusion: Float,
        tunerMaxShift: Float,
        tunerSlew: Float,
        tunerJi: Boolean,
        tunerNoteEvent: Boolean,
        keysRolesEnabled: Boolean,
        bassProtection01: Float,
        riffMaxCutDb: Float,
        riffDuckDb: Float,
        dynamic: FloatArray?,
        unmask: FloatArray?,
        reverb: FloatArray?,
        dynamicEnabled: Boolean,
        unmaskEnabled: Boolean,
        unmaskMode: Int,
        reverbEnabled: Boolean,
        bypass: Int,
        intensity: Float,
        validateOnly: Boolean,
        acknowledgement: LongArray,
        trackMask: Int,
        preparedLanes: LongArray?,
        nextProjectId: String?,
        nextGeneration: Long,
        trackMix: FloatArray?,
        masterMix: DoubleArray?,
        voiceProfileMask: Int,
        voiceProfileActive: Int,
        voiceProfileMode: Int,
        chestVocal: FloatArray,
        chestKeys: FloatArray,
        falsettoVocal: FloatArray,
        falsettoKeys: FloatArray,
        voiceSections: LongArray,
        voiceCalibration: LongArray?,
        mirrorEnabled: Boolean,
        mirrorDeepLowMaxDb: Float,
        mirrorAirMaxDb: Float,
        mirrorLowerMidMaxCutDb: Float,
        mirrorArticulationMaxDb: Float,
        mirrorSmoothingMs: Float,
        resonatorEnabled: Boolean,
        resonatorMaxVoices: Int,
        resonatorQ: Float,
        resonatorWetGainDb: Float,
    ): Int
    external fun nativeSubmitM5Preparation(
        handle: Long,
        sessionGeneration: Long,
        sourceRevision: Long,
        settingsRevision: Long,
        requiredStreams: Int,
        cacheRoot: String,
    ): Int
    external fun nativeCancelM5Preparation(handle: Long)
    external fun nativeAdvanceM5Preparation(handle: Long): LongArray?
    external fun nativeStartRecording(
        handle: Long,
        filePath: String,
        inputSource: Int,
        inputDeviceId: Int,
        captureProfile: Int,
        allowDuplicatedCapture: Boolean,
        trackIndex: Int,
        startFrame: Long,
    ): Boolean
    external fun nativeStopRecording(handle: Long)
    external fun nativeStartPlayback(handle: Long, filePath: String): Boolean
    external fun nativeStopPlayback(handle: Long)

    // Spec 004: studio transport (metronome + playhead work without a recorded take).
    external fun nativeStartTransport(handle: Long): Boolean
    external fun nativeStopTransport(handle: Long)
    external fun nativeRewindTransport(handle: Long)

    /**
     * Spec 006: lock-free transport seek. The playhead jumps to [frame] (clamped to
     * `>= 0`) even while the transport is running; the audio callback and the
     * metronome continue from the new position on the next block.
     */
    external fun nativeSetPlayheadFrames(handle: Long, frame: Long)

    /**
     * Converts a 1-based `Bar.Beat.Tick` position into transport frames through the
     * engine's own `dsp::TempoGrid`, so the manual input matches the tempo grid of
     * the timeline exactly (same rounding as `core-dsp`).
     */
    external fun nativeBarBeatTickToFrame(handle: Long, bar: Int, beat: Int, tick: Int): Long
    external fun nativeSetMetronomeEnabled(handle: Long, enabled: Boolean)
    external fun nativeIsMetronomeEnabled(handle: Long): Boolean
    external fun nativeSetBpm(handle: Long, bpm: Double)
    external fun nativeGetBpm(handle: Long): Double
    external fun nativeSetTimeSignature(handle: Long, numerator: Int, denominator: Int)
    external fun nativeSetMetronomeGain(handle: Long, gain: Float)
    external fun nativeSetMasterGain(handle: Long, gain: Float)
    external fun nativeSetMasterGainDb(handle: Long, gainDb: Float)
    external fun nativeGetPlayheadFrames(handle: Long): Long
    external fun nativeGetBarBeatTick(handle: Long): IntArray
    external fun nativeGetMasterPeaks(handle: Long): FloatArray
    external fun nativeIsTransportActive(handle: Long): Boolean
    external fun nativeHasOutputStreamError(handle: Long): Boolean
    external fun nativeGetRecordedFrames(handle: Long): Long

    // Spec 005/006: multitrack clips, realtime mix and offline export.
    // A track holds up to 16 clips. The WAV files are decoded on the control thread, the
    // realtime callback only reads the published PCM.
    external fun nativeClearTrackClips(handle: Long, trackIndex: Int)
    external fun nativeRetireTrack(handle: Long, trackIndex: Int)

    external fun nativeReadWavSampleRate(path: String): Int

    /** Returns false when the WAV cannot be loaded at the project rate. */
    external fun nativeAddTrackClip(
        handle: Long,
        trackIndex: Int,
        clipId: Long,
        filePath: String,
        startFrame: Long,
        trimStartFrames: Long,
        lengthFrames: Long,
    ): Boolean

    /** Live Move / Trim of an existing clip (no file I/O). */
    external fun nativeUpdateTrackClip(
        handle: Long,
        trackIndex: Int,
        clipId: Long,
        startFrame: Long,
        trimStartFrames: Long,
        lengthFrames: Long,
    ): Boolean

    external fun nativeRemoveTrackClip(handle: Long, trackIndex: Int, clipId: Long): Boolean

    external fun nativeSetTrackMixParams(
        handle: Long,
        trackIndex: Int,
        gain: Float,
        pan: Float,
        muted: Boolean,
        solo: Boolean,
    )

    external fun nativeGetTrackPeaks(handle: Long, count: Int): FloatArray?

    // Spec 008: real-time channel EQ and master limiter (lock-free atomics in the engine).
    external fun nativeSetTrackEqParams(
        handle: Long,
        trackIndex: Int,
        enabled: Boolean,
        hpfEnabled: Boolean,
        hpfFreqHz: Float,
        lowGainDb: Float,
        midGainDb: Float,
        midFreqHz: Float,
        highGainDb: Float,
    )

    external fun nativeSetMasterLimiterParams(handle: Long, enabled: Boolean, ceilingDb: Float, releaseMs: Float)

    /** Maximum limiter gain reduction of the last block in dB (`<= 0f`, `0f` when off). */
    external fun nativeGetMasterGainReductionDb(handle: Long): Float

    /** Spec 009: per-track post-fader reverb send, `0f..1f`. */
    external fun nativeSetTrackReverbSend(handle: Long, trackIndex: Int, send: Float)

    /** Spec 009: master reverb return parameters. */
    external fun nativeSetMasterReverbParams(
        handle: Long,
        enabled: Boolean,
        roomSize: Float,
        damping: Float,
        width: Float,
        returnGain: Float,
    )

    /** Spec 014: role of a track in the mix (0=Vocal..6=Other). */
    external fun nativeSetTrackRole(handle: Long, trackIndex: Int, role: Int): Boolean

    /** Authored M5 routing for a Keys track (0=Riff, 1=Bass). */
    external fun nativeSetTrackM5KeysRole(handle: Long, trackIndex: Int, role: Int): Boolean

    /** Spec 014: published unmasking attenuation for the UI (dB, <= 0). */
    external fun nativeGetUnmaskReductionDb(handle: Long): Float

    /** Spec 014: published per-band dynamic EQ reductions (dB, <= 0). */
    /** Flat [L bands..., R bands...] actual applied gain reduction (dB). */
    external fun nativeGetStyleDynamicReductions(handle: Long): FloatArray?

    /** Spec 014: published per-band unmasking reductions (dB, <= 0). */
    external fun nativeGetStyleUnmaskReductions(handle: Long): FloatArray?

    /** Keys-bus unmasking: flat [L bands..., R bands...] shared applied gains (dB). */
    external fun nativeGetStyleUnmaskChannelReductions(handle: Long): FloatArray?

    /** Current DSP-slot owner generation; pass unchanged to the track-aware getter. */
    external fun nativeGetTrackTelemetryGeneration(handle: Long, trackIndex: Int): Long

    /** Flat [L bands..., R bands...] dynamic EQ reductions for exactly this slot owner. */
    external fun nativeGetTrackStyleDynamicReductions(
        handle: Long,
        trackIndex: Int,
        trackId: Long,
    ): FloatArray?

    /** Spec 014: read captured spectrum samples (stereo interleaved) from the SPSC tap. */
    external fun nativeReadSpectrumSamples(handle: Long, buffer: FloatArray): Int

    /** Spec 014: compute LTAS spectrum (dB) from captured samples (stereo interleaved). */
    external fun nativeComputeSpectrum(
        handle: Long,
        samples: FloatArray,
        sampleRate: Int,
    ): FloatArray?

    /**
     * One frame for this slot and generation: fixed-capacity L bands then
     * fixed-capacity R bands, each as a [detector dBFS, applied gain dB] pair.
     * NaN detector means no measurement.
     * Returns null when no current frame exists (including after Stop or owner change).
     */
    external fun nativeGetTrackStyleDynamicTelemetry(
        handle: Long,
        trackIndex: Int,
        trackId: Long,
    ): FloatArray?

    /**
     * One frame for the shared Keys bus: [Vocal key detector dBFS, applied gain dB]
     * per band. NaN detector means no measurement (including StaticCarve).
     * Returns null when no current frame exists.
     */
    external fun nativeGetKeysStyleUnmaskTelemetry(handle: Long): FloatArray?

    /** Spec 014 diagnostics: published blocks, computed spectra, reduction updates. */
    external fun nativeGetAnalysisCounters(handle: Long): LongArray?

    /** Spec 014 T4: selected track index for spectrum tap (-1 disables analysis). */
    external fun nativeSetSpectrumTrackIndex(handle: Long, trackIndex: Int)

    external fun nativeSetAnalysisTrackIndex(handle: Long, trackIndex: Int)

    /** Spec 014 T4: engine frame stamp of the latest spectrum block. */
    external fun nativeGetSpectrumFrameStamp(handle: Long): Long

    external fun nativeGetSpectrumFrameNumber(handle: Long): Long

    /** Spec 014 T4: number of spectrum blocks dropped due to queue overflow. */
    external fun nativeGetSpectrumDropCount(handle: Long): Long

    external fun nativeResetSpectrumBuffer(handle: Long)

    /**
     * Exact analytic magnitude response of a [com.daw.ui.studio.ChannelEqUi] configuration
     * in dB, computed by the real `dsp::ChannelEq::magnitudeDbAt` (the RBJ biquad math is
     * never duplicated in Kotlin). Called on the UI/background thread only.
     */
    external fun nativeSampleChannelEqCurve(
        sampleRate: Double,
        enabled: Boolean,
        hpfEnabled: Boolean,
        hpfFreqHz: Float,
        lowGainDb: Float,
        midGainDb: Float,
        midFreqHz: Float,
        highGainDb: Float,
        freqsHz: DoubleArray,
    ): FloatArray?

    external fun nativeImportWav(
        srcPath: String,
        dstPath: String,
        targetSampleRate: Int,
    ): IntArray?

    external fun nativePrepareClip(path: String): Long
    external fun nativePreparedClipMatchesVoicePcm(
        token: Long,
        trimStartFrames: Long,
        lengthFrames: Long,
        pcmFingerprint: Long,
    ): Boolean
    external fun nativeReleasePreparedClip(token: Long)
    external fun nativeAddPreparedClip(
        handle: Long, token: Long, trackIndex: Int, clipId: Long, startFrame: Long, lengthFrames: Long,
    ): Boolean

    external fun nativeCaptureExportStyle(handle: Long): Long
    external fun nativeReleaseExportStyle(token: Long)
    /** 0: M5 disabled; -1: no Ready bundle; -2: snapshot could not be retained. */
    external fun nativeCaptureM5ExportSnapshot(handle: Long): Long
    external fun nativeReleaseM5ExportSnapshot(token: Long)
    external fun nativeStartExportMixToWav(
        styleToken: Long,
        m5SnapshotToken: Long,
        m4FallbackReason: Int,
        wavPaths: Array<String>,
        startFrames: LongArray,
        trimStartFrames: LongArray,
        lengthFrames: LongArray,
        gains: FloatArray,
        pans: FloatArray,
        muted: BooleanArray,
        solo: BooleanArray,
        masterGain: Float,
        outputWavPath: String,
        formatId: Int,
        eqEnabled: BooleanArray?,
        eqHpfEnabled: BooleanArray?,
        eqHpfFreqHz: FloatArray?,
        eqLowGainDb: FloatArray?,
        eqMidGainDb: FloatArray?,
        eqMidFreqHz: FloatArray?,
        eqHighGainDb: FloatArray?,
        limiterEnabled: Boolean,
        limiterCeilingDb: Float,
        limiterReleaseMs: Float,
        reverbSends: FloatArray?,
        trackRoles: IntArray,
        trackM5KeysRoles: IntArray,
        trackIndices: IntArray,
        exportStartFrame: Long,
        exportEndFrame: Long,
        autoRange: Boolean,
    ): String?
    external fun nativePollExport(token: Long): String?
    external fun nativeReleaseExport(token: Long)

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
    external fun nativeGetOutputXRunCount(handle: Long): Int
    external fun nativeIsRecordingActive(handle: Long): Boolean
    external fun nativeIsPlaybackActive(handle: Long): Boolean
    external fun nativeSetManualLatencyOffsetMs(handle: Long, offsetMs: Float)
    external fun nativeSetAutoLatencyEnabled(handle: Long, enabled: Boolean)
    external fun nativeIsAutoLatencyEnabled(handle: Long): Boolean
    external fun nativeGetAutoLatencyOffsetFrames(handle: Long): Long
    external fun nativeIsAutoLatencyAvailable(handle: Long): Boolean
    external fun nativeGetTotalLatencyOffsetFrames(handle: Long): Long
    external fun nativeGetRecordingClipStartFrame(handle: Long): Long
    external fun nativeInvalidateAlignment(handle: Long)
    external fun nativeGetCalibrationRoute(handle: Long): IntArray?

    external fun nativePlayReferenceTone(handle: Long, freqHz: Float, durationMs: Int)

    /** Offline vocal pitch analysis. See native side for packed layout. */
    external fun nativeAnalyzeClipPitch(
        wavPath: String,
        trimStartFrames: Long,
        lengthFrames: Long,
        algo: Int,
    ): FloatArray

    /**
     * Spec 014: offline vocal analysis (formants + problem zones + suggested bands).
     * Returns a JSON document, or null when the clip cannot be analysed.
     */
    external fun nativeAnalyzeVoice(
        wavPath: String,
        trimStartFrames: Long,
        lengthFrames: Long,
    ): String?
}
