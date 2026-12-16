# 像素点阵字体目录（已内置开源中文点阵字体）

本目录已内置开源免费（SIL OFL 1.1）简体中文像素点阵字体 **`fusion-pixel-12px-zh_hans.otf`**（Fusion Pixel 12px，许可证见 [LICENSE-fusion-pixel.txt](./LICENSE-fusion-pixel.txt)），`pc_server/server.py` 与安卓伴侣端 `android_app` 开箱即可清晰渲染中文，无需额外下载。

如需替换其他字体，可将字体文件放入本目录并保持以下任一优先文件名，或通过环境变量指定 `PEN_FONT_PATH=/path/to/your_pixel_font.ttf`：

- `fusion-pixel-12px-zh_hans.otf`（已内置，推荐）
- `ChillBitmap_16px.ttf`（寒蝉点阵体 16px）
- `BoutiqueBitmap9x9_1.9.ttf`（精品点阵体）
- `unifont.otf` 或 `unifont.ttf`（GNU Unifont）
