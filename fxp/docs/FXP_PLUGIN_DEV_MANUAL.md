# FTX-1 扩展插件平台（FXP v1.0）统一开发手册

> 适用固件基线：`DISPLAY V01-10 (RZ/A1H Cortex-A9)` + `MAIN V01-13 (RX651)`  
> 目标 ABI：`FXP_ABI_VERSION = 0x0100` ｜ 封装格式：`FXP1` (`v1`) ｜ UI 表格式：`FUI1` (`v1`)

本手册统一规范基于 **FXP（FTX-1 Extension Platform）** 开发、编译、打包、仿真与实机部署第三方全屏插件的全部硬件约定、SDK 接口、UI 规范与工具链流程。

---

## 目录

1. [平台概览与硬件内存架构](#1-平台概览与硬件内存架构)
2. [四大硬件开发红线（必读）](#2-四大硬件开发红线必读)
3. [SD 卡目录结构与 `.FXP` 封装规范](#3-sd-卡目录结构与-fxp-封装规范)
4. [插件生命周期、回调与内存/浮点约定](#4-插件生命周期回调与内存浮点约定)
5. [声明式 UI 开发指南（`ui.json` 与 C-DSL 双前端）](#5-声明式-ui-开发指南uijson-与-c-dsl-双前端)
6. [输入交互、按键透传与原厂点击音约定](#6-输入交互按键透传与原厂点击音约定)
7. [宿主 SDK API 完整速查表](#7-宿主-sdk-api-完整速查表)
8. [从零开发、编译、打包与测试全流程](#8-从零开发编译打包与测试全流程)
9. [实机部署、常见故障排查与三键 Recovery](#9-实机部署常见故障排查与三键-recovery)

---

## 1. 平台概览与硬件内存架构

### 1.1 双核协同架构

FXP 平台在不破坏原厂无线电后台业务的前提下，由两颗 MCU 协同接管前端展示与硬件桥接：

| 处理器 | 固件基线 | 职责分工 |
| --- | --- | --- |
| **DISPLAY（Renesas RZ/A1H, ARM Cortex-A9 + VFPv3-D16）** | `FTX-1_DISPLAY_V0110.SFL` | 接管 VDC5 Layer 5 双缓冲全屏渲染（800×480 RGB565）、启动器 UI、装载并运行 `.FXP` 插件代码、16 kHz RX/TX 音频 DMA 环路、专用 `fxp-io` SD/FatFs 任务、触摸/按键/旋钮分发 |
| **MAIN（Renesas RX651）** | `FTX-1_MAIN_V0113.SFL` | 在 `FUNC` 菜单挂载统一 `PLUGINS` 入口，处理 VFO 调频/模式/滤波切换、限时 PTT TX 租约、101 点硬件 SWR 扫频桥（`FXP_OP_SWR_CTRL`）、原厂按键（含 `PWR/LOCK`、`S-DX` 截屏）与原厂按键提示音（`FXP_OP_BEEP`） |

### 1.2 实机内存布局（`0x60100000` 动态 MMU WB-Cached + 保留原厂 5-FB 结构）

进入 FXP 平台时，宿主先通过 `fxp_fb_get` 钩子将原厂背景图层（FB `0..4`）统一隔离重定向至 `L4-B` 收容池，再动态将无活跃硬件 DMA 的 `1 MiB` 区间 **`0x60100000 .. 0x601FFFFF`** 的 L1 MMU 段描述符（`0x606DD804`）从 Strongly-Ordered (`0x60110C02`) 切换为 **WB-Cached 全速可读写可执行（`0x60100C0E`）**（退出 FXP 时先清理失效 L1 Cache 再无痕还原 `0x60110C02`）：

| 物理地址范围 | 容量 | 内存属性 | 平台用途与约定 |
| --- | --- | --- | --- |
| `0x60000000 .. 0x600BB7FF` | `750 KiB` | VRAM (Uncached) | **Layer 5 Buffer A (`L5-A`)**：800×480 RGB565 前/后双缓冲之一 |
| **`0x60100000 .. 0x6013FFFF`** | **`256 KiB`** | **WB-Cached Executable** | **插件可执行代码槽（`FXP_PLUGIN_LOAD_BASE = 0x60100000`）**：`.text + .rodata + .data + .bss` 静态镜像总上限，加载后自动执行 D-Cache 刷写与 I-Cache 失效 |
| **`0x60140000 .. 0x601FFFFF`** | **`768 KiB`** | **WB-Cached Normal RAM** | **`FXP_MEM_DMA` + `FXP_MEM_BULK` 共享双向连续大池**（DMA 从低址向上分配，BULK 从高址向下分配，全速 L1 D-Cache 加速，可用于 Canvas 帧缓冲、瀑布图矩阵等） |
| `0x60217000 .. 0x602326FF` | `109.75 KiB` | VRAM (Uncached) | **音频 DMA 缓冲池 `AD`**：RX 8×2000 采样槽 + TX 8×`0x2260` DMA 帧（宿主内部管理） |
| `0x60232700 .. 0x602327FF` | `256 B` | VRAM (Uncached) | 紧邻 `L5-B` 下方的 **Canary 越界警戒尾**（运行期监控写穿） |
| `0x60232800 .. 0x602EDFFF` | `750 KiB` | VRAM (Uncached) | **Layer 5 Buffer B (`L5-B`)**：800×480 RGB565 前/后双缓冲之二 |
| `0x602EE000 .. 0x603A97FF` | `750 KiB` | VRAM (Uncached) | **`L4-B` 原厂绘图隔离收容池**：在 FXP 运行期间吸收原厂残留绘图，防止踩写插件数据 |
| `0x607BF000 .. 0x607BFFEF` | `~4 KiB` | WB-Cached | DISPLAY HAL 共享状态结构体 `DS` |
| 原厂 `app_pool`（完整 384 KiB） | `224 KiB` (`FXP_MEM_FAST`) + `16 KiB` UI + `RT` | **WB-Cached Normal RAM** | 宿主运行时 `RT`、16 KiB `.fxp_ui` 解析表、专用 `fxp-io` 栈及 **`FXP_MEM_FAST`（224 KiB）** |

> [!IMPORTANT]
> 头文件 `fxp_types.h` 中的 `FXP_ARENA_BASE` / `FXP_FAST_POOL_BASE` / `FXP_BULK_POOL_BASE` 仅用于 PC 模拟器默认初始化；在真实硬件与 Unicorn 固件环境中，宿主会调用 `fxp_host_configure_memory()` 将上述真实物理地址映射注入各个内存池。插件切勿硬编码内存地址，始终通过 `host->sys.mem_alloc()` 获取指针。

---

## 2. 四大硬件开发红线（必读）

违反以下任意一条红线都会直接导致**实机硬卡死（Data/Alignment Abort）、黑屏穿透或链接失败**：

1. **红线 1：内存对齐与池分工规范（`-mstrict-align` + `FAST` / `DMA` / `BULK`）**
   - `FXP_MEM_FAST`（`224 KiB`）与 `FXP_MEM_DMA` / `FXP_MEM_BULK`（`768 KiB` @ `0x60140000..0x601FFFFF`）在实机运行期间均为 **WB-Cached 普通 RAM**，但 PC 模拟器及其他兼容性场景下仍可能使用普通缓冲区，因此编译插件**仍必须开启 `-mstrict-align`**，且按标准结构体自然对齐申请内存（`align >= 4`/`8`/`32`）。
   - 推荐分工：**应用主状态结构体、DSP/FFT 工作区优先向 `FXP_MEM_FAST` 申请；Canvas RGB565 像素缓冲、瀑布图矩阵与大数据块向 `FXP_MEM_DMA` / `FXP_MEM_BULK` 申请**。

2. **红线 2：Layer 5 硬件 Chroma-Key 透明色值 `0x0000`**
   - RZ/A1H VDC5 将 Layer 5 的 RGB565 像素值 **`0x0000` 视为硬件透明关键色**，会直接透出底层隔离区内容或杂色。
   - 绘制纯黑像素或背景时，一律使用 **`FXP_COL_BLACK` (`0x0821`)**。
   - 宿主提供的 `gfx_*` 绘图函数（如 `gfx_fill_rect`、`gfx_text`）已内置 `nonkey()` 映射会自动将 `0x0000` 转为 `0x0821`；但**插件直接写入绑定了 `FXP_FMT_RGB565` 的自定义 Canvas 像素缓冲区时，务必自行保证不写入 `0x0000`**（例如用 `FXP_COL_BLACK = 0x0821`）。

3. **红线 3：`256 KiB` 静态镜像上限**
   - 链接脚本 [fxp_plugin.ld](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/ld/fxp_plugin.ld) 强制检查：`(.text + .rodata + .data + .bss) <= 256 KiB (0x40000)`。
   - **禁止在全局或 `static` 变量中定义大数组**（否则直接撑爆 `.bss`）。插件全局静态变量原则上只保留宿主指针 `H` 与应用状态指针 `S`（共 8 字节），其余全部内存均在 `on_init()` 中通过 `host->sys.mem_alloc()` 动态申请。

4. **红线 4：60 Hz 非阻塞回调 + Freestanding 无 libc 环境**
   - `on_init`、`on_event`、`on_audio_rx`、`on_tick`、`on_stop` 全部在 DISPLAY 的 `lcd-ui` 线程上下文以 **~60 Hz（16 ms 节拍）** 运行。
   - **严禁在回调内使用死循环、长延迟忙等待或阻塞等待外部事件**；耗时计算或状态机（如 SWR 扫频、文件读写、调制发送）应拆分在 `on_tick` 中做有限步进轮询。
   - 插件采用 `-nostdlib -ffreestanding -fno-builtin` 编译，**不可调用标准 C 库函数**（`printf`、`snprintf`、`memcpy`、`memset`、`strlen`、`malloc` 等均不存在）；请手写短小 `static` 辅助函数，并在 `stdio` 需求上使用 UI 模板格式化或 `host->ui.set_str`。

---

## 3. SD 卡目录结构与 `.FXP` 封装规范

### 3.1 SD 卡标准目录树

平台在 microSD 卡上统一约定如下目录结构：

```text
I:\FTX-1\
├── PLUGINS\
│   ├── SPECTRUM.FXP              # 推荐 FAT 8.3 大写文件名，最多识别 16 个 .FXP
│   ├── SWR.FXP
│   ├── MYAPP.FXP                 # 新开发的插件放置于此
│   └── DATA\
│       └── <plugin_id>\          # 每个插件专属沙箱目录（自动创建）
│           ├── config.bin        # config_save() / config_load() 持久化文件
│           └── ...               # fopen()/fread()/fwrite() 相对路径根
└── LOG\
    └── FXP_LOG.ADI               # qso_log_append() / qso_is_worked() 共享 ADIF 日志
```

> [!NOTE]
> 所有固件层 SD 文件操作都会自动通过专属的 **`fxp-io` NORTi 任务（优先级 6，12 KiB 栈）**串行代理执行，避免 FatFs 长路径与栈深影响 `lcd-ui` 主渲染任务。

### 3.2 `.FXP` 二进制文件格式（`512 B Header + Payload`）

每个 `.FXP` 文件由 [fxp_pack.py](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/tools/fxp_pack.py) 生成，结构严格对齐 SD 扇区：

| 偏移 | 长度 | 内容 | 说明 |
| --- | --- | --- | --- |
| `0x000 .. 0x1FF` | `512 B` | `struct fxp_manifest` | 1 个 SD 扇区，含 Magic `0x31505846 ("FXP1")`、ABI 版本 `0x0100`、元数据、权限掩码、`load_base = 0x60100000`、24×24 4bpp 图标调色板及像素、双 CRC32 |
| `0x200 ..` | `ui_size` | `.fxp_ui` 二进制 UI 表 | Magic `0x31495546 ("FUI1")`，4 字节对齐，最高上限 `16 KiB` |
| `code_offset ..` | `code_size` | 可加载 ARM 镜像 | 从 `ELF` 提取的 `.text + .rodata + .data` 连续平展镜像；实机加载至 `0x60100000` 并随后清零 `bss_size` |

双 CRC32 校验约定：
- `payload_crc32` (`0x1F8`)：`~crc32(~0, file[0x200 .. eof))`
- `header_crc32` (`0x1FC`)：`~crc32(~0, file[0x000 .. 0x1FC))`（启动器扫描阶段即校验头部 CRC 与镜像大小，启动时再完整校验 Payload CRC）

### 3.3 `manifest.json` 字段与权限矩阵

插件目录下放置 `manifest.json` 供打包器读取：

```json
{
  "id": "myapp",
  "title": "My FXP Utility",
  "author": "BD1ABC",
  "version": "1.0.0",
  "summary": "Short description shown in FXP Launcher",
  "category": "utility",
  "flags": [],
  "capabilities": ["rig_ctrl", "sd_storage"],
  "fast_heap_kb": 64
}
```

字段约束（超出长度将被截断为 C 字符串）：

| 字段 | 最大长度 | 说明 / 可选值 |
| --- | --- | --- |
| `id` | `19` 字符（小写 slug） | **全局唯一标识**；直接决定 `DATA\<plugin_id>\` 沙箱目录路径 |
| `title` | `27` 字符 | 启动器卡片和 TopBar 显示标题 |
| `author` | `15` 字符 | 作者署名（INFO 弹窗展示） |
| `version` | `11` 字符 | 版本号字符串 |
| `summary` | `51` 字符 | 启动器详情页摘要 |
| `category` | 枚举 | `"modem"`(0) / `"decoder"`(1) / `"analyzer"`(2) / `"logger"`(3) / `"utility"`(4) |
| `flags` | 数组 | `"hide_topbar"` (`1<<0`)、`"hide_softbar"` (`1<<1`)、`"intercept_back"` (`1<<2`) |
| `capabilities` | 权限数组 | 见下表，**未声明的权限调用对应宿主 API 将被安全拒绝** |
| `fast_heap_kb` | 整数 | 建议的 `FXP_MEM_FAST` 容量提示（KiB，默认 `64`） |

**6 项能力权限（`enum fxp_capability`）**：

| 权限名 | 位掩码 | 放行的 SDK API 范围 |
| --- | --- | --- |
| `"audio_rx"` | `1 << 0` | `host->audio.rx_enable()` 及接收 `on_audio_rx()` 16 kHz PCM 回调 |
| `"audio_tx"` | `1 << 1` | `host->audio.tx_begin()` / `tx_write_pcm()` / `tx_end()` 等发射音频流控制 |
| `"rig_ctrl"` | `1 << 2` | `host->radio.set_freq_hz()` / `set_mode()` / `set_filter_hz()` |
| `"sd_storage"` | `1 << 3` | `host->storage.config_*`、`fopen`/`fread`/`fwrite`/`remove`、`qso_log_append` |
| `"knob_capture"` | `1 << 4` | `host->input.set_dial_mode(..., FXP_DIAL_ROUTE_PLUGIN)` 接管物理旋钮 |
| `"swr_sweep"` | `1 << 5` | `host->swr.open()` / `start()` / `stop()` / `close()` / `poll()` |

**图标约定**：打包时可通过 `--icon icon.png` 传入任意 PNG/BMP，自动缩放并量化为 24×24 16 色 4bpp 图标；省略 `--icon` 时 `fxp_pack.py` 会按 `category` 配色自动生成首字母徽章图标。

---

## 4. 插件生命周期、回调与内存/浮点约定

### 4.1 入口声明宏

每个插件**必须且仅能在一个 `.c` 文件中**调用 `FXP_DECLARE_PLUGIN` 宏（定义位于 [fxp_sdk.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_sdk.h)）：

```c
FXP_DECLARE_PLUGIN(on_init, on_event, on_audio_rx, on_tick, on_stop);
```

该宏将 `struct fxp_plugin_entry` 放在 `.fxp_entry` 段（镜像偏移 `0x000`）。无需实现的回调可直接填 `NULL`。

### 4.2 五大回调契约

| 回调原型 | 触发时机与职责 | 返回值 / 约束 |
| --- | --- | --- |
| `int on_init(const struct fxp_host_api *host)` | 加载插件且 BSS 清零后触发。保存 `host`、校验 `abi_version`、申请内存、绑定 Canvas、加载 `config_load`、初始化 State 值、配置旋钮/按键路由 | 返回 `0` 启动成功；返回非 `0` 中止加载并由宿主重置池回退启动器 |
| `void on_event(const struct fxp_event *ev)` | 用户操作按钮/软键/控件、触摸 Canvas、按下未拦截物理按键、旋转被捕获旋钮、电台状态变化或模态弹窗结束时触发 | 禁止阻塞 |
| `void on_audio_rx(const int16_t *pcm, size_t samples, uint32_t first_sample, uint32_t capture_ms)` | 仅当声明 `audio_rx` 且调用 `rx_enable(1)` 后到达，在主循环帧前排空交付 16 kHz 单声道 `int16_t` PCM 帧 | 处理耗时须远小于 16 ms，避免溢出 8 槽环形缓冲 |
| `void on_tick(uint32_t now_ms)` | 每渲染帧约 `60 Hz` 调用一次，用于刷新实时仪表、瀑布滚动、状态轮询（如 `swr.poll`）、节拍状态机 | 不做无意义的全量重刷，按需更新 `set_int`/`canvas_invalidate` |
| `void on_stop(void)` | 用户按 `BACK` 退出或插件调用 `sys.request_exit()` 时调用。**务必在此关闭 `rx_enable(0)`、`tx_abort()`、`swr.close()` 等硬件占用** | 无需释放 `mem_alloc` 内存 |

### 4.3 Bump Arena 零泄漏内存模型

平台采用无碎片的 **Bump Arena** 模型：

- **`host->sys.mem_alloc(bytes, align, pool_flags)`**：
  - `FXP_MEM_FAST`：从 `224 KiB` WB-Cached Normal RAM 分配（**主结构体 `S`、浮点数组、FFT/DSP、文件行缓存必须用此池**）。
  - `FXP_MEM_DMA`：从 `768 KiB` WB-Cached 共享大池（`0x60140000..0x601FFFFF`）低址向上递增分配（适合线性帧缓冲、Audio 缓冲区）。
  - `FXP_MEM_BULK`：从 `768 KiB` WB-Cached 共享大池高址向下递减分配（适合大尺寸历史矩阵、瀑布屏数据）。
  - 可按位或上 **`FXP_MEM_ZERO`** 自动清零返回内存。
- **`host->sys.mem_avail(pool_flags)`**：查询指定池剩余可用字节数。
- **自动回收**：插件**没有 `free()`**，当 `on_stop()` 返回退出插件后，宿主立即将三个内存池复位清零，确保多次切换插件零碎片、零泄漏。

### 4.4 VFPv3-D16 硬件浮点规则

实机 `fxp_display.c` 已使用 `fxp_vfp_call` 包装对插件 5 个回调的全部调用：自动开启 `CPACR`/`FPEXC`、在栈上保护/恢复原厂 `d0..d15` 与 `FPSCR`，并确保 **8 字节 AAPCS 栈对齐**。

插件可放心使用 `float` / `double`（例如 Goertzel 滤波、FFT、dB 换算），但必须满足：
1. 编译参数固定携带 `-mfpu=vfpv3-d16 -mfloat-abi=softfp -ffp-contract=off`；
2. 浮点数组/状态务必放置在 `FXP_MEM_FAST` 中（勿放在 `DMA/BULK` Strongly-Ordered 显存里，避免 VFP `vldr`/`vstr` 触发对齐/总线异常）；
3. `-nostdlib` 下勿直接调用 `<math.h>` 的动态符号（如需 `sin`/`cos`/`sqrt` 等，可使用轻量化查表、多项式逼近或内置 VFP 单精度/双精度指令 `__builtin_sqrtf` 等不依赖 `libm` 外部函数的写法）。

---

## 5. 声明式 UI 开发指南（`ui.json` 与 C-DSL 双前端）

### 5.1 屏幕分区与坐标约定

FXP 全屏分辨率为 **`800 × 480` RGB565**，标准布局分三段：

```text
y = 0   ┌───────────────────────────────────────────────────────────┐
        │ TopBar (36 px): RX/TX | VFO Freq | Mode | S/PO | HUD | UTC│  <- 宿主自动维护
y = 36  ├───────────────────────────────────────────────────────────┤
        │                                                           │
        │ Body (800 × 396 px):                                      │
        │   页面根容器 (parent_id = 0) 坐标原点 (0,0) = 屏幕 (0,36)   │
        │   支持多页面堆栈 (push_page / pop_page)，最多 8 层          │
        │                                                           │
y = 432 ├──────────┬──────────┬──────────┬──────────┬──────────┬────┤
        │  Slot 0  │  Slot 1  │  Slot 2  │  Slot 3  │  Slot 4  │ S5 │  <- 底部 6 个软键 (48 px)
y = 480 └──────────┴──────────┴──────────┴──────────┴──────────┴────┘
```

- **隐藏系统栏**：在 `manifest.json` 的 `flags` 或 `ui.json` 页面属性中设置 `hide_topbar` / `hide_softbar`，可将对应区域空间并入 Body（全屏最高可扩至 `800×480`）。
- **子控件相对坐标**：当控件设置 `parent_id != 0` 时，其 `(x, y)` 相对于父容器左上角计算；`w: 0` 或 `h: 0` 填充父容器尺寸。

### 5.2 宿主硬性容量上限表

设计 UI 与数据绑定时，严禁越过以下宿主运行时静态数组上限（定义在 [fxp_host_core.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/host/fxp_host_core.h)）：

| 常量 | 上限值 | 说明 |
| --- | --- | --- |
| `FXP_HOST_MAX_APPS` | `16` | SD 卡最多扫描显示的 `.FXP` 数量 |
| `FXP_HOST_MAX_PAGES` | `8` | 单插件最多页面数 & 页面堆栈深度 |
| `FXP_HOST_MAX_SOFTKEYS` | `32` | 单插件所有页面的软键总数上限 |
| `FXP_HOST_MAX_WIDGETS` | `64` | 单插件所有页面的控件总数上限 |
| `FXP_HOST_MAX_STATES` | `64` | 整数与字符串状态槽 ID 范围：`0 .. 63`（推荐 `1 .. 63`） |
| `FXP_HOST_STR_CAP` | `48` | 字符串状态最大字节长度（含 `\0`） |
| `FXP_HOST_LIST_ROWS` | `48` | 每个 `list` 控件最多保留行数（超出自动滚动淘汰旧行） |
| `FXP_HOST_LIST_CAP` | `76` | `list` 每行最大字节长度（含 `\0`，最多支持 4 个同时存在的 `list`） |
| `FXP_HOST_MAX_CANVASES` | `4` | 同时绑定的 `canvas` 控件上限 |
| `.fxp_ui` 二进制上限 | `16 KiB` | `16 + pages*32 + softkeys*24 + widgets*96 <= 16384 B` |

### 5.3 双前端方案：`ui.json`（推荐）vs C99 宏 DSL

两种声明方式在打包后生成的 `"FUI1"` 二进制表**逐字节完全等价**：
- **方式 A（推荐）：独立 `ui.json`** — 结构清晰易维护，打包时通过 `--ui ui.json` 注入。
- **方式 B：C99 宏 DSL（[fxp_ui.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_ui.h)）** — 用 `FXP_DEFINE_UI_SCHEMA(...)` 编译进 ELF `.fxp_ui` 段，适合单文件极限发布；打包时省略 `--ui` 即可自动提取。

### 5.4 14 种控件类型与 JSON 属性对照

所有控件均有公共属性：`id` (`1..65535`), `page_id`, `parent_id` (`0` 为页面 Body), `type`, `style`, `x`, `y`, `w`, `h`, `label` (≤23 字符)。

| `type` | 功能说明 | 核心专属属性 | 交互行为与回调事件 |
| --- | --- | --- | --- |
| `panel` | 带标题圆角卡片容器 | `bg`, `label` | 静态分组容器，可作为其他控件的 `parent_id` |
| `row` / `col` | 逻辑容器 | `x, y, w, h` | 组织布局层级（注：当前布局解析器按父容器绝对/相对坐标定位） |
| `label` | 单行文本标签 | `state_id`, `fmt` (`"%s"`/`"%d"`), `fg` | 只读显示；支持 `label` + `fmt` 模板拼接格式化 |
| `metric` | 大号数值 KPI 卡片 | `state_id`, `unit` (`"%d Hz"`), `fg`, `bg` | 2 倍放大字体高亮展示数值/文本状态 |
| `button` | 触发按钮 | `event_id`, `style` | 点击或焦点下按 `FUNC` 触发 `FXP_EV_ACTION (id = event_id)` |
| `toggle` | 二态开关 (`ON`/`OFF`) | `state_id`, `event_id` | 自动翻转 `state_id` (`0`/`1`) 并触发 `FXP_EV_VALUE_CHANGED (param = 0/1)` |
| `select` | 多选项选择器 | `state_id`, `event_id`, `options` (`["A","B"]` 或 `"A\|B"`) | 点击循环切换；或用 `FUNC` 锁定焦点后旋转旋钮调节；触发 `FXP_EV_VALUE_CHANGED (param = idx)` |
| `stepper` | 数值步进器 (`-` / `+`) | `state_id`, `event_id`, `min`, `max`, `step`, `unit` | 触摸左半减、右半加，或聚焦锁定后拧旋钮；触发 `FXP_EV_VALUE_CHANGED (param = val)` |
| `text_input` | 文本输入框 | `state_id`, `event_id`, `maxlen`, `kb_mode` (`"ascii"`/`"callsign"`/`"numeric"`), `hint` | 点击自动弹出对应模态键盘；提交后更新 `state_id` 并触发 `FXP_EV_TEXT_SUBMIT` |
| `progress` | 进度条 | `state_id`, `max`, `fg` | 按 `state_id / max` 渲染填充比例 |
| `meter` | 电平表 / S-Meter 条 | `state_id`, `max`, `fg` | 渲染进度/电平条与标题 |
| `list` | 多行可滚动列表 | `event_id`, `cols` | 通过 `list_clear`/`list_append`/`list_set_row` 写入（制表符 `\t` 分列）；点击某行触发 `FXP_EV_LIST_SELECT (param = row)` |
| `canvas` | 自定义像素绘图区 | `event_id` | 通过 `canvas_bind` 绑定显存/内存数组；支持 `DOWN`/`MOVE`/`UP` 触摸拖拽并派发 `FXP_EV_CANVAS_TOUCH` |

**样式枚举（`style`）**：`"default"`(0), `"primary"`(1, 蓝), `"danger"`(2, 红), `"amber"`(3, 琥珀), `"muted"`(4, 灰), `"card"`(5, 卡片)。

**内置颜色名称（也可直接写 `"#RRGGBB"` 或 `"0xXXXX"` RGB565）**：
`"bg"`(`0x0862`), `"topbar"`(`0x10A3`), `"panel"`(`0x18E4`), `"panel_alt"`(`0x2125`), `"border"`(`0x39E9`), `"focus"`(`0xFD20`), `"accent"`(`0x05BF`), `"green"`(`0x2689`), `"amber"`(`0xFD60`), `"red"`(`0xE186`), `"text"`(`0xFFFF`), `"muted"`(`0x9CF3`)。**再次提醒：实机绘图用黑色请写 `FXP_COL_BLACK` (`0x0821`)！**

### 5.5 软键栏 `slot 0..5` 约定

- **强烈建议每个页面将 `slot: 0` 保留为 `"BACK"` 并设置 `event_id: 0`**：此时宿主点击 `slot 0` 会自动执行与物理 `BACK` 键一致的退栈/退出逻辑，保持全平台交互统一。
- `slot 1..5` 设置 `event_id > 0`；点击后派发 `FXP_EV_ACTION`（`ev->id = event_id`，`ev->param = slot`，`ev->text = label`）。
- 软键可选填 `state_id`（`> 0`）：当该整型状态非 0 时，软键边框与指示会自动高亮激活态（非常适合 `TX TEST`、`SCAN` 等切换状态指示）。

### 5.6 自定义 Canvas 与 `gfx_*` 绘图约定

1. Canvas 像素内存通常从 `FXP_MEM_DMA`（或小于剩余配额的 `FXP_MEM_BULK`）申请。
2. 在 `on_init` 中调用：
   ```c
   S->canvas_px = H->sys.mem_alloc(W * H_PX * sizeof(uint16_t), 32, FXP_MEM_DMA | FXP_MEM_ZERO);
   H->ui.canvas_bind(WIDGET_CANVAS_ID, S->canvas_px, W, H_PX, FXP_FMT_RGB565);
   ```
   - `FXP_FMT_RGB565`：插件构造 `struct fxp_surface s = { S->canvas_px, W, H_PX, W, FXP_FMT_RGB565, 0 };` 后，可直接调用 `H->ui.gfx_fill_rect` / `gfx_rect` / `gfx_line` / `gfx_text` 进行硬件安全绘制（无 Chroma-Key `0x0000` 风险）。
   - `FXP_FMT_INDEXED8`：`uint8_t` 索引矩阵（`0..255`），宿主自动套用内置 256 级瀑布/频谱调色板映射输出，非常适合 FFT 频谱与瀑布图（内存省一半）。
3. 每次重绘 Canvas 后，**必须调用 `H->ui.canvas_invalidate(WIDGET_CANVAS_ID)`** 通知宿主将其推入 Layer 5 后台缓冲并交换显示。

---

## 6. 输入交互、按键透传与原厂点击音约定

### 6.1 物理按键完整路由规则

所有前面板物理按键扫描码定义在 [fxp_input.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_input.h)（动作码：`FXP_KEY_RELEASE = 0`，`FXP_KEY_PRESS = 1`，`FXP_KEY_LONG_PRESS = 2`）：

| 按键枚举 | 扫描码 | 默认行为 | 可否拦截 |
| --- | --- | --- | --- |
| **`FXP_KEY_PWR_LOCK`** | `0x031F` | **永久默认透传原厂处理**：短按触发原厂面板锁定 `LOCK`；长按触发原厂完整安全关机流程 | **不可拦截**（调用 `set_key_pass_through(..., 0)` 亦无效） |
| **`FXP_KEY_SDX`** | `0x0301` | **永久默认透传原厂处理**：短按切换原厂 `Super-DX`；长按触发原厂 BMP 截屏并保存到 SD 卡（宿主自动维护 Layer 5 前台缓冲同步，截屏可直接抓到插件实机画面） | **不可拦截**（保障用户随时截屏与开关机安全） |
| **`FXP_KEY_BACK`** | `0x030A` | 若有模态弹窗则关闭弹窗；否则页面深度 `> 1` 时自动 `pop_page`；在根页则退出插件返回启动器。若 manifest 设置 `intercept_back`，短按先派发 `FXP_EV_BACK_REQUEST` 给插件自行决定是否退出，**长按仍由宿主强制退回** | 可通过 `intercept_back` 拦截短按 |
| **`FXP_KEY_FUNC`** | `0x0322` | 在启动器：短按直接启动当前选中插件；在插件内：短按对 `stepper`/`select`/`list` 切换焦点锁定调参状态，对其他焦点控件等效点击激活 | 未被 `set_key_pass_through` 接管时由宿主导航处理 |
| 其他物理键：`GM`(0x0300)、`PMG`(0x0302)、`BAND`(0x0303)、`MODE`(0x0304)、`SPLIT`(0x0305)、`VM`(0x0306)、`M2V`(0x0307)、`QMB`(0x0308)、`CLAR`(0x0309)、`FAST`(0x030B)、`DISP`(0x030C)、`SUB_DIAL`(0x0320)、`SUB_DSP`(0x0321)、`MAIN_DSP`(0x0323) | `0x0300..0x0323` | 默认向插件派发 `FXP_EV_KEY (id = code, param = action)` | 可调用 `host->input.set_key_pass_through(code, 1)` 将指定键透传回原厂电台逻辑 |

### 6.2 5 路物理旋钮路由约定

旋钮枚举：`FXP_DIAL_MAIN(0)`、`FXP_DIAL_FUNC(1)`、`FXP_DIAL_SUB(2)`、`FXP_DIAL_VOL(3)`、`FXP_DIAL_SQL(4)`。

每种旋钮支持 3 种路由模式（通过 `host->input.set_dial_mode(dial_id, route_mode)` 动态配置）：

| 模式 | 值 | 行为 | 默认覆盖 |
| --- | --- | --- | --- |
| `FXP_DIAL_ROUTE_HOST_FOCUS` | `0` | 移动界面控件焦点；按 `FUNC` 锁定后调整当前聚焦的 `stepper`/`select`/`list` | `MAIN`, `FUNC`, `SUB` 默认此模式 |
| `FXP_DIAL_ROUTE_RADIO_HUD` | `1` | 交由原厂电台调节真实频率/音量/静噪，并在 TopBar 右上角弹出非阻塞黄色 HUD 浮条 | **`VOL` 与 `SQL` 默认始终此模式**（推荐保留） |
| `FXP_DIAL_ROUTE_PLUGIN` | `2` | **需 `knob_capture` 权限**；彻底拦截并向插件派发 `FXP_EV_DIAL (id = dial_id, param = signed_steps)` | 需插件在 `on_init` 显式申请 |

### 6.3 触摸屏原厂点击音（Click Beep）统一约定

框架已经在宿主层与 `MAIN` 固件的 `stock_beep()` 打通（消息 `FXP_OP_BEEP = 0x06`），**完全遵循电台原厂菜单的 BEEP 开关与音量 Config 设置**，插件**无需**也**不应**自行发声：

- **自动短确认音（`tone = 1`）**：触摸按下（`FXP_TOUCH_DOWN`）命中以下有效交互目标时，宿主自动发出原厂触摸滴声：
  - 启动器内的插件卡片、底部软键；
  - 插件内的 `button`、`toggle`、`select`、`stepper`、`text_input`、`list`、`canvas` 及底部有效软键；
  - 模态弹窗（软键盘按键、文件选择器、确认框 `OK`/`CANCEL`、INFO 关闭按钮）。
- **报错 / 拒绝提示音（`tone = 3`）**：数字键盘输入非法字符、超出最大输入长度或启动插件校验失败时，宿主自动播放提示音。
- **静音区域**：触摸屏幕空白背景、只读标签/面板以及滑动（`FXP_TOUCH_MOVE`）/抬起（`FXP_TOUCH_UP`）阶段均**保持静音**，避免拖拽画布时连响。

---

## 7. 宿主 SDK API 完整速查表

### 7.1 事件结构体 `struct fxp_event` 与事件类型

```c
struct fxp_event {
    uint16_t    type;  /* enum fxp_event_type */
    uint16_t    id;    /* event_id / state_id / key_code / dial_id / widget_id */
    int32_t     param;
    const char *text;
};
```

| 事件枚举 (`ev->type`) | `ev->id` | `ev->param` | `ev->text` | 说明 |
| --- | --- | --- | --- | --- |
| `FXP_EV_ACTION` (1) | 控件/软键 `event_id` | 软键为 `slot` (`0..5`)，按钮为 `0` | 软键/按钮 `label` | 按钮或软键触发 |
| `FXP_EV_VALUE_CHANGED` (2) | 控件 `event_id` | 最新整型值 | `NULL` | `toggle` / `select` / `stepper` 变更 |
| `FXP_EV_LIST_SELECT` (3) | `list` 的 `event_id` | 被点击行索引 (`0..count-1`) | 行文本 | 列表行点选 |
| `FXP_EV_TEXT_SUBMIT` (4) | `cb_event_id` | `0` | 提交字符串 | 键盘确认输入完成 |
| `FXP_EV_FILE_PICKED` (5) | `cb_event_id` | 选中索引或 `0` | 选中文件名（取消时为 `NULL`） | 文件选择器回调 |
| `FXP_EV_CONFIRM_RESULT` (6) | `cb_event_id` | `1` (OK) / `0` (Cancel) | `NULL` | 确认框回调 |
| `FXP_EV_KEY` (7) | `fxp_key_code` | `0` 释放 / `1` 短按 / `2` 长按 | `NULL` | 未被透传的物理按键 |
| `FXP_EV_DIAL` (8) | `fxp_dial_id` | 有符号增量步数 `steps` | `NULL` | 被插件捕获的旋钮事件 |
| `FXP_EV_CANVAS_TOUCH` (9) | 画布 `widget_id` | 打包值：用 `FXP_CANVAS_TOUCH_ACT(p)` / `_X(p)` / `_Y(p)` 解包 | `NULL` | 画布本地坐标 `(x, y)` 与动作 `DOWN(1)`/`MOVE(2)`/`UP(0)` |
| `FXP_EV_RADIO_CHANGED` (10) | `0` | `0` | `NULL` | 电台 VFO/模式/TX 状态变更 |
| `FXP_EV_TX_STATUS` (11) | `0` | 状态码 | `NULL` | TX 租约或故障状态更新 |
| `FXP_EV_BACK_REQUEST` (12) | `0` | `0` | `NULL` | 仅设置 `intercept_back` 时在短按 BACK 派发 |

### 7.2 `host` 7 大子表接口速查

#### (1) `host->sys`（系统与内存）
- `uint32_t now_ms(void)`：开机以来毫秒时间戳（用于节流、超时、`on_tick` 定时）。
- `uint32_t now_us(void)`：微秒级计时器（用于性能测量）。
- `int get_utc(struct fxp_datetime *out)`：获取当前年/月/日/时/分/秒、`gps_locked` 与时间源 (`0=RTC, 1=GPS, 2=Manual`)。
- `void *mem_alloc(size_t bytes, size_t align, uint32_t pool_flags)`：从 `FXP_MEM_FAST` / `FXP_MEM_BULK` / `FXP_MEM_DMA`（可组合 `FXP_MEM_ZERO`）分配内存。
- `size_t mem_avail(uint32_t pool_flags)`：查询剩余字节数。
- `void log_msg(int level, const char *msg)`：向仿真器控制台/调试口打印日志。
- `void request_exit(void)`：主动请求退出当前插件并返回启动器。

#### (2) `host->radio`（电台状态与控制）
- `void get_state(struct fxp_radio_state *out)`：无需额外权限即可只读获取实时 `fxp_radio_state`（含 `vfo_a_hz`, `vfo_b_hz`, `active_vfo`, `mode`, `filter_hz`, `s_meter_raw`, `s_dbm`, `swr_x100`, `is_tx`, `alc_percent`, `vdd_deci_volts`, `tx_power_deciwatts`, `my_call[16]`, `my_grid[8]`, `gps_valid`）。
- `int set_freq_hz(uint8_t vfo, uint64_t hz)` *(需 `rig_ctrl`)*：`vfo=0` 设 VFO-A，`vfo=1` 设 VFO-B。
- `int set_mode(uint8_t vfo, uint8_t mode)` *(需 `rig_ctrl`)*：`mode` 见 `enum fxp_radio_mode_id`（`LSB=0, USB=1, CW_L=2, CW_U=3, AM=4, AM_N=5, FM=6, FM_N=7, DATA_L=8, DATA_U=9, C4FM=10, D_FM_N=11`）。
- `int set_filter_hz(uint16_t hz)` *(需 `rig_ctrl`)*：设置当前滤波带宽。

#### (3) `host->audio`（16 kHz RX/TX 音频链路）
- `void rx_enable(int enabled)` *(需 `audio_rx`)*：启停 `on_audio_rx` 16 kHz PCM 回调流。
- `int tx_available(void)`：检查当前是否具备发射音频空闲容量。
- `int tx_begin(uint32_t max_lease_ms)` *(需 `audio_tx`)*：开启带看门狗租约保护的 PTT 发射（典型 `5000..15000 ms`，超时或异常退出自动降落 PTT）。
- `int tx_write_pcm(const int16_t *pcm_16k, size_t samples)` *(需 `audio_tx`)*：写入 16 kHz 单声道 TX 调制采样。
- `size_t tx_queued(void)` / `int tx_drained(void)`：查询排队样本数或缓冲区是否已播空。
- `int tx_end(void)` / `void tx_abort(void)` / `int tx_fault(void)`：正常收尾结束 PTT / 立即中止 PTT / 查询硬件 DMA 或 RF 故障标志。

#### (4) `host->input`（旋钮、HUD 与按键透传）
- `int set_dial_mode(uint8_t dial_id, uint8_t route_mode)`：设置旋钮路由（设 `FXP_DIAL_ROUTE_PLUGIN` 需 `knob_capture` 权限）。
- `void show_hud(const char *label, const char *value_text, uint16_t duration_ms)`：在 TopBar 右上角弹出短暂提示浮条。
- `void set_key_pass_through(uint16_t key_code, int pass_through)`：开/关普通按键的原厂透传；**`FXP_KEY_PWR_LOCK` 与 `FXP_KEY_SDX` 始终透传，不可被关闭**。

#### (5) `host->ui`（页面、状态、列表、Canvas、基础图形与弹窗）
- 页面切换：`int push_page(uint16_t page_id)` / `int pop_page(void)` / `uint16_t current_page(void)`
- 状态读写：`set_int(state_id, val)` / `set_str(state_id, str)` / `get_int(state_id)` / `get_str(state_id)`
- 列表操作：`list_clear(widget_id)` / `list_append(widget_id, cols_tsv, fg_rgb565)` / `list_set_row(widget_id, row, cols_tsv, fg_rgb565)` / `list_count(widget_id)`
- 画布绑定：`canvas_bind(widget_id, pixels, w, h, FXP_FMT_RGB565 | FXP_FMT_INDEXED8)` / `canvas_invalidate(widget_id)`
- 基础绘图（操作 `struct fxp_surface *s`）：`gfx_fill_rect` / `gfx_rect` / `gfx_line` / `gfx_text`
- 内置模态交互：
  - `open_keyboard(cb_event_id, title, init_text, max_len, kb_mode)`
  - `open_file_picker(cb_event_id, sub_dir, ext_filter)`
  - `open_confirm(cb_event_id, title, body)`
  - `toast(msg, duration_ms)`

#### (6) `host->storage`（SD 沙箱存储与 ADIF 通联日志，全部需 `sd_storage` 权限）
- `int config_load(void *cfg, size_t size, uint16_t schema_ver)` / `int config_save(const void *cfg, size_t size, uint16_t schema_ver)`：自动读写 `I:\FTX-1\PLUGINS\DATA\<plugin_id>\config.bin`，带 Magic `0x46434647`、`schema_ver` 匹配与 CRC32 校验（结构体上限 `4096 B`）。
- `fxp_file_t *fopen(const char *rel_path, const char *mode)` / `fread` / `fwrite` / `fclose` / `remove`：默认沙箱限定在 `I:\FTX-1\PLUGINS\DATA\<plugin_id>\`（自动拦截并剔除 `..` 路径穿越；仅以 `@root/` 开头时可访问 `I:\FTX-1\` 下相对路径）。
- `int qso_log_append(const struct fxp_qso_record *qso)` / `int qso_is_worked(const char *callsign, uint64_t freq_hz, const char *mode_str)`：向共享 `I:\FTX-1\LOG\FXP_LOG.ADI` 追加标准 ADIF QSO 记录或查重。

#### (7) `host->swr`（101 点硬件扫频桥，需 `swr_sweep` 权限）
- `int open(uint8_t span_idx)` / `int start(uint8_t span_idx)` / `int stop(void)` / `int close(void)` / `int poll(struct fxp_swr_status *out)`
- `span_idx`：`0 = 50 kHz (500 Hz/点)`、`1 = 100 kHz (1 kHz/点)`、`2 = 500 kHz (5 kHz/点)`、`3 = 1 MHz (10 kHz/点)`，共 101 点（索引 `0..100`，`50` 为中心频点）。
- `vswr_x100[101]`：`0` 未测，`100 = 1.00 .. 999 = 9.99`；**在 `on_stop()` 时务必调用 `stop()` 和 `close()` 退出 MAIN 的 SWR 状态机**。

---

## 8. 从零开发、编译、打包与测试全流程

### 8.1 最小完整示例插件（`hello_smeter`）

假设在 `fxp/plugins/hello_smeter/` 下创建以下 3 个文件：

**1. `manifest.json`**：
```json
{
  "id": "hellosmet",
  "title": "Hello S-Meter",
  "author": "BD1ABC",
  "version": "1.0.0",
  "summary": "Minimal VFO & S-Meter Monitor Example",
  "category": "utility",
  "flags": [],
  "capabilities": [],
  "fast_heap_kb": 16
}
```

**2. `ui.json`**：
```json
{
  "root_page_id": 1,
  "pages": [
    { "id": 1, "flags": 0, "bg": "bg", "default_focus_id": 12, "title": "HELLO S-METER" }
  ],
  "softkeys": [
    { "page_id": 1, "slot": 0, "style": "default", "event_id": 0,   "state_id": 0, "label": "BACK" },
    { "page_id": 1, "slot": 1, "style": "primary", "event_id": 101, "state_id": 0, "label": "PEAK RST" }
  ],
  "widgets": [
    { "id": 10, "page_id": 1, "parent_id": 0, "type": "panel",  "style": "card",    "x": 24, "y": 24,  "w": 752, "h": 260, "bg": "panel",     "label": "LIVE S-METER" },
    { "id": 11, "page_id": 1, "parent_id": 10,"type": "metric", "style": "card",    "x": 20, "y": 36,  "w": 340, "h": 80,  "state_id": 1, "fg": "green", "bg": "panel_alt", "label": "CURRENT S-RAW", "unit": "%d" },
    { "id": 12, "page_id": 1, "parent_id": 10,"type": "metric", "style": "card",    "x": 388,"y": 36,  "w": 340, "h": 80,  "state_id": 2, "fg": "focus", "bg": "panel_alt", "label": "PEAK HOLD",     "unit": "%d" },
    { "id": 13, "page_id": 1, "parent_id": 10,"type": "meter",  "style": "default", "x": 20, "y": 140, "w": 708, "h": 54,  "state_id": 1, "max": 100, "fg": "accent", "label": "SIGNAL LEVEL" }
  ]
}
```

**3. `hello_smeter.c`**：
```c
#include "../../include/fxp_sdk.h"

enum {
    ST_S_CUR  = 1,
    ST_S_PEAK = 2,
    EV_RESET_PEAK = 101,
};

struct app_ctx {
    int32_t peak_s;
    uint32_t last_ms;
};

static const struct fxp_host_api *H = NULL;
static struct app_ctx *S = NULL;

static int on_init(const struct fxp_host_api *host)
{
    if (!host || host->abi_version != FXP_ABI_VERSION)
        return -1;
    H = host;
    /* 主结构体必须放在 WB-Cached FXP_MEM_FAST 池 */
    S = (struct app_ctx *)H->sys.mem_alloc(sizeof(*S), 8, FXP_MEM_FAST | FXP_MEM_ZERO);
    if (!S)
        return -1;
    H->ui.set_int(ST_S_CUR, 0);
    H->ui.set_int(ST_S_PEAK, 0);
    return 0;
}

static void on_event(const struct fxp_event *ev)
{
    if (!ev || !H || !S)
        return;
    if (ev->type == FXP_EV_ACTION && ev->id == EV_RESET_PEAK) {
        S->peak_s = 0;
        H->ui.set_int(ST_S_PEAK, 0);
        H->ui.toast("PEAK RESET", 1000);
    }
}

static void on_tick(uint32_t now_ms)
{
    if (!H || !S || (uint32_t)(now_ms - S->last_ms) < 50u)
        return;
    S->last_ms = now_ms;

    struct fxp_radio_state rs;
    H->radio.get_state(&rs);
    int32_t s = (int32_t)rs.s_meter_raw;
    if (s > 100) s = 100;
    if (s > S->peak_s) {
        S->peak_s = s;
        H->ui.set_int(ST_S_PEAK, S->peak_s);
    }
    H->ui.set_int(ST_S_CUR, s);
}

static void on_stop(void)
{
    S = NULL;
    H = NULL;
}

FXP_DECLARE_PLUGIN(on_init, on_event, NULL, on_tick, on_stop);
```

### 8.2 编译、打包与校验命令（Windows PowerShell）

在工作区根目录执行以下命令：

```powershell
$ZIG = "work/tools/zig-x86_64-windows-0.14.1/zig.exe"
$DIR = "fxp/plugins/hello_smeter"
New-Item -ItemType Directory -Force "work/fxp_build/hello_smeter" | Out-Null

# 1. 编译与链接 ARM Cortex-A9 + VFPv3-D16 Freestanding ELF（必须带 -mstrict-align 与 fxp_plugin.ld）
& $ZIG cc `
  -target arm-freestanding-eabi -mcpu=cortex_a9 -marm `
  -mfpu=vfpv3-d16 -mfloat-abi=softfp -ffp-contract=off -mstrict-align `
  -Os -ffreestanding -fno-builtin -fno-stack-protector -fno-unwind-tables `
  -ffunction-sections -fdata-sections -nostdlib `
  -Wall -Wextra -Werror `
  -Ifxp/include `
  -Wl,-e,fxp_plugin_entry -Wl,--gc-sections -Wl,-T,fxp/ld/fxp_plugin.ld `
  "$DIR/hello_smeter.c" -o "work/fxp_build/hello_smeter/hello_smeter.elf"

# 2. 打包为 .FXP（可加 --icon icon.png；若用 C-DSL 则省略 --ui）
python -B fxp/tools/fxp_pack.py pack `
  --elf "work/fxp_build/hello_smeter/hello_smeter.elf" `
  --manifest "$DIR/manifest.json" `
  --ui "$DIR/ui.json" `
  -o "work/fxp_build/hello_smeter/HELLOSMT.FXP"

# 3. 校验双 CRC32、镜像体积与 UI Schema
python -B fxp/tools/fxp_pack.py inspect "work/fxp_build/hello_smeter/HELLOSMT.FXP"
```

额外常用工具子命令：
- 仅校验/编译 `ui.json`：`python -B fxp/tools/fxp_pack.py compile-ui ui.json -o test.fui`
- 重建整套发布产物（含固件与内置插件）：`python -u -B fxp/build_fxp_release.py`（若需纳入新插件，可参考 `build_plugin_fxp()` 注册到 [build_fxp_release.py](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/build_fxp_release.py)）

### 8.3 PC 仿真器与 ARM Unicorn VM 自动化测试

在刷上实机测试前，务必运行仓库自带的双层回归测试：

```powershell
# 1. PC 原生宿主平台与参考插件测试（含 UI/存储/VFO/旋钮/SWR 沙箱测试）
python -u -B fxp/tests/test_fxp_platform.py

# 2. 真实 DISPLAY V01-10 ELF + Cortex-A9 Unicorn 固件级全链路 VM 测试
python -u -B fxp/tests/test_fxp_vm.py
```

---

## 9. 实机部署、常见故障排查与三键 Recovery

### 9.1 实机部署步骤

1. 将编译并通过 `inspect` 校验的 `*.FXP`（建议 FAT 8.3 大写文件名，如 `HELLOSMT.FXP`）放入电台 microSD 卡根目录的 **`I:\FTX-1\PLUGINS\`**。
2. 首次刷机时，确保电台已刷入 `outputs/fxp-v1/` 下的 `FTX-1_DISPLAY_V0110.SFL` 与对应版本的 `FTX-1_MAIN_V0113*.SFL`。
3. 开机按 **`FUNC`** 键 -> 在自定义菜单项分配并点击 **`PLUGINS`** 按钮，即可打开全屏 **FXP Launcher**；单点选中插件卡片，再次点击或点击软键 **`LAUNCH`**（或短按 **`FUNC`**）即可运行；按面板 **`S-DX`** 长按可直接为当前插件截屏保存 BMP 到 SD 卡。

### 9.2 常见故障速查表

| 症状 | 常见原因 | 解决方案 |
| --- | --- | --- |
| 链接时报 `exceeds 256 KiB slot budget` | 存在大型全局/`static` 数组或代码过度膨胀 | 将大缓冲移至 `on_init` 用 `host->sys.mem_alloc` 动态申请；保持 `-Os` 与 `--gc-sections` |
| 启动器列表不显示插件 | 文件名非 `.FXP` 结尾、位置不在 `I:\FTX-1\PLUGINS\`、或超过了 `16` 个上限 | 检查 FAT32 目录路径与 `fxp_pack.py inspect` 的 `crc_ok` 输出 |
| 实机进入插件瞬间卡死或触发异常 | 未加 `-mstrict-align`，或在 `FXP_MEM_DMA`/`BULK` Strongly-Ordered 显存里存放了复杂 C 结构体触发未对齐/64 位 `ldrd` 异常 | 主结构体与 DSP 状态迁移到 `FXP_MEM_FAST`；确认使用了官方 `zig cc` 参数 |
| 自定义 Canvas 上出现黑块透出杂图/底层界面 | 往 `FXP_FMT_RGB565` Canvas 直接写入了像素值 `0x0000`（触发 Layer 5 Chroma-Key 透明） | 将黑色常量替换为 `FXP_COL_BLACK` (`0x0821`) |
| 调频/写文件/扫频返回 `-1` 无反应 | `manifest.json` 中忘记声明对应 `capabilities`（如 `rig_ctrl`、`sd_storage`、`swr_sweep`） | 补齐 `capabilities` 后重新打包 `.FXP` |
| `on_tick` 运行几秒后屏幕卡顿 | 在回调里同步循环轮询、或频繁在无数据变化时调用 `canvas_invalidate()` / 大面积重绘 | 采用 `now_ms()` 节流，仅在数据变化时调用 `set_int` / `canvas_invalidate` |

### 9.3 应急恢复（三键 Recovery）

若开发固件调试异常需要恢复原厂软件环境：
1. 关机后同时按住 **`[QMB] + [V/M] + [M->V]`** 三键开机；
2. 屏幕出现 `FIRMWARE UPDATE` 后**不要拧动 `FUNC` 旋钮，直接用手指触摸屏幕**选择 `DISPLAY` / `MAIN`，刷回原厂 `.SFL` 即可完全恢复。
