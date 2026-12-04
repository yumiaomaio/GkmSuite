# 录制参数配置与选型指南

本文档是 [SKILL.md](../SKILL.md) 的通用参数决策与排错参考，说明如何结合 `hello` / `catalog` 与当前游戏 `state` 推导合法高效的录制参数；单厂商硬件编码细节见 [ENCODER_NVENC.md](./ENCODER_NVENC.md) 与 [ENCODER_AMF.md](./ENCODER_AMF.md)，底层协议 Schema 见 [IPC.md](./IPC.md)。

---

## 1. 参数决策顺序与 `hello` / `catalog` 解读

按以下链路逐层收敛参数，可避免后层配置与前层能力冲突：

```text
确定目标（SDR / HDR10 / 无损归档）
  → 筛出编码器 (hardware / family / supports8Bit / supports10Bit / cuda444)
  → 确定 pixelFormat（硬件不支持 4:2:2，仅 cuda444=true 的 NVENC 可选硬件 4:4:4）
  → 配置色彩管线（SDR 或 HDR10 参数）
  → 依据 state.look 确定清晰度档位（targetShortEdge / supersample）、构图（expandMode）与缩放（outWidth / outHeight）
  → 选定 fps、container、movflags / ioBufferMb 与 avOptions
```

### `hello` 与 `catalog.encoders[]` 返回结构与字段含义

`hello` 返回核心字段示例（`gameDir` 为游戏主程序所在目录，末尾已带 `\`）：

```json
{
  "protocol": 6,
  "features": ["push"],
  "gameDir": "C:\\Program Files\\gakumas\\",
  "pid": 12345,
  "state": { "recording": false, "pending": false, "live": true, "phase": "idle", "..." : "..." }
}
```

`catalog.encoders[]` 字段含义：

| 字段 | 用途 |
|---|---|
| `name` | 编码器标识名（填入 `settings.encoder` 与 `--encoder`），如 `"hevc_nvenc"`、`"av1_nvenc"`、`"hevc_amf"`、`"libx265"` |
| `description` | 编码器人类可读描述 |
| `family` | 编码家族：`h264`、`hevc`、`av1`、`ffv1` |
| `hardware` | `true` 走 D3D11/CUDA 硬件零拷贝；`false` 走软件编码器（通过 GPU 着色器转换后读回） |
| `supports8Bit` / `supports10Bit` | 本机当前显卡与驱动是否通过 8-bit / 10-bit 打开探测 |
| `cuda444` | 本机适配器是否支持 D3D11-CUDA 互操作且该编码器属于 `*_nvenc` |
| `pixelFormatMask` | **注入运行态下硬件编码器固定返回 `0`**（改用 `hardware` + `supports8Bit` + `supports10Bit` + `cuda444` 推导）；软件编码器按位填充：`1` (`1<<0`) `yuv420p`、`2` (`1<<1`) `yuv422p`、`4` (`1<<2`) `yuv444p`、`8` (`1<<3`) `yuv420p10le`、`16` (`1<<4`) `yuv422p10le`、`32` (`1<<5`) `yuv444p10le` |
| `options[]` | 编码器私有 AVOption 表（`--summary` 下会省略，用 `--encoder <name>` 单独查看） |

单条 `catalog` 编码器（含 `options[]` 与 `enums[]`）示例：

```json
{
  "name": "hevc_nvenc",
  "description": "NVIDIA NVENC hevc encoder",
  "family": "hevc",
  "hardware": true,
  "supports8Bit": true,
  "supports10Bit": true,
  "pixelFormatMask": 0,
  "cuda444": true,
  "options": [
    {
      "name": "preset",
      "help": "Set the encoding preset",
      "unit": "preset",
      "kind": "int",
      "min": 0.0,
      "max": 18.0,
      "hasRange": true,
      "default": "p4",
      "enums": [
        { "name": "p1", "value": 12, "help": "fastest (lowest quality)" },
        { "name": "p7", "value": 18, "help": "slowest (best quality)" }
      ]
    }
  ]
}
```

---

## 2. 编码器、像素格式与软编边界

### 2.1 编码器选择与硬件能力总览

- **硬件优先（`*_nvenc` / `*_amf` / `*_qsv`）**：探测阶段已按游戏使用的显卡 `VendorId` 过滤，通常只出现对应厂商编码器（双显卡笔记本若只看到核显编码器，需在 Windows 图形设置中为游戏指定高性能独显）；一般优先级为 `hevc_*` / `av1_*`（支持 10-bit 与 HDR）>`h264_*`（仅 8-bit SDR，兼容性最高）。
- **软件编码（`libx265` / `libx264` / `libsvtav1` / `ffv1`）适用场景**：需要 `4:2:2`、非 NVIDIA 环境需要 `4:4:4`、硬件缺少 10-bit/无损支持或需要 `ffv1`。因有 TimeLock 保护，软编只耗时更长而不丢帧。
- **切勿跨厂商混用 `rc` / `avOptions`**：NVENC 的 `rc=vbr;cq=...` 在 AMF 上会直接解析失败；AMF 的 `rc=cqp` / `qp_i` / `qp_p` 仅用于 AMF。

| 维度 | NVIDIA NVENC (`*_nvenc`) → [ENCODER_NVENC.md](./ENCODER_NVENC.md) | AMD AMF (`*_amf`) → [ENCODER_AMF.md](./ENCODER_AMF.md) |
|---|---|---|
| **GPU 转换路径** | `state.convert == "gpu"`（D3D11 / CUDA 零拷贝） | `state.convert == "gpu"`（D3D11VA 零拷贝） |
| **4:2:0 支持** | `yuv420p` (8-bit)、`yuv420p10le` (10-bit `P010`；`h264_nvenc` 仅 8-bit) | `yuv420p` (8-bit `NV12`)、`yuv420p10le` (10-bit `P010`；`h264_amf` 仅 8-bit) |
| **硬件 4:4:4** | 仅当 `cuda444 == true` 且家族支持时可用（`hevc_nvenc` / `h264_nvenc` 支持；`av1_nvenc` 不支持） | **不支持**（`cuda444` 恒为 `false`，强行请求会报 `kStatusCudaUnavailable`） |
| **4:2:2 支持** | **不支持**（需改用软件编码器） | **不支持**（需改用软件编码器） |
| **数学无损** | `hevc_nvenc` 支持 **`tune=lossless`**（`av1_nvenc` 不支持无损） | **不支持**（`qp=0` 仍为有损；真无损用 `ffv1` / `libx265`） |
| **常用码控写法** | `rc=vbr;cq=...;b=0`（须显式解封 `level` / `tier`）或 `rc=constqp;qp=...` | 10-bit 用 **`rc=cqp;qp_i=...;qp_p=...`** 或 `rc=vbr_peak`（禁用 `qvbr`/`hqvbr`/`preanalysis`） |
| **HDR10 常见组合** | `av1_nvenc` / `hevc_nvenc` + `yuv420p10le`（`cuda444: true` 时可选 `yuv444p10le`） | `hevc_amf`（全码段稳健）/ `av1_amf`（`≤30M` 中低码）+ `yuv420p10le` |

### 2.2 像素格式（`settings.pixelFormat`）

合法值为 `""`（空，自动选择）或 `yuv420p`、`yuv422p`、`yuv444p`、`yuv420p10le`、`yuv422p10le`、`yuv444p10le`：

| 像素格式 | 色度 / 位深 | 硬件路径支持 | 软件路径读回 | 定位与说明 |
|---|---|---|---|---|
| `""`（空） | 自动（SDR 8-bit / HDR 10-bit 4:2:0） | 全支持 | GPU `nv12` / `p010` | 按 `hdr` 自动推导 |
| `yuv420p` | 4:2:0 8-bit | 需 `supports8Bit: true`（`NV12`） | GPU `nv12` | 8-bit 4:2:0，通用兼容最广 |
| `yuv420p10le` | 4:2:0 10-bit | 需 `supports10Bit: true`（`P010`） | GPU `p010` | HDR10 或 10-bit 4:2:0 抗色带 |
| `yuv444p` | 4:4:4 8-bit | **仅限 `cuda444: true` 且支持 4:4:4 的 NVENC** | GPU `yuv444` | 8-bit 全色度（SDR 无色度抽样） |
| `yuv444p10le` | 4:4:4 10-bit | **仅限 `cuda444: true` 且支持 4:4:4 的 NVENC**（映射 `yuv444p16le`/`yuv444p10msble`） | GPU `yuv444` | 10-bit 全色度（SDR / HDR10） |
| `yuv422p` / `yuv422p10le` | 4:2:2 8/10-bit | **不支持**（打开时拒绝） | GPU `yuv444` + `sws_scale` | 仅软件编码特定需求 |

> [!WARNING]
> **硬件 4:4:4 边界**：因硬件编码器 `pixelFormatMask` 为 `0`，在 `cuda444: false` 的环境请求 `yuv444p`/`yuv444p10le` 不会在静态校验被拦截，而是在打开阶段报 `kStatusCudaUnavailable`。此外，`cuda444: true` 仅说明通道可用，具体格式与无损能力仍以 NVIDIA 官方矩阵为准：[Video Encode and Decode Support Matrix](https://developer.nvidia.com/video-encode-decode-support-matrix#geforce)。

### 2.3 软件编码器特性

- **`libsvtav1`**：仅支持 `yuv420p` / `yuv420p10le`；无损必须写 `svtav1-params=lossless=1`（`qp=0` 会被静默忽略并退化为 CRF 35，`crf=0` 也不是无损）。基于 FFmpeg 9.0.2（SVT-AV1 `v4.2.0-123` / `v4.2.0-230`）与独立 `SvtAv1EncApp` `v4.2.0` / `v4.3.0` 实测：8-bit 无损位精确，**10-bit 无损在帧间预测路径存在码值漂移**（随包运行时 FFmpeg 9.1 尚未重测）；10-bit 真无损需选用 `libx265`（`x265-params=lossless=1`）、`ffv1` 或 `hevc_nvenc`（`tune=lossless`）。
- **其他软件编码器（`libx265` / `libx264` / `ffv1`）**：查阅 `catalog.encoders[].options[]` 与 `pixelFormatMask` 配置；`ffv1` 需搭配 `matroska` / `mkv` 容器。

---

## 3. SDR 与 HDR10 色彩配置

### 3.1 SDR（`hdr: false`）

- 固定 BT.709，且 `colorRange` 始终解析为 `1`（Full）。

### 3.2 HDR10（`hdr: true`）

启用后输出 BT.2020 + ST.2084 PQ，并切换到双缓冲 `ARGBHalf` 捕获：

- **前置校验**：`encoder` 必须非 H.264 且 `supports10Bit == true`；`pixelFormat` 必须为 `""` 或 10-bit 格式。

| 参数 | 范围与默认 | 说明 |
|---|---|---|
| `colorRange` | `0` (Limited) / `1` (Full)；默认 `1` | 默认 Full；需兼容按 Limited 解码的电视或旧播放器时可改为 `0` |
| `hdrPaperWhiteNits` | `50.0..500.0`；默认 `203.0` | SDR 漫反射白参考亮度（ITU-R BT.2408），控制常规画面基线亮度 |
| `hdrMaxNits` | `hdrPaperWhiteNits..10000.0`；默认 `4000.0` | `hdrRollOff: true` 时作为 BT.2390 EETF 目标峰值并写入 `MDCV` 的 `max_luminance` |
| `hdrRollOff` | `true` / `false`；默认 `true` | `true` 对超高高光做平滑滚降；`false` 跳过滚降直接按 `10000` nits 上限编码（适合自留母带后期处理） |
| `hdrClli` | `true` / `false`；默认 `false` | 是否写入 `CLLI`（`MaxCLL` 取有效峰值，`MaxFALL` 取 `hdrPaperWhiteNits`）；目标端依赖静态 HDR 映射时建议设为 `true` |

- **HDR10 元数据验收**：见 [SKILL.md](../SKILL.md) Step 5；**后期转原生 SDR**：见 [TONEMAP.md](./TONEMAP.md)（含输入 `color_range` 探测、`npl=203` 对齐与 8-bit / 10-bit × TV / Full 转换链）。

---

## 4. 清晰度档位、画幅构图与帧率

`live.look` 控制 Stage 1（游戏渲染 RT），停录或退出 Live 后自动还原，不写入游戏配置；`settings.outWidth` / `outHeight` 控制 Stage 2（导出编码尺寸）。

### 4.1 `live.look` 参数与构图边界

游戏没有固定不变的“1× 原分辨率”，**当前渲染尺寸的真实基线永远是 `state.look.sourceWidth × sourceHeight`**，`targetShortEdge` 与 `supersample` 本质上是显式选择的画质清晰度档位；需要精确像素宽高时优先使用 `targetShortEdge`，勿凭 `supersample` 反推基准分辨率：

| 参数 | 取值与语义 | 说明 |
|---|---|---|
| `expandMode` | `-1` 保持；`0` Native；`1` Fill；`2` 16:9；`3` 21:9 | **会真实扩展 3D 渲染画面，成片本身永不带黑边**。`0` 保持游戏原生宽幅（通常约 `2.35:1`，特殊兼容场景为 `16:9`）；`1` 按窗口比例 `fillAspect`、`2`/`3` 按 `16:9`/`21:9` **真实改写 3D 相机 `aspect`、物理焦距补偿与 RenderTarget 尺寸**（例如 `16:9` 会上下扩展出更多舞台视野）。所谓「窗口比例不同时加黑边」仅针对游戏屏幕预览显示，**导出视频本体永远是纯净满幅无黑边**。只改清晰度不改构图时保持 `-1` |
| `targetShortEdge` | `0` 保持；`128..16384` 显式锁定短边像素 | 优先度高于 `supersample`（两者同设非 `0` 时跳过对 `supersample` 的校验并以 `targetShortEdge` 为准；此时 `Config::liveSupersampleRatio` 不会被改写，**`state.look.supersample` 仍回显玩家原配置值**，实际生效尺寸以 `state.look.sourceWidth × sourceHeight` 与 `state.width × height` 为准） |
| `supersample` | `0` 保持当前；`1.0..16.0` 面积倍率 | 传 `0` 会沿用玩家当前 `state.look.supersample`（例如游戏默认配置为 `4.0`，宽高各 2×） |
| `sweatLevel` | `-1` 保持；`0` 自然；`1` 去高光；`2` 无汗 | 按需临时覆盖 |

**如何推算长边与输出尺寸**：
- `expandMode == -1`（保持当前）：沿用当前 RT 比例 `sourceWidth / sourceHeight`；
- `expandMode == 1`（Fill）：跟随窗口比例 **`state.look.fillAspect`**，长边约为 `shortEdge * fillAspect`；
- `expandMode == 0 / 2 / 3`（显式切换目标画幅）：`fillAspect` 仅代表窗口比例而非目标 RT 比例，长边必须按**目标固定比例**推算——`2` 为 `16 / 9`、`3` 为 `2.35`、`0` 为原生 `2.35`（或特殊兼容场景下的 `16 / 9`），即使当前处于不同画幅下也按目标比例计算。

### 4.2 `outWidth` / `outHeight` 与常见策略

- **显式高分直录**：`expandMode: -1`，按需设置 `targetShortEdge`（如 `1440` / `2160`），`outWidth: 0, outHeight: 0`。渲染尺寸即输出尺寸，既不改动当前构图，也不经额外缩放。
- **沿用当前 RT 档位直录**：`expandMode: -1, targetShortEdge: 0, supersample: 0, outWidth: 0, outHeight: 0`（输出即 `sourceWidth × sourceHeight`）。
- **GPU Lanczos-3 缩放**（`ResolveOutputSize` 规则）：设置 `outWidth` / `outHeight`（`0` 跟随或 `16..8192`），超采样抗锯齿降采样建议控制在 `1.25x` 以内，避免低分辨率渲染后再做 GPU 放大：
  - **只填单边（另一边为 `0`）**：直接以 `aspect = srcWidth / srcHeight` 四舍五入推算另一边（`height = lround(outWidth / aspect)` 或 `width = lround(outHeight * aspect)`），**谁非 `0` 就以谁为基准**，不涉及短边重选或 1% 偏差校验；
  - **双边都填非 `0`**：校验 `|requestedAspect / aspect - 1.0| > 0.01`。偏差 **≤ 1%** 时直接采纳请求宽高；偏差 **> 1%** 时取 `shortSide = min(outWidth, outHeight)`，**以源画面短边为基准等比推算新宽高**，防止画面拉伸；
  - **偶对齐与越界兜底**：所有分支最终都会执行 `width &= ~1; height &= ~1;`（向下取整到偶数，至多 1px 误差不再重算）；若偶对齐后任一边超出 `[16, 8192]`，则打日志并**静默回退为不缩放（`srcWidth × srcHeight`）**。

### 4.3 帧率（`live.fps`）

范围 `30..240`（默认 `60`）。对严格恒定帧率时间轴敏感时，留意第 5.1 节容器差异。

---

## 5. 容器、写盘缓冲与兼容标签

### 5.1 `mp4` vs `matroska` (`mkv`)

> `catalog.containers` 返回 `["mp4", "matroska"]`，`"mkv"` 为 `matroska` 的入参别名。

| 容器 | 特性 | 说明 |
|---|---|---|
| `mp4` | 精确有理数时间基（`1 / fps`），`60` / `120` / `240` fps PTS 间隔严格均匀；但末尾写入 `moov` 前若进程崩溃文件将不可直接播放 | 需要严格恒定帧率（CFR）时间基时选用 |
| `matroska`（`mkv`） | 流式簇结构，中途崩溃大概率保留已写画面，支持 `ffv1`；但使用标准 `1/1000` 秒时间基（1ms 精度），`60fps` 会量化为 `16/17ms` 交替，`120fps` 为 `8/9ms`，`240fps` 为 `4/5ms`，部分 NLE 会识别为 VFR | 需要流式防坏档或 `ffv1` 无损时选用（后期可 `-fps_mode cfr -r <fps>` 重定时间基） |

### 5.2 `movflags`、`ioBufferMb` 与 HEVC 标签

- `ioBufferMb`（`0..512`，单位 MiB）可缓冲超高码率下的磁盘随机小块写入，建议 `8..64`。
- **互斥规则**：`movflags` 中只要包含 `faststart`，写入结束需回读重写文件，引擎会自动绕过 `ioBufferMb`。追求高吞吐稳写时不要加 `+faststart`（可在外部混流音频或后期重封装时补加）。
- **HEVC `hev1` 兼容性**：直出 HEVC MP4 默认使用 `hev1`（且无 `+faststart` 时 `moov` 在 `mdat` 之后）。需要 `hvc1` 与前置 `moov` 时，可按 [SKILL.md](../SKILL.md) Step 5 无损重封装一次。

---

## 6. `avOptions` 通用规则与接管键

### 6.1 语法与推导原则

`avOptions`（`key=value;key=value`，支持换行及 `#` / `//` 注释；每段按**首个 `=`** 分割键值，因此支持 `svtav1-params=lossless=1` / `x265-params=lossless=1` 这类嵌套 `=`，多子参数以 `:` 连接，选项值内不可包含 `;`）**必须结合录制目标、分辨率、帧率与当前显卡能力推导，不要机械照搬示例或默认采用过分保守的码率/压缩配置**：
- 录制阶段优先保障画质与稳定性（例如 4K/30+fps 归档或二压母带应给足质量档位与码率上限，避免触发 Level 5.0/Main Tier 隐藏封顶或默认低码率限制）；
- 不确定选项键名、枚举值或编码器支持边界时，先按 [BENCHMARK.md](./BENCHMARK.md) 用随包 `<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe` 做 CLI 参数/合成流探针，或通过确认门禁后在游戏内做 3–5 秒短录实测后再开整曲正式录制。

### 6.2 选项查表与接管键

- 编码器私有参数全量列在 `catalog.encoders[i].options[]`（含 `kind`、`hasRange`、`min`/`max`、`default`、`enums[]`），厂商完整码控与调优分别见 [ENCODER_NVENC.md](./ENCODER_NVENC.md) 与 [ENCODER_AMF.md](./ENCODER_AMF.md)，其余编码器按第 6.1 节原则查表或留空使用默认配置。
- 通用 `AVCodecContext` 键（`b`、`maxrate`、`bufsize`、`g` 等）虽不出现在 `options[]` 中，仍可直接传入 `avOptions`。
- **录制器接管键（传入会被静默忽略）**：`width`、`height`、`pix_fmt`、`framerate`、`video_size`、`pixel_format`、`time_base`、`flags`、`color_range`、`colorspace`、`color_primaries`、`color_trc`、`chroma_sample_location`。

---

## 7. 运行时验收与常见报错排错

### 7.1 运行时管线验收（`state`）

进入 `recording` 后核对以下两项：

- **`state.convert`**：`gpu`（硬件零拷贝）、`nv12` / `p010` / `yuv444`（GPU 着色器转换后 CPU 读回）为正常高效路径；若意外出现 `rgba` 应及时排查源纹理或像素格式请求（HDR 与 10-bit 禁止走 `rgba`）。
- **`state.actualPixelFormat`**：编码器最终打开的实际 FFmpeg 格式，例如 NVENC `yuv444p10le` 会映射为 `yuv444p16le`（或 `yuv444p10msble`），AMF `yuv420p10le` 会打开为 `p010le`。

### 7.2 常见报错与运行状态排错

| 现象 / `state.error` | 常见原因 | 处理方式 |
|---|---|---|
| `catalog` 持续 `ready: false` | 启动初期后台探测未完成，或 FFmpeg DLL 缺失 | 间隔轮询重试；确认游戏目录依赖完整 |
| 缺少目标硬件编码器 | 探测按游戏 D3D11 适配器过滤，进程可能跑在核显 | 在 Windows 图形设置中为游戏指定高性能独显 |
| `not in Live` | 不在 Live 演出/回放场景 | 进入 Live 待 `state.live == true` 再调用 `start` |
| `HDR requires a 10-bit HEVC/AV1 encoder` | 开启 `hdr: true` 时选了 H.264 或无 10-bit 能力编码器 | 改用 `supports10Bit: true` 的 `hevc` / `av1` 编码器 |
| `HDR requires a 10-bit pixel format` | 开启 `hdr: true` 但传了 8-bit `pixelFormat` | 留空 `""` 或改用 `yuv420p10le` / `yuv444p10le` |
| `unsupported pixel format` | 编码器不支持该格式，或硬件路径传了 `4:2:2` | 硬件仅用 `4:2:0` 或（`cuda444: true` 时）`4:4:4`；`4:2:2` 用软编 |
| `kStatusCudaUnavailable` | 在 `cuda444: false` 环境请求硬件 `4:4:4` | 改用 `4:2:0` 或软件编码器 |
| `render target rebuild timeout` | 1.5s 内 RT 未稳定就绪、长宽比未完成对齐或开启 HDR Capture 后纹理未输出（如目标切换边界或 `targetShortEdge` 超限） | 确认处于正常 Live 渲染中后重试；检查 `targetShortEdge` 是否超出显卡/显存限制 |
| 打开编码器失败 / `AMF error 10` | `avOptions` 键名、值域错误，或 10-bit AMF 误用 `rc=qvbr` | 对照 `catalog --encoder <name>` 与 [ENCODER_NVENC.md](./ENCODER_NVENC.md) / [ENCODER_AMF.md](./ENCODER_AMF.md) 修正（10-bit AMF 改 `rc=cqp`） |
| 录制中 `state.convert == "rgba"` | 退回 CPU 全尺寸 RGBA 读回 | 核对 `pixelFormat` 与源纹理格式，尽量回到 `4:2:0` / `4:4:4` 管线 |
| `av1_amf` 成片右/底侧绿条 | `64×16` 编码画布补齐且播放器未做 render crop | 改用 `hevc_amf` / `libsvtav1`、取 `64×16` 倍数尺寸或后期裁切重封 |
| `writeErrors > 0` 提前停止 | 输出目录不存在、权限不足或磁盘满 | 启动前确保 `settings.path` 的父目录已存在且可写 |
