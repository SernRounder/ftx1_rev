# FXP v2.0 FT8 / FT4 / JS8

将包中的 `FTX-1` 目录合并到已运行 FXP v2.0 的 SD 卡根目录。主界面通过 **FUNC → PLUGINS → FT8 / FT4 / JS8** 启动，点击顶部按钮切换模式。进入 **BAND/SYNC** 选择当前模式的频率预设。切换模式时保留当前 VFO，重新打开插件先进入 FT8。

## 收发

- **FT4** 使用 7.5 秒时隙。A 对应每分钟 00、15、30、45 秒，B 对应 07.5、22.5、37.5、52.5 秒。**TX MSG** 可选择 CQ、通联模板和自由文本，**TX NEXT** 排入所选时隙。
- **JS8** 使用 JS8Call Normal 15 秒时隙。打开 **TX MSG → EDIT TEXT**，输入至多 32 个键盘字符，再按 **TX NEXT**。长度超过一帧时，后续帧在连续时隙发送。接收列表按帧显示，点击一行可查看该帧完整文本。
- **HALT TX** 取消排队或停止本次发射。更换模式或频段前须结束当前发射。
- JS8 压缩文本通过 `FTX-1/PLUGINS/DATA/ft8/JSC/` 中的字典译码。界面支持手动文本收发，接收时显示常见 CQ、心跳及定向帧。JS8Call 的其他速率、自动应答、收件箱、转发和接收端多帧拼接未实现。字典中的非 ASCII 字符显示为 `?`。

## 构建和验证

从仓库根目录运行 `python -B fxp/plugins/ft8/build_ft8_v2.py --sd-root <输出目录>`。构建从固定的 JS8Call v3.0.3 源码版本获取字典表。已有该版本的源代码时，用 `--js8-source <源码目录>` 离线构建。

运行 `python -B fxp/tests/test_ft4_js8_fxp.py` 验证模拟器收发。可用 `--js8-source`、`--wsjtx` 和 `--js8call` 加入官方录音与两个参考解码器的互通验证。

协议和字典来源见 [FT4 与 FT8 协议](https://wsjt.sourceforge.io/FT4_FT8_QEX.pdf) 和 [JS8Call v3.0.3](https://github.com/JS8Call-improved/JS8Call-improved/tree/v3.0.3)。字典目录附上游许可证和源代码位置。
