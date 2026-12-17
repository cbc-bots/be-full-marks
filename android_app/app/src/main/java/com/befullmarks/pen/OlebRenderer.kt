package com.befullmarks.pen

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Typeface
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.max
import kotlin.math.min

/**
 * Renders UTF-8 Chinese answers into crisp 128xH 1-bit MSB-first OLEB bitmaps for the 0.91" OLED.
 */
object OlebRenderer {
    const val OLED_W = 128
    const val MIN_H = 32
    const val MAX_OLED_H = 3000 // 8 + 16 * 3000 = 48008 B <= 49152 B firmware limit

    data class RenderResult(
        val olebBytes: ByteArray,
        val previewBitmap: Bitmap,
        val width: Int,
        val height: Int,
    )

    fun packOlebHeader(width: Int, height: Int): ByteArray {
        return ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN)
            .put('O'.code.toByte())
            .put('L'.code.toByte())
            .put('E'.code.toByte())
            .put('B'.code.toByte())
            .putShort(width.toShort())
            .putShort(height.toShort())
            .array()
    }

    @Volatile
    private var cachedTypeface: Typeface? = null

    private fun loadTypeface(context: Context): Typeface {
        cachedTypeface?.let { return it }
        val appAssets = context.applicationContext.assets
        val assetCandidates = listOf("fonts/pixel.ttf", "fonts/pixel.otf", "fonts/unifont.ttf")
        for (path in assetCandidates) {
            try {
                val tf = Typeface.createFromAsset(appAssets, path)
                cachedTypeface = tf
                return tf
            } catch (_: Exception) {
                // Optional bundled asset font; fall back to Android system CJK font
            }
        }
        cachedTypeface = Typeface.DEFAULT
        return Typeface.DEFAULT
    }

    private fun wrapText(text: String, paint: Paint, maxWidth: Float): List<String> {
        val lines = mutableListOf<String>()
        val normalized = text.replace("\r\n", "\n")
        for (para in normalized.split("\n")) {
            if (para.isEmpty()) {
                lines.add("")
                continue
            }
            val sb = StringBuilder()
            for (ch in para) {
                val cand = sb.toString() + ch
                if (paint.measureText(cand) > maxWidth && sb.isNotEmpty()) {
                    lines.add(sb.toString())
                    sb.clear()
                    sb.append(ch)
                } else {
                    sb.append(ch)
                }
            }
            if (sb.isNotEmpty()) lines.add(sb.toString())
        }
        return lines.ifEmpty { listOf("(空内容)") }
    }

    fun render(context: Context, text: String, fontSizePx: Int = 14): RenderResult {
        val clampedSize = fontSizePx.coerceIn(10, 16)
        val lineH = clampedSize + 2
        val padX = 1f
        val usableW = (OLED_W - 4).toFloat()

        val paint = Paint().apply {
            color = Color.WHITE
            textSize = clampedSize.toFloat()
            isAntiAlias = false
            typeface = loadTypeface(context)
        }

        val lines = wrapText(text, paint, usableW)
        val height = min(MAX_OLED_H, max(MIN_H, lines.size * lineH))

        val bmp = Bitmap.createBitmap(OLED_W, height, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bmp)
        canvas.drawColor(Color.BLACK)

        val fm = paint.fontMetrics
        val baselineOffset = ((lineH - (fm.bottom - fm.top)) / 2f) - fm.top
        var y = 0
        for (line in lines) {
            if (y + lineH > height) break
            if (line.isNotEmpty()) {
                canvas.drawText(line, padX, y + baselineOffset, paint)
            }
            y += lineH
        }

        val rowBytes = (OLED_W + 7) / 8
        val out = ByteArray(8 + rowBytes * height)
        System.arraycopy(packOlebHeader(OLED_W, height), 0, out, 0, 8)

        val rowPixels = IntArray(OLED_W)
        for (py in 0 until height) {
            bmp.getPixels(rowPixels, 0, OLED_W, 0, py, OLED_W, 1)
            val rowOff = 8 + py * rowBytes
            for (px in 0 until OLED_W) {
                val c = rowPixels[px]
                val lum = (Color.red(c) * 30 + Color.green(c) * 59 + Color.blue(c) * 11) / 100
                if (lum >= 128) {
                    val idx = rowOff + (px ushr 3)
                    out[idx] = (out[idx].toInt() or (0x80 ushr (px and 7))).toByte()
                }
            }
        }

        val previewH = min(height, 160)
        val previewBmp = Bitmap.createBitmap(bmp, 0, 0, OLED_W, previewH)
        if (previewBmp !== bmp) bmp.recycle()
        return RenderResult(out, previewBmp, OLED_W, height)
    }
}
