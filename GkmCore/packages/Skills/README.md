# Skills 说明

本目录下的内容仅作为**供 AI 辅助操作本工具时参考的本地说明与配套脚本**：

- **不要转移到 Agent / Harness 工具的全局目录中**：请随项目或发行包（`_GkmSuite/skills/`）原地按需读取，无需安装或注册到各 AI 工具的全局 Skills 目录，避免污染通用上下文或与项目版本脱节。
- **未刻意遵循标准 Skill 格式**：本目录内容以贴合 GkmSuite 实际录制、拍照与调试工作流为优先，没有刻意套用外部标准 Skill 规范。

## 目录概览

- `recorder-skill/`：Live 逐帧录制 IPC 控制、编码参数参考、音频导出混流与 HDR10 转 SDR 指引。
- `hdr-photo-skill/`：HDR 原片抓拍与 `libultrahdr`（`uhdr.dll`）实验性探测/缩放参考工具。
- `USER_GUIDE.md`：面向最终用户的全局功能与快捷键说明副本（供 AI 理解功能全貌参考）。
