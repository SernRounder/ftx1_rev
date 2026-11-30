# FXP v2.0 插件平台

FXP（FTX-1 Extension Platform）把 DISPLAY 与 MAIN 各打一次补丁，之后功能以 SD 卡上的 `.FXP` 插件按需加载。V2.0 的容器为 `FXP2` v3，ABI 为 `0x0200`，插件只有一个线性入口 `int plugin_main(const struct fxp_v2_ctx *k)`。固件只保留与原厂地址耦合的硬件底座、空闲内存交付、双缓冲绘图和发射保护；内存划分、线程、栈和界面都由插件自己管理。适用基线是日版 DISPLAY V01-10 与 MAIN V01-13。设计原理见 [FXP_V2_0_DESIGN.md](FXP_V2_0_DESIGN.md)。

仓库内的插件有 SPECTRUM（参考插件）、CW Skimmer、FT8/FT4/JS8、SSTV、SWR 扫描和 HF APRS。本页的构建与回归全部是离线验证，在宿主仿真器和 Unicorn 整机模拟上完成。SSTV 与 SWR 的实机链路尚未验证，其余插件的实机表现以设备持有人的实测为准。

## 目录结构

| 路径 | 内容 |
| --- | --- |
| `fxp/firmware/` | DISPLAY（RZ/A1H）与 MAIN（RX651）固件：`fxp_display.c`、`fxp_main.c`、汇编钩子 `*_hooks.S`、链接脚本和 `fxp_link.h` |
| `fxp/include/` | SDK 头文件。`fxp_sdk.h` 定义 `struct fxp_v2_ctx` 以及绘图、DSP、RTOS、时间、输入、音频、电台和文件各操作表 |
| `fxp/host/`、`fxp/dsp/` | 绘图与 8×14 字库（`fxp_gfx.c`、`fxp_font.c`）和 NEON DSP（`fxp_dsp.c`）。`fxp_host_core.*` 与 `fxp/include/fxp_ui.h` 属于 V1.1，V2.0 构建不引用 |
| `fxp/sdk_rt/`、`fxp/sdk_lib/`、`fxp/ld/` | 插件可静态链接的运行时 `fxp_sdk_rt.c` 与 TLSF 分配器 `fxp_tlsf.c`，以及插件链接脚本 `fxp_plugin.ld` |
| `fxp/tools/` | `fxp_pack.py` 把 ELF 打成 `.FXP`（`pack`）并校验（`inspect`）；`preview_fxp.py` 用仿真器渲染 800×480 预览图 |
| `fxp/examples/spectrum_modem/` | 参考插件 SPECTRUM：自建后台 FFT 任务和 L5 双缓冲直绘 |
| `fxp/plugins/` | `cw_skimmer`、`ft8`、`sstv`、`swr_scan`、`aprs_hf` |
| `fxp/tests/` | 平台、MAIN、TX、整机模拟和各插件的回归脚本，以及宿主仿真器 `sim_harness.c` |
| `fxp/build_fxp_display.py`、`fxp/build_fxp_main.py`、`fxp/build_fxp_release.py` | 固件构建与发布打包 |
| `patch/` | FXP 直接引用的文件：`merge_display.py`、`build_ft8_menu.py`、`build_ft8_main.py`、`sq9pd_apply.py`、`payload/cw_skimmer.*`、`gen_cw_skimmer_tables.py`、`test_cw_skimmer_host.py` 和整机模拟器 `vm/ftx1vm/` |
| `docs/fxp/`、`docs/ai-workflow/fxp-*` | 设计文档与开发工作流记录 |
| `work/tools/`、`work/dec/`、`work/fw/`、`work/ft8_lib/` | 复现者准备的工具链、解包后的原厂镜像和 FT8 库，均被 Git 忽略 |
| `work/fxp_build/`、`outputs/fxp-v2.0/` | 默认的构建目录和发布产物，被 Git 忽略 |

## 1. 准备环境与输入

按[复现指南第 1、2 节](../reproduce.md#1-克隆和准备环境)建立 `.venv`、下载 Zig 0.14.1 和 RX GCC 13.2.0、克隆三个固定提交的依赖，并用 `scripts/prepare_inputs.py` 准备原厂输入。FXP 沿用同一套依赖，另有三点要求。

- FXP 的构建脚本通过固定路径 `work/tools/ftx1-gnurx/selected/bin` 调用 RX GCC。解压工具链后让该目录含有 `rx-elf-gcc.exe`、`rx-elf-as.exe` 和 `rx-elf-ld.exe`，并保留旁边的 `libexec`。
- `work/ft8_lib` 应用[联合版移植差分](../../third_party/ft8_lib-ftx1.patch)，即复现指南第 1 节的原始步骤。FT8 插件直接编译其中的 `ft8/` 源文件。
- 构建 FT8 插件时从固定提交下载 JS8Call 的 `JSC_map.cpp` 和 LICENSE，需要能访问 GitHub。

## 2. 构建

从仓库根目录运行。默认写入 `outputs/fxp-v2.0/`，中间文件在 `work/fxp_build/`，可用 `--out-dir` 和 `--build-dir` 改到别处。

~~~powershell
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$py = (Resolve-Path '.venv/Scripts/python.exe').Path
& $py -B fxp/build_fxp_release.py
~~~

`outputs/fxp-v2.0/` 包含以下内容。

| 文件 | 内容 |
| --- | --- |
| `FTX-1_DISPLAY_V0110.SFL`、`FTX-1_MAIN_V0113.SFL` | 配套的 DISPLAY 与 MAIN 固件（`FXP2` v3，ABI `0x0200`） |
| `sdk/libfxp_sdk_rt.a`、`sdk/libfxp_tlsf.a` | 供插件静态链接的运行时与 TLSF 分配器 |
| `sd/FTX-1/PLUGINS/SPECTRUM.FXP` | 参考插件 |
| `sd/FTX-1/PLUGINS/CW.FXP` | CW Skimmer：0–3 kHz 多通道 CW 解码与 CW 收发 |
| `sd/FTX-1/PLUGINS/FT8.FXP`、`sd/FTX-1/PLUGINS/DATA/ft8/JSC/` | FT8、FT4 与 JS8 Normal 收发，以及 JS8 接收字典 |
| `sd/FTX-1/PLUGINS/SSTV.FXP` | SSTV 八模式收发（Robot 36、Martin M1/M2、Scottie S1/S2、PD120、PD180、PD290） |
| `sd/FTX-1/PLUGINS/SWR.FXP` | SWR 101 点扫频、最低点调谐与 CSV 导出 |
| `sd/FTX-1/PLUGINS/APRS.FXP` | HF APRS 300 波特 AX.25 接收、解码和手动发射 |
| `README.md`、`SHA256SUMS.txt` | 发布说明与全部产物的 SHA-256 |

下表是 Zig 0.14.1 与 RX GCC 13.2.0 下的实测值，可与本地生成的 `SHA256SUMS.txt` 对照。

| 产物 | SHA-256 |
| --- | --- |
| FTX-1_DISPLAY_V0110.SFL | `82353e0996c5654e73a5d96eb78b29aa0e81763e5858386033518f81afc825e0` |
| FTX-1_MAIN_V0113.SFL | `366558e92f148f63f2b84c07e93e1473340b1ed6cf4e514eb5630e686fbd984a` |
| SPECTRUM.FXP | `84c45211bf06201d52deb0653b1abca756ac7b33dc87f8f36ecf09a7e12b7408` |
| CW.FXP | `f6ae3165e644086d68b9d8966663167fcddb19ec24fc2469670775aec90e0ac8` |
| FT8.FXP | `c295bd3d0374d0d541320a2f37fa6bf1b75c8bfb9607229d3f66daaa63eff649` |
| SSTV.FXP | `88094c6a4d0731605e79c30ad0af0a16993e29bcd16c5ed8f2c4fa02c21caa1b` |
| SWR.FXP | `a7f96d9f368e0317057f461b9707d1c8c8c8c056ae8d95190ad1004e9e6d1263` |
| APRS.FXP | `1000b021a1a1a3d1963377e1599191922b1ba80b9380de50fd1519d59f5ae2e3` |
| libfxp_sdk_rt.a | `95a915b32fe63e617003093d514360c9a37d7d81d5fda015e48614c05a48936d` |
| libfxp_tlsf.a | `86896af440903e00f765d4e634e2e7639b0a30a980581798bfe05b9274eb5f3d` |

## 3. 离线回归

先按第 2 节在默认路径完成一次构建，再运行测试。除特别说明外，脚本以退出码 0 表示通过。

~~~powershell
& $py -B fxp/tests/test_fxp_platform.py
& $py -B fxp/tests/test_fxp_main.py
& $py -B fxp/tests/test_fxp_tx.py
& $py -B patch/test_cw_skimmer_host.py
& $py -B fxp/tests/test_ft8_fxp.py
& $py -B fxp/tests/test_ft4_js8_fxp.py
& $py -B fxp/tests/test_sstv_fxp.py
& $py -B fxp/tests/test_aprs_fxp.py
& $py -B fxp/tests/test_fxp_vm.py
~~~

| 脚本 | 验证内容 | 额外输入 |
| --- | --- | --- |
| `fxp/tests/test_fxp_platform.py` | V2.0 SDK 静态库与 SPECTRUM.FXP 打包；宿主仿真器上的 L5 双缓冲交替、按键路由、TX 音频与干净退出 | 无 |
| `fxp/tests/test_fxp_main.py` | MAIN 固件的节区边界、17 处钩子与编辑，以及发布镜像相对原厂只改动预期范围 | 第 2 节的默认构建 |
| `fxp/tests/test_fxp_tx.py` | DISPLAY ELF 上的 TX 队列与 DMA：CW 取消、DMA 故障停止与恢复、PCM 排空、长 SSTV 租约续期 | 第 2 节的默认构建 |
| `patch/test_cw_skimmer_host.py` | CW Skimmer 2.1 核心：硬键控与盲边带判决、-9 dB 弱信号与 28 ms 掉点、500 Hz 窄带、多通道与 10 通道上限 | 无 |
| `fxp/tests/test_ft8_fxp.py` | FT8.FXP 端到端：8 kHz 任务发射、回环译码、自动时隙对齐、SD 配置保存 | `downloads/210703_133430.wav`，见[复现指南第 4 节](../reproduce.md#4-离线回归) |
| `fxp/tests/test_ft4_js8_fxp.py` | FT4 与 JS8 插件的宿主仿真收发。脚本不打印 PASS 行，以退出码判定 | 无 |
| `fxp/tests/test_sstv_fxp.py` | PD290 编解码、Robot 36 独立 PCM 回放、BMP 保存、无效 BMP、CW 保护与欠载取消、定速发射 | 无 |
| `fxp/tests/test_aprs_fxp.py` | AX.25 接收、FCS、反相音调、UI、忙退避、TX 取消与排空 | 无 |
| `fxp/tests/test_fxp_vm.py` | Unicorn 整机模拟七步：原厂 5-FB 与 SFL 静态检查、启动、插件启动器、SPECTRUM 执行、输入接管、内存隔离、干净退出；另有 SSTV 与 SWR 插件启动 | 第 2 节的默认构建；`ftx1-firmware/baselines/DISPLAY/V0110/protected.json` |

整机模拟器 `patch/vm/` 的原厂启动与调度回归同样适用：`patch/vm/test_boot.py` 和 `patch/vm/test_stock_scheduler.py`。

## 4. 已知限制

- `test_fxp_vm.py` 读取 `ftx1-firmware/baselines/DISPLAY/V0110/protected.json`，DISPLAY 构建也用它检查受保护区间。该检出不在本仓库内，路径已被 Git 忽略。文件不存在时构建跳过这项检查，整机模拟测试无法运行。
- 发布脚本在 `outputs/uv-wide-usa-mars/FTX-1_MAIN_V0113.SFL` 存在时追加构建对应的 MAIN 变体。本仓库不提供该基线，上表不含它。
- 以上均为离线结果。实机刷写与射频测量由设备持有人安排。

## 5. 使用

把 `outputs/fxp-v2.0/sd/FTX-1/` 整个目录复制到 SD 卡根目录，得到 `FTX-1/PLUGINS/*.FXP` 和 `FTX-1/PLUGINS/DATA/`。两份 SFL 按 Yaesu 原厂更新流程刷入，更新手册的链接见[复现指南第 5 节](../reproduce.md#5-逆向实验分支与实机状态)。插件从电台的 `FUNC → PLUGINS` 菜单启动，各插件的操作见发布目录里的 `README.md`。

## 设计文档

| 文档 | 内容 |
| --- | --- |
| [FXP_V2_0_DESIGN.md](FXP_V2_0_DESIGN.md) | **V2.0 架构规范与迁移指南**：相对 V1.1 的变化、空闲内存布局、NORTi 优先级约定、API 映射表和各插件的迁移路线 |
| [fxp-v2.0-cw-platform-requirements.md](fxp-v2.0-cw-platform-requirements.md) | V2.0 平台能力需求与缺陷反馈文档（CW 收发插件侧实测评估） |
| [FXP_V1_1_DESIGN.md](FXP_V1_1_DESIGN.md) | V1.1 插件平台完整架构设计稿 |
| [fxp-v1.1-platform-architecture-rfc.md](fxp-v1.1-platform-architecture-rfc.md) | V1.1 插件平台全新架构升级规划书 |
| [fxp-abi-v1.1-proposal.md](fxp-abi-v1.1-proposal.md) | ABI v1.1 规范提案与开发实现指南 |
| [fxp-v1.1-ft8-platform-requirements.md](fxp-v1.1-ft8-platform-requirements.md) | V1.1 平台能力需求与问题反馈文档（FT8 插件侧实测） |
| [fxp-v1.1-ft8-perf-proposal.md](fxp-v1.1-ft8-perf-proposal.md) | V1.1 平台架构重构与 FT8 高性能升级需求规范 |
| [fxp-platform-spec.md](fxp-platform-spec.md) | v1.0 设计规范 |
| [FXP_PLUGIN_DEV_MANUAL.md](FXP_PLUGIN_DEV_MANUAL.md) | v1.0 统一开发手册 |
| [../ai-workflow/](../ai-workflow/) | `fxp-v2-cw-plugin`、`fxp-v2-sstv-plugin` 和 `fxp-ft4-js8` 的开发工作流记录 |

V1.0 与 V1.1 的文档描述的是已被 V2.0 取代的接口，仅作设计沿革参考。
