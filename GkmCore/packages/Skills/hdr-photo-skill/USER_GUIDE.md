# HDR 原片抓拍与图像处理使用指南

本文档面向普通玩家与后期爱好者，介绍 **GkmSuite** 中 HDR 原片抓拍的原理、日常使用方法、各导出格式的色域与处理流程，以及如何利用本目录下的 [uhdr_cli.py](./uhdr_cli.py) 或专业修图软件进行后续处理。

> [!NOTE]
> 同目录下的 [SKILL.md](./SKILL.md) 是面向 AI Agent 的操作规范文件；如果你使用支持 Skill 的 AI 助手，也可以直接加载 [SKILL.md](./SKILL.md) 让它帮你自动探测、批量缩图和转换格式。

---

## 1. 简单原理：抓拍到的是什么？

在 Unity URP（VLSRP）渲染管线中，游戏 3D 场景的光照、Bloom 泛光、柔光扩散（Diffusion）和游戏内调色，都会先在一张 **URP HDR 线性浮点渲染/光照纹理** 中计算（游戏内部格式为 `R11G11B10_FLOAT`，色域为 **Linear Rec.709 / BT.709** —— 即三原色与 sRGB 相同，但数值表示未经伽马弯曲的**线性光强度**，`1.0` 为参考白点，高光亮度可远超 `1.0`）。

在游戏把这张 HDR 纹理截断成普通的 8-bit 屏幕画面、并叠加上界面 UI 与水印之前，插件会在 `UberPost` 阶段把它单独重放拷贝进一块 **16-bit 半浮点纹理（`ARGBHalf` / `R16G16B16A16_FLOAT`）** 中异步导出。即使游戏内画质未设「最高」而走了 FSR 缩放路径，插件也会自动剥离其非线性编码，确保拿到的是**纯正、无 UI/水印的 Linear Rec.709 HDR 原片**。

---

## 2. 日常使用方法

> [!IMPORTANT]
> **仅支持 Direct3D 11**：请使用游戏默认的 Direct3D 11 启动。如果添加了 `-force-d3d12` 参数启动，HDR 抓拍功能不可用（按 `F11` 会弹出提示，快门同步会自动跳过）。

### 2.1 两种抓拍触发方式

| 触发方式 | 适用场景 | 提示与开关说明 | 文件名触发标记 |
|---|---|---|---|
| **`F11` 手动抓拍** | **任意 3D 场景**（大厅、3D 剧情、3D 摄影、Live 演出等） | **不受**配置中心「快门同步」开关影响；保存成功或失败均会在右上角弹出 HDR 提示条 | `f11` |
| **快门同步抓拍**（默认关闭） | **Live 拍照** 或 **3D 摄影** 中按下快门（点击快门按钮或按 `Space`） | 在 `Ctrl + F12` 配置中心开关 **`快门同步导出 HDR 原片`**（实时生效）；为不遮挡游戏内拍照预览，正常保存**不弹提示条** | Live 为 `live`；3D 摄影等非 Live 为 `photo` |

### 2.2 输出位置、命名与分辨率
- **保存目录**：游戏根目录下的 `_GkmSuite/hdr_photos/`
- **文件命名**：`<YYYYMMDD>_<HHMMSS>_<毫秒>_<f11|live|photo>_<宽>x<高>_<格式后缀>`
  - 示例：`20261202_092400_770_f11_3620x2036_ultrahdr.jpg`
- **分辨率与画幅**：
  - 分辨率等于当前 3D 主相机的实际渲染分辨率（随当前窗口/横屏模式和插件超采样倍率变化）。
  - Live 拍照面板中的 2D 裁切比例或分辨率上限只影响游戏自带的 8-bit 照片，**不会裁剪或缩小** HDR 原片。
  - 导出画面中**不包含**游戏 UI、拍照边框或水印。

---

## 3. 导出的图片是什么格式、经过了什么处理？

按 **`Ctrl + F12`** 打开配置中心，可在 **「HDR 原片导出格式」** 中实时切换以下选项。所有格式都源自同一份 **Linear Rec.709（BT.709）16-bit 半浮点** URP HDR 缓冲：

### 3.1 单一格式对比

| 格式选项 | 文件后缀 | 内部处理与转换流程 | 特点与适用场景 |
|---|---|---|---|
| **仅 Ultra HDR JPEG**（默认） | `*_ultrahdr.jpg` | ① 将原始 Linear Rec.709 数据按 `[0, 1]` 裁切并做 sRGB 伽马编码，生成兼容普通设备的 **8-bit sRGB（BT.709）JPEG 底图**；<br>② 同时将完整 Linear Rec.709 HDR 缓冲交由 `_GkmSuite/libultrahdr/uhdr.dll` 计算**多通道增益图（Gain Map，最高 `16×` 线性增益，JPEG 质量 `95`）**，合并封装在同一张 JPEG 中。<br>*注：若缺失 `uhdr.dll`，仅选此项时会自动回退保存为 `HDR PQ PNG`。* | **分享与兼容性最好**：普通屏幕、看图软件或社交平台能直接看到正常的 SDR 底图；支持 Ultra HDR 的浏览器、手机相册或 HDR 显示器则会自动读出 Gain Map 提亮高光。但因为底图做了 `[0, 1]` 裁切且为 JPEG 有损压缩，画质上限与色彩观感不如另两种无损格式。 |
| **仅 HDR PQ PNG** | `*_hdr_pq.png` | ① 以 `1.0 = 203 nits` 为参考白点，通过色域矩阵将 **Linear Rec.709** 转换到 **Rec.2020** 广色域；<br>② 对超过 `9000 nits` 的极亮高光做等比保护压缩（平滑收束在 `10000 nits` 内，避免单通道截断偏色）；<br>③ 按 **ST.2084 PQ** 曲线无损编码为 **16-bit/通道（48bpp RGB）PNG**，并写入标准 `cICP`（Rec.2020 + ST.2084 PQ + Full Range）与 `cLLI`（MaxCLL / MaxFALL）HDR 元数据块。 | **标准无损 HDR 成品**：文件体积适中且保留完整高光动态范围与 Rec.2020 元数据，开启系统 HDR 后可直接用支持的看图器或浏览器观赏。 |
| **仅 Linear EXR** | `*_linear.exr` | **不做任何色域转换、亮度裁切或曲线编码**，直接将中转的 **16-bit 半浮点（HALF）Linear Rec.709** 三通道像素无压缩写入 OpenEXR v2 文件（通道顺序 `B/G/R`）。 | **最原始的数字底片**：完整保留全部线性光照数值（最高可达 FP16 上限）；由于未套显示曲线且 EXR 文件头不带额外色域标签，直接用普通看图软件打开会偏暗/发灰，专为专业后期软件准备。 |

### 3.2 组合导出选项
- **`PNG + EXR 两者`**：同时导出 `*_hdr_pq.png` 与 `*_linear.exr`。
- **`PNG + EXR + Ultra HDR`**：同时导出全部三种格式（若缺少 `uhdr.dll`，会跳过 Ultra HDR，照常写出 PNG 与 EXR）。

---

## 4. 后续的图像处理可以怎么做？

### 4.1 日常看图与常见疑问
- **为什么打开 `Linear EXR` 或 `HDR PQ PNG` 觉得发灰、偏暗？**
  - `Linear EXR` 是纯线性光数据，`HDR PQ PNG` 使用了 ST.2084 PQ 对数传输曲线，两者在**不支持 HDR 色彩管理的普通看图软件**中都会发灰发暗。
  - 查看 `HDR PQ PNG`：请先开启 Windows 系统的 **HDR 显示**，并使用支持 `cICP` HDR PNG 的浏览器（如 Chrome / Edge）或支持 HDR 的专业看图器打开。
  - 查看 `Ultra HDR JPEG`：在 Chrome / Edge、手机相册等支持 Ultra HDR 的应用中可看到高光激发效果；普通看图器下会正常显示其中的 sRGB 底图。

### 4.2 使用本目录自带的 `uhdr_cli.py` 做线性缩放与格式转换
如果你开启了高倍超采样，导出的原片分辨率可能高达 4K 甚至更高，无压缩 `.exr` 单张体积也很大；如果用普通修图/压缩软件直接缩放，很容易裁断高光或弄丢 Ultra HDR Gain Map。

本目录下的 [uhdr_cli.py](./uhdr_cli.py) 可直接调用随包附带的 `uhdr.dll`，在**线性光空间**（EXR 按 BT.709 线性读取；PQ PNG 按 Rec.2020 ST.2084 EOTF 反解回线性光）进行 **Lanczos-3 高精度重采样缩放**，再输出带 `hdrgm` XMP + ISO 21496-1 双元数据的标准 **Ultra HDR JPEG**。

#### 准备工作
- 安装 **64 位 Python 3.10+**，并安装 `numpy`：
  ```powershell
  pip install numpy
  ```
- 脚本会自动从输入文件同级或上级 `_GkmSuite/libultrahdr/uhdr.dll` 查找 `uhdr.dll`（无需额外配置）。

#### 常用操作命令
以下命令可在 PowerShell 中运行，将 `<技能目录>` 替换为 `_GkmSuite\skills\hdr-photo-skill` 的实际路径：

1. **探测图片信息**（查看 EXR / PQ PNG / Ultra HDR JPEG 的分辨率、cICP/MaxCLL、Gain Map 尺寸与 Boost 范围）：
   ```powershell
   python -B "<技能目录>\uhdr_cli.py" probe "<图片文件或 hdr_photos 目录>"
   ```

2. **将无损 `Linear EXR` 或 `HDR PQ PNG` 缩图并转为适合社交分享的 `Ultra HDR JPEG`**：
   ```powershell
   # 限制长边为 1920px，Gain Map 2x 下采样，JPEG 质量 92（兼顾画质与体积）
   python -B "<技能目录>\uhdr_cli.py" convert "xxx_linear.exr" -o "share_ultrahdr.jpg" --long-edge 1920 --gainmap-scale 2 --quality 92
   ```

3. **将 4K 原图高质量缩放到 1080p（支持单张或批量目录）**：
   ```powershell
   # 单张（短边缩放到 1080px）
   python -B "<技能目录>\uhdr_cli.py" convert "xxx_hdr_pq.png" -o "out_1080p.jpg" --short-edge 1080

   # 批量处理整个文件夹（建议先把待转换文件放进单独输入目录，避免把生成的 *_ultrahdr.jpg 重复转换）
   python -B "<技能目录>\uhdr_cli.py" convert "C:\path\to\raw_photos" -o "C:\path\to\out_uhdr" --short-edge 1080
   ```

4. **保持原尺寸直接转码（EXR / PQ PNG → Ultra HDR JPEG）**：
   ```powershell
   python -B "<技能目录>\uhdr_cli.py" convert "xxx_linear.exr" -o "fullsize_ultrahdr.jpg"
   ```

5. **Ultra HDR JPEG 极速缩图**：
   ```powershell
   python -B "<技能目录>\uhdr_cli.py" convert "xxx_ultrahdr.jpg" -o "thumb.jpg" --scale 0.5 --method uhdr-fast
   ```

6. **常用微调参数**：
   - `--scale <倍率>` / `--width <W>` / `--height <H>`：自定义缩放比例或目标宽高（`--width` 与 `--height` 同时传入且比例不同时默认按短边等比适配，加 `--stretch` 才拉伸）；
   - `--gainmap-scale <1..128>` / `--mono-gainmap`：下采样 Gain Map 或改用单通道灰度 Gain Map 以进一步减小体积；
   - `--quality <1..100>`：调整 JPEG 质量（默认 `95`）；
   - `--max-boost <倍率>`：调整最大线性高光增益上限推荐值（默认 `16.0`）。

> [!TIP]
> 本工具目前仅原生支持 `GkmSuite` 导出的**无压缩 HALF scanline EXR**、**16-bit 非隔行 PQ PNG** 以及 **Ultra HDR JPEG**。

### 4.3 导入专业后期软件调色（`Linear EXR` / `HDR PQ PNG`）
- **导入 `Linear EXR` 时的色彩空间设置**：
  - 由于 EXR 原样保存了游戏 URP 的 **Linear Rec.709** 光照数据且文件头未嵌入 `chromaticities` 色度标签，在 **DaVinci Resolve、Blender、Nuke、Lightroom / Photoshop（Camera Raw）** 等工具中打开时，请务必将**输入色彩空间（IDT / Input Color Space）指定为 `Linear Rec.709`（或 `Linear sRGB`）**。不要误选 `ACEScg` 或 `Rec.2020`，否则会导致明显偏色或过饱和。
- **调色与输出建议**：
  - 在线性浮点空间中可无损拉回舞台聚光灯、屏幕与荧光棒的高光细节，自由调整曝光（EV）、色温、高光/阴影或套用 Filmic / ACES 色调映射。
  - **调色后导出普通平台图**：在软件内完成 Tone Mapping 后转 sRGB 导出普通 JPEG/PNG。
  - **调色后导出保留高光的 HDR 图**：可在软件中直接导出 `HDR PQ PNG` / `AVIF` / `Ultra HDR`；或者导出为**无压缩 16-bit HALF 的 Linear Rec.709 EXR**，再使用上文的 `uhdr_cli.py` 重新封装为 `Ultra HDR JPEG` 方便发布分享。
