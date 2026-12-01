---
name: gakumas-live-record
description: >-
  通过命名管道 IPC（protocol v6）规划、启动、监测并排查《学园偶像大师》（Gakumas）Live 演出视频录制。
  当用户需要配置录制参数、根据当前显卡能力推导画质方案、启动或停止 Live 录制、保存可复用录制配置存档、
  或在录制过程中展示进度与排查报错时使用本技能。
---

# Gakumas Live 录制工作流

通过同目录下的客户端 [record_ipc.py](./record_ipc.py) 与运行中的游戏录制服务端交互（协议 `v6`）。

| 文档 | 用途 |
|---|---|
| [GUIDE.md](./GUIDE.md) | 编码器、像素格式、HDR10、画幅清晰度、容器缓冲与排错全量参考 |
| [AMF.md](./AMF.md) | AMD AMF（`*_amf`）能力边界、10-bit 码控矩阵与已知问题（`catalog` 含 `*_amf` 时必读） |
| [AUDIO.md](./AUDIO.md) | 音频导出（`.fsb`）、解码（[convert_fsb.py](./convert_fsb.py) → `.wav`）与外部混流 |
| [TONEMAP.md](./TONEMAP.md) | HDR10 成片后期转 SDR（平滑 Tone Mapping 或复刻游戏原生 `[0, 1]` 截断） |
| [IPC.md](./IPC.md) | 命名管道底层帧格式、RPC 方法与事件字段 Schema |

## 运行机制速览

- **纯视频流**：录制文件不含音频；需要配音轨时在 Live 内按 `Ctrl + Alt + A` 导出 `.fsb`，录完后按 [AUDIO.md](./AUDIO.md) 外部混流。
- **TimeLock 离线步进**：录制期间游戏按 `1 / live.fps` 固定步进，高分辨率或慢速编码不会丢游戏帧，仅延长实际耗时。
- **`fullSong` 自动收尾**：开录时尝试倒回开头播放（不支持 seek 的场景退化为从当前时刻开录）；当 `durationSeconds > 0` 时于结尾前 `0.5s` 自动停录，并在曲终自动退出 Live（`live` 变为 `false`）。若 `durationSeconds <= 0`，则不会自动停录。
- **异步与零降级**：`start` / `stop` 返回 `{"queued": true}` 只代表已投递至游戏线程；参数校验与编码器打开失败均不自动降级替换，而是写入 `state.error` 并回到 `idle`。

---

## Step 1：连接握手与环境摸底

1. **握手并获取当前游戏状态**：
   ```powershell
   python -B record_ipc.py call hello --pretty
   ```
   - 该命令会自动校验 `protocol == 6`。记录 `gameDir`（末尾已自带反斜杠 `\`）并**直接读取返回里的 `state`**。
   - 若 `state.live == false`：不要投递 `start` 试探参数（非 Live 下会直接撞 `not in Live` 并覆写 `state.error`），先请用户进入 Live 演出，再运行 `python -B record_ipc.py call state --pretty` 刷新。
   - 当 `state.live == true` 时，`state.look` 给出当前渲染基线：当前 RT 实际尺寸为 `sourceWidth × sourceHeight`，`fillAspect` 为游戏窗口比例。
   - `state.error` 保存的是最近一次失败文本，进入 Live 不会自动清零，因此握手时读到历史 `error` 无需惊慌；在 Live 内正常投递 `start` 会先清空它再写入本次结果（仅非 Live 下直接覆写为 `not in Live`），留待 Step 4 按事件区分即可。

2. **获取编码器能力摘要**：
   ```powershell
   python -B record_ipc.py call catalog --summary --timeout 20
   ```
   - 若 `ready` 为 `false`，间隔重试至 `ready: true`。需要查阅某个编码器的私有参数列表时，按名单独拉取：
     ```powershell
     python -B record_ipc.py call catalog --encoder hevc_nvenc --timeout 20 --pretty
     ```

---

## Step 2：推导参数与确认门禁

结合用户目标、Step 1 探测结果与 [GUIDE.md](./GUIDE.md) 规则，生成完整 `start` 参数方案：

1. **编码器与像素格式**：
   - 优先匹配可用硬件编码器（`hevc_*` / `av1_*` > `h264_*`）。运行态硬件编码器的 `pixelFormatMask` 固定为 `0`，应结合 `hardware`、`supports8Bit`、`supports10Bit`、`cuda444` 及 NVIDIA 官方能力表判断合法像素格式。
   - 硬件 `4:4:4` 仅在支持该格式的 NVENC 且 `cuda444 == true` 时可用；`av1_nvenc` 不支持 `4:4:4` 与无损；AMD `*_amf` 必读 [AMF.md](./AMF.md)（10-bit 用 `rc=cqp`，禁用 `rc=qvbr`）；`libsvtav1` 的 10-bit 无损存在码值漂移，10-bit 真无损应选 `libx265` / `ffv1` / `hevc_nvenc`。
2. **色彩管线**：
   - SDR（`hdr: false`）：固定 BT.709 Full Range。
   - HDR10（`hdr: true`）：需非 H.264、支持 10-bit 的编码器及 10-bit `pixelFormat`（或留空 `""`）；默认 `colorRange: 1`（Full）、`hdrPaperWhiteNits: 203.0`、`hdrMaxNits: 4000.0`、`hdrRollOff: true`、`hdrClli: false`（若播放端依赖 `MaxCLL/MaxFALL` 建议设为 `true`）。
3. **清晰度档位与画幅构图**：
   - `state.look.sourceWidth × sourceHeight` 就是当前渲染 RT 的真实尺寸，`targetShortEdge` 与 `supersample` 是显式的画质清晰度档位。
   - 需要特定清晰度（如 `1440` / `2160`）时显式设置 `live.look.targetShortEdge` 并保持 `outWidth=0, outHeight=0`；若沿用玩家当前清晰度设置（`state.look.supersample`），则 `targetShortEdge` 与 `supersample` 均传 `0`。
   - **区分清晰度与画幅构图**：只调整清晰度时，**必须保持 `expandMode: -1`**。切换 `expandMode: 1`（Fill）会按窗口比例 `fillAspect` 重算相机宽高比并改变构图；`expandMode: 2 / 3` 会将画幅分别锁定为 `16:9` / `21:9`。
   - 预估目标长边时：仅在 `expandMode == 1` 下使用 `shortEdge * fillAspect`；其余情况统一按当前 RT 比例 `sourceWidth / sourceHeight` 推算。若使用 GPU 缩放（`outWidth` / `outHeight`），建议只做 `1.25x` 以内微调。
4. **容器与写盘**：
   - 严格恒定帧率（如 `60` / `120` fps）首选 `mp4`；`matroska`（别名 `mkv`）在 1ms 时间基下会产生整毫秒 PTS 量化。
   - 需要 `ioBufferMb`（`8..64` MB）大缓存时不要设置 `movflags: "+faststart"`，两者互斥。
5. **`avOptions`**：
   - 仅保留基础 `preset`、质量控制模式与管线必要项，不传接管键。
   - NVENC 相关说明见 [GUIDE.md](./GUIDE.md) 第 8.3 节；AMF 相关说明见 [AMF.md](./AMF.md)。
6. **输出路径**：
   - 默认拼为 `<gameDir>_GkmSuite\recordings\live_YYYYMMDD_HHMMSS.<mp4|mkv>`（或用户指定路径）。

### 确认门禁（调用 `start` 前执行）

向用户一次性确认以下内容，**收到明确答复后再进入后续步骤**：
1. **已确定的完整参数摘要**：编码器、像素格式、SDR/HDR 与 `hdrClli`、清晰度档位与预期宽高、fps、`fullSong`、容器、输出路径、关键 `avOptions`（开录前 `encodeFps` 未知，不做凭空耗时估算）。
2. **进度展示偏好**：询问用户希望如何查看录制进度（例如在终端实时刷新显示、仅静默等待录完通知等）。
3. **音频导出提醒**：若最终需要配音轨，提醒用户**现在就在 Live 内按 `Ctrl + Alt + A` 导出 `.fsb`**（启用 `fullSong` 时录完会直接退出 Live，届时无法补导出）。

---

## Step 3：配置与脚本存档（可选）

经用户确认后，按需把本次配置（如 `start.json`）或可复用的启动、进度展示脚本保存到双方约定的位置，方便后续重录或复用。

---

## Step 4：启动录制与进度监测

1. **创建父目录**：Hook 不会自动创建目录，先确保 `settings.path` 所在目录存在。
2. **订阅建基线后投递 `start`**：
   - 先用 `record_ipc.py` 的 `Client.subscribe()` / `watch` 建立订阅并记下初始 `seq`，再通过 `call start --params @start.json` 投递请求，仅依据 **`seq > 基线`** 的事件判定结果：
     - **已受理**：`phase` 进入 `waitingTarget` / `openingEncoder`（`pending: true`）或 `recording: true`（注意 `session.*` 字段在进入 `recording: true` 后才填充，此时核对其与请求一致）。
     - **启动失败**：`seq > 基线` 后出现非空 `state.error`（即便文本与旧错相同）即判定本次失败，中止并对照 [GUIDE.md](./GUIDE.md) 第 9 节或 [AMF.md](./AMF.md) 排查。
   - 若不使用订阅而改用 `call state` 轮询：虽然 Live 内投递 `start` 时会先置空旧 `error`，但纯轮询可能错过清空瞬间或难以分辨前后相同的报错文本，基线已有滞留错误时仍建议改用订阅 `seq` 基线。
3. **核对运行时状态与 `fullSong`**：
   - 进入 `recording` 后确认 `state.convert` 符合预期（硬件 `gpu`，软件 `nv12` / `p010` / `yuv444`；出现 `rgba` 需告警排查）及 `state.actualPixelFormat`（如 NVENC 10-bit 4:4:4 映射为 `yuv444p16le`、AMF 10-bit 为 `p010le` 属正常）。
   - 启用 `fullSong: true` 时检查 `state.durationSeconds`：大于 `0` 才会自动在结尾前 `0.5s` 停录；若首条 `recording` 事件仍为 `-1`，从下一条 `state` 事件或 `call state` 再确认一次（`progress` 事件不含该字段）。若确认持续 `<= 0`，提醒用户准备手动 `stop`。
4. **按用户偏好展示进度并等待结束**：
   - 按 Step 2 约定的方案由 Agent 自主实现进度展示（例如在终端实时刷新显示帧数、时间进度、实测 `progress.encodeFps`、预计剩余墙钟 `剩余内容秒数 × targetFps / encodeFps`、`bytesWritten`、`droppedFrames`/`writeErrors`，或静默运行 `record_ipc.py watch --until-idle`）。
   - Agent 自身不需要定期向用户刷屏汇报进展；当 `encodeFps < targetFps` 时属 TimeLock 正常步进。等待会话回到 `recording == false && phase == "idle"`（或出现报错）后进入 Step 5。

---

## Step 5：收尾验收与后期指引

1. **确认停止与核验产物**：
   - 通过 `state` 确认 `recording == false && phase == "idle" && error == ""`（回到 `idle` 后 `bytesWritten` / `width` / `height` 清零、`durationSeconds` 重置为 `-1`，而 **`state.path` 会保留至下次开录前**；`droppedFrames` / `writeErrors` 以录制期间最后快照为准）。
   - **直接检查磁盘文件本体**（`state.path`）：核实文件存在、体积合理；对严格 CFR 的 MP4 成片，核验 **`nb_frames / duration ≈ targetFps`**（`fullSong` 且 `durationSeconds > 0` 时，成片时长约等于 **`durationSeconds - 0.5s`**）。
   - **HDR10 元数据验收**：若本机装有 `ffprobe`，执行 `ffprobe -v error -show_entries stream_side_data <输出文件>` 检查 `Mastering display metadata` 与（如开启）`Content light level metadata`；若无 `ffprobe`，用 Python 标准库按 ISO-BMFF box 结构跳过 `mdat` 只读头部，检查 `colr`（`bt2020 / smpte2084 / bt2020nc`）、`mdcv` 与 `clli` box。
2. **按需提示后期处理**：
   - **音画混流**：配合 [convert_fsb.py](./convert_fsb.py) 与 [AUDIO.md](./AUDIO.md) 解码混流（`fullSong` 适用 0 偏移 + 尾部 `-t <video_seconds>` 裁齐）。
   - **HDR10 转 SDR**：按 [TONEMAP.md](./TONEMAP.md) 设置 `npl=203` 做平滑 Tone Mapping 或 `tonemap=clip` 复刻游戏原生 `[0, 1]` 截断。
   - **跨端兼容重封装**：直出 HEVC MP4 默认写入 `hev1` 且未开 `+faststart` 时 `moov` 在 `mdat` 之后；面向 QuickTime / Safari / iOS 或网页直放时，可无损重封装一次：
     ```powershell
     ffmpeg -i <输入> -c copy -tag:v hvc1 -movflags +faststart <输出>
     ```
   - **60fps MKV 时间基整理**：如录制了 `matroska` / `mkv`，在外部转封或二压时按 [GUIDE.md](./GUIDE.md) 第 7.1 节重定恒定帧率时间基。
