# GkmSuite

《学園アイドルマスター》（学マス / Gakumas）PC 端横屏与画质增强插件，提供横屏/超宽屏适配、渲染画质与帧率调节、Live 播放控制与全景合成、Live 原装音频导出与逐帧录制、3D 自由摄影飞控及 HDR 原片抓拍等功能。

## 安装与使用

前往 [Releases](https://github.com/yumiaomaio/GkmSuite/releases) 按需下载对应压缩包，**将内容整个解压到游戏根目录**（即 `gakumas.exe` 所在目录，包含 `winmm.dll` 与 `_GkmSuite/` 文件夹）即可直接运行：

- **标准版（`GkmSuite-<version>.zip`）**：含核心插件、交互式指南 `interactive-guide.html` 与 `Ultra HDR` 编码库。
- **完整录制版（`GkmSuite-<version>-ffmpeg.7z`）**：在标准版基础上额外内置 FFmpeg 9.1 运行时/CLI、`vgmstream-cli` 与 Live 录制指引。

> [!TIP]
> 解压后可直接用浏览器打开 `_GkmSuite/interactive-guide.html` 查看交互式 3D 使用与快捷键指南；完整配置说明与常见问题请查阅：[用户使用指南 (USER_GUIDE.md)](doc/USER_GUIDE.md)（文档与 FAQ 可能会在仓库内独立更新，不一定每次伴随新 Release，请以 GitHub 在线版为准）。

## 仓库结构

- `GkmCore/`：核心工程源码（C++23 / CMake，含通用插件宿主 C ABI v1 头文件 `include/gkm_plugin/abi.h`）
- `doc/`：在线参考文档（`USER_GUIDE.md` 随包打包）
- `notice.json`：远程启动公告配置
- `packaging/`：Release 打包脚本与 `_GkmSuite/` 运行时目录打包工程（详见 [packaging/README.md](packaging/README.md)）
- `▓▒░COVENANT░▒▓.md`：使用约定与免责声明（详见 [▓▒░COVENANT░▒▓.md](▓▒░COVENANT░▒▓.md)）

## 从源码构建

### 环境要求

- Windows 11 (x64)
- Visual Studio 2026（MSVC，`C++23` / `/std:c++latest`）
- Windows 11 SDK （含 `fxc.exe`，用于编译录制子系统 HLSL 着色器，Visual Studio勾选c++开发）
- CMake 3.20+

### 编译步骤

```powershell
cmake -S GkmCore -B build -DGKMHOOK_ENABLE_DBG=OFF -DGKMHOOK_ENABLE_RECORDER=ON
cmake --build build --config Release --target winmm version --parallel
```

构建完成后，目标 DLL 输出在 `GkmCore/Release/winmm.dll`（主选）与 `GkmCore/Release/version.dll`（备选）。

> [!NOTE]
> - 默认开启录制子系统（`GKMHOOK_ENABLE_RECORDER=ON`），编译期无需额外 FFmpeg 运行时 DLL；若不需要录制功能，可传 `-DGKMHOOK_ENABLE_RECORDER=OFF` 关闭。
> - `Ultra HDR JPEG` 导出依赖可选运行时库 `uhdr.dll`（详见 [GkmCore/deps/libultrahdr/README.md](GkmCore/deps/libultrahdr/README.md)）；缺失时将自动回退导出为 `HDR PQ PNG`。
