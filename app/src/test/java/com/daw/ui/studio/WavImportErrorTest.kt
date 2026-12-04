package com.daw.ui.studio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Spec 013.1: the Kotlin import error codes mirror `dsp::WavImportError` 1:1,
 * including `TOO_LONG = 8`, and render a Russian status message.
 */
class WavImportErrorTest {

    @Test
    fun codesMatchTheNativeEnum() {
        val expected = listOf(
            "OK" to 0,
            "FILE_NOT_FOUND" to 1,
            "BAD_HEADER" to 2,
            "NO_FRAMES" to 3,
            "TOO_MANY_CHANNELS" to 4,
            "UNSUPPORTED_FORMAT" to 5,
            "WRITE_ERROR" to 6,
            "NOT_ENOUGH_SPACE" to 7,
            "TOO_LONG" to 8,
        )
        expected.forEachIndexed { index, (name, code) ->
            assertEquals(name, WavImportError.entries[index].name)
            assertEquals(code, WavImportError.entries[index].code)
        }
        assertEquals(expected.size, WavImportError.entries.size)
    }

    @Test
    fun everyErrorCarriesANonBlankMessage() {
        WavImportError.entries.forEach { error ->
            assertTrue(error.message.isNotBlank())
        }
        assertEquals("OK", WavImportError.OK.message)
    }

    @Test
    fun fromCodeMapsEveryCodeAndFallsBackToBadHeader() {
        WavImportError.entries.forEach { error ->
            assertEquals(error, WavImportError.fromCode(error.code))
        }
        assertEquals(WavImportError.BAD_HEADER, WavImportError.fromCode(-1))
        assertEquals(WavImportError.BAD_HEADER, WavImportError.fromCode(99))
    }
}
