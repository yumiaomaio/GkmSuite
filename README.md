# GkmSuite

《学園アイドルマスター》（学マス / Gakumas）PC 端横屏适配与画质增强插件。

## 安装与使用

前往 [Releases](https://github.com/yumiaomaio/GkmSuite/releases) 下载发布压缩包，**将压缩包内容整个解压到游戏根目录**（即 `gakumas.exe` 所在目录，包含 `winmm.dll` 与 `_GkmSuite/` 文件夹）即可直接运行。

- 详细操作、快捷键、配置说明与常见问题请查阅：[用户使用指南 (USER_GUIDE.md)](GkmCore/packages/Skills/USER_GUIDE.md)

## 仓库结构

- `GkmCore/`：核心工程源码（C++23 / CMake）
- `packaging/`：Release 打包脚本与 `_GkmSuite/` 运行时目录打包工程（详见 [packaging/README.md](packaging/README.md)）
- `GkmCore/packages/Skills/USER_GUIDE.md`：用户安装与操作手册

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
