---
name: recorder-skill
description: >-
  通过命名管道 IPC（protocol v6）规划、启动、监测并排查《学园偶像大师》（Gakumas）Live 演出视频录制。
  当用户需要配置录制参数、根据当前显卡能力推导画质方案、启动或停止 Live 录制、导出并混流 Live 音频、
  进行 HDR10 录制/转码、或排查录制报错时使用本技能（triggers: Live recording, record_ipc, HDR10, FFmpeg）。
---

# Gakumas Live 录制工作流

通过 `./scripts/` 下的客户端 [record_ipc.py](./scripts/record_ipc.py) 与运行中的游戏录制服务端交互（命名管道 `\\.\pipe\gakumas-record`，协议 `v6`）。

| 文档 | 用途 |
|---|---|
| [references/GUIDE.md](./references/GUIDE.md) | 通用参数推导、画幅缩放、容器缓冲、`avOptions` 规则与排错参考 |
| [references/ENCODER_NVENC.md](./references/ENCODER_NVENC.md) | NVIDIA NVENC（`*_nvenc`）码控解锁、4:4:4/无损边界、Ada 实测档位与示例（N 卡必读） |
| [references/ENCODER_AMF.md](./references/ENCODER_AMF.md) | AMD AMF（`*_amf`）码控、10-bit 约束、RDNA 3 实测档位与参考配置（A 卡必读） |
| [references/BENCHMARK.md](./references/BENCHMARK.md) | 跨厂综合基准摘要（仅限特定环境仅供参考）与通用 4 步快速自测指南 |
| [references/AUDIO.md](./references/AUDIO.md) | 音频导出（`.fsb`）、解码（[convert_fsb.py](./scripts/convert_fsb.py) → `.wav`）与外部混流 |
| [references/TONEMAP.md](./references/TONEMAP.md) | HDR10 成片后期转原生 SDR（逐通道 `[0, 1]` 截断） |
| [references/IPC.md](./references/IPC.md) | 命名管道底层帧格式、RPC 方法与事件字段 Schema |

## 路径约定与前置检查

### 1. 脚本路径约定（跨目录调用必读）
- 将**本 `SKILL.md` 所在目录的绝对路径**记为 `<skill_dir>`。执行命令时**务必使用 `"<skill_dir>/scripts/record_ipc.py"` 与 `"<skill_dir>/scripts/convert_fsb.py"` 的完整路径**，不要假设当前工作目录在 Skill 内。
- **`gameDir` 路径语义**：Step 1 `hello` 返回的 `gameDir` 是游戏主程序 / 注入 DLL 所在目录（末尾已带 `\`），运行态工具与默认录制目录均位于 `<gameDir>_GkmSuite\`；导出的 Live 母带音频位于 `<gameDir>_GkmSuite\live_audio\`；用户存档目录（如 `~/Saved Games/gakumas/_GkmSuite`）仅在两者恰巧同目录时才重合。
- 调用 `convert_fsb.py` 时，始终显式传入 `<gameDir>_GkmSuite\live_audio`（或 `<gameDir>_GkmSuite`）或具体的 `.fsb` 文件路径（不传参数时默认仅扫描 `~/Saved Games/gakumas/_GkmSuite` 及其 `live_audio/` 子目录）。

### 2. 前置环境检查
1. **Python 与随包 / 外部工具**：
   - `record_ipc.py` 需要 **Python 3.10+**，零第三方依赖（纯标准库 + Windows 命名管道）。
   - `-ffmpeg` 发行包已在 `<gameDir>_GkmSuite\ffmpeg\` 内置 `ffmpeg.exe` / `ffprobe.exe`（含全 7 个依赖 DLL），在 `<gameDir>_GkmSuite\vgmstream\` 内置 `vgmstream-cli.exe`（含解码 DLL）：
     - 调用 `ffmpeg` / `ffprobe` 时，**优先使用 `"<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe"` 与 `"<gameDir>_GkmSuite\ffmpeg\ffprobe.exe"`**（不存在时再回退系统 `PATH`）。
     - 音频解码：`vgmstream-cli.exe` 存在时游戏内按 `Ctrl + Alt + A` 会自动后台生成同名 `.wav`；手动/补转运行 `"<skill_dir>/scripts/convert_fsb.py"` 或 `"<gameDir>_GkmSuite\vgmstream\vgmstream-cli.exe" -W 4 -i -o "<out.wav>" "<in.fsb>"`。
2. **游戏侧录制环境**：
   - 游戏必须已注入带录制模块的 `GkmSuite`（`GKMHOOK_ENABLE_RECORDER=ON`），且 `_GkmSuite/ffmpeg/`（或游戏根目录）含 FFmpeg 9.1 运行时 DLL（`avcodec-63`、`avformat-63`、`avutil-61`、`swresample-7`、`swscale-10`；含 CLI 工具时还需 `avdevice-63`、`avfilter-12`）。
   - 握手管道失败时确认游戏正在运行且 DLL 注入正确；`catalog` 持续 `ready: false` 时核查运行时 DLL 是否完整。

## 运行机制速览

- **纯视频流**：录制文件不含音频；需要配音轨时在 Live 内按 `Ctrl + Alt + A` 导出 `.fsb`，录完后按 [AUDIO.md](./references/AUDIO.md) 外部混流。
- **TimeLock 离线步进**：录制期间游戏按 `1 / live.fps` 固定步进，高分辨率或慢速编码不会丢游戏帧，仅延长实际耗时。
- **`fullSong` 自动收尾**：开录时尝试倒回开头播放（不支持 seek 时退化为从当前时刻开录）；当 `durationSeconds > 0` 时于结尾前 `0.5s` 自动停录并退出 Live（`live` 变为 `false`）。若 `durationSeconds <= 0`，则不会自动停录。
- **异步与零降级**：`start` / `stop` 返回 `{"queued": true}` 只代表已投递至游戏线程；校验与编码器打开失败均不自动降级替换，而是写入 `state.error` 并回到 `idle`。

---

## Step 1：连接握手与环境摸底

1. **握手并获取当前游戏状态**：
   ```powershell
   python -B "<skill_dir>/scripts/record_ipc.py" call hello --pretty
   ```
   - 命令自动校验 `protocol == 6`。记录 `gameDir`（末尾带 `\`）并读取返回中的 `state`。
   - 若 `state.live == false`：不要投递 `start` 试探参数（非 Live 下会直接撞 `not in Live` 并覆写 `state.error`），先请用户进入 Live 演出，再运行 `python -B "<skill_dir>/scripts/record_ipc.py" call state --pretty` 刷新。
   - `state.live == true` 时，`state.look` 给出当前渲染基线（`sourceWidth × sourceHeight` 与 `fillAspect`）。历史 `state.error` 进入 Live 不会自动清零，正常投递 `start` 时会先清空，留待 Step 4 按事件判定即可。
2. **获取编码器能力摘要**：
   ```powershell
   python -B "<skill_dir>/scripts/record_ipc.py" call catalog --summary --timeout 20
   ```
   - 若 `ready` 为 `false`，每 `1s` 轮询重试一次（通常 `15–20s` 内就绪；持续超时请检查 FFmpeg 运行时 DLL）。查看单个编码器私有参数表时执行：
     ```powershell
     python -B "<skill_dir>/scripts/record_ipc.py" call catalog --encoder hevc_nvenc --timeout 20 --pretty
     ```

---

## Step 2：推导参数与确认门禁

结合用户目标、Step 1 探测结果与 **[GUIDE.md](./references/GUIDE.md)** 推导完整 `start` 参数方案（关键边界按以下 checklist 逐项核对）：

1. **编码器与像素格式**：按 `catalog` 能力字段与 [GUIDE.md](./references/GUIDE.md) 第 2 节确定编码器与 `pixelFormat`（运行态硬件编码器 `pixelFormatMask == 0`）；使用 NVIDIA `*_nvenc` 必读 [ENCODER_NVENC.md](./references/ENCODER_NVENC.md)，使用 AMD `*_amf` 必读 [ENCODER_AMF.md](./references/ENCODER_AMF.md)。
2. **色彩管线**：按 [GUIDE.md](./references/GUIDE.md) 第 3 节确定 SDR 或 HDR10 参数（HDR10 须非 H.264、支持 10-bit 且 `pixelFormat` 为 10-bit 或 `""`）。
3. **清晰度与画幅构图**：
   - 当前 RT 基线为 `state.look.sourceWidth × sourceHeight`，`targetShortEdge` 优先于 `supersample`（沿用当前档位则均传 `0`）。
   - **`expandMode` 会真实扩展 3D 渲染视野（成片永不带黑边）**：只调清晰度不换构图保持 `-1`；目标长边推算与 GPU 缩放（`outWidth` / `outHeight`）规则见 [GUIDE.md](./references/GUIDE.md) 第 4 节。
4. **容器与写盘**：严格 CFR（如 `60` / `120` fps）首选 `mp4`；`ioBufferMb`（`8..64`）与 `movflags: "+faststart"` 互斥，详见 [GUIDE.md](./references/GUIDE.md) 第 5 节。
5. **`avOptions` 推导与开录前验证（严禁机械照搬或过分保守）**：
   - 结合录制目标、分辨率、帧率与 `catalog --encoder <name>` 推导参数（按 [GUIDE.md](./references/GUIDE.md) 第 6 节及对应 `ENCODER_*.md` 规避 Level 5.0 / Main Tier 限速、`tune=uhq` `tf_level=4`、AMF 10-bit `qvbr`/PA 等陷阱）；
   - **先测后录**：新硬件/新规格可在确认门禁前按 [BENCHMARK.md](./references/BENCHMARK.md) 用 `ffmpeg.exe` 跑零成本 `nullsrc` CLI 探针；需游戏内 **3–5 秒短录实测**（`fullSong: false`）时，在门禁征得同意后作为 Step 4 首步执行，并配合 `--stop-after 4` 自动停录。
6. **输出路径**：绝对路径，默认 `<gameDir>_GkmSuite\recordings\live_YYYYMMDD_HHMMSS.<mp4|mkv>`（或用户指定绝对路径）。

### 确认门禁（调用 `start` 前执行）

向用户一次性确认以下内容，**收到明确答复后再进入后续步骤**：
1. **已确定的完整参数摘要**：编码器、像素格式、SDR/HDR 与 `hdrClli`、清晰度档位与预期宽高、fps、`fullSong`、容器、输出路径、关键 `avOptions` 及选用理由（开录前 `encodeFps` 未知，不做凭空耗时估算）。
2. **进度展示方式协商（必须明确告知用户）**：主动告知**游戏内无录制进度条 UI，进度展示由 AI 与用户协商决定并现场实现**——询问用户偏好（例如：独立终端窗口实时刷新进度条与预计剩余时间、每 15–30 秒汇报一次、轻量本地网页/弹窗提示，或仅抑制进度静默等待录完；注意仅在能拉起独立控制台窗口或本地 Web 面板时才承诺实时刷新，Agent 非交互命令执行器可能整段缓冲 stdout）。
3. **音频导出提醒**：若最终需要配音轨，提醒用户**现在就在 Live 内按 `Ctrl + Alt + A` 导出 `.fsb`**（启用 `fullSong` 时录完会直接退出 Live，届时无法补导出）。

---

## Step 3：配置与脚本存档（可选）

经用户确认后，按需把本次配置（如 `start.json`）或可复用的启动、进度展示脚本保存到双方约定的位置，方便后续重录或复用。

---

## Step 4：启动录制与进度监测

1. **创建父目录**：Hook 不会自动创建目录，先确保 `settings.path` 所在目录存在。
2. **使用单连接 `record` 子命令（或同连接 `Client.call_subscribed()`）完成基线判定与等待**：
   - 将请求写入 JSON 文件（避免 PowerShell 内联 JSON 引号转义出错），运行：
     ```powershell
     python -B "<skill_dir>/scripts/record_ipc.py" record --params @start.json --interval 100
     # 若为 fullSong: false 的 3–5 秒短录试测，追加 --stop-after <秒> 到时自动发 stop 并等回 idle：
     python -B "<skill_dir>/scripts/record_ipc.py" record --params @start.json --stop-after 4
     # 手动提前停止（如在另一终端或需人工中止时）：
     python -B "<skill_dir>/scripts/record_ipc.py" call stop
     ```
     - `record` 在同一连接依次完成：`subscribe` → 读取首条初始 `state` 记录 `baselineSeq` → 调用 `start` → 仅对 `seq > baselineSeq` 的 `state` 事件判定结果，避免历史 `state.error` 干扰。
     - 失败时向 `stderr` 报错并以退出码 `1` 退出；追加 `--quiet` 可抑制 `progress` / `heartbeat` 行（启动回执 `{"started": ..., "baselineSeq": ...}` 与 `state` 事件仍会打印）。
   - **自主编写 Python 进度 UI 时**：使用 `Client.subscribe()` 先 `read_frame()` 消费初始 `state` 拿到 `baseline_seq`，再同连接调用 `client.call_subscribed("start", params)`，合并消费 `buffered_events` 与后续 `read_frame()`（按 `seq > baseline_seq` 判定）：
     - **已受理**：`phase` 进入 `waitingTarget` / `openingEncoder`（`pending: true`）或 `recording: true`（此时核对 `session.*` 与请求一致）。
     - **启动失败**：`seq > baseline_seq` 后出现非空 `state.error` 即判定失败，中止并对照 [GUIDE.md](./references/GUIDE.md) 第 7 节或对应 [ENCODER_NVENC.md](./references/ENCODER_NVENC.md) / [ENCODER_AMF.md](./references/ENCODER_AMF.md) 排查。
   - **不要拆成双连接启动**：`watch --until-idle` 仅用于单独监测已在进行中的会话；双连接各自递增 `seq`，无法精确对齐启动基线。
3. **核对运行时状态与 `fullSong`**：
   - 进入 `recording` 后按 [GUIDE.md](./references/GUIDE.md) 第 7.1 节核对 `state.convert`（`gpu` / `nv12` / `p010` / `yuv444`，出现 `rgba` 须告警排查）及 `state.actualPixelFormat`。
   - 启用 `fullSong: true` 时检查 `state.durationSeconds`：大于 `0` 才会在结尾前 `0.5s` 自动停录；若首条 `recording` 事件仍为 `-1`，从下一条 `state` 事件或 `call state` 再确认一次（`progress` 不含该字段）。持续 `<= 0` 时提醒用户准备手动 `stop`。
4. **按用户偏好展示进度并等待结束**：
   - 按 Step 2 约定展示进度（例如解析 `progress` JSON 行刷新帧数、时间进度、`encodeFps`、预计剩余墙钟 `剩余内容秒数 × targetFps / encodeFps`、`bytesWritten`、`droppedFrames`/`writeErrors`，或使用 `--quiet` 抑制进度刷屏仅等结束）。
   - Agent 自身无需定期刷屏汇报；`encodeFps < targetFps` 属 TimeLock 正常步进。等待会话回到 `recording == false && phase == "idle"` 后进入 Step 5。

---

## Step 5：收尾验收与后期指引

1. **确认停止与核验产物**：
   - 通过 `state` 确认 `recording == false && phase == "idle" && error == ""`（回到 `idle` 后 `bytesWritten` / `width` / `height` 清零、`durationSeconds` 重置为 `-1`，**`state.path` 会保留至下次开录前**；`droppedFrames` / `writeErrors` 以录制期间最后快照为准）。
   - **直接检查磁盘文件本体**（`state.path`）：核实文件存在、体积合理；严格 CFR MP4 成片核验 **`nb_frames / duration ≈ targetFps`**（`fullSong` 且 `durationSeconds > 0` 时成片时长约等于 **`durationSeconds - 0.5s`**）。
   - **HDR10 元数据验收**：优先调用 `"<gameDir>_GkmSuite\ffmpeg\ffprobe.exe"`（不存在再用系统 `ffprobe`）执行 `ffprobe -v error -show_entries stream_side_data <输出文件>`，检查 `Mastering display metadata` 与（如开启）`Content light level metadata`；无 `ffprobe` 时用 Python 按 ISO-BMFF box 大小依次跳过 `mdat`（未开 `+faststart` 时 `moov` 位于文件尾部）后读取 `moov` 中的 `colr`、`mdcv`、`clli`。
2. **按需提示后期处理**：
   - **音画混流**：配合 `"<skill_dir>/scripts/convert_fsb.py"`、`<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe` 与 [AUDIO.md](./references/AUDIO.md) 解码混流（`fullSong` 适用 0 偏移 + 尾部 `-t <video_seconds>` 裁齐）。
   - **HDR10 转原生 SDR**：按 [TONEMAP.md](./references/TONEMAP.md) 先测输入 `color_range`，再按需求选转换链完成 `npl=203` 逐通道 `[0, 1]` 截断。
   - **跨端兼容重封装（`hvc1` + `+faststart`）**：
     ```powershell
     "<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -i <输入> -c copy -tag:v hvc1 -movflags +faststart <输出>
     ```
   - **MKV 时间基整理**：如录制了 `matroska` / `mkv` 且后期需要严格 CFR 时间基，按 [GUIDE.md](./references/GUIDE.md) 第 5.1 节处理。
