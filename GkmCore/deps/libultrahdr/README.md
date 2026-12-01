# libultrahdr（Ultra HDR 导出依赖）

`hdr_photo` 的 `*_ultrahdr.jpg` 导出依赖 Google 的
[libultrahdr](https://github.com/google/libultrahdr) 运行时库。这个目录只保留**编译期头文件**，
DLL 不进 git（`.gitignore`: `deps/libultrahdr/*.dll`），需要使用者自行构建或获取。

## 目录内容

| 文件 | 是否进 git | 说明 |
|---|---|---|
| `ultrahdr_api.h` | ✅ | 公开头文件，版本须与运行时 DLL 匹配 |
| `README.md` | ✅ | 本文件 |
| `uhdr.dll` | ❌ | x64 运行时库，需自行放置 |

## 需要什么样的 DLL

| 要求 | 值 |
|---|---|
| 架构 | x64 |
| 导出 | 44 个 C 函数（`uhdr_*` + `is_uhdr_image`），无 C++ 修饰名 |
| 元数据 | **同时写 `hdrgm` XMP 和 ISO 21496-1 APP2**（见下表两个编译开关） |
| 容器 | 只需 JPEG（`UHDR_ENABLE_HEIF` 可关） |
| 依赖 | 静态链接 libjpeg-turbo，不需要额外的 jpeg.dll |

## 构建方式

### 方式 1：使用仓库内的构建工程（推荐）

```powershell
cd tools\thirdparty\libultrahdr
cmd /c deps\build-libjpeg.cmd      # 首次：编译 libjpeg-turbo 静态库到 deps\install
cmd /c run-build.cmd               # 构建 libultrahdr，产物在 build\
copy build\uhdr.dll ..\..\..\deps\libultrahdr\uhdr.dll
```

详细说明（版本、编译开关、`\U` 转义坑、为什么用 NMake）见
[`tools/thirdparty/libultrahdr/BUILD.md`](../../tools/thirdparty/libultrahdr/BUILD.md)。

### 方式 2：自行从上游构建

```powershell
git clone https://github.com/google/libultrahdr.git
cd libultrahdr
cmake -S . -B build -G "NMake Makefiles" `
      -DCMAKE_BUILD_TYPE=Release `
      -DBUILD_SHARED_LIBS=ON `
      -DUHDR_BUILD_DEPS=ON `        # 让上游自己拉 libjpeg-turbo
      -DUHDR_WRITE_XMP=ON `
      -DUHDR_WRITE_ISO=ON
cmake --build build
```

注意：

- `UHDR_WRITE_XMP` / `UHDR_WRITE_ISO` 是**编译期**开关，不是运行时参数，关掉对应元数据就没了；
- 若用 CMake 4.x，上游部分依赖的 `cmake_minimum_required` 太旧，需要
  `-DCMAKE_POLICY_VERSION_MINIMUM=3.5`；
- libjpeg-turbo 的 `WITH_SIMD` 需要 NASM，没有就设 `-DWITH_SIMD=OFF`；
- 上游 CMake 在拼接 `JPEG_LIBRARY` 路径时会把反斜杠当转义（`\Users` → `\U` 报错），
  传路径时用正斜杠。

## 部署

把 `uhdr.dll` 放到 `winmm.dll` 同目录（通常是 `<游戏目录>\uhdr.dll`）：

```
<game>\winmm.dll
<game>\uhdr.dll
```

加载顺序见 [`uhdr_loader.hpp`](../../src/features/hdr_photo/uhdr_loader.hpp)：

1. `<模块目录>\uhdr.dll`
2. `<模块目录>\<CONFIG_DIR>\libultrahdr\uhdr.dll`
3. 系统默认搜索路径

## 缺失时的行为

DLL 不存在不会阻止 Mod 注入，只有 Ultra HDR 导出被禁用，日志里会有一条：

```
[uhdr] uhdr.dll not found (err=126), Ultra HDR export disabled
```

`hdr_photo_format` 设为 3/4 时该次抓图不会产出 `*_ultrahdr.jpg`，PNG/EXR 导出照常。

## 版本对应

| 组件 | 版本 |
|---|---|
| `ultrahdr_api.h`（本目录） | 对应 libultrahdr **v2.0.2** |
| `uhdr.dll` | 必须与上面同版本构建 |

升级时请**同时**替换头文件与 DLL；只换其中一个可能导致结构体布局不匹配而崩溃。

## 自检

```powershell
# 用 libultrahdr 自带的示例程序反解一张产物（输出尺寸应为 w*h*4）
ultrahdr_app.exe -m 1 -j <hdr.jpg> -o 3 -O 3 -z sdr.raw

# 或检查 DLL 导出数量（应为 44）
dumpbin /exports uhdr.dll | find /c "uhdr_"
```

在 Mod 侧，`WriteUltraHdrJpeg()` 编码完成后会调用 `is_uhdr_image()` 做结构自检，
成功时日志为 `[hdr_photo] Ultra HDR stream check: ok (N bytes)`。
