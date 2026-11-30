# Brainstorm — FXP V2.0 CW 收发插件 (CW.FXP)

日期:2026-11-28 | 状态:已确认（暂停于平台需求阻塞点，待平台补齐后进入 Stage 2 Design）

## 目标
基于 FXP V2.0 Exokernel（`ABI 0x0200` / `FXP2` v3）开发保持平台统一视觉与交互风格的 `CW.FXP` 插件，实现 0–3 kHz 多通道 CW 接收解码与 CW/音频双模发射。

## 范围
- In:
  - 调研 FXP V2.0 平台底座（`fxp/`）、V2.0 参考插件视觉规范（`FT8.FXP` / `SPECTRUM.FXP`）与既有 `cw_skimmer` 引擎能力边界；
  - 确认 `CW.FXP` 的 UI 形态、发射模式与推进策略；
  - 产出 FXP V2.0 CW 平台能力需求文档 [fxp-v2.0-cw-platform-requirements.md](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/docs/fxp-v2.0-cw-platform-requirements.md)（不直接修改平台源码）。
- Out:
  - 本阶段暂不编写 `CW.FXP` 插件源码与测试（按用户决策 D3，等待平台组先行补齐 P0 硬件 CW 能力后再进入 Design/Plan/Execute）；
  - 严禁直接修改 `fxp/firmware/`、`fxp/host/`、`fxp/include/`、`fxp/tests/sim_harness.c` 等平台代码（需求由平台文档移交）。

## 事实(代码调研结论)
- FXP V2.0 平台采用单一线性入口 `plugin_main(const struct fxp_v2_ctx *k)`、`800×480` RGB565 双缓冲直绘（`gfx.acquire_back` / `gfx.present`）及插件自建 NORTi 任务，不再使用 V1.1 的 7 回调与 `ui.json`（见 [FXP_V2_0_DESIGN.md](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/docs/FXP_V2_0_DESIGN.md) 与 [fxp_sdk.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/include/fxp_sdk.h)）。
- 视觉与交互风格基线为 [ft8_ui_canvas.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/plugins/ft8/ft8_ui_canvas.c) 与 [spectrum_modem.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/examples/spectrum_modem/spectrum_modem.c)（36px TopBar + 396px Body + 48px 6 槽 SoftBar + 统一 `FXP_COL_*` 色板 + 底部模态软键盘 + Toast）。
- 既有 `cw_skimmer` 解码引擎（[cw_skimmer.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/patch/payload/cw_skimmer.c) / [cw_skimmer.h](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/patch/payload/cw_skimmer.h)）纯 C11 无 libc/libm 依赖，支持 16 kHz PCM 8 通道 0–3 kHz 并发译码；V1.1 插件 [cw_skimmer_app.c](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/fxp/plugins/cw_skimmer/cw_skimmer_app.c) 已实现 4 通道卡片与硬件/音频双模发射逻辑框架，但仍基于已废弃的 V1.1 回调接口。
- 经只读审计 FXP V2.0 平台源码，发现硬件 CW 发射链路存在 2 项 P0 级阻塞缺陷（`tx->cw_active`/`DS->cw_tx_queued` 永不自动清零且无完成状态回传、异常退出未调 `cw_abort()`、`cw_send_text` 单次突发 13 包逼近 `FXP_LINK_P1_CAP=16` 且缺 `RESET`/忙拒收）及 4 项 P1/P2 级改进需求（`KM1` 覆盖与发射权限校验、`"KS0xx;;"` 冗余分号与 VFO-B/CW 带宽同步、`sim_harness.c` CW 桩缺失、`set_dial_passthrough` 入队语义）。

## 决策记录
| # | 问题 | 选项 | 决定 | 理由 | 拍板人 |
|---|------|------|------|------|--------|
| D1 | UI 页面结构与交互风格取舍? | 双栏主操作页 + 二级设置页 / 单页极简（仅主操作页 + 底部弹出软键盘） | 单页极简（仅主操作页 + 底部弹出软键盘） | 最大化贴合原 V1.1 布局的同时对齐 FXP V2.0 TopBar/SoftBar/色板规范 | 用户 |
| D2 | CW 发射模式与交互方式? | 双模自适应发射 / 仅硬件 CW-U / 含音频流式实时打字 | 双模自适应发射（CW-U/L 走 `radio.cw_send_text`，USB/LSB/DATA 走 16 kHz 升余弦音频流） | 兼顾原厂 CW 模式真载波发射与 SSB/DATA 宽带频偏发报能力 | 用户 |
| D3 | 针对已发现平台缺口的推进方式? | 插件侧先做规避并交付 / 先只产出平台需求文档暂不实现 | 先只产出平台需求文档，暂不实现 CW.FXP | 待平台侧先补齐 P0 硬件 CW 完成回传与可靠队列，避免插件侧脆弱兜底返工 | 用户 |

## 开放问题
- 平台需求文档 [fxp-v2.0-cw-platform-requirements.md](file:///c:/Users/serna/Documents/Agent_Projects/rev_ftx1/docs/fxp-v2.0-cw-platform-requirements.md) 已提交，需平台组确认 `REQ-CW-P0-1`、`REQ-CW-P0-2` 及 `P1/P2` 项排期后，再启动 `CW.FXP` 的 Stage 2 Design（`2-spec.md`）与实现。
