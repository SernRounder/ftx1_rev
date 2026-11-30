# 第三方依赖

| 依赖 | 固定版本及用途 |
| --- | --- |
| [kgoba/ft8_lib](https://github.com/kgoba/ft8_lib/tree/9fec6ca39886edbf96f4f5e71edc76da5074e871) | 基线 9fec6ca。全插件版用[全插件移植差分](ft8_lib-mode-plugins.patch)，集成联合版与 FXP v2.0 的 FT8 插件用[联合版移植差分](ft8_lib-ftx1.patch)。用于接收、发射和 FFT，保留 [MIT 许可](ft8_lib-LICENSE.txt) 及上游源码中的第三方声明。 |
| [JS8Call-improved/JS8Call-improved](https://github.com/JS8Call-improved/JS8Call-improved/tree/4c592bd9a034f18178a3e7179db92acb14939668) | 固定提交 4c592bd，上游采用 GPLv3。FXP v2.0 构建时读取 `JS8_JSC/JSC_map.cpp` 和 LICENSE，生成 JS8 Normal 接收字典，并把上游许可与来源说明随字典写入 SD 卡的 `FTX-1/PLUGINS/DATA/ft8/JSC/`。 |
| [Nikolay-Kha/ft710-internals](https://github.com/Nikolay-Kha/ft710-internals/tree/c7b12bdb621109cbca6d4c2aa4334332421f74bf) | SFL 编解码脚本采用 Unlicense。历史工作区的后一提交只改了 .gitignore，公开基线的脚本内容相同。 |
| [sq9pd/Yaesu-FTX-1-mod](https://github.com/sq9pd/Yaesu-FTX-1-mod/tree/ee71225da9db6200a8098547f4f00b6caf438371) | MAIN V40 + DISPLAY V35 提供 SWR SCAN 与 BUTTON SETUP。准备脚本通过固定提交和原厂文件在本地生成集成数据。归属及使用条款见上游。 |
| [WSJT-X 样本](https://sourceforge.net/projects/wsjt/files/samples/FT8/) | 210703_133430.wav 用于 FT8 PCM 回放，下载来源与哈希见 [复现指南](../docs/reproduce.md)。 |
| [Yaesu FTX-1 官方页面](https://connect.yaesu.com/indivisual/items/ftx-1series/) | 2026-08-28 日版固件和设备文档。固件镜像由 Yaesu 提供。 |

编译器与分析工具的版本见 [复现指南](../docs/reproduce.md) 和 [分析指南](../docs/analysis.md)。
