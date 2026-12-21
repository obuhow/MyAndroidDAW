package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Test

class TrackNativeStateRestoreTest {
    private data class Commands(
        var gain: Float = 0f,
        var pan: Float = 0f,
        var muted: Boolean = false,
        var solo: Boolean = false,
        var eq: ChannelEqUi = ChannelEqUi(),
        var send: Float = 0f,
        var role: Int = TrackRole.OTHER.nativeValue,
        var m5KeysRole: Int = M5KeysRole.RIFF.nativeValue,
    )

    private fun apply(track: TrackUi, commands: Commands) {
        applyTrackNativeState(
            track,
            engineIndex = 0,
            setMix = { index, gain, pan, muted, solo ->
                assertEquals(0, index)
                commands.gain = gain
                commands.pan = pan
                commands.muted = muted
                commands.solo = solo
            },
            setEq = { index, eq ->
                assertEquals(0, index)
                commands.eq = eq
            },
            setReverbSend = { index, send ->
                assertEquals(0, index)
                commands.send = send
            },
            setRole = { index, role ->
                assertEquals(0, index)
                commands.role = role
                true
            },
            setM5KeysRole = { index, role ->
                assertEquals(0, index)
                commands.m5KeysRole = role
                true
            },
        )
    }

    @Test
    fun projectOwnerReplacementAndUndoRedoEmitFullNativeStripState() {
        val history = UndoRedoManager<TrackUi>()
        val defaults = TrackUi(id = 1, name = "default")
        val vocal = defaults.copy(
            gainDb = -6f,
            pan = -0.25f,
            muted = true,
            solo = true,
            eq = ChannelEqUi(
                enabled = true,
                hpfEnabled = true,
                hpfFreqHz = 120f,
                lowGainDb = 3f,
                midGainDb = -2f,
                midFreqHz = 850f,
                highGainDb = 1f,
            ),
            reverbSend = 0.7f,
            role = TrackRole.VOCAL,
        )
        val keys = vocal.copy(
            gainDb = -3f,
            pan = 0.5f,
            eq = ChannelEqUi(enabled = true, lowGainDb = -4f, highGainDb = 5f),
            reverbSend = 0.2f,
            role = TrackRole.KEYS,
            m5KeysRole = M5KeysRole.BASS,
        )
        val commands = Commands()

        apply(vocal, commands)
        assertEquals(dbToLinearGain(-6f), commands.gain, 0.0001f)
        assertEquals(vocal.eq, commands.eq)
        assertEquals(TrackRole.VOCAL.nativeValue, commands.role)

        history.push(vocal)
        apply(keys, commands) // Project B reuses A's native DSP slot.
        assertEquals(keys.eq, commands.eq)
        assertEquals(TrackRole.KEYS.nativeValue, commands.role)
        assertEquals(M5KeysRole.BASS.nativeValue, commands.m5KeysRole)
        assertEquals(keys.reverbSend, commands.send)

        history.undo(keys, { apply(it, commands); true })
        assertEquals(vocal.eq, commands.eq)
        assertEquals(TrackRole.VOCAL.nativeValue, commands.role)
        history.redo(vocal, { apply(it, commands); true })
        assertEquals(keys.eq, commands.eq)
        assertEquals(TrackRole.KEYS.nativeValue, commands.role)
        assertEquals(M5KeysRole.BASS.nativeValue, commands.m5KeysRole)

        apply(defaults, commands) // Project C clears the previous owner's EQ and role.
        assertEquals(ChannelEqUi(), commands.eq)
        assertEquals(TrackRole.OTHER.nativeValue, commands.role)
        assertEquals(M5KeysRole.RIFF.nativeValue, commands.m5KeysRole)
        assertEquals(0f, commands.send)
    }
}
