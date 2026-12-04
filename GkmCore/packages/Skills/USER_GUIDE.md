# GkmSuite 用户使用指南

**GkmSuite** 是《学園アイドルマスター》（学マス / Gakumas）PC 端的横屏与画质增强插件，通过代理 DLL 注入游戏进程，提供横屏/超宽屏适配、帧率与渲染画质调节、Live 播放控制与全景合成、Live 音频导出与逐帧录制、3D 自由摄影飞控及 HDR 原片抓拍等功能。

> [!NOTE]
> 本文档面向普通玩家介绍安装、日常操作、配置含义与常见问题排查。解压后也可直接用浏览器打开 `_GkmSuite/guide.html` 查看交互式 3D 使用与快捷键指南。

---

## 1. 安装与首次启动

### 1.1 安装步骤
1. 按需求下载对应压缩包，将其内容**整个解压到游戏根目录**（即 `gakumas.exe` 所在文件夹），确保根目录下存在 `winmm.dll` 与 `_GkmSuite/` 文件夹：
   - **标准版（`GkmSuite-<version>.zip`）**：含核心插件、`guide.html`、Ultra HDR 编码库（`libultrahdr/uhdr.dll`）与 `_GkmSuite/skills/hdr-photo-skill/`。
   - **完整录制版（`GkmSuite-<version>-ffmpeg.7z`）**：在标准版基础上额外附带 FFmpeg 9.1 运行时/CLI（`_GkmSuite/ffmpeg/`）、音频解码器 `vgmstream-cli.exe`（`_GkmSuite/vgmstream/`）与 Live 录制指引（`_GkmSuite/skills/recorder-skill/`）。
2. **备选代理 DLL（遇到冲突时）**：若 `winmm.dll` 与其他工具冲突或无法正常加载，可删除游戏根目录的 `winmm.dll`，并将 `_GkmSuite/version.dll.bak` 移动到游戏根目录后重命名为 `version.dll`。
3. **内置组件与指南**：
   - `_GkmSuite/libultrahdr/uhdr.dll` 已随压缩包内置，用于导出 `Ultra HDR JPEG` 格式照片；若缺失该文件，仅选 `Ultra HDR JPEG` 时会自动回退保存为 **HDR PQ PNG**，不影响正常使用。
   - `_GkmSuite/guide.html` 为交互式 3D 使用指南（双击用浏览器打开即可），`_GkmSuite/USER_GUIDE.md` 为本说明文档的本地副本。

### 1.2 更新插件（覆盖安装）
- **直接覆盖即可保留全部配置**：更新版本时，直接将新版压缩包解压到游戏根目录并在系统提示时选择**「覆盖并替换文件」**即可。
- 发行包内只包含程序 DLL、说明文档与运行时依赖（`winmm.dll`、`_GkmSuite/{USER_GUIDE.md, guide.html, ▓▒░COVENANT░▒▓.md, version.dll.bak, libultrahdr/, skills/, ffmpeg/, vgmstream/}`），**不包含** `config.json`、`camera_config.json`、`footer_config.json`、`safe_area_config.json` 及 `hdr_photos/`、`recordings/`、`live_audio/`，因此**不会替换或重置你已经保存的各项配置与导出文件**。
- **使用 `version.dll` 用户的额外一步**：若此前改用过 `version.dll`，覆盖解压后请删除新解压出来的 `winmm.dll`，并将新的 `_GkmSuite/version.dll.bak` 移至游戏根目录重命名为 `version.dll` 覆盖旧版，避免双代理并存。

### 1.3 启动须知
- **平台身份与免启动器直登**：默认保持 `禁用 (Windows / DMM)`，按原版 DMM 方式正常启动与使用商店、内购。如需脱离 DMM Game Player 直接运行 `gakumas.exe` 进入游戏，可在配置中心（`Ctrl + F12`）将「平台身份伪装」改为 `Android` 或 `iOS` 并重启。
  - **注意**：以 `Android` / `iOS` 登录时，DMM 商店与内购功能会被关闭，且不同平台的有偿石相互独立；切回 `禁用 (Windows / DMM)` 并重启即可恢复原版 DMM 流程。
- **渲染后端**：请保持游戏默认 **Direct3D 11** 启动。仅在手动加 `-force-d3d12` 启动且出现观众黑屏时，才需要尝试实验性 D3D12 兼容选项（D3D12 下 HDR 拍照与 Live 录制均不可用）。
- **首次全屏时机**：启动游戏后需先经过标题页进入**大厅**，再按 **`F12`** 切换无边框全屏横屏；未进大厅前会弹窗提示拦截。

---

## 2. 快捷键速查

### 2.1 全局与界面控制
| 快捷键 | 适用场景 | 功能说明 |
|---|---|---|
| **`F12`** | 进入大厅后 | 切换无边框全屏横屏 / 恢复原窗口 |
| **`Ctrl + F12`** | 全局 | 打开 / 关闭配置中心面板 |
| **`F11`** | 任意 3D 场景 | 手动抓拍当前帧 HDR 原片（仅 D3D11） |
| **`F6`** | OutGame（大厅等） | 打开 / 关闭底部栏位置与缩放微调面板 |
| **`F9`** | ADV 剧情 / Live | ADV 切换横屏铺满与原始比例；Live 循环切换画幅（原生 / 铺满 / 16:9 / 21:9） |

### 2.2 Live 演出控制
| 快捷键 | 适用场景 | 功能说明 |
|---|---|---|
| **`F7`** | Live 演出 | 打开 / 关闭 Live 播放控制条（含进度、汗水效果、拍照比例调整） |
| **`Ctrl + Alt + A`** | Live 演出 | 导出当前 Live 纯净原装母带音频（`.fsb`；`-ffmpeg` 版自动后台转为 48kHz 32-bit float `.wav`） |
| **`Enter`** | Live 回放 | 暂停 / 播放 |
| **`<` / `>`** | Live 回放 | 进度快退 / 快进 |

### 2.3 全景 Live 与 3D 自由摄影
| 快捷键 | 适用场景 | 功能说明 |
|---|---|---|
| **`F8`** | 3D 摄影 / 全景 Drone | 打开 / 关闭自由相机飞控与遥测面板 |
| **`Tab` / `Shift + Tab`** | 合成全景 Live | 多人曲目轮流切换 Focus 机位追踪的目标偶像 |
| **`Ctrl + F`** | 合成全景 Live | 切换 Focus 机位是否跟随角色正面朝向 |
| **`N`** | 3D 摄影 | 穿墙模式（Noclip）开 / 关 |
| **`WASD`** | 3D 摄影 / 全景 Drone | 镜头水平前后左右移动 |
| **`QE` / `RF`** | 3D 摄影 / 全景 Drone | 视角转向（`QE` 左右偏航 / `RF` 上下俯仰） |
| **`↑` / `↓`** | 3D 摄影 / 全景 Drone | 镜头高度升降 |
| **`←` / `→`** | 3D 摄影 / 全景 Drone | 镜头倾角滚转（按 `Backspace` 或小键盘 `0` 重置） |
| **`1` / `2`**（或小键盘 `1` / `2`） | 3D 摄影 / 全景 Drone | 焦距缩放（Zoom Out / In） |

> [!TIP]
> 3D 摄影与全景 Drone 模式下同时支持 **XInput 手柄**（左摇杆平移、右摇杆视角、LB/LT 升降、十字键左右滚转、右摇杆按下 `R3` 切换穿墙）。

---

## 3. 核心功能与配置说明

按 **`Ctrl + F12`** 打开配置中心。大多数选项修改并点击**「保存并应用」**后可实时生效；其中 **「全局启用 Hook」「输出运行诊断日志」「平台身份伪装」「D3D12 ComputeShader 兼容」** 修改后需要重启游戏生效。

### 3.1 基础与窗口
- **全局启用 Hook (`enabled`)**：总开关。关闭并重启后不再挂载任何游戏修改，仅保留 `Ctrl + F12` 面板方便随时重新开启。
- **平台身份伪装 (`platform_spoof`)**：
  - 默认 `禁用 (Windows / DMM)`，可选 `iOS` 或 `Android`。
  - 保持默认时完全沿用原版 DMM 启动、商店与内购流程；切换为 `Android` 或 `iOS` 并重启后可启用免 DMM 启动器直登（支持直接运行 `gakumas.exe`），但同时会关闭 DMM 商店与内购，且不同移动端平台的有偿石相互独立。切回 `禁用 (Windows / DMM)` 并重启即可恢复原版 DMM 运行方式。
- **悬浮面板主题色 (`ui_accent_theme`)**：切换 LiveBar、相机飞控、底部栏面板与 Toast 通知的高亮配色（霓虹青 / 活力橙），不影响配置中心本身。
- **F12 过渡动画 (`loading_anim_enabled` / `loading_anim_duration`)**：切全屏/还原时用加载遮罩遮挡窗口大小重排闪烁，默认开启、停留 `2.0` 秒后淡出。

### 3.2 横屏与视口
- **ADV 剧情横屏铺满 (`adv_expand`) & 2D 背景拉伸 (`adv_2d_expand`)**：
  - 控制竖屏 ADV 剧情是否自动铺满宽屏，可在剧情中随时按 `F9` 切换。
  - 游戏自带的原生横屏剧情或横屏视频始终以横屏显示，不受此开关影响。
- **Live 画幅扩展模式 (`live_expand_mode`) & 焦距补偿强度 (`live_focal_strength`)**：
  - 可在原生信箱（`Native`）、铺满视口（`Fill`）、锁定 `16:9` 或 `21:9` 间切换（Live 中按 `F9` 循环）。
  - 去除黑边后，物理相机焦距补偿可防止宽屏下人物显得过近；若在超宽屏下画面边缘畸变或构图过远/过近，可微调 `live_focal_strength`（范围 `0.5 ~ 5.0`，默认 `1.0`）。

### 3.3 渲染画质与帧率

> [!TIP]
> **游戏内画质建议**：在游戏设置中自定义画质时，建议将**「其他画质（其他效果 / 系统）」设为「最高」**。该项在「高」及以下档位会默认启用 `FSR` 后处理链（即使搭配插件超采也仍会以 1:1 额外执行一次全屏重采样与锐化 Pass，且默认阴影分辨率更低）；设为「最高」后会切回开销更低、无额外锐化且阴影更清晰的原生渲染管线，也是最推荐搭配 HDR 抓拍与超采微调的基准档位。

- **全局 / ADV 超采样 (`render_supersample_ratio`) & Live 超采样 (`live_supersample_ratio`)**：
  - 该参数是**渲染像素面积倍率**（实际宽高边长按平方根缩放，例如 `4.0` 代表 2× 边长，`1.75` 接近原版默认比例）。
  - 不同显示分辨率与显卡性能差异较大，**建议在游玩或观看 Live 时观察 GPU 占用与实际游戏帧率，按自身硬件情况自由调整**。
- **目标帧率上限 (`target_fps`) & 垂直同步 (`vsync_mode`)**：
  - 如需解锁 60 FPS 以上高帧率，需同时设置 `target_fps`（如 `120` 或 `无上限`）并调整 `vsync_mode`（`关闭` 或高刷屏配合 `每次垂直消隐`）；若只调高帧率而 VSync 仍限制为刷新率/半刷新率，帧率仍会被锁定。
- **SSR 精度 / 阴影分辨率 / 观众画质 / 模型 LOD**：
  - **SSR 精度 (`ssr_quality_override`)**：`极高 (256 步)` 可进一步减少舞台长距离反射断裂与噪点。
  - **阴影分辨率 (`shadow_resolution_override`)**：支持 `2048 px`、`4096 px`（包内隐藏 Ultimate 档位）与 `8192 px`。
  - **舞台观众 (`crowd_quality_override`)** 与 **模型细节距离 (`lod_bias_override`)**：可突破原版预设限制保留更多 3D 观众或推远低模切换距离。
  - 以上几项可自行尝试不同档位，结合实际画面效果与帧数表现选择适合自己的配置即可。

### 3.4 Live 演出与全景、3D 飞控、底栏微调
- **Live 汗水效果 (`live_sweat_remove`)**：支持「自然流汗」「仅移除面部湿润高光」「完全移除汗水效果」，可在 `Ctrl + F12` 或 `F7` 播放条中实时切换。
- **Live 原装音频导出 (`Ctrl + Alt + A`)**：在 Live 演出曲目加载完成后按下，会将当前曲目母带音频导出为 `.fsb` 到 `_GkmSuite/live_audio/`；若使用 `-ffmpeg` 完整版（存在 `_GkmSuite/vgmstream/vgmstream-cli.exe`），插件会自动在后台将其解码为同目录下的同名 **`48 kHz / 2ch / 32-bit float` `.wav`**。
- **Live 逐帧离线录制（需 `-ffmpeg` 完整版）**：插件内置命名管道录制接口，支持按固定步长无丢帧导出纯净高分 SDR / HDR10 视频（无音轨），具体用法见下文 **3.6 节**。
- **普通 Live 合成全景 (`live_panorama_enabled`)**：
  - 开启后**重进 Live** 生效，为普通 Live 合成官方 Focus / Crane / Stage / Drone 机位（已隔离本地保存，不会覆盖你在官方全景 Live 中的机位书签）。
  - **`Tab` 切换目标偶像**与 **`Ctrl + F` Focus 跟随朝向**仅在「合成全景」中有效，官方自带全景 Live 不触发这两项操作；**`F8` Drone 6-DOF 自由飞控**则对官方与合成全景均有效。
- **相机飞控面板 (`F8`)**：
  - 在 3D 摄影与全景 Drone 间**共享** `camera_config.json` 中保存的四轴速度倍率；面板内的总速度、冲刺倍率、穿墙与倾角仅作用于当前会话，不写入配置。
- **OutGame 底部栏微调 (`F6`)**：
  - 仅在横屏状态下生效，拖动滑块可实时预览，需点击面板内**保存**按钮才会写入 `footer_config.json`。

### 3.5 HDR 原片拍照
- **HDR 拍照（`F11` / `hdr_photo_on_shutter`）**：
  - **`F11` 手动抓拍**：可在任意 3D 场景随时按下抓拍 HDR 原片到 `_GkmSuite/hdr_photos/`，**独立工作、不受快门同步开关限制**。
  - **快门同步（`hdr_photo_on_shutter`，默认关闭）**：默认不随游戏快门自动拍照；如需在 Live 拍照或 3D 摄影按下快门时自动同步保存一份 HDR 原片，可在 `Ctrl + F12` 配置中心开启「快门同步导出 HDR 原片」。
  - 导出的是**游戏后处理调色（Tonemap）之前的线性 HDR 原片，且不含游戏 UI 与水印**，因此直接看图时的亮度、色调与游戏内普通截图并不相同。
  - **格式选择 (`hdr_photo_format`)**：
    - **`仅 Ultra HDR JPEG`**（默认）：内嵌 SDR 底图与增益图（Gain Map）。由于编码机制限制，其 HDR 表现不如 PQ PNG / Linear EXR 完美，呈现效果也与另外两种格式不同；但胜在**适合在社交媒体直接分享，且对普通非 HDR 显示器与看图软件兼容性最好**。若缺少 `uhdr.dll`，该选项会自动回退保存为 `HDR PQ PNG`。
    - **`仅 HDR PQ PNG`**：标准 10-bit PQ 编码 HDR 图片，适合在开启 HDR 的显示器/播放器上查看完整高光动态范围。
    - **`仅 Linear EXR`**：未压缩线性半浮点原片，适合导入 Lightroom / Photoshop / DaVinci 等工具做专业后期调色。
    - **`PNG + EXR 两者`**：同时导出 `HDR PQ PNG` 与 `Linear EXR`。
    - **`PNG + EXR + Ultra HDR`**：同时导出全部三种格式，方便同时兼顾社交分享、直接预览与专业后期。

### 3.6 Live 逐帧离线录制（需 `-ffmpeg` 完整版）

完整版（`GkmSuite-<version>-ffmpeg.7z`）内置了 FFmpeg 9.1 运行时、CLI、`vgmstream-cli.exe` 与 `_GkmSuite/skills/recorder-skill/`。

- **前置条件与限制**：
  - 必须保持 **Direct3D 11** 渲染后端（`-force-d3d12` 下不可用），且必须在 **Live 演出或回放中** 启动录制。
  - **TimeLock 定步长**：录制期间游戏按目标帧率步进，哪怕 4K/HDR10 编码速度慢于实时也**不会丢帧**（只会增加总耗时）；录制期间 `F7`、`F9`、`Enter`、`<` / `>` 等回放与画幅键会锁定。
  - **纯视频流 & 导出音频时机**：录制输出为**无音轨**纯视频（默认写到 `_GkmSuite/recordings/`）；启用整曲自动停止（`fullSong: true`）时会在曲终前 `0.5s` 自动停录并退出 Live，因此需要配音轨时请**务必在开录前（或退出 Live 前）先按 `Ctrl + Alt + A`** 导出音频到 `_GkmSuite/live_audio/`（`-ffmpeg` 版会自动生成同名 `.wav`）。

#### 方式一：交给 AI 助手自动录制（推荐）
1. 进入目标 Live 演出，加载完成后按 **`Ctrl + Alt + A`** 导出母带音频。
2. 将游戏目录下的 `_GkmSuite/skills/recorder-skill/SKILL.md` 路径提供给支持 Skill / Agent 的 AI 助手（需能执行本地 Python 命令，已安装 **Python 3.10+**），说明想要的清晰度（如 1440p / 4K）、帧率或 SDR/HDR10 需求即可；AI 会自动探测显卡编码器、配置参数、监控进度并用随包 `ffmpeg.exe` 混流成片。

#### 方式二：手动命令行录制与混流（需 Python 3.10+）
1. **查看本机可用编码器**（游戏进入 Live 后在 PowerShell 运行）：
   ```powershell
   python -B "_GkmSuite\skills\recorder-skill\scripts\record_ipc.py" call catalog --summary --timeout 20
   ```
2. **创建配置文件**（例如保存为 `_GkmSuite\start.json`，按需修改 `encoder` 如 `hevc_nvenc` / `hevc_amf` / `libx265`、`path` 绝对路径及 `targetShortEdge`）：
   ```json
   {
     "settings": {
       "encoder": "hevc_nvenc",
       "pixelFormat": "yuv420p",
       "container": "mp4",
       "outWidth": 0,
       "outHeight": 0,
       "avOptions": "preset=p6;rc=vbr;cq=18;b=0",
       "ioBufferMb": 32,
       "hdr": false,
       "colorRange": 1,
       "path": "C:\\path\\to\\gakumas\\_GkmSuite\\recordings\\live_out.mp4"
     },
     "live": {
       "fps": 60,
       "fullSong": true,
       "look": { "expandMode": -1, "targetShortEdge": 1440, "supersample": 0.0, "sweatLevel": -1 }
     }
   }
   ```
   > 完整参数边界与 N 卡 / A 卡 `avOptions` 推荐见 `_GkmSuite/skills/recorder-skill/references/` 下的 `GUIDE.md`、`ENCODER_NVENC.md` 与 `ENCODER_AMF.md`。
3. **启动录制**（需提前确保 `path` 所在文件夹存在；`fullSong: true` 到曲终会自动停录，也可在另一终端执行 `call stop` 提前停止）：
   ```powershell
   python -B "_GkmSuite\skills\recorder-skill\scripts\record_ipc.py" record --params @_GkmSuite\start.json --interval 100
   ```
4. **音画混流**（用随包 `ffprobe.exe` 查出视频时长 `<video_seconds>` 后，将视频与 `_GkmSuite\live_audio\*.wav` 合并）：
   ```powershell
   _GkmSuite\ffmpeg\ffprobe.exe -v error -select_streams v:0 -show_entries stream=duration -of default=nw=1:nk=1 "_GkmSuite\recordings\live_out.mp4"
   _GkmSuite\ffmpeg\ffmpeg.exe -y -i "_GkmSuite\recordings\live_out.mp4" -i "_GkmSuite\live_audio\<track>.wav" -map 0:v:0 -map 1:a:0 -c:v copy -c:a aac -b:a 320k -ar 48000 -ac 2 -t <video_seconds> -movflags +faststart "_GkmSuite\recordings\live_muxed.mp4"
   ```
   > 若视频为 HEVC 编码且需兼容部分移动端/网页播放器，可在输出路径前追加 `-tag:v hvc1`；若希望保留无损 32-bit 浮点音轨，可改用 `.mkv` 容器并将音频编码设为 `-c:a pcm_f32le`（详见 `_GkmSuite/skills/recorder-skill/references/AUDIO.md`）。

### 3.7 实验性选项与调试工具
- **贴图流送显存预算 (`texture_memory_budget_mb`)**：解除原版 1024 MB 贴图流送预算上限；实际画面/流畅度改善通常不明显，按需调整即可。
- **禁用自动动态分辨率轮询 (`disable_auto_dynamic_res`) & 提升后台加载优先级 (`boost_loading_priority`)**：桌面端可按需开启，用于减少帧耗时采样与后台加载降级。
- **D3D12 ComputeShader 兼容 (`d3d12_compute_compat`)**：**实验性功能**，仅配合 `-force-d3d12` 启动参数解决 D3D12 观众黑屏；一旦遇到版本不兼容或异常会在当次运行中自动静默关闭，且 D3D12 下 **HDR 拍照不可用**，日常使用建议保持关闭。
- **网页抓包调试 (`html_copy` / `html_dump_url` / `html_dump_content`)**：仅在需要提取游戏内 WebView 活动页面 URL 或 HTML 源码时开启。

---

## 4. `_GkmSuite/` 数据目录说明

插件会在游戏目录下的 `_GkmSuite/` 自动管理运行数据：

| 文件 / 目录 | 说明 |
|---|---|
| `guide.html` / `USER_GUIDE.md` | 随包附带的交互式 3D 使用指南（浏览器打开）与本文档副本 |
| `version.dll.bak` | 备选代理 DLL（若 `winmm.dll` 冲突，可移至游戏根目录改名为 `version.dll`） |
| `libultrahdr/uhdr.dll` | `Ultra HDR JPEG` 编码运行时库 |
| `skills/` | 随包附带的 AI 指引与辅助脚本（`hdr-photo-skill/` 全版本附带；`recorder-skill/` 仅 `-ffmpeg` 完整版附带） |
| `ffmpeg/` | `-ffmpeg` 完整版自带的 FFmpeg 9.1 运行时 DLL 与 `ffmpeg.exe` / `ffprobe.exe` |
| `vgmstream/` | `-ffmpeg` 完整版自带的 `vgmstream-cli.exe` 及解码依赖库（用于自动将 `.fsb` 转为 `.wav`） |
| `config.json` | 主配置文件（含未在 UI 中展示的 `check_update_on_startup`，默认 `true`，可手动改为 `false` 关闭启动检查更新） |
| `camera_config.json` | `F8` 自由相机四轴速度配置（3D 摄影与 Live Drone 共用） |
| `footer_config.json` | `F6` OutGame 底部栏横屏布局配置 |
| `safe_area_config.json` | 移动端串流安全区/刘海屏边距配置（纯 JSON，桌面端保持 `enabled: false` 即可） |
| `gkmhook.log` | 运行诊断日志（默认开启，每次启动自动轮转，最多保留 5 份历史归档） |
| `hdr_photos/` | `F11` 与快门同步导出的 HDR 原片目录 |
| `recordings/` | Live 逐帧录制默认输出视频目录 |
| `live_audio/` | `Ctrl + Alt + A` 导出的 Live 原装母带音频（`.fsb`）与自动解码生成的 `.wav` |
| `html_urls.txt` / `html/` | 开启网页抓包调试后的导出文件 |

---

## 5. 常见问题排查（FAQ）

1. **按 `F12` 没反应或弹窗提示不能切换全屏？**
   - 请先通过标题界面进入**大厅**再按 `F12`。
   - 若初始启动窗口已被拉成横屏或非常规竖屏比例，插件会阻止切换以防恢复窗口时比例异常；请在常规竖屏窗口下重启游戏后再切全屏。
   - 检查是否在配置中心意外关闭了「全局启用 Hook (`enabled`)」。
2. **在配置中心点击了「恢复默认」，还需要点保存吗？**
   - 不需要，点击「恢复默认」会立即重置全部配置并写入 `config.json` 生效。
3. **调高了帧率上限，游戏帧率还是被锁在 60 或显示器刷新率一半？**
   - 检查 `vsync_mode` 是否仍为跟随游戏或隔次垂直消隐，建议改为 `关闭` 或 `每次垂直消隐`，同时确认游戏内与显卡控制面板没有额外锁帧。
4. **打开 `hdr_photos/` 里的图片觉得发灰、偏暗或和游戏截图不一样？**
   - 如果看的是 `Linear EXR` 或 `HDR PQ PNG`，在不支持 HDR 色彩管理的看图软件中会显得发灰或偏暗；`Ultra HDR JPEG` 虽兼容普通设备，但色彩与 `PNG`/`EXR` 也有差异。建议开启系统 HDR 并使用支持对应格式的图片查看器或后期软件打开。
5. **游戏大版本更新后部分功能失效、画面异常或报错？**
   - 若多次重启游戏后仍无法恢复，通常是因为游戏更新导致底层接口或结构发生变化，请等待插件后续更新适配；期间可按 `Ctrl + F12` 关闭「全局启用 Hook (`enabled`)」并重启，或将游戏根目录下的 `winmm.dll`（或 `version.dll`）移出根目录（例如暂存进 `_GkmSuite/` 文件夹）以恢复原版运行。
6. **开启「普通 Live 合成全景」后，进入部分曲目一直卡在 `Now Loading`、不出现 `Tap to start`？**
   - 这是合成全景在**未缓存曲目**上的已知竞态问题：普通 Live 预下载清单不包含全景注视资源（`lok_*`），首次加载时若资源时序刚好命中全景注视分支，会因本地缺少对应资源包而中断加载（但不会闪退）。
   - **解决办法**：先在 `Ctrl + F12` 关闭「普通 Live 合成全景（`live_panorama_enabled`）」并保存，正常进入一次该曲目（或先进入一次 3D 摄影 / 官方全景 Live 让公共资源完成缓存），之后再重新开启即可正常加载。
7. **与其他第三方插件（如 `localify`）共存需要注意什么？**
   - **不对任何其他第三方插件 / Mod 的兼容性做保证**。同时挂载多个代理 DLL 或存在同类功能 Hook（分辨率、窗口、帧率、画质、相机、平台伪装等）时均可能发生冲突；若遇 `winmm.dll` 占用冲突，可将本插件改为 `version.dll` 代理（见 1.1 节）。
   - **与 `localify` 共存参考**（基于 `3.5.0`，编辑 `gakumas-local/localizationConfig.json`）：
     - 以下与本插件重叠的功能务必保持关闭（默认值或显式设为 `false` / `0`）：`dmmUnlockSize = false`、`gameOrientation = 0`、`enableFreeCamera = false`、`enableGyroEmu = false`、`useCustomeGraphicSettings = false`、`targetFrameRate = 0`。
     - **平台伪装二选一**：通过 DMM 启动并使用 `localify` 的 iOS 登录与充值拦截时，将 `GkmSuite` 的 `platform_spoof` 设为禁用，仅开 `localify` 的 `loginAsIOS = true`；若需无 DMM 启动器直登或 `Android` 伪装，则仅用 `GkmSuite` 的 `platform_spoof`，保持 `loginAsIOS = false`。
     - **已知残留风险**：即便按上述设置，`localify` 仍会无条件挂载部分底层 Hook 并接管窗口样式与消息（如失焦、关闭行为），因此仍可能出现偶发启动竞态或窗口失焦/退出异常。
8. **如何临时停用、暂存移除或彻底卸载？**
   - **保留加载但停用 Hook**：按 `Ctrl + F12` 关闭「全局启用 Hook」并重启游戏（后续仍可按 `Ctrl + F12` 重新打开）。
   - **临时移除插件（完全不注入）**：将游戏根目录下的 `winmm.dll`（或 `version.dll`）移动到其他位置（例如移入 `_GkmSuite/` 文件夹暂存），游戏即完全按原版运行；需要恢复时再移回游戏根目录即可。
   - **彻底卸载**：删除游戏目录下的 `winmm.dll`（或 `version.dll`）以及整个 `_GkmSuite/` 文件夹。
