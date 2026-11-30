# DISPLAY V01-10 基线表

`protected.json` 列出日版 DISPLAY V01-10 原厂镜像中不得被补丁改动的区间，每项含起止地址、说明和安全等级。`fxp/build_fxp_display.py` 在生成固件后用它核对受保护区间，`fxp/tests/test_fxp_vm.py` 的静态检查也读取它。

区间由固件逆向分析得出，对应解包后 SHA-256 为 `ba4a2fb2b1e7b00f3dd7353efd1548629caa339b77eab0900bed92204d57ceeb` 的 DISPLAY 镜像，见[原厂输入表](../../../docs/reproduce.md#2-准备原厂输入)。
