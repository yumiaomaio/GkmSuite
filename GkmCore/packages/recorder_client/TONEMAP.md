# HDR10 转 SDR（Tone Mapping）实操指南

本文档说明如何将本工具录制的 HDR10（BT.2020 + ST.2084 PQ）成片转为兼容各平台与非 HDR 屏幕的 SDR（BT.709 `yuv420p`）成片。

## 一、先了解游戏对 HDR / SDR 的处理方式（为什么参数要这样设）

1. **游戏原生 SDR 没有做 Tone Mapping，而是 `[0, 1]` 硬截断**：
   - 游戏内后处理输出的是线性浮点 HDR 画面（`1.0` 为漫反射白，舞台聚光灯、荧光棒、发光材质峰值常远超 `1.0`）。
   - 游戏自己直出 8-bit SDR 时，不做高光曲线压缩，而是直接将线性值 **`[0, 1]` 硬截断**后转回 SDR——因此原生 SDR 下亮部灯效会大面积纯白死白。
2. **本工具的 HDR10 默认把 `1.0` 映射到 `203 nits`（`hdrPaperWhiteNits: 203.0`）且输出 Full Range（`colorRange: 1`）**：
   - `203 nits` 以上都是原生 SDR 被截掉的舞台高光；`0 ~ 203 nits` 对应正常角色与场景亮度（即使开着默认 `hdrRollOff: true` / `hdrMaxNits: 4000`，`203 nits` 以下也完全不压缩，与原画 1:1 一致）。
   - **因此转码时两条铁律**：
     1. **`zscale` 必须显式传 `npl=203`**（与录制时的 `hdrPaperWhiteNits` 一致）。若留空让 FFmpeg 用默认的 `npl=100`，整画面会被拔亮整整 `+1 EV`，人物发灰过曝；
     2. **明确你的目标风格**：想救回高光细节选平滑 `tonemap`（`mobius` / `hable` / `libplacebo` 的 `bt2390`）；只想还原游戏原生 SDR 观感（不压暗高光）则用 **`tonemap=clip`** 做 `[0, 1]` 硬截断。

---

## 二、FFmpeg 转换方案（按目标选用）

> 前置注意：
> - 录制默认 `colorRange: 1`（Full），下方命令使用 `rin=full`；如果你录制时改成了 `colorRange: 0`（Limited），请把 `rin=full` 改为 `rin=limited`。输出统一用兼容度最高的 BT.709 TV Range（`range=tv`）。
> - **编码器参数仅供参考**：下方示例中的 `-c:v libx264 -preset slow -crf 16` 仅作通用示例，实际可按需求替换为 `libx265`、`libsvtav1` 或硬件编码器（`hevc_nvenc` / `hevc_amf` 等）及各自预设/码控参数；真正不能省的是 `-vf` 映射链与 BT.709 VUI 标记。

### 方案 A：平滑 Tone Mapping（推荐，保留舞台灯光与荧光棒高光层次）

适合发视频平台或希望同时保住人物原色与高光层次：

```powershell
ffmpeg -y -i <hdr_input.mp4> `
  -vf "zscale=pin=2020:tin=smpte2084:min=2020_ncl:rin=full:t=linear:npl=203,format=gbrpf32le,zscale=p=bt709,tonemap=tonemap=mobius:desat=0,zscale=t=bt709:m=bt709:r=tv,sidedata=delete,format=yuv420p" `
  -color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv `
  -c:v libx264 -preset slow -crf 16 `
  -c:a copy -movflags +faststart `
  <sdr_tonemap.mp4>
```

关键参数调优：
- **`tonemap=mobius` vs `hable`**：
  - `mobius`（推荐默认）：中低亮度几乎原封不动贴合游戏，只从高光过渡段向上平滑折弯；
  - `hable`：压高光力度更大、整体高光更收敛（但亮部层次略偏柔暗），适合高光极爆的舞台；
- **`desat=0`**：FFmpeg `tonemap` 默认 `desat=2.0` 会把亮部色彩强烈推白。舞台荧光棒、激光与彩色灯柱希望保留发色饱和度时，建议设为 **`0`**（若极亮霓虹出现刺眼溢色，可微调到 `0.5`）；
- **`npl=203`**：若录制时改过 `hdrPaperWhiteNits`（例如 `250`），这里同步改相同数值；
- **`sidedata=delete`**：清掉帧级 `MASTERING_DISPLAY_METADATA` / `CONTENT_LIGHT_LEVEL` 残留，防止部分播放器误把转换后的 SDR 当 HDR 识别。

### 方案 B：精确复刻游戏原生 SDR 观感（`[0, 1]` 硬截断）

适合在保留 HDR 母带后，单独导出一份“与游戏原生直出 SDR 影调一致”的版本（高光直接截白、不做压缩，角色/中灰还原度 1:1）：

```powershell
ffmpeg -y -i <hdr_input.mp4> `
  -vf "zscale=pin=2020:tin=smpte2084:min=2020_ncl:rin=full:t=linear:npl=203,format=gbrpf32le,zscale=p=bt709,tonemap=tonemap=clip:desat=0,zscale=t=bt709:m=bt709:r=tv,sidedata=delete,format=yuv420p" `
  -color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv `
  -c:v libx264 -preset slow -crf 16 `
  -c:a copy -movflags +faststart `
  <sdr_clip.mp4>
```

> 注：方案 B 必须先 `zscale=p=bt709` 再 `tonemap=clip`，与游戏先在 Rec.709 线性空间做 `[0, 1]` 截断的顺序一致；方案 A 也同样放在 `p=bt709` 之后可保证超色域值在可控范围内压回。

### 方案 C：Vulkan GPU 高速版（`libplacebo`，如 FFmpeg 支持）

当 FFmpeg 编译了 `libplacebo` 且本机有可用 Vulkan 显卡时，处理 4K60 整曲显著快于 CPU `zscale`（`libplacebo` 默认遵循 ITU-R BT.2408 的 `203 nits` 参考白）：

```powershell
ffmpeg -y -init_hw_device vulkan=gpu:0.0 -i <hdr_input.mp4> `
  -vf "hwupload,libplacebo=tonemapping=bt2390:peak_detect=false:colorspace=bt709:color_primaries=bt709:color_trc=bt709:range=tv:format=yuv420p,hwdownload,format=yuv420p,sidedata=delete" `
  -color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv `
  -c:v libx264 -preset slow -crf 16 `
  -c:a copy -movflags +faststart `
  <sdr_placebo.mp4>
```

- 建议设 **`peak_detect=false`** 以保持整首歌时间线上亮度稳定（`true` 在闪灯镜头间可能引起轻微呼吸亮度起伏）。

---

## 三、常见问题排查

| 现象 | 原因 | 解决 |
|---|---|---|
| 画面整体过亮发白 / 对比度发灰 | 漏写了 `npl=203`（使用了默认的 `100`） | 在线性化 `zscale` 里加上 `:npl=203`（或匹配录制时 `hdrPaperWhiteNits`） |
| 暗部死黑或全片发灰雾蒙蒙 | `rin=full` / `rin=limited` 与录制 `colorRange` 不一致 | 默认 `colorRange: 1` 用 `rin=full`；`colorRange: 0` 用 `rin=limited` |
| 彩色灯光 / 荧光棒高光发白失色 | `tonemap` 默认 `desat=2.0` 去饱和太强 | 显式设置 `desat=0`（或 `0.5`） |
| 输出文件仍被播放器当成 HDR | 帧级 `mdcv` / `clli` side data 未清除或漏写 BT.709 VUI | 保留 `sidedata=delete` 与 `-color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv` |
| 暗部渐变仍有轻微分层色带 | 8-bit `yuv420p` 量化限制 | 本地保存可改用 10-bit 编码输出（将滤镜结尾及 `-pix_fmt` 改为 `yuv420p10le`，配合支持 10-bit 的编码器，其余 BT.709 标记不变） |

- 如需先从母带混流音频再转 SDR（或先转 SDR 后再与 `.wav` 混流），音频导出与 0 偏移裁剪规则见 [AUDIO.md](./AUDIO.md)。
