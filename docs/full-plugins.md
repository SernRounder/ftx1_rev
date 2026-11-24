# FTX-1 全插件版

适用于 **日版 DISPLAY V01-10 和 MAIN V01-13**。DISPLAY 按需从 SD 卡加载 FT8、CW 或 SSTV。配对的 MAIN 提供模式选择、FT8 收发状态和键控租约。FT8 支持接收和发射，当前 DISPLAY 加载 ABI 3 的 FT8 文件。此前的仅接收版已停止兼容。

## 本地构建

使用 Windows x64、PowerShell 7、Python 3.11、Zig 0.14.1 和 GNU RX GCC 13.2.0。按[工具链说明](reproduce.md#1-克隆和准备环境)下载并解压两个编译器。CW/SSTV 宿主回放还需要 PATH 上的原生 `gcc`。

```powershell
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
py -3.11 -m venv .venv
$py = (Resolve-Path '.venv/Scripts/python.exe').Path
& $py -m pip install -r requirements.txt

New-Item -ItemType Directory -Force work/tools,downloads | Out-Null
git clone https://github.com/kgoba/ft8_lib.git work/ft8_lib
git -C work/ft8_lib checkout --detach 9fec6ca39886edbf96f4f5e71edc76da5074e871
git clone https://github.com/Nikolay-Kha/ft710-internals.git work/tools/ft710-internals
git -C work/tools/ft710-internals checkout --detach c7b12bdb621109cbca6d4c2aa4334332421f74bf
git clone https://github.com/sq9pd/Yaesu-FTX-1-mod.git work/tools/Yaesu-FTX-1-mod
git -C work/tools/Yaesu-FTX-1-mod checkout --detach ee71225da9db6200a8098547f4f00b6caf438371
```

首次构建时执行上述克隆命令。构建脚本从固定提交导出 FT8 依赖并在构建目录应用[全插件移植差分](../third_party/ft8_lib-mode-plugins.patch)，保留现有 FT8 工作树。

将 [Yaesu 2026-08-28 日版固件 ZIP](https://connect.yaesu.com/indivisual/wp-content/uploads/2026/08/FTX-1_JPN_Firmware_Update_20260828.zip) 放入 `downloads/`。已有原厂 SFL 的情况下，将它们放在 `work/fw/` 并省略 `--zip`。输入 SHA-256 见[原厂输入表](reproduce.md#2-准备原厂输入)。

```powershell
$zig = (Resolve-Path 'work/tools/zig-x86_64-windows-0.14.1/zig.exe').Path
$rx = 'C:\path\to\gcc-13.2.0-rx-elf\bin'
& $py -B scripts/prepare_inputs.py --zip downloads/FTX-1_JPN_Firmware_Update_20260828.zip
& $py -B patch/full_plugins/build.py --zig $zig --rx-bin $rx
& $py -B patch/full_plugins/verify.py
```

生成的 `patch/build/full-plugins/FTX-1/` 包含以下五个文件，同一次构建的 ELF 保留在外层构建目录。可用[指纹清单](../patch/full_plugins/reference.json)比较五个文件和七个可加载段。

| 文件 | 内容 |
| --- | --- |
| `FTX-1_DISPLAY_V0110.SFL` | DISPLAY 宿主、SD 模块加载、音频、界面和任务管理 |
| `FTX-1_MAIN_V0113.SFL` | 配对的 MAIN 按键和 FT8 收发控制 |
| `FT8.BIN` | ABI 3，FT8 收发、通联界面、时隙对齐 |
| `CW.BIN` | ABI 1，CW 搜频、摩尔斯译码和消息面板 |
| `SSTV.BIN` | ABI 1，Robot 36 和 Martin M2 接收 |

## 使用配对文件

从旧版迁移时，用同一次构建生成的 DISPLAY 与 MAIN，通过原厂 microSD 更新入口安装。三个 `.BIN` 文件放在卡的 `FTX-1/` 目录中。重启后在 `DISPLAY SETTING → BUTTON SETUP` 给 `FT8`、`CW_DEC`、`SSTV` 分配软键。仍可分配 `SWR SCAN`。已经使用当前配对镜像的电台，可单独更新明确适配该 DISPLAY 宿主的插件。CW 和 SSTV 的 ABI 与面板布局都要匹配宿主。

- **FT8**。接收窗按机内 RTC 的 15 秒边界定位。解码底栏的 `ALIGN` 用全通带相邻 PCM 帧的功率突升或突降粗对齐，再用下一帧确认变化。按槽内 0.500 秒或 13.140 秒换算为距离 RTC 最近的有符号偏移，写入当前 `TIME OFFSET`，并在按钮显示该值。再按一次可取消，等待上限是 30 秒。发射前在 SETUP 确认当前偏移。报文和通联操作沿用[联合版 FT8 说明](operation.md#2-ft8)。
- **CW**。自动搜索 300–1100 Hz。每条消息先在 `>` 后显示，达到 15 个字符后，上行保留历史，`>` 行接着显示新字符。上行超过 16 个字符会滚动。静默超时后写入当时的 `---HH:SS---`（RTC 的小时与秒），下一段从新的 `>` 开始。面板位于频率数字下方。
- **SSTV**。在通带内搜索同步音并补偿频偏，支持 Robot 36 与 Martin M2。Robot 36 错过 VIS 时可重新抓取行同步，显示部分图。完整帧自动存卡。面板显示帧长、PCM 峰值 `P`、断流计数 `G` 和 VIS。静音或未检测到有效同步时保持空白。底栏第一格使用与 FT8 共用的 BACK 绘制，右侧露出的五格仍可操作。

## 内存与离线验证

三个模式共用一块 32 KiB 的代码槽 `0x607B8000–0x607C0000`。DISPLAY 的内核堆停止在槽前，原厂启动栈无需借用。384 KiB 应用池保持原尺寸。打开任一插件时从该池申请 32 KiB 工作栈，FT8 会另外申请 4 KiB 看门狗栈和收发工作区。FT8 退出时归还专用资源。切到 CW 或 SSTV 可继续使用工作栈，退出所有插件且任务完全休眠后归还它。分配不足时当前模式退出初始化，释放已取得资源。

```powershell
& $py -B patch/full_plugins/test_tuning.py
& $py -B patch/full_plugins/test_pcm_arm.py
& $py -m pip install keystone-engine==0.9.2
& $py -B patch/full_plugins/test_stacks.py
```

回放使用合成 PCM 检查 CW 搜频、几个计数的微弱样本、SSTV 频偏与失去帧头的捕获、FT8 板端收发编解码，以及 SSTV 的 `-32768` 峰值和峰值 32741 的部分图。任务测试运行原厂 NORTi 调度与分配器，覆盖模式切换、SSTV 底栏、内存耗尽、重试和栈回收。实机刷写、射频发射及真实接收环境仍待验证。
