# FTX-1 独立插件平台 FXP（FTX-1 Extension Platform）v1.0 设计规范

> **状态**：Milestone 1（官方 C SDK、双前端打包器、便携式 Host 运行时与全链路模拟器验证）已完成。

## 1. 平台定位与四大架构原则

FXP 旨在将 Yaesu FTX-1（DISPLAY V01-10 + MAIN V01-13）从“每加一个新功能就重编重刷一次固件”转变为**一次刷机、SD 卡热插拔扩展**的独立应用平台：

1. **统一入口（方案 A）**：原厂 `FUNC` 菜单仅保留一个 `PLUGINS` 入口按钮，`MAIN` 固件只需要维护一个通用插件状态与安全发射看门狗。此后新增 RTTY、PSK31、SSTV、WSPR、频谱仪、通联日志等插件，**完全不需要再修改或重刷 `MAIN` / `DISPLAY` 固件**。
2. **动态 `2.20 MiB` 独占内存 + `Layer 5` 全屏双缓冲**：平时主界面维持原厂 5 帧全双缓冲零频闪；进入 FXP 后动态关停 VDC5 `Layer 3 / Layer 4` 硬件扫屏并将 `Layer 5` 切为不透明全屏双缓冲，释放出 **`2,250 KiB`（`0x60177000 .. 0x603A97FF`）连续内存池**，其中 **`0x60200000 .. 0x602FFFFF`（整 1 MiB MMU Section）动态开启 L1/L2 Write-Back Cache 与执行权限**，突破原 `32 KiB` 代码墙与 Strongly-Ordered 慢访存限制。
3. **双前端同后端声明式 UI（方案 A）**：`.FXP` 二进制包内统一存放紧凑的指针无关 `.fxp_ui` 二进制描述表；开发侧既可用 [`ui.json`](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/examples/spectrum_modem/ui.json) 编写界面，也可用 [`fxp_ui.h`](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_ui.h) 的 C99 宏 DSL 在代码中静态声明，两者经 [`fxp_pack.py`](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/tools/fxp_pack.py) 编译生成**逐字节完全一致**的 `.fxp_ui` 表。
4. **物理按键与旋钮完全接管**：插件运行期间彻底屏蔽原厂突变弹窗，面板按键与五路编码器经 FXP 路由器按策略分配，同时保留 `PWR/LOCK`、`SWR` 保护与 `PTT` 超时租约等底层安全链路。

---

## 2. 硬件资源与 `2,250 KiB` 内存分区

| 物理地址区间 | 大小 | 硬件 Cache 属性 | 用途说明 |
| :--- | ---: | :--- | :--- |
| `0x60000000 .. 0x60176FFF` | `1,500 KiB` | Uncached (`SO`) | **`Layer 5` 双缓冲（`2 × 750 KiB`）**：宿主 UI 渲染（桌面、顶栏、控件、模态窗、画布合成） |
| `0x60177000 .. 0x60186FFF` | `64 KiB` | Uncached (`SO`) | **Host 保留区**：挂载当前 `.fxp_ui` 模式表与宿主状态槽 |
| `0x60187000 .. 0x601FFFFF` | `484 KiB` | Uncached (`SO`) | **`FXP_MEM_DMA` 内存池**：离屏 `CANVAS` 像素缓冲、Audio RX/TX DMA 环 |
| `0x60200000 .. 0x6025FFFF` | `384 KiB` | **WB Cached + Exec** | **插件代码与 BSS 加载区**（[`fxp_plugin.ld`](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/ld/fxp_plugin.ld) 固定链接基址 `0x60200000`） |
| `0x60260000 .. 0x602FFFFF` | `640 KiB` | **WB Cached + RW** | **`FXP_MEM_FAST` 高速堆**：FFT/Goertzel/解调器/图像编解码热数据（允许非对齐访问） |
| `0x60300000 .. 0x603A97FF` | `678 KiB` | Uncached (`SO`) | **`FXP_MEM_BULK` 大容量池**：多页瀑布历史、SSTV 原图帧、日志索引缓存 |

> **关键设计**：插件退出返回桌面时，[`fxp_host_core.c`](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/host/fxp_host_core.c) 自动以 `O(1)` 复位 `DMA / FAST / BULK` 三个线性池并关闭遗留 TX/RX；退回原厂主界面前清零整个 `2,250 KiB` 区域并恢复 `0x60200000` 的 Strongly-Ordered MMU 属性。

---

## 3. `.FXP` v1.0 二进制打包规范（[`fxp_manifest.h`](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_manifest.h)）

插件文件存放于 `I:\FTX-1\PLUGINS\<NAME>.FXP`，私有持久数据沙箱自动挂载在 `I:\FTX-1\PLUGINS\DATA\<plugin_id>\`。

```text
+0x000  [512 B 定长头部 struct fxp_manifest] (1 个 SD 扇区，启动器扫描免全读)
          magic = "FXP1", format_version = 1, target_abi = 0x0100
          plugin_id[20], title[28], author[16], version[12], summary[52]
          category, flags, capabilities (RX / TX / RIG_CTRL / SD_STORAGE / KNOB_CAPTURE)
          load_base (0x60200000), entry_offset (0), ui_offset, ui_size, code_offset, code_size, bss_size
          icon_palette[16] (RGB565) + icon_24x24_4bpp[288]
          payload_crc32 (IEEE), header_crc32 (IEEE)
+0x200  [.fxp_ui 二进制 UI 节点表] (ui_size 字节，16B 对齐填充)
+code   [ARM Cortex-A9 代码/只读/初始数据镜像] (entry table 位于偏移 0)
```

---

## 4. 双前端声明式 UI 系统（[`fxp_ui.h`](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_ui.h)）

### 4.1 屏幕标准划分（`800 × 480`）
- **系统顶栏（`y = 0..35`，`36 px`）**：宿主自动绘制 `RX/TX` 徽章、VFO 大字频率、电台模式、S 表/发射功率条、UTC/GPS 时间，以及**非阻塞瞬态 HUD 条**（`VOL` / `SQL` / `VFO`）。
- **插件主工作区（`y = 36..431`，`800 × 396 px`）**：支持页面导航栈（`push_page` / `pop_page`）与绝对/父容器相对布局。
- **底部软键栏（`y = 432..479`，`48 px`）**：6 个等宽软键槽（`slot 0..5`），通常将 `slot 0` 设为 `BACK`。

### 4.2 内置 14 种控件与 3 种系统级弹窗
- **布局与显示**：`PANEL`、`ROW`、`COL`、`LABEL`（支持 `%d`/`%s`）、`METRIC`（`2x` 醒目大数值卡片）、`PROGRESS`、`METER`、`LIST`（虚拟滚动日志表）、`CANVAS`（挂载 `FXP_FMT_RGB565` 或 `FXP_FMT_INDEXED8` 离屏缓冲，支持触摸/拖拽坐标回传）。
- **交互控件**：`BUTTON`、`TOGGLE`、`SELECT`（`|` 分隔枚举）、`STEPPER`（左右半区步进或 `FUNC` 锁定旋钮调参）、`TEXT_INPUT`（点击自动弹系统全屏键盘）。
- **系统级通用弹窗**：`open_keyboard()`（ASCII/呼号/数字键盘）、`open_file_picker()`（沙箱目录分页文件选择框）、`open_confirm()` + `toast()`。

---

## 5. 插件 C ABI 与线程/浮点保证（[`fxp_sdk.h`](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_sdk.h)）

### 5.1 线程与 VFP/NEON 约定
所有插件回调（`on_init`、`on_event`、`on_audio_rx`、`on_tick`、`on_stop`）**全部由宿主的 `fxp-worker` 线程串行派发**，且宿主在进入线程前自动开启并保存/恢复 VFPv4/NEON 上下文。
- 插件可直接用 `-mfpu=neon-vfpv4 -mfloat-abi=softfp` 自由编写浮点 DSP 代码，**绝不会污染原厂无 VFP 上下文的 UI 主线程**。
- 插件只需更新 `ui.set_int()`、`ui.set_str()`、`ui.list_append()` 或 `ui.canvas_invalidate()`，宿主在 `lcd-ui` 线程（`30 fps`）自动无锁合成到 `Layer 5`。

### 5.2 插件导出入口与宿主服务表
- **导出结构体 `struct fxp_plugin_entry`**：通过 `FXP_DECLARE_PLUGIN(on_init, on_event, on_audio_rx, on_tick, on_stop)` 放在 `.fxp_entry` 段首（偏移 `0`）。
- **宿主服务 `struct fxp_host_api` 六大子模块**：
  1. `sys`：`now_ms` / `now_us` / `get_utc` / `mem_alloc(FXP_MEM_FAST|BULK|DMA)` / `mem_avail` / `log_msg` / `request_exit`
  2. `radio`：`get_state` / `set_freq_hz` / `set_mode` / `set_filter_hz`（需 `FXP_CAP_RIG_CTRL`）
  3. `audio`：`rx_enable` / `tx_available` / `tx_begin(lease_ms)` / `tx_write_pcm` / `tx_drained` / `tx_end` / `tx_abort`（需 `FXP_CAP_AUDIO_RX/TX`，上限 `180 s` 租约看门狗）
  4. `input`：`set_dial_mode` / `show_hud` / `set_key_passthrough`
  5. `ui`：`push_page` / `pop_page` / `set_int` / `set_str` / `list_*` / `canvas_bind` / `gfx_*` / `open_keyboard` / `open_file_picker` / `open_confirm` / `toast`
  6. `storage`：`config_load` / `config_save`（带 CRC32 信封）/ 沙箱 `fopen`/`fread`/`fwrite`/`fclose`/`remove` / 跨插件统一 `qso_log_append`/`qso_is_worked`

---

## 6. 全量按键与五路编码器接管路由表（[`fxp_input.h`](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_input.h)）

| 输入源 | 默认路由策略 | 行为说明 |
| :--- | :--- | :--- |
| `FXP_KEY_PWR_LOCK` (`0x031F`) | **硬件安全直通** | 永远透传给 `MAIN`，保障电源锁与关机正常响应 |
| `FXP_KEY_BACK` (`0x030A`) | 宿主分层返回 | 短按：关闭弹窗 → 返回上一页 → 通知/退出插件回桌面 → 退出桌面回原厂；长按：强制中止 TX 并立即退回桌面 |
| `FXP_KEY_FUNC` (`0x0322`) | 焦点激活/锁定 | 锁定/解锁当前 `STEPPER`/`SELECT` 控件以供旋钮调节，或触发按钮 |
| 其余 15 个面板键（`BAND`/`MODE`/`FAST` 等） | **完全拦截转交插件** | 派发 `FXP_EV_KEY` 给插件，原厂不再弹出干扰窗口；插件可按需调 `set_key_passthrough` 放行单键 |
| `FXP_DIAL_FUNC` | `HOST_FOCUS` | 默认在控件间移动焦点；按一次 `FUNC` 锁定后直接步进参数值 |
| `FXP_DIAL_VOL` / `SQL` / `MAIN` | `RADIO_HUD` | **透传给 `MAIN` 调节电台的同时屏蔽原厂弹窗**，仅在 FXP 顶栏浮现 `1.5 s` 黄色 HUD 徽章；插件可切换 `MAIN` 为 `PLUGIN` 直接拿步进值调光标 |
| `FXP_DIAL_SUB` | `PLUGIN`（若声明 `KNOB_CAPTURE`） | 默认直接作为 `FXP_EV_DIAL` 送入插件（如调节瀑布图游标） |

---

## 7. Milestone 2 实机固件接入蓝图（DISPLAY V01-10 + MAIN V01-13）

> 本节记录下一步把已验证的 [`fxp/host/`](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/host/fxp_host_core.c) 接入实机固件所需对接点（当前 Milestone 1 未改动任何原厂固件文件）：

1. **5 帧跳表物理重排**（[merge_display.py](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/patch/merge_display.py) 三处跳表 `0x448c4`、`0x44d4c`、`0x44db4`）：保持 5 帧数量不变，重排为 `L5=[0x60000000, 0x600BB800]`、`L4=[0x60177000, 0x60232800]`、`L3=0x602EE000`，平时 5 帧全双缓冲零变化。
2. **进入/退出 FXP 硬件切换序列**：
   - 进入：`FUN_60460af4(3); FUN_60460af4(4); FUN_60460af4(6); FUN_60460a6c(5, 1); FUN_60444f68(1);` → 调用原厂 `0x60402d9c(0x60200000, 0x100000)` 开启 `1 MiB` WB Cache 并设置可执行。
   - 运行中：在 `FUN_6044367c` 旁路 `0x604438f8..0x60443ae4` 与 `FUN_60424914`，在 `FUN_60441ff8` 旁路像素分支仅保留 `STOCK_UI` 更新，在 `FUN_60460b44` 跳过 `L4` 翻转与 DMA 拷贝仅翻转 `L5`，并在 `0x604128B0`（`E0` 按键发送）与 `0x60414EB0`（`E1` 旋钮发送）钩入 `fxp_host_on_key` / `fxp_host_on_dial`。
   - 退出：停插件 → `0x60402f50(0x60200000, 0x100000)` 刷清缓存并还原 `0x60210C02` + `0x60402d80()` → 清零 `2,250 KiB` 与 `Layer 5` → `FUN_60460a6c(5, 0)` + `FUN_60460b0c(3/4/6)` → `FUN_604410d0` 一次性完整重绘原厂主界面。
3. **`MAIN V01-13` 统一入口**：`FUNC` 菜单单按钮 `PLUGINS` 切换通用态 `FXP_ACTIVE`，沿用现有 `0xE8 0xF8` 发射租约看门狗（支持全部音频调制模式，并允许由 `CAT` 路径下发调频与切模式）。
