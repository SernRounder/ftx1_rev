# FXP ABI v1.1 规范提案与开发实现指南

> **基线版本**：FXP v1.0（`FXP_ABI_VERSION = 0x0100`，`DISPLAY V01-10` + `MAIN V01-13`）  
> **目标版本**：FXP v1.1（`FXP_ABI_VERSION_1_1 = 0x0101`）  
> **核心原则**：**严格向后兼容 v1.0 二进制插件**（现有 `.FXP` 无需重编即可运行在 v1.1 宿主；支持 v1.1 的插件也可在 v1.0 宿主上按能力探测优雅降级）

---

## 1. 升级动机（从 `SSTV.FXP` 与多媒体/文件类插件需求出发）

在 FXP v1.0 下，已能完整实现全屏 UI、16 kHz RX/TX、SD 沙箱读写与 `open_file_picker`。但在 `SSTV.FXP`（画廊浏览、自动编号与原子存图、旋钮联动列表、动态软键标签）等富交互插件迁移过程中，暴露出 v1.0 SDK 的几项接口缺口：

| 缺口编号 | 现状限制（v1.0） | v1.1 新增能力 | 典型受益场景 |
| :--- | :--- | :--- | :--- |
| **G1** | `host->storage` 无目录枚举接口，插件无法自行渲染文件画廊/列表 | `storage_v11.dir_list()` | `SSTV.FXP` 页内 BMP 画廊、CW/FT8 日志文件浏览器 |
| **G2** | `host->storage` 只有 `fopen/remove`，缺少原子重命名、`mkdir` 与文件状态查询 | `storage_v11.rename()` / `mkdir()` / `stat()` | `RX_TMP.BMP -> RX_0001.BMP` 断电安全原子落盘、多子目录组织、免打开探针 |
| **G3** | 软键文字/样式只能在 `.fxp_ui` 中静态写死，无法随模式切换（如 `VIEW: RX` ↔ `VIEW: TX`）动态更新 | `ui_v11.set_softkey_label()` | 动态状态软键（`PAUSE`/`RESUME`、`RX IMG`/`TX IMG`、`SEND`/`STOP`） |
| **G4** | 插件旋钮选中 `LIST` 某行时无法由代码主动同步滚动位置与高亮行 | `ui_v11.list_set_view()` | `SUB` 旋钮翻阅画廊/日志时列表同步高亮与滚屏 |
| **G5** | 系统文件选择器 `open_file_picker()` 仅在确认后返回一次事件，高亮移动时无法即时通知插件加载预览 | `ui_v11.open_file_picker_ex()` | 选图弹窗上下移动高亮时左侧实时预览缩略图 |

---

## 2. 二进制兼容性契约（ABI v1.0 ↔ v1.1）

### 2.1 版本常量定义

在 `fxp/include/fxp_types.h` 中扩展（保留 `FXP_ABI_VERSION` 宏供默认兼容或按目标升级）：

```c
#define FXP_ABI_VERSION_1_0 0x0100u
#define FXP_ABI_VERSION_1_1 0x0101u
#ifndef FXP_ABI_VERSION
#define FXP_ABI_VERSION     FXP_ABI_VERSION_1_0
#endif
```

### 2.2 宿主服务表尾追加约定（`struct fxp_host_api_v11`）

`struct fxp_host_api` 的前 7 个成员（`abi_version`, `struct_size`, `sys`, `radio`, `audio`, `input`, `ui`, `storage`, `swr`）**偏移量与大小保持逐字节不变**，v1.1 仅在结构体末尾追加 `storage_v11` 与 `ui_v11`：

```c
/* ---- FXP ABI v1.1 新增数据结构与接口定义 ---- */

struct fxp_dir_entry {
    char     name[40];
    uint32_t size;
    uint8_t  is_dir;
    uint8_t  reserved[3];
};
_Static_assert(sizeof(struct fxp_dir_entry) == 48, "fxp_dir_entry wire size");

typedef int (*fxp_dir_cb)(const struct fxp_dir_entry *ent, void *user);

struct fxp_file_stat {
    uint32_t size;
    uint8_t  is_dir;
    uint8_t  exists;
    uint16_t reserved;
};
_Static_assert(sizeof(struct fxp_file_stat) == 8, "fxp_file_stat wire size");

struct fxp_host_api_v11 {
    /* 1. 逐字节兼容的 FXP v1.0 基础表 */
    struct fxp_host_api v10;

    /* 2. v1.1 存储扩展（全部受 FXP_CAP_SD_STORAGE 权限门控，路径均经过 build_sandbox_path()） */
    struct {
        /* 枚举 rel_dir 下条目（支持 "@root/SSTV" 或插件沙箱相对路径），按 ext_filter（如 ".BMP"，NULL/"" 不过滤）过滤。
         * 回调返回非 0 时提前终止枚举。成功返回 0，失败返回 -1。 */
        int (*dir_list)(const char *rel_dir, const char *ext_filter, fxp_dir_cb cb, void *user);

        /* 原子重命名（先确保目标目录存在；若需要可配合 remove 覆盖）。成功返回 0，失败返回 -1。 */
        int (*rename)(const char *old_rel, const char *new_rel);

        /* 创建沙箱或 @root/ 下的目录。成功返回 0，失败返回 -1。 */
        int (*mkdir)(const char *rel_dir);

        /* 查询文件或目录是否存在及其字节大小。查询成功（无论是否存在）返回 0，参数/权限错误返回 -1。 */
        int (*stat)(const char *rel_path, struct fxp_file_stat *out);
    } storage_v11;

    /* 3. v1.1 UI 扩展 */
    struct {
        /* 动态覆盖指定 page_id + slot(0..5) 软键显示文字与样式（label=NULL 恢复默认，style=0xFF 保持原样式）。
         * 插件退出时宿主自动清空覆盖表，不污染 .fxp_ui 原始模板。 */
        int (*set_softkey_label)(uint16_t page_id, uint8_t slot, const char *label, uint8_t style);

        /* 设置 LIST 控件当前滚动首行 scroll（<0 不改）与选中行 selected（-1 取消选中，<-1 不改）。 */
        int (*list_set_view)(uint16_t widget_id, int16_t scroll, int16_t selected);

        /* 扩展文件选择器：在用户在弹窗内切换高亮条目时即时触发 on_highlight(filename, user)，
         * 允许插件在不关闭文件选择器的情况下联动刷新预览。确认/取消仍走 FXP_EV_FILE_PICKED。 */
        void (*open_file_picker_ex)(uint16_t cb_event_id, const char *sub_dir, const char *ext_filter,
                                    void (*on_highlight)(const char *filename, void *user), void *user);
    } ui_v11;
};
```

### 2.3 双向版本握手规则

1. **宿主加载端（v1.1 宿主）**：
   - `validate_manifest_hdr()`：放行 `(m->target_abi & 0xFF00u) == 0x0100u && m->target_abi <= FXP_ABI_VERSION_1_1`。
   - `hal_load_plugin_entry()` 与 `fxp_host_launch_slot()`：放行 `(entry->abi_version & 0xFF00u) == 0x0100u && entry->abi_version <= FXP_ABI_VERSION_1_1`。
   - 向插件 `on_init()` 传入 `&g_host_api_v11.v10`，其中 `abi_version = FXP_ABI_VERSION_1_1 (0x0101)`、`struct_size = sizeof(struct fxp_host_api_v11)`。
2. **插件运行端（向前/向后兼容写法，参考 `sstv_v11_compat.h`）**：
   - **基础校验**：允许同一主版本号的任意次版本：
     ```c
     if (!host || (host->abi_version & 0xFF00u) != 0x0100u ||
         host->struct_size < sizeof(struct fxp_host_api))
         return -1;
     ```
   - **v1.1 能力探测**：仅当版本与结构体长度同时满足时启用 v1.1 指针（且对每个函数指针做空指针防御）：
     ```c
     const struct fxp_host_api_v11 *v11 = NULL;
     if (host->abi_version >= 0x0101u && host->struct_size >= sizeof(struct fxp_host_api_v11)) {
         v11 = (const struct fxp_host_api_v11 *)host;
     }
     ```
   - **降级策略**：若 `v11 == NULL`（当前运行在 v1.0 宿主），插件自动回退到 v1.0 路径（用 `fopen` 探测空闲文件名、用本地缓存索引维护列表等），确保在 v1.0 实机固件上零故障运行。

---

## 3. 各模块改造实施清单（供后续独立开发 v1.1 时对照）

### 3.1 `fxp/host/fxp_host_core.h` & `fxp_host_core.c`

1. **`struct fxp_hal` 扩充**：
   - 在结构体末尾追加 `int (*file_rename)(const char *old_full, const char *new_full);` 与 `int (*file_stat)(const char *full_path, struct fxp_file_stat *out);`（`dir_list` 和 `dir_mkdir` 在 v1.0 的 `fxp_hal` 中已经存在，可直接复用！）。
2. **`struct fxp_host_runtime` 扩充**：
   - 新增动态软键覆盖表（在 `fxp_host_stop_active()` 时清零）：
     ```c
     struct fxp_softkey_override {
         uint8_t active;
         uint8_t style;
         char    label[16];
     };
     /* 对应 ui_hdr->softkey_count (<= FXP_HOST_MAX_SOFTKEYS = 32) */
     struct fxp_softkey_override softkey_ov[FXP_HOST_MAX_SOFTKEYS];
     ```
   - 新增高亮回调字段：`void (*picker_on_highlight)(const char *, void *); void *picker_highlight_user;`。
   - 在 `fxp_host_render()` 绘制软键与 `fxp_host_on_touch()` 读取软键时，优先取 `softkey_ov[sk_idx]`；在 `handle_modal_touch()` 点击 `FXP_MODAL_PICKER` 行且切换 `picker_selected` 时，若 `picker_on_highlight != NULL` 则调用之。
3. **沙箱路径校验复用**：
   - `api_v11_dir_list`、`api_v11_rename`、`api_v11_mkdir`、`api_v11_stat` 必须统一校验 `FXP_CAP_SD_STORAGE` 权限位，并通过现有 `build_sandbox_path()` 构造完整路径（支持 `@root/` 并自动过滤 `..` 路径穿越）。
   - `api_v11_dir_list` 在回调适配器中对 `ext_filter` 做大小写不敏感后缀过滤（复用现有 `ends_with_ci()`），并注意在 `dir_list` 返回后才允许插件打开文件（防止在 FatFs `opendir` 未关闭时触发嵌套文件访问）。

### 3.2 `fxp/firmware/fxp_display.c`（DISPLAY V01-10 实机固件侧）

`fxp_display.c` 已经建好专门的 **`fxp-io` NORTi 任务（优先级 6，12 KiB 栈）** 及邮箱 `io_call()`，并且 `IO_OP_LIST`、`IO_OP_MKDIR` 已实现。v1.1 仅需补充两个轻量操作码：

1. **`IO_OP_RENAME = 8u`**：
   - 调用原厂已验证地址 `STOCK_PTR(0x6bcb8u, int (*)(const char *, const char *))` 执行 `f_rename`。
   - 若目标文件已存在且 FatFs `FR_EXIST` 失败，可约定由插件或 `hal_file_rename` 先 `remove(new_full)` 再 `rename(old_full, new_full)`（与旧版 `sstv_plugin.c` 第 1048 行实机验证逻辑完全一致）。
2. **`IO_OP_STAT = 9u`**：
   - 首选调用原厂 FatFs `f_stat`；若不额外引入新符号，也可在 `fxp-io` 内用 `opendir` 查父目录条目或先尝试 `fopen("rb")` +读大小再 `fclose`（注意检查 `FXP_IO_DIR_CAP` 上限，大目录建议直接用 `f_stat` 或 `fopen` 检查）。
   - 在 `fxp_display.c` 中 `hal_load_plugin_entry()` 将 `entry->abi_version != FXP_ABI_VERSION` 放宽为 `(entry->abi_version & 0xFF00u) != 0x0100u || entry->abi_version > FXP_ABI_VERSION_1_1`。

### 3.3 `fxp/tests/sim_harness.c` & `fxp/tools/fxp_pack.py`

- **`sim_harness.c`**：实现 `sim_file_rename`（Windows `MoveFileExA(old_hp, new_hp, MOVEFILE_REPLACE_EXISTING)`）与 `sim_file_stat`（`GetFileAttributesExA`），挂载到 `G.hal.file_rename` / `G.hal.file_stat`。
- **`fxp_pack.py`**：可在 `manifest.json` 新增可选字段 `"abi_version": "0x0101"`（缺省仍为 `0x0100`），使纯 v1.0 插件保持 `target_abi = 0x0100`，显式需要 v1.1 强依赖的插件可标记 `0x0101`。

---

## 4. `SSTV.FXP` 对 v1.1 的提前兼容策略（已落地实现）

本次迁移完成的 `fxp/plugins/sstv/` 已内置 [sstv_v11_compat.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/plugins/sstv/sstv_v11_compat.h)，并在 `manifest.json` 保持 `target_abi = 0x0100`（可在现役 FXP v1.0 固件与模拟器直接运行）：

1. **运行在 FXP v1.0 时**：
   - 使用 `fopen` / `fwrite` / `fclose` / `remove` + 沙箱 `gallery.idx` 索引 + `open_file_picker` 工作，所有收发、预览、VFP 加速功能 100% 可用。
2. **未来无缝升级到 FXP v1.1 宿主时（无需修改或重编 `SSTV.FXP`）**：
   - **自动全目录扫描**：检测到 `v11->storage_v11.dir_list` 非空后，Page 2 画廊不再受限本地索引，直接列出 `I:\FTX-1\SSTV\` 下全部 `.BMP` 文件并按文件名排序。
   - **原子落盘 & 极速编号**：检测到 `v11->storage_v11.stat` 与 `rename` 后，自动存图先写 `RX_TMP.BMP` 再原子重命名为 `RX_%04d.BMP`，并由 `stat` 快速探测编号。
   - **动态软键与旋钮同步**：检测到 `v11->ui_v11.set_softkey_label` 后，在 `VIEW: RX` ↔ `VIEW: TX` 切换及 `TX ON AIR` 时实时刷新软键文本与颜色样式；用 `SUB` 旋钮上下翻阅画廊时同步调用 `list_set_view` 移动列表高亮。

---

## 5. v1.1 实装后的验收检查表

- [ ] **向后兼容**：未重编的 v1.0 插件（`SPECTRUM.FXP`、`SWR.FXP`、`CW.FXP`、`FT8.FXP`）在 v1.1 宿主与 Unicorn VM 上全部加载、运行、退出正常。
- [ ] **正向升级**：`SSTV.FXP` 在 v1.1 宿主下自动触发 `v11 != NULL` 分支，`dir_list` 列出未在 `gallery.idx` 中的新建 `.BMP`，`RX_TMP.BMP -> RX_xxxx.BMP` 原子重命名成功，软键随视图动态改名。
- [ ] **安全边界**：`storage_v11` 对 `..` 路径穿越拦截生效；未声明 `sd_storage` 权限的插件调用 `dir_list` / `rename` / `stat` 均返回 `-1`；`softkey_ov` 在退出插件切回启动器及其他插件时不残留。
- [ ] **FatFs 并发安全**：`hal_dir_list` 全量拷贝目录项后再关闭 `DIR*`，避免回调内嵌套 `fopen` 导致 FatFs 句柄冲突。
