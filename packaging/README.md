# 打包工程说明 (`packaging/`)

用于一键编译 `GkmCore/`（Release）与 `GuideWeb/`（交互式使用指南 `guide.html`），并连同 `_GkmSuite/` 运行时依赖目录打包生成两个可解压即用的发行压缩包。

## 输出产物（位于 `packaging/dist/`，不进 Git）

1. **`GkmSuite-<version>.zip`**（标准版，不含 FFmpeg）
   ```text
   winmm.dll
   _GkmSuite/
   ├── USER_GUIDE.md
   ├── guide.html               # 交互式 3D 使用与操控指南（来自 GuideWeb/dist-guide/guide.html）
   ├── ▓▒░COVENANT░▒▓.md
   ├── version.dll.bak          # 备选代理 DLL（若 winmm.dll 冲突可移至游戏根目录改回 version.dll）
   └── libultrahdr/
       └── uhdr.dll             # Ultra HDR JPEG 编码库
   ```

2. **`GkmSuite-<version>-ffmpeg.zip`**（完整版，附带 Live 录制所需的 FFmpeg 9.1 运行时）
   ```text
   winmm.dll
   _GkmSuite/
   ├── USER_GUIDE.md
   ├── guide.html
   ├── ▓▒░COVENANT░▒▓.md
   ├── version.dll.bak
   ├── libultrahdr/
   │   └── uhdr.dll
   └── ffmpeg/
       ├── avcodec-63.dll
       ├── avformat-63.dll
       ├── avutil-61.dll
       ├── swresample-7.dll     # avcodec-63.dll 的直接依赖
       └── swscale-10.dll
   ```

> 注：包内**不预置** `config.json` 等配置文件，首次启动游戏后由插件按默认值运行并在需要时自动生成。

## 使用方法

```powershell
# 编译 Release DLL + guide.html 并输出两个发行压缩包
python packaging\pack.py

# 指定版本号
python packaging\pack.py --version 2026.12.02

# 仅打包标准版（跳过 FFmpeg）
python packaging\pack.py --lite-only

# 复用已编译的 GkmCore/Release/*.dll 与 GuideWeb/dist-guide/guide.html，仅重新打包
python packaging\pack.py --skip-build

# 手动指定依赖路径
python packaging\pack.py --uhdr-dll <path\to\uhdr.dll> --ffmpeg-dir <path\to\ffmpeg\bin> --guide-html <path\to\guide.html>
```
