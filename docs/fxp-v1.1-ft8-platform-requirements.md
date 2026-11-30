# FXP V1.1 平台能力需求与问题反馈文档（FT8 插件侧实测）

> **提出方**：FT8 插件开发组（仅修改插件源码，未改动平台代码）  
> **适用平台基线**：FXP V1.1（`DISPLAY V01-10` [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c) + `MAIN V01-13` [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c) + `fxp_host_core.c`）  
> **背景**：在真机与 ARM Cortex-A9 Unicorn 固件级仿真中定位 FT8 时隙结束期卡死并迫使整个 FXP 退出的问题时，发现平台层存在 5 项与设计规范不一致或引发实时/线程安全风险的缺陷。插件侧已通过微切片协作让出 CPU 等手段做了规避，但仍需平台侧立项修复以从根本上保障所有重计算插件的稳定性。

---

## 1. 【P0】`fxp-wrk` / `fxp-io` NORTi 任务优先级倒挂，触发 MAIN 1.5 s 心跳保护强退 FXP

### 1.1 实测现象与代码依据
- 原厂 DISPLAY `root` 任务（运行 `fxp_ui_worker()`、L5 刷新、触摸/按键派发及每 400 ms 向 MAIN 发送 `FXP_OP_MODE_CTRL(2)` 心跳包）的 NORTi 优先级为 **8**（`0x60415fc8, prio=8, stksz=0x4000`）。
- 平台在 [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L1712-L1714) 创建的后台任务优先级如下（NORTi 中**数值越小优先级越高**）：
  - `fxp-aud`：`prio = 4`
  - `fxp-wrk`：**`prio = 6`**（高于 `root` 的 `8`！）
  - `fxp-io`：**`prio = 7`**（高于 `root` 的 `8`！）
- MAIN 固件在 [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L16) 与 [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L119-L121) 启用了 **`FXP_HB_TIMEOUT_TICKS = 1500 ms`** 看门狗：只要超过 1.5 s 未收到 `FXP_OP_MODE_CTRL(2)` 心跳，MAIN 立即执行 `fxp_guard_trip()` 退出 FXP 模式，并在 `0x20` 帧下发 `FXP_LINK_MODE_NONE`，迫使 DISPLAY 执行 `exit_fxp_mode()` 将整个 FXP 强行踢出回到原厂电台界面。
- **Unicorn VM 实测结果**：FT8 在 13.45 s 提交一次完整 3-pass 译码后，`fxp-wrk`（prio 6）连续抢占 CPU **`~1,860 ms`** 才释放，`root` 任务（prio 8）期间获得 **0 次调度**，画面完全卡死并直接触发 MAIN 1,500 ms 心跳超时强退。

### 1.2 平台改造需求 (`REQ-P0-1`)
1. **修正任务优先级顺序**：将 `fxp-wrk` 优先级调整为 **`9`（或 `10`）**、`fxp-io` 调整为 **`9`（或低于 UI 的优先级）**，确保**严格低于 `root`（prio 8）**（NORTi 抢占优先级：`fxp-aud(4) > root/fxp-ui(8) > fxp-io(9) >= fxp-wrk(10)`），使任何后台重计算或 SD 卡操作均可在 VSync/UI 唤醒时被 `root` 无条件抢占。
2. **建议补齐协作让出原语 / 独立心跳保活**：
   - 可选增加 `sys.worker_yield()`（调用 NORTi `dly_tsk(1)` 或 `rot_rdq`），允许同优先级后台任务主动让片；
   - 或在更高优先级周期任务（如 `cmd_interval` prio 3 或定时器）中维持心跳发送，避免 UI 偶发重帧与 MAIN 看门狗强耦合。

---

## 2. 【P0】`fxp-wrk` 栈空间仅 8 KiB（低于设计规格 24 KiB），存在向 `audio_stack` 溢出风险

### 2.1 实测现象与代码依据
- [FXP_V1_1_DESIGN.md](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/docs/FXP_V1_1_DESIGN.md#L68) 约定 `fxp-worker` 拥有 **`24 KiB`** 独立栈，但 [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L29-L31) 实际仅分配 **`FXP_WORKER_STACK_BYTES = 0x2000`（8,192 B）**，且在 `struct fxp_io_mem` 中紧邻 `audio_stack`（[fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L286-L289)），两者之间无任何 Canary 保护字。
- 对 `ft8_lib` 编译期栈帧测算：`bp_decode()` 单函数即占用 **`4,544 B`**，`ftx_decode_candidate()` 占用 **`920 B`**，`fxp_vfp_call()`（保存 `d0–d31` + 寄存器）占用 **`~288 B`**。重构前 Unicorn VM 实测 `fxp-wrk` 栈水线高达 **`6,992 / 8,192 B`（85.4%）**，极易在叠加中断嵌套或后续版本扩展（如 FT4 / AP 译码）时向下踩穿 `audio_stack`，引发不可恢复异常。

### 2.2 平台改造需求 (`REQ-P0-2`)
1. 将 `FXP_WORKER_STACK_BYTES` 扩容至 **`16 KiB ~ 24 KiB`**（可从 `pool_vram` 或扩大的 `app_pool` 分配，或在启动器进入 FXP 时按需分配）。
2. 在 `audio_stack` / `worker_stack` / `io_stack` 栈底放置 Canary 警戒魔数，并在 `sys.get_perf()` 中暴露栈峰值水位。

---

## 3. 【P1】`hal_worker_submit()` 在 `worker_tid <= 0` 时的同步降级路径存在栈爆风险

### 3.1 代码依据
- 在 [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L1886-L1893)，若 `ensure_worker_tasks()` 失败（例如 `app_pool` 暂时紧张导致 `worker_tid <= 0`），`hal_worker_submit()` 会直接在**调用者当前线程栈上同步执行 `fn(arg)`**。
- 若插件从 `on_audio_rx()`（`fxp-audio` 6 KiB 栈）或 `on_tick()`（`root` 16 KiB 栈，已嵌套原厂调用链）调用 `worker_submit()`，同步执行重算任务将立即导致调用线程栈溢出或主循环阻塞。

### 3.2 平台改造需求 (`REQ-P1-3`)
- `hal_worker_submit()` 在无法创建异步 Worker 任务时应返回 **`-1`**（失败由插件重试或提示），禁止隐式同步执行 `fn(arg)` 破坏实时平面契约。

---

## 4. 【P1】`sys.get_time_sync()` 跨任务线程安全性缺失（bit-bang RTC GPIO 未加互斥）

### 4.1 代码依据
- `hal_get_time_sync()`（[fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L516-L532)）每次调用都会进入 `sync_rtc_anchor()`，后者无锁调用原厂 bit-banged GPIO RTC 读取函数 `0x135d4`（操作 `PSR2` / P2 口引脚）并读改写 `DS->utc_base_us` / `DS->utc_anchor_mono_us`。
- 因此音频平面（`fxp-audio` P4）与 Worker 平面（`fxp-wrk` P6）**无法安全调用 `sys.get_time_sync()`** 来对采样块或自动对齐边沿做亚毫秒 UTC 打标。

### 4.2 平台改造需求 (`REQ-P1-4`)
- 将 `sync_rtc_anchor()` 固定在 `fxp_ui_worker`（或单一周期锚点更新）中执行，并采用双缓冲/顺序锁（seqlock）发布 `(utc_base_us, utc_anchor_mono_us, utc_offset_us)`，使 `sys.get_time_sync()` 成为对所有执行平面（Plane 1/2/3）均无锁、可重入的只读时间查询接口。

---

## 5. 【P2】`ui.invalidate_rect()` 在非当前页面调用时回退为全屏标脏

### 5.1 代码依据
- 在 [fxp_host_core.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/host/fxp_host_core.c#L906-L923)，当插件在子页面（如 `PAGE_BANDS` / `PAGE_SETUP`）运行期间对主页面 Canvas 调用 `ui.invalidate_rect(EV_CANVAS_ID, ...)` 时，由于当前页循环未匹配到该 `widget_id`，函数会执行尾部的 `mark_dirty_full(g_rt)`，无谓触发整屏 `800×480` 双缓冲全量重绘。

### 5.2 平台改造需求 (`REQ-P2-5`)
- 建议当 `widget_id` 合法存在但属于非当前激活页面时，`api_invalidate_rect()` 直接作为 no-op 返回，仅在 `widget_id` 无效/未知时才回退 `mark_dirty_full()`。
