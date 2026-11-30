# FXP v1.1 插件平台全新架构升级规划书（零包袱重构版，面向 SSTV 与高吞吐富媒体插件）

> **设计前提**：本次升级 **明确不考虑与 v1.0 二进制/ABI 的向前向后兼容，不背历史包袱**。所有旧版 `.FXP` 与内部插件均将按新版 SDK 重新编译，彻底清理 v1.0 为绕过原厂限制与保守移植留下的妥协设计。  
> **硬件底座**：FTX-1 DISPLAY 侧 Renesas RZ/A1H（ARM Cortex-A9 + NEON / VFPv3-D32 + VDC5 5 层显示控制器 + DMAC）与 MAIN 侧无线电核，通过 `fxp_link` 双核高速链路协同。

---

## 1. 破局思路：在 v1.1 中彻底清退的 6 项 v1.0 历史包袱

v1.0 成功验证了“劫持 Layer 5 + 回收 L3/L4-A 显存 + 外挂 NORTi `fxp-io` 任务”在实机上的安全性，但其核心架构仍绑定在单线程轮询、色键绕过、粗粒度页表和只进不出内存池上。对 `SSTV.FXP`（20 Hz 双画布、6 模式全浮点编解码、512 点实时 FFT、高分辨率 BMP 读写与 2 分钟连续发信）而言，继续做兼容性补丁已触及性能天花板。

v1.1 直接重塑宿主架构与原生 SDK，彻底废除以下历史设计：

| 废除的 v1.0 历史包袱 | 根因与实测瓶颈（源码定位） | v1.1 零包袱全新方案 | 对 `SSTV.FXP` 的核心解放 |
| :--- | :--- | :--- | :--- |
| **1. `lcd-ui` 单任务串行耦合** | UI 渲染、音频解码、TX 喂流、SD 等待全挤在 `fxp_ui_worker()`（`fxp_display.c:1572-1682`），任何一环卡顿直接拖垮其余所有链路 | **`fxp-dsp` + `fxp-ui` + `fxp-io` 三任务解耦架构** + 音频拉流回调 `on_audio_tx()` | SD 存盘与 UI 全屏缩放 **零阻塞** 音频接收；126s PD120 发送不再依赖 16 ms UI tick 节奏 |
| **2. Layer 5 `0x0000` 色键与全屏强序盲刷** | 为规避色键穿透被迫逐像素 `nonkey()`（`0x0821`），且每次 `dirty_ui` 清屏并整屏强序写 `750 KiB` VRAM（`fxp_host_core.c:2213-2264`） | **接管期间关闭 VDC5 Layer 5 色键** + WB-Cached 影子合成分层 + 脏矩形 DMAC/NEON 突发同步 | 单帧写 VRAM 流量直降 **90%+**；`0x0000` 原生纯黑合法；消灭 `nonkey()` 判零分支 |
| **3. 宿主缩放逐像素软件除法与冗余画布** | `fxp_gfx_blit_rgb565()` 内循环逐像素做 2 次整数除法（`fxp_gfx.c:214-228`），迫使 SSTV 自建 `448×352` 副画布并自写缩放 | **Direct Canvas + 宿主 NEON 双线性直出**：去掉除法，插件直接绑定 `320×240` 源图由宿主硬件/NEON 放大至主视口/全屏 | 砍掉 `315 KiB` `view_canvas` 内存占用，免除插件侧二次拷贝与全屏重渲染 |
| **4. 1 MiB Section 粗粒度 MMU 切换与只增内存池** | `FXP_MMU_601_ADDR`（`fxp_display.c:45, 1391`）一次改写整 1 MiB 段，白白浪费 `366 KiB` 已回收显存；只进不出池无法释放临时缓冲 | **L2 二级 4 KiB/64 KiB 页表**解锁完整 `1,388 KiB` 连续 WB-Cached 内存（扣除 256K 代码槽后剩 **`1,132 KiB`**），配 **TLSF 动态堆 (`mem_alloc`/`mem_free`)** | 峰值占池从 `714K/768K (90.8%)` 降至 `~398K/1132K (35%)`，充裕解锁 **PD290 (`800×616`)** |
| **5. `fxp_vfp_call` 仅保 `d0–d15` 且碎片化进出** | 封堵 NEON `d16–d31`（`fxp_display_hooks.S:108-140`），且单帧内按事件反复进出；所有插件各自重复打包数学与图像处理代码 | **原生 `-mfpu=neon`（全 `d0–d31`）ABI** + 平台常驻 **NEON 共享 DSP/图像库**（`host->dsp` / `host->gfx`） | 63-tap FIR / FFT / YCbCr↔RGB / 双线性缩放 **3×~4× 提速**，`SSTV.FXP` 代码体积减半 |
| **6. 采样率猜测与轮询截断型 SD I/O** | 插件靠 `classify_words()` 猜通道，满队丢包还不计 `rx_total_samples`（`fxp_display.c:1803`）；`io_call` 轮询 `dly_tsk(1)` 且目录截断 48 条 | 宿主直接输出标准化 **16 kHz 单声道流 + 严格单调序列号**；`fxp-io` 事件唤醒 + `16 KiB` 写聚合 + 异步队列 + 无限分页枚举 | 消灭图像丢包错行撕裂；去除 `classify_words()` 冷启动失锁窗口；无限文件数量 |

---

## 2. 六大全新架构支柱（ARCH-01 ~ ARCH-06）

### ARCH-01 `[P0]` 三任务解耦实时架构（`fxp-dsp` / `fxp-ui` / `fxp-io`）

彻底打破 v1.0 把所有插件回调塞进原厂 `lcd-ui` 单循环的模型，在 NORTi RTOS 内构建三个职责单一、通过无锁环形队列和 RTOS 事件标志协同的任务层：

```
  [音频中断 / DMA] ──(wup / set_flg)──▶ [fxp-dsp 任务 | 优先级 4 | 独享 NEON d0-d32]
                                              │  on_audio_rx() -> 解调写入 rx_img / fft_bins
                                              │  on_audio_tx() -> 直接响应 TX DMA 缺帧拉取
                                              ▼ (无锁原子版本号 / 双缓冲交换)
  [触摸 / 键 / 编码器] ───────────────▶ [fxp-ui  任务 | 优先级 5 | VSync/脏域驱动]
                                              │  控件状态、脏矩形标记、NEON 合成同步 -> VDC5 L5
                                              │  触发 async I/O 请求 (非阻塞投递队列)
                                              ▼ (NORTi 事件标志零延迟唤醒)
                                        [fxp-io  任务 | 优先级 6 | 16 KiB FAT 聚合缓冲]
                                              │  后台读写、原子 rename、目录分页枚举
                                              └─ 完成后向 fxp-ui 投递 FXP_EV_IO_DONE
```

1. **高优先级 `fxp-dsp` 实时音频任务**：
   - RX 捕获与 TX 发送不再等待 16 ms UI 轮询；音频 DMA 完成即置位 NORTi 事件标志秒级唤醒 `fxp-dsp`。
   - **TX 由推改拉（Pull Model）**：废除插件在 `on_tick()` 中盲查 `tx_queued()` 再喂帧的机制，改为平台提供周期性实时回调 `on_audio_tx(int16_t *pcm_out, size_t samples, uint32_t tx_sample_pos)`，TX 环空位一出立即精确按需合成，彻底消除发送抖动。
   - **线程安全契约**：插件在 `fxp-dsp` 与 `fxp-ui` 之间通过宿主提供的原子原语或图像帧版本号（如 `ui.canvas_swap(id, buf_ptr)` / `atomic_store`）传递扫描线与频谱块，严禁在实时音频上下文直接调用 FatFs 或 UI 绘制。
2. **中优先级 `fxp-ui` 交互渲染任务**：
   - 仅处理输入事件、逻辑定时器与界面合成。哪怕后台正在落盘 1 MB 高清图，主界面帧率依然丝滑锁定 30~60 fps。
3. **低优先级 `fxp-io` 异步存储任务**：
   - 废除 `io_call()` 中每 1 ms 轮询一次的 `dly_tsk(1)` 循环（`fxp_display.c:931-943`），改用 NORTi 事件标志等待与唤醒，消除每次文件操作 `0~1 ms` 节拍浪费。

---

### ARCH-02 `[P0]` 硬件直通显存管线（关闭 L5 色键 + WB 合成 + 脏矩形 DMAC/NEON + Direct Canvas）

1. **接管期硬件关闭 VDC5 Layer 5 色键（Retire `nonkey()`）**：
   - v1.0 全屏模式明明已经盖住整屏，却因未关硬件色键导致插件与宿主所有绘制函数必须逐像素把纯黑 `0x0000` 替换成发灰的 `0x0821`（`nonkey_565`），且无法使用高性能行块拷贝。
   - **v1.1 方案**：`enter_fxp_mode()` 时保存并关闭 VDC5 Layer 5 的 Chroma-Key 控制位，`exit_fxp_mode()` 恢复原值。此后全平台可直接使用真黑 `0x0000` 与 128-bit NEON 块传输。
2. **WB-Cached 影子帧缓冲 + 脏矩形 DMAC/NEON 突发呈现**：
   - 在扩展后的 VRAM 池中分配 1 份 `800×480×2 = 750 KiB`（或分区局部缓冲）作为 **WB-Cached 合成面**，所有 UI 文字、列表、按钮、Canvas 都在全速 L1 Cache 中合成完毕；
   - 通过维护脏矩形边界（`dirty_rect`），`fxp_present_l5()` 仅对脏区域执行 **D-Cache Clean（按 32 B Cache Line 对齐）+ RZ/A1H DMAC 2D 传输或 NEON `VLD1.16/VST1.16` 突发写入** 到目标 `L5_FB_A`/`L5_FB_B`（同时评估将 `L5_FB` 页表属性从 Strongly-Ordered 调整为 Write-Combine / Normal Non-Cacheable 以释放总线写缓冲吞吐）。
   - **单一 Canvas 局部更新快速路径**：当仅 `canvas_invalidate_rect(id, x, y, w, h)` 触发而无其他控件或顶部状态变化时，跳过清屏和整页重绘，直接将该 Canvas 的新条带（例如 SSTV 新解出的 2~4 行扫描线或频谱瀑布图）合成提交，传输数据量下降 **95% 以上**。
3. **Direct Canvas 原生硬件级缩放（消除冗余副画布与除法）**：
   - `fxp_gfx_blit_rgb565()` 彻底重写为 `16.16` 定点步进与 NEON 矢量化实现，严禁内循环出现任何整数除法指令。
   - `ui.canvas_config()` 原生支持属性标志 `FXP_CANVAS_SCALE_BILINEAR` 与 `FXP_CANVAS_FIT_ASPECT`：
     - `SSTV.FXP` 只需保留源尺寸 `320×240` 的 `rx_img` / `tx_img` 缓冲并直接绑定给 `W_VIEW_CANVAS`、`W_PREVIEW_CANVAS`、`W_FULL_CANVAS`；
     - 由宿主图形引擎在合成时直接做 NEON 双线性缩放与叠加行光标/角标，**当场替 SSTV 省去 `448×352` 副画布（`315,392 B` RAM）和一轮整图内存拷贝**！

---

### ARCH-03 `[P0]` 细粒度二级 L2 页表与动态堆内存架构（解锁 `>1.1 MiB` 连续高带宽 RAM）

彻底抛弃 `FXP_MMU_601_ADDR` 仅改写 1 MiB Section 的粗暴做法，针对 `0x60000000..0x602FFFFF`（共 3 个 1 MiB Section）静态分配 **3 张 1 KiB 二级粗页表（L2 Coarse Page Table，总占用仅 3 KiB SRAM）**，实现 4 KiB / 64 KiB 级精确权限与缓存划分：

| 物理地址区间 | 大小 | 映射用途 | v1.1 MMU 缓存属性 | 说明与对比 |
| :--- | :--- | :--- | :--- | :--- |
| `0x60000000..0x600BAFFF` | `748 KiB` | `L5_FB_A` 前/后帧缓冲 | Device / Write-Combine | 保持原厂 VDC5 扫描安全 |
| **`0x600BC000..0x600FFFFF`** | **`272 KiB`** | **系统影子缓冲 / 共享池扩展区** | **WB-Cached Normal** | **v1.0 完全闲置，v1.1 彻底唤醒** |
| `0x60100000..0x6013FFFF` | `256 KiB` | 插件可执行代码槽（RX） | WB-Cached Executable | 可按需扩至 `384 KiB`，若共享 DSP 库驻留宿主则 256K 绰绰有余 |
| **`0x60140000..0x60216FFF`** | **`860 KiB`** | **统一插件主动态堆 (`HEAP_VRAM`)** | **WB-Cached Normal** | 比 v1.0 的 `768 KiB` 增加连续主池，加上 `272 KiB` 区共 **`1,132 KiB`** |
| `0x60217000..0x602327FF` | `109.75 KiB` | `AD` 音频 DMA 环（扩容后可对齐调优） | Strongly-Ordered / Non-Cache | 外设音频 DMA 严格一致性隔离 |
| `0x60232800..0x602EDFFF` | `750 KiB` | `L5_FB_B` 前/后帧缓冲 | Device / Write-Combine | 与 `L5_FB_A` 配对无撕裂翻页 |
| `0x602EE000..0x603A97FF` | `750 KiB` | `L4_B` 原厂背景隔离坑 | Strongly-Ordered | 与 v1.0 一致隔离原厂后台写 |

同时在内存分配层面**废除只进不出的 Bump Allocator**（`fxp_host_core.c` 旧设计）：
- 引入轻量级 **TLSF（Two-Level Segregated Fit）或双向链表 `mem_alloc(size, align, flags)` / `mem_free(ptr)` + `mem_realloc()`**，总实现代码 `< 1.5 KiB`、分配释放 $O(1)$ 确定性耗时；
- 增加 `FXP_MEM_SRAM_FAST`（224 KiB 热状态/DSP 状态）与 `FXP_MEM_VRAM_HEAP`（`860~1132 KiB` 图像/大文件缓存）双池自由申请释放。SSTV 在解码大图、生成相册多缩略图或切换 **PD290 (`800×616` ≈ `985 KiB`)** 模式时可按需申请与立即归还临时内存。

---

### ARCH-04 `[P0]` 原生 Cortex-A9 NEON（`d0–d31`）执行环境与平台常驻计算原语

1. **工具链与 ABI 全面升级为原生 `-mfpu=neon`**：
   - 将所有插件与宿主 DSP 编译选项统一升格为 `-mcpu=cortex_a9 -mfpu=neon -mfloat-abi=hard`（或统一全兼容硬件浮点 ABI `softfp`/`hard` 与完整 `d0–d31` 保存）。
   - `fxp-dsp` 任务启动时一次性开启并独占保存全部 **`{d0–d31}` + `FPSCR` + `FPEXC`** 上下文，进入插件 `on_audio_rx`/`on_audio_tx` 时 **零 `fxp_vfp_call` 进出包装开销**。
   - `fxp-ui` 任务的单次循环合并为单入口守卫（完整保存 `vpush {d0-d15}` + `vpush {d16-d31}`）。
2. **平台常驻 NEON 共享算子库（`host->dsp` & `host->gfx`）**：
   - v1.0 每个插件（`FT8.FXP`、`CW.FXP`、`SSTV.FXP`）各自重复静态链接一套 FFT、三角函数近似、色彩转换与缩放代码，浪费宝贵的代码槽与开发调试精力。
   - v1.1 由平台侧一次性提供经过 Cortex-A9 NEON 流水线调优的常驻算子表：
     - **DSP 算子 (`host->dsp`)**：`fft_real_f32(N=256/512/1024/2048)`、`fir_f32`、`biquad_f32`、`atan2_v4f32`、`nco_mix_f32`、`hann_window_f32`、`waterfall_map_u8`；
     - **图像算子 (`host->gfx`)**：`ycbcr_to_rgb565_row`、`rgb565_to_ycbcr_row`、`rgb888_to_rgb565_row`、`rgb565_to_bgr888_row`、`scale_bilinear_rgb565`、`scale_bilinear_rgb888`、`blend_overlay_rgb565`。
   - **直接收益**：SSTV 的 63-tap 解析带通 FIR、基带正交鉴频、512 点瀑布图 FFT 与双线性缩放获得 **3×~4× 计算吞吐提升**，同时 `SSTV.FXP` 代码段可从 `65.3 KiB` 缩减至约 `30~38 KiB`。

---

### ARCH-05 `[P1]` 标准化音频链路、无歧义序列号与真射频硬件控制

1. **宿主管线输出严格标准化的 16 kHz 单声道音频**：
   - 废除插件侧猜测硬件字奇偶通道的启发式逻辑（彻底删除 `sstv_app.c` 的 `classify_words()`），统一由 HAL 捕获端完成字对齐与抽取/校准，向所有插件稳定投递标准 `16000 Hz mono int16_t`。
2. **绝对单调递增样本时钟与深度防抖动缓冲**：
   - 强制要求 `fxp_audio_capture()` **无条件递增 `DS->rx_total_samples += count`**，无论 `rx_slots` 是否发生溢出丢包；同时记录并向插件暴露 `rx_dropped_samples`、`tx_underruns` 及准确采样率。
   - 将 RX 音频环由 `8` 槽（~300 ms）扩容到 `24~32` 槽（`~1.0–1.5 s`），TX 环由 `8` 槽（400 ms）扩容到 `16` 槽（`800 ms`），保障任何模式下不丢帧、不断音。
3. **射频链路控制完整实装**：
   - 在 `fxp_link.h` 与 `fxp_main.c` 补齐 `FXP_OP_SET_FILTER`、`FXP_OP_SET_RF_POWER`、`FXP_OP_GET_ALC_SWR` 等控制与状态遥测报文，使 `host->radio.set_filter_hz(2700)` 在 SSTV 一键 QSY（`14.230 MHz USB` 等）时真正把 MAIN 接收通带展宽到 2.7 kHz，并在发射期间向 UI 实时反馈 ALC/功率与驻波保护状态。

---

### ARCH-06 `[P1]` 一体化原生 v1.1 SDK 设计、富交互控件与测试基建

1. **干净统一的 `struct fxp_host_api`（`FXP_ABI_VERSION = 0x0101`，无任何 `_v11` 后缀）**：

```c
/* fxp/include/fxp_sdk.h — FXP v1.1 原生统一服务表（示意蓝图） */
struct fxp_host_api {
    uint32_t abi_version;   /* 0x01010000 */
    uint32_t struct_size;

    /* 1. 系统与动态内存管理 */
    struct {
        void    *(*mem_alloc)(size_t bytes, size_t align, uint32_t pool_flags);
        void     (*mem_free)(void *ptr);
        size_t   (*mem_avail)(uint32_t pool_flags);
        uint32_t (*now_ms)(void);
        uint32_t (*now_us)(void);
        int      (*get_utc)(struct fxp_datetime *out);
        void     (*log)(uint8_t level, const char *msg);
        void     (*request_exit)(void);
    } sys;

    /* 2. 射频与 CAT/链路控制（含真正生效的滤波带宽与真实状态上报） */
    struct {
        void (*get_state)(struct fxp_radio_state *out);
        int  (*set_freq_hz)(uint8_t vfo, uint64_t hz);
        int  (*set_mode)(uint8_t vfo, uint8_t mode);
        int  (*set_filter_hz)(uint16_t hz);
    } radio;

    /* 3. 实时标准化音频引擎（rx_total_samples 严格单调 + TX 拉流模式） */
    struct {
        void (*rx_enable)(int en);
        void (*get_stream_info)(struct fxp_audio_info *out); /* sr, ch, rx_drops, tx_underruns */
        int  (*tx_available)(void);
        int  (*tx_start)(uint32_t max_lease_ms);             /* 触发周期性 on_audio_tx 拉取 */
        void (*tx_stop)(int abort_immediate);                /* 0=排空优雅停播, 1=急停 */
        int  (*tx_fault)(void);
    } audio;

    /* 4. 硬件输入 */
    struct {
        void (*set_dial_mode)(uint8_t dial_id, uint8_t route_mode);
        void (*set_key_passthrough)(uint32_t mask);
        void (*show_hud)(const char *label, const char *val, uint32_t duration_ms);
    } input;

    /* 5. 原生 UI、脏矩形画布与动态交互 */
    struct {
        int      (*push_page)(uint16_t page_id);
        int      (*pop_page)(void);
        uint16_t (*current_page)(void);
        void     (*set_int)(uint16_t state_id, int32_t v);
        void     (*set_str)(uint16_t state_id, const char *s);
        int      (*set_softkey)(uint16_t page_id, uint8_t slot, const char *label, uint8_t style);
        void     (*list_clear)(uint16_t widget_id);
        int      (*list_append)(uint16_t widget_id, const char *text, uint16_t fg_rgb565);
        int      (*list_set_view)(uint16_t widget_id, int16_t scroll, int16_t selected);
        int      (*canvas_bind)(uint16_t widget_id, void *pixels, uint16_t w, uint16_t h,
                                uint8_t fmt, uint32_t flags); /* OPAQUE | BILINEAR | FIT_ASPECT */
        void     (*canvas_invalidate_rect)(uint16_t widget_id, int16_t x, int16_t y, int16_t w, int16_t h);
        void     (*toast)(const char *msg, uint32_t duration_ms);
        void     (*open_confirm)(uint16_t ev_id, const char *title, const char *body);
        void     (*open_keyboard)(uint16_t ev_id, const char *title, const char *init_txt, size_t max_len);
        void     (*open_file_picker)(uint16_t ev_id, const char *sub_dir, const char *ext_filter,
                                     void (*on_highlight)(const char *fname, void *user), void *user);
    } ui;

    /* 6. 平台常驻 NEON 图像处理原语（host->gfx） */
    struct {
        void (*scale_bilinear_rgb565)(const uint16_t *src, int sw, int sh,
                                      uint16_t *dst, int dw, int dh);
        void (*ycbcr_to_rgb565)(const uint8_t *y, const uint8_t *cb, const uint8_t *cr,
                                uint16_t *dst_565, uint32_t count);
        void (*rgb565_to_ycbcr)(const uint16_t *src_565, uint8_t *y, uint8_t *cb, uint8_t *cr,
                                uint32_t count);
        void (*rgb565_to_bgr888)(const uint16_t *src_565, uint8_t *dst_bgr, uint32_t count);
        void (*rgb888_to_rgb565)(const uint8_t *src_rgb, uint16_t *dst_565, uint32_t count);
    } gfx;

    /* 7. 平台常驻 NEON 信号处理原语（host->dsp） */
    struct {
        void  (*fft_real_f32)(const float *in_time, float *out_mag_sq, uint16_t n_fft);
        void  (*fir_f32)(const float *x, const float *taps, float *y, uint32_t n_samp, uint32_t n_taps);
        float (*atan2f_fast)(float y, float x);
        void  (*atan2_vec_f32)(const float *q, const float *i, float *angle_out, uint32_t n);
    } dsp;

    /* 8. 异步聚合 SD 存储原语（无限分页枚举 + 原子落盘 + 后台任务） */
    struct {
        fxp_file_t *(*fopen)(const char *rel_path, const char *mode);
        size_t      (*fread)(void *ptr, size_t bytes, fxp_file_t *f);
        size_t      (*fwrite)(const void *ptr, size_t bytes, fxp_file_t *f);
        int         (*fclose)(fxp_file_t *f);
        int         (*remove)(const char *rel_path);
        int         (*rename)(const char *old_rel, const char *new_rel);
        int         (*mkdir)(const char *rel_dir);
        int         (*stat)(const char *rel_path, struct fxp_file_stat *out);
        int         (*dir_list)(const char *rel_dir, const char *ext_filter,
                                fxp_dir_cb cb, void *user); /* 流式分页无 48 条限制 */
        int         (*write_file_async)(uint16_t cb_ev_id, const char *rel_path,
                                        const void *data, size_t bytes, uint8_t atomic);
        int         (*config_load)(void *buf, size_t bytes, uint32_t schema_ver);
        int         (*config_save)(const void *buf, size_t bytes, uint32_t schema_ver);
        int         (*qso_log_append)(const struct fxp_qso_record *rec);
        int         (*qso_is_worked)(const char *callsign, uint64_t freq_hz, const char *mode);
    } storage;

    /* 9. SWR 引擎与硬件性能观测 */
    struct {
        int (*open)(uint8_t span_idx);
        int (*start)(uint8_t span_idx);
        int (*stop)(void);
        int (*close)(void);
        int (*poll)(struct fxp_swr_status *out);
    } swr;

    struct {
        void (*get_stats)(struct fxp_perf_stats *out); /* ui_render_us, dsp_cb_us, io_queue_depth... */
    } perf;
};
```

2. **增强型 PC 模拟器 (`sim_harness.c`)**：
   - 修复当前 `sim_push_pcm()` 每次传 `first_sample = 0` 的缺陷，严格按硬件逻辑累加 `G.rx_total_samples`；
   - 模拟三任务并发调度与异步 `FXP_EV_IO_DONE` 延迟模型，新增 `sim_inject_rx_gap(samples)` 与帧耗时回归检查，确保在 PC 侧即可稳定回归测试 `fxp-dsp` 与 `fxp-ui` 的竞态安全性与拥塞恢复精度。

---

## 3. `SSTV.FXP` 在 v1.1 全新平台下的能力跃升对照

| 指标维度 | 当前 v1.0 平台实际表现 | 迁入 v1.1 全新平台后表现 | 核心驱动架构 |
| :--- | :--- | :--- | :--- |
| **图像画布占池 (`DMA+BULK`)** | `713,920 / 786,432 B` (**90.8%**) | **`~398,528 / 1,159,168 B` (~34%)** | **ARCH-02** Direct Canvas 省 315K + **ARCH-03** L2 页表扩容至 `1.1+ MiB` |
| **高分辨率模式支撑** | 仅限 `320×240/256`（6 模式） | **无缝解锁 PD160/PD180/PD240/PD290 (`800×616`)** 及图库多图缩略图网格 | **ARCH-03** L2 大池 + TLSF `mem_alloc/free` |
| **单帧 UI 渲染开销** | 整屏强序写 `~768 KiB` + 色键过滤 | **脏矩形局部 DMAC/NEON 同步 `< 3 ms/frame`**，纯黑零色键 | **ARCH-02** 硬件关色键 + 影子局部合成 + 零除法缩放 |
| **RX 自动存盘对音频影响** | `240~600 ms` 同步阻塞（连发图高风险漏帧） | **`write_file_async` `< 2 ms` 主线开销 + `0` 音频阻塞** | **ARCH-01** 三任务解耦 + **ARCH-02/06** 异步 `16 KiB` 聚合 I/O |
| **DSP 信号处理算力** | 标量 VFPv3-D16 + 每包开关上下文 | **128-bit NEON (`d0–d31`) 常驻 `fxp-dsp`**，算力 **3×~4×** | **ARCH-04** 全 NEON 上下文 + 平台共享 DSP 算子 |
| **丢包断帧与发信稳定性** | 满队不计序号、UI tick 喂 TX（`400 ms` 缓冲） | 严格单调序号 + `~1.5 s` RX 环 + **DMA 中断直驱 `on_audio_tx()`** | **ARCH-01** 拉流回调 + **ARCH-05** 音频标准化 |
| **插件包体积与研发效率** | `65,372 B`（内置全部 FFT/FIR/色彩/缩放代码） | 预计 **`~32–38 KiB`**（DSP/GFX 复用平台 NEON 原语） | **ARCH-04** 共享原生计算/图形库 |

---

## 4. 平台研发推进里程碑与量化验收门禁

### 4.1 推荐三阶段开发计划（全新重构，约 3 个迭代）

1. **M1：内存重构与多任务音频底座（地基阶段）**
   - 实现 `0x60000000..0x602FFFFF` 静态 3 张 L2 二级页表切换、TLSF 动态堆 `mem_alloc/mem_free`；
   - 建立 `fxp-dsp`（高优独占 NEON）、`fxp-ui`、`fxp-io`（事件标志唤醒）三任务框架；
   - 落地 `fxp_audio_capture` 严格单调 `rx_total_samples`、`on_audio_tx()` 拉流与 `radio.set_filter_hz` 链路指令。
2. **M2：无色键硬加速显示管线与异步存储（提速阶段）**
   - 实测接入 VDC5 Layer 5 色键关闭/恢复，落地 WB-Cached 影子帧缓冲、脏矩形裁剪、DMAC/NEON 局部拷贝与 `FXP_CANVAS_SCALE_BILINEAR`；
   - 实现 `fxp-io` `16 KiB` 写聚合、无限分页 `dir_list`、`rename`/`mkdir`/`stat` 与 `write_file_async` + `FXP_EV_IO_DONE`；
   - 上线 `host->gfx` 与 `host->dsp` 常驻 NEON 原语表及 `perf.get_stats()`。
3. **M3：新 SDK 切换与全插件重编压测（交付阶段）**
   - 用全新无 `_v11` 冗余的 `fxp_sdk.h` 重编 `CW.FXP`、`FT8.FXP`、`SPECTRUM.FXP`、`SWR.FXP` 与 `SSTV.FXP`；
   - 同步升级 `sim_harness.c` 与 Unicorn VM 回归套件，在实机执行高负载压力测试。

### 4.2 上线验收硬性指标（KPI Gate）

- [ ] **Unicorn VM 安全隔离门禁**：L2 页表切换与退回原厂（`exit_fxp_mode()`）连续往返 `20` 次，`L5_FB`、VDC5 Layer 5 色键恢复、`L4-B` 隔离金丝雀与 `AD` 音频 DMA 零踩踏。
- [ ] **渲染效率**：仅刷新 SSTV 瀑布图与扫描线时，单帧总 CPU + 传输耗时 **`<= 3.0 ms`**；`fxp_gfx_blit_rgb565` 零整数除法指令。
- [ ] **并发与异步存盘**：连续解调 Robot 36 帧流的同时后台异步保存 `RX_0001.BMP` 及切换至全屏预览，`rx_dropped_samples == 0`。
- [ ] **长时高稳发射**：连续发射 PD120（`126 s`）或 PD180（`187 s`）期间，主/副屏幕同时切换菜单操作，`tx_underruns == 0`。
- [ ] **容量与目录上限**：`sys.mem_avail(FXP_MEM_VRAM_HEAP) >= 1,100 KiB`；`@root/SSTV/` 存在 `>= 256` 张 BMP 时枚举无截断。
