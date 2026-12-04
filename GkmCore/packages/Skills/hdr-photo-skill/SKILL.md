---
name: hdr-photo-skill
description: >-
  [Experimental / 仅供参考] 使用 libultrahdr（uhdr.dll）对 Linear EXR、HDR PQ PNG（Rec.2020 ST.2084）和
  Ultra HDR JPEG 进行探测、缩放与重封装的实验性参考技能，细节请自行研究验证。
  （triggers: Ultra HDR, uhdr.dll, EXR, PQ PNG, Gain Map, hdr_photos）
---

# Ultra HDR 图像处理与缩放工作流（实验性 · 仅供参考）

> [!WARNING]
> **实验性技能（Experimental / Reference Only）**：本 Skill 及随附的 [uhdr_cli.py](./uhdr_cli.py) 仅作为调用 `uhdr.dll` 的实验性参考示例，未覆盖所有图像格式、色彩空间与边缘场景。具体实现细节、算法取舍及输出质量请自行研读源码与 `deps/libultrahdr/ultrahdr_api.h` 并独立验证，切勿直接当作生产级工具盲用。

通过同目录下的命令行工具 [uhdr_cli.py](./uhdr_cli.py) 直接调用 `uhdr.dll`（`libultrahdr` 2.0.2 C ABI），在线性光空间完成高精度缩放并输出标准 Ultra HDR JPEG。游戏侧 HDR 原片抓拍的触发方式（`F11` / 快门同步）、输出目录（`<gameDir>/_GkmSuite/hdr_photos/`）、命名标记（`f11` / `live` / `photo`）及 D3D11 要求见 [USER_GUIDE.md](./USER_GUIDE.md)。

## 路径约定与前置检查

### 1. 脚本与 `uhdr.dll` 路径约定
- 将**本 `SKILL.md` 所在目录的绝对路径**记为 `<skill_dir>`，执行命令时务必使用 `"<skill_dir>/uhdr_cli.py"` 完整路径。
- `uhdr_cli.py` 会按以下顺序自动查找 `uhdr.dll`（也可通过 `--uhdr-dll <path>` 显式指定，放在子命令前后均可）：
  1. 与输入文件同目录或上级 `_GkmSuite/libultrahdr/uhdr.dll`（例如游戏目录 `<gameDir>/_GkmSuite/libultrahdr/uhdr.dll` 或 `<gameDir>/uhdr.dll`）
  2. 源码仓库路径 `GkmCore/deps/libultrahdr/uhdr.dll`（或 `deps/libultrahdr/uhdr.dll`）
  3. 系统 `PATH` 中的 `uhdr.dll`

### 2. 运行环境要求
- **64 位 Python 3.10+**（需与 64 位 `uhdr.dll` 匹配）+ **`numpy`**（零其他第三方图像库依赖，内置 EXR/16-bit PNG 解析与可分离 Lanczos-3 线性光重采样）。

---

## 核心功能速查

### 1. 探测图片信息（`probe`）
查看支持的 `.jpg`（Ultra HDR）/ `.png` / `.exr` 的尺寸、色彩编码与 Ultra HDR Gain Map 元数据（普通 SDR `.jpg` 仅输出 `is_uhdr: false` 与文件大小）：
```powershell
python -B "<skill_dir>/uhdr_cli.py" probe "<input_file_or_dir>"
python -B "<skill_dir>/uhdr_cli.py" probe "<input_file_or_dir>" --json   # 传入目录时固定输出 JSON 数组
```
- **Ultra HDR JPEG**：输出 `is_uhdr`、主图与 Gain Map 尺寸、`boost` 范围（`[min, max]`）、`hdr_capacity`（`--json` 额外包含 `exif_bytes`）。
- **HDR PQ PNG**：读取 `IHDR` 与 `cICP` / `cLLI` 块（如 Rec.2020 + ST.2084 PQ、MaxCLL/`--json` 中的 MaxFALL）。
- **Linear EXR**：读取通道列表、压缩方式与 `dataWindow` 尺寸。

### 2. 缩放 / 转换输出为 Ultra HDR JPEG（`convert`）
支持三种输入格式，统一输出带 `hdrgm` XMP + ISO 21496-1 APP2 双元数据的 Ultra HDR JPEG：
- **Linear EXR**（BT.709 线性半浮点，1.0 = 203 nits）：线性光 Lanczos-3 缩放 → `[0, 1]` sRGB SDR 底图 + HDR 编码。
- **HDR PQ PNG**（16-bit Rec.2020 ST.2084 PQ）：ST.2084 EOTF 反解到线性光（`nits / 203.0`）→ 线性光 Lanczos-3 缩放 → BT.2100 线性 HDR + BT.709 SDR 底图编码。
- **Ultra HDR JPEG**：
  - `--method lanczos3`（默认）：解码为 `RGBAHalfFloat` 线性光 → Lanczos-3 缩放 → 重编码，与 EXR/PNG 画质完全一致。
  - `--method uhdr-fast`：仅对 Ultra HDR JPEG 有效，使用 `Decoder` 侧 `uhdr_add_effect_resize` 直接缩放解码（最快，约 0.4s）→ 重编码。

#### 常用尺寸参数（按 `--short-edge` > `--long-edge` > `--scale` > `--width`/`--height` 优先级生效；都不传则保持原尺寸转格式）
- `--short-edge <px>`：按比例缩放到指定短边（`>= 16`，例如 4K 缩到 `--short-edge 1080` 或 `720`）
- `--long-edge <px>`：按比例缩放到指定长边（`>= 16`，例如发社交平台限制 `--long-edge 1920`）
- `--scale <ratio>`：按倍率缩放（`> 0`，例如 `--scale 0.5`）
- `--width <W>` / `--height <H>`（均 `>= 16`）：只填单边时按原比例推算另一边；双边都填且比例不同时默认按短边等比适配（加 `--stretch` 才允许拉伸）

#### 常用画质与 Gain Map 参数
- `--quality <1..100>`：Base JPEG 与 Gain Map JPEG 压缩质量（默认 `95`）
- `--gainmap-scale <1..128>`：Gain Map 下采样因子（默认 `1` 即全分辨率；追求更小体积可设为 `2` 或 `4`）
- `--mono-gainmap`：使用单通道灰度 Gain Map 进一步减小体积（默认三通道彩色 Gain Map）
- `--max-boost <float>`：最大线性高光增益上限推荐值（默认 `16.0`）
- `-o / --output <path>`：省略时，单文件默认生成同目录 `<stem>_scaled_ultrahdr.jpg`，目录批量默认输出到 `<src>/ultrahdr_scaled/<stem>_ultrahdr.jpg`；单文件传已存在目录时输出 `<dir>/<stem>_ultrahdr.jpg`。
- `--overwrite`：允许就地覆写同名 `.jpg` 源文件（非同名 `-o` 目标默认直接覆写；禁止就地覆写 `.exr`/`.png`）。

#### 命令示例
```powershell
# 1) 单文件：将 4K EXR / PQ PNG / Ultra HDR 缩放到短边 1080p 的 Ultra HDR JPEG
python -B "<skill_dir>/uhdr_cli.py" convert "input_linear.exr" -o "output_1080p_ultrahdr.jpg" --short-edge 1080

# 2) 单文件：长边限制 1920px，Gain Map 2x 下采样 + 质量 92（适合社交分享压小体积）
python -B "<skill_dir>/uhdr_cli.py" convert "input_hdr_pq.png" -o "share_ultrahdr.jpg" --long-edge 1920 --gainmap-scale 2 --quality 92

# 3) 极速缩图（Ultra HDR -> Ultra HDR 使用 Decoder 内置缩放）
python -B "<skill_dir>/uhdr_cli.py" convert "input_ultrahdr.jpg" -o "thumb_ultrahdr.jpg" --scale 0.5 --method uhdr-fast

# 4) 批量转换整个文件夹下所有 .exr / .png / .jpg 到指定输出目录
python -B "<skill_dir>/uhdr_cli.py" convert "C:\path\to\hdr_photos" -o "C:\path\to\out_uhdr" --short-edge 1080
```

---

## 工作流程建议（Agent 执行规范）

1. **先探测再处理**：对陌生输入目录先跑一次 `probe`，确认分辨率、文件格式（注意剔除已转换的 `_ultrahdr` 输出避免批量循环套娃）及是否能自动找到 `uhdr.dll`。
2. **保护原图**：除非用户明确指定 `--overwrite` 且原图本身是 `.jpg`，否则**不要覆盖源文件**，统一输出到新文件名或独立子目录。
3. **默认高质量参数**：一般分享推荐 `--long-edge 2560` 或 `--short-edge 1080`、`--quality 92~95`、`--method lanczos3`；只有在用户明确追求极限速度且输入是 Ultra HDR JPEG 时才用 `--method uhdr-fast`。
4. **自动验收**：`uhdr_cli.py convert` 每写出一张图都会自动调用 `is_uhdr_image` 与 `uhdr_dec_probe` 核验输出宽高、Gain Map 尺寸和 Boost 元数据；若出现异常应立刻向用户报告。

---

## 已知边界
- 当前仅原生解析**无压缩 HALF scanline EXR**（`GkmSuite` `F11`/快门同步导出格式）与 **16-bit RGB/RGBA 非隔行 PNG**（`GkmSuite` PQ PNG 格式）；若遇到压缩 EXR（ZIP/PIZ）、普通 SDR `.jpg` 或 8-bit 普通 PNG，工具会明确报错（目录批量模式下跳过该单文件并继续处理其余文件，最后返回非零退出码）。
- `libultrahdr` 2.0.2 中 `uhdr_add_effect_resize` 不支持与压缩态 Base+GainMap 输入（API-4）直接混用，因此 `--method uhdr-fast` 通过 Decoder 端线性解码缩放后重编码实现。
