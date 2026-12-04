# NVIDIA NVENC 硬件编码指南（`hevc_nvenc` / `av1_nvenc` / `h264_nvenc`）

本文档汇总本项目中 **NVIDIA NVENC** 在录制管线与 FFmpeg 9.1 下的码控解锁、格式/无损边界、调优陷阱、参考实测档位、实战 `avOptions` 与常见报错排查。通用选型与 `pixelFormat` 规则见 [GUIDE.md](./GUIDE.md)，通用自测流程见 [BENCHMARK.md](./BENCHMARK.md)。

> **通用前提**：
> - `catalog.encoders[]` 按游戏 D3D11 适配器 `VendorId` 过滤；双显卡笔记本若只看到核显编码器，需在 Windows 图形设置中为游戏指定高性能独显。
> - 运行态下硬件编码器的 `pixelFormatMask` 固定返回 `0`，不可据此判断支持列表，应结合 `hardware`、`supports8Bit`、`supports10Bit`、`cuda444` 及下文能力边界推导。
> - **切勿跨厂商混用 `rc` / `avOptions`**：NVENC 的 `rc=vbr;cq=...` 与 AMF 互不兼容。

---

## 1. 能力边界速览

- **GPU 转换路径**：`state.convert == "gpu"`（D3D11 / CUDA 零拷贝）。
- **4:2:0 支持**：`yuv420p` (8-bit)、`yuv420p10le` (10-bit `P010`；`h264_nvenc` 仅 8-bit，不支持 10-bit 与 HDR10)。
- **硬件 4:4:4**：仅当 `cuda444 == true` 且编码器家族支持时可用（`hevc_nvenc` / `h264_nvenc` 支持，映射为 `yuv444p16le` 或 `yuv444p10msble`；`av1_nvenc` 在 Ada / Blackwell 下均不支持 4:4:4）。在 `cuda444: false` 环境请求 4:4:4 会在打开阶段报 `kStatusCudaUnavailable`。
- **4:2:2 支持**：**不支持**（需改用软件编码器）。
- **数学无损**：`hevc_nvenc` 必须使用 **`tune=lossless`**（仅传 `rc=constqp;qp=0` **不是**真无损）；`av1_nvenc` **不支持无损**（`tune=lossless` 或 `qp=0` 会被拒绝，最小 QP 为 `1`）。
- **NVIDIA 官方支持矩阵**：[Video Encode and Decode Support Matrix](https://developer.nvidia.com/video-encode-decode-support-matrix#geforce)（`cuda444: true` 仅说明 D3D11-CUDA 互操作通道可用，具体家族 4:4:4 / 无损 / B 帧支持以官方矩阵为准）。

---

## 2. 码控模式与默认 Level / Tier 静默限速解锁

在 NVENC 的 VBR + CQ（`rc=vbr;cq=<值>`）模式下，NVENC 会将 `maxrate` 与 `level` / `tier` 当作硬码率上限：
- **4K30 隐蔽陷阱**：`hevc_nvenc` 在 `rc=vbr;cq=...;b=0` 下**不会随低 CQ 自动提升 Level/Tier**，默认按 4K30 套用 **Level 5.0 Main Tier（`25 Mbps` VBV 上限）**，实测曾将 `cq=14`（真实 `54.22 Mbps`）硬生生腰斩至 `19.74 Mbps`；
- **4K60+ 高码陷阱**：即使升级到较高 Level，默认 `tier=main` 在 HEVC Main Tier 下仍存在 **`120 Mbps` 封顶**。

因此，在 4K30 及以上规格使用 VBR + CQ 时，务必主动按以下方式解锁：

1. **VBR + CQ（按质量目标控码率）**：
   - 显式传 `b=0`（表示以 `cq` 为目标、不限目标平均码率）并配置足够大的 `maxrate` / `bufsize`（FFmpeg `av_opt_set` 对 `INT64` 支持 `M` / `k` 后缀，如 `maxrate=500M;bufsize=1000M`）。
   - 同时显式指定高 `level` 与高 `tier`：
     - **`hevc_nvenc`**：`level=6.2;tier=high`（如 `preset=p7;tune=hq;rc=vbr;cq=20;b=0;maxrate=500M;bufsize=1000M;level=6.2;tier=high`）；
     - **`av1_nvenc`**：`level=6.2;tier=1`（`av1_nvenc` 默认不限速，但显式指定更利播放端合规）。
   - **标尺差异与小数支持**：`cq` 支持小数微调；`hevc_nvenc` 范围为 `0..51`，`av1_nvenc` 范围为 **`0..63`**。
2. **恒定 QP（`rc=constqp;qp=<值>`）**：
   - 绕开 VBR 码率上限与前瞻重算，速度极快且对高潮爆裂帧不退让（不适合严格控峰值体积/推流）；
   - **标尺不可混用**：`hevc_nvenc` `-qp` 为 `0..51`，而 **`av1_nvenc` `-qp` 为 `0..255`**（实测 4K30 甜点约 `28..52`）。
3. **HEVC 真无损**：
   - `hevc_nvenc` 必须使用 **`tune=lossless`**；仅传 `rc=constqp;qp=0` **不是**真无损。

---

## 3. 预设、调优与常见陷阱

- **`preset`（`p1`–`p7`，默认 `p4`）**：`p1` 最快，`p7` 最慢质量最好。在 Ada（RTX 40 系）4K30 实测中，`av1_nvenc` 在 `p4/p5` 即接近画质封顶；有 TimeLock 保护且不赶时间时可选 `p7`。
- **慎用默认 `tune=uhq`（重大陷阱）**：
  - 官方 `tune=uhq` 会默认强制开启 `lookahead_level=3` + **`tf_level=4`（面向相机传感器底噪的时域降噪）**。在干净的 3D 渲染舞台画面上，`tf_level=4` 会抹平烟花、荧光棒等高频细节并拖慢编码速度；
  - 录制干净 3D 画面建议优先用 **`tune=hq`**（需要强化极端高潮帧时追加 `lookahead_level=3`）；若使用 `tune=uhq`，务必显式追加 **`tf_level=0`**（`uhq` 仅在高 ISO 实拍噪点素材下适合保留默认 `tf_level=4`）。
- **传统 `spatial-aq` 与 `lookahead_level=3` 交互**：
  - **`hevc_nvenc`**：在**未开启 `lookahead_level=3`** 时，同时开 `spatial-aq=1` 与 `temporal-aq=1` 会产生调度冲突并拉低画质（此时建议 `spatial-aq=0;temporal-aq=1`）；开启 `lookahead_level=3` 后新引擎接管，两者不再冲突。
  - **`av1_nvenc`**：开启 `rc-lookahead=32;spatial-aq=1;temporal-aq=1;multipass=fullres;b_ref_mode=each` 收益显著（约两倍于 HEVC）。
- **AV1 `b_ref_mode` 互斥限制**：`b_ref_mode=hierarchical` 在 AV1 下要求 `-bf` 为 `2^n - 1`、`multipass=disabled` 且开启 Lookahead 时必须 `-no-scenecut 1 -b_adapt 0`，对镜头切换频繁的舞台画面得不偿失，首选 **`b_ref_mode=each`**。
- **进阶选项与后期标签**：
  - `qp_cb_offset=-2;qp_cr_offset=-2` 可低代价补强 4:2:0 HDR10 红/暗蓝紫灯光的色度保真；低延迟无 B 帧（`bf=0`）场景下可用 `weighted_pred=1` 改善舞台追光闪烁；
  - 后期 FFmpeg CLI 转码时 `av1_nvenc` 默认不写 `chroma_location`，按需加 `-chroma_sample_location left`；
  - 直出 HEVC MP4 默认写入 `hev1`，如需给 Apple / QuickTime / Safari / iOS 播放，录完可按 [AUDIO.md](./AUDIO.md) / [SKILL.md](../SKILL.md) 补 `-c copy -tag:v hvc1 -movflags +faststart`（注意 `tag:v` 是**封装器流标签 / CLI 参数**，不可写进 `avOptions`）。

---

## 4. NVIDIA Ada NVENC 参考实测档位（仅供参考）

> [!NOTE]
> 以下速度与画质分仅严格对应 **`NVIDIA GeForce RTX 4060 Laptop GPU`（Ada Lovelace / AD107 · 驱动 `621.40`）+ `FFmpeg 9.1` + 4K30 10-bit HDR10 干净 3D 舞台母带**（117 组编码样本 + 6 组软硬解对照），仅供参考。切换 Blackwell（RTX 50 系，完整支持 AV1 UHQ）、4K60/120fps、8-bit SDR 或含相机底噪素材时，请按 [BENCHMARK.md](./BENCHMARK.md) 重新自测。
>
> **表中缩写 → `avOptions` 精确键名映射**：
> `p5` / `p7` → `preset=p5`/`p7` · `vbr cq=24` → `rc=vbr;cq=24;b=0;maxrate=500M;bufsize=1000M` · `fullres` → `multipass=fullres` · `LA16` / `LA32` → `rc-lookahead=16`/`32` · `sAQ` → `spatial-aq=1` · `tAQ` → `temporal-aq=1` · `bref=each` → `b_ref_mode=each` · `la_level=3` → `lookahead_level=3` · `tf4` → `tf_level=4`。

| 场景定位 | 推荐方向 | 关键参数特征 | 4K30 实测速度 | 核心实测发现 |
|---|---|---|---|---|
| **日常主力收藏** | `av1_nvenc` **FAST** | `p7 + tune=hq + vbr cq=24 + fullres + LA32 + sAQ + tAQ + bref=each + level=6.2 + tier=1` | `~43 fps` | 比同画质 HEVC 省 ~20% 体积；`cq=19` 近透明收藏（`~39M`） |
| **极限高潮归档** | `av1_nvenc` **OPT** | 在 `FAST` 基础上追加 `lookahead_level=3` | `~21.5 fps` | 1% 最差帧 `P01` 再抬高 **`+1.14 dB`**；全片 RD 省 HEVC `-15.43%` |
| **极速本地归档** | `av1_nvenc` **`constqp`** | `p7 + tune=hq + rc=constqp + qp=32~48`（`0..255` 标尺） | **`~55 fps`** | 无 VBV 封顶，均值微落后 OPT `2.2%`，但 **`P01` 反超 `+0.71 dB`** |
| **实时录屏 / 拐点** | `av1_nvenc` **`p4/p5`** | `preset=p5 + tune=hq + vbr + LA16 + sAQ + tAQ` | **`70+ fps`** | `p5` 距 `p7` 仅差 `0.04 dB`；**`AV1 p1`（`72 fps`）已胜过 `HEVC p7`** |
| **兼容旧端 / 生态** | `hevc_nvenc` **FAST/OPT** | 必须带 `level=6.2;tier=high`；不加 `la_level=3` 时须 **`spatial-aq=0`** | `21.7 / 34 fps` | 漏写 `level/tier` 在 4K30 下落回 Level 5.0 Main（**腰斩至 `19.7M`**） |

- **`tune=uhq` 实测拆解**：默认 `tune=uhq` 强制开启 `lookahead_level=3` + `tf_level=4`，在干净 3D 游戏画面上全片 15M `XPSNR_Y` 下跌 `-0.54 ~ -0.55 dB` 且更慢；应改用 `tune=hq`（或 `tune=uhq;tf_level=0`）。
- **高码率曲线走势（Ada）**：码率越高 AV1 领先越多——`60M av1_nvenc`（`54.62 dB`）跨档反超 `120M` 饱和后的 `hevc_nvenc`（`72.5M / 53.88 dB`）。

---

## 5. 实战 `start` / `avOptions` 参考写法

> 以下仅展示常用紧凑组合；实际使用仍须结合分辨率、帧率与目标需求推导。

- **`av1_nvenc` 日常高画质 HDR10（FAST 档）**：
  `"encoder": "av1_nvenc"`, `"pixelFormat": "yuv420p10le"`, `"hdr": true`,
  `"avOptions": "preset=p7;tune=hq;rc=vbr;cq=24;b=0;maxrate=500M;bufsize=1000M;multipass=fullres;rc-lookahead=32;spatial-aq=1;temporal-aq=1;b_ref_mode=each;level=6.2;tier=1"`
- **`av1_nvenc` 极限高潮抗压（OPT 档，或加 `tf_level=0` 替代裸 `uhq`）**：
  `"avOptions": "preset=p7;tune=hq;rc=vbr;cq=19;b=0;maxrate=500M;bufsize=1000M;multipass=fullres;rc-lookahead=32;lookahead_level=3;spatial-aq=1;temporal-aq=1;b_ref_mode=each;level=6.2;tier=1"`
- **`hevc_nvenc` HDR10 / 兼容向（无 `lookahead_level=3` 时关 `spatial-aq`）**：
  `"encoder": "hevc_nvenc"`, `"pixelFormat": "yuv420p10le"`（`cuda444: true` 时可选 `"yuv444p10le"`）, `"hdr": true`,
  `"avOptions": "preset=p7;tune=hq;rc=vbr;cq=20;b=0;maxrate=500M;bufsize=1000M;multipass=fullres;rc-lookahead=32;spatial-aq=0;temporal-aq=1;b_ref_mode=each;level=6.2;tier=high"`

---

## 6. NVENC 常见报错与陷阱速查

| 报错 / 现象 | 原因 | 处理方式 |
|---|---|---|
| 4K30 VBR-CQ 码率卡在 ~20–25 Mbps 或 4K60+ 卡在 ~120 Mbps | 触发 HEVC 默认 Level 5.0 Main（25M）或 Main Tier（120M）上限 | 补 `level=6.2;tier=high;b=0`（AV1 用 `tier=1`）与足够大的 `maxrate`/`bufsize`，或改用 `rc=constqp` |
| 3D 舞台画面开启 `tune=uhq` 后变糊且变慢 | `tune=uhq` 默认开启 `tf_level=4` 时域降噪 | 改用 `tune=hq`（按需加 `lookahead_level=3`），或显式追加 `tf_level=0` |
| `av1_nvenc` 报错 `tune=lossless` / `qp=0` 无效 | `av1_nvenc` 不支持数学无损且最小 QP 为 1 | 改用 `hevc_nvenc`（`tune=lossless`）或将 `av1_nvenc` QP 设为 `>= 1` |
| `kStatusCudaUnavailable` | 在 `cuda444: false` 环境或 `av1_nvenc` 上请求 4:4:4 | 改用 `yuv420p` / `yuv420p10le`，或改用支持 4:4:4 的 `hevc_nvenc` / 软编 |
