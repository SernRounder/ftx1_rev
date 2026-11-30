# FXP V2.0 插件平台架构规范与迁移指南（Trusted Single-Plugin Exokernel）

> **目标版本**：FXP V2.0（`FXP_ABI_VERSION = 0x0200u`，容器头 `"FXP2"` `FXP_FORMAT_VERSION = 3u`）  
> **适用基线**：DISPLAY `V01-10`（RZ/A1H）+ MAIN `V01-13`（RX651）  
> **设计前提**：同团队善意插件开发 + 单次只运行一个插件 + 信任插件干净退出。平台仅保留与原厂 ROM 地址耦合的硬件底座、空闲物理区交付、双缓冲加速绘图与硬件 PA 保护；**内存划分、线程与栈大小、UI 绘制与交互全权交由插件自主管理**。

---

## 1. V2.0 核心架构变化（相对 V1.1）

| 能力域 | V1.1 旧实现 | V2.0 Exokernel 架构 | 解决的痛点 |
| :--- | :--- | :--- | :--- |
| **空闲内存管理** | 固件内死锁 `TLSF` 双池与 `100 KiB SHADOW_STRIP` | 固件将所有空闲物理区间 `k->mem[0..mem_count-1]` 裸交给插件；`libfxp_tlsf.a` 下沉为可选静态库 | 释放 272 KiB + 708..1052 KiB + 208 KiB Fast SRAM；栈/画布/堆自由切分 |
| **多线程与栈** | 固件固定写死 `fxp-aud(4)` / `fxp-wrk(6, 8 KiB)` / `fxp-io(7)`，且 `worker_tid<=0` 时同步降级 | 固件不预建业务线程！提供 `k->rtos.task_create(fn, arg, stack, stack_bytes, prio, name)`（最多 4 并发复用 TCB，**插件自备任意大小栈**，自动包裹 NEON `d0–d31`） | 彻底消除 FT8 8 KiB 栈溢出风险，失败返回 `-1` 不做危险降级 |
| **优先级模型** | `fxp-wrk(6)` 高于原厂 `root(8)` 导致饿死 UI 与 MAIN 误踢 | 原厂 NORTi `TPRI_MAX=8`。进入 FXP 时内核把 `root` 提权至 `FXP_PRIO_UI = 6`；插件后台计算任务使用 `FXP_PRIO_BG = 8`，I/O 用 `7`，音频可用 `4/5` | 后台重计算可被 UI 随时抢占，绝不卡死 |
| **MAIN 心跳看门狗** | 无论 RX/TX 超过 1.5 s 无心跳即 `fxp_guard_trip()` 强踢回原厂 | MAIN 仅在 **TX 或 CW 发射态**监控 1.5 s 心跳超限断发（硬件 PA 保险丝）；RX 态永不强踢 | 长译码或调试断点不再被误踢 |
| **显示与绘图** | 固件内置 3,000 行声明式控件引擎 (`fxp_host_core`) | 控件树彻底移出固件；内核仅管 `L5_A / L5_B` 真双缓冲 `gfx.acquire_back` / `gfx.present`（内置 VSync 守卫 + `DSB` + 色键关闭）+ 无状态绘图/字库/双线性缩放 | `stage2` Flash 大幅瘦身；零控件闪屏；渲染策略全归插件 |
| **时间同步** | 每次 `get_time_sync()` 无锁调原厂 GPIO bit-bang RTC | `k->pump()` 单点每 >=50 ms 锚定 RTC，经 `utc_seq` **Seqlock** 发布；`k->time.get_utc_sync()` 任意线程无锁可重入 | 音频/后台线程可随时亚毫秒打标 |
| **音频模型** | 固件 `fxp-aud` 强制回调 `on_audio_rx`/`on_audio_tx` | Plane 0 仍负责 DMA 收发与递增计数，并通过 `rx_enable(..., flgid, bit)` / `tx_start(..., flgid, bit)` 唤醒插件自建任务或轮询 `rx_read()` / `tx_write()` | 无音频插件零任务开销；音频插件可自由选线程或轮询模型 |
| **存储模型** | 固件 `fxp-io` 线程 + 沙箱前缀 + ADIF 索引 | 薄封装原厂 FatFs 仅加内核互斥锁 `fs_semid`，接收完整路径 `I:\FTX-1\...`；`async`/ADIF 可在插件侧轻松实现 | 无额外消息邮箱往返与队列阻塞 |
| **插件入口** | 7 个分散回调 + `.fxp_ui` 二进制段 | 单一线性入口 `int plugin_main(const struct fxp_v2_ctx *k)`，自己掌控主循环，退出时自己收尾后 `return 0` | 线性逻辑清晰易写，取消 `ui.json` 打包强制依赖 |

---

## 2. 硬件内存布局与可用区间 `k->mem[]`

进入插件前，内核已根据 `manifest.code_size + manifest.bss_size` 弹性映射 `0x60100000` 处的 4 KiB L2 页表（最小 64 KiB，最大 384 KiB），并通过 `k->mem[0..k->mem_count-1]` 交付最多 3 块高带宽 **Write-Back Cached** 空闲内存：

| `flags` | 物理地址范围 | 典型容量 | 特性与建议用途 |
| :--- | :--- | :--- | :--- |
| `FXP_MEM_MAIN_VRAM` | `0x60100000 + code_slot .. 0x60216FFF` | `708–1028 KiB` | 主大块连续 WB-Cached RAM（SSTV 图像帧、FT8 音频环、译码栈） |
| `FXP_MEM_EXTRA_VRAM` | `0x600BC000 .. 0x600FFFFF` | `272 KiB` | 回收的 `L4-A` 尾部 WB-Cached RAM（原 `SHADOW_STRIP` 已并入解放） |
| `FXP_MEM_FAST_SRAM` | 从原厂 `app_pool` 整块切出 | `208 KiB` | 零等待内部高速 WB SRAM（DSP 系数表、热状态、高实时音频任务栈） |

> 另：`0x60000000..0x600BAFFF`（`L5_FB_A`）与 `0x60232800..0x602EDFFF`（`L5_FB_B`）由双缓冲 `gfx.acquire_back()` / `gfx.present()` 独占管理；`0x60217000..0x602327FF` 为 Plane 0 RSPI4 音频 DMA 环。

---

## 3. NORTi RTOS 优先级与线程约定

Stock DISPLAY NORTi 内核最大优先级数为 **`TPRI_MAX = 8`**（数字越小优先级越高）：

```c
enum fxp_task_prio {
    FXP_PRIO_AUDIO = 4, /* 插件自建音频收发任务 */
    FXP_PRIO_HIGH  = 5, /* 高优先级实时辅助 */
    FXP_PRIO_UI    = 6, /* plugin_main(k) 所处的 root 任务上下文 */
    FXP_PRIO_IO    = 7, /* 异步 SD 写盘任务 */
    FXP_PRIO_BG    = 8, /* FT8 LDPC/DSP 等重计算后台任务 */
};
```

**注意事项**：
1. 后台重计算任务请使用 **`FXP_PRIO_BG` (8)**，并可适时调用 `k->rtos.yield()` / `delay_ms(1)`；UI 循环运行在 `6`，随时可以抢占后台任务，触控不卡顿。
2. 栈空间由插件从 `k->mem[]` 自行划出并通过 `stack_mem` / `stack_bytes` 传入 `task_create`（例：FT8 给 `32 KiB`，SPECTRUM 给 `16 KiB`）。
3. 退出 `plugin_main()` 前，插件应置位退出标志、发 Flag 唤醒子线程并调用 `k->rtos.task_join(handle, timeout_ms)` 等待子线程返回后，再返回 `0`。

---

## 4. 插件迁移对照表（V1.1 → V2.0）

### 4.1 入口与打包
- 删除 `ui.json` 依赖与 `FXP_DEFINE_UI_SCHEMA(...)`。
- 入口宏改为：`FXP_DECLARE_PLUGIN(my_plugin_main);`，原型 `static int my_plugin_main(const struct fxp_v2_ctx *k)`。
- 打包命令改为：
  `python -B fxp/tools/fxp_pack.py pack --elf my.elf --manifest manifest.json -o MY.FXP`
  （`manifest.json` 仅需 `id`, `title`, `author`, `version`, `summary`, `category`）。
- 若需动态内存池，链接 `outputs/fxp-v2.0/sdk/libfxp_tlsf.a`（头文件 `#include "fxp_tlsf.h"`）。

### 4.2 API 映射速查
| V1.1 API | V2.0 替代 |
| :--- | :--- |
| `H->sys.mem_alloc(...)` | 插件直接用 `k->mem[]` 或自行实例化 `fxp_tlsf_init` / `fxp_tlsf_add_region` |
| `H->sys.worker_submit(cb, fn, arg)` | `k->rtos.task_create(fn, arg, stack, stack_bytes, FXP_PRIO_BG, "name")`（长驻或按次创建 + `task_join`） |
| `H->sys.get_time_sync(&ts)` | `k->time.get_utc_sync(&ts)`（全线程无锁可重入） |
| `H->sys.now_ms()` / `now_us()` | `k->time.now_ms()` / `k->time.now_us()` |
| `on_tick` + `on_event` | 在 `plugin_main` 主循环内调用 `k->pump()` 并 `while (k->input.poll(&ev))` |
| `on_render` + `ui.invalidate_rect` | `k->gfx.acquire_back(&fb, 1)` → 直接用 `k->gfx.*` 画到 `&fb.surf` → `k->gfx.present()` |
| `on_audio_rx` 回调 | `k->audio.rx_enable(1, flgid, bit)` + 自建音频/译码线程 `flg_wait` 后 `k->audio.rx_read(...)` |
| `on_audio_tx` 拉流回调 | `k->audio.tx_start(&p, flgid, bit)` + 写满可用空间 `k->audio.tx_write(pcm, n)` → 结束调 `k->audio.tx_end()` |
| `H->storage.fopen("macros.txt", ...)` | `k->fs.fopen("I:\\FTX-1\\PLUGINS\\DATA\\<id>\\macros.txt", ...)`（完整 SD 路径，线程安全） |
| `H->radio.*` / `H->swr.*` / `H->dsp.*` | `k->radio.*`（含 SWR）/ `k->dsp.*`（签名基本保持一致） |

---

## 5. 各插件迁移建议路线

1. **`SWR.FXP`（最简）**：约 300 行改造，无后台线程，只需在主循环调 `k->pump()`、`k->radio.swr_poll()`，用 `k->gfx.*` 画网格与曲线即可。
2. **`CW.FXP`**：自建 `FXP_PRIO_AUDIO` (4) 或 `FXP_PRIO_BG` (8) 线程 `flg_wait` 喂 `cw_skimmer` 音频块；主循环画瀑布图与 2 行译码区，软键盘可直接内联几十行触控网格实现。
3. **`FT8.FXP`**：**最大受益者**——直接从 `k->mem[0]` 分配 `32 KiB` 栈给 `FXP_PRIO_BG` (8) 3-pass 译码线程（再也不用微切片让片规避 8 KiB 栈与 1.5 s 误踢），并用 `k->time.get_utc_sync()` 在音频线程精确打标。
4. **`SSTV.FXP`**：直接把 `k->mem[0]` 连续大区分配给 PD290 图像帧缓冲与编码样本缓冲，无需碎片管理，异步 BMP 存盘开一个 `FXP_PRIO_IO` (7) 线程即可。
