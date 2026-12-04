# HDR10 转 SDR（还原游戏原生观感）实操指南

本文档说明如何将本工具录制的 HDR10（BT.2020 + ST.2084 PQ）成片还原为原生 SDR（BT.709 / sRGB）成片，覆盖**输入 `full`/`limited` 判定**与 **8-bit / 10-bit × TV / Full 四套输出转换链**。

## 一、游戏原生 SDR 的原理与本方案边界

1. **游戏原生 SDR 采用线性空间逐通道 `[0, 1]` 硬截断**：
   - 游戏内后处理输出的是线性浮点 HDR 画面（`1.0` 为漫反射白，舞台聚光灯、荧光棒、发光材质峰值常远超 `1.0`）。
   - 游戏直出 SDR 时不做高光滚降压缩，而是对线性 RGB 做**逐通道 `[0, 1]` 截断**（`saturate(rgb)`）并经过 sRGB 传输曲线输出。
2. **本工具的 HDR10 默认把线性 `1.0` 映射到 `203 nits`（`hdrPaperWhiteNits: 203.0`）**：
   - `0 ~ 203 nits` 对应正常角色与场景亮度（即使开着默认 `hdrRollOff: true` / `hdrMaxNits: 4000`，`203 nits` 以下也完全不压缩，与原画 1:1 一致）。
   - **因此线性化时 `zscale` 必须显式传 `npl=203`**（若录制时改过 `hdrPaperWhiteNits`，这里传对应值）。若留空让 FFmpeg 用默认的 `npl=100`，整画面会被拔亮整整 `+1 EV`，人物发灰过曝。
3. **为什么不用 FFmpeg `tonemap` 滤镜（`tonemap=clip` / `desat=0` 等）**：
   - FFmpeg 的 `tonemap` 滤镜按 `max(R, G, B)` 做缩放而不是逐通道 `[0, 1]` 截断；实测会改变超亮彩色光源通道比例，把聚光灯中心压暗成哑光发灰的色块，且 `bt.2390` 等预设会压暗 `203 nits` 漫反射白。
   - 因此本指南只提供**精确复刻游戏原生 SDR 的逐通道 `[0, 1]` 截断流程**。如果你需要平滑压缩超高高光、风格化调色或自定义 Tone Mapping 曲线，建议保留 HDR10 母带，由用户在后期剪辑/调色软件或自定义滤镜链中自行处理。

---

## 二、先测输入 Range，再选输出链（禁止生搬硬套 `tv`）

### Step 1：用 `ffprobe` 探测输入视频的真实 `color_range`

**不要默认假设输入一定是 `full` 或 `tv`**，先执行：

```powershell
"<gameDir>_GkmSuite\ffmpeg\ffprobe.exe" -v error -select_streams v:0 `
  -show_entries stream=color_range,pix_fmt,color_primaries,color_transfer,color_space `
  -of default=nw=1 <hdr_input>
```

- `color_range=pc`（对应录制 `colorRange: 1`，本工具默认）→ 下方滤镜输入段填 **`rin=full`**；
- `color_range=tv`（对应录制 `colorRange: 0`）→ 下方滤镜输入段填 **`rin=limited`**；
- 若为 `unknown`：按录制时使用的 `colorRange` 取值（`1` → `rin=full`，`0` → `rin=limited`）。

### Step 2：按交付目标选定输出 Range 与位深

| 维度 | 选项 A | 选项 B |
|---|---|---|
| **输出 Range** | **TV / Limited Range**（`r=tv` + `-color_range tv`）<br>8-bit `Y≈16..235`，10-bit `Y≈64..940`<br> | **Full / PC Range**（`r=full` + `-color_range pc`）<br>8-bit `Y=0..255`（H.264/x264 常显示 `yuvj420p`），10-bit `Y=0..1023`<br>**适用**：对齐本工具直录 SDR 默认 Full Range |
| **输出位深** | **8-bit（`yuv420p`）**<br>H.264 / HEVC / AV1 全编码器通用；体积小、兼容最广 | **10-bit（`yuv420p10le`，或 4:4:4 归档用 `yuv444p10le`）**<br>显著减少暗场渐变色带；**需选用支持 10-bit 的编码器**（如 `libx265`、`libsvtav1`、`hevc_nvenc`、`av1_nvenc`、`hevc_amf`，`h264_nvenc` 不支持） |

> [!IMPORTANT]
> 
> 末段 `zscale` 的 `r=<tv|full>` 必须与输出参数 `-color_range <tv|pc>` **成对同步**（`r=tv` 配 `-color_range tv`；`r=full` 配 `-color_range pc`），只改其中一侧会导致黑位死黑或发灰。

---

## 三、4 套标准转换链（将 `<RIN>` 替换为 Step 1 测得的 `full` 或 `limited`）

> 提示：
> - 优先调用随包 `<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe`；
> - **硬件解码**：在 `-i` 前加硬解可将 4K 解码卸给显卡（4K 120fps HEVC 实测 `cpu` / `d3d11va` / `cuda` 解码原始帧与成片 MD5 完全一致）：
>   - NVIDIA 显卡优先用 `-hwaccel cuda`（纯解码较 CPU 快约 `3×`，全链路较 CPU 快约 `30%`，且快于 `d3d11va`）；
>   - AMD / Intel 或通用环境可用 `-hwaccel d3d11va`（全链路较 CPU 快约 `17%`；无桌面 / SSH 会话下勿用 `dxva2`）。**注意**：仅在 `-hwaccel_output_format d3d11` 零拷贝直通 `av1_amf` 时才会触发 36 帧池溢出丢帧（需加 `-extra_hw_frames 64`），下方 `zscale` CPU 滤镜链经内存读回不会触发该问题；但在 AMD APU（共享 VCN）上同时用 `*_amf` 硬件编码时，CPU 软解供帧仍可能更快；
>   - **4:4:4 10-bit 输入注意**：下方模板示例默认带 `-hwaccel d3d11va`，对 `yuv444p10le`（`4:4:4 10-bit`）输入会因硬解不支持而失败，此时请去掉 `-hwaccel d3d11va` 走 CPU 软解（或 N 卡改用 `-hwaccel cuda`）。
> - 下方编码器仅作示例（HEVC 封装 MP4 需按播放端兼容性按需追加 `-tag:v hvc1`）；在首段 `zscale` 追加 `:d=ordered` 可在 8-bit 输出时开启有序抖动减缓暗部色带。

### 1. 8-bit SDR + TV Range

```powershell
"<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -y -hwaccel d3d11va -i <hdr_input.mp4> `
  -vf "zscale=pin=2020:tin=smpte2084:min=2020_ncl:rin=<RIN>:npl=203:p=bt709:t=iec61966-2-1:m=gbr:r=full,format=gbrp16le,zscale=pin=709:tin=iec61966-2-1:min=gbr:rin=full:m=bt709:r=tv,sidedata=delete,format=yuv420p" `
  -color_primaries bt709 -color_trc iec61966-2-1 -colorspace bt709 -color_range tv `
  -c:v libx264 -preset slow -crf 16 `
  -c:a copy -movflags +faststart `
  <sdr_8bit_tv.mp4>
```

### 2. 8-bit SDR + Full Range

```powershell
"<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -y -hwaccel d3d11va -i <hdr_input.mp4> `
  -vf "zscale=pin=2020:tin=smpte2084:min=2020_ncl:rin=<RIN>:npl=203:p=bt709:t=iec61966-2-1:m=gbr:r=full,format=gbrp16le,zscale=pin=709:tin=iec61966-2-1:min=gbr:rin=full:m=bt709:r=full,sidedata=delete,format=yuv420p" `
  -color_primaries bt709 -color_trc iec61966-2-1 -colorspace bt709 -color_range pc `
  -c:v libx264 -preset slow -crf 16 `
  -c:a copy -movflags +faststart `
  <sdr_8bit_full.mp4>
```

### 3. 10-bit SDR + TV Range

```powershell
"<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -y -hwaccel d3d11va -i <hdr_input.mp4> `
  -vf "zscale=pin=2020:tin=smpte2084:min=2020_ncl:rin=<RIN>:npl=203:p=bt709:t=iec61966-2-1:m=gbr:r=full,format=gbrp16le,zscale=pin=709:tin=iec61966-2-1:min=gbr:rin=full:m=bt709:r=tv,sidedata=delete,format=yuv420p10le" `
  -color_primaries bt709 -color_trc iec61966-2-1 -colorspace bt709 -color_range tv `
  -c:v libx265 -preset slow -crf 16 -tag:v hvc1 `
  -c:a copy -movflags +faststart `
  <sdr_10bit_tv.mp4>
```

### 4. 10-bit SDR + Full Range

```powershell
"<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -y -hwaccel d3d11va -i <hdr_input.mp4> `
  -vf "zscale=pin=2020:tin=smpte2084:min=2020_ncl:rin=<RIN>:npl=203:p=bt709:t=iec61966-2-1:m=gbr:r=full,format=gbrp16le,zscale=pin=709:tin=iec61966-2-1:min=gbr:rin=full:m=bt709:r=full,sidedata=delete,format=yuv420p10le" `
  -color_primaries bt709 -color_trc iec61966-2-1 -colorspace bt709 -color_range pc `
  -c:v libx265 -preset slow -crf 16 -tag:v hvc1 `
  -c:a copy -movflags +faststart `
  <sdr_10bit_full.mp4>
```

> 若使用支持 4:4:4 的 10-bit 编码器（如 `libx265`、`hevc_nvenc`、`libx264` 10-bit 等）做无色度抽样归档，只需将链 3 / 链 4 结尾的 `format=yuv420p10le` 改为 `format=yuv444p10le`。

---

## 四、常见问题排查

| 现象 | 原因 | 解决 |
|---|---|---|
| 画面整体过亮发白 / 对比度发灰 | 漏写了 `npl=203`（使用了默认的 `100`） | 在线性化 `zscale` 里加上 `:npl=203`（或匹配录制时 `hdrPaperWhiteNits`） |
| 暗部死黑（对比度过冲）或全片发灰雾蒙蒙 | `rin` 与输入 `color_range` 不一致，或末段 `r=tv`/`r=full` 与 `-color_range tv`/`pc` 未成对匹配 | 先 `ffprobe` 确认输入 `color_range`（`pc`→`rin=full`、`tv`→`rin=limited`），再保证 `r=tv`/`-color_range tv` 或 `r=full`/`-color_range pc` 成对 |
| 强光光源中心发灰发粉 / 像哑光色块，或 TV 亮部越界 | 误用了 `tonemap=clip`/`desat=0`，或省略 `gbrp16le` 中转而用单段 `zscale` | 使用上方 `2 段 zscale + gbrp16le` 链路在 RGB 域逐通道截断（`8-bit TV` 严格 `<=235`，`10-bit TV` 严格 `<=940`） |
| 10-bit 链打开编码器报错不支持像素格式 | 选用了不支持 10-bit 的编码器（如 `h264_nvenc`） | 改用 `libx265`、`libsvtav1`、`hevc_nvenc`、`av1_nvenc` 或 `hevc_amf` |
| 输出文件仍被播放器当成 HDR | 帧级 `mdcv` / `clli` side data 未清除或漏写 BT.709 标记 | 保留 `sidedata=delete` 与 `-color_primaries bt709 -color_trc iec61966-2-1 -colorspace bt709` |
| 8-bit 暗部渐变仍有轻微分层色带 | 8-bit 量化限制 | 改用上方链 3（`10-bit TV`）或链 4（`10-bit Full`），或在首段 `zscale` 追加 `:d=ordered` |
| 加 `-hwaccel` 后提示设备创建失败或不支持该码流 | 无桌面/SSH 下使用了 `dxva2`，或硬解不支持 `4:4:4 10-bit` 等规格 | N 卡改 `-hwaccel cuda`、通用改 `-hwaccel d3d11va`；仍不支持则去掉 `-hwaccel` 走 CPU 软解 |

- 如需先从母带混流音频再转 SDR（或先转 SDR 后再与 `.wav` 混流），音频导出与 0 偏移裁剪规则见 [AUDIO.md](./AUDIO.md)。
