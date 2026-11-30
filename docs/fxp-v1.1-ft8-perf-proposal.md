# FXP v1.1 平台架构重构与 FT8 高性能升级需求规范

> **目标版本**：FXP v1.1（`FXP_ABI_VERSION = 0x0101u`，基于 `DISPLAY V01-10` + `MAIN V01-13`）  
> **演进定位**：**全新一代 clean-slate ABI（不承担 v1.0 二进制前向兼容包袱）**。所有官方插件（FT8 / CW / SSTV / SPECTRUM / SWR）随 v1.1 SDK 统一重编发布；移除所有 `_v11` / `_ext` 尾追加补丁与旧宿主降级分支，直接以一步到位的现代嵌入式双平面（UI + Async DSP）平台重构 `fxp_host_api` 与运行时。  
> **文档边界**：本文件聚焦 **FT8 与高性能数字模式** 的平台级算力、显存、时基、音频与射频需求（需求编号 **`F1–F8`**），路径独立于 SSTV 与 CW 设计文档，不产生文件及命名冲突。

---

## 1. 为什么要做无包袱重构（v1.0 `FT8.FXP` 实测痛点基线）

在 FXP v1.0 上迁移 `FT8.FXP` 已打通全功能闭环，但实测暴露出的瓶颈全部来自**平台底层模型受限**（而非 FT8 算法本身）：

| 实测项 | v1.0 实测基线 | 平台根因（历史限制） | 引发的 FT8 性能天花板 |
| :--- | :--- | :--- | :--- |
| `.FXP` 体积 | 代码 `67,368 B`，`.bss 12 B` | 每插件自带一份 `kiss_fft`、`sinf/cosf/log10f`、`vsnprintf` | 浪费代码槽；多插件重复拷贝相同底层 DSP 代码 |
| 显存与数据池 | `DMA 537,600 B + BULK 195,700 B = 716.1 / 768 KiB` | 强制 `800×336×2` 离屏 RGB565 缓冲 + 粗粒度 1 MiB MMU 留白 | **仅剩 `51.9 KiB`**，装不下 15 s 原始 PCM，彻底封死 **信号减法（Signal Subtraction）** 与 FT4 双模 |
| 译码调度 | 60 Hz 单线程 `<= 10 ms` 切片，总窗 `1.05 s` | 无后台 DSP 线程，音/视/UI/SD 全挤在主循环 | 密集波段无法扫 >140 候选，无法做多遍减法与 AP 译码 |
| 浮点指令集 | 仅 `VFPv3-D16`（16 个双字寄存器） | `fxp_vfp_call` 只压栈 `d0–d15` | 无法启用 RZ/A1H Cortex-A9 的 128-bit **NEON SIMD**，FFT/Costas/LDPC 慢 2~3 倍 |
| 时基与 TX | 60 Hz 轮询 UTC + 手写 300 ms 静音前导 | 无 RTC/GPS 硬件微秒锁存；无定时 PTT；`sim` 与实机 `tx_write_pcm` 返回值不一致 | 时隙边沿 ±16.7 ms 抖动；8 kHz 低速率缺失导致 FFT 计算量翻倍 |
| UI 与存储 | `bg=0` 变黑块、`\t` 显示 `?`、标题 23 字符截断、启动 256 B/帧读盘 | `nonkey(0)->0x0821` 无透明色、列表未解析分栏、无共享 ADIF 索引 | 需要手绘整页背景/自解析 ADIF；控件上限 `64` 接近见顶 |

既然决定**不保留 v1.0 二进制兼容包袱**，v1.1 应当借此机会一次性重构执行模型、内存与渲染模型、ABI 表结构和硬件 HAL 契约。

---

## 2. 架构升级需求（`F1–F8`，P0 → P2）

### 【P0】F1：三平面执行模型（DMA 中断 + 60 Hz UI + 低优先级异步 DSP Worker）

- **架构重构**：废除「所有计算切片塞进 60 Hz `on_tick`」的单线程模式，建立清晰的**三平面调度**：
  1. **硬实时音频平面（ISR / High Prio）**：按采样缓冲周期触发 `on_audio_rx`，携带精确微秒时间戳与单调递增样本序号；
  2. **60 Hz UI 与交互平面（主任务）**：只负责轻量级触控/按键响应、状态更新与快速 L5 渲染，保证单帧恒定 `< 4 ms`、满帧 60 fps；
  3. **异步 DSP Worker 平面（独立 NORTi 低优先级任务，建议 24 KiB 栈 + 完整 NEON 上下文）**：专责 FT8 Costas 搜索、多遍 LDPC 译码、信号减法重构及重度 FFT/FIR。
- **平台接口**：直接在 `sys` 下提供原生工作任务调度与协作取消：
  - `sys.worker_submit(fn, arg)` / `sys.worker_cancel()` / `sys.worker_is_busy()` / `sys.worker_should_stop()`；
  - 宿主的 `on_audio_rx` 与 `fxp-worker` 之间采用无锁/轻锁原子状态交换，卸载插件前宿主自动阻塞等待 `worker_cancel()` 安全收尾。
- **FT8 收益**：整个 15 s 译码阶段可吃满空闲 CPU（有效算力 **+1.8x~2.5x**），译码过程 UI 零卡顿。

---

### 【P0】F2：全面切换至 ARM NEON 基线 ABI + 宿主共享 `H->dsp` 加速库

- **废除 VFPv3-D16 限制**：将平台与全部插件编译基线统一升级为 `-mfpu=neon-vfpv3 -mfloat-abi=hard`（或 `softfp` + NEON），`fxp_vfp_call` 与任务上下文统一切换为完整 **32×64-bit (`d0–d31` / `q0–q15`)** 保存恢复（利用硬件 FPU 寄存器全量压栈）。
- **新增一等公民 `H->dsp` 子表**：由 DISPLAY Stage2 / ROM 集中维护一份经过 NEON 调优的基础算子，所有插件零代码体积占用直接调用：
  - **FFT 家族**：`fft_r2c_init / exec`（支持 512 / 1024 / 2048 / 2560 / 4096 / 5120 点 packed 实数 FFT）；
  - **SIMD 向量算子**：`vec_mul_f32`（加窗）、`cpx_mag2_db_u8`（模平方 + 近似 `log10f` 量化）、`lut_blit_i8_to_565`（瀑布图高速调色板查表行拷贝）；
  - **公共数学与格式化原语**：`fast_sinf / cosf / log10f / atan2f`、`vsnprintf`。
- **FT8 收益**：FFT、Costas 7×7 相关搜索与 LDPC 校验节点（83×7）实现 4-way NEON 并行，译码耗时相比 v1.0 预期下降 **60%~75%**；`FT8.FXP` 二进制体积缩减 `>= 30%`。

---

### 【P0】F3：零拷贝 Direct-Draw 渲染管线 + 细粒度 MMU 显存扩容

- **废除强制 525 KiB 离屏画布**：
  - 将 Canvas 控件改造为 **Direct-Draw 回调模式**（在 `fxp_plugin_entry` 中直接提供 `on_render` 回调，或按区域绑定回调），由宿主将 L5 双缓冲当前后台帧作为 `struct fxp_surface *dst` 传入插件，仅在**脏矩形（Dirty Rect）**内完成局部重绘与呈现。
  - `FT8.FXP` 只需在 `BULK` 保留一块 **`756 × 64 = 48.4 KiB` 的 8-bit 瀑布图环形缓冲**，当场通过 `dsp.lut_blit_i8_to_565()` 写进 L5 后台帧，立省 **`~477 KiB` 显存** 并消灭每帧 `525 KiB` `memcpy`。
- **消除 `fxp_gfx.c` 逐像素除法与无效显存闲置**：
  - `fxp_gfx_blit_rgb565()` 全面采用 `16.16` 定点步进取代内循环整数除法，并支持 `FXP_CANVAS_OPAQUE` 整行突发传输（ARM `STMIA` / NEON `VST1`）；
  - 在进入 FXP 时通过细粒度页表回收未使用的原厂次级显存页，将共享 `DMA+BULK` 池容量提升至 **`>= 960 KiB`**；同时提供 `sys.mem_mark()` / `sys.mem_rewind()` 支持多模式（如 FT8 ↔ FT4）动态切分缓存。
- **FT8 收益**：充裕的 `BULK` 内存可直接常驻完整 **15 s 时域 PCM 样本环 + 重构器**，解锁 WSJT-X 标志性的 **2~3 遍信号减法**（先解强台 → 时域重合成并扣除 → 再解弱台，密集波段弱台解出量提升 **20%~40%**）与完整非标准呼号哈希表。

---

### 【P1】F4：原生亚毫秒 UTC/GPS 时基与无丢包音频序列契约

- **硬件级微秒时间锁存**：在 RTC 1 Hz 秒脉冲与 GPS PPS/NMEA 到达 ISR 内锁存高精度单调微秒计数器 `mono_us`，直接通过 `sys.get_time_sync(struct fxp_time_sync *out)` 提供 `utc_us`、`mono_us` 与 `locked` 状态（彻底替代 60 Hz 轮询秒跳变）。
- **全局反哺校时**：新增 `sys.adjust_utc_ms(int32_t delta_ms)`，当用户野外无 GPS 时，允许 `FT8.FXP` 根据空中多台实测平均 DT 一键修正全局 FXP UTC 时钟。
- **音频流连续性契约**：`on_audio_rx` 必须携带 DMA 半满中断处的 `dma_irq_us` 及严格反应硬件真实采样进度的 `first_sample`（即使消费环发生溢出也不得停滞计数），供数字模式精确追踪相位连续性。

---

### 【P1】F5：可选采样率、硬件定时发射调度与契约统一

- **多采样率支持（`8 / 12 / 16 kHz`）**：在插件 Manifest 或 `audio.set_sample_rate(hz)` 声明所需音频采样率（宿主侧负责抗混叠抽取/插值）。FT8 选用 **`8000 Hz`** 后，频带天然覆盖 `0–4000 Hz`，单符号采样从 2560 降至 1280、FFT 从 5120 点降至 2560 点，**FFT 算力与频谱内存直接减半**。
- **精准定时发射 API**：用 `audio.tx_schedule(uint64_t target_utc_us, uint16_t ptt_lead_ms, uint32_t max_lease_ms)` 替代手动轮询 `tx_begin()` + 手动填充 300 ms 静音前导，由固件在准确 UTC 时隙边沿拉起 PTT 并在继电器稳定后无缝输出首个 GFSK 样点，将发射 `TX_DT` 抖动压低至 **`<= 2 ms`**。
- **统一实机与模拟器音频契约**：实机与 `sim_harness.c` 中的 `audio.tx_write_pcm()` 统一返回**实际接收样本数（`>= 0`）**，仅错误返回 `< 0`；模拟器按真实采样率消费队列，使欠载与水位控制可在 PC 端 100% 复现。

---

### 【P1】F6：一等公民射频控制（Fake-It Split、波段功率与实时 ALC/SWR 保护）

- **原生 Split / Fake-It 控制**：在 `radio` 接口新增 `set_split_hz(int enabled, uint64_t tx_vfo_hz)` 与 `set_tx_power_dw(uint16_t deciwatts)`，并补全当前为空桩的 `set_filter_hz()`（桥接至 MAIN 固件 `FXP_OP_*`）：
  - **Fake-It 发射**：当用户在瀑布图选定低音频（如 350 Hz）发射时，插件可自动将 TX VFO 下移，使调制音频始终落于 `1500–2000 Hz` 滤波甜区，彻底抑制二次/三次谐波泄露，发射结束后自动回切 RX VFO。
- **TX 中途功放与驻波保护**：发射期间维持 ~10 Hz `fxp_radio_state` / `FXP_EV_TX_STATUS` 实时回传 `alc_percent` 与 `swr_x100`，支持高驻波（如 `VSWR > 3.0`）自动保护中断或过驱降功率。

---

### 【P2】F7：新版 `.fxp_ui` Schema 与宿主控件能力补齐

汇总本次 `FT8.FXP` 与 `SSTV.FXP` 落地的界面经验，v1.1 直接升级 `.fxp_ui` 二进制格式与宿主渲染器（不再迁就旧版布局限制）：

- **透明字体绘制**：定义 `FXP_COL_TRANSPARENT = 0x0000u`；`ui.gfx_text()` 仅绘制前景字模、跳过背景像素填充，彻底消除在渐变/圆角卡片上出现黑框的问题；向插件直接暴露宿主统一的圆角卡片 `gfx_round_card` 与垂直渐变 `gfx_vgrad` 原语。
- **原生多列与动态 `LIST`**：原生支持 `\t` 分栏对齐、行首语义色条（如 `MY CALL` 红条 / 未通联 `CQ` 绿条），并开放 `ui.list_set_view(id, scroll, selected)` 与旋钮焦点联动。
- **动态软键与扩容**：原生支持运行时修改任意页面软键文字与配色（`ui.set_softkey(page, slot, label, style)`）；将 `MAX_WIDGETS` / `MAX_STATES` 扩容至 `128`，控件 `label` 上限扩至 `32 B`，并开放 TopBar 右侧 1 枚插件状态徽章（显示 `CLK:LOCK` / `FULL AUTO` 等全局指标）。

---

### 【P2】F8：事件驱动存储任务、共享 ADIF 索引与性能遥测

- **异步事件唤醒替代 `dly_tsk(1)` 轮询**：将 `fxp-io` 改造为 NORTi Event Flag 事件驱动 + `8–16 KiB` 写聚合缓存，统一内建 `dir_list`（无 48 条硬截断）、`rename`、`mkdir`、`stat` 与非阻塞整块写入 `write_file_async()`（兼顾 SSTV 大图高速原子落盘与 FT8 日志零卡顿）。
- **平台级共享 QSO 数据库**：由 `fxp-io` 在后台统一加载和维护 `FXP_LOG.ADI` 内存索引，向全平台插件（FT8 / CW / JS8）提供 O(1) 的 `storage.qso_is_worked()` 判重与 `storage.qso_recent()` 查询；扩充 `struct fxp_qso_record` 内建 `tx_power_dw`、`my_grid` 与完整 UTC 时间字段，实现零修补兼容 LoTW / QRZ。
- **Perf Telemetry 与统一 SDK 工具链**：宿主内建每帧耗时、Worker CPU 占比、栈与内存池峰值统计（`sys.get_perf()`），并在 SDK 内置官方 `fxp_sdk_rt` 轻量化基础库（统一 ARM `-nostdlib` 与 MinGW 测试环境，消除插件自备 `compat/` 胶水）。

---

## 3. Clean-Slate `v1.1` 统一 ABI 头文件草案（零包袱设计）

废除所有历史兼容壳与 `_v11` 分裂结构体，整套接口紧凑统一、按职责划分子表：

```c
#define FXP_ABI_VERSION 0x0101u

enum fxp_color_special {
    FXP_COL_TRANSPARENT = 0x0000u, /* 仅用于绘制前景函数跳过背景写入 */
};

struct fxp_time_sync {
    uint64_t utc_us;
    uint32_t mono_us;
    int32_t  drift_ppb;
    uint8_t  source;   /* 0=RTC, 1=GPS, 2=FT8_SYNC */
    uint8_t  locked;
    uint8_t  reserved[2];
};

struct fxp_perf_stats {
    uint32_t rx_us_max;
    uint32_t tick_us_max;
    uint32_t render_us_max;
    uint32_t worker_busy_ms;
    uint32_t dma_peak_bytes;
    uint32_t fast_peak_bytes;
    uint32_t bulk_peak_bytes;
};

struct fxp_host_api {
    uint32_t abi_version; /* 0x0101 */
    uint32_t struct_size;

    struct {
        uint32_t (*now_ms)(void);
        uint32_t (*now_us)(void);
        int      (*get_time_sync)(struct fxp_time_sync *out);
        int      (*adjust_utc_ms)(int32_t delta_ms);
        void    *(*mem_alloc)(size_t bytes, size_t align, uint32_t pool_flags);
        uint32_t (*mem_mark)(uint32_t pool_flags);
        int      (*mem_rewind)(uint32_t pool_flags, uint32_t mark);
        size_t   (*mem_avail)(uint32_t pool_flags);
        int      (*worker_submit)(void (*fn)(void *arg), void *arg);
        void     (*worker_cancel)(void);
        int      (*worker_is_busy)(void);
        int      (*worker_should_stop)(void);
        void     (*get_perf)(struct fxp_perf_stats *out);
        void     (*log_msg)(int level, const char *msg);
        void     (*request_exit)(void);
    } sys;

    struct {
        void *(*fft_r2c_init)(uint32_t nfft, void *work_buf, size_t *io_bytes);
        void  (*fft_r2c_exec)(void *cfg, const float *in_packed, float *out_cpx);
        void  (*vec_mul_f32)(float *dst, const float *a, const float *b, size_t n);
        void  (*cpx_mag2_db_u8)(const float *cpx, uint8_t *out, size_t bins, float scale, float bias);
        void  (*lut_blit_i8_to_565)(const uint8_t *src_i8, uint16_t *dst_565,
                                    const uint16_t lut256[256], size_t src_w, size_t dst_w);
        float (*fast_sinf)(float x);
        float (*fast_cosf)(float x);
        float (*fast_log10f)(float x);
    } dsp;

    struct {
        void (*get_state)(struct fxp_radio_state *out);
        int  (*set_freq_hz)(uint8_t vfo, uint64_t hz);
        int  (*set_mode)(uint8_t vfo, uint8_t mode);
        int  (*set_filter_hz)(uint16_t hz);
        int  (*set_tx_power_dw)(uint16_t deciwatts);
        int  (*set_split_hz)(int enabled, uint64_t tx_vfo_hz);
    } radio;

    struct {
        int    (*set_sample_rate)(uint32_t hz); /* 8000 / 12000 / 16000 */
        void   (*rx_enable)(int enabled);
        int    (*tx_available)(void);
        int    (*tx_schedule)(uint64_t target_utc_us, uint16_t ptt_lead_ms, uint32_t max_lease_ms);
        int    (*tx_write_pcm)(const int16_t *pcm, size_t samples); /* 返回写入样本数 >=0, 失败 -1 */
        size_t (*tx_queued)(void);
        int    (*tx_drained)(void);
        int    (*tx_end)(void);
        void   (*tx_abort)(void);
    } audio;

    struct {
        int  (*set_dial_mode)(uint8_t dial_id, uint8_t route_mode);
        void (*show_hud)(const char *label, const char *value_text, uint16_t duration_ms);
        void (*set_key_pass_through)(uint16_t key_code, int pass_through);
    } input;

    struct {
        int      (*push_page)(uint16_t page_id);
        int      (*pop_page)(void);
        uint16_t (*current_page)(void);
        void     (*set_int)(uint16_t state_id, int32_t value);
        void     (*set_str)(uint16_t state_id, const char *str);
        int32_t  (*get_int)(uint16_t state_id);
        const char *(*get_str)(uint16_t state_id);
        int      (*set_softkey)(uint16_t page_id, uint8_t slot, const char *label, uint8_t style);
        int      (*set_topbar_badge)(const char *text, uint16_t fg_565, uint16_t bg_565);
        void     (*list_clear)(uint16_t widget_id);
        int      (*list_append)(uint16_t widget_id, const char *cols_tsv, uint16_t tag_565, uint16_t fg_565);
        int      (*list_set_view)(uint16_t widget_id, int16_t scroll, int16_t selected);
        void     (*invalidate_rect)(uint16_t widget_id, int16_t x, int16_t y, int16_t w, int16_t h);
        void     (*gfx_fill_rect)(struct fxp_surface *s, int x, int y, int w, int h, uint16_t color);
        void     (*gfx_round_card)(struct fxp_surface *s, int x, int y, int w, int h, int rad,
                                   uint16_t c_top, uint16_t c_bot, uint16_t c_border);
        void     (*gfx_line)(struct fxp_surface *s, int x0, int y0, int x1, int y1, uint16_t color);
        void     (*gfx_text)(struct fxp_surface *s, int x, int y, const char *text,
                               uint8_t font_px, uint16_t fg, uint16_t bg_or_transparent);
        void     (*open_keyboard)(uint16_t cb_event_id, const char *title,
                                  const char *init_text, uint8_t max_len, uint8_t kb_mode);
        void     (*open_file_picker)(uint16_t cb_event_id, const char *sub_dir, const char *ext_filter,
                                     void (*on_highlight)(const char *name, void *user), void *user);
        void     (*open_confirm)(uint16_t cb_event_id, const char *title, const char *body);
        void     (*toast)(const char *msg, uint16_t duration_ms);
    } ui;

    struct {
        int         (*config_load)(void *cfg, size_t size, uint16_t schema_ver);
        int         (*config_save)(const void *cfg, size_t size, uint16_t schema_ver);
        fxp_file_t *(*fopen)(const char *rel_path, const char *mode);
        size_t      (*fread)(void *ptr, size_t bytes, fxp_file_t *f);
        size_t      (*fwrite)(const void *ptr, size_t bytes, fxp_file_t *f);
        int         (*fclose)(fxp_file_t *f);
        int         (*remove)(const char *rel_path);
        int         (*rename)(const char *old_rel, const char *new_rel);
        int         (*mkdir)(const char *rel_dir);
        int         (*stat)(const char *rel_path, struct fxp_file_stat *out);
        int         (*dir_list)(const char *rel_dir, const char *ext_filter, fxp_dir_cb cb, void *user);
        int         (*write_file_async)(uint16_t cb_event_id, const char *rel_path, const char *atomic_tmp,
                                        const void *data, size_t bytes);
        int         (*qso_log_append)(const struct fxp_qso_record_v11 *qso);
        int         (*qso_is_worked)(const char *callsign, uint64_t freq_hz, const char *mode_str);
        int         (*qso_recent_get)(uint32_t index, struct fxp_qso_record_v11 *out);
    } storage;

    struct {
        int (*open)(uint8_t span_idx);
        int (*start)(uint8_t span_idx);
        int (*stop)(void);
        int (*close)(void);
        int (*poll)(struct fxp_swr_status *out);
    } swr;
};

struct fxp_plugin_entry {
    uint32_t abi_version; /* 0x0101 */
    uint32_t struct_size;
    int  (*on_init)(const struct fxp_host_api *host);
    void (*on_event)(const struct fxp_event *ev);
    void (*on_audio_rx)(const int16_t *pcm, size_t samples, uint32_t first_sample, uint32_t dma_irq_us);
    void (*on_tick)(uint32_t now_ms);
    void (*on_render)(uint16_t widget_id, struct fxp_surface *l5_backbuf,
                      int body_x, int body_y, int w, int h); /* Direct-Draw 直绘回调 */
    void (*on_stop)(void);
};
```

---

## 4. 平台模块改造映射表

| 模块文件 | 核心改动项 | 对应需求 |
| :--- | :--- | :--- |
| [fxp_display_hooks.S](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display_hooks.S) | 全面改为 `d0–d31` NEON 上下文切换；简化跳板调用 | F2 |
| [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c) | 新增 `fxp-worker` 任务；细粒度 MMU 扩展池至 `>= 960 KiB`；`fxp-io` 改 Event Flag 唤醒 + `8–16 KiB` 写聚合并管 ADIF 索引；支持 8/12/16 kHz 与 `tx_schedule` | F1, F3, F4, F5, F8 |
| [fxp_host_core.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/host/fxp_host_core.h) / [fxp_host_core.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/host/fxp_host_core.c) | 直接切至 `0x0101` ABI；`on_render` 脏矩形直绘；`.fxp_ui` 上限扩至 `128`、支持动态软键与 `\t` 列表；内建 `mem_mark/rewind` 与 `perf` | F1, F3, F7, F8 |
| [fxp_gfx.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/host/fxp_gfx.c) | `16.16` 无除法缩放 blit、NEON `lut_blit_i8_to_565`、`FXP_COL_TRANSPARENT` 透明文字、`gfx_round_card` | F2, F3, F7 |
| [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c) | 实现 `FXP_OP_SET_TX_POWER`、`FXP_OP_SET_SPLIT`、`FXP_OP_SET_FILTER` 与定时 PTT 协议 | F5, F6 |
| [sim_harness.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/tests/sim_harness.c) | `sim_tx_write_pcm` 统一返回消费样本数并模拟实时消耗速率；仿真 `fxp-worker` 与 Direct-Draw | F1, F3, F5, F8 |

---

## 5. 建议实施路线与量化验收指标

### 5.1 两阶段推进路线（无兼容包袱，开发周期大幅缩短）

1. **Stage A（底层算力与渲染底座）**：重构 `0x0101` ABI 头文件 + `fxp_display_hooks.S`（NEON `d0–d31`）+ `fxp-worker` 异步线程 + `Direct-Draw on_render` 脏矩形呈现 + `H->dsp` 核心算子 + `fxp-io` Event Flag。
2. **Stage B（专业时频与全插件重编上线）**：合入亚毫秒 `get_time_sync`、`8 kHz` 音频 + `tx_schedule`、`radio` Split/Fake-It/功率、`ui` 透明字与 `\t` 列表、全局 ADIF 索引；同步将 `FT8` / `CW` / `SSTV` / `SWR` / `SPECTRUM` 一次性迁至 v1.1 SDK 并开启信号减法与 FT4 扩展。

### 5.2 FT8 量化验收目标（vs v1.0 基线）

| 评估维度 | v1.0 实测基线 | v1.1 重构目标 |
| :--- | :--- | :--- |
| 单槽译码耗时 | `~950–1050 ms`（切片占用主线程） | **`<= 350 ms`（后台 Worker 异步完成，主线程 0 阻塞）** |
| UI 渲染帧率（译码期） | 切片期间偶发掉帧 / 整屏 768 KB 回写 | **恒定 60 fps，单帧 `on_render <= 2.5 ms`** |
| `DMA + BULK` 占用 | `716.1 / 768 KiB`（仅余 `51.9 KiB`） | **核心画布降为 `48.4 KiB`，可用 `BULK >= 600 KiB`** |
| 密集信号译码能力 | 单遍，140 候选上限 | **2–3 遍信号减法 + AP，250+ 候选，弱台增解 20%–40%** |
| 发射时隙同步抖动 | `0–16.7 ms`（60 Hz tick 轮询） | **`|TX_DT| <= 2 ms`（`tx_schedule` 硬件级定时对齐）** |
| `.FXP` 代码体积 | `67.4 KiB` | **`<= 48 KiB`（共用 `H->dsp` 与 `fxp_sdk_rt`）** |
