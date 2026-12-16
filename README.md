# be-full-marks · AI 视觉智能笔（V5 终版：Ø17.5mm 真马克笔圆柱 + UVC 自动对焦 + vivo S60 直连）

一支**真正像一根标准白板笔/大头记号笔**的便携 DIY AI 视觉学习智能笔完整工程方案，现已定型至 **V5 真马克笔圆柱终版**（针对安卓 **vivo S60** 优化）：
- **真马克笔圆柱体（`Ø17.5 × 140 mm`，横截面积比 V4 缩小 56%）**：内腔 `Ø15.0mm`（为 3D 打印留足 `≥0.54mm` 装配余量），直径仍比标准一元硬币（`Ø25mm`）细 `7.5mm`，握感与普通白板笔/记号笔一致。
- **`0.91" OLED 128×32` 窄条屏 + 条形 UVC 自动对焦摄像头（宽 `8–9mm`）**：纯黑自发光高对比度 OLED 每屏清晰显示 2 行 `14px` 点阵中文（整行对齐 0 腰斩）；5MP/8MP 自动对焦 UVC 摄像头以原生 USB 480Mbps 直连，对焦更快、不丢帧、不烤机。
- **袖口无电池小胶囊（`74×24×11.5 mm`，轻如耳机线控）**：离笔 `25cm` 藏在袖口，内装 ¥5 `SL2.1A` 迷你 USB Hub 裸板 + ¥10 `ESP32-C3 SuperMini`（或 `RP2040-Zero`）+ 5.1kΩ Type-C 接口，无电池、无开关、无 Wi-Fi 干扰，合为一根 `1.0m` 超软 C-to-C 线由 vivo S60 OTG 一线供电与传数据。
- **整机预算仅 ¥86 – ¥140**（砍掉 ¥95 的 XIAO Sense，3D 打印总体积仅 `15.53 cm³`）。

> 完整采购清单、接线表与 vivo S60 部署指南见 **[《V5改进报告与新采购方案.md》](./V5改进报告与新采购方案.md)** 与表格版 **[V5采购清单.xlsx](./V5采购清单.xlsx)**；双击 **[ai-smart-pen-v5-3d-demo.html](./ai-smart-pen-v5-3d-demo.html)** 可直接离线查看 **圆柱笔身 vs 一元硬币（Ø25mm）vs V4 方形砖块** 1:1 3D 对比。

---

## 仓库目录结构

```text
be-full-marks/
├── README.md                          # V5 项目总览与快速开始
├── V5改进报告与新采购方案.md           # V5 Ø17.5mm 真马克笔圆柱方案、BOM 与接线（主文档）
├── ai-smart-pen-v5-3d-demo.html       # V5 离线 3D 展示（圆柱笔身 vs 一元硬币 Ø25mm + 128×32 OLED模拟）
├── cad/
│   ├── README_PRINT.md                # V5 3D 打印下单参数（仅打印 v5_*.stl 4个小件）
│   ├── generate_v5_stl.mjs            # V5 参数化真圆柱笔壳 + 袖口胶囊生成脚本（含8项3D防碰撞/径向公差与外向法线校验）
│   ├── v5_pen_bottom_shell.stl        # V5 圆柱笔下壳 (Ø17.5×140mm半圆, 镜头/微动槽/出线)
│   ├── v5_pen_top_shell.stl           # V5 圆柱笔上壳 (Ø17.5×140mm半圆, 0.91" OLED视窗/对准凹槽)
│   ├── v5_cuff_capsule_base.stl       # V5 袖口无电池小胶囊底座 (74×24×8.5mm, SL2.1A + ESP32-C3 + 5.1k C口)
│   └── v5_cuff_capsule_lid.stl        # V5 袖口无电池小胶囊顶盖 (74×24×3.0mm)
├── firmware/
│   └── smart_pen/
│       ├── smart_pen.ino              # V5 固件 (ESP32-C3/RP2040, SPV5 USB CDC, I2C 100kHz SSD1306 OLED)
│       └── config.h                   # V5 引脚与 128×32 OLED/按键配置
├── android_app/                       # V5 安卓直连伴侣 APK 工程（UVC 抓拍 + SPV5 串口 + 国内大模型直连，支持 GitHub Actions 自动出包）
│   └── README.md                      # APK 云端打包与 vivo S60 使用指南
├── pc_server/
│   ├── usb_bridge.py                  # V5/V4 USB 桥接主程序（V5 支持 UVC 抓拍 + SPV5 OLED 位图下发）
│   ├── server.py                      # 视觉预处理、国内模型直连与 128×32 OLEB / 160×80 PENB 渲染核心
│   ├── test_server.py                 # 离线 MOCK_MODE 全链路自测（覆盖 SPV5 128×32 + SPV4 160×80）
│   ├── requirements.txt               # Python 依赖清单
│   └── fonts/                         # 已内置开源 Fusion Pixel 12px 中文点阵字体 + 说明
├── V4改进报告与新采购方案.md           # [历史归档] V4 方形有线直连版
├── V3改进报告与新采购方案.md           # [历史归档] V3 Wi-Fi + 袖盒版
└── ai-smart-pen-v4-3d-demo.html       # [历史归档] V4 3D 展示
```

---

## 快速开始

### 1. 离线验证与 PC 联调（UVC 摄像头 + ESP32-C3 串口）
```bash
cd pc_server
pip install -r requirements.txt
# PC 连接真 UVC 摄像头抓拍时额外安装：pip install opencv-python

# 离线自测（校验 SPV5 128×32 OLEB 位图、CRC32 帧协议、5MP 预处理）
python test_server.py

# 配置国内视觉大模型（通义千问 Qwen-VL-Plus 或豆包 1.5 Vision Pro）
export VLM_BASE_URL="https://dashscope.aliyuncs.com/compatible-mode/v1"
export VLM_API_KEY="sk-your-key"
export VLM_MODEL="qwen-vl-plus"

# 启动 V5 桥接（按笔身按键 1 自动从 UVC 摄像头抓拍并回显到 0.91" OLED）
python usb_bridge.py --mode v5 --uvc-index 0
```

### 2. 烧录 V5 固件（袖口 `ESP32-C3 SuperMini`）
1. Arduino IDE 选 **`ESP32C3 Dev Module`**，开启 **`USB CDC On Boot: Enabled`**。
2. 安装 `Adafruit GFX Library` 与 `Adafruit SSD1306`（无需摄像头库、无需 Wi-Fi、无需 PSRAM），烧录 `firmware/smart_pen/smart_pen.ino`。

### 3. 3D 打印 V5 圆柱外壳
**仅上传 `cad/v5_*.stl`（4 个小件，合计 15.53 cm³）** 至嘉立创三维猴，选黑色 PETG 或耐高温树脂（免支撑）；如需按实测卡尺微调，改 `cad/generate_v5_stl.mjs` 并运行 `node cad/generate_v5_stl.mjs`。
