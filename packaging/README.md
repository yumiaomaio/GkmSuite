# 打包工程说明 (`packaging/`)

用于一键编译 `GkmCore/`（Release）与 `GuideWeb/`（交互式操作演示 `interactive-guide.html` 与文本手册 `使用说明.html`），并连同 `_GkmSuite/` 运行时依赖目录打包生成两个可解压即用的发行压缩包。

## 输出产物（位于 `packaging/dist/`，不进 Git）

1. **`GkmSuite-<version>.zip`**（标准版，不含 FFmpeg）
   ```text
   winmm.dll
   _GkmSuite/
   ├── USER_GUIDE.md
   ├── interactive-guide.html   # 交互式 3D 使用与操控指南（来自 GuideWeb/dist-guide/interactive-guide.html）
   ├── 使用说明.html             # USER_GUIDE.md 的排版版，浏览器直接阅读（来自 GuideWeb/dist-doc/）
   ├── ▓▒░COVENANT░▒▓.md
   ├── version.dll.bak          # 备选代理 DLL（若 winmm.dll 冲突可移至游戏根目录改回 version.dll）
   ├── libultrahdr/
   │   └── uhdr.dll             # Ultra HDR JPEG 编码库
   ├── plugins/
   │   └── README.md            # 外部插件目录与放置说明（Ctrl + F11）
   └── skills/
       └── hdr-photo-skill/     # HDR 原片抓拍与 Ultra HDR 探测/缩放指南及 AI Skill（SKILL.md / USER_GUIDE.md / uhdr_cli.py）
   ```

2. **`GkmSuite-<version>-ffmpeg.7z`**（完整版，LZMA2 `.7z` 压缩，附带 Live 录制所需的 FFmpeg 9.1 运行时、CLI 工具、`vgmstream-cli` 及 AI Skill）
   ```text
   winmm.dll
   _GkmSuite/
   ├── USER_GUIDE.md
   ├── interactive-guide.html
   ├── 使用说明.html
   ├── ▓▒░COVENANT░▒▓.md
   ├── version.dll.bak
   ├── libultrahdr/
   │   └── uhdr.dll
   ├── plugins/
   │   └── README.md
   ├── skills/
   │   ├── recorder-skill/      # 面向 AI Agent 的录制 Skill（SKILL.md / references/ / scripts/）
   │   └── hdr-photo-skill/     # HDR 原片抓拍与 Ultra HDR 探测/缩放指南及 AI Skill
   ├── vgmstream/
   │   ├── COPYING              # vgmstream 开源许可
   │   ├── README.md            # vgmstream r2117 版本与用法说明
   │   ├── vgmstream-cli.exe    # .fsb -> .wav 独立解码器（免 pip install pyvgmstream）
   │   └── *.dll                # vgmstream 配套解码库
   └── ffmpeg/
       ├── LICENSE              # FFmpeg GPL v3 许可文本
       ├── ffmpeg.exe
       ├── ffprobe.exe
       ├── avcodec-63.dll
       ├── avdevice-63.dll
       ├── avfilter-12.dll
       ├── avformat-63.dll
       ├── avutil-61.dll
       ├── swresample-7.dll     # avcodec-63.dll / CLI 依赖
       └── swscale-10.dll
   ```

> 注：包内**不预置** `config.json` 等配置文件，首次启动游戏后由插件按默认值运行并在需要时自动生成。

## 使用方法

```powershell
# 编译 Release DLL + 两个 HTML 指南并输出两个发行压缩包
python packaging\pack.py

# 指定版本号
python packaging\pack.py --version 2026.12.02

# 仅打包标准版（跳过 FFmpeg）
python packaging\pack.py --lite-only

# 复用已编译的 GkmCore/Release/*.dll 与 GuideWeb/dist-guide/interactive-guide.html，仅重新打包
python packaging\pack.py --skip-build

# 手动指定依赖路径
python packaging\pack.py --uhdr-dll <path\to\uhdr.dll> --ffmpeg-dir <path\to\ffmpeg\bin> --vgmstream-dir <path\to\vgmstream> --7z <path\to\7z.exe> --guide-html <path\to\interactive-guide.html> --doc-html <path\to\使用说明.html>
```

> `使用说明.html` 由 `GuideWeb` 的 `npm run build:doc` 从 `doc/USER_GUIDE.md` 渲染生成（markdown-it + 内联 CSS 单文件）；`--skip-build` 时直接复用 `GuideWeb/dist-doc/使用说明.html`，`--no-guide` 可一并排除 `USER_GUIDE.md`、`interactive-guide.html` 与 `使用说明.html`。
