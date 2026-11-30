# FXP V1.1 插件平台完整架构设计稿（Clean-Slate 零包袱重构版）

> **文档状态**：Architecture Design Spec (Pre-Implementation)  
> **目标版本**：FXP V1.1（`FXP_ABI_VERSION = 0x0101u`，`.FXP` 容器规范 `FXP_FORMAT_VERSION = 2u`）  
> **适用基线**：DISPLAY `V01-10`（Renesas RZ/A1H）+ MAIN `V01-13`（Renesas RX651）  
> **核心原则**：**完全不考虑对 v1.0 二进制插件的前向/后向兼容，不保留任何历史妥协与胶水代码**。所有官方插件（`FT8.FXP`、`SSTV.FXP`、`CW.FXP`、`SPECTRUM.FXP`、`SWR.FXP`）均随 V1.1 SDK 统一重编上线，借一次Clean-Slate重构彻底解决当前三大主力插件暴露的全部平台天花板与实机稳定性问题。

---

## 1. 文档定位与核心设计原则

FXP v1.0 成功验证了“在不破坏原厂 5-FB 双缓冲结构与 NORTi/RI600V4 系统稳定性的前提下，通过 VDC5 Layer 5 接管、原地释放 L3/L4 显存、动态 MMU 属性切换以及双核 `fxp_link` 实现 SD 卡可插拔 `.FXP` 原生 ARM 插件平台”的可行性。

但在 `FT8.FXP`、`SSTV.FXP` 与最新 `CW.FXP`（含 VFP 渲染与 6 模式 CW 发射控制台）的三线实战与深度评估中，v1.0 为追求保守兼容和单次增量补丁而留下的底座限制已全面触顶。V1.1 确立四项**零包袱原则**：

1. **统一原生 ABI，废除所有兼容壳**：彻底取消 `_v11` / `_ex` 尾追加结构、`sstv_v11_compat.h` 探针降级逻辑，以及各插件自备的 `compat/` 标准库胶水；`fxp_sdk.h` 与 `fxp_sdk_rt` 一步到位。
2. **正交多平面解耦，消灭单任务互锁**：将音频中断/实时流、60 Hz UI/触控交互、重计算 DSP Worker、SD 存储 I/O 拆分为优先权严格分明的五平面，任何存储写盘或重度译码绝对零阻塞音频 RX/TX 与触控手感。
3. **硬件特性全解放**：释放 RZ/A1H Cortex-A9 全套 **32×64-bit NEON (`d0–d31`)**、关闭接管期间 VDC5 Layer 5 硬件 Chroma-Key 消灭 `nonkey_565` 过滤与全屏盲刷、通过 L2 粗页表（仅 3 KiB SRAM）唤醒闲置显存并支持弹性代码槽与 TLSF 动态堆。
4. **双核控制与射频硬件契约闭环**：彻底根除 DISPLAY 原厂 `0x6041464c` 单槽 `0xE8` 覆盖缺陷、实装原生硬件 CW 键控与 PA 防抖护航状态机、统一高精度音频序列化与亚毫秒 UTC/GPS 时基，并建立四层高保真仿真门禁，消灭“仿真过、实机挂”。

---

## 2. 全量需求归并与 v1.0 历史包袱清退清单（FT8 + SSTV + CW）

下表将 `FT8`（`F1–F8`，源自 [fxp-v1.1-ft8-perf-proposal.md](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/docs/fxp-v1.1-ft8-perf-proposal.md)）、`SSTV`（`G1–G5` + `ARCH-01..06`，源自 [fxp-abi-v1.1-proposal.md](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/docs/fxp-abi-v1.1-proposal.md) 与 [fxp-v1.1-platform-architecture-rfc.md](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/docs/fxp-v1.1-platform-architecture-rfc.md)）及 `CW` 实机实战需求（`C1–C9`）彻底打通合并为 V1.1 平台能力矩阵：

| 需求域 | 编号 | v1.0 实机痛点与源码/硬件根因 | V1.1 Clean-Slate 彻底解法 | 受益插件 |
| :--- | :--- | :--- | :--- | :--- |
| **多平面调度** | `F1` / `ARCH-01` | 所有音频回调、FFT/LDPC 译码、TX 喂流、UI 渲染与文件读取全挤在原厂 `lcd-ui` 单循环（`fxp_ui_worker`），任一环节超时立即拖垮帧率或丢帧；TX 靠 16 ms tick 轮询喂帧易抖动 | 建立 **ISR + `fxp-audio`(P4) + `fxp-ui`(P5) + `fxp-worker`(P6) + `fxp-io`(P7)** 五平面模型；TX 改为 DMA 触发 **Pull 拉流回调 `on_audio_tx()`** | FT8 / SSTV / CW |
| **SIMD 算力与共享库** | `F2` / `ARCH-04` / `C5` | `fxp_vfp_call`（`fxp_display_hooks.S:108-140`）仅保存 `d0–d15` 封死 NEON；三款插件各自重复静态打包 `kiss_fft`、三角函数、`vsnprintf`、圆角抗锯齿绘图 | 工具链与上下文统一切为 **`-mcpu=cortex-a9 -mfpu=neon`（全 `d0–d31`）**；宿主常驻共享 **`H->dsp`** / **`H->gfx`** / **`fxp_sdk_rt`** 原语库 | FT8 / SSTV / CW / SPECTRUM |
| **MMU 页表与动态堆** | `F3` / `ARCH-03` / `C8` | `FXP_MMU_601_ADDR`（`0x606DD804`）按 1 MiB Section 粗切换，浪费已回收区（`0x600BC000..0x600FFFFF` 272 KiB 闲置），为小插件锁死 256 KiB 代码槽；Bump 池只进不出无法释放（FT8 仅剩 `51.9 KiB`，SSTV 占 `90.8%` 封死 PD290） | 静态 3 张 1 KiB L2 粗页表实现 4 KiB 级细粒度划分；**弹性代码槽（按插件实际页数分配）** + **双池 $O(1)$ TLSF 动态堆 (`mem_alloc/free/realloc/mark/rewind`)**，主池扩至 **`1,132–1,324 KiB`** | FT8（信号减法+FT4）/ SSTV（PD290）/ CW |
| **显存管线与 Canvas** | `F3` / `ARCH-02` | VDC5 L5 色键未关闭导致全屏强制执行 `nonkey_565` 判零与整屏盲刷；强制 525 KiB 离屏画布；`fxp_gfx_blit_rgb565` 内循环逐像素做 2 次整数除法，迫使 SSTV 自建 `315 KiB` 副画布 | 接管期关闭硬件 L5 色键（真黑 `0x0000` 合法）；WB-Cached 影子合成分层 + **脏矩形 DMAC/NEON 突发写入**；支持 **Direct-Draw (`on_render`)** 与 **Image-Buffer 双线性硬件缩放 (`16.16` 无除法)** | FT8 / SSTV / CW / SPECTRUM / SWR |
| **音频契约与采样率** | `F5` / `ARCH-05` | 仅支持 16 kHz 单一速率；`fxp_audio_capture` 满队丢包不递增 `rx_total_samples`；SSTV 靠 `classify_words()` 猜通道；`sim` 与实机 `tx_write_pcm` 返回值不一致；RX/TX 环深度不足 | 宿主 HAL 统一输出标准单声道流，支持插件声明 **`8 / 12 / 16 kHz`**；`first_sample` **无条件单调递增**并暴露 `rx_dropped_samples`/`tx_underruns`；`RSPI4` 音频环扩至 `>=1.0s` RX + `800ms` TX；统一 TX 拉流 | FT8（算力减半）/ SSTV / CW |
| **时基与定时 PTT** | `F4` / `F5` | 60 Hz 轮询 UTC 秒跳变导致 ±16.7 ms 发射边沿误差；手动填充 300 ms 静音前导；无软件抗漂移反馈 | RTC 1 Hz / GPS PPS 中断锁存 `mono_us` 提供 **亚毫秒 `sys.get_time_sync()`** + **`adjust_utc_ms()`**；支持 **`tx_schedule(target_utc_us)`** 精确到 `<= 2 ms` 对齐 | FT8 / FT4 / JS8 |
| **原生 CW 键控与 PA 保护** | `C1` / `C2` / `F6` | `MAIN` 原厂禁止 `CW-L/CW-U` 音频 TX，CW 插件被迫临时切 `USB/LSB` 模拟键控；`hal_now_ms()` 无锁竞态与状态字节位错曾导致继电器卡顿抖动，缺少挂起与冷却防抖锁 | 新增 **`MAIN` 原生硬件 CW 键控协议 (`CW_CTRL`)** 与 **`tx_start` Hang-Time / 自动续租 / `>=150 ms` PA 冷却互锁**；补齐 **`set_filter_hz`**、**`set_tx_power_dw`**、**`set_split_hz` (Fake-It)** 及实测 `ALC/VSWR` 保护 | CW / FT8 / SSTV |
| **双核可靠链路 `0xE8`** | `C3` | 原厂 `0x6041464c` 在 UART 忙（`0x607c02bd != 0`）时仅为 `0xE8` 保留 **1 槽缓冲 (`0x608af07c` / `0x608ae2a1`)**，连发 `BEEP + SET_MODE + SET_FREQ + TX_START` 必然覆盖丢包 | 平台层建立 **32 槽 3 级优先级 `fxp_link v2` 可靠发送队列 + 序号/确认/重传机制**，急停 `P0` 优先、控制 `P1` 严格保序、`BEEP` `P2` 不抢占关键帧 | 全部实时插件 |
| **点击音与不丢帧输入** | `C4` | 物理键缺 `host_beep`、Canvas 热区无原厂音接口、退屏切态竞态丢音；`touch_event_pending` 单槽在重帧期覆盖 `DOWN` | 8 槽 IRQ 安全 `touch_q`（`DOWN`/`UP` 保序、`MOVE` 尾合并）；宿主统一处理控件+拦截物理键原厂音，新增 `input.play_beep(tone)` 供 Canvas 按需触发 | 全部插件（含 CW/SSTV/FT8） |
| **UI Schema v2 与存储** | `G1–G5` / `F7–F8` / `C6` | `bg=0` 变黑块、`\t` 显示 `?`、`LIST` 无代码滚屏、软键不可变、无半屏发报键盘、文件选择器无预览回调；`fxp-io` 靠 `dly_tsk(1)` 轮询且目录限 48 条，无 `rename`/`stat`/`write_file_async` 与共享 ADIF 索引 | `.fxp_ui v2`（128 控件/状态、真透明文字、`\t` 分栏+色条、动态软键、TopBar 徽章、半屏不遮挡键盘+实时回调、`on_highlight` 文件预览）；事件驱动 `fxp-io`（`16 KiB` 聚合、无限分页 `dir_list`、原子落盘、`FXP_LOG.ADI` 共享内存索引） | FT8 / SSTV / CW |
| **高保真仿真门禁** | `C9` | `sim_harness` 无采样率消费节流导致 `tx_write_pcm` 假饱和；`test_fxp_vm.py` 未测试 UART 忙与跨状态机多包并发 | **四层门禁**：实速率 FIFO 仿真 + 并发竞态压测 + `ftx1vm` 异步 ACK 忙队列 + MAIN RX651 协议单测 | 全平台 CI 门禁 |

---

## 3. 总体系统架构：五平面实时解耦模型

V1.1 彻底废除在原厂 `lcd-ui` 单任务内串行执行音频、译码、渲染和磁盘等待的旧结构，在 DISPLAY 侧 NORTi RTOS 上构建职责正交、优先级严格递减的**五平面（Plane 0–4）并发架构**：

```mermaid
flowchart TD
    subgraph P0["Plane 0: 硬实时中断平面 (ISR, 无浮点)"]
        DMA_RX["RSPI4 RX 半满/全满 DMA ISR"]
        DMA_TX["RSPI4 TX DMA 完成 ISR"]
        UART_ISR["SCIF5 UART RX/TX & ACK ISR"]
        PPS_ISR["RTC 1Hz / GPS PPS 锁存 (mono_us)"]
    end

    subgraph P1["Plane 1: fxp-audio 任务 (NORTi Prio 4, 8 KiB 栈, 独占 NEON d0-d31)"]
        A_RX["标准化音频抽取/对齐 -> on_audio_rx()"]
        A_TX["拉流回调 -> on_audio_tx() -> TX DMA 环"]
    end

    subgraph P2["Plane 2: fxp-ui 任务 (NORTi Prio 5, 16 KiB 栈, NEON d0-d31)"]
        IN_Q["IRQ-Safe 触控(8槽) / 按键 / 旋钮队列"]
        UI_FSM["on_event() / on_tick() / TX租约守护"]
        REN["WB影子合成 + Direct-Draw on_render() -> 脏矩形DMAC/NEON至L5"]
        LINK["fxp_link v2 32槽优先级发送泵 (P0急停 > P1控制 > P2 BEEP)"]
    end

    subgraph P3["Plane 3: fxp-worker 任务 (NORTi Prio 6, 24 KiB 栈, 独占 NEON d0-d31)"]
        W_DSP["异步重计算: FT8 多遍Costas/LDPC/信号减法 / SSTV 编解码"]
    end

    subgraph P4["Plane 4: fxp-io 任务 (NORTi Prio 7, 12 KiB 栈, Event-Flag 驱动)"]
        FAT["FatFs + 16 KiB 写聚合 + 无限分页枚举 + 原子rename"]
        ADIF["全局 FXP_LOG.ADI 内存哈希索引"]
    end

    DMA_RX -- "无锁环 + iset_flg" --> A_RX
    DMA_TX -- "iset_flg 拉取下一帧" --> A_TX
    A_RX -- "原子双缓冲 / 队列" --> W_DSP
    IN_Q --> UI_FSM
    UI_FSM -- "worker_submit" --> W_DSP
    W_DSP -- "FXP_EV_WORKER_DONE" --> UI_FSM
    UI_FSM -- "非阻塞 async I/O" --> FAT
    FAT -- "FXP_EV_IO_DONE" --> UI_FSM
    UI_FSM --> REN
    UI_FSM --> LINK
    LINK -- "SCIF5 DMA -> MAIN RX651" --> UART_ISR
    PPS_ISR -- "时间锁存" --> UI_FSM
```

### 3.1 各平面职责与实时性约束

| 执行平面 | 优先级 | 独立栈 | FPU/NEON 上下文 | 唤醒方式 | 职责与执行预算 | 禁止行为（线程安全红线） |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Plane 0 (ISR)** | 硬件 IRQ | 系统异常栈 | **严禁使用 VFP/NEON** | 硬件中断 | 拷贝音频采样到 DMA 环、无条件累加 `rx_total_samples`、`mono_us` 时间锁存、置位 NORTi `FLG` | 严禁浮点运算、FatFs、串口阻塞发送、内存分配 |
| **Plane 1 (`fxp-audio`)** | **NORTi 4** (最高业务) | `8 KiB` (WB SRAM) | 调度切换保存全量 **`{d0–d31}`** | `wai_flg`（DMA 中断唤醒，延迟 `< 100 us`） | 执行速率抽取/重采样、`on_audio_rx()`、`on_audio_tx()` 拉流填槽与 TX 欠载统计 | 严禁调用任何 UI 绘制、`storage.*`、`mem_alloc`、耗时 `> 5 ms` 计算 |
| **Plane 2 (`fxp-ui`)** | **NORTi 5** | `16 KiB` (WB SRAM) | 入口单次保存 **`{d0–d31}`** | VSync / `tslp_tsk(16)` + 输入/事件即时唤醒 | 消费触控/按键/旋钮队列、驱动 `on_event()` / `on_tick()` / `on_render()`、脏矩形呈现、泵送 `fxp_link` 与 `TX` 租约保活 | 严禁执行 `> 4 ms` DSP 循环；仅通过 `storage` 异步提交重度 I/O |
| **Plane 3 (`fxp-worker`)** | **NORTi 6** | `24 KiB` (WB SRAM) | 任务独占 **`{d0–d31}`** | `wai_flg`（`sys.worker_submit` 唤醒） | FT8 3 遍信号减法与 LDPC 译码、SSTV 大图缩放与编码等长任务，轮询 `worker_should_stop()` | 严禁直接修改 L5 帧缓冲或控件树；完成时投递 `FXP_EV_WORKER_DONE` |
| **Plane 4 (`fxp-io`)** | **NORTi 7** | `12 KiB` (WB SRAM) | 纯整数（无需 VFP） | `wai_flg`（彻底淘汰 `dly_tsk(1)` 轮询） | 唯一 FatFs 持有者；`16 KiB` 写聚合并管 `dir_list`、原子 `rename`、`write_file_async`、开机后台加载 `FXP_LOG.ADI` 索引 | 严禁直接在插件线程绕过邮箱调 FatFs |

### 3.2 确定性插件退出序列（Lifecycle & Teardown Order）

退出或切换插件时，宿主的 `fxp_host_stop_active()` 按以下**严格时序**关闭四条异步链路，消除释放池后野指针访问风险：

1. **停射频与音频流**：置位停播标志，立即通过 `fxp_link P0` 下发 `FXP_OP_TX_STOP`，等待 `fxp-audio` 退出当前 `on_audio_rx`/`on_audio_tx` 回调并锁闭音频事件唤醒；
2. **协作终止 Worker**：调用 `sys.worker_cancel()` 并阻塞等待 `fxp-worker` 归位（插件长循环须响应 `sys.worker_should_stop()`，超时保护 `<= 250 ms`）；
3. **排空并截断 Async I/O**：置位当前会话世代号 `session_gen++`，等待正在进行的 FatFs 调用完成，丢弃未发送的旧世代 `FXP_EV_IO_DONE` 回调；
4. **插件析构与硬件恢复**：调用 `plugin->on_stop()` → 清理 `softkey_ov` 与动态控件状态 → `FXP_OP_MODE_CTRL(0)` 退出链路 → 恢复 VDC5 L5 Chroma-Key 与原厂 L2 MMU 映射，清零 L3/L4 并按原厂逻辑完整重绘 L3/L4-A 频谱与 S 表。

---

## 4. 内存与 MMU 架构：L2 细粒度页表 + 弹性代码槽 + TLSF 动态堆

### 4.1 废除 1 MiB 粗粒度段映射，启用 L2 粗页表（仅 3 KiB SRAM 开销）

v1.0 通过修改一级页表项 `FXP_MMU_601_ADDR`（`0x606DD804`）一次性切换整个 `0x60100000..0x601FFFFF` 1 MiB Section，产生两大硬伤：
- `0x600BC000..0x600FFFFF`（位于原 `L4-A` 末尾与 `0x60100000` 之间的 **272 KiB** 已回收区）仍受原厂 Strongly-Ordered 属性牵连，完全闲置；
- 无论插件只有 `7 KiB`（如 `SWR.FXP`）还是 `67 KiB`，都在 `0x60100000` 固定截留 `256 KiB` 可执行槽，白白浪费近 `200 KiB` 高带宽内存。

V1.1 在保留 SRAM 末尾（`0x607B8000` 附近）静态划分 **3 张 1 KiB ARMv7-A 二级粗页表（L2 Coarse Page Table，覆盖 `0x60000000..0x602FFFFF` 共 3 MiB，每页 4 KiB，总表空间仅 `3 × 256 × 4 B = 3,072 B`）**，进入 FXP 时原子切换 `TTB` 中对应 3 个 Section 描述符，实现 **4 KiB 粒度**精确布局：

| 物理地址区间 | 容量 | 分配用途 | L2 MMU 缓存与权限属性 | 与 v1.0 对比 |
| :--- | :--- | :--- | :--- | :--- |
| `0x60000000..0x600BAFFF` | `748 KiB` | `L5_FB_A` 前/后帧缓冲 | Normal Non-Cacheable / Write-Combine (XN) | 从 Strongly-Ordered 升级为 Write-Combine，解除总线写堵 |
| `0x600BB000..0x600FFFFF` | **`276 KiB`** | **WB 影子合成缓冲（局部/条带）与主池延伸区** | **WB-Cached Normal (XN)** | **v1.0 完全闲置，V1.1 彻底唤醒** |
| `0x60100000..(code_end)` | **`64–384 KiB`（按 4 KiB 弹性）** | **弹性插件代码槽（`.text` + `.rodata` + `.data` + `.bss`）** | **WB-Cached Normal Executable (R/X)** | 由固定 `256 KiB` 改为**按 Manifest 页对齐弹性分配**，小插件仅占 `64 KiB` |
| `(code_end)..0x60216FFF` | **`708–1,028 KiB`** | **主连续动态堆 (`FXP_MEM_VRAM` 主池)** | **WB-Cached Normal (XN)** | 加上 `0x600BB000` 可用空间，**总连续高带宽大池达 `~1.0–1.30 MiB`** |
| `0x60217000..0x602327FF` | `109.75 KiB` | `AD` 音频 DMA 环（可扩至 RX 32 槽 + TX 16 槽） | Strongly-Ordered / Device (XN) | 外设 RSPI4 DMA 绝对一致性，无需软件逐帧 Cache 维护 |
| `0x60232800..0x602EDFFF` | `750 KiB` | `L5_FB_B` 前/后帧缓冲 | Normal Non-Cacheable / Write-Combine (XN) | 双缓冲无撕裂翻转 |
| `0x602EE000..0x603A97FF` | `750 KiB` | `L4_B` 原厂后台绘制隔离坑 | Strongly-Ordered (XN) | 与 v1.0 一致彻底隔离原厂后台写 |

> 注：进入/退出 FXP 切换 L2 页表时严格按 ARMv7-A 顺序执行：关中断 → Clean+Invalidate L1 D-Cache → 更新 3 个 L1 Section 指针并 Clean 页表缓存行 → `DSB` → `TLBIALL` + `BPIALL` → `DSB` + `ISB` → 恢复中断。

### 4.2 双池 $O(1)$ TLSF 动态内存分配器 + Scratch 标记

废除 v1.0 只进不出的 Bump Allocator，V1.1 在宿主内置一套体积 `< 1.5 KiB`、分配释放均具备确定性 $O(1)$ 延迟的 **TLSF (Two-Level Segregated Fit)** 分配器，同时管理两大物理特性互补的内存池：

1. **`FXP_MEM_FAST`（224 KiB WB-Cached SRAM，来自原厂堆外高速池）**：零等待单周期级内部 SRAM，专放 `fxp-dsp` / `fxp-audio` 热点系数表、FFT Twiddle 因子、CW Goertzel 状态与帧头。
2. **`FXP_MEM_VRAM`（1.0–1.30 MiB WB-Cached 回收显存池）**：专放 SSTV 图像帧（含 PD290 `800×616` ≈ `985 KiB`）、FT8 完整 15 秒时域 `int16_t` / `float` 样本环（`15s × 8 kHz × 2B = 240 KiB`）、Waterfall 环及大图缩略图缓存。

提供统一原语：`sys.mem_alloc(bytes, align, flags)`、`sys.mem_realloc(ptr, new_bytes)`、`sys.mem_free(ptr)`、`sys.mem_avail(flags)`，并保留轻量生命周期辅助 `sys.mem_mark(flags)` / `sys.mem_rewind(flags, mark)`，方便 FT8/SSTV 在切换工作模式（如 FT8↔FT4 或 SSTV RX↔Gallery）时一键回滚并重建临时演算区。

---

## 5. 图形与显示管线：无色键硬件直通 + 脏矩形合成 + 共享 NEON GFX

### 5.1 接管期间关闭 VDC5 Layer 5 硬件色键（彻底退役 `nonkey_565`）

v1.0 在进入全屏 FXP 后未关闭 VDC5 Layer 5 的 Chroma-Key（`0x0000` 透明穿透），导致全平台必须逐像素用 `nonkey_565()` 把黑色 `0x0000` 替换为发灰的 `0x0821`、无法用块搬运/NEON 突发填充黑色背景，且一旦漏转即出现底层原厂画面穿孔。

V1.1 规范：
- `enter_fxp_mode()` 时读取并备份 VDC5 Layer 5 `GR5_CLUT/CHROMA_CTRL` 相关色键使能寄存器位，将其**硬件置零关闭**；
- `exit_fxp_mode()` 时先将 `L5_FB_A`/`L5_FB_B` 清零（全透明 `0x0000`），再**原样恢复硬件 Chroma-Key 位**；
- 从此全平台 `0x0000` 恢复为合法纯黑 `FXP_COL_BLACK`，另定义语义常量 `FXP_COL_TRANSPARENT` + 显式透明标记位（如 `gfx_text` 新增 `FXP_TEXT_TRANSPARENT` 标志或统一用 `bg == FXP_COL_BG_NONE (0x0001u)` / 显式 `bool opaque_bg` 参数，避免与纯黑 `0x0000` 发生任何值域歧义！推荐直接采用**显式 `transparent_bg` 标志位 / 独立 API**）。

### 5.2 WB-Cached 局部影子合成 + 脏矩形 DMAC/NEON 突发呈帧

v1.0 每次刷新哪怕只变动一个字母都要整屏重绘并向非缓存 VRAM 写 `768,000 B`。V1.1 建立**脏矩形（Dirty-Rect）+ WB 影子缓冲**呈帧管线：

- 在唤醒的 `0x600BB000..0x600FFFFF` 区域开辟局部/行级 WB-Cached 合成缓冲（例如 1 条带缓冲或按需全屏影子页）；
- 宿主维护当前帧合并脏矩形列表（TopBar 状态、控件刷新、Plugin `ui.invalidate_rect(widget_id, x, y, w, h)`）；
- Present 阶段仅针对脏矩形扫描行执行 D-Cache Line (`32 B`) Clean，通过 **NEON `VLD1.16/VST1.16`（64 B/周期突发）或 RZ/A1H DMAC 2D 传输** 推入当前 `L5` Write-Combine 后台帧，再提交 VDC5 垂直消隐翻页锁存；
- 仅更新单个 Canvas 局部矩形（如 CW 瀑布图滚动一行、SSTV 新到 2 条扫描线）时，单帧总写总线流量下降 **90%–95%**，单帧总耗时控制在 **`<= 2.5 ms`**，稳定锁定 **60 fps**。

### 5.3 双模 Canvas 架构 + 共享 NEON `host->gfx` 视觉库

结合 FT8/CW 的高频实时绘制与 SSTV 的高清图像缩放需求，V1.1 提供两种正交且零除法的 Canvas 模式：

1. **模式 A：`FXP_CANVAS_DIRECT_DRAW`（零离屏大画布，FT8 / CW / SPECTRUM / SWR 首选）**
   - 插件**不申请** `800×336×2 = 525 KiB` RGB565 缓冲；仅保留极紧凑的数据模型（如 FT8 `756×64` 8-bit 瀑布环仅 `48.4 KiB`）；
   - 宿主合成到达该控件的脏矩形时直接回调 `plugin->on_render(widget_id, &l5_sub_surface, &dirty_rect)`；
   - 插件当场调用 **`host->dsp.lut_blit_i8_to_565()`** 或 **`host->gfx`** 原语直画入目标矩形，立省 `~477 KiB` 显存并免去 `525 KiB` 整图搬运。
2. **模式 B：`FXP_CANVAS_IMAGE_BUFFER`（绑定源图直出缩放，SSTV 首选）**
   - 插件只需绑定源分辨率画布（如 `320×240` 仅 `150 KiB`，或 `800×616` PD290 原图），通过 `ui.canvas_config(id, FXP_CANVAS_SCALE_BILINEAR | FXP_CANVAS_FIT_ASPECT)` 声明缩放策略；
   - 宿主底层用 **16.16 定点步进 + NEON 双线性插值** 直接从源图放大写入目标视口或全屏弹窗（**内循环零除法指令**），直接替 SSTV 省去 `448×352 = 315 KiB` 副画布；局部扫描线更新配合 `ui.invalidate_rect()` 只重算对应目标几行。

同时，把 CW 美化界面中证明行之有效的 VFP/NEON 矢量与材质原语全部下沉为平台共享 **`host->gfx`**：
- **矢量与卡片原语**：`gfx_round_card()`（圆角 + 垂直渐变 + 1px 描边 + 焦点高光）、`gfx_pill()`（胶囊标签，自动抗锯齿背景与透明居中字，不再需要每个插件自写 `draw_tx_pill`）、`gfx_blend_rect()`（半透明遮罩/通带色带）、`gfx_aa_line()`（Xiaolin Wu 抗锯齿线）、`gfx_aa_dot()`（带光晕指示点，用于 SWR/CW 频点标记）。
- **透明字引擎**：`gfx_text(s, x, y, txt, size_px, fg, bg, flags)` 支持 `FXP_GFX_TRANSPARENT` 与 **12 / 14 / 16 / 20 / 24 px** 多字号等宽点阵字库，彻底消灭渐变卡上的文字黑框。
- **SSTV 图像色彩加速原语**：`ycbcr_to_rgb565_row`、`rgb565_to_ycbcr_row`、`rgb888_to_rgb565_row`、`rgb565_to_bgr888_row`、`scale_bilinear_rgb565`（NEON 并行 8 像素/步），直接让 `SSTV.FXP` 代码体积砍半。

### 5.4 `.fxp_ui v2` 布局与富交互控件升级

彻底解除 v1.0 `.fxp_ui` 的容量与能力天花板：
- **配额扩容**：`MAX_PAGES = 16`、`MAX_WIDGETS = 128`（原 64）、`MAX_STATES = 128`、`widget.label[32]`（原 24）、Page `title[32]`。
- **动态软键与 TopBar 徽章**：新增 `ui.set_softkey(page_id, slot, label, style)`，插件退出时宿主自动清空覆盖表；新增 `ui.set_topbar_badge(text, fg, bg)`，允许插件在顶部栏右侧展示 `CLK:LOCK` / `HANG` / `AUTO` 等状态徽章。
- **`LIST` 原生分栏与代码定位**：支持 `\t` 制表符自动分列对齐、行首 3 px 语义色条（`tag_565`）、以及 `ui.list_set_view(id, scroll, selected)`，完美配合 `SUB` 旋钮上下翻页。
- **实时预览文件选择器**：`ui.open_file_picker(ev_id, sub_dir, ext_filter, on_highlight, user)` 在上下移动光标时即时回调 `on_highlight`，让 `SSTV.FXP` 在弹窗中同步预览图片缩略图。
- **半屏发报键盘与实时按键回调 (`CW.FXP` 核心诉求)**：
  - 新增 `FXP_KB_HALF_BOTTOM` 标志：仅覆盖屏幕下半部（如 `y = 220..480`），保留上半部 CW 瀑布图与解码/发射缓冲显示区不被遮挡；
  - 支持第 5 行可定制无线电常用宏栏（如 `CQ` / `DE` / `599` / `TU` / `BK` / `SPACE` / `BS` / `CLR` / `SEND`）；
  - 支持 `on_kb_key(char ch)` 实时事件模式（`FXP_EV_KB_KEY`），用户在键入字母的同时 CW 插件可**边打边发（实时入 TX FIFO）**，无需等到按 `OK` 才开始发射！

---

## 6. 音频、时基、TX 租约与原厂射频/CW 键控子系统

### 6.1 标准化多速率音频与严格单调序列契约

1. **宿主侧多采样率统一支持**：插件在 Manifest 或启动时通过 `audio.set_sample_rate(8000 | 12000 | 16000)` 声明所需速率（默认 `16000 Hz`）。宿主在 `fxp-audio` 平面通过整数倍抽取 + 抗混叠半带 FIR 滤波器（NEON 加速）提供标准单声道 `int16_t` 流。`FT8.FXP` 选用 **`8000 Hz`** 后 FFT 与符号缓冲减半，频谱上限依然覆盖 `4000 Hz`。
2. **清除渠道猜测逻辑**：HAL 捕获驱动在进入 `fxp-audio` 前保证 I2S/RSPI4 字奇偶对齐，彻底删去 `classify_words()` 启发式猜测与冷启动丢帧窗口。
3. **无条件单调递增采样时钟**：`fxp_audio_capture` **无论环形队列是否满溢出，必须无条件执行 `rx_total_samples += count`**，并统计 `rx_dropped_samples`、`tx_underruns` 与精确硬件时间戳 `dma_irq_us`；向 `on_audio_rx(pcm, samples, first_sample, dma_irq_us)` 完整透传。
4. **Pull 拉流 TX 模型**：淘汰插件在 `on_tick()` 中凭手感轮询 `tx_queued()` 再硬塞的推送方式，改为高优 `fxp-audio` 平面按 `RSPI4 TX` DMA 空槽触发 `on_audio_tx(int16_t *pcm_out, size_t max_samples, uint32_t tx_sample_pos)`，彻底隔离 UI 帧率波动。

### 6.2 亚毫秒硬件时间基准（`FT8 / FT4` 生命线）

- 在 DISPLAY 侧建立 RTC 1 Hz 秒沿 + GPS PPS/NMEA 捕获中断中的单调微秒计数器锁存：`sys.get_time_sync(struct fxp_time_sync *out)` 返回 `{ utc_us, mono_us, drift_ppb, source, locked }`。
- 新增 `sys.adjust_utc_ms(int32_t delta_ms)`：野外无 GPS 场景下，允许 `FT8.FXP` 根据空中各通联台平均 DT 自动计算偏差并一键对齐全平台时钟。

### 6.3 确定性 TX 租约状态机与 PA 保护（解决 CW 卡顿与继电器损伤）

综合 `CW.FXP` 实机发射与 `FT8.FXP` 定时发射诉求，平台统一接管 TX 状态机与 PA 继电器保护，状态流转如下：

```mermaid
stateDiagram-v2
    [*] --> IDLE
    IDLE --> ARMED : "tx_start(target_utc_us > now)"
    IDLE --> REQUESTING : "tx_start(即时) / 链路下发 TX_START"
    ARMED --> REQUESTING : "到达 target_utc_us - ptt_lead_ms"
    REQUESTING --> KEYED : "MAIN 上报 rf_state=KEYED 且 token 匹配"
    REQUESTING --> IDLE : "280ms超时 / SWR>阈值 / tx_abort"
    KEYED --> KEYED : "连续有音频/CW数据: 每半租约自动发 TX_RENEW"
    KEYED --> HANG : "发送缓冲暂时为空 (CW挂起 hang_ms > 0)"
    HANG --> KEYED : "hang_ms 内有新字符/音频写入 (PA保持吸合不卡顿!)"
    HANG --> DRAINING : "hang_ms 超时无新数据 或 tx_end()"
    KEYED --> DRAINING : "tx_end() (hang_ms == 0)"
    DRAINING --> COOLDOWN : "发送完淡出尾静音 -> 发 TX_STOP -> rf_state=IDLE"
    COOLDOWN --> IDLE : "等待 pa_cooldown_ms (>= 150ms) 后才允许再次 KEY"
    KEYED --> COOLDOWN : "高驻波/ALC/超时保护触发 -> 紧急 TX_STOP"
```

关键工程设计：
1. **定时发射（FT8）**：`tx_start()` 传入 `target_utc_us` 与 `ptt_lead_ms`（如 40 ms），由 `fxp-audio` 在精准微秒边界自动发起 `TX_START` 并输出淡入前导，实测 `|TX_DT| <= 2 ms`。
2. **连续防抖与 PA Hang-Time（CW / SSTV）**：
   - `KEYED` 期间只要租约剩余 `< max_lease_ms / 2`，`fxp-ui` 自动发 `FXP_OP_TX_RENEW`，SSTV `187 s` PD180 不断连；
   - **`hang_ms`（CW 挂起保活）**：当 CW 缓冲区暂时播完一个字但操作员正在继续键入，或手动处于打字窗口时，平台保持 PTT/PA 连续吸合输出静音直到 `hang_ms` 超时（如 `500–1200 ms`），**彻底避免字符间反复吸合/释放继电器损伤硬件**；
   - **`COOLDOWN`（>= 150 ms 强制冷却保护）**：释放发射后必须等待 MAIN 真正回归 `FXP_LINK_IDLE` 且经过冷却窗才允许下一轮 `TX_START`，防止继电器反冲抢切。
3. **跨核比特契约编译期锁死**：V1.1 从共同头文件 [fxp_link.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_link.h) 导出全部掩码与移位宏（如 `FXP_LINK_RF_STATE_MASK`、`FXP_LINK_TOKEN_SHIFT`），并以 `_Static_assert` 锁定结构偏移，绝不允许再次出现手写魔数造成的位错位。

### 6.4 原生射频拓展控制与 MAIN 硬件 CW 键控 (`C1` / `F6`)

| 能力项 | v1.0 缺陷 | V1.1 `radio.*` + `MAIN` 实装方案 |
| :--- | :--- | :--- |
| **`set_filter_hz(hz)`** | 空桩函数（直接返回 0），SSTV/CW 无法自动调节中频带宽 | 通过 `FXP_OP_SET_FILTER` 下发 MAIN 对应原厂 CAT/DSP 通带宽度控制（如 CW `500/300 Hz`、FT8 `3000 Hz`、SSTV `2700 Hz`） |
| **`set_tx_power_dw(dw)`** | 仅只读上报，插件无法按模式设置功率 | 通过 `FXP_OP_SET_TX_POWER` 按 `0.1 W` 步进限幅设置本机/SPA-1 功率 |
| **`set_split_hz(en, tx_hz)`** | 缺失，FT8 无法实现 Fake-It 谐波避让 | 通过 `FXP_OP_SET_SPLIT` 独立控制 TX VFO 频点，发射结束或异常退出 FXP 时由 MAIN `mode_guard` 自动还原 RX VFO |
| **原生 CW 键控 (`C1`)** | `MAIN` 拒绝 `CW-L/CW-U` 音频 TX，只能借 SSB 频偏桥接模拟音调 | `MAIN` 新增 `FXP_OP_CW_CTRL`（支持设定速度 `WPM`、调用原厂硬件侧音与 `CW-L/CW-U` 真 CW 载波键控或直接串口摩尔斯文本排队，以及精确键控状态上报）；保留音频发报模式仅用于 SSB/DATA-U 测试或教学模式 |
| **硬件故障恢复护栏** | 异常退屏时模式偏移可能残留在 VFO 上 | MAIN 侧维护 `fxp_session_guard`：插件借用任何临时 Split/Mode/TX 状态一旦因断链超时（心跳失联 `> 1.5 s`）或 `MODE_CTRL(0)` 退出，MAIN 自动恢复进入前保存的 VFO/模式现场 |

---

## 7. 双核通信协议 `fxp_link v2` 与输入/点击音系统

### 7.1 彻底解决 DISPLAY 单槽 `0xE8` 覆盖缺陷（`C3` 根因根除）

实机反汇编已确证原厂 `DISPLAY 0x6041464c` 的致命约束：当串口忙标志 `REG8(0x607c02bd) != 0` 时，原厂仅提供 **1 个 9 字节 `0xE8` 缓存槽**（`0x608af07c` + 标志 `REG8(0x608ae2a1)`）。任何一次连续操作（例如 `host_beep` + `SET_MODE` + `SET_FREQ` + `TX_START`）都会直接覆写旧槽，导致按键音丢失甚至射频指令丢帧。

V1.1 在平台层建立 **`fxp_link v2` 32 槽三级优先级有序事务队列**：

- **优先级分级**：
  - **`P0` 紧急平面（插队/保底槽）**：`FXP_OP_TX_STOP`、`FXP_OP_CW_ABORT`、`FXP_OP_MODE_CTRL(0)` —— 永远排在普通队列最前，队列再满也不得丢弃。
  - **`P1` 控制事务（严格 FIFO 保序）**：`SET_MODE` → `SET_FREQ` → `SET_FILTER` → `SET_SPLIT` → `TX_START` / `TX_RENEW` / `CW_CTRL` / `SWR_CTRL` —— 保障调模先于调频、调频先于拉起 PTT。
  - **`P2` 反馈音（尽力投递、可合并/可丢弃）**：`FXP_OP_BEEP` —— 短时间内连续多次点击自动去重合并（保留 1 次 click 或优先错误音 `3`），队列满时绝不挤占 `P0/P1`。
- **发送泵状态机 (`fxp_link_pump`)**：由 `UART TX/ACK ISR` 置位可发信号并在 `fxp-ui` 空闲循环与即时提交点双路径泵送，仅当 `REG8(0x607c02bd) == 0 && REG8(0x608ae2a1) == 0` 时取出 1 条并递增 4-bit 滚动序号（防重放与超时补发）。

### 7.2 `fxp_link v2` 完整指令与状态遥测表

#### DISPLAY -> MAIN `0xE8`（`pkt[2] == 0xF8`）指令集

| `op` (`pkt[1]`) | 优先级 | 载荷定义 (`pkt[3..8]`) | 功能说明 |
| :--- | :--- | :--- | :--- |
| `0x00` `TX_STOP` | `P0` | `token`, `abort_flag` | 立即释放 PTT/Voice DMA |
| `0x01` `TX_START` | `P1` | `ui_state_rev`, `token`, `lease_sec`, `hang_ds` | 申请限时 TX 租约 |
| `0x02` `TX_RENEW` | `P1` | `token`, `lease_sec` | 在 `ACTIVE` 期间无中断续租 |
| `0x03` `MODE_CTRL` | `P0/P1` | `0=EXIT, 1=ENTER, 2=PING` | 切换 FXP 模式并同步护栏状态 |
| `0x04` `SET_FREQ` | `P1` | `vfo`, `freq_hz(u32)` | 设置 VFO-A / VFO-B 频率 |
| `0x05` `SET_MODE` | `P1` | `vfo`, `cat_mode_char` | 切换操作模式 |
| `0x06` `SET_FILTER` | `P1` | `vfo`, `filter_hz(u16)` | 设置中频滤波器宽度 |
| `0x07` `SET_TX_POWER` | `P1` | `deciwatts(u16)` | 设定发射功率（自动匹配 SPA-1） |
| `0x08` `SET_SPLIT` | `P1` | `enable`, `tx_freq_hz(u32)` | Fake-It Split 频点控制 |
| `0x09` `CW_CTRL` | `P0/P1` | `subop(KEY/TEXT/WPM/ABORT)`, `wpm`, `arg` | 原生 RX651 硬件 CW 键控与状态控制 |
| `0x0A` `SWR_CTRL` | `P1` | `subop(CLOSE/OPEN/START/STOP)`, `span` | 硬件 SWR 101 点扫频桥接 |
| `0x0B` `BEEP` | `P2` | `tone(1=Click, 2=Confirm, 3=Err)` | 透传触发 MAIN 原厂 `stock_beep()` |

#### MAIN -> DISPLAY `0x20 / 0x60 / 0x62` 扩展遥测

在严格复用并校验现有尾部/空闲字节及校验和回退机制的前提下，持续回传并同步到 `struct fxp_radio_state`：
- `rf_state` (`IDLE/KEYED/PENDING/BUSY`) + `token` + `mode_revision` + `fxp_active` + `spa_present`；
- 真实 **`alc_percent`**（0..100）、**`swr_x100`**（例如 `125 = 1.25:1`）、**`vdd_deci_volts`**、**`filter_hz`**；
- **`cw_pitch_hz`**、**`cw_wpm`** 与硬件键控队列余量，彻底免去插件侧硬编码猜测。

### 7.3 无丢包触控队列与全链路原厂点击音（`C4`）

1. **8 槽 IRQ-Safe 触控队列 (`touch_q`)**：在 `fxp_on_hw_touch()` 与 `fxp_ui_worker` / `fxp-ui` 之间采用 `cpsid i` 短临界区环队：`TOUCH_DOWN` 与 `TOUCH_UP` **绝不丢弃覆盖**；连续 `TOUCH_MOVE` 仅与队尾 `MOVE` 原地合并更新坐标，防止重负载帧期间“抬手或按下事件丢失”。
2. **全链路原厂点击音矩阵**：
   - 标准控件（`BUTTON`/`TOGGLE`/`SELECT`/`STEPPER`/`TEXT_INPUT`/`LIST`/`SOFTKEY`）、Launcher 卡片与模态框点击：宿主自动发 `FXP_OP_BEEP(1)`（异常越界自动发错误音 `3`）。
   - 被平台拦截处理的物理按键（`BACK`、`FUNC`、未设透传的旋钮按键及插件拦截键按下/长按）：宿主统一发 `FXP_OP_BEEP(1)`；原厂透传键（`PWR_LOCK`、`S-DX` 及 `key_passthrough_mask` 启用键）**静默放行交由 MAIN 自响，杜绝双响**。
   - **Canvas 热区精确发声**：v1.0 中只要点中 Canvas 任何空白处都会无脑响一声；V1.1 取消宿主对 Canvas 的盲响，改为在 `input` 子表向插件公开 **`input.play_beep(uint8_t tone)`** —— 只有当插件命中真实按钮热区（如 `SEND`、`CQ`、`GAIN`、瀑布选频）时才主动触发原厂音，空白区点击静音，手感与原厂菜单完全一致，并严格服从原厂系统设置中的 `BEEP` 开关与音量等级。

---

## 8. 共享 NEON DSP 库、事件驱动存储与 SDK 运行时

### 8.1 常驻共享 NEON `host->dsp` 加速原语表

由平台统一编译调优并驻留 DISPLAY Stage2 / ROM，免除每款 `.FXP` 重复打包 DSP 代码（使 `FT8.FXP`、`SSTV.FXP`、`CW.FXP` 体积分别下降 **30%–50%**）：

- **实数 FFT 族**：`fft_r2c_init(nfft, work, &io_bytes)` + `fft_r2c_exec(cfg, in_real, out_cpx)`（原生 NEON 混合基支持 `256 / 512 / 1024 / 2048 / 2560 / 4096 / 5120` 点）；
- **滤波与解调原语**：`vec_mul_f32`、`fir_f32`（NEON 4 路 MAC，用于 SSTV 63-tap 带通与音频抽取）、`biquad_f32`、`nco_mix_f32`、`atan2_vec_f32`、`goertzel_bank_f32`（专为 CW 多槽 Goertzel 解码加速）；
- **频谱与瀑布图映射**：`cpx_mag2_db_u8(cpx, out_u8, bins, scale, bias)` + `lut_blit_i8_to_565(src_i8, dst_565, lut256, sw, dw)`（直接将频谱 8-bit 索引批量查表写入 L5）；
- **快速矢量数学**：`fast_sinf`、`fast_cosf`、`fast_log10f`、`fast_atan2f`。

### 8.2 Event-Flag 异步存储与全局共享 QSO 数据库

1. **`fxp-io` 事件驱动化与写聚合**：
   - 废除 `io_call` 的 `1 ms` 轮询休眠循环，改用 NORTi Event Flag 立即唤醒，内部配置 **`16 KiB` 写聚合对齐缓冲**（顺应 SD 卡扇区/簇写入特性，大幅降低 `SSTV` BMP 保存耗时的主阻塞）。
   - 目录枚举 `storage.dir_list()` 突破 48 条限制：采用内部固定页缓存分段回调或分页游标机制，即使 `@root/SSTV` 下有 `500+` 张图片也能全量、按名枚举。
   - 完善统一文件原语：`fopen / fread / fwrite / fclose / remove / rename / mkdir / stat / dir_list / write_file_async`。其中 `write_file_async(cb_ev_id, rel_path, tmp_path, data, bytes)` 先写 `tmp_path` 再原子 `rename` 到目标文件，落盘完毕向 `fxp-ui` 投递 `FXP_EV_IO_DONE`。
2. **全局共享 ADIF 索引 (`FXP_LOG.ADI`)**：
   - 由 `fxp-io` 在开机后/空闲时后台解析并常驻一份精简 `CRC32(callsign + band_id)` 哈希集 + 最近记录环形索引，全平台插件共享 `O(1)` `storage.qso_is_worked()` 判重与 `storage.qso_recent_get()` 查阅；
   - 扩充 `struct fxp_qso_record` 内建 **`tx_power_dw`、`my_grid[8]`、`utc_unix_s`**，零补丁完美兼容 LoTW / QRZ 导入。

### 8.3 官方轻量化运行时 `fxp_sdk_rt` 与 Perf Telemetry

- **消除所有 `compat/` 胶水**：SDK 自带紧凑、无重分配的 `fxp_sdk_rt.a`（提供 `vsnprintf`/`snprintf`、`str_*`、`mem_*`、确定性数学胶水），统一 ARM `-nostdlib` 与 PC MinGW 测试构建环境。
- **内置性能遥测 (`sys.get_perf`)**：实时统计并暴露各平面峰值耗时（`audio_rx_us_max`、`audio_tx_us_max`、`ui_render_us_max`、`worker_busy_ms`）、`rx_dropped_samples`、`tx_underruns`、`fxp_link_retries` 以及 `FAST / VRAM` 双池当前与峰值水位，方便在 PC 与实机一键定位热点。

---

## 9. Clean-Slate FXP V1.1 完整 C ABI 头文件蓝图

以下头文件体系体现 V1.1 零历史包袱、完全统一的规范设计（彻底去除 `_v11` / `_ex` 后缀及一切旧式结构）：

```c
/* fxp/include/fxp_v11_blueprint.h — Clean-Slate FXP V1.1 (ABI 0x0101) 统一头文件蓝图 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define FXP_MAGIC          0x31505846u /* "FXP1" */
#define FXP_FORMAT_VERSION 2u
#define FXP_ABI_VERSION    0x0101u

/* ---- 1. 内存池与图形特殊标记 ---- */
enum fxp_mem_pool_flags {
    FXP_MEM_FAST = 1u << 0, /* 224 KiB WB-Cached 内部高速 SRAM (DSP/热数据) */
    FXP_MEM_VRAM = 1u << 1, /* 1.0~1.3 MiB WB-Cached 连续高带宽回收池 (图像/大环) */
    FXP_MEM_ZERO = 1u << 8,
};

enum fxp_gfx_flags {
    FXP_GFX_OPAQUE      = 0u,
    FXP_GFX_TRANSPARENT = 1u << 0, /* 绘制前景文字/符号时跳过背景写，真黑 0x0000 合法 */
    FXP_CANVAS_DIRECT_DRAW     = 1u << 1, /* 零离屏缓冲，通过 on_render 脏矩形直绘 */
    FXP_CANVAS_IMAGE_BUFFER    = 1u << 2, /* 绑定源图像由宿主缩放直出 */
    FXP_CANVAS_SCALE_BILINEAR  = 1u << 3,
    FXP_CANVAS_FIT_ASPECT      = 1u << 4,
};

enum fxp_kb_flags {
    FXP_KB_ASCII       = 0u,
    FXP_KB_CALLSIGN    = 1u,
    FXP_KB_NUMERIC     = 2u,
    FXP_KB_HALF_BOTTOM = 1u << 4, /* 半屏底部键盘，不遮挡上方 CW/数字视图 */
    FXP_KB_STREAM_CHAR = 1u << 5, /* 每次按键即时发出 FXP_EV_KB_KEY 事件，支持边打边发 */
};

/* ---- 2. 512B 容器 Manifest (Format v2) ---- */
struct fxp_manifest {
    uint32_t magic;            /* FXP_MAGIC */
    uint16_t format_version;   /* 2 */
    uint16_t target_abi;       /* 0x0101 */
    char     plugin_id[20];
    char     title[28];
    char     author[16];
    char     version[12];
    char     summary[52];
    uint16_t category;
    uint16_t flags;            /* HIDE_TOPBAR / HIDE_SOFTBAR / INTERCEPT_BACK */
    uint32_t capabilities;     /* AUDIO_RX / AUDIO_TX / RIG_CTRL / SD_STORAGE / KNOB / SWR / CW */
    uint32_t load_base;        /* 0x60100000 */
    uint32_t entry_offset;
    uint32_t ui_offset;
    uint32_t ui_size;
    uint32_t code_offset;
    uint32_t code_size;
    uint32_t bss_size;         /* 宿主据此按 4 KiB 页对齐弹性划分代码槽 */
    uint16_t sample_rate_hz;   /* 8000 / 12000 / 16000 (0=无需音频) */
    uint16_t fast_heap_hint;
    uint16_t icon_palette[16];
    uint8_t  icon_24x24_4bpp[288];
    uint32_t reserved[2];
    uint32_t payload_crc32;
    uint32_t header_crc32;
};

/* ---- 3. 统一事件类型 ---- */
enum fxp_event_type {
    FXP_EV_NONE           = 0,
    FXP_EV_ACTION         = 1,
    FXP_EV_VALUE_CHANGED  = 2,
    FXP_EV_LIST_SELECT    = 3,
    FXP_EV_TEXT_SUBMIT    = 4,
    FXP_EV_FILE_PICKED    = 5,
    FXP_EV_CONFIRM_RESULT = 6,
    FXP_EV_KEY            = 7,
    FXP_EV_DIAL           = 8,
    FXP_EV_CANVAS_TOUCH   = 9,
    FXP_EV_RADIO_CHANGED  = 10,
    FXP_EV_TX_STATE       = 11, /* IDLE/ARMED/REQUESTING/KEYED/HANG/COOLDOWN/FAULT */
    FXP_EV_BACK_REQUEST   = 12,
    FXP_EV_WORKER_DONE    = 13, /* fxp-worker 异步计算任务完成通知 */
    FXP_EV_IO_DONE        = 14, /* fxp-io write_file_async 落盘完成/失败通知 */
    FXP_EV_KB_KEY         = 15, /* 半屏/实时键盘逐键输入或宏键值 */
};

/* ---- 4. 时基、状态、遥测与文件结构 ---- */
struct fxp_time_sync {
    uint64_t utc_us;
    uint32_t mono_us;
    int32_t  drift_ppb;
    uint8_t  source;   /* 0=RTC, 1=GPS, 2=FT8_SYNC */
    uint8_t  locked;
    uint8_t  reserved[2];
};

struct fxp_audio_info {
    uint32_t sample_rate_hz;
    uint32_t rx_total_samples;
    uint32_t rx_dropped_samples;
    uint32_t tx_underruns;
    uint16_t rx_ring_avail_ms;
    uint16_t tx_ring_queued_ms;
};

struct fxp_tx_params {
    uint64_t target_utc_us;  /* 0=立即发射; >0=精准UTC定时发射 */
    uint16_t ptt_lead_ms;    /* 定时前导预热时间 (建议 30~50 ms) */
    uint16_t hang_ms;        /* 缓存排空后保活时间 (CW防继电器抖动, 0=立即释放) */
    uint32_t max_lease_ms;   /* 单次最大连续发信时长上限 */
    uint16_t max_swr_x100;   /* 自动高驻波保护门限 (0=默认 300即3.0) */
    uint16_t reserved;
};

struct fxp_perf_stats {
    uint32_t audio_rx_us_max;
    uint32_t audio_tx_us_max;
    uint32_t ui_render_us_max;
    uint32_t worker_busy_ms;
    uint32_t link_retries;
    uint32_t fast_peak_bytes;
    uint32_t vram_peak_bytes;
};

struct fxp_dir_entry {
    char     name[48];
    uint32_t size;
    uint8_t  is_dir;
    uint8_t  reserved[3];
};

struct fxp_file_stat {
    uint32_t size;
    uint8_t  is_dir;
    uint8_t  exists;
    uint16_t reserved;
};

/* ---- 5. 统一宿主服务总表 (9 大正交子表，无兼容性补丁) ---- */
struct fxp_host_api {
    uint32_t abi_version; /* 0x0101 */
    uint32_t struct_size;

    struct {
        uint32_t (*now_ms)(void);
        uint32_t (*now_us)(void);
        int      (*get_time_sync)(struct fxp_time_sync *out);
        int      (*adjust_utc_ms)(int32_t delta_ms);
        void    *(*mem_alloc)(size_t bytes, size_t align, uint32_t pool_flags);
        void    *(*mem_realloc)(void *ptr, size_t new_bytes);
        void     (*mem_free)(void *ptr);
        uint32_t (*mem_mark)(uint32_t pool_flags);
        int      (*mem_rewind)(uint32_t pool_flags, uint32_t mark);
        size_t   (*mem_avail)(uint32_t pool_flags);
        int      (*worker_submit)(uint16_t cb_ev_id, void (*fn)(void *arg), void *arg);
        void     (*worker_cancel)(void);
        int      (*worker_is_busy)(void);
        int      (*worker_should_stop)(void);
        void     (*get_perf)(struct fxp_perf_stats *out);
        void     (*log_msg)(int level, const char *msg);
        void     (*request_exit)(void);
    } sys;

    struct {
        void *(*fft_r2c_init)(uint32_t nfft, void *work_buf, size_t *io_bytes);
        void  (*fft_r2c_exec)(void *cfg, const float *in_real, float *out_cpx);
        void  (*vec_mul_f32)(float *dst, const float *a, const float *b, size_t n);
        void  (*fir_f32)(const float *x, const float *taps, float *y, uint32_t n_samp, uint32_t n_taps);
        void  (*nco_mix_f32)(float *phase_io, float dphi, const float *in, float *out_i, float *out_q, size_t n);
        void  (*atan2_vec_f32)(const float *q, const float *i, float *angle_out, uint32_t n);
        void  (*cpx_mag2_db_u8)(const float *cpx, uint8_t *out, size_t bins, float scale, float bias);
        void  (*lut_blit_i8_to_565)(const uint8_t *src_i8, uint16_t *dst_565,
                                    const uint16_t lut256[256], size_t sw, size_t dw);
        float (*fast_sinf)(float x);
        float (*fast_cosf)(float x);
        float (*fast_log10f)(float x);
        float (*fast_atan2f)(float y, float x);
    } dsp;

    struct {
        void (*fill_rect)(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color);
        void (*blend_rect)(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color, uint8_t alpha255);
        void (*rect)(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color);
        void (*round_card)(struct fxp_surface *s, int x, int y, int w, int h, int rad,
                           uint16_t c_top, uint16_t c_bot, uint16_t c_border, int glow);
        void (*pill)(struct fxp_surface *s, int x, int y, int w, int h, const char *lbl,
                     uint16_t accent, int active);
        void (*line)(struct fxp_surface *s, int x0, int y0, int x1, int y1, uint16_t color);
        void (*aa_line)(struct fxp_surface *s, float x0, float y0, float x1, float y1, uint16_t color, uint8_t alpha255);
        void (*aa_dot)(struct fxp_surface *s, float cx, float cy, float radius, uint16_t color, uint8_t alpha255);
        void (*text)(struct fxp_surface *s, int x, int y, const char *txt,
                     uint8_t font_px, uint16_t fg, uint16_t bg, uint32_t gfx_flags);
        void (*scale_bilinear_rgb565)(const uint16_t *src, int sw, int sh, uint16_t *dst, int dw, int dh);
        void (*ycbcr_to_rgb565)(const uint8_t *y, const uint8_t *cb, const uint8_t *cr, uint16_t *dst, uint32_t n);
        void (*rgb565_to_ycbcr)(const uint16_t *src, uint8_t *y, uint8_t *cb, uint8_t *cr, uint32_t n);
        void (*rgb565_to_bgr888)(const uint16_t *src, uint8_t *dst_bgr, uint32_t n);
        void (*rgb888_to_rgb565)(const uint8_t *src_rgb, uint16_t *dst, uint32_t n);
    } gfx;

    struct {
        void (*get_state)(struct fxp_radio_state *out);
        int  (*set_freq_hz)(uint8_t vfo, uint64_t hz);
        int  (*set_mode)(uint8_t vfo, uint8_t mode);
        int  (*set_filter_hz)(uint16_t hz);
        int  (*set_tx_power_dw)(uint16_t deciwatts);
        int  (*set_split_hz)(int enabled, uint64_t tx_vfo_hz);
        int  (*cw_key)(int down, uint8_t wpm);
        int  (*cw_send_text)(const char *ascii, uint8_t wpm);
        void (*cw_abort)(void);
    } radio;

    struct {
        int  (*set_sample_rate)(uint32_t hz); /* 8000 / 12000 / 16000 */
        void (*rx_enable)(int enabled);
        void (*get_stream_info)(struct fxp_audio_info *out);
        int  (*tx_available)(void);
        int  (*tx_start)(const struct fxp_tx_params *params);
        int  (*tx_end)(void);
        void (*tx_abort)(void);
    } audio;

    struct {
        int  (*set_dial_mode)(uint8_t dial_id, uint8_t route_mode);
        void (*show_hud)(const char *label, const char *val_text, uint16_t duration_ms);
        void (*set_key_pass_through)(uint16_t key_code, int pass_through);
        void (*play_beep)(uint8_t tone); /* 1=Click, 2=Confirm, 3=Error; 遵循原厂Config */
    } input;

    struct {
        int         (*push_page)(uint16_t page_id);
        int         (*pop_page)(void);
        uint16_t    (*current_page)(void);
        void        (*set_int)(uint16_t state_id, int32_t value);
        void        (*set_str)(uint16_t state_id, const char *str);
        int32_t     (*get_int)(uint16_t state_id);
        const char *(*get_str)(uint16_t state_id);
        int         (*set_softkey)(uint16_t page_id, uint8_t slot, const char *label, uint8_t style);
        int         (*set_topbar_badge)(const char *text, uint16_t fg_565, uint16_t bg_565);
        void        (*list_clear)(uint16_t widget_id);
        int         (*list_append)(uint16_t widget_id, const char *cols_tsv, uint16_t tag_565, uint16_t fg_565);
        int         (*list_set_view)(uint16_t widget_id, int16_t scroll, int16_t selected);
        int         (*canvas_config)(uint16_t widget_id, void *pixels, uint16_t w, uint16_t h,
                                     uint8_t fmt, uint32_t gfx_flags);
        void        (*invalidate_rect)(uint16_t widget_id, int16_t x, int16_t y, int16_t w, int16_t h);
        void        (*open_keyboard)(uint16_t cb_ev_id, const char *title, const char *init_txt,
                                     uint8_t max_len, uint32_t kb_flags, const char *macro_row);
        void        (*open_file_picker)(uint16_t cb_ev_id, const char *sub_dir, const char *ext_filter,
                                        void (*on_highlight)(const char *name, void *user), void *user);
        void        (*open_confirm)(uint16_t cb_ev_id, const char *title, const char *body);
        void        (*toast)(const char *msg, uint16_t duration_ms);
    } ui;

    struct {
        int         (*config_load)(void *cfg, size_t size, uint16_t schema_ver);
        int         (*config_save)(const void *cfg, size_t size, uint16_t schema_ver);
        void       *(*fopen)(const char *rel_path, const char *mode);
        size_t      (*fread)(void *ptr, size_t bytes, void *f);
        size_t      (*fwrite)(const void *ptr, size_t bytes, void *f);
        int         (*fclose)(void *f);
        int         (*remove)(const char *rel_path);
        int         (*rename)(const char *old_rel, const char *new_rel);
        int         (*mkdir)(const char *rel_dir);
        int         (*stat)(const char *rel_path, struct fxp_file_stat *out);
        int         (*dir_list)(const char *rel_dir, const char *ext_filter,
                                int (*cb)(const struct fxp_dir_entry *ent, void *user), void *user);
        int         (*write_file_async)(uint16_t cb_ev_id, const char *rel_path, const char *tmp_rel,
                                        const void *data, size_t bytes);
        int         (*qso_log_append)(const struct fxp_qso_record *qso);
        int         (*qso_is_worked)(const char *callsign, uint64_t freq_hz, const char *mode_str);
        int         (*qso_recent_get)(uint32_t index, struct fxp_qso_record *out);
    } storage;

    struct {
        int (*open)(uint8_t span_idx);
        int (*start)(uint8_t span_idx);
        int (*stop)(void);
        int (*close)(void);
        int (*poll)(struct fxp_swr_status *out);
    } swr;
};

/* ---- 6. 统一插件入口表 (新增 on_audio_tx 与 Direct-Draw on_render) ---- */
struct fxp_plugin_entry {
    uint32_t abi_version; /* 0x0101 */
    uint32_t struct_size;
    int  (*on_init)(const struct fxp_host_api *host);
    void (*on_event)(const struct fxp_event *ev);
    void (*on_audio_rx)(const int16_t *pcm_mono, size_t samples, uint32_t first_sample, uint32_t dma_irq_us);
    size_t (*on_audio_tx)(int16_t *pcm_out_16k, size_t max_samples, uint32_t tx_sample_pos);
    void (*on_tick)(uint32_t now_ms);
    void (*on_render)(uint16_t widget_id, struct fxp_surface *dst, int rx, int ry, int rw, int rh);
    void (*on_stop)(void);
};
```

---

## 10. 三大核心插件迁入 V1.1 能力跃升矩阵

| 对比维度 | **`FT8.FXP`** (v1.0 -> **V1.1**) | **`SSTV.FXP`** (v1.0 -> **V1.1**) | **`CW.FXP`** (v1.0 -> **V1.1**) |
| :--- | :--- | :--- | :--- |
| **二进制代码体积** | `67.4 KiB` -> **`<= 42 KiB`**（复用 `H->dsp` FFT/数学与 `fxp_sdk_rt`） | `65.4 KiB` -> **`<= 35 KiB`**（复用 `H->dsp` FIR/FFT 与 `H->gfx` 色彩/缩放） | `61.2 KiB` -> **`<= 40 KiB`**（移除手写卡片/按钮/胶囊/抗锯齿绘图副本） |
| **VRAM/数据池占用** | `716.1 / 768 KiB` -> **画布仅 `48.4 KiB`，可用堆 `>= 900 KiB`** | `713.9 / 768 KiB (90.8%)` -> **`~398 / 1,280 KiB (31%)`** | 单画布省下 `525 KiB` Direct-Draw 直出 |
| **音频与计算引擎** | 60 Hz 切片 `~1.05s` -> **`8 kHz` NEON `fxp-worker` `<= 320 ms`，0 掉帧** | VFPv3-D16 + 轮询 TX -> **全 NEON `fxp-audio` 拉流，`3×~4×` 吞吐** | 16 kHz Goertzel 可加倍通道分辨率；`on_audio_tx` + Hang-Time 消除卡顿 |
| **解锁关键新能力** | **2–3 遍信号减法（弱台 +25%~40% 解出）**、**FT4 双模**、**`<=2 ms` 定时发射**、**Fake-It Split** | **PD290 (`800×616`) 高清图**、`187s PD180` 稳定连续发图、**后台异步零阻塞存盘**、**实时预览画廊** | **MAIN 原生硬件 CW 键控**、**0 继电器卡顿抖动**、**半屏实时打字+宏键**、全热区原生 Click 音 |

---

## 11. 分阶段实施路线、模块映射与四层测试门禁

### 11.1 模块改造映射总表

| 代码模块 | 核心改造任务 |
| :--- | :--- |
| [fxp_display_hooks.S](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display_hooks.S) | 全上下文扩展至 NEON `{d0–d31}`；新增 `RSPI4 DMA`、`RTC/PPS` 锁存与 `SCIF5` 状态唤醒钩子 |
| [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c) | L2 三张粗页表切换 + 弹性代码槽；`fxp-audio`/`fxp-ui`/`fxp-worker`/`fxp-io` 多任务协调；VDC5 L5 色键开关 + 影子局部 DMAC/NEON 呈帧；32 槽优先级 `fxp_link v2`；8 槽触控队 |
| [fxp_host_core.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/host/fxp_host_core.c) | 无包袱 `0x0101` 运行时；TLSF 双池分配器；`on_render` 脏矩形；`.fxp_ui v2`（128 控件、`\t` 分栏、动态软键、半屏实时键盘、`on_highlight` 文件弹窗）；统一点击音规则 |
| [fxp_gfx.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/host/fxp_gfx.c) | 删除 `nonkey` 与内循环除法；`16.16` + NEON 双线性缩放；透明多字号字体；`round_card`/`pill`/`aa_line`/`aa_dot`/`ycbcr` 共享原语 |
| [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c) & [fxp_link.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_link.h) | 实现 `SET_FILTER`、`SET_TX_POWER`、`SET_SPLIT`、`TX_RENEW`、硬件 **`CW_CTRL`**、`session_guard` 自动回滚、ALC/SWR/WPM 遥测扩充 |
| `fxp/sdk_rt/` & `fxp/dsp/` (新增) | 平台级 NEON `fft_r2c` / `fir` / `nco` / `atan2` / `goertzel` 与统一 `fxp_sdk_rt.a` |
| [sim_harness.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/tests/sim_harness.c) & `test_fxp_vm.py` | 实速率音频消费模型 + 多任务竞态模拟 + `ftx1vm` 串口忙/异步 ACK 测试 |

### 11.2 推荐四阶段开发路线

1. **M1 — 内存、MMU 与五平面底座**：实现 L2 粗页表映射 + 弹性代码槽 + $O(1)$ TLSF 双池；搭起 `fxp-audio`/`fxp-ui`/`fxp-worker`/`fxp-io` 与全 `{d0–d31}` NEON 上下文；完成 `fxp-io` Event-Flag 与共享 ADIF 索引。
2. **M2 — 硬件直通渲染、共享算子与可靠通信**：落地 VDC5 L5 色键关闭/恢复、WB 影子局部 DMAC/NEON 呈现、`host->gfx`/`host->dsp` 共享库、`.fxp_ui v2`、32 槽优先级 `fxp_link v2`、8 槽触控队列与全链路点击音。
3. **M3 — 音频拉流、时基与射频/CW 硬件控制**：实现 `8/12/16 kHz` 抽取与严格单调 `first_sample`、`on_audio_tx()` 拉流与 6 态 TX 租约机（含 Hang-Time 与 `<= 2 ms` 定时 PTT）、MAIN 侧 `SET_FILTER`/`SET_SPLIT`/`SET_TX_POWER`/`CW_CTRL` 及 `session_guard`。
4. **M4 — 全插件重编与四层门禁压测**：一次性将 `FT8`/`SSTV`/`CW`/`SPECTRUM`/`SWR` 迁至 V1.1 SDK 并开启新特性，跑通全部仿真与实机压力门禁。

### 11.3 四层上线验收门禁（KPI Gate）

| 门禁层级 | 核心量化验收标准 |
| :--- | :--- |
| **L1：PC 实速率仿真 (`sim_harness`)** | `tx_write_pcm` / `on_audio_tx` 按真实 `8/12/16 kHz` 速率消费；CW 连续长发报 `tx_underruns == 0` 且仅 `1` 次 TX 租约；FT8 3 遍信号减法单槽耗时可追踪且无池泄漏；`@root/SSTV` 挂载 `256+` 文件枚举无截断 |
| **L2：Unicorn DISPLAY 虚拟机 (`ftx1vm`)** | L2 页表与 L5 色键进出往返 **`20` 次零踩踏**；`0x607c02bd = 1` 忙状态并发注入 `BEEP + SET_MODE + SET_FREQ + TX_START` 验证**严格保序与急停 `P0` 插队**；`fxp_gfx` 缩放热路径零除法指令；单帧脏绘耗时 `< 3.0 ms` |
| **L3：RX651 MAIN 协议回归** | 验证 `SET_FILTER`、`SET_TX_POWER`、`SET_SPLIT`、`CW_CTRL` 与断链心跳超 `1.5 s` 时 `session_guard` 自动退出 FXP 并还原 VFO/模式现场 |
| **L4：实机压力验收** | ① CW 在 6 模式连续键入 `>= 60 s` 无卡顿、无继电器误放；② SSTV 连续收发 `PD120 (126s)`/`PD180 (187s)` 并后台同步存盘 `rx_dropped_samples == 0`、`tx_underruns == 0`；③ FT8 密集 20+ 台解码期 UI 稳定 `60 fps`、`|TX_DT| <= 2 ms`；④ 原厂/FXP 全部按钮触控与物理键点击音清脆一致且随系统 BEEP 音量开关同步变化 |
