# 硬件编码参考实测与快速自测 Benchmark 指南

> [!WARNING]
> **适用边界与免责声明（必读）**
>
> 本文第一节汇总的所有编码效率、画质分、码率甜点与速度数据，**仅严格对应以下特定硬件、驱动、FFmpeg 版本与测试母带**，**仅供参考，不可作为跨代硬件或不同片源的绝对定论**：
> - **NVIDIA 实测平台**：`NVIDIA GeForce RTX 4060 Laptop GPU`（Ada Lovelace / AD107 · 第 8 代单 NVENC，驱动 `621.40`，117 组编码样本 + 6 组软硬解对照）
> - **AMD 实测平台**：`AMD Ryzen 7 8745H` 集成 `Radeon 780M Graphics`（Phoenix / RDNA 3 / VCN 4.0，Adrenalin `32.0.32029.2010`，92 组编码样本）
> - **工具链**：`FFmpeg 9.1-full_build`
> - **测试母带**：《学园偶像大师》内录 4K30（`3840×2160`、`30 fps`、`3253` 帧、`108.43s`、`689.40 Mbps`、`8.70 GB`）`hevc tune=lossless` **10-bit PQ HDR10 数学真无损母带**（干净 3D 渲染舞台画面，含暗夜渐变、高潮密集烟花与数千荧光棒粒子；`yuv420p10le`、`pc / bt2020nc / smpte2084 / bt2020`、`MDCV 4000 nit` + `CLLI 4000/203`）。
>
> **不可直接外推的情形**：更换 GPU 架构（如 RTX 50 系 Blackwell 的完整 AV1 UHQ、RDNA 4 新增的 AV1 B 帧）、更换驱动或 FFmpeg 大版本、切换 **4K 60/120fps**、**8-bit SDR**、或**含相机传感器底噪的实拍素材**（例如高 ISO 实拍夜景下 `tf_level=4` 可能变为正收益）时，请务必按本文第二节自测流程重新验证。

---

## 一、参考实测核心结论摘要（仅供参考）

以下摘要基于上述特定 4K30 10-bit HDR10 母带，使用原生 10-bit 感知加权 `XPSNR_Y`、逐帧最差 1% 帧均值 `XPSNR_Y_P01`（衡量高潮烟花/频闪托底能力）、`SSIM`、`VMAF 4K` 与标准 Fritsch–Carlson PCHIP BD-Rate 测得。

### 1.1 跨厂综合梯队（4K30 10-bit HDR10）

- **全片等码率 VBR（`8M–120M`）画质排序**：
  **`av1_nvenc` ≫ `hevc_nvenc` > `hevc_amf`（高码率）/ `av1_amf`（中低码率）**
  - 同格式对决（NVENC 相对 AMF）：`hevc_nvenc` 省码率 `-12.51%`（`P01 -27.00%`）；`av1_nvenc` 省码率 `-31.72%`（`P01 -32.53%`）。
  - 跨格式错位：`hevc_nvenc` 全区间反超 `av1_amf`（`-16.81%` BD-Rate / `+0.99 dB`）。
- **两厂高码率曲线走势截然相反**：
  - **NVIDIA Ada**：码率越高 AV1 领先越多——`60M av1_nvenc`（`54.62 dB`）跨档反超 `120M` 饱和后的 `hevc_nvenc`（`72.5M / 53.88 dB`）。
  - **AMD RDNA 3**：`av1_amf` 仅在 `8M–30M` 领先自家 `hevc_amf`（`-6.76%`）；超过 `35M` 后在 **`~51.4 dB` 撞上硬件质量天花板**，而 `hevc_amf` 线性攀升至 `54.59 dB`（`109M`）。
- **AMD 核显的 `CQP` 局部逆袭**：在 `P01`（1% 最差高潮帧）上，`49.5 fps` 的 **`hevc_amf CQP` 反超 `21.7 fps` 的满血 `hevc_nvenc VBR-CQ OPT` 达 `+0.60 dB`**（全片均值仍落后 `-0.67 dB`；若 NVENC 也切到 `constqp` 则可夺回 `+0.8 ~ +1.0 dB` 优势）。

> 单厂实测档位速查表与完整 `avOptions` 调优参数已分别内置于对应硬件指南：[ENCODER_NVENC.md](./ENCODER_NVENC.md)（NVIDIA Ada RTX 4060）与 [ENCODER_AMF.md](./ENCODER_AMF.md)（AMD RDNA 3 Radeon 780M）。

---

## 二、快速自测与 Benchmark 验证指南（10–15 分钟轻量流程）

当你更换了新显卡、新驱动、新 FFmpeg 版本，或切换了分辨率/帧率（如 4K60、8-bit SDR）时，可按以下 4 步快速完成一次可靠的轻量验证，无需跑上百组全片测试。

### Step 1：官方文档核验 + 零成本能力探测

在动用真实素材前，先花 2 分钟确认支持边界并过滤掉非法参数：

1. **查阅官方硬件矩阵与文档**：
   - NVIDIA：[Video Encode and Decode Support Matrix](https://developer.nvidia.com/video-encode-decode-support-matrix#geforce) 与 NVIDIA Video Codec SDK 文档（核对当前 GPU 代际是否支持 AV1 B 帧、4:4:4、10-bit、UHQ、`split_encode_mode` 等）。
   - AMD：[AMF Wiki](https://github.com/GPUOpen-LibrariesAndSDKs/AMF/wiki)、[AMF Encoder Settings in FFmpeg](https://github.com/GPUOpen-LibrariesAndSDKs/AMF/wiki/AMF-Encoder-Settings-and-Tuning-in-FFmpeg)（核对 10-bit 与 Pre-Analysis、AV1 B 帧的代际支持情况）。
2. **拉取本机实时探测结果与选项列表**：
   ```powershell
   # 1) 游戏内录制服务探测到的能力与可用参数（需游戏运行中）
   python -B "<skill_dir>/scripts/record_ipc.py" call catalog --encoder hevc_nvenc --timeout 20 --pretty

   # 2) 随包 FFmpeg 编码器私有参数帮助（不启动游戏即可查）
   "<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -h encoder=av1_nvenc
   ```
3. **0.1 秒 `nullsrc` 合成流语法/位深探针**：
   - 直接用虚拟源测试 `avOptions` 在 **8-bit (`nv12`)** 或 **10-bit (`p010le`)** 下能否正常 `Init()`（专门用于秒杀 `Init() error 4/10`、互斥选项或拼写错误）：
     ```powershell
     # 例：探测 10-bit p010le 下编码器是否接受参数组合
     "<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -v error -f lavfi -i nullsrc=s=1920x1080:d=0.1,format=p010le `
       -c:v hevc_amf -quality quality -rc cqp -qp_i 19 -qp_p 21 -f null -
     ```

---

### Step 2：准备轻量测试母带（3–5 秒验管线 + 15–25 秒验画质）

1. **游戏内 3–5 秒短录实测（验证录制器管线）**：
   - 使用 `fullSong: false` + `--stop-after 4` 录 3–5 秒（详见 [SKILL.md](../SKILL.md) Step 4），重点核对：
     - `state.convert` 是否为 `gpu`（禁止意外落入 `rgba`）；
     - `state.actualPixelFormat` 是否符合预期（如 `p010le` / `yuv444p16le`）；
     - `encodeFps`、`droppedFrames == 0`、`writeErrors == 0`，并用 `ffprobe` 校验 HDR 元数据与实际码率。
2. **构建 15–25 秒高代表性画质母带（用于离线横向对比）**：
   - **选段原则**：不要选静态黑屏或纯人物站桩，尽量包含**暗部渐变 + 高频高动态/粒子爆发**（如副歌灯光扫射、烟花、荧光棒），才能测出码控高潮抗压能力与暗部色带。
   - **获取方式二选一**：
     - 在游戏内直接用真无损配置（`hevc_nvenc` + `tune=lossless`，或 `libx265` + `x265-params=lossless=1` / `ffv1`）录制一段 15–25 秒短片；
     - 或从已有真无损整曲母带中，用 `-c copy` **沿关键帧精确切片**（避免重解码 `-ss` 产生 1 帧偏移，导致后续画质对比失效）：
       ```powershell
       # 先用 ffprobe 查 IDR 关键帧时间戳（pts_time），再按关键帧起点一次无损切出
       "<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -y -ss 50.000 -t 25.000 -i full_lossless.mp4 -c copy clip_25s_lossless.mp4
       ```

---

### Step 3：最小对照实验设计（避开 4 个常见评测陷阱）

用 4–8 组测试就能看清当前硬件的真实边界，设计对照时务必遵守以下规则：

1. **绝不跨编码器硬比同一个 `-cq` / `-qp` 数值**：
   - `hevc_nvenc` / `hevc_amf` 标尺为 `0..51`；`av1_nvenc` `-cq` 为 `0..63`、`-qp` 为 `0..255`；`av1_amf` `-qp_*` 为 `0..255`。跨编码器数值毫无可比性。
2. **测单个特性开关（消融）必须锁“等码率”**：
   - 固定 CQ 下，开启 `tune=uhq` 或 `AQ` 会同时改变码率与画质，根本无法归因。验证某个参数是否真有收益时，锁定同一目标码率（如 `-rc vbr -b:v 20M -maxrate 30M -bufsize 60M` 或 `30M`）再比画质与速度。
3. **跨编码器对比只取 2–4 个等码率锚点（或 3–4 档对齐码率点）**：
   - 例如分别在 **`15M`（流媒体）、`30M`（主力）、`60M`（高码归档）** 跑一轮，就能立刻看出是否触发了 Level 限速（如 25M/120M 封顶）或编码器硬件天花板（如 RDNA 3 `av1_amf` 51.4 dB 撞顶）。
4. **顺手跑一轮 Preset 速度–画质阶梯**：
   - 在主力码率（如 `30M`）下测 `p1 / p4 / p5 / p7`（NVENC）或 `speed / balanced / quality / high_quality`（AMF），同时记录 `ActualMbps` 与 `EncFps`，直接锁定自己显卡的“甜点拐点”。

> [!NOTE]
> **向游戏内 `avOptions` 回填参数时的边界提醒**：FFmpeg CLI 基准命令中的色彩与尺寸参数（`width`、`height`、`pix_fmt`、`color_range`、`colorspace`、`color_primaries`、`color_trc`、`chroma_sample_location`）属于录制器接管键（见 [GUIDE.md](./GUIDE.md) 第 6.2 节），在 `start` 的 `avOptions` 中传入会被静默忽略；CLI 码率开关 `-b:v` 在 `avOptions` 中写作 `b=`（如 `preset=p7;tune=hq;rc=vbr;cq=24;b=0;maxrate=500M;bufsize=1000M;...`）。

---

### Step 4：自动化流审计与客观画质打分

每组测试跑完后，按以下顺序做“零水分”验收：

1. **`ffprobe` 流与元数据硬审计（防丢帧与限速假象）**：
   ```powershell
   "<gameDir>_GkmSuite\ffmpeg\ffprobe.exe" -v error `
     -show_entries stream=codec_name,profile,level,pix_fmt,nb_frames,bit_rate,color_range,color_primaries,color_transfer,color_space,chroma_location `
     -show_entries stream_side_data `
     <encoded.mp4>
   ```
   - 重点核对：**`nb_frames` 必须与母带严格一致**（防止 `D3D11VA` 表面池溢出静默丢帧）、**`bit_rate` 未被意外腰斩**（防止 HEVC Level 5.0 限速）、10-bit 与 `MDCV`/`CLLI` 未丢失。测 `av1_amf` HDR10 时可额外跑 `ffmpeg -i <encoded.mp4> -c copy -bsf:v trace_headers -f null -` 检查 OBU 元数据。
2. **用 FFmpeg 9.1 内置 `xpsnr` 快速打分（原生 10-bit，无需外部模型）**：
   - 在评测阶段**直接用 CPU 软解输入**（实测在跑 `xpsnr`/`ssim`/`psnr` 时软解通常比硬解 `p010le` 经 PCIe 回拷内存更快，且彻底避开硬解表面池问题）；
   - 确保测试片与母带容器/timebase 一致（均用 `.mp4`，不要拿 `.mkv` 与 `.mp4` 混评）：
     ```powershell
     "<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -i <encoded.mp4> -i <clip_25s_lossless.mp4> `
       -lavfi "[0:v][1:v]xpsnr=stats_file=xpsnr_log.txt" -f null -
     ```
3. **从 `xpsnr_log.txt` 计算 1% 最差高潮帧（`P01`）**：
   - 平均值容易掩盖 1–2 秒的高潮崩坏，可用 5 行 Python 直接提取均值与最差 1% 帧均值：
     ```powershell
     python -c "import re,math; ys=[float(m.group(1)) for l in open('xpsnr_log.txt') if (m:=re.search(r'XPSNR y:\s*([0-9.inf]+)',l))]; ys=[v for v in ys if math.isfinite(v)]; ys.sort(); k=max(1,round(len(ys)*0.01)); print(f'frames={len(ys)} mean_Y={sum(ys)/len(ys):.2f} P01_Y={sum(ys[:k])/k:.2f} min_Y={ys[0]:.2f}')"
     ```
   - 最终将各组结果按 **`实测 Mbps | 编码 FPS | XPSNR_Y 均值 | XPSNR_Y_P01（1%最差帧）`** 排成一张小表，即可一眼选出当前硬件和片源下的真实最优解。
