# AMD AMF 硬件编码指南（`hevc_amf` / `av1_amf` / `h264_amf`）

本文档汇总本项目中 **AMD AMF** 在录制管线与 FFmpeg 9.1 下的能力边界、8-bit/10-bit 码控差异、参考实测档位、实测配置及已知问题。通用选型与 `pixelFormat` 规则见 [GUIDE.md](./GUIDE.md)，通用自测流程见 [BENCHMARK.md](./BENCHMARK.md)。

> **通用前提与实测基线**：
> - `catalog.encoders[]` 按游戏 D3D11 适配器 `VendorId` 过滤；双显卡笔记本若只看到核显编码器，需在 Windows 图形设置中为游戏指定高性能独显。
> - 运行态下硬件编码器的 `pixelFormatMask` 固定返回 `0`，不可据此判断支持列表，应结合 `hardware`、`supports8Bit`、`supports10Bit`、`cuda444` 及下文能力边界推导。
> - **切勿跨厂商混用 `rc` / `avOptions`**：NVENC 的 `rc=vbr;cq=...` 在 AMF 上会直接解析失败；AMF 的 `rc=cqp` / `qp_i` / `qp_p` 仅用于 AMF。
> - 实测矩阵基于 AMD Ryzen 7 8745H 集成 **Radeon 780M Graphics**（Phoenix / RDNA 3 / VCN 4.0，Adrenalin `32.0.32029.2010`）+ **FFmpeg 9.1**（`full_build`，92 组有效样本，与随包运行时一致）；其中 `64×16` 绿条现象实测于早期驱动 `32.0.31041.1004` + FFmpeg 9.0.2。CLI 探测请优先使用随包 `<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe`。

---

## 1. 能力边界与可用 `rc` 枚举

- **GPU 转换路径**：`state.convert == "gpu"`（D3D11VA 零拷贝）。
- **4:2:0 支持**：`yuv420p` (8-bit `NV12`)、`yuv420p10le` (10-bit `P010`；`h264_amf` 仅 8-bit)。
- **4:4:4 / 4:2:2 / 无损**：**均不支持**（`cuda444` 恒为 `false`，强行请求 4:4:4 会报 `kStatusCudaUnavailable`；`qp=0` 仍为有损；真无损请用 `ffv1` 或软件 `libx265`）。
- **可用 `rc` 枚举**：`cqp`、`cbr`、`vbr_peak`、`vbr_latency`、`qvbr`、`hqvbr`、`hqcbr`。
- **没有 NVENC 的 `vbr` 或 `cq`**：传入 `rc=vbr` 会直接解析失败（`Unable to parse "rc" option value "vbr"`）。

---

## 2. 8-bit 与 10-bit（HDR10）能力差异与码控策略

> [!IMPORTANT]
> **同一组 `avOptions` 不能默认在 AMF 的 8-bit 与 10-bit 之间复用。**
>
> 在 10-bit（`P010` / `Main10`）下，AMF 的 `Pre-Analysis`、`QVBR` 与 `HQVBR` 全部被锁死在 8-bit：传 `rc=qvbr` / `rc=hqvbr` 报 **`Init() error 10`**；传 `preanalysis=1` 或裸用 **`usage=high_quality`**（默认隐式开启 PA）报 **`Init() error 4`**（后者须显式配 `preanalysis=0`）。因此 10-bit 下实际可用码控只有 **`cqp` / `vbr_peak` / `cbr`**。

在 Radeon 780M（驱动 `32.0.32029.2010` + FFmpeg 9.1）上的实测结论：

| `avOptions` | 8-bit (`nv12`) | 10-bit (`p010le`) | 实测现象与说明 |
|---|---|---|---|
| `""`（空） | ✅ | ✅ | 默认走固定目标码率：**几乎不随分辨率缩放，仅输出约 19–20 Mbps** |
| `rc=qvbr` / `rc=hqvbr` / `preanalysis=1` | ✅ | ❌ | 10-bit 下 `qvbr`/`hqvbr` 报 `error 10`，`preanalysis=1` 报 `error 4`（仅 8-bit 独享 PA 红利） |
| `usage=high_quality`（不加 `preanalysis=0`） | ✅ | ❌ | 默认隐式开启 PA 导致 10-bit 报 `error 4`；显式加 `preanalysis=0` 可通过但无额外增益 |
| `rc=vbr;b=60M` | ❌ | ❌ | 解析阶段即失败：AMF 无 `vbr` 枚举（限速 VBR 应使用 `vbr_peak`） |
| **`rc=cqp;qp_i=...;qp_p=...`** | ✅ | ✅ | **10-bit 本地归档首选**：高潮帧 `P01` 相比 VBR 暴省约 48% 码率；HEVC 甜点 `19/21`（高画质 `15/17`），AV1 甜点 **`42/50`**（`0..255` 标尺） |
| **`rc=vbr_peak` + `FAST`（AQ 无 preencode）** | ✅ | ✅ | **10-bit 限速压制首选**：`hevc_amf` 用 `quality=balanced;rc=vbr_peak;preencode=0;vbaq=1`；`av1_amf` 用 `quality=quality;rc=vbr_peak;preencode=0;aq_mode=caq`（比 `high_quality + preencode=1` 快 `1.86×` 且画质反超） |

**编码器与码率区间选型要点**：
- **`hevc_amf` vs `av1_amf`**：`≤30 Mbps`（流媒体/中低码）`av1_amf` 领先；但 RDNA 3 `av1_amf` 超过 `35 Mbps` 后在 `~51.4 dB` 撞上硬件质量天花板（且不支持 AV1 B 帧），**`≥50 Mbps` 高码率归档必须选用 `hevc_amf`**。
- **Preset 拐点**：`hevc_amf` 推荐 `quality=balanced`（与 `speed` 同速但画质显著提升，不输 `quality`）；`av1_amf` 推荐 `quality=quality`（`high_quality` 掉速约 30% 仅换来微弱变化）。

---

## 3. AMD RDNA 3 AMF 参考实测档位（仅供参考）

> [!NOTE]
> 以下速度与画质分仅严格对应 **`AMD Ryzen 7 8745H` 集成 `Radeon 780M Graphics`（Phoenix / RDNA 3 / VCN 4.0 · Adrenalin `32.0.32029.2010`）+ `FFmpeg 9.1` + 4K30 10-bit HDR10 干净 3D 舞台母带**（92 组编码样本），仅供参考。切换 RDNA 4（新增 AV1 B 帧）或不同驱动/规格时，请按 [BENCHMARK.md](./BENCHMARK.md) 重新自测。
>
> **表中缩写 → `avOptions` 精确键名映射**：
> `CQP` → `rc=cqp;qp_i=<值>;qp_p=<值>` · `FAST` → `rc=vbr_peak;preencode=0`（HEVC 配 `quality=balanced;vbaq=1`；AV1 配 `quality=quality;aq_mode=caq`）· `OPT` → 在同码控上额外开 `preencode=1`（30M 下反而慢于且略逊于 `FAST`）。

| 场景定位 | 推荐方向 | 关键参数特征 | 4K30 实测速度 | 核心实测发现 |
|---|---|---|---|---|
| **本地归档首选** | `hevc_amf` **`CQP`** | `quality=quality + rc=cqp + qp_i=19;qp_p=21`（高画质 `15/17`） | `~49.5 fps` | 相比 VBR `P01` 暴省 **`-47.97%`** 码率（`+3.47 dB`），且无 MDCV OBU Bug |
| **中低码归档** | `av1_amf` **`CQP`** | `quality=quality + rc=cqp + qp_i=42;qp_p=50`（避开 `>35M`） | `~49.7 fps` | 相比 `hevc_amf CQP` 省 `5.5%–7.4%`；`P01` 比 VBR 省 **`-47.63%`** |
| **定码率压制 (`≤30M`)** | `av1_amf` **FAST** | `quality=quality + rc=vbr_peak + preencode=0 + aq_mode=caq` | `~49.5 fps` | 闭掉 `preencode=1` 与 `high_quality` 后提速 **1.86×** 且均值反超 `OPT` |
| **高码率归档 (`≥50M`)** | `hevc_amf` **FAST/CQP** | `quality=balanced`（或 `quality`）+ `vbaq=1` / `cqp` | `~49.4 fps` | 避开 `av1_amf` `51.4 dB` 天花板，`hevc_amf` 可线性攀升至 `54.59 dB` |

- **RDNA 3 高码率走势与 `CQP` 高潮表现**：`av1_amf` 仅在 `8M–30M` 领先自家 `hevc_amf`（`-6.76%`），超过 `35M` 后触顶 `~51.4 dB`；而在 1% 最差高潮帧 `P01` 上，49.5 fps 的 `hevc_amf CQP` 在该母带上展现极强的高潮托底能力（相对同码率 VBR 暴省 `-47.97%` 码率）。

---

## 4. `av1_amf` 已知问题与后期转码注意

1. **`av1_amf` OBU `MDCV` 单位未换算（AMD Issue #633，FFmpeg 9.1 实机复现）**：
   - `av1_amf` 写入 MP4 容器 `mdcv` box 的数值正常，但 AV1 裸流 OBU 中的 `HDR MDCV Metadata` 仍错误沿用 HEVC SEI 单位（未转为 AV1 `0.16` / `24.8` 定点格式）。极少数只读取裸流 OBU 元数据的播放器可能受影响；对元数据严格敏感的 HDR10 归档优先用 `hevc_amf`。
2. **`av1_amf` VBR 起始帧下探与 `64×16` 画布补齐**：
   - `av1_amf` VBR 模式下第 2 帧可能出现初始 QP 下探；
   - 早期驱动（`32.0.31041.1004` + FFmpeg 9.0.2）实测过编码画布按 **`64×16` 向上补齐**导致未应用 crop 的播放器显示右/底绿条（规避：改用 `hevc_amf` / 软编、尺寸取 `64×16` 倍数或后期裁切重封）。
3. **FFmpeg CLI 后期硬解与 `D3D11VA` 表面池坑（仅影响离线 FFmpeg 命令）**：
   - 游戏内录由 Hook 直接提交 D3D11 纹理，不受影响；但若离线用 FFmpeg `-hwaccel d3d11va` 向 `av1_amf` 供帧，默认 36 帧池在高负载下会静默丢帧（需追加 `-extra_hw_frames 64`），且核显 APU 上直接用 **CPU 软解供帧反而比 D3D11VA 快约 18%**（避免 VCN 资源争抢）。

---

## 5. 实测通过的 AMF HDR10 参考配置

以下参数已在 AMD Radeon 780M（驱动 `32.0.32029.2010`）上跑通 15 秒实录验收：

```json
{
  "settings": {
    "encoder": "hevc_amf",
    "pixelFormat": "yuv420p10le",
    "container": "mp4",
    "outWidth": 0,
    "outHeight": 0,
    "avOptions": "rc=cqp;qp_i=18;qp_p=20",
    "movflags": "",
    "ioBufferMb": 32,
    "hdr": true,
    "colorRange": 1,
    "hdrPaperWhiteNits": 203.0,
    "hdrMaxNits": 4000.0,
    "hdrRollOff": true,
    "hdrClli": true,
    "path": "<gameDir>_GkmSuite\\recordings\\live_YYYYMMDD_HHMMSS.mp4"
  },
  "live": {
    "fps": 60,
    "fullSong": false,
    "look": {
      "expandMode": -1,
      "targetShortEdge": 1440,
      "supersample": 0.0,
      "sweatLevel": -1
    }
  }
}
```

实测成片验收特征（参考）：
- **运行时状态**：`convert: "gpu"`、`actualPixelFormat: "p010le"`、`droppedFrames: 0`、`writeErrors: 0`。
- **短录参考**（`3384×1440`、15 秒、`60fps CFR`、`~17.6 Mbps`）：`hevc (Main 10)`、`yuv420p10le(pc, bt2020nc/bt2020/smpte2084)`；`ffprobe -show_entries stream_side_data` 同时包含 `Mastering display metadata`（`max_luminance = 4000`）与 `Content light level metadata`（`MaxCLL = 4000`、`MaxFALL = 203`）。
- **整曲参考**（`2560×1440`、`fullSong: true`、`60fps CFR`）：墙钟 `231.8s` / 内容 `154.2s`（`encodeFps ≈ 39.8`），成片 `280.36 MiB`（`154.784s` / `9287` 帧，`~15.2 Mbps`），`droppedFrames: 0`、`writeErrors: 0`、`colr(bt2020/smpte2084/bt2020nc/full)`、`mdcv(max 4000)`、`clli(MaxCLL 4000 / MaxFALL 203)`。

---

## 6. AMF 常见报错速查与官方文档

| 报错 / 现象 | 原因 | 处理方式 |
|---|---|---|
| `encoder->Init() failed with error 10`（`AMF_NOT_SUPPORTED`） | 常见于 10-bit（HDR10）下传了 `rc=qvbr` / `rc=hqvbr` | 改用 `rc=cqp`（如 `qp_i=19;qp_p=21`）或 `rc=vbr_peak`（10-bit 禁用 `qvbr`/`hqvbr`） |
| `encoder->Init() failed with error 4` | 10-bit 下传了 `preanalysis=1` 或裸用 `usage=high_quality`（隐式开启 PA） | 去掉 `preanalysis=1` 或显式加 `preanalysis=0`，改用 `quality=balanced`/`quality` |
| `Unable to parse "rc" option value "vbr"` | 套用了 NVENC 专用 `rc=vbr` 语法 | AMF 枚举为 `cqp` / `cbr` / `vbr_peak` / `vbr_latency` / `qvbr` / `hqvbr` / `hqcbr`（10-bit 优先用 `cqp` 或 `vbr_peak`） |
| `kStatusCudaUnavailable` | 在 AMF 编码器上请求了 `yuv444p` / `yuv444p10le` | AMF 硬件仅支持 4:2:0；改用 `yuv420p` / `yuv420p10le` 或软件编码器 |
| 空 `avOptions` 下成片码率固定约 19–20 Mbps | AMF 默认目标码控几乎不随分辨率上浮 | 改用 `rc=cqp` 并指定 `qp_i` / `qp_p`，或显式用 `rc=vbr_peak` + 目标 `b` |
| `av1_amf` 高码率（`>35M`）画质停滞 / OBU `MDCV` 异常 | RDNA 3 `av1_amf` 存在 `~51.4 dB` 质量天花板及 OBU `MDCV` 单位 Bug（Issue #633） | 高码率或严格 HDR 元数据归档改用 `hevc_amf` |
| `av1_amf` 成片右/底部绿条 | `64×16` 编码画布补齐且播放器未应用 crop | 改用 `hevc_amf` / `libsvtav1`、宽高取 `64×16` 倍数，或后期裁切重封装 |

### AMD 官方文档摘要与链接
- **`CQP`（`CONSTANT_QP`）**：AVC / HEVC 的 QP 范围为 **`0–51`**；AV1 的 `QPIndex` 范围为 **`0–255`**（不要把 HEVC 的 QP 数值直接套给 `av1_amf`）。
- **`QVBR` / `HQ-VBR` / `HQ-CBR` 与 10-bit 兼容性**：官方说明 AMF HEVC 与 AV1 均支持 10-bit HDR 管线，但 `QVBR` / `HQ-VBR` / `HQ-CBR` 与 `usage=high_quality` 会隐式依赖 Pre-Analysis（PA），而 AMF 已明确将 PA 锁死在 8-bit `NV12`——在 10-bit `P010` 下开启 PA / `QVBR` / `HQ-VBR` 会在 `Init()` 稳定报 `error 10`（`AMF_NOT_SUPPORTED`）或 `error 4`，因此 10-bit / HDR10 下禁用此类模式，`rc=cqp` 或 `rc=vbr_peak` 才是可用且稳妥的方案。
- **AMF Wiki 主页**：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/wiki
- **FFmpeg 中 AMF 参数与调优指南**：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/wiki/AMF-Encoder-Settings-and-Tuning-in-FFmpeg
- **AV1 编码器 Wiki 说明**：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/wiki/AV1-Encoder
- **原生 SDK API 文档**：
  - AVC / H.264：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/blob/master/amf/doc/AMF_Video_Encode_API.md
  - HEVC / H.265：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/blob/master/amf/doc/AMF_Video_Encode_HEVC_API.pdf
  - AV1：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/blob/master/amf/doc/AMF_Video_Encode_AV1_API.md
