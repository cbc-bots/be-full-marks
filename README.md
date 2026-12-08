# be-full-marks · AI 视觉智能笔原型方案

一支**马克笔尺寸**（约 `145 × 22 × 19 mm`）的 DIY AI 视觉辅助智能笔完整原型设计与工程验证包：中段外置定焦微距摄像头拍照 → `2.4GHz Wi-Fi` 传至约 `10m` 外电脑运行视觉大模型 → PC 端渲染 1-bit 点阵图回传 → 笔身内侧 `0.96" IPS (160×80)` 条形屏显示，并由双侧实体微动按键完成拍照、滚屏与字号切换。

> **📌 最新修订（推荐先看）**：针对 V1 尺寸/功耗/镜头/供电核查后的分体马克笔方案、手机热点直连云端模型架构与新硬件采购清单，请查看 **[《V2改进报告与新采购方案.md》](./V2改进报告与新采购方案.md)**。  
> V1 原始硬件选型、淘宝参考 BOM、光学景深/功耗/延迟校核与 2 周实施计划，请查阅 **[《可行性报告与开发计划.md》](./可行性报告与开发计划.md)**。

---

## 核心特性与设计亮点

- **零字库负担（PC 端 `PENB` 1-bit 位图流）**：笔端不存几 MB 中文字库，PC 端使用 `FastAPI + Pillow` 按 160px 屏幕宽度换行渲染为 1-bit 单色位图（约 4–8KB）发回笔端 PSRAM；切换字号（`12 / 14 / 16px`）直接读缓存重排，耗时 `<50ms` 且不重跑大模型。
- **12cm 定焦微距（无闪光灯）**：选用 `65°–75°` 标准视角 `OV2640/OV3660` 锁焦在 `12cm`，获得约 `9.5–15.5cm`（~6cm）手持清晰景深；`1600×1200` 分辨率下 A4 五号印刷字约 `33×33 px`，室内正常照明（`≥300 lux`）无需补光且避免纸面反光。
- **低功耗与防掉电设计**：固件唤醒摄像头后自动丢弃前 3 帧等待曝光收敛，抓拍完毕立即断电控温；60 秒无操作自动关闭背光进入 Light-Sleep；供电端并联 `470µF` 低阻电容防 Wi-Fi 瞬时浪涌重启。
- **离线 3D 交互演示**：仓库自带零依赖单文件 3D 网页 [ai-smart-pen-3d-demo.html](./ai-smart-pen-3d-demo.html)，支持旋转拆解、1:1 一元硬币尺寸参照、5–18cm 景深模糊模拟与双按键端到端流程演示。

---

## 系统架构

```mermaid
flowchart LR
    subgraph Pen["笔端硬件 (ESP32-S3, ~22mm 马克笔壳)"]
        B1["按键1: 拍照/唤醒"] --> MCU["XIAO ESP32S3 Sense\n(Wi-Fi + 8MB PSRAM)"]
        CAM["OV2640/3660 镜头\n(65°-75°, 12cm锁焦)"] --> MCU
        MCU --> LCD["内侧 0.96寸 IPS 屏\n(160×80 SPI)"]
        B2["按键2: 滚屏/自动滚/切字号"] --> MCU
        BAT["3.7V 500mAh 条形锂电\n+ 470µF 低阻电容"] -.供电.-> MCU
    end

    subgraph PC["10m 外电脑 (Python FastAPI)"]
        API["POST /capture\nGET /render?font_size="] --> VLM["视觉大模型\n(Ollama Qwen2.5-VL / 云API)"]
        VLM --> CACHE["最近回答缓存"]
        CACHE --> PIL["Pillow 换行排版\n输出 PENB 1-bit 位图流"]
    end

    MCU -- "HTTP POST JPEG (~110KB)\n2.4GHz Wi-Fi (~0.3s)" --> API
    PIL -- "二进制位图流 (~4-8KB)\n(<0.1s)" --> MCU
```

---

## 仓库目录结构

```text
be-full-marks/
├── README.md                          # 项目总览与快速上手说明
├── V2改进报告与新采购方案.md           # V2 改进报告（分体供电马克笔 + 手机热点直连云 API + 新 BOM）
├── 可行性报告与开发计划.md             # V1 原始 BOM、引脚表、光学/功耗/延迟校核、风险与 2 周计划
├── ai-smart-pen-3d-demo.html          # 离线可交互 3D 结构演示 + 1:1 一元硬币参照 + 景深模拟
├── pc_server/
│   ├── server.py                      # FastAPI 视觉大模型接入 + PENB 1-bit 点阵渲染服务
│   ├── test_server.py                 # 离线 MOCK_MODE 自动化接口与位图自测脚本
│   └── requirements.txt               # Python 依赖清单
└── firmware/
    └── smart_pen/
        ├── smart_pen.ino              # Seeed XIAO ESP32S3 Sense 原型固件
        └── config.h                   # Wi-Fi、PC IP、无冲突 GPIO 引脚与休眠参数配置
```

---

## 硬件 BOM 概览（单台原型约 ¥145–¥185）

| 模块 | 推荐型号 | 关键参数 | 预估单价 |
| :--- | :--- | :--- | :---: |
| 主控 + 摄像头 | Seeed Studio **XIAO ESP32S3 Sense** | 含 Sense 摄像头扩展板、Wi-Fi、8MB PSRAM | ¥90–¥100 |
| 内侧显示屏 | **0.96" IPS 160×80 SPI 模块** | ST7735S，建议带 PCB 转接板排针款 | ¥17.5 |
| 条形锂电池 | **3.7V 聚合物锂电**（如 `501240`） | 带保护板、宽 ≤12mm、厚 ≤6mm、≥1C | ¥4–¥8 |
| 镜头延长线（可选） | **OV2640/3660 24P 延长转接线** | 将原装摄像头引至笔身中段外侧 | ¥4.6 |
| 防掉电电容 | **470µF 10V 高频低阻电解电容** | `6×7mm` / `6×11mm`，防 Wi-Fi 浪涌重启 | ¥1.9 |
| 侧按微动开关 ×2 | **3×6×3.5mm 卧式带固定柱侧按** | 键 1 拍照唤醒 / 键 2 滚屏与切字号 | ¥1.1–¥1.9 |
| 3D 打印外壳 + 辅材 | 马克笔尺寸上下扣合双半壳 + 硅胶线/UV 胶 | `145×22×19mm`，预留排线槽与按键顶筋 | ¥25–¥40 |

> 完整淘宝参考链接、下单 SKU 避坑与无冲突引脚接线表见 [可行性报告与开发计划.md](./可行性报告与开发计划.md)。

---

## 快速开始

### 1. 预览 3D 结构与工作流演示
直接用任意现代浏览器打开 [ai-smart-pen-3d-demo.html](./ai-smart-pen-3d-demo.html)，无需联网或启动服务器：
- 拖拽旋转 / 滚轮缩放，拖动「结构拆解」查看内部布局，拖动「拍摄距离（5–18cm）」体验景深清晰度变化；
- 点击「按键 1」「按键 2」体验拍照上传、1-bit 位图回传、滚屏与字号切换。

### 2. 启动电脑端服务（支持无 GPU 离线联调）
```bash
cd pc_server
pip install -r requirements.txt

# 运行离线自测（校验 /health、/capture 与 /render 的 PENB 位图编码）
python test_server.py

# 离线模拟模式启动（Windows PowerShell）
$env:MOCK_MODE="1"; uvicorn server:app --host 0.0.0.0 --port 8000

# 接入本地 Ollama 视觉模型（或任意 OpenAI 兼容视觉 API）
$env:MOCK_MODE="0"
$env:VLM_BASE_URL="http://127.0.0.1:11434/v1"
$env:VLM_MODEL="qwen2.5vl:7b"
uvicorn server:app --host 0.0.0.0 --port 8000
```

### 3. 烧录笔端 ESP32-S3 固件
1. 打开 `firmware/smart_pen/config.h`，填写 `WIFI_SSID`、`WIFI_PASSWORD` 与电脑局域网 IP `PC_SERVER_HOST`。
2. 使用 Arduino IDE 选择开发板 **`XIAO_ESP32S3`**，开启 **`PSRAM: OPI PSRAM`**。
3. 安装库 `Adafruit GFX Library` 与 `Adafruit ST7735 and ST7789 Library`，编译并烧录 `firmware/smart_pen/smart_pen.ino`。

---

## 按键交互说明

- **按键 1（GPIO1 / D0）**：短按唤醒并抓拍上传（休眠状态下同步用于低电平唤醒）。
- **按键 2（GPIO2 / D1）**：
  - **短按**：向下滚动屏幕内容（本地移动 PSRAM 显存偏移，零网络延迟）；
  - **双击**：开启 / 关闭自动平滑滚屏；
  - **长按（≥0.65s）**：循环切换字号（`12px → 14px → 16px`），从电脑端缓存 `<50ms` 重排。
