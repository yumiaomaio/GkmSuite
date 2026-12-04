# Live 音频导出、解码与混流指南

本文档是 [SKILL.md](../SKILL.md) 与 [convert_fsb.py](../scripts/convert_fsb.py) 的配套实操手册，说明如何导出 Live 原装母带音频（`.fsb`）、解码为 `.wav` 并无损重封装混流进录制视频。

## 依赖工具

- **解码 `.fsb` → `.wav`**：优先使用随 `-ffmpeg` 发行包附带的 **`<gameDir>_GkmSuite\vgmstream\vgmstream-cli.exe`**（[convert_fsb.py](../scripts/convert_fsb.py) 会自动探测它并按 `-W 4 -i` 输出 32-bit float `.wav`，无需安装 `pyvgmstream`；若缺失再回退 `pyvgmstream`）
- **裁剪与混流**：优先使用随 `-ffmpeg` 发行包附带的 **`<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe`** 与 **`ffprobe.exe`**（不存在时再回退系统 `PATH` 中的 `ffmpeg` / `ffprobe`）

---

## 一、对齐规则（先看结论）

| 录制模式 | 起点偏移 | 尾部处理 |
|---|---|---|
| **`fullSong: true`（整曲直录）** | **0 偏移**（音频从 `0` 开始，不做 `-ss` / `-itsoffset`；**注意**：若当前场景不支持 seek 导致退化为从中途开录，不可套用 0 偏移，须按下方中途开录处理） | **只从尾部按精确视频时长 `-t <video_seconds>` 裁掉多余音频** |
| **`fullSong: false`（中途开录）** | 不能套用 0 偏移；需按录制起点对应的时间轴位置加 `-ss` 手动对拍 | 建议需要音轨时优先使用 `fullSong: true` |

---

## 二、三步完成导出与混流

### Step 1：在游戏内导出 `.fsb`（含自动 `.wav` 解码）

1. 进入目标 Live 演出，待曲目加载完毕后按 **`Ctrl + Alt + A`**。
   - 若本次录制启用了 `fullSong: true`，曲终会自动退出 Live，因此**务必在开录前（或退出 Live 前）按 `Ctrl + Alt + A`**。
2. 导出的文件名形如：
   `<gameDir>_GkmSuite\live_audio\sud_music_live_<song>-<singer>_true-001.fsb`
   （`gameDir` 来自 `hello`；注意 `.fsb` 在 **`_GkmSuite\live_audio\`** 目录下，不在 `_GkmSuite\recordings\` 下。）
   - 若 `<gameDir>_GkmSuite\vgmstream\vgmstream-cli.exe` 存在（`-ffmpeg` 发行包已自带），游戏内会在后台自动调用它并在同目录（`_GkmSuite\live_audio\`）生成同名 **`48 kHz / 2ch / 32-bit float` `.wav`**，Toast 提示变为 `.fsb + .wav` 后即可跳过 Step 2。
3. 每首曲目每次加载只写入一次并清空内存缓存：若同一场内再次按 `Ctrl + Alt + A` 无新文件写入（日志提示 `Nothing new since the last dump`），说明 `.fsb` 此前已落盘，直接到 `<gameDir>_GkmSuite\live_audio\` 目录取用即可。

### Step 2：手动解码 `.fsb` 为 `.wav`（仅当尚未生成 `.wav` 时需要）

> 注意：不传路径参数时 `convert_fsb.py` 默认只扫描 `~\Saved Games\gakumas\_GkmSuite` 及其 `live_audio/` 子目录；调用时始终显式传入 `<gameDir>_GkmSuite\live_audio`（或 `<gameDir>_GkmSuite`）或具体的 `.fsb` 路径。

```powershell
# 解码单个 .fsb（同目录生成同名 .wav）
python -B "<skill_dir>/scripts/convert_fsb.py" "<gameDir>_GkmSuite\live_audio\<track>.fsb"

# 指定输出 .wav 路径
python -B "<skill_dir>/scripts/convert_fsb.py" "<gameDir>_GkmSuite\live_audio\<track>.fsb" -o live_audio.wav

# 批量解码 _GkmSuite\live_audio\（或整个 _GkmSuite 目录）下的 .fsb
python -B "<skill_dir>/scripts/convert_fsb.py" "<gameDir>_GkmSuite\live_audio"

# 直接调用随包的 vgmstream-cli.exe（-W 4 强制 32-bit float，-i 忽略循环信息）
"<gameDir>_GkmSuite\vgmstream\vgmstream-cli.exe" -W 4 -i -o "<out.wav>" "<gameDir>_GkmSuite\live_audio\<track>.fsb"
```

解码产物默认为 **`48 kHz / 2ch / 32-bit float` `.wav`**（注：若未找到 `vgmstream-cli.exe` 而回退到 `pyvgmstream`，其 `decode_buffer_to_wav_file` 默认写出整型 PCM `.wav`；若需手动指定工具路径可加 `--vgmstream-cli <path>`；目录批量模式会覆盖同名 `.wav`）。

### Step 3：获取精确视频时长并混流

先用 `<gameDir>_GkmSuite\ffmpeg\ffprobe.exe` 查询录制视频的精确时长 `<video_seconds>`（不要用 `-shortest` 代替 `-t`）：

```powershell
"<gameDir>_GkmSuite\ffmpeg\ffprobe.exe" -v error -select_streams v:0 -show_entries stream=duration -of default=nw=1:nk=1 <video.mp4>
```
- 无 `ffprobe` 时：可用 `frames / targetFps` 计算（CFR MP4 精确一致），或从 MP4 `mvhd` box 的 `duration / timescale` 读取。

#### 方案 A：AAC 音轨混流进 MP4（`-c:v copy`）

- `-c:v copy` 不重编码视频，SDR 与 HDR10（`colr` / `mdcv` / `clli`）元数据完整保留；
- **若源视频为 `.mkv`**：不建议直接 `-c:v copy` 转封装进 `.mp4`（会保留 1ms 时间基量化，部分剪辑软件仍会视为 VFR）；请先按 [GUIDE.md](./GUIDE.md) 第 5.1 节用 `-fps_mode cfr -r <fps>` 重定时间基（或直接采用下方方案 B 混流进 MKV）；
- **仅当视频编码为 HEVC（`hevc_*` / `libx265`）时按兼容需要追加 `-tag:v hvc1`**（H.264 / AV1 不要加 `-tag:v hvc1`）。

```powershell
# H.264 / AV1 视频（若视频为 HEVC，在输出文件前按需加上 -tag:v hvc1）
"<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -y -i <video.mp4> -i <audio.wav> `
  -map 0:v:0 -map 1:a:0 `
  -c:v copy `
  -c:a aac -b:a 320k -ar 48000 -ac 2 `
  -t <video_seconds> `
  -movflags +faststart `
  <output.mp4>
```

#### 方案 B：无损音频混流进 MKV（`pcm_f32le`）

```powershell
"<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -y -i <video> -i <audio.wav> `
  -map 0:v:0 -map 1:a:0 `
  -c:v copy -c:a pcm_f32le -t <video_seconds> `
  <output.mkv>
```

- `pcm_f32le` 可无损保留 32-bit float 原始波形（峰值高于 `0 dBFS` 也不会削波）；若转为 `flac` 等整数格式，可先按下方“防削波余量（可选）”确认峰值；
- 若源视频为 MKV 且需要严格恒定帧率时间基，处理方式见 [GUIDE.md](./GUIDE.md) 第 5.1 节。

#### 方案 C：仅裁剪纯净 `.wav`

```powershell
"<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -y -i <audio.wav> -t <video_seconds> -c:a pcm_f32le <audio_trim.wav>
```

#### 防削波余量（按需可选，默认不压音量）

`.fsb` 解码出的 32-bit float WAV 峰值有时可能略高于 `0 dBFS`。`pcm_f32le` 浮点格式无需调整电平；若转为 AAC 或 `flac` / 16/24-bit PCM 等整数格式并希望确保不削波，可先检查峰值再决定是否衰减：

```powershell
"<gameDir>_GkmSuite\ffmpeg\ffmpeg.exe" -i <audio.wav> -af volumedetect -f null -
```

- 若输出中的 `max_volume` 超过 `-1.0 dB`（例如 `+0.1 dB`），可在混流命令中追加线性余量滤镜（如 `-af "volume=-1.5dB"`，或仅衰减到 `-1.0 dBFS`）；
- 若未超过或无听感失真，保持默认原电平直出即可。

---

## 三、注意事项与验收排查

### 明确不要做的事
1. `fullSong: true` 下**不要**给音频加 `-ss` 或 `-itsoffset` 做“头补偿”——这会制造真实错位。
2. **不要**为了凑齐音频剩余长度给视频末尾补黑帧或冻结帧。
3. **不要**用 `-shortest` 替代显式 `-t <video_seconds>`（配合 `-c:v copy` 时截断点不稳定）。

### 常见现象与排错
- **录制时游戏内声音跑在画面前面**：慢于实时录制时，TimeLock 逐帧步进但游戏内实时音频按系统时钟正常播放，听感上音乐先走完属于正常现象，**不影响导出的 `.fsb` 母带与 0 偏移混流**。
- **日志提示 `No music bundle captured yet; enter a Live first`**：当前尚未进入或加载 Live 曲目包，先进入 Live 后再按 `Ctrl + Alt + A`。
- **日志提示 `Nothing new since the last dump`**：本次加载的曲目已导出过，直接去 `<gameDir>_GkmSuite\live_audio\` 查找对应 `.fsb` 即可。
- **目录下有多个 `.fsb` 文件**：文件名含曲目与歌手代号（`sud_music_live_<song>-<singer>_true-001.fsb`），按演出曲目和修改时间选择对应文件。

### 成片验收
1. **时长一致**：视频流与音频流时长均约等于 `<video_seconds>`；
2. **HDR 元数据未丢**：HDR10 成片重封装后，确认 `colr`（`bt2020 / smpte2084 / bt2020nc`）、`mdcv` 与（如有）`clli` 仍然存在；
3. **听感抽查**：对比前 10 秒第一个强拍与结尾收尾段，确认音画同步且无削波爆音。
