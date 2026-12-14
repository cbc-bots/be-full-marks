请将任意一款开源中文像素点阵字体（.ttf / .otf）放入此目录，例如：
- ChillBitmap_16px.ttf（寒蝉点阵体 16px，推荐）
- BoutiqueBitmap9x9_1.9.ttf（精品点阵体）
- unifont.otf / unifont.ttf（GNU Unifont）

server.py 启动时会自动优先加载此目录内的字体文件，访问 GET /health 可确认 font_path 是否已命中（避免安卓 Termux 找不到中文字体导致方块乱码）。
