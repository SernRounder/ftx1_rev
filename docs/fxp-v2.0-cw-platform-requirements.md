# FXP V2.0 平台能力需求与缺陷反馈文档（CW 收发插件侧实测评估）

> **提出方**：CW 插件开发组（仅评估插件侧接入条件，未改动任何平台源码）  
> **适用平台基线**：FXP V2.0（`FXP_ABI_VERSION = 0x0200` / `FXP2` v3，`DISPLAY V01-10` [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c) + `MAIN V01-13` [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c) + [fxp_main_hooks.S](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main_hooks.S) + [fxp_link.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_link.h) + [fxp_sdk.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_sdk.h) + [sim_harness.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/tests/sim_harness.c)）  
> **目标插件形态**：基于 `FXP V2.0` 的 `CW.FXP`（单页极简双栏主操作界面 + 底部弹出软键盘，支持 **16 kHz CW Skimmer 多通道接收译码** 与 **双模自适应 CW 发射**）。

---

## 0. 插件目标形态与调用约定（供平台组对齐上下文）

1. **视觉与交互风格**：遵循 FXP V2.0 统一规范（参考 [ft8_ui_canvas.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/plugins/ft8/ft8_ui_canvas.c) 与 [spectrum_modem.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/examples/spectrum_modem/spectrum_modem.c)）：`800×480` RGB565 真双缓冲（`gfx.acquire_back` / `gfx.present`）、36px TopBar + 396px Body（左栏 0–3 kHz 实时瀑布/频谱，右栏 4 通道解码卡片与底部 TX 卡片）+ 48px 6 槽 SoftBar（`BACK` / `QSY` / `HOLD` / `CLEAR` / `SEND` / `SAVE TXT`）+ 底部模态软键盘。
2. **接收侧调用链**：
   - 保持 `k->audio.set_sample_rate(16000u)`，经 `k->audio.rx_enable(1, flgid, bit)` + 自建 `FXP_PRIO_BG`/`FXP_PRIO_AUDIO` 线程调用 `k->audio.rx_read()` 喂给 `cw_skimmer` 引擎（[cw_skimmer.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/patch/payload/cw_skimmer.h)）。
3. **双模自适应发射调用链**：
   - **`CW-U / CW-L` 模式**：受限于 MAIN 固件 [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L17) 中 `FXP_AUDIO_MODES_MASK = 0x0FF3u`（排除了 bit 2/3 即 `CW_L`/`CW_U`），音频 DMA TX 不可用，必须通过 `k->radio.cw_send_text(msg, wpm)` / `k->radio.cw_abort()` 驱动原厂硬件 CW 键控；
   - **`USB / LSB / DATA-U / DATA-L` 模式**：通过 `k->audio.tx_start(&params, flgid, bit)` / `tx_write()` / `tx_end()` / `tx_abort()` 发送 16 kHz 5 ms 升余弦包络 CW 音频（支持通道跟随音调或固定音调，以及快捷宏 `CQ` / `599` / `73` 与软键盘文本输入）。

以下为在平台源码审计中发现的 **6 项平台层缺陷与能力缺口**（按阻塞等级 `P0` → `P2` 排列），其中 **两项 `P0` 缺陷直接阻塞硬件 CW 发射可靠性**。

---

## 1. 【P0】硬件 CW 发送完成状态无真实回传，`tx->cw_active` / `DS->cw_tx_queued` 永不自动清零且缺少异常退出兜底 (`REQ-CW-P0-1`)

### 1.1 现状与代码依据
1. **DISPLAY 侧状态粘滞**：
   - [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L783-L806) 中，`radio_cw_send_text()` 仅单向将 `DS->cw_tx_queued = 1u;` 置位；除插件显式调用 `radio_cw_abort()` 或 `radio_cw_key(0, ...)` 外，**整个 DISPLAY 固件中没有任何地方在电台发报完成后将其清零**。
   - [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L686-L692) 中，`radio_get_state()` 返回的 `out->cw_tx_queued` 仅反映上述滞留标志；且 `out->is_tx` 仅检查 `(DS->tx_phase == FXP_LINK_KEYED || REG8(0x60936522u) != 0u)`，在硬件 CW 间隔期/键控结束后状态与 `cw_tx_queued` 脱节。
2. **MAIN 侧 `tx->cw_active` 永不自动清零，并可能被心跳保险丝误触发**：
   - [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L302-L309) 在处理 `FXP_CW_SUB_TEXT_FLUSH` 时设置 `tx->cw_active = 1u;` 并调用 `stock_cat_ky("KY61;")`。
   - **但在 `fxp_main_service()`（[fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L117-L137)）中，没有任何轮询原厂 CW 播发结束标志并清零 `tx->cw_active` 的逻辑**。`tx->cw_active` 会一直保持为 `1`，直到手动调 `cw_stop()` 或退出 FXP。
   - [fxp_main_hooks.S](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main_hooks.S#L8-L72) 在 `0x20`/`0x60`/`0x62` 帧中仅回传了 `FXP_LINK_IDLE/KEYED/PENDING/BUSY`、功率与 `ALC/SWR/CW_WPM/VDD` 遥测，**未回传原厂 CW 键控器是否在发/是否空闲状态**。
   - 副作用：一旦插件切回 `RX` 后因长译码或阻塞导致 `pump()` 心跳超过 `1.5 s`（[fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L119-L120)、[#L173-L179](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L173-L179)），即使 CW 早已发完，`tx_hb_fuse()` 仍会因 `tx->cw_active == 1` 向串口下发 `KY00;` / `TX0;`。
3. **插件退出/强退兜底遗漏 `cw_tx_queued`**：
   - [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L2270-L2282)（`launcher_launch_slot` 返回后兜底）与 [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L2348-L2355)（`exit_fxp_mode` 退出兜底）仅清理了 `rx_enabled`、`tx_started_by_us`（`audio_tx_abort()`）和 `swr_owned`（`radio_swr_close()`），**遗漏了对 `DS->cw_tx_queued` 调用 `radio_cw_abort()`**。若插件在硬件 CW 发报途中异常返回非 `0`，`DISPLAY` 侧不会自动发 `FXP_CW_SUB_ABORT` 停发，只能等退出整个 FXP 时由 MAIN `set_ui_mode()` 才停。

### 1.2 平台改造需求
1. **MAIN 侧真实状态追踪（需 MAIN 平台组核实 RX651 ROM 原厂 CW 播发状态字节/标志）**：
   - 在 `fxp_main_service()` 中监测原厂 CW 键控器状态（如 `KY0;` 对应状态或 ROM 中的 CW 播发激活位/TX_REASON），当硬件 CW 文本播发结束（或用户物理中止）时自动清零 `tx->cw_active`。
2. **DISPLAY↔MAIN 状态回传**：
   - 通过 `0x20`/`0x60`/`0x62` 保留位（例如扩展 `FXP_LINK_MODE_FLAGS_OFFSET` 未使用位或新增状态位，注意需同步维护 [fxp_link.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_link.h#L95-L104) 校验和还原）向 DISPLAY 实时回传 `cw_busy` / `cw_rejected` 状态，并在 `fxp_on_uart_packet()` 中同步更新 `DS->cw_tx_queued`。
3. **补充插件退出兜底**：
   - 在 `launcher_launch_slot()` 插件返回后兜底区（[fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L2274-L2277)）和 `exit_fxp_mode()`（[fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L2350-L2354)）增加：若 `DS->cw_tx_queued` 非零则调用 `radio_cw_abort()`。

---

## 2. 【P0】`radio_cw_send_text()` 突发 13 包逼近 `FXP_LINK_P1_CAP=16` 队列上限易静默丢包，且 `FXP_OP_CW_CTRL` 缺少 `RESET` 与重入保护 (`REQ-CW-P0-2`)

### 2.1 现状与代码依据
1. **同步突发 13 个 `P1` 链路包与队列静默覆盖风险**：
   - [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L45) 定义 `FXP_LINK_P1_CAP = 16u`。
   - [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L783-L800) 中，发送一条最大 `44` 字符文本时，会同步连续调用：`1` 次 `send_cw_wpm()`（`P1`）+ `11` 次 `FXP_CW_SUB_TEXT_CHUNK`（`P1`）+ `1` 次 `FXP_CW_SUB_TEXT_FLUSH`（`P1`）= **单次 13 个 `P1` 包**。
   - 若此时 UART 忙（`REG8(0x607c02bdu) != 0 || REG8(0x608ae2a1u) != 0`）且 `link_p1` 队列中已有 `>= 4` 个未发包（例如刚切换过模式/频率/滤波或心跳刚入队），[fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L612-L615) 会执行 `EXT->link_p1_rd++`，**静默丢弃队头包**，导致部分字符丢失或 `KS` / `CHUNK` 残缺后被强行 `FLUSH`。
2. **缺少 `TEXT_RESET` 子命令与半截缓冲清理**：
   - [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L298-L314) 中，`tx->cw_buf` 仅在 `TEXT_FLUSH` 或 `ABORT` 时清零 `tx->cw_len = 0u;`。如果前一次组装的 `TEXT_CHUNK` 因队列丢包或错误未收到 `FLUSH`，残留字符会直接拼接到下一次 `cw_send_text()` 文本头部。
3. **缺少忙/长度拒收语义**：
   - `radio_cw_send_text()`（[fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L783-L800)）除 `!ascii || !ascii[0]` 返回 `-1` 外，对超长文本（`> 44` 字符）静默截断，对正在发射中（`cw_tx_queued != 0`）或当前模式禁止发射的情况均无返回错误码，恒返回 `0`。

### 2.2 平台改造需求
1. **扩容并加固 `link_p1` 队列**：
   - 将 `FXP_LINK_P1_CAP` 从 `16` 扩大至至少 **`32`**（[fxp_sram_ext](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L116-L131) 位于 25 KiB `FXP_SRAM_EXT_SIZE` 内，需核对剩余余量）；
   - 在 `radio_cw_send_text()` 入队前检查 `link_p1` 剩余空槽数（`needed = 1 + (len + 3)/4 + (wpm ? 1 : 0) + 1`），不足时直接返回错误码（如 `-2`），**禁止把完整 CW 报文写丢一半**。
2. **增加 `FXP_CW_SUB_TEXT_RESET` 子操作（或约定首包复位语义）**：
   - 在 [fxp_link.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_link.h#L32-L35) 新增 `FXP_CW_SUB_TEXT_RESET = 1u`（或由 `cw_send_text()` 开头先发送 `RESET`，MAIN 收到后将 `tx->cw_len = 0u` 且仅在 `!tx->cw_active` 时允许装载）。
3. **重入与超长契约明确**：
   - 当 `DS->cw_tx_queued != 0`（或 MAIN `tx->cw_active != 0`）时，`cw_send_text()` 应返回非 `0`（如 `-2` 忙）而非覆盖或污染在途缓冲；若入参长度超过 44 字节，建议明确文档上限或返回 `-3`（当前 V1.1/V2.0 `tx->cw_buf[51]` 扣除 `"KM1"` + `";"` 后最大可用字符为 46 字节，[fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L790) 限 44 字节）。

---

## 3. 【P1】`KM1` 固定覆盖用户原厂 CW 记忆槽 1，且缺少发射权限校验与流式续发支持 (`REQ-CW-P1-3`)

### 3.1 现状与代码依据
- [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L302-L309) 通过构造 `"KM1<text>;"` 写入原厂记忆键 1 槽位并调用 `stock_cat_ky("KY61;")` 触发发报：
  1. **破坏用户原厂记忆数据**：若用户在电台 `KM1`（CW Memory 1）存有常用呼叫宏（如比赛呼号/CQ 模板），进入插件发一次 CW 即被永久覆写，退出 FXP 后不会恢复；
  2. **缺少频段/模式合法性检查**：[fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L298-L314) 执行 `FXP_CW_SUB_TEXT_FLUSH` 时，**未校验当前是否在 `CW-L/CW-U` 模式、未检查 `stock_tx_allowed(frequency)` 与 `swr_open`**（对比音频 `key()` 在 [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L202-L209) 严格校验了 `fxp_main_rf_state()`、`stock_tx_allowed()` 与 `swr_open`）；
  3. **不支持流式打字续发（Type-Ahead）**：单条报文受限于 44 字符且发报期间无法追加后续字符，限制了长通联 QSO 的操作流畅度。

### 3.2 平台改造需求
1. **避免覆盖用户 `KM1`（二选一，建议方案 A）**：
   - **方案 A（推荐）**：请 MAIN 平台组核实 RX651 ROM `stock_cat_ky` (`0xffeb1a6b`) / `stock_cat_km` (`0xffeb1407`) 是否支持直接文本指令（如 `KY0<text>;`）或 RAM 内临时 CW 播放缓冲区；若支持，改用临时缓冲发报，完全不碰 EEPROM/RAM 记忆槽 `KM1`；
   - **方案 B**：若必须复用 `KM1`，在进入 FXP 时备份 `KM1` 内容、退出 FXP 时恢复。
2. **补齐硬件 CW 发射合法性门控**：
   - MAIN 收到 `FXP_CW_SUB_TEXT_FLUSH` 时，校验 `swr_open == 0`、当前激活 VFO 为 `CW-L`/`CW-U` 且 `stock_tx_allowed(tx_freq) != 0`；不满足时拒绝发射并置位错误回传给 DISPLAY（触发 `stock_beep(3)` 或状态告知插件）。
3. **（可选增强）流式字符续发队列**：
   - 为后续扩展流式键盘预留：MAIN 侧维护小型环形 ASCII 发送队列或分块追加接口，允许插件在 CW 发射过程中持续追加字符直至队列空。

---

## 4. 【P1】CAT 6 字节指令尾分号冗余、`cw_key` 语义澄清及 CW 滤波带宽 / VFO-B 模式读取修正 (`REQ-CW-P1-4`)

### 4.1 现状与代码依据
1. **CAT 命令双分号 `"KS0xx;;"`**：
   - [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L770) 构造 `cmd[6] = { 'K', 'S', '0', tens, ones, ';' }`；
   - [fxp_main.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_main.c#L345-L350) 统一追加 `b[6] = ';'; b[7] = '\0';`，最终送入 `stock_cat_set_ks()` 的是 **`"KS0xx;;"`**（同理 `radio_set_mode` 送入 `"MD0x;;"`、`radio_cw_key` 送入 `"TX1;;"` 虽有 `\0` 隔断但 `KS0xx;` 第 6 字节占满了 `;` 导致相邻两个 `;`）。
2. **`radio_cw_key(int down, uint8_t wpm)` 语义与延时问题**：
   - [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L774-L781) 实际发送的是 `TX1;` / `TX0;` 整机 PTT/载波控制，而非点/划/直键（Straight Key）GPIO 毫秒级脉冲。走 UART `0xE8` + `cat_tx` 在 16 ms 主循环下存在较大抖动，不适合软件直键/自动键拍发，仅适合调谐（TUNE）或长按压键。
3. **`radio_get_state()` 在 VFO-B 激活时返回错误模式，`filter_hz` 未同步**：
   - [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L681-L682)：`out->active_vfo = DS->active_vfo; out->mode = stock_mode_to_fxp(DS->mode_a_raw);` —— 即使处于 VFO-B 也硬读 `mode_a_raw`，且 `fxp_on_uart_packet()`（[#L2742](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L2742)）同样只更新 `DS->mode_a_raw`。
   - [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L673)：`DS->filter_hz` 从未由 `0x20`/`0x60`/`0x62` UART 帧同步，插件打开后若用户此前在原厂调过窄带 CW 滤波（如 300/500 Hz），读到的始终是默认 `2400 Hz`。
4. **`radio_set_filter_hz()` 未区分 CW 模式带宽表**：
   - [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L720-L729) 硬编码 `idx = (hz + 75) / 150`（仅对应 SSB/DATA 的 150 Hz 步进表），而 CW 模式下 `SH00xx` 对应窄带刻度（50/100/150/200/250/300/350/400/450/500 Hz 等，与 SSB 档位表不同），按 SSB 公式换算会把 `500 Hz` 错设成错误带宽或宽带档。

### 4.2 平台改造需求
1. 修正 `send_cw_wpm()` 与 `radio_set_mode()` 传入 `send_fxp_cat6()` 的 6 字节参数，去掉第 6 字节多余 `';'`（统一由 MAIN 补齐唯一 `';'`），确保 `KS0xx;` 不会变成 `"KS0xx;;"`。
2. 在 [fxp_sdk.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_sdk.h#L117) 注释及设计文档中明确 `radio.cw_key()` 的定位（**仅作载波/TUNE 键控**，不用于高速摩尔斯电键定时拍发；高速点划拍发统一使用 `cw_send_text()`）。
3. 核查原厂 UART `0x20`/`0x60`/`0x62` 状态帧中的 VFO-B 模式字节与当前带宽索引位置，在 `fxp_on_uart_packet()` 与 `radio_get_state()` 中补齐同步，并在 `radio_set_filter_hz()` 针对 `CW-L/CW-U` 与 `SSB/DATA` 分表映射 `SH00xx`。

---

## 5. 【P2】PC 仿真器 `sim_harness.c` 补齐 CW 硬件键控模拟与测试观测接口 (`REQ-CW-P2-5`)

### 5.1 现状与代码依据
- [sim_harness.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/tests/sim_harness.c#L460-L462) 当前对 CW API 的桩实现如下：
  - `sim_cw_key(down, wpm)`：仅设置 `G.radio.is_tx`，未维护 `G.radio.cw_tx_queued`，也未在 `CW` 模式以外校验合法性；
  - `sim_cw_send(s, wpm)`：直接 `(void)s;`，**丢弃了发送文本**，既不保存已发字符串，也不置位 `cw_tx_queued`/`is_tx`，也未随 `sim_advance_ms()` 模拟完成清零；
  - `sim_cw_abort()`：未清零 `cw_tx_queued`，无中止计数；
  - `sim_init()`（[#L540-L547](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/tests/sim_harness.c#L540-L547)）：`G.radio.cw_pitch_hz` 未初始化（为 `0`），`G.radio.cw_wpm` 为 `0`，且缺少外部测试脚本设置模式/CW Pitch 与读取硬件 CW 发送记录的导出函数。

### 5.2 平台改造需求
1. 在 `sim_init()` 中初始化合理默认值：`G.radio.cw_pitch_hz = 700u`、`G.radio.cw_wpm = 20u`。
2. 完善 `sim_cw_send` / `sim_cw_abort` / `sim_advance_ms`：
   - 记录最近一次 `cw_send_text` 文本、`cw_wpm`、`cw_send_count`、`cw_abort_count`；
   - 按巴黎标准估算发送时长（或每字符时长），在 `cw_send_text` 时置 `is_tx = 1, cw_tx_queued = 1`，并在 `sim_advance_ms()` 到期后自动归零。
3. 导出测试观测/注入接口（供 `fxp/tests/test_cw_fxp.py` 无插件侵入测试使用）：
   - `sim_set_mode(uint8_t mode)`、`sim_set_cw_pitch(uint16_t hz)`、`sim_last_cw_text()`、`sim_cw_send_count()`、`sim_cw_abort_count()`。

---

## 6. 【P2】旋钮透传 (`set_dial_passthrough`) 事件入队语义确认 (`REQ-CW-P2-6`)

### 6.1 现状与代码依据
- [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L2600-L2629) 中，`fxp_on_hw_enc()` 无论 `DS->dial_passthrough_mask` 是否置位（也无论是否为 `FXP_DIAL_VOL`/`FXP_DIAL_SQL`），**都会先把 `FXP_IN_DIAL` 压入插件 `DS->in_q` 队列**，然后才返回 `0` 让原厂处理。
- 这意味着如果插件调用 `k->input.set_dial_passthrough(FXP_DIAL_MAIN, 1)` 将主旋钮交给原厂调频，插件仍会在 `k->input.poll()` 中收到 `FXP_DIAL_MAIN` 事件；而当前 [sim_harness.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/tests/sim_harness.c#L716-L726) 也无条件入队且未模拟透传旁路。

### 6.2 平台改造需求
- 请平台组确认 V2.0 SDK 契约并在 [fxp_sdk.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_sdk.h#L91) 明确语义：
  - 若透传给原厂即代表“插件不处理该旋钮”，建议 `fxp_on_hw_enc()` 在 `((DS->dial_passthrough_mask >> dial_id) & 1u)` 或 `VOL`/`SQL` 透传时不入队 `DS->in_q`（与 `fxp_on_hw_key` 对 `key_passthrough_mask` 的处理保持一致，见 [fxp_display.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/firmware/fxp_display.c#L2577-L2582)）。

---

## 7. 优先级汇总与阻塞分级

| 编号 | 等级 | 模块 | 核心问题 | 是否阻塞 `CW.FXP` 开发 |
| :--- | :---: | :--- | :--- | :--- |
| `REQ-CW-P0-1` | **P0** | MAIN + DISPLAY + Link | 硬件 CW 完成状态无回传、`tx->cw_active`/`DS->cw_tx_queued` 永不自动清零、异常退出未调用 `radio_cw_abort()` | **是**（阻塞 CW-U/L 硬件发射状态闭环与安全性） |
| `REQ-CW-P0-2` | **P0** | DISPLAY + MAIN + Link | `cw_send_text` 单次突发 13 包逼近 `P1=16` 上限易静默丢包、缺少 `TEXT_RESET` 与忙拒绝 | **是**（阻塞长文本硬件 CW 可靠发射） |
| `REQ-CW-P1-3` | **P1** | MAIN + Link | `KM1` 固定覆盖用户记忆槽、CW Flush 缺频段/模式门控、缺流式续发支持 | 否（强烈建议在量产前修复） |
| `REQ-CW-P1-4` | **P1** | DISPLAY + MAIN | `"KS0xx;;"` 冗余分号、`cw_key` 文档语义、VFO-B 模式与 CW 滤波带宽同步/映射 | 否（影响 CW 调速整洁度与窄带滤波联动） |
| `REQ-CW-P2-5` | **P2** | PC Sim (`sim_harness.c`) | 补齐 CW 文本捕获、完成定时器与模式/Pitch 测试导出 | 否（影响无侵入 PC 自动化回归） |
| `REQ-CW-P2-6` | **P2** | DISPLAY + Sim | `set_dial_passthrough` 与 `set_key_passthrough` 事件入队语义统一 | 否（插件侧亦可过滤，但平台统一更干净） |

---

## 8. 平台侧完成后的联调验收标准

1. **L1（PC 仿真 `sim_harness`）**：
   - `CW-U` 模式下调用 `cw_send_text("CQ CQ DE BG5XYZ K", 20)`，`cw_tx_queued` / `is_tx` 立即置 `1`，文本与 WPM 准确捕获，推进仿真时钟超过估算时长后自动归零；途中调用 `cw_abort()` 立即清零。
   - `DATA-U` 模式下走 16 kHz `audio.tx_start` / `tx_write` / `tx_end` 音频流发报可完整捕获 PCM 并回环通过 `cw_skimmer` 译码。
2. **L2（Unicorn VM `test_fxp_vm.py`）**：
   - 连续发包（如连发 `SET_MODE` + `SET_FREQ` + `cw_send_text(44 chars)`）下 `link_p1` 零丢包、零 `KS0xx;;` 双分号；
   - MAIN 端仿真完成硬件 `KY` 播发后回传 `cw_busy=0`，`DS->cw_tx_queued` 自动归零；若插件异常返回非 `0`，宿主自动下发 `FXP_CW_SUB_ABORT`；
   - 退出 FXP 返回原厂后，用户原有 `KM1` 内容保持完好（或已无损恢复）。
3. **L3（实机 `DISPLAY V01-10` + `MAIN V01-13`）**：
   - 在 `CW-U`（硬键控）与 `DATA-U`（音频调制）两种模式下分别连续收发 `>= 10` 轮 QSO 文本及中途 `ABORT` 急停，界面 `TX!` 状态、TopBar 发射指示与原厂电台发射指示严格同步，退回原厂界面后无残余 TX 或 `KM1` 污染。
