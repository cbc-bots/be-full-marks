package com.befullmarks.pen

import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.zip.CRC32

/**
 * SPV5 binary CRC32 frame protocol shared with firmware/smart_pen/smart_pen.ino.
 */
object Spv5Protocol {
    val MAGIC = byteArrayOf('S'.code.toByte(), 'P'.code.toByte(), 'V'.code.toByte(), '5'.code.toByte())

    const val CMD_PING = 0x01
    const val CMD_RENDER = 0x03
    const val CMD_TRIGGER_CAPTURE = 0x04
    const val CMD_PONG = 0x81
    const val CMD_OLEB_OK = 0x84
    const val CMD_ERR = 0x8F

    const val MAX_FRAME_BYTES = 2 * 1024 * 1024
    const val MAX_OLEB_BYTES = 49152

    fun crc32(data: ByteArray): Long {
        if (data.isEmpty()) return 0L
        val crc = CRC32()
        crc.update(data)
        return crc.value and 0xFFFFFFFFL
    }

    fun packFrame(cmd: Int, payload: ByteArray = ByteArray(0)): ByteArray {
        val crc = crc32(payload)
        val out = ByteBuffer.allocate(13 + payload.size).order(ByteOrder.LITTLE_ENDIAN)
        out.put(MAGIC)
        out.put((cmd and 0xFF).toByte())
        out.putInt(payload.size)
        out.putInt(crc.toInt())
        if (payload.isNotEmpty()) out.put(payload)
        return out.array()
    }

    fun sanitizeErrorPayload(message: String): ByteArray {
        return message
            .map { if (it.code in 32..126) it else '?' }
            .joinToString("")
            .ifEmpty { "Unknown Err" }
            .take(20)
            .toByteArray(Charsets.US_ASCII)
    }

    fun packError(message: String): ByteArray = packFrame(CMD_ERR, sanitizeErrorPayload(message))

    class FrameDecoder(
        private val onFrame: (cmd: Int, payload: ByteArray) -> Unit,
        private val onError: (String) -> Unit,
    ) {
        private enum class State { SCAN_MAGIC, READ_HDR, READ_PAYLOAD }

        private var state = State.SCAN_MAGIC
        private var magicMatched = 0
        private val hdrBuf = ByteArray(9)
        private var hdrPos = 0
        private var cmd = 0
        private var payloadLen = 0
        private var expectedCrc = 0L
        private val payloadBuf = ByteArrayOutputStream()

        fun reset() {
            state = State.SCAN_MAGIC
            magicMatched = 0
            hdrPos = 0
            payloadBuf.reset()
        }

        fun feed(bytes: ByteArray, length: Int = bytes.size) {
            for (i in 0 until length) {
                val b = bytes[i]
                when (state) {
                    State.SCAN_MAGIC -> {
                        if (b == MAGIC[magicMatched]) {
                            magicMatched++
                            if (magicMatched == MAGIC.size) {
                                state = State.READ_HDR
                                hdrPos = 0
                                magicMatched = 0
                            }
                        } else {
                            magicMatched = if (b == MAGIC[0]) 1 else 0
                        }
                    }

                    State.READ_HDR -> {
                        hdrBuf[hdrPos++] = b
                        if (hdrPos == 9) {
                            val bb = ByteBuffer.wrap(hdrBuf).order(ByteOrder.LITTLE_ENDIAN)
                            cmd = bb.get().toInt() and 0xFF
                            val rawLen = bb.int.toLong() and 0xFFFFFFFFL
                            expectedCrc = bb.int.toLong() and 0xFFFFFFFFL
                            if (rawLen > MAX_FRAME_BYTES) {
                                onError("Frame too large: $rawLen")
                                reset()
                            } else if (rawLen == 0L) {
                                if (expectedCrc == 0L) {
                                    onFrame(cmd, ByteArray(0))
                                } else {
                                    onError("CRC mismatch for empty frame")
                                }
                                reset()
                            } else {
                                payloadLen = rawLen.toInt()
                                payloadBuf.reset()
                                state = State.READ_PAYLOAD
                            }
                        }
                    }

                    State.READ_PAYLOAD -> {
                        payloadBuf.write(b.toInt() and 0xFF)
                        if (payloadBuf.size() == payloadLen) {
                            val payload = payloadBuf.toByteArray()
                            val actualCrc = crc32(payload)
                            reset()
                            if (actualCrc == expectedCrc) {
                                onFrame(cmd, payload)
                            } else {
                                onError("CRC mismatch: got=0x${actualCrc.toString(16)} exp=0x${expectedCrc.toString(16)}")
                            }
                        }
                    }
                }
            }
        }
    }
}
