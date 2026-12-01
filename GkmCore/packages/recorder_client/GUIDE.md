# 录制参数配置与选型指南

本文档是 [IPC.md](IPC.md) 与 [record_ipc.py](record_ipc.py) 的配套选型参考，说明如何结合 `catalog` 与当前游戏 `state` 推导合法高效的录制参数，并规避已知管线边界。

---

## 1. 管线设计特性

1. **只录纯净视频流**
   - 后端封装纯视频流，不混入音频。需要音频时在游戏内按 `Ctrl + Alt + A` 导出 `.fsb`，录完后配合 [convert_fsb.py](./convert_fsb.py) 与 [AUDIO.md](./AUDIO.md) 解码混流。
2. **TimeLock 确定性步进**
   - 录制期间游戏时间锁定为 `Time.captureDeltaTime = 1 / live.fps` 逐帧推进。单帧渲染或编码耗时超出 `1 / fps` 时不会丢游戏帧，成片维持完整内容帧序列，只延长实际墙钟耗时。
3. **`fullSong` 自动起止**
   - 设 `live.fullSong = true` 后，进入 `recording` 时会尝试将 Live 时间轴倒回开头播放（不支持 seek 时退化为从当前位置录）。
   - 当底层 `timeline.duration > 0`（暴露为录制态下的 `state.durationSeconds`）时，引擎在 `duration - 0.5s` 处自动停录，避开结尾淡出与黑屏过渡；若 `durationSeconds <= 0`（`idle` 固定为 `-1`），则不会自动停录。
4. **`start` 异步投递且失败不降级**
   - `start` 返回 `{"queued": true}` 仅代表已入队到游戏线程；后续校验、渲染目标重建或编码器打开失败不会自动替换参数，而是写入 `state.error` 并退回 `idle`。

---

## 2. `record_ipc.py` 命令速查

```powershell
# 1. 握手校验（protocol == 6），同时拿到 gameDir 与当前 state
python -B record_ipc.py call hello --pretty

# 2. 获取编码器能力摘要（--encoder 可按名查看单个编码器的完整 options[]）
python -B record_ipc.py call catalog --summary --timeout 20
python -B record_ipc.py call catalog --encoder hevc_nvenc --timeout 20 --pretty

# 3. 按需单独刷新 state（例如等待用户进入 Live 后）
python -B record_ipc.py call state --pretty

# 4. 订阅监测（--until-idle 在活跃会话回到 idle 后自动退出，另支持 --duration / --max-events）
python -B record_ipc.py watch --until-idle --interval 100
python -B record_ipc.py call start --params @start.json

# 5. 手动停止
python -B record_ipc.py call stop
```

---

## 3. 参数决策顺序与 `catalog` 解读

按以下链路逐层收敛参数，可避免后层配置与前层能力冲突：

```text
确定目标（日常分享 / 后期母带 / HDR10）
  → 筛出编码器 (hardware / family / supports8Bit / supports10Bit / cuda444)
  → 确定 pixelFormat（硬件不支持 4:2:2，仅 cuda444=true 的 NVENC 可选硬件 4:4:4）
  → 配置色彩管线（SDR 或 HDR10 参数）
  → 依据 state.look 确定清晰度档位（targetShortEdge / supersample）、构图（expandMode）与缩放（outWidth / outHeight）
  → 选定 fps、container、movflags / ioBufferMb 与极简 avOptions
```

### `catalog.encoders[]` 字段含义

| 字段 | 用途 |
|---|---|
| `family` | 编码家族：`h264`、`hevc`、`av1`、`ffv1` |
| `hardware` | `true` 走 D3D11/CUDA 硬件零拷贝；`false` 走软件编码器（通过 GPU 着色器转换后读回） |
| `supports8Bit` / `supports10Bit` | 本机当前显卡与驱动是否通过 8-bit / 10-bit 打开探测 |
| `cuda444` | 本机适配器是否支持 D3D11-CUDA 互操作且该编码器属于 `*_nvenc` |
| `pixelFormatMask` | **注入运行态下硬件编码器固定返回 `0`**；硬件格式应改用 `hardware` + `supports8Bit` + `supports10Bit` + `cuda444` 推导，软件编码器才会填充该掩码 |

---

## 4. 编码器、像素格式与管线验收

### 4.1 编码器选择

- **硬件优先（`*_nvenc` / `*_amf` / `*_qsv`）**：探测阶段已按游戏使用的显卡 `VendorId` 过滤，通常只出现对应厂商编码器；一般优先级为 `hevc_*` / `av1_*`（支持 10-bit 与 HDR）>`h264_*`（仅 8-bit SDR，兼容性最高）。
- **软件编码（`libx265` / `libx264` / `libsvtav1` / `ffv1`）适用场景**：需要 `4:2:2`、非 NVIDIA 环境需要 `4:4:4`、硬件缺少 10-bit/无损支持或需要 `ffv1`。因有 TimeLock 保护，软编只耗时更长而不丢帧。

### 4.2 像素格式（`settings.pixelFormat`）

合法值为 `""`（空，自动选择）或 `yuv420p`、`yuv422p`、`yuv444p`、`yuv420p10le`、`yuv422p10le`、`yuv444p10le`：

| 像素格式 | 色度 / 位深 | 硬件路径支持 | 软件路径读回 | 适用场景 |
|---|---|---|---|---|
| `""`（空） | 自动（SDR 8-bit / HDR 10-bit 4:2:0） | 全支持 | GPU `nv12` / `p010` | 省心默认 |
| `yuv420p` | 4:2:0 8-bit | 需 `supports8Bit: true`（`NV12`） | GPU `nv12` | 日常 SDR 分享、通用兼容 |
| `yuv420p10le` | 4:2:0 10-bit | 需 `supports10Bit: true`（`P010`） | GPU `p010` | HDR10 直录、10-bit 抗色带 |
| `yuv444p` | 4:4:4 8-bit | **仅限 `cuda444: true` 且支持 4:4:4 的 NVENC** | GPU `yuv444` | 锐利边缘与高频色彩（SDR） |
| `yuv444p10le` | 4:4:4 10-bit | **仅限 `cuda444: true` 且支持 4:4:4 的 NVENC**（映射 `yuv444p16le`/`yuv444p10msble`） | GPU `yuv444` | 高规格母带（SDR/HDR） |
| `yuv422p` / `yuv422p10le` | 4:2:2 8/10-bit | **不支持**（打开时拒绝） | GPU `yuv444` + `sws_scale` | 仅软件编码特定需求 |

> [!WARNING]
> **硬件 4:4:4 边界**：因硬件编码器 `pixelFormatMask` 为 `0`，在 `cuda444: false` 的环境请求 `yuv444p`/`yuv444p10le` 不会在静态校验被拦截，而是在打开阶段报 `kStatusCudaUnavailable`。此外，`cuda444: true` 仅说明通道可用，具体格式与无损能力（例如 `av1_nvenc` 不支持 4:4:4 与无损、`h264_nvenc` 无 10-bit）仍以 NVIDIA 官方矩阵为准：[Video Encode and Decode Support Matrix](https://developer.nvidia.com/video-encode-decode-support-matrix#geforce)。

### 4.3 已知编码器特性

- **`av1_nvenc`**：Ada / Blackwell 仅支持 4:2:0（8/10-bit），不支持 4:4:4、4:2:2 及无损（`tune=lossless` 或 `qp=0` 会被拒绝，最小 QP 为 1）。
- **AMD AMF（`*_amf`）**：仅 4:2:0、无数学无损；10-bit 与 8-bit 码控枚举兼容性不同（10-bit 下 `rc=qvbr`/`hqvbr` 会失败，需改用 `rc=cqp`）；`av1_amf` 存在 `64×16` 补齐导致部分播放器绿条现象。完整实测见 [AMF.md](AMF.md)。
- **`libsvtav1`（SVT-AV1 `v4.2.0` ~ `v4.3.0` 实测）**：仅支持 `yuv420p` / `yuv420p10le`；无损必须写 `svtav1-params=lossless=1`（`qp=0` 会被静默忽略并退化为 CRF 35，`crf=0` 也不是无损）。实测 8-bit 无损位精确，但在 FFmpeg 9.0.2（SVT-AV1 `v4.2.0-123` / `v4.2.0-230`）及独立 `SvtAv1EncApp` `v4.2.0` / `v4.3.0` 上，**10-bit 无损在帧间预测路径仍存在码值漂移**；10-bit 真无损请改用 `libx265`（`x265-params=lossless=1`）、`ffv1` 或 `hevc_nvenc`（`tune=lossless`）。

### 4.4 运行时管线验收（`state`）

进入 `recording` 后核对以下两项：

- **`state.convert`**：`gpu`（硬件零拷贝）、`nv12` / `p010` / `yuv444`（GPU 着色器转换后 CPU 读回）为正常高效路径；若意外出现 `rgba` 应及时排查源纹理或像素格式请求（HDR 与 10-bit 禁止走 `rgba`）。
- **`state.actualPixelFormat`**：编码器最终打开的实际 FFmpeg 格式，例如 NVENC `yuv444p10le` 会映射为 `yuv444p16le`（或 `yuv444p10msble`），AMF `yuv420p10le` 会打开为 `p010le`。

---

## 5. SDR 与 HDR10 色彩配置

### 5.1 SDR（`hdr: false`）

- 固定 BT.709，且 `colorRange` 始终解析为 `1`（Full）。

### 5.2 HDR10（`hdr: true`）

启用后输出 BT.2020 + ST.2084 PQ，并切换到双缓冲 `ARGBHalf` 捕获：

- **前置校验**：`encoder` 必须非 H.264 且 `supports10Bit == true`；`pixelFormat` 必须为 `""` 或 10-bit 格式。

| 参数 | 范围与默认 | 说明 |
|---|---|---|
| `colorRange` | `0` (Limited) / `1` (Full)；默认 `1` | 默认 Full；需兼容按 Limited 解码的电视或旧播放器时可改为 `0` |
| `hdrPaperWhiteNits` | `50.0..500.0`；默认 `203.0` | SDR 漫反射白参考亮度（ITU-R BT.2408），控制常规画面基线亮度 |
| `hdrMaxNits` | `hdrPaperWhiteNits..10000.0`；默认 `4000.0` | `hdrRollOff: true` 时作为 BT.2390 EETF 目标峰值并写入 `MDCV` 的 `max_luminance` |
| `hdrRollOff` | `true` / `false`；默认 `true` | `true` 对超高高光做平滑滚降；`false` 跳过滚降直接按 `10000` nits 上限编码（适合自留母带后期处理） |
| `hdrClli` | `true` / `false`；默认 `false` | 是否写入 `CLLI`（`MaxCLL` 取有效峰值，`MaxFALL` 取 `hdrPaperWhiteNits`）；目标端依赖静态 HDR 映射时建议设为 `true` |

- **HDR10 元数据验收**：`ffprobe` 并非工具包自带组件。有 `ffprobe` 时用 `ffprobe -v error -show_entries stream_side_data <文件>` 检查 `Mastering display metadata` 与（如开启）`Content light level metadata`；无 `ffprobe` 时可用 Python 标准库按 ISO-BMFF box 跳过 `mdat` 解析 `colr`（`nclx`）、`mdcv` 与 `clli`。
- **后期转 SDR**：详见 [TONEMAP.md](TONEMAP.md)（重点是将 `zscale` 的 `npl` 对齐录制时的 `hdrPaperWhiteNits`，可选高光压缩或复刻游戏原生 `[0, 1]` 截断）。

---

## 6. 清晰度档位、画幅构图与帧率

`live.look` 控制 Stage 1（游戏渲染 RT），停录或退出 Live 后自动还原，不写入游戏配置；`settings.outWidth` / `outHeight` 控制 Stage 2（导出编码尺寸）。

### 6.1 `live.look` 参数与构图边界

游戏没有固定不变的“1× 原分辨率”，**当前渲染尺寸的真实基线永远是 `state.look.sourceWidth × sourceHeight`**，`targetShortEdge` 与 `supersample` 本质上是显式选择的画质清晰度档位：

| 参数 | 取值与语义 | 说明 |
|---|---|---|
| `expandMode` | `-1` 保持；`0` Native；`1` Fill；`2` 16:9；`3` 21:9 | **只改清晰度时不该修改它**。`0` 保持游戏原生宽幅（约 `2.35:1`）；`1` 按窗口比例 `fillAspect` 重写 3D 相机比例并做焦距补偿（改变视野构图）；`2` / `3` 强制将 RT 与相机比例锁定为 `16:9` / `21:9`（窗口比例不同时加黑边适配） |
| `targetShortEdge` | `0` 保持；`128..16384` 显式锁定短边像素 | 优先度高于 `supersample`（两者同设时 `targetShortEdge` 生效） |
| `supersample` | `0` 保持当前；`1.0..16.0` 面积倍率 | 传 `0` 会沿用玩家当前 `state.look.supersample`（例如游戏默认配置为 `4.0`，宽高各 2×） |
| `sweatLevel` | `-1` 保持；`0` 自然；`1` 去高光；`2` 无汗 | 按需临时覆盖 |

**如何推算长边与输出尺寸**：
- 当 `expandMode == 1`（Fill）时，画幅跟随窗口比例 **`state.look.fillAspect`**，短边确定后长边约为 `shortEdge * fillAspect`；
- 当 `expandMode == -1`（非 Fill 时）/ `0` / `2` / `3` 下，`fillAspect` 仅代表窗口比例而非当前 RT 比例，长边必须按 **`sourceWidth / sourceHeight`** 计算。

### 6.2 `outWidth` / `outHeight` 与常见策略

- **显式高分直录（推荐）**：`expandMode: -1`，按需设置 `targetShortEdge`（如 `1440` / `2160`），`outWidth: 0, outHeight: 0`。渲染尺寸即输出尺寸，既不改动当前构图，也不经额外缩放。
- **沿用当前 RT 档位直录**：`expandMode: -1, targetShortEdge: 0, supersample: 0, outWidth: 0, outHeight: 0`（输出即 `sourceWidth × sourceHeight`）。
- **GPU Lanczos-3 缩放**：设置 `outWidth` / `outHeight`（`0` 跟随或 `16..8192`，偶对齐）。只填单边时另一边等比推算；双边偏差超过 `1%` 时按短边基准等比计算，不会拉伸。超采样抗锯齿降采样建议控制在 `1.25x` 以内；避免低分辨率渲染后再做 GPU 放大。

### 6.3 帧率（`live.fps`）

范围 `30..240`（默认 `60`）。对严格恒定帧率时间轴敏感时，留意第 7.1 节容器差异。

---

## 7. 容器、写盘缓冲与兼容标签

### 7.1 `mp4` vs `matroska` (`mkv`)

> `catalog.containers` 返回 `["mp4", "matroska"]`，`"mkv"` 为 `matroska` 的入参别名。

| 容器 | 特性 | 适用场景 |
|---|---|---|
| `mp4` | 精确有理数时间基（`1 / fps`），`60` / `120` / `240` fps PTS 间隔严格均匀；但末尾写入 `moov` 前若进程崩溃文件将不可直接播放 | **需要严格 CFR 与直接分享的绝大多数场景** |
| `matroska`（`mkv`） | 流式簇结构，中途崩溃大概率保留已写画面，支持 `ffv1`；但使用标准 `1/1000` 秒时间基（1ms 精度），`60fps` 会量化为 `16/17ms` 交替，`120fps` 为 `8/9ms`，`240fps` 为 `4/5ms`，部分 NLE 会识别为 VFR | `ffv1` 无损、超长时防坏档录制、高码率母带（后期可 `-fps_mode cfr -r 60` 重定时间基） |

### 7.2 `movflags`、`ioBufferMb` 与 HEVC 标签

- `ioBufferMb`（`0..512`，单位 MiB）可缓冲超高码率下的磁盘随机小块写入，建议 `8..64`。
- **互斥规则**：`movflags` 中只要包含 `faststart`，写入结束需回读重写文件，引擎会自动绕过 `ioBufferMb`。追求高吞吐稳写时不要加 `+faststart`（可在外部混流音频时补加）。
- **HEVC `hev1` 兼容性**：直出 HEVC MP4 默认使用 `hev1`（且无 `+faststart` 时 `moov` 在 `mdat` 之后）。面向 QuickTime / Safari / iOS 或网页边下边播时，录完可无损重封装一次：
  ```powershell
  ffmpeg -i <输入> -c copy -tag:v hvc1 -movflags +faststart <输出>
  ```

---

## 8. `avOptions` 原则与厂商码控

### 8.1 使用原则

录制阶段以稳定性与干净源为先，仅在 `avOptions`（`key=value;key=value`，支持换行及 `#` / `//` 注释）中填写基础 `preset`/`tune`、质量控制模式和兼容必要项；精细压制留到后期二次处理。

### 8.2 选项查表与接管键

- 编码器私有参数全量列在 `catalog.encoders[i].options[]`（含 `kind`、`hasRange`、`min`/`max`、`default`、`enums[]`）。
- 通用 `AVCodecContext` 键（`b`、`maxrate`、`bufsize`、`g` 等）虽不出现在 `options[]` 中，仍可直接传入 `avOptions`。
- **录制器接管键（传入会被静默忽略）**：`width`、`height`、`pix_fmt`、`framerate`、`video_size`、`pixel_format`、`time_base`、`flags`、`color_range`、`colorspace`、`color_primaries`、`color_trc`、`chroma_sample_location`。

### 8.3 NVENC 码控与百兆封顶说明

`rc=vbr;cq=...` 适用于 NVIDIA NVENC，**不要套用到 AMD AMF**。在 VBR + CQ 模式下，NVENC 仍把 `maxrate` 与 `level` / `tier` 当作硬上限，而默认 `level=auto` + `tier=main` 在 HEVC Main Tier 下有 **120 Mbps** 上限：

1. **继续用 VBR + CQ**：显式设 `b=0`、足够大的 `maxrate`/`bufsize`（FFmpeg `av_opt_set` 对 `INT64` 支持 `M`/`k` 后缀，例如 `maxrate=400M;bufsize=800M` 等价于 `maxrate=400000000;bufsize=800000000`），并显式配 `level` + `tier=high`（如 `level=6.1;tier=high`；`av1_nvenc` 的 `tier` 枚举值为 `1`）。注意 `tier=high` 仅当码率真实触及 120 Mbps 上限时才产生可观测作用，且常规码流可通过 MP4 `hvcC` 字节确认 `tier=high` 标记。
2. **改用恒定 QP**：`rc=constqp;qp=<值>`，绕开 VBR 码率上限（极高规格仍可按需配合 `level` + `tier=high`）。
3. **HEVC 真无损**：`hevc_nvenc` 使用 `tune=lossless`（`rc=constqp;qp=0` 不是无损）。

### 8.4 AMD AMF 与其他编码器

- AMD `*_amf` 的码控矩阵（含 10-bit 禁用 `qvbr`、必须用 `rc=cqp`）、`av1_amf` 绿条处理与官方链接见 [AMF.md](./AMF.md)。硬件能力随 GPU 与驱动差异较大，换环境需重测。
- 其余编码器按第 8.1 节原则查阅对应 `catalog.encoders[].options[]` 填写，或留空使用默认配置。

---

## 9. 常见报错与运行状态排错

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
| 打开编码器失败 / `AMF error 10` | `avOptions` 键名、值域错误，或 10-bit AMF 误用 `rc=qvbr` | 对照 `catalog --encoder <name>` 与 [AMF.md](AMF.md) 修正（10-bit AMF 改 `rc=cqp`） |
| 录制中 `state.convert == "rgba"` | 退回 CPU 全尺寸 RGBA 读回 | 核对 `pixelFormat` 与源纹理格式，尽量回到 `4:2:0` / `4:4:4` 管线 |
| `av1_amf` 成片右/底侧绿条 | `64×16` 编码画布补齐且播放器未做 render crop | 改用 `hevc_amf` / `libsvtav1`、取 `64×16` 倍数尺寸或后期裁切重封 |
| `writeErrors > 0` 提前停止 | 输出目录不存在、权限不足或磁盘满 | 启动前确保 `settings.path` 的父目录已存在且可写 |
