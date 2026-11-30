# Yaesu FTX-1 固件研究

本项目记录 Yaesu FTX-1 的固件逆向、补丁源码和离线验证。当前全插件版面向 **日版 DISPLAY V01-10 与 MAIN V01-13 原厂底包**，从 SD 卡按需加载 FT8 收发、CW 译码和 SSTV 接收，保留基于 SQ9PD 改版的 SWR SCAN 和分页软键。此前的仅接收版已停止兼容。

FXP v2.0 插件平台面向同一原厂底包。刷入配套的 DISPLAY 与 MAIN 镜像后，功能以 SD 卡上的 `.FXP` 插件按需加载，现有 CW Skimmer、FT8/FT4/JS8、SSTV、SWR 扫描、HF APRS 插件和 SPECTRUM 参考插件。源码在 [fxp](fxp/)，目录结构、构建与验证见 [FXP v2.0 指南](docs/fxp/README.md)。

从 [全插件版构建与使用](docs/full-plugins.md) 开始。指南包含固定依赖、PowerShell 构建命令、配对文件和回放验证。

| 内容 | 入口 |
| --- | --- |
| 全插件版源码、打包工具与回归测试 | [patch/full_plugins](patch/full_plugins/) |
| FXP v2.0 插件平台：目录结构、构建与回归 | [FXP v2.0 指南](docs/fxp/README.md)、[fxp](fxp/) |
| FXP 设计文档：V1.0 规范、V1.1 架构、V2.0 Exokernel | [docs/fxp](docs/fxp/) |
| 旧联合版构建和 FT8、SWR SCAN 完整操作说明 | [复现指南](docs/reproduce.md)、[操作说明](docs/operation.md) |
| DISPLAY、MAIN 与 IFDSP 逆向 | [分析指南](docs/analysis.md) |
| 软键与 SWR 协议、绘制、状态机 | [SQ9PD 改版分析](docs/sq9pd-swr-custom-button-analysis.md) |
| Robot 36 SSTV 预研 | [SSTV 交接](docs/sstv/交接文档.md) |
| 依赖来源和许可 | [第三方说明](third_party/README.md) |

两份镜像和三个插件从原厂输入与公开源码在本地生成，构建哈希与开发工作区一致。全插件版的实机刷写与射频测量仍待验证。

本仓库原创代码和文档采用 [GPLv3](LICENSE)。Yaesu 固件、第三方固件差分、工具链和 Ghidra 工程由复现者在本地准备或生成。
