# FXP v2.0 SSTV 安装与回退

1. 用 `python fxp/build_fxp_release.py` 构建。发布目录的 `SHA256SUMS.txt` 包含 SSTV 插件校验值。
2. 已运行 FXP v2.0 的设备可将 `SSTV.FXP` 复制至 SD 卡的 `FTX-1/PLUGINS/`。从 `FUNC → PLUGINS → SSTV Multimode` 打开。
3. 需要回退时，从 SD 卡移走 `SSTV.FXP`，重新打开启动器。收图和设置保存在 `FTX-1/PLUGINS/DATA/sstv/`。
