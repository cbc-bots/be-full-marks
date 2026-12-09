# be-full-marks · AI 视觉智能笔（V2 分体供电 + 手机热点直连云端方案）

一支**马克笔尺寸**（约 `130 × 24 × 20 mm`）的 DIY AI 视觉学习智能笔完整原型设计与工程验证包，现已全面升级至 **V2 方案**：
- **分体供电（10cm 超软延长线）**：电池、1A 快充、4 段电量灯、物理总开关与 `470µF` 电容移至桌边/手腕旁的外置 5V 电源盒（`55×35×16mm`），笔体经 `10cm` `22–24AWG` 超软硅胶线供电，笔尾 `45mm` 全空专放 `U.FL` 贴片天线；
- **手机 2.4GHz 热点直连云端视觉 API（零云服务器）**：笔端通过 `WiFi.gatewayIP()` 自动定位随身安卓手机本地 HTTP 服务，手机用 4G/5G 调用云端视觉大模型，并将全页多题解答渲染为 **16px 开源像素点阵 `PENB` 1-bit 位图流**回传；
- **告别盲拍与发烫**：换用一体长排线可调焦 **OV3660**（写寄存器 `0x3008` 软待机 `<5mA`）；按键 1 支持 **「按住 ≥0.3s 屏幕实时取景、松手高清抓拍」**，一次拍下 A4 全页多题按 `[1][2][3]` 紧凑输出。

> 完整淘宝实查 BOM 链接、分阶段预算（单台原型总预算 **¥170–¥200**，首期验证三大件仅 **¥116–¥128**）、接线防呆与 2 周验收计划，请直接查阅 **[《V2改进报告与新采购方案.md》](./V2改进报告与新采购方案.md)**（V1 原始方案保留在 [可行性报告与开发计划.md](./可行性报告与开发计划.md) 供对照）。

---

## 系统架构（V2）

```mermaid
flowchart LR
    subgraph Pod["外置 5V 电源盒 (~55×35×16mm，平放桌边)"]
        BAT["3.7V 1200–2000mAh 软包锂电\n+ 4段LED电量板"] --> SW["物理拨动总开关"]
        SW --> BOOST["TP4056 + MT3608\n常开型 5V 充放电一体板\n+ 470µF 电容"]
    end

    subgraph Pen["马克笔主体 (~130×24×20mm)"]
        DIODE["SS14 防倒灌\n+ 100µF 贴片退耦"] --> MCU["XIAO ESP32S3 Sense\n(Wi-Fi 11dBm + 8MB PSRAM)"]
        CAM["一体 75mm 长排线 OV3660\n(68°锁焦12cm, 0x3008软待机<5mA)"] --> MCU
        MCU --> LCD["内侧窄版 0.96寸 IPS\n(160×80 SPI, 宽≤14mm)"]
        BTN["按键1: 按住取景/松手拍\n按键2: 64px翻页/字号"] --> MCU
        ANT["笔尾45mm净空: U.FL FPC天线"] <--> MCU
    end

    subgraph Phone["随身安卓手机 (Termux / 前台App，零云服务器)"]
        HTTP["本地 HTTP Server\n0.0.0.0:8000"] --> RENDER["自动旋正 + 全页多题Prompt\n16px点阵 PENB位图 (≤4000px)"]
    end

    subgraph Cloud["云端视觉大模型 API"]
        VLM["Qwen-VL / Gemini / GPT-4o\n(4G/5G 直连, 1.5–3s)"]
    end

    BOOST -- "10cm 22–24AWG 超软硅胶线 (5V / GND)" --> DIODE
    MCU -- "手机 2.4GHz 热点\n自动访问 WiFi.gatewayIP()" --> HTTP
    RENDER -- "PENB 二进制流 (~10–60KB, <0.1s)" --> MCU
    HTTP <-- "手机 4G/5G HTTPS" --> VLM
```

---

## 仓库目录结构

```text
be-full-marks/
├── README.md                          # V2 项目总览与快速上手说明
├── V2改进报告与新采购方案.md           # V2 完整方案、淘宝实查 BOM 链接、预算与 2 周落地计划（主文档）
├── ai-smart-pen-v2-3d-demo.html       # V2 离线 3D 交互演示（10cm 硅胶线 + 电源盒 + 实时取景 + 一元硬币参照）
├── pc_server/
│   ├── server.py                      # V2 异步服务端（支持安卓 Termux/PC、自动旋正、全页多题、4000px 无抗锯齿点阵）
│   ├── test_server.py                 # 离线 MOCK_MODE 自动化自测脚本
│   └── requirements.txt               # Python 依赖清单
├── firmware/
│   └── smart_pen/
│       ├── smart_pen.ino              # V2 固件（OV3660软待机、gatewayIP自动发现、按住实时取景、64px翻页、两级省电）
│       └── config.h                   # WiFiMulti、无冲突 GPIO 引脚与休眠参数配置
├── 可行性报告与开发计划.md             # [历史归档] V1 初版报告（供复查对照）
└── ai-smart-pen-3d-demo.html          # [历史归档] V1 3D 演示页面
```

---

## V2 硬件预算概览（淘宝实查，整机约 ¥170–¥200）

| 阶段 | 采购内容 | 预估小计 |
| :--- | :--- | :---: |
| **Phase 1 先买验证** | XIAO ESP32S3 Sense (¥90) + 一体 75mm OV3660 (¥19–¥22) + 窄版 0.96" IPS 160×80 (¥4–¥18) | **¥116 – ¥128** |
| **Phase 2 电源盒与线材** | 603450 1200mAh / 103450 2000mAh 锂电 (¥9) + TP4056/MT3608 常开 5V 板 (¥2) + 4段电量灯 (¥4) + 10cm 22AWG 硅胶线/总开关/SS14/电容 (¥9–¥12) | **¥24 – ¥27** |
| **Phase 3 外壳与辅材** | 3D 打印笔壳（`130×24×20mm`）+ 电源盒壳（`55×35×16mm`）+ 笔内细线/UV 锁焦胶/螺丝 | **¥30 – ¥45** |
| **整机合计** | — | **¥170 – ¥200** |

> 完整淘宝链接与逐项 SKU 避坑清单见 [V2改进报告与新采购方案.md](./V2改进报告与新采购方案.md#42-v2-完整淘宝采购清单与预算实查参考价整机约-170--206)。

---

## 快速开始

### 1. 预览 V2 立体结构与交互演示
直接用浏览器打开 [ai-smart-pen-v2-3d-demo.html](./ai-smart-pen-v2-3d-demo.html)（零依赖离线运行）：
- 可体验 **10cm 笔外延长线 + 外置 5V 电源盒（物理开关/4 段电量灯）**、双体结构拆解、1:1 一元硬币大小对比；
- **按住「按键 1」≥0.3 秒**体验内侧屏实时取景与十字准星，松手自动演示全页多题识别回显。

### 2. 启动手机 Termux / PC 服务端
```bash
cd pc_server
pip install -r requirements.txt

# 离线自测（校验 /health、/capture 自动旋正与 /render 16px 点阵编码）
python test_server.py

# 离线模拟模式启动（用于裸板联调通信与显示）
# Linux / Android Termux:
MOCK_MODE=1 uvicorn server:app --host 0.0.0.0 --port 8000

# 接入云端视觉 API（如通义千问 Qwen-VL / Gemini OpenAI 兼容接口）
VLM_BASE_URL=https://dashscope.aliyuncs.com/compatible-mode/v1 \
VLM_API_KEY=sk-xxx VLM_MODEL=qwen-vl-max \
uvicorn server:app --host 0.0.0.0 --port 8000
```

### 3. 烧录笔端 V2 固件
1. **烧录安全提示**：插 USB-C 连电脑烧录前，**务必先关闭外置电源盒物理总开关**。
2. 编辑 `firmware/smart_pen/config.h`，在 `WIFI_LIST` 中填入你的手机 2.4GHz 热点名称与密码（默认启用 `USE_GATEWAY_IP = true`，自动定位手机网关 IP 免填地址）。
3. Arduino IDE 选择 **`XIAO_ESP32S3`**、开启 **`PSRAM: OPI PSRAM`**，安装 `Adafruit GFX Library` 与 `Adafruit ST7735 and ST7789 Library` 后烧录 `firmware/smart_pen/smart_pen.ino`。

---

## V2 按键与省电行为

- **按键 1（GPIO1 / D0）**：
  - 灭屏态按下：仅 0 秒亮屏唤醒（防误拍，需松开后再按才抓拍）；
  - 亮屏短按（`<0.3s`）：直接 UXGA 快拍；
  - 亮屏按住（`≥0.3s`）：屏幕显示 `QQVGA` 实时灰度取景与绿色十字准星，**松手即抓拍上传**。
- **按键 2（GPIO2 / D1）**：
  - 灭屏态按下：仅亮屏复看上次多题答案（不消耗流量）；
  - 短按：整屏翻页（`64px` 步长，保留 1 行重叠，右侧 `2px` 绿色进度条）；
  - 双击：自动平滑滚屏开/关；
  - 长按（`≥0.65s`）：循环切字号（`16px → 12px → 14px`，手机缓存 `<50ms` 重排）。
- **两级省电**：60 秒无操作进入一级待机（LCD `SLPIN` + `OV3660` 软待机 `<5mA` + Wi-Fi `Modem-Sleep`，`~25mA` 且 0 秒唤醒）；6 分钟无操作先优雅停止 Wi-Fi 再进入二级 `Light-Sleep`。
