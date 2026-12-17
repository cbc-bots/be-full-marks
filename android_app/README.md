# AI 智能笔 V5 · 安卓直连伴侣端 (`android_app`)

这是一个专为 **vivo S60（OriginOS）及其他安卓 OTG 手机** 开发的配套 APK 工程：安装到手机后，**无需 Root、无需电脑、无需 Termux**，插上数据线并填一次国内大模型 API Key，按笔上按键 1 即可直接抓拍 UVC 题目图像、调用视觉大模型并把答案渲染成 `128×32` 点阵送回笔身 OLED 屏幕。

---

## 一、如何获取安装包（`.apk`）

### 方式 A：GitHub Actions 云端自动打包（推荐，本机无需安装 Android Studio）
1. 将本仓库推送（`git push`）到你自己的 GitHub 仓库。
2. 打开 GitHub 仓库页面顶部的 **Actions** → 左侧选择 **Build Android Companion APK**。
3. 推送后会自动触发构建（也可点击右侧 **Run workflow** 手动触发），约 2 分钟完成。
4. 点进构建记录，在底部 **Artifacts** 下载 **`ai-smart-pen-v5-apk`**，解压出 `be-full-marks-v5-debug.apk` 发到手机安装即可。

### 方式 B：本地 Android Studio 编译
1. 用 Android Studio（Ladybug / Koala 及以上，JDK 17）打开 `android_app/` 目录。
2. 等待 Gradle 同步完成后，点击菜单 **Build → Build Bundle(s) / APK(s) → Build APK(s)**，生成的 APK 位于 `android_app/app/build/outputs/apk/debug/app-debug.apk`。

---

## 二、国内视觉大模型怎么选？

App 内置了全部兼容 OpenAI 接口的国内模型预设，只需在首页选好平台并粘贴 API Key：

| 推荐 | 平台预设 | 推荐型号 | 特点 |
| :---: | :--- | :--- | :--- |
| **首选** | **阿里云百炼（通义千问）** | `qwen-vl-plus` / `qwen-vl-max` | **中文印刷体、手写体、数学/理化公式识别最稳**，日常用 `plus` 便宜又快，难题切 `max` |
| 备选 | **火山方舟（豆包视觉）** | `doubao-1-5-vision-pro-32k-250115` | 响应速度快、口语化思路清晰 |
| 备选 | **智谱 BigModel** | `glm-4v-flash` | 接入简单，适合备用或低成本测试 |

> 没有 API Key 时，可以先勾选 App 里的 **「离线模拟模式（免 Key / 免摄像头测试）」** 走通全流程和 OLED 显示。

---

## 三、vivo S60 手机端使用步骤

1. **开启 OTG**：打开手机 `设置 → 蓝牙与设备（或其他网络与连接） → OTG` 开启开关。
2. **插线授权**：用 C-to-C 数据线连接袖口胶囊与手机，打开 **AI 智能笔 V5**，点「连接 / 刷新 USB」。
   - 系统会分别弹出 **ESP32-C3 串口** 和 **UVC 摄像头** 两次 USB 权限确认，均勾选默认允许并确定。
3. **填 Key 保存**：在「3. 国内视觉大模型配置」选择预设（默认通义千问 `qwen-vl-plus`），粘贴 API Key，点「保存配置」。
4. **测试与拍照**：
   - 可先点「发测试字到笔屏」确认 0.91" OLED 能正常显示中文；
   - 按笔身 **按键 1**（或点 App 内「手动拍照识别」），等待数秒即可在笔身 OLED 看到答案；按 **按键 2** 翻页/切字号。
5. **息屏使用（可选）**：点「开启后台保活」，并在 vivo 电池管理中允许本应用后台高耗电。

---

## 四、内置专用点阵字体

工程已内置 `android_app/app/src/main/assets/fonts/pixel.otf`（`fusion-pixel-12px-zh_hans.otf`），`OlebRenderer` 会自动优先加载该字库（并按 `fonts/pixel.ttf` → `fonts/pixel.otf` → `fonts/unifont.ttf` → 系统字体回退）。如需替换为自定义像素字体，直接替换 `assets/fonts/pixel.ttf` 或 `pixel.otf` 后重新打包即可。
