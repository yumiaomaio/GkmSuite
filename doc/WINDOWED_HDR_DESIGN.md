# 游戏窗口原生 HDR 实时显示技术路线分析

> [!WARNING]
> **当前状态：`已放弃 / 暂不实施（Archived · Won't Implement）`**
> 经综合评估，窗口实时 HDR 方案的工程投入产出比不高：游戏部分 Live 演出光污染较重，原作灯光与镜头设计并未考虑桌面端 HDR 实时直出，直接开启后高光容易刺眼失衡、整体观感反而下降。本文仅作为技术路线分析归档留存；需要 HDR 体验时建议使用插件现有的 **HDR 原片抓拍（`F11`）** 或 **HDR10 离线录制**（可通过编码前滚降可控地收束峰值）。

> **技术结论摘要**：`GkmSuite` 的 HDR 拍照与 HDR10 离线录制链路已经验证——游戏内部的 3D 后处理主链本身运行在线性浮点 HDR 空间，只是在“写入显示目标纹理 → UI 合成 → DXGI 交换链输出”的后半程被游戏管线截断为 8-bit SDR。
> 若要让游戏窗口直接实时输出 HDR 画面，由于游戏打包时已剥离原生 URP 的 HDR 输出着色器变体，强推 Unity 原生 HDR 输出难以跑通，更可行的路线是 **Hook DXGI SwapChain + 代理离屏合成**。

---

## 一、现状边界：管线在哪一层被截断

以 Live 演出渲染主链为例，当前各阶段的数据格式与卡点如下：

```text
3D 场景渲染 → TAA / 景深 / Bloom / 扩散 / 3D LUT / UberPost 后处理
   │  [✅ 已是线性浮点 HDR：R11G11B10_FLOAT，实测高亮峰值可达数倍至数十倍纸白]
   ├─▶ (现有 HDR 录制/抓拍旁路：通过 render/uber_hdr.cpp 重放 UberPost 到 ARGBHalf
   │    再经 convert.hlsl 或 libultrahdr 编码为 10-bit PQ 视频 / HDR 照片)
   │
   ▼ (游戏窗口默认显示路径)
1. 3D 后处理末级写入中间显示 RT          ❌ 卡点 1：硬编码为 8-bit sRGB，超过 [0, 1] 的能量被直接拍平
2. 3D 画面控件与 2D HUD / 歌词 / 弹窗合成 ❌ 卡点 2：UI 与 Canvas 按 SDR 混合基准与 sRGB 曲线运行
3. 末级后处理 HDR 输出 Shader 变体        ❌ 卡点 3：游戏资源包中 ST.2084 PQ 输出变体数为 0
4. DXGI 交换链（SwapChain）              ❌ 卡点 4：采用 8-bit SDR 格式与 BT.709 sRGB 色彩空间
5. 实时峰值适配与亮度控制                ❌ 卡点 5：缺少显示器 HDR 能力探测与动态 Tone Mapping
```

---

## 二、打通窗口实时 HDR 需要解决的 5 个核心环节

### 1. 解除 3D 后处理输出目标纹理的 8-bit 截断
- **现状问题**：Live / ADV / OutGame 中绝大多数 3D 画面会先由自定义后处理管线写入一张共享中间渲染目标，再作为贴图控件交给 UGUI 界面绘制。由于该中间目标在创建时固定使用 8-bit sRGB 格式，任何超过 `1.0` 的线性高光能量在离开 3D 渲染管线的瞬间就会被截断。
- **解决思路**：
  - 若沿用游戏自身的显示路径，需将中间渲染目标升格为线性半浮点格式（如 `R16G16B16A16_SFloat`），并避免回写时额外叠加一次 sRGB 编码；
  - 若走“旁路后合成”路线，则可直接复用 [`render/uber_hdr.cpp`](../GkmCore/src/render/uber_hdr.cpp) 与 [`features/live_record/hdr_target.cpp`](../GkmCore/src/features/live_record/hdr_target.cpp) 获取的双缓冲 `ARGBHalf` 线性浮点纹理，直接绕开末级 8-bit 截断。

### 2. 3D HDR 与 2D SDR UI（HUD / 歌词 / 弹窗 / 转场）的正确合成
- **结构特点**：不同于常规 Unity URP 在关闭 HDR 时直接向后缓冲画 UI、开启 HDR 时切离屏 UI 通道，本作将 3D 主画面本身也嵌在 UGUI 控件层级中，上方叠有歌词、按钮、黑色转场幕、结算弹窗及透明度淡入淡出。
- **需要解决的问题**：
  1. **保留遮挡与透明度层级**：不能破坏 UI 遮罩、半透明渐变与转场幕布的叠加顺序。
  2. **Paper White 亮度对齐**：2D UI（SDR sRGB `[0, 1]`）不能直接当作最大亮度或未定标线性 `1.0` 输出到 HDR 屏幕，需固定在参考纸白亮度（例如 BT.2408 的 `203 nits` 或用户可调的 UI 亮度系数）执行 sRGB → Linear 转换后再与 3D HDR 混合，否则白底界面会过于刺眼，彩色图标在宽色域下也会出现过饱和。
  3. **混合过程不截断**：确保合成阶段的材质与目标纹理不会执行隐式 `[0, 1]` 饱和截断或线性/sRGB 重复转换。

### 3. 绕开游戏打包时剥离的原生 HDR 输出 Shader 变体
- **现实约束**：游戏资源包内的末级后处理着色器中已经剥离了 ST.2084 PQ 编码变体。这意味着即便在运行时强行打开 Unity 的 HDR 输出标志，原生管线也找不到对应的 PQ 输出变体，最终只会输出未编码的线性颜色、偏色甚至黑屏。
- **解决思路**：色彩空间转换、纸白定标与高亮滚降应由 **Hook 层自编 HLSL 着色器**完成，可直接复用 [`convert.hlsl`](../GkmCore/packages/recorder/engine/gpu/shaders/convert.hlsl) 中已验证的矩阵变换、ST.2084 PQ 公式与基于 `paperWhiteNits` / `maxNits` 的 BT.2390 EETF 软滚降逻辑。

### 4. 接管 DXGI SwapChain 格式、色彩空间与 Flip Model
- **当前基线**：[`features/live_record/game_device.cpp`](../GkmCore/src/features/live_record/game_device.cpp) 目前仅在 `D3D11CreateDevice` / `D3D11CreateDeviceAndSwapChain` 阶段捕获游戏主设备所属的显卡 Adapter LUID，尚未改写交换链格式与 `Present` 流程。
- **需要打通的能力**：
  1. **强制开启 Flip Model**：Windows D3D11 下仅允许 `DXGI_SWAP_EFFECT_FLIP_DISCARD` 或 `FLIP_SEQUENTIAL` 交换链切换 HDR 色彩空间；
  2. **选择交换链显示格式**（二选一）：
     - **scRGB（推荐用于窗口与无边框实时显示）**：`DXGI_FORMAT_R16G16B16A16_FLOAT` 配合 `DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709`。保持线性 Rec.709 空间（`1.0 = 80 nits`，`203 nits` 对应 `2.5375`），无需做 Rec.2020 与 PQ 编码，与线性 FP16 纹理无缝衔接，且在 Windows 10/11 桌面窗口与无边框全屏下兼容性极佳；
     - **HDR10**：`DXGI_FORMAT_R10G10B10A2_UNORM` 配合 `DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020` 与 `IDXGISwapChain4::SetHDRMetaData`。带宽略低且支持下发静态元数据，但要求完整走通 Rec.2020 与 PQ 编码。
  3. **生命周期与多窗口隔离**：拦截 `IDXGISwapChain::ResizeBuffers`（配合 `F12` 全屏与窗口大小切换）以维持 HDR 格式与色彩空间；同时避免干扰 [`src/view/`](../GkmCore/src/view) 下独立 DirectComposition 覆盖层窗口的 DWM 合成。

### 5. 显示器峰值探测、动态 Tone Mapping 与渲染线程安全
- **显示器能力适配**：
  - 通过 `IDXGIOutput6::GetDesc1()` 查询游戏窗口所在显示器的当前色彩空间（确认 Windows 系统 HDR 已开启）、最小/最大亮度与全屏持续峰值；
  - 游戏内线性 HDR 峰值实测远高于常见桌面显示器上限（400–1000 nits），若不把 BT.2390 EETF 滚降目标峰值的参数对接显示器的实际 `MaxLuminance`，高光区域会在显示器端被硬裁切为死白。
- **线程与状态安全**：
  - Unity 桌面端以多线程渲染模式运行，游戏内部的 `ID3D11DeviceContext` 由渲染线程驱动；
  - 与离线录制时的主线程读回不同，**`IDXGISwapChain::Present` 本身在渲染线程执行**，在 `Present` Hook 内完成 GPU 纹理合成可避免跨线程等待与 Staging 回读开销，但仍需完整保存并恢复 D3D11 管线状态（SRV / RTV / 视口 / 混合状态等），避免污染 Unity 后续帧的渲染上下文。

---

## 三、两条落地方案对比

### 方案 A：强推 Unity 原生 HDR 输出
- **核心做法**：运行时强行启用 Unity HDR 输出开关，将 3D 中间目标纹理改为半浮点格式，并逐一适配 Canvas 与 UI 材质。
- **主要阻塞**：游戏已剥离末级后处理 PQ 变体，原生输出链无法跑通；且需要全局接管所有相机与 UI 材质，侵入性高、版本更新脆弱。

### 方案 B：Hook DXGI SwapChain 代理合成（推荐）
- **核心做法**：让 Unity 照常渲染到一张**代理 8-bit 离屏纹理**（仅承接 2D UI 与纯 2D 界面）；真实 DXGI SwapChain 切换为 `R16G16B16A16_FLOAT`（scRGB），在 `Present` 前由 Hook 着色器将 [`hdr_target.cpp`](../GkmCore/src/features/live_record/hdr_target.cpp) 获取的线性 FP16 3D 画面与代理纹理中的 2D UI 合成并输出。
- **优势**：
  - **完全绕过原生 Shader 变体缺失问题**：由自编 HLSL 承担 scRGB 纸白定标与高光软滚降；
  - **OutGame 与非 3D 场景零侵入兼容**：当 3D HDR 捕获未激活时，直接将代理纹理按 `sRGB → Linear × (paperWhite / 80)` 透传到 scRGB 交换链即可正常显示。
- **核心难点**：
  - **2D UI 与 3D 画面分离的 Alpha 通道**：在启用 3D HDR 的场景下，需保证 3D 承载控件在绘制前代理纹理背景保持全透明（`Alpha = 0`），且 3D 占位绘制不向代理纹理写入不透明 Alpha，使代理纹理的 Alpha 准确区分“上层 2D HUD / 歌词 / 弹窗”与“透明 3D 区域”，从而在合成着色器中无损叠加到 FP16 3D 图层之上。

---

## 四、最小可验证闭环（归档参考）

若未来重新评估并重启该方向，建议按成本从低到高分 3 步验证：

1. **第一步：打通 scRGB 交换链基础通路**
   在 DXGI 创建、`ResizeBuffers` 与 `Present` 阶段建立代理离屏纹理与 `R16G16B16A16_FLOAT` (scRGB) 真实交换链，先验证现有 SDR 画面能够以 `sRGB → Linear × (paperWhite / 80)` 正确呈现在 Windows HDR 桌面上，且全屏/窗口切换稳定不偏色。
2. **第二步：3D HDR 直出验证**
   在 Live 场景中直接将 `ARGBHalf` 3D 纹理经动态峰值软滚降（对齐 `IDXGIOutput6` 峰值）输出到 scRGB 交换链，实机评估纯 GPU 合成下的真 HDR 观感与帧率开销。
3. **第三步：打通 2D UI 透明混合与场景平滑回退**
   处理代理纹理清屏与 3D UI 控件绘制阶段的 Alpha 隔离，将歌词、按钮、弹窗与转场遮罩按 Alpha 混合到 FP16 3D 图层之上，并支持在非 3D 场景平滑回退至普通透传模式。
