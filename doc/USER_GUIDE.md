# GkmSuite 用户使用指南

**GkmSuite** 是《学園アイドルマスター》（学マス / Gakumas）PC 端的横屏与画质增强插件，通过代理 DLL 注入游戏进程，提供横屏/超宽屏适配、帧率与渲染画质调节、Live 播放控制与全景合成、Live 音频导出与逐帧录制、3D 自由摄影飞控及 HDR 原片抓拍等功能。

> [!NOTE]
> - 解压后推荐用浏览器打开 `_GkmSuite/guide.html` 查看**交互式 3D 使用与快捷键指南**；本 Markdown 文档为功能、配置项与排错的完整文本参考。
> - 说明文档与 FAQ 可能会在 GitHub 上独立更新而不重新发布压缩包；当前本地副本仅反映打包时版本，最新说明请以 [GitHub 在线版 USER_GUIDE.md](https://github.com/yumiaomaio/GkmSuite/blob/main/doc/USER_GUIDE.md) 为准。

---

## 1. 安装、更新与首次启动

### 1.1 选择版本并安装
将下载的压缩包**整个解压到游戏根目录**（即 `gakumas.exe` 所在文件夹），确认根目录下存在 `winmm.dll` 与 `_GkmSuite/` 文件夹：

- **标准版（`GkmSuite-<version>.zip`）**：含核心插件、`guide.html`、Ultra HDR 编码库（`libultrahdr/uhdr.dll`）与 `_GkmSuite/skills/hdr-photo-skill/`。
- **完整录制版（`GkmSuite-<version>-ffmpeg.7z`）**：在标准版基础上额外内置 FFmpeg 9.1 运行时与 CLI（`_GkmSuite/ffmpeg/`）、音频解码器 `vgmstream-cli.exe`（`_GkmSuite/vgmstream/`）及 Live 录制指引（`_GkmSuite/skills/recorder-skill/`）。

**补充说明：**
- **备选代理 DLL**：若 `winmm.dll` 与其他工具冲突或无法加载，可删除游戏根目录的 `winmm.dll`，并将 `_GkmSuite/version.dll.bak` 移动到游戏根目录重命名为 `version.dll`。
- **Ultra HDR 编码库**：`uhdr.dll` 已随包内置；若该文件缺失，选 `Ultra HDR JPEG` 时会自动回退保存为 `HDR PQ PNG`，不影响正常拍照。

### 1.2 覆盖更新（保留已有配置）
- 更新版本时，直接将新版压缩包解压到游戏根目录并选择**「覆盖并替换文件」**即可。
- 发行包仅包含程序 DLL、文档与运行时依赖，**不包含** `config.json`、`camera_config.json`、`footer_config.json`、`safe_area_config.json` 及 `hdr_photos/`、`recordings/`、`live_audio/`，不会重置已有设置或导出文件。
- **改用过 `version.dll` 的用户**：覆盖解压后请删除新解压的 `winmm.dll`，再将新的 `_GkmSuite/version.dll.bak` 移至游戏根目录重命名为 `version.dll` 覆盖旧版，避免双代理并存。

### 1.3 首次启动要点
- **渲染后端**：请保持游戏默认 **Direct3D 11** 启动（D3D12 下 HDR 拍照与 Live 录制均不可用）。
- **登录方式**：默认保持原版 DMM 启动与内购流程；如需脱离 DMM 启动器直接运行 `gakumas.exe`，详见下文 **3.1 节「平台身份伪装」**。
- **切换全屏时机**：启动游戏后需先经过标题界面进入**大厅**，再按 **`F12`** 切换无边框全屏横屏；未进大厅前会弹窗提示拦截。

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
| **`F7`** | Live 演出 | 打开 / 关闭 Live 播放控制条（进度、汗水效果、拍照比例） |
| **`Ctrl + Alt + A`** | Live 演出 | 导出当前 Live 纯净原装母带音频（`.fsb`；`-ffmpeg` 版自动后台转为 `48 kHz / 32-bit float` `.wav`） |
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
> 3D 摄影与全景 Drone 模式下同时支持 **XInput 手柄**（左摇杆平移、右摇杆视角、`LB`/`LT` 升降、十字键左右滚转、右摇杆按下 `R3` 切换穿墙）。

---

## 3. 核心功能与配置中心（`Ctrl + F12`）

按 **`Ctrl + F12`** 打开配置中心。大多数选项点击**「保存并应用」**后立即生效；仅 **「全局启用 Hook」「输出运行诊断日志」「平台身份伪装」「D3D12 ComputeShader 兼容」** 4 项修改后需重启游戏生效。

### 3.1 基础与登录
- **全局启用 Hook (`enabled`)**：总开关。关闭并重启后不再挂载任何游戏修改，仅保留 `Ctrl + F12` 面板方便随时重新开启。
- **平台身份伪装 (`platform_spoof`)**：默认 `禁用 (Windows / DMM)`，可选 `Android` 或 `iOS`。
  - 保持默认时沿用原版 DMM 启动、商店与内购流程。
  - 切换为 `Android` / `iOS` 并重启后可免 DMM 启动器直接运行 `gakumas.exe` 登录，但会关闭 DMM 商店与内购，且不同平台的有偿石相互独立；切回 `禁用 (Windows / DMM)` 并重启即可恢复原版 DMM 流程。
- **悬浮面板主题色 (`ui_accent_theme`)**：切换 LiveBar、相机飞控、底部栏面板与 Toast 通知的高亮配色（霓虹青 / 活力橙），不影响配置中心本身。
- **F12 过渡动画 (`loading_anim_enabled` / `loading_anim_duration`)**：切全屏/还原时用加载遮罩遮挡窗口大小重排闪烁，默认开启、停留 `2.0` 秒后淡出。

### 3.2 横屏与视口
- **ADV 剧情横屏铺满 (`adv_expand`) & 2D 背景拉伸 (`adv_2d_expand`)**：控制竖屏 ADV 剧情是否自动铺满宽屏，剧情中可随时按 `F9` 切换；游戏自带的原生横屏剧情或视频始终以横屏显示，不受影响。
- **Live 画幅扩展模式 (`live_expand_mode`) & 焦距补偿强度 (`live_focal_strength`)**：可在原生信箱（`Native`）、铺满视口（`Fill`）、锁定 `16:9` 或 `21:9` 间切换（Live 中按 `F9` 循环）。去除黑边后可通过 `live_focal_strength`（范围 `0.5 ~ 5.0`，默认 `1.0`）微调物理相机焦距，防止宽屏下人物过近或边缘畸变。

### 3.3 渲染画质与帧率

> [!TIP]
> **游戏内画质建议**：在游戏设置中自定义画质时，建议将**「其他画质（其他效果 / 系统）」设为「最高」**。该项在「高」及以下档位会默认启用 `FSR` 后处理链（即便配合插件超采仍会额外跑一次 1:1 全屏重采样与锐化 Pass，且默认阴影分辨率更低）；设为「最高」后会切回开销更低、无额外锐化且阴影更清晰的原生管线，更适合搭配超采与 HDR 抓拍。

- **全局 / ADV 超采样 (`render_supersample_ratio`) & Live 超采样 (`live_supersample_ratio`)**：表示**渲染像素面积倍率**（实际宽高按平方根缩放，如 `4.0` 为 2× 边长，`1.75` 接近原版默认比例）。建议结合游玩或 Live 时的 GPU 占用与帧率自由调整。
- **目标帧率上限 (`target_fps`) & 垂直同步 (`vsync_mode`)**：解锁 60 FPS 以上高帧率需同时设置 `target_fps`（如 `120` 或 `无上限`）并调整 `vsync_mode`（`关闭` 或高刷屏配合 `每次垂直消隐`），否则帧率仍会被垂直同步锁定。
- **进阶画质覆盖**：
  - **SSR 精度 (`ssr_quality_override`)**：`极高 (256 步)` 可减少舞台长距离反射断裂与噪点。
  - **阴影分辨率 (`shadow_resolution_override`)**：支持 `2048 px`、`4096 px`（包内隐藏 Ultimate 档位）与 `8192 px`。
  - **舞台观众 (`crowd_quality_override`) & 模型细节距离 (`lod_bias_override`)**：突破预设限制，保留更多 3D 观众或推远低模切换距离。

### 3.4 Live 演出、全景与交互面板
- **Live 汗水效果 (`live_sweat_remove`)**：支持「自然流汗」「仅移除面部湿润高光」「完全移除汗水效果」，可在 `Ctrl + F12` 或 `F7` 播放条实时切换。
- **Live 原装音频导出 (`Ctrl + Alt + A`)**：在 Live 曲目加载完成后按下，会将母带音频导出为 `.fsb` 到 `_GkmSuite/live_audio/`；使用 `-ffmpeg` 完整版（存在 `_GkmSuite/vgmstream/vgmstream-cli.exe`）时，插件会自动在后台将其解码为同目录下的同名 **`48 kHz / 2ch / 32-bit float` `.wav`**。
- **普通 Live 合成全景 (`live_panorama_enabled`)**：
  - 开启后**重进 Live** 生效，为普通 Live 合成官方 Focus / Crane / Stage / Drone 机位（已隔离本地保存，不会覆盖官方全景 Live 书签）。
  - **`Tab` 切换目标偶像**与 **`Ctrl + F` Focus 跟随朝向**仅在「合成全景」中有效，官方自带全景 Live 不触发这两项操作；**`F8` Drone 6-DOF 自由飞控**则对官方与合成全景均有效。
- **相机飞控面板 (`F8`)**：在 3D 摄影与全景 Drone 间**共享** `camera_config.json` 中保存的四轴速度倍率；面板内的总速度、冲刺倍率、穿墙与倾角仅作用于当前会话，不写入配置。
- **OutGame 底部栏微调 (`F6`)**：仅在横屏状态下生效，拖动滑块可实时预览，需点击面板内**保存**按钮才会写入 `footer_config.json`。

### 3.5 HDR 原片抓拍
- **触发方式**：
  - **`F11` 手动抓拍**：在任意 3D 场景随时抓拍 HDR 原片到 `_GkmSuite/hdr_photos/`，**独立工作、不受快门同步开关限制**。
  - **快门同步（`hdr_photo_on_shutter`，默认关闭）**：若希望在 Live 拍照或 3D 摄影按快门时自动同步保存一份 HDR 原片，可在配置中心开启「快门同步导出 HDR 原片」。
- **成像特性**：导出的是**游戏后处理调色（Tonemap）之前的线性 HDR 原片，且不含游戏 UI 与水印**，直接看图时的亮度、色调与游戏内普通截图并不相同。
- **输出格式 (`hdr_photo_format`)**：
  - **`仅 Ultra HDR JPEG`**（默认）：内嵌 SDR 底图与增益图（Gain Map），虽然 HDR 呈现不如 PQ PNG / Linear EXR 完美且观感略有差异，但**最适合社交媒体直发与普通非 HDR 显示器兼容**（缺失 `uhdr.dll` 时自动回退为 `HDR PQ PNG`）。
  - **`仅 HDR PQ PNG`**：标准 10-bit PQ 编码 HDR 图片，适合在开启 HDR 的显示器或播放器中查看完整动态范围。
  - **`仅 Linear EXR`**：未压缩线性半浮点原片，适合导入 Lightroom / Photoshop / DaVinci 等软件做专业后期调色。
  - **`PNG + EXR 两者`** / **`PNG + EXR + Ultra HDR`**：按需同时导出多种格式。
  - 另附实验性命令行探测与缩放工具见 `_GkmSuite/skills/hdr-photo-skill/`。

### 3.6 Live 逐帧离线录制（需 `-ffmpeg` 完整版）
`GkmSuite-<version>-ffmpeg.7z` 完整版内置了 FFmpeg 9.1、音频解码器与录制控制工具，支持无丢帧导出高分 SDR / HDR10 视频。

- **前提与机制**：
  - 仅在 **`-ffmpeg` 完整版 + Direct3D 11 + Live 演出或回放中** 可启动录制。
  - **TimeLock 定步长**：录制期间游戏按目标帧率步进，即便高分/HDR10 编码慢于实时也**不会丢帧**（只会延长耗时）；录制期间 `F7`、`F9`、`Enter`、`<` / `>` 会锁定。
  - **纯视频流 & 音频时机**：录制文件为**无音轨**纯视频（默认写到 `_GkmSuite/recordings/`）。开启整曲自动停录（`fullSong: true`）会在曲终前 `0.5s` 自动停录并退出 Live，因此需要配音轨请**务必在开录前先按 `Ctrl + Alt + A`** 导出音频到 `_GkmSuite/live_audio/`（`-ffmpeg` 版会自动生成同名 `.wav`）。
- **推荐方式（交给 AI 助手自动录制）**：
  1. 进入目标 Live，加载完成后按 **`Ctrl + Alt + A`** 导出音频。
  2. 将游戏目录下的 `_GkmSuite/skills/recorder-skill/SKILL.md` 路径提供给支持执行本地 Python 命令（**Python 3.10+**）的 AI 助手，说明目标清晰度（如 1440p / 4K）、帧率与 SDR/HDR10 需求，AI 会自动探测显卡编码器、配置参数、监控进度并用随包 `ffmpeg.exe` 完成音画混流。
- **手动命令行与进阶调优**：手动调用 `record_ipc.py`、配置 `start.json`（含 NVENC / AMF 推荐参数）以及使用随包 `ffprobe.exe` / `ffmpeg.exe` 做音画混流，请直接查阅 `_GkmSuite/skills/recorder-skill/` 下的 `SKILL.md` 及 `references/`（`GUIDE.md`、`AUDIO.md`、`ENCODER_NVENC.md`、`ENCODER_AMF.md`）。
- **B 站投稿与转码实测参考（在线文档）**：关于 4K120 / 8K30 / HDR10 在 B 站默认转码下的码率、HDR→SDR 压暗原因与投稿规格建议，可查阅 [B站 HDR / 8K / 120fps 转码实测报告](https://github.com/yumiaomaio/GkmSuite/blob/main/doc/BILIBILI_HDR_GUIDE.md)（仅放于仓库在线查阅，不随压缩包打包）。

### 3.7 实验性选项与调试工具
- **贴图流送显存预算 (`texture_memory_budget_mb`)**：解除原版 1024 MB 贴图流送预算上限；实际画面/流畅度改善通常不明显，按需调整即可。
- **禁用自动动态分辨率轮询 (`disable_auto_dynamic_res`) & 提升后台加载优先级 (`boost_loading_priority`)**：桌面端可按需开启，减少帧耗时采样与后台加载降级。
- **D3D12 ComputeShader 兼容 (`d3d12_compute_compat`)**：**实验性功能**，仅配合 `-force-d3d12` 启动参数缓解 D3D12 观众黑屏；遇到版本不兼容会在当次运行中静默关闭，且 D3D12 下 HDR 拍照与录制均不可用，日常建议保持关闭。
- **网页抓包调试 (`html_copy` / `html_dump_url` / `html_dump_content`)**：仅在需要提取游戏内 WebView 活动页面 URL 或 HTML 源码时开启。

---

## 4. `_GkmSuite/` 数据目录说明

| 文件 / 目录 | 说明 |
|---|---|
| `guide.html` / `USER_GUIDE.md` | 随包附带的交互式 3D 使用指南（浏览器打开）与本文档副本 |
| `version.dll.bak` | 备选代理 DLL（若 `winmm.dll` 冲突，可移至游戏根目录改名为 `version.dll`） |
| `libultrahdr/uhdr.dll` | `Ultra HDR JPEG` 编码运行时库 |
| `skills/` | 随包附带的 AI 指引与脚本（`hdr-photo-skill/` 全版本附带；`recorder-skill/` 仅 `-ffmpeg` 版附带） |
| `ffmpeg/` | `-ffmpeg` 完整版自带的 FFmpeg 9.1 运行时 DLL 与 `ffmpeg.exe` / `ffprobe.exe` |
| `vgmstream/` | `-ffmpeg` 完整版自带的 `vgmstream-cli.exe` 及解码依赖库（自动将 `.fsb` 转为 `.wav`） |
| `config.json` | 主配置文件（含未在 UI 展示的 `check_update_on_startup`，默认 `true`，可手动改为 `false` 关闭启动检查更新） |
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
   - `Linear EXR` 与 `HDR PQ PNG` 在不支持 HDR 色彩管理的看图软件中会显得发灰或偏暗；`Ultra HDR JPEG` 虽兼容普通设备，色彩与前两者也有差异。建议开启系统 HDR 并使用支持对应格式的看图或后期软件打开。
5. **游戏大版本更新后部分功能失效、画面异常或报错？**
   - 若多次重启仍无法恢复，通常是因为游戏更新导致底层接口变化，请等待插件更新适配；期间可按 `Ctrl + F12` 关闭「全局启用 Hook (`enabled`)」并重启，或将游戏根目录下的 `winmm.dll`（或 `version.dll`）移出根目录暂存以恢复原版运行。
6. **开启「普通 Live 合成全景」后，进入部分曲目一直卡在 `Now Loading`、不出现 `Tap to start`？**
   - 这是合成全景在**未缓存曲目**上的已知竞态问题：普通 Live 预下载清单不包含全景注视资源（`lok_*`），首次加载若时序命中全景注视分支会因缺少对应资源包而中断加载（不会闪退）。
   - **解决办法**：先在 `Ctrl + F12` 关闭「普通 Live 合成全景（`live_panorama_enabled`）」并保存，正常进入一次该曲目（或先进入一次 3D 摄影 / 官方全景 Live 缓存公共资源），之后再重新开启即可。
7. **与其他第三方插件（如 `localify`）共存需要注意什么？**
   - **不对任何其他第三方插件 / Mod 的兼容性做保证**。同时挂载多个代理 DLL 或存在同类 Hook（分辨率、窗口、帧率、画质、相机、平台伪装等）时均可能冲突；若遇 `winmm.dll` 占用冲突，可参考 **1.1 节**改用 `version.dll` 代理。
   - **与 `localify` 共存参考**（基于 `3.5.0`，编辑 `gakumas-local/localizationConfig.json`）：
     - 以下与本插件重叠的功能务必保持关闭（默认值或显式设为 `false` / `0`）：`dmmUnlockSize = false`、`gameOrientation = 0`、`enableFreeCamera = false`、`enableGyroEmu = false`、`useCustomeGraphicSettings = false`、`targetFrameRate = 0`。
     - **平台伪装二选一**：通过 DMM 启动并使用 `localify` 的 iOS 登录与充值拦截时，将 `GkmSuite` 的 `platform_spoof` 设为禁用，仅开 `localify` 的 `loginAsIOS = true`；若需无 DMM 启动器直登或 `Android` 伪装，则仅用 `GkmSuite` 的 `platform_spoof`，保持 `loginAsIOS = false`。
     - **已知残留风险**：即便按上述设置，`localify` 仍会无条件挂载部分底层 Hook 并接管窗口样式与消息（如失焦、关闭行为），因此仍可能出现偶发启动竞态或窗口失焦/退出异常。
8. **如何临时停用、暂存移除或彻底卸载？**
   - **保留加载但停用 Hook**：按 `Ctrl + F12` 关闭「全局启用 Hook」并重启游戏（后续仍可按 `Ctrl + F12` 重新打开）。
   - **临时移除插件（完全不注入）**：将游戏根目录下的 `winmm.dll`（或 `version.dll`）移出根目录（例如暂存进 `_GkmSuite/`），游戏即完全按原版运行；需要恢复时移回根目录即可。
   - **彻底卸载**：删除游戏目录下的 `winmm.dll`（或 `version.dll`）以及整个 `_GkmSuite/` 文件夹。
