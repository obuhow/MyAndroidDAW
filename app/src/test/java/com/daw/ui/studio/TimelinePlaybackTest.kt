package com.daw.ui.studio

import java.io.File
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class TimelinePlaybackTest {
    @get:Rule val folder = TemporaryFolder()

    @Test
    fun bothPlayEntriesRecoverMissingWavAndLeaveAnUnchangedReadyTimelineAlone() = runBlocking {
        for (selected in listOf(null, 48L)) {
            val wav = File(folder.newFolder(), "track.wav")
            val clip = ClipUi(id = 1, trackId = 1, name = "Vocal", startFrame = 48, lengthFrames = 100, wavPath = wav.path)
            val missing = MissingTimelineAudio()
            fun load() = missing.loadLane(1, listOf(clip), { wav.isFile }, { error("Unreadable $it") })
            assertTrue(load())
            assertNotNull(missing.message())
            val calls = mutableListOf<String>()
            suspend fun play() = playTimeline(false, selected,
                stop = { error("Already stopped") },
                synchronizeIfNeeded = {
                    syncTimelineForPlayback(false, { hasRecoveredAudio(missing.paths()) }) {
                        calls += "load"
                        load()
                    }
                },
                start = {
                    if (it != null) calls += "seek:$it"
                    calls += "play"
                },
            )
            val transport = if (selected == null) listOf("play") else listOf("seek:$selected", "play")
            play()
            assertEquals(transport, calls)
            wav.writeText("restored audio")
            calls.clear()
            play()
            assertEquals(listOf("load") + transport, calls)
            assertNull(missing.message())
            calls.clear()
            play()
            assertEquals(transport, calls)
            assertFalse(missing.contains(1, clip.id))
        }
    }

    @Test
    fun unreadableRestoredWavDoesNotStartTransportAfterFailedRecovery() = runBlocking {
        val file = folder.newFile("damaged.wav")
        val audio = MissingTimelineAudio()
        val clip = ClipUi(id = 1, trackId = 1, name = "Clip", startFrame = 0, lengthFrames = 4, wavPath = file.path)
        val errors = mutableListOf<String>()
        playTimeline(false, 0, stop = {}, synchronizeIfNeeded = {
            syncTimelineForPlayback(true, { error("Known lane failure requires recovery") }) {
                audio.loadLane(1, listOf(clip), { false }, errors::add)
            }
        }, start = { error("Recovery failed") })
        assertEquals(listOf(file.path), errors)
    }

    @Test
    fun stopWithdrawsBothPlayRequestsWhileTimelineRecoveryIsSuspended() = runBlocking {
        for (selected in listOf(null, 48L)) {
            val requests = TimelinePlaybackRequests()
            val recoveryStarted = CompletableDeferred<Unit>()
            val releaseRecovery = CompletableDeferred<Unit>()
            val started = mutableListOf<Long?>()
            val revision = requests.capture()
            val play = launch {
                playTimeline(false, selected, stop = { error("Already stopped") },
                    synchronizeIfNeeded = {
                        recoveryStarted.complete(Unit)
                        releaseRecovery.await()
                        true
                    },
                    isCurrent = { requests.isCurrent(revision) },
                    start = { started += it },
                )
            }
            recoveryStarted.await()
            requests.invalidate()
            releaseRecovery.complete(Unit)
            play.join()
            assertTrue(started.isEmpty())

            val retry = requests.capture()
            playTimeline(false, selected, stop = { error("Already stopped") },
                synchronizeIfNeeded = { true },
                isCurrent = { requests.isCurrent(retry) },
                start = { started += it },
            )
            assertEquals(listOf(selected), started)
        }
    }
}
