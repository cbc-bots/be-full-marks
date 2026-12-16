package com.befullmarks.pen

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder

class Spv5ProtocolTest {

    @Test
    fun crc32MatchesStandardVectors() {
        assertEquals(0L, Spv5Protocol.crc32(ByteArray(0)))
        assertEquals(0x352441C2L, Spv5Protocol.crc32("abc".toByteArray(Charsets.US_ASCII)))
    }

    @Test
    fun frameRoundTripIgnoresBootNoise() {
        val decoded = mutableListOf<Pair<Int, ByteArray>>()
        val errors = mutableListOf<String>()
        val decoder = Spv5Protocol.FrameDecoder(
            onFrame = { cmd, payload -> decoded.add(cmd to payload) },
            onError = { err -> errors.add(err) },
        )

        val noise = "ESP-ROM:esp32c3 boot\r\n".toByteArray(Charsets.US_ASCII)
        val pingFrame = Spv5Protocol.packFrame(Spv5Protocol.CMD_PING)
        val trigFrame = Spv5Protocol.packFrame(Spv5Protocol.CMD_TRIGGER_CAPTURE, byteArrayOf(14, 1))
        decoder.feed(noise + pingFrame + trigFrame)

        assertTrue("Unexpected decode errors: $errors", errors.isEmpty())
        assertEquals(2, decoded.size)
        assertEquals(Spv5Protocol.CMD_PING, decoded[0].first)
        assertEquals(0, decoded[0].second.size)
        assertEquals(Spv5Protocol.CMD_TRIGGER_CAPTURE, decoded[1].first)
        assertArrayEquals(byteArrayOf(14, 1), decoded[1].second)
    }

    @Test
    fun corruptCrcIsRejectedAndResyncs() {
        val decoded = mutableListOf<Pair<Int, ByteArray>>()
        val errors = mutableListOf<String>()
        val decoder = Spv5Protocol.FrameDecoder(
            onFrame = { cmd, payload -> decoded.add(cmd to payload) },
            onError = { err -> errors.add(err) },
        )

        val bad = Spv5Protocol.packFrame(Spv5Protocol.CMD_RENDER, byteArrayOf(12))
        bad[bad.lastIndex] = (bad[bad.lastIndex].toInt() xor 0xFF).toByte()
        val good = Spv5Protocol.packFrame(Spv5Protocol.CMD_PING)
        decoder.feed(bad + good)

        assertEquals(1, errors.size)
        assertTrue(errors[0].contains("CRC mismatch"))
        assertEquals(1, decoded.size)
        assertEquals(Spv5Protocol.CMD_PING, decoded[0].first)
    }

    @Test
    fun packErrorProducesAsciiWithin20Bytes() {
        val errFrame = Spv5Protocol.packError("模型超时：请检查网络与Key配置")
        val decoded = mutableListOf<Pair<Int, ByteArray>>()
        val decoder = Spv5Protocol.FrameDecoder({ c, p -> decoded.add(c to p) }, {})
        decoder.feed(errFrame)

        assertEquals(1, decoded.size)
        assertEquals(Spv5Protocol.CMD_ERR, decoded[0].first)
        assertTrue(decoded[0].second.size <= 20)
        assertTrue(decoded[0].second.all { it in 32..126 })
    }

    @Test
    fun olebHeaderIsLittleEndian() {
        val hdr = OlebRenderer.packOlebHeader(128, 64)
        assertEquals(8, hdr.size)
        assertEquals("OLEB", String(hdr, 0, 4, Charsets.US_ASCII))
        val bb = ByteBuffer.wrap(hdr, 4, 4).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(128, bb.short.toInt() and 0xFFFF)
        assertEquals(64, bb.short.toInt() and 0xFFFF)
    }

    @Test
    fun sseStreamParserAccumulatesDeltasUntilDone() {
        val sse = """
            data: {"choices":[{"delta":{"role":"assistant"}}]}

            data: {"choices":[{"delta":{"content":"[1] x = 2"}}]}

            data: {"choices":[{"delta":{"content":" (移项求解)"}}]}

            data: [DONE]

            data: {"choices":[{"delta":{"content":"IGNORED"}}]}
        """.trimIndent()
        assertEquals("[1] x = 2 (移项求解)", VlmClient.parseSseLines(sse.lineSequence()))
    }

    @Test
    fun responseParserHandlesPlainJsonFallback() {
        val json = """{"choices":[{"message":{"content":"[1] P = 1/6"}}]}"""
        assertEquals("[1] P = 1/6", VlmClient.parseResponseBody(json, isEventStream = false))
    }
}
