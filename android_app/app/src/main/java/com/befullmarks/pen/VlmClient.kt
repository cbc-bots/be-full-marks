package com.befullmarks.pen

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Matrix
import android.util.Base64
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.util.concurrent.TimeUnit
import kotlin.math.max

/**
 * Direct OpenAI-compatible Vision API client (Qwen-VL / Doubao / GLM) with local JPEG resize/rotate.
 */
object VlmClient {
    private const val SYSTEM_PROMPT =
        "你是微型条形屏学习助手。画面可能包含多道题，请按从上到下、从左到右顺序一次性给出全部完整题目的解答：\n" +
            "1. 每题以 [1] [2] [3] 开头，第一行直接给最终答案 + 括号内一句核心思路（<=35字）；\n" +
            "2. 禁用 Markdown 标题/粗体、复杂 LaTeX（如 \\frac）和宽表格，公式一律写成纯文本（如 x^2、sqrt(x)、∫[0,1]）；\n" +
            "3. 若某题被切边不完整，标注“[缺题略过]”不要瞎猜。"

    private const val USER_PROMPT = "请按从上到下顺序识别画面中的全部完整题目，并按格式给出答案与简短思路。"

    private const val TOTAL_BUDGET_MS = 32_000L

    private class TransientHttpException(val code: Int) : IllegalStateException("HTTP $code")

    private val client = OkHttpClient.Builder()
        .connectTimeout(8, TimeUnit.SECONDS)
        .writeTimeout(10, TimeUnit.SECONDS)
        .readTimeout(15, TimeUnit.SECONDS)
        .callTimeout(22, TimeUnit.SECONDS)
        .build()

    fun preprocessJpeg(rawJpeg: ByteArray, rotateDeg: Int, maxEdge: Int = 2048): ByteArray {
        val decoded = BitmapFactory.decodeByteArray(rawJpeg, 0, rawJpeg.size)
            ?: throw IllegalArgumentException("Bad JPEG image")
        var working = decoded
        val deg = ((rotateDeg % 360) + 360) % 360
        if (deg in listOf(90, 180, 270)) {
            val matrix = Matrix().apply { postRotate(deg.toFloat()) }
            val rotated = Bitmap.createBitmap(working, 0, 0, working.width, working.height, matrix, true)
            if (rotated !== working) working.recycle()
            working = rotated
        }
        val longest = max(working.width, working.height)
        if (longest > maxEdge) {
            val scale = maxEdge.toFloat() / longest.toFloat()
            val nw = (working.width * scale).toInt().coerceAtLeast(1)
            val nh = (working.height * scale).toInt().coerceAtLeast(1)
            val scaled = Bitmap.createScaledBitmap(working, nw, nh, true)
            if (scaled !== working) working.recycle()
            working = scaled
        }
        val out = ByteArrayOutputStream()
        working.compress(Bitmap.CompressFormat.JPEG, 85, out)
        working.recycle()
        return out.toByteArray()
    }

    fun makeMockJpeg(): ByteArray {
        val bmp = Bitmap.createBitmap(640, 480, Bitmap.Config.ARGB_8888)
        Canvas(bmp).drawColor(Color.rgb(248, 248, 244))
        val out = ByteArrayOutputStream()
        bmp.compress(Bitmap.CompressFormat.JPEG, 80, out)
        bmp.recycle()
        return out.toByteArray()
    }

    fun solveQuestion(jpegBytes: ByteArray, config: AppConfig): Pair<String, Long> {
        val t0 = System.currentTimeMillis()
        if (config.mockMode) {
            val kb = jpegBytes.size / 1024
            val mockText = "[1] (x-1)e^x + C (分部积分; 图像 ${kb}KB)\n\n" +
                "[2] P = 1/6 (点数和为7共6种)\n\n" +
                "提示: 当前为离线模拟模式，填好国内 API Key 并取消勾选即可真模型解题。"
            return mockText to (System.currentTimeMillis() - t0)
        }

        if (config.apiKey.isBlank()) throw IllegalStateException("Missing API Key")
        val baseUrl = config.baseUrl.trim().trimEnd('/')
        if (baseUrl.isBlank()) throw IllegalStateException("Missing Base URL")
        val model = config.model.trim()
        if (model.isBlank()) throw IllegalStateException("Missing Model")

        val b64 = Base64.encodeToString(jpegBytes, Base64.NO_WRAP)
        val userContent = JSONArray()
            .put(JSONObject().put("type", "text").put("text", USER_PROMPT))
            .put(
                JSONObject()
                    .put("type", "image_url")
                    .put("image_url", JSONObject().put("url", "data:image/jpeg;base64,$b64")),
            )

        val bodyJson = JSONObject()
            .put("model", model)
            .put("temperature", 0.2)
            .put("max_tokens", 1000)
            .put("stream", true)
            .put(
                "messages",
                JSONArray()
                    .put(JSONObject().put("role", "system").put("content", SYSTEM_PROMPT))
                    .put(JSONObject().put("role", "user").put("content", userContent)),
            )

        val req = Request.Builder()
            .url("$baseUrl/chat/completions")
            .addHeader("Authorization", "Bearer ${config.apiKey.trim()}")
            .addHeader("Accept", "text/event-stream")
            .post(bodyJson.toString().toRequestBody("application/json; charset=utf-8".toMediaType()))
            .build()

        val deadlineMs = t0 + TOTAL_BUDGET_MS
        var lastError: Exception? = null
        for (attempt in 0..1) {
            val remainingMs = deadlineMs - System.currentTimeMillis()
            if (remainingMs < 4_000L) break
            val attemptTimeoutMs = minOf(22_000L, remainingMs)
            try {
                val content = executeOnce(req, attemptTimeoutMs)
                return content to (System.currentTimeMillis() - t0)
            } catch (exc: Exception) {
                lastError = exc
                val retryable = exc is java.io.IOException || exc is TransientHttpException
                val leftAfterMs = deadlineMs - System.currentTimeMillis()
                if (!retryable || attempt == 1 || leftAfterMs < 8_000L) {
                    throw exc
                }
                try {
                    Thread.sleep(500)
                } catch (_: InterruptedException) {
                    Thread.currentThread().interrupt()
                    throw exc
                }
            }
        }
        throw lastError ?: IllegalStateException("VLM Call Err")
    }

    private fun executeOnce(req: Request, callTimeoutMs: Long): String {
        val callClient = if (callTimeoutMs < 22_000L) {
            client.newBuilder().callTimeout(callTimeoutMs, TimeUnit.MILLISECONDS).build()
        } else {
            client
        }
        callClient.newCall(req).execute().use { resp ->
            if (!resp.isSuccessful) {
                if (resp.code == 429 || resp.code >= 500) {
                    throw TransientHttpException(resp.code)
                }
                val errSnippet = runCatching {
                    resp.body?.string()?.replace(Regex("\\s+"), " ")?.take(80)
                }.getOrNull().orEmpty()
                throw IllegalStateException("HTTP ${resp.code}${if (errSnippet.isNotEmpty()) ": $errSnippet" else ""}")
            }
            val body = resp.body ?: throw IllegalStateException("Empty VLM Body")
            val contentType = resp.header("Content-Type").orEmpty()
            val text = if (contentType.contains("text/event-stream", ignoreCase = true)) {
                body.charStream().buffered().use { reader ->
                    parseSseLines(reader.lineSequence())
                }
            } else {
                parseResponseBody(body.string(), isEventStream = false)
            }
            if (text.isBlank()) throw IllegalStateException("Empty VLM Answer")
            return text
        }
    }

    fun parseSseLines(lines: Sequence<String>): String {
        val sb = StringBuilder()
        for (rawLine in lines) {
            val line = rawLine.trim()
            if (!line.startsWith("data:")) continue
            val payload = line.removePrefix("data:").trim()
            if (payload.isEmpty() || payload == "[DONE]") {
                if (payload == "[DONE]") break
                continue
            }
            val obj = try {
                JSONObject(payload)
            } catch (_: Exception) {
                continue
            }
            val choices = obj.optJSONArray("choices") ?: continue
            if (choices.length() == 0) continue
            val choice = choices.optJSONObject(0) ?: continue
            val delta = choice.optJSONObject("delta")
            val piece = delta?.optString("content", "")?.takeIf { it.isNotEmpty() && it != "null" }
                ?: choice.optJSONObject("message")?.optString("content", "")?.takeIf { it.isNotEmpty() && it != "null" }
            if (piece != null) {
                sb.append(piece)
            }
        }
        return sb.toString().trim()
    }

    fun parseResponseBody(rawOrSse: String, isEventStream: Boolean): String {
        val trimmed = rawOrSse.trimStart()
        if (isEventStream || trimmed.startsWith("data:")) {
            return parseSseLines(rawOrSse.lineSequence())
        }
        val obj = JSONObject(rawOrSse)
        return obj.getJSONArray("choices")
            .getJSONObject(0)
            .getJSONObject("message")
            .getString("content")
            .trim()
    }
}
