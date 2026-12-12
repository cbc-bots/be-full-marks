# be-full-marks · AI 视觉智能笔（V3 终版：OV5640 自动对焦 + 袖内 3.7V 直连 + 可打印 STL 外壳）

一支便携 DIY AI 视觉学习智能笔的完整工程方案、代码与可直接 3D 打印的外壳模型包，现已定型至 **V3 终版**：
- **OV5640 AF 自动对焦（5MP + VCM，`8.5×8.5×7mm`）**：砍掉滞后手抖的实时取景框，按键 1 短按自动合焦抓拍（`10cm–∞`，近拍单题 / 抬高 25cm 拍多题均清晰），长按切换 `UXGA / 5MP`；拍完先拷 PSRAM 并立即释放 VCM + `0x3008` 软待机（`<5mA`）。
- **袖内超薄 3.7V 直连供电（砍掉 MT3608 升压与 SS14）**：`603450` 1200mAh 超薄锂电 + 纯 `Type-C TP4056` 1A 充电保护板 + `OUT+` 物理总开关 + 4 段电量灯 + 袖口 `JST-PH 2.0` 防反接快拆 + `22–25cm` `24AWG` 超软硅胶线直连 XIAO `BAT+/BAT-`，关机可 1A 快充、零漏电、零飙压烧板风险。
- **现成 4 个可打印 3D 外壳模型（`cad/*.stl`）**：笔壳 `135×25.5×21mm`（PETG/耐温树脂，M2 螺丝可拆盖）+ 并排超薄袖内盒 `82×40×10.5mm`（集成 20mm 魔术贴腕带环），全部 100% 封闭流形且已平放免支撑，直接上传三维猴即可打印。
- **手机 2.4GHz 热点直连国内视觉大模型（零云服务器、无 VPN）**：安卓 Termux 跑 `pc_server/server.py`，自动旋正、锐化限宽 `≤2048px` 直连通义千问 `Qwen-VL-Plus/Max` 或豆包视觉，输出 `16px` 无抗锯齿点阵 `PENB` 位图流，笔端按 `3×(font_size+2)` 整行对齐翻页。

> 完整淘宝实查 BOM 链接、分阶段预算（整机实查约 **¥179–¥206**，Phase 1 三大件 **¥127–¥135**）、接线防呆与 2 周验收计划见 **[《V3改进报告与新采购方案.md》](./V3改进报告与新采购方案.md)**。

---

## 仓库目录结构

```text
be-full-marks/
├── README.md                          # V3 项目总览与快速开始
├── V3改进报告与新采购方案.md           # V3 终版方案、淘宝实查链接、精确预算与验收门控（主文档）
├── cad/
│   ├── README_PRINT.md                # 嘉立创三维猴 / FDM 切片下单参数与配套螺丝清单
│   ├── generate_v3_stl.mjs            # 参数化流形 STL 生成脚本（卡尺微调后 0.5s 重出全部模型）
│   ├── v3_pen_bottom_shell.stl        # 笔体下壳 (135×25.5×10.5mm, OV5640镜头窗+S型卡槽+天线净空)
│   ├── v3_pen_top_shell.stl           # 笔体上壳 (135×25.5×10.5mm, 窄屏窗+对准刻槽+按键顶筋)
│   ├── v3_sleeve_pod_base.stl         # 袖内超薄盒底座 (并排布局 90×40×8.5mm 含腕带穿环)
│   └── v3_sleeve_pod_lid.stl          # 袖内超薄盒顶盖 (82×40×3.0mm 含4段电量灯视窗)
├── firmware/
│   └── smart_pen/
│       ├── smart_pen.ino              # V3 固件 (OV5640 AF+秒待机、UXGA/5MP切换、整行翻页、80MHz L1待机)
│       └── config.h                   # WiFiMulti、gatewayIP自动发现与无冲突 GPIO 引脚配置
├── pc_server/
│   ├── server.py                      # V3 异步服务端 (5MP锐化限宽、国内API直连、点阵字体检测、4000px PENB)
│   ├── test_server.py                 # 离线 MOCK_MODE 自动化自测脚本
│   ├── requirements.txt               # Python 依赖清单
│   └── fonts/README.md                # 开源点阵字体放置说明
├── ai-smart-pen-v2-3d-demo.html       # 交互式 3D 结构演示网页（离线单文件）
├── V2改进报告与新采购方案.md           # [历史归档] V2 演进记录
├── 可行性报告与开发计划.md             # [历史归档] V1 初版报告
└── ai-smart-pen-3d-demo.html          # [历史归档] V1 3D 演示页面
```

---

## V3 实查预算概览（整机约 ¥179 – ¥206）

| 阶段 | 核心器件 | 实查预算 |
| :--- | :--- | :---: |
| **Phase 1 先买验证** | XIAO ESP32S3 Sense (¥90) + OV5640 AF 24P 50mm 排线 (¥31–¥33) + 窄版成品 0.96" IPS ≤14mm (¥4.5–¥8) | **¥127 – ¥135** |
| **Phase 2 袖内 3.7V 供电盒** | 603450 1200mAh (¥6.3–¥8.9) + 纯 Type-C TP4056 (¥0.6–¥1.8) + 4段电量灯/开关 + PH2.0 快拆 + 24AWG 硅胶线 + 微动/470µF | **¥22 – ¥26** |
| **Phase 3 3D 打印外壳与辅材** | 上传 `cad/*.stl` 打印黑色 PETG / 耐高温树脂（总计 35.7 cm³）+ M2×8 螺丝/20mm 腕带/细线 | **¥30 – ¥45** |
| **整机合计** | — | **¥179 – ¥206** |

> 完整淘宝链接与 SKU 核对要点见 [V3改进报告与新采购方案.md](./V3改进报告与新采购方案.md#42-v3-淘宝实查采购明细与精确预算整机约-179--206)。

---

## 快速开始

### 1. 手机 Termux / PC 启动服务端（国内直连，无需 VPN）
```bash
cd pc_server
pip install -r requirements.txt

# 离线自测（校验 5MP 预处理、自动旋正与 PENB 位图编码）
python test_server.py

# 接入阿里云通义千问 Qwen-VL-Plus（或替换为豆包 1.5 Vision Pro）
export VLM_BASE_URL="https://dashscope.aliyuncs.com/compatible-mode/v1"
export VLM_API_KEY="sk-your-key"
export VLM_MODEL="qwen-vl-plus"
uvicorn server:app --host 0.0.0.0 --port 8000
```
访问 `http://<IP>:8000/health` 确认 `"cjk_font_ready": true` 即可（安卓 Termux 推荐放入 `pc_server/fonts/ChillBitmap_16px.ttf`）。

### 2. 烧录 V3 固件
1. **安全规范**：插 USB-C 烧录前务必拔开袖口 `JST-PH 2.0` 插头或关掉袖盒物理总开关。
2. 编辑 `firmware/smart_pen/config.h` 填入手机 2.4GHz 热点账号密码（默认自动用 `WiFi.gatewayIP()` 定位手机）。
3. Arduino IDE 选 **`XIAO_ESP32S3`** + **`PSRAM: OPI PSRAM`**，安装 `Adafruit GFX`、`Adafruit ST7735` 与 `ESP32_OV5640_AF` 库后烧录 `firmware/smart_pen/smart_pen.ino`。

### 3. 3D 打印外壳
将 `cad/` 目录下的 4 个 `.stl` 文件直接上传至嘉立创三维猴，选**黑色耐高温树脂或 PETG**（免支撑）；收到实体器件后如需按卡尺微调尺寸，修改 `cad/generate_v3_stl.mjs` 并运行 `node cad/generate_v3_stl.mjs` 即可重新生成并校验流形。
