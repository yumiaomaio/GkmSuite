# AMD AMF 编码器实测指南（`hevc_amf` / `av1_amf` / `h264_amf`）

本文档汇总本项目中 AMD AMF 硬件编码器在 FFmpeg 9.0.2 下的能力边界、码控兼容性、实测配置与已知问题。

> **主要验证环境**：
> - **GPU / 驱动**：AMD Radeon 780M（驱动 `32.0.31041.1004` 与 `32.0.32029.2010`）
> - **运行环境**：FFmpeg 9.0.2（full build）· Recorder IPC protocol v6

---

## 1. 能力边界速览

| 维度 | AMF 硬件路径表现 | 说明 |
|---|---|---|
| **色彩采样** | 仅 `4:2:0`（8-bit `NV12` / 10-bit `P010`） | 不支持 `4:4:4` 与 `4:2:2`；`catalog` 中 `cuda444` 恒为 `false`，请求 `yuv444p`/`yuv444p10le` 会在打开编码器阶段报 `kStatusCudaUnavailable` |
| **数学无损** | ❌ 不支持 | 即使传 `qp=0` 仍为有损编码；需要真无损请改用 `ffv1` 或软件 `libx265`（`x265-params=lossless=1`） |
| **转换路径** | `state.convert == "gpu"` | D3D11VA 零拷贝直出（`yuv420p` / `yuv420p10le` → 实际打开 `p010le`） |
| **可用 `rc` 枚举** | `cqp`、`cbr`、`vbr_peak`、`vbr_latency`、`qvbr`、`hqvbr`、`hqcbr` | **没有 NVENC 的 `vbr` 或 `cq`**；传入 `rc=vbr` 会直接解析失败（`Unable to parse "rc" option value "vbr"`） |

---

## 2. `hevc_amf` 码控实测：8-bit 与 10-bit（HDR10）差异

> [!IMPORTANT]
> **同一组 `avOptions` 不能默认在 AMF 的 8-bit 与 10-bit 之间复用。**
>
> 实测发现 `hevc_amf` 在 **10-bit（`yuv420p10le` / HDR10）下会拒绝 `rc=qvbr` / `rc=hqvbr`**，但同一参数在 8-bit 下却能正常工作。开启 HDR10 时必须按 10-bit 单独选型并验证。

在 Radeon 780M（驱动 `32.0.32029.2010`）上的 `hevc_amf` 实测矩阵：

| `avOptions` | 8-bit (`yuv420p`) | 10-bit (`yuv420p10le`) | 实测现象与说明 |
|---|---|---|---|
| `""`（空） | ✅ | ✅ (`p010le`) | 默认走固定目标码率：**1810×770 与 3384×1440 下均稳定输出约 19–20 Mbps**，几乎不随分辨率缩放 |
| `quality=15` | ✅ | ✅ | 可打开，但在默认码控限制下对最终画质/码率影响有限 |
| `rc=qvbr` / `rc=qvbr;qvbr_quality_level=25` | ✅ | ❌ | 10-bit 打开即失败：`encoder->Init() failed with error 10`（`AMF_NOT_SUPPORTED`） |
| `rc=hqvbr` / `preset=15;rc=qvbr` | ✅ | ❌ | 10-bit 同样报 `error 10` |
| `rc=vbr;b=60M` | ❌ | ❌ | 解析阶段即失败：AMF 无 `vbr` 常量（应使用 `vbr_peak` / `vbr_latency` 等枚举） |
| **`rc=cqp;qp_i=18;qp_p=20`**（或 `20`/`22`） | ✅ | ✅ | **10-bit 稳定可用且质量真正可控的推荐写法**，可绕开默认固定 ~20 Mbps 限制 |

### 选型建议

- **10-bit / HDR10 录制**：优先使用 **`rc=cqp`** 并直接给定 `qp_i` / `qp_p`（如 `rc=cqp;qp_i=18;qp_p=20`），或留空 `""` 接受默认约 20 Mbps 的保守输出；**不要在 10-bit 下传 `rc=qvbr` 或 `rc=hqvbr`**。
- **8-bit SDR 录制**：`rc=cqp` 依然最稳妥可控；若使用 `rc=qvbr` 等质量模式，建议配合实际成片码率与画质抽检，避免受默认目标码率限制。

---

## 3. `av1_amf` 64×16 画布补齐绿条（已知问题）

- **适用版本**：FFmpeg 9.0.2 + AMD Radeon 780M（驱动 `32.0.31041.1004` 实测；后续新驱动行为请以实际测试为准）。
- **现象**：`av1_amf`（8-bit `yuv420p` 与 10-bit `p010le` 均可复现，包含 HDR10）在编码时会将内部画布按 **`64×16` 向上补齐**（例如 `1920×1080` → `1920×1088`，`1810×770` → `1856×784`）并写入 AV1 sequence header，而容器与实际解码帧保持请求尺寸。
- **影响**：不应用 AV1 render crop 而直接按 sequence header 分配渲染画布的播放器，会在右侧/底部显示一条绿色条带。
- **决策与规避**：录制管线本身不做强制拉伸规避；用户侧可通过以下任一方式消除绿条：
  1. 改用 `hevc_amf` 或 CPU `libsvtav1`；
  2. 将输出宽高选为 `64×16` 的整数倍；
  3. 录制完成后在外部工具中按目标尺寸裁切并重封装。

---

## 4. 实测通过的 AMF HDR10 参考配置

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

## 5. 常见报错与排查速查

| 报错 / 现象 | 原因 | 处理方式 |
|---|---|---|
| `encoder->Init() failed with error 10`（`AMF_NOT_SUPPORTED`） | 常见于 `hevc_amf` 在 10-bit（HDR10）下传了 `rc=qvbr` / `rc=hqvbr` | 改用 `rc=cqp;qp_i=18;qp_p=20` 或清空 `avOptions` |
| `Unable to parse "rc" option value "vbr"` | 套用了 NVENC 专用 `rc=vbr` 语法 | AMF 枚举为 `cqp` / `cbr` / `vbr_peak` / `vbr_latency` / `qvbr` / `hqvbr` / `hqcbr`（10-bit 优先用 `cqp`） |
| `kStatusCudaUnavailable` | 在 AMF 编码器上请求了 `yuv444p` / `yuv444p10le` | AMF 硬件仅支持 4:2:0；改用 `yuv420p` / `yuv420p10le` 或软件编码器 |
| 空 `avOptions` 下成片码率固定约 19–20 Mbps | AMF 默认目标码控几乎不随分辨率上浮 | 改用 `rc=cqp` 并指定 `qp_i` / `qp_p` 控制画质 |
| `av1_amf` 成片右/底部绿条 | 编码画布按 `64×16` 向上补齐且播放器未应用 crop | 改用 `hevc_amf` / `libsvtav1`、宽高取 `64×16` 倍数，或后期裁切重封装 |

---

## 6. AMD 官方文档摘要与参考链接

以下内容整理自 GPUOpen AMF 官方仓库与 Wiki，用于解释上述枚举含义与 10-bit 码控兼容性差异：

### 6.1 官方码控模式定义
- **`CQP`（Constant QP / `CONSTANT_QP`）**：所有编码块使用固定量化参数，文件体积随画面复杂度自然波动。
  - **QP 范围差异**：AVC / HEVC 的 QP 范围为 **`0–51`**；AV1 的 `QPIndex` 范围为 **`0–255`**（不要把 HEVC 的 QP 数值直接套给 `av1_amf`）。
- **`CBR` / `PCVBR`（`vbr_peak`） / `LCVBR`（`vbr_latency`）**：分别对应恒定码率、峰值受限可变码率、以及面向低延迟/严格缓冲约束的可变码率。
- **`QVBR`（`QUALITY_VBR`）**：AMD 恒定画质可变码率模式（FFmpeg 对应选项 `qvbr_quality_level`，HEVC 常见默认约为 `23`），按场景复杂度动态分配码率，内部依赖复杂度分析与 Pre-Analysis（PA）。
- **`HQ-VBR` / `HQ-CBR`（`hqvbr` / `hqcbr`）**：依托 Pre-Analysis（PA）多遍分析的高质量码控模式。

### 6.2 10-bit 与 Pre-Analysis 兼容性背景
- 官方文档明确指出 AMF HEVC 与 AV1 硬件编码器均支持 10-bit HDR 管线（具体规格以 GPU 世代为准），但 `QVBR`、`HQ-VBR`、`HQ-CBR` 会隐式触发/依赖 Pre-Analysis（PA）；部分 AMF 运行时/驱动组合下，10-bit 表面与自动 PA 码控叠加时容易出现 `Init()` 失败（例如本机 780M 实测的 `error 10` / `AMF_NOT_SUPPORTED`）。因此 10-bit / HDR10 下 `rc=cqp` 是最稳妥、不依赖 PA 的方案。

### 6.3 官方链接索引
- **AMF Wiki 主页**：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/wiki
- **FFmpeg 中 AMF 参数与调优指南**：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/wiki/AMF-Encoder-Settings-and-Tuning-in-FFmpeg
- **AV1 编码器 Wiki 说明**：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/wiki/AV1-Encoder
- **原生 SDK API 文档**：
  - AVC / H.264：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/blob/master/amf/doc/AMF_Video_Encode_API.md
  - HEVC / H.265：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/blob/master/amf/doc/AMF_Video_Encode_HEVC_API.pdf
  - AV1：https://github.com/GPUOpen-LibrariesAndSDKs/AMF/blob/master/amf/doc/AMF_Video_Encode_AV1_API.md
