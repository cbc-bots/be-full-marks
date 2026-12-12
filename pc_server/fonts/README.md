# 像素点阵字体目录（供安卓 Termux / PC 服务端优先加载）

将任意一款开源中文点阵字体放入本目录并保持以下任一文件名，`pc_server/server.py` 启动后会自动优先加载（并在 `GET /health` 的 `font_path` 字段确认命中）：

- `ChillBitmap_16px.ttf`（寒蝉点阵体 16px，推荐）
- `BoutiqueBitmap9x9_1.9.ttf`（精品点阵体）
- `unifont.otf` 或 `unifont.ttf`（GNU Unifont，涵盖中英文及常见数学符号）

也可通过环境变量指定自定义路径：`PEN_FONT_PATH=/path/to/your_pixel_font.ttf`。
