package com.befullmarks.pen

import android.content.Context

data class ModelPreset(val label: String, val baseUrl: String, val model: String)

data class AppConfig(
    val presetIndex: Int,
    val baseUrl: String,
    val apiKey: String,
    val model: String,
    val rotateDeg: Int,
    val mockMode: Boolean,
)

object SettingsStore {
    private const val PREFS_NAME = "ai_smart_pen_v5_prefs"
    private const val KEY_PRESET = "preset_idx"
    private const val KEY_BASE_URL = "base_url"
    private const val KEY_API_KEY = "api_key"
    private const val KEY_MODEL = "model"
    private const val KEY_ROTATE = "rotate_deg"
    private const val KEY_MOCK = "mock_mode"

    val PRESETS = listOf(
        ModelPreset("通义千问 Qwen-VL-Plus（推荐/性价比）", "https://dashscope.aliyuncs.com/compatible-mode/v1", "qwen-vl-plus"),
        ModelPreset("通义千问 Qwen-VL-Max（难题高精）", "https://dashscope.aliyuncs.com/compatible-mode/v1", "qwen-vl-max"),
        ModelPreset("豆包视觉 Doubao Vision（火山方舟）", "https://ark.cn-beijing.volces.com/api/v3", "doubao-1-5-vision-pro-32k-250115"),
        ModelPreset("智谱 GLM 视觉（BigModel）", "https://open.bigmodel.cn/api/paas/v4", "glm-4v-flash"),
        ModelPreset("自定义 OpenAI 兼容接口", "", ""),
    )

    fun load(context: Context): AppConfig {
        val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        val idx = prefs.getInt(KEY_PRESET, 0).coerceIn(0, PRESETS.lastIndex)
        val defPreset = PRESETS[0]
        return AppConfig(
            presetIndex = idx,
            baseUrl = prefs.getString(KEY_BASE_URL, defPreset.baseUrl) ?: defPreset.baseUrl,
            apiKey = prefs.getString(KEY_API_KEY, "") ?: "",
            model = prefs.getString(KEY_MODEL, defPreset.model) ?: defPreset.model,
            rotateDeg = prefs.getInt(KEY_ROTATE, 0),
            mockMode = prefs.getBoolean(KEY_MOCK, false),
        )
    }

    fun save(context: Context, cfg: AppConfig) {
        context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE).edit()
            .putInt(KEY_PRESET, cfg.presetIndex)
            .putString(KEY_BASE_URL, cfg.baseUrl.trim().trimEnd('/'))
            .putString(KEY_API_KEY, cfg.apiKey.trim())
            .putString(KEY_MODEL, cfg.model.trim())
            .putInt(KEY_ROTATE, cfg.rotateDeg)
            .putBoolean(KEY_MOCK, cfg.mockMode)
            .apply()
    }
}
