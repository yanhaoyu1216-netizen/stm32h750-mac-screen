# 知识库导航

本文件告诉用户和 Agent：要找什么、去哪里找、多个版本以哪个为准。

## 快速查找

| 要找什么 | 去哪里 | 当前状态／备注 |
|---|---|---|
| **项目交接文档（Handoff）** | `docs/HANDOFF.md` | 最新交接摘要：硬件口径、V10/V6 基线、SOP 与下一轮验收清单 |
| 踩坑与串口排错复盘（USB CDC、烧录、硬件型号、零闪合成、P3 乱码、WASAPI 热切换、P1/耳机听歌、D2 SRAM 全场景防闪烁与 V8 修复） | `docs/踩坑与串口排错复盘.md` | 当前权威复盘，覆盖全流程故障、硬件澄清与 V1~V10 最新修复 |
| 离线网页交互预览（可直接发给朋友双击打开） | `docs/mac_subscreen_preview.html` | 单文件纯离线 HTML/Canvas（`72,527B`，已同步耳机踩帽听歌 10s 与 P1 防瞬移） |
| STM32 固件主程序（UI、Happy Mac 活人感 AI、音乐频谱、戴耳机点头、翻跟头、V10 修复 `HSE=8MHz` 时基 + 全场景无撕裂合成） | `User/main.c` | 当前最终版源码（`#pragma O1` 编译，`125,704B` 片内 Flash 固件） |
| 电容触摸与按键驱动（GT9xxx + KEY0 PA1） | `User/touch_cap.h` | 当前有效，已避开 `PB0/PB1` LED 冲突 |
| 中文字库点阵（105 字 16x16 宋体） | `User/zh_font.h` | 当前有效 |
| USB CDC 多包接收修复（独立端点缓冲 + 行拼装） | `Middlewares/USB/USB_APP/usbd_cdc_if.c` | 当前有效，已修复 `>64B` 帧头覆盖问题 |
| Keil MDK 工程文件 | `Projects/MDK-ARM/atk_h750.uvprojx` | 当前有效（`0 Error / 0 Warning`，`main.c` 使用 `#pragma O1`，片内 `0x08000000 / 128KB`） |
| Keil 调试器/算法配置 | `Projects/MDK-ARM/atk_h750.uvoptx` | 日常走 `COM3`；若改用 CMSIS-DAP 烧片内，需确保算法为 `STM32H7x_128k.FLM` |
| 外部 QSPI 分散加载模板（未使用） | `User/SCRIPT/qspi_code.scf` | 历史保留模板，**当前片内工程未引用** |
| 最终可烧录二进制镜像 | `Output/atk_h750.bin` | 当前最新版（`125,704` 字节，对应 `0x08000000`） |
| 串口烧录脚本（`COM3` Bootloader） | `scripts/flash_com3.ps1` | 当前有效（`B0 -> 3.3V` + `RESET` 时使用） |
| PC 端数据采集与串口推流伴侣 | `../agy-quota-tray/Program.cs` | 当前有效（直连 OAuth HTTP 查 Claude 无黑框 + 25Hz WASAPI 频谱推流 + 默认音频设备热切换重绑 + 跨双卡频谱） |
| PC 端配置与构建脚本 | `../agy-quota-tray/config.json`、`../agy-quota-tray/build.ps1` | 当前有效（`build.ps1` 编译生成 `AgyQuotaTray.exe`） |
| PC 端说明文档 | `../agy-quota-tray/README.md` | 当前有效（含直连 OAuth、WASAPI 频谱、STM32 协议与编译说明） |
| PC 端历史档案（只读归档） | `../agy-quota-tray/CONVERSATION_ARCHIVE.md` | 早期会话归档，不作为当前版本依据 |

## 目录职责

| 目录 | 放什么 | 不放什么 |
|---|---|---|
| `User/` | 应用主逻辑、字库、触摸头文件与中断配置 | 临时日志、编译产物 |
| `Drivers/` | STM32 HAL 库与板级外设驱动（LCD、MPU、SYS 等） | 业务 UI 代码 |
| `Middlewares/` | USB Device CDC 协议栈与应用层接收适配 | 临时测试脚本 |
| `Projects/` | Keil MDK 工程配置 | 二进制输出文件 |
| `Output/` | 最终固件镜像（`.bin` / `.hex` / `.axf`） | 已清理的 `.o` / `.d` 中间文件 |
| `scripts/` | 串口烧录工具脚本 | 一次性临时测试脚本 |
| `docs/` | 项目排错复盘、硬件连接与知识沉淀文档 | 源码文件 |

## 版本与工程规则

1. **当前唯一有效固件**：以 `User/main.c`（顶部 `#pragma O1`）、`User/stm32h7xx_hal_conf.h`（`HSE_VALUE = 8000000`）、`Middlewares/USB/USB_APP/usbd_cdc_if.c` 编译产出的 `Output/atk_h750.bin`（`125,704` 字节，纯片内 `128KB` / `131,072B` Bank-1 Flash `0x08000000`，余 `5,368` 字节余量）为准；MiniPro 板载已有 **W25Q128 (16MB)** 外部 Flash，但目前启用 `#pragma O1` 后片内空间已足够且保留 `COM3` 免 Bootloader 一键烧录；不要混用外部 SDRAM 或北极星 `STM32H750XBH6` 配置。**已知最稳回退基线：V6（`123,724B`，如测试异常可随时按 V6->V7 diff 精确回退）**。
2. **Keil 零警告与输出目录规范**：必须达到 **`0 Error(s), 0 Warning(s)`** 且 `Output/atk_h750.bin <= 131,072` 字节；`atk_h750.uvprojx` 默认只导出 `.hex`，每次命令行构建 `.axf` 后必须同步执行 `fromelf.exe --bin --output Output/atk_h750.bin Output/atk_h750.axf` 刷新 `.bin`；构建日志输出到 `$env:TEMP`，`Output/` 仅保留 `.bin`、`.hex`、`.axf`。
3. **PC 端推流真源**：以 `../agy-quota-tray/Program.cs` 及其通过 `build.ps1` 编译的 `../agy-quota-tray/AgyQuotaTray.exe` 为准；从命令行启动 GUI 托盘时使用 WMI `Win32_Process.Create` 在 `Default` 桌面拉起，防止命令结束后被 Job Object 回收。
4. **冲突处理**：若硬件引脚或串口协议文档与 `User/main.c`、`touch_cap.h` 不一致，以当前已实机验证通过的源码为准并同步更新文档。
5. **串口独占与烧录规则**：烧录模式（`B0 -> 3.3V` + `USB_UART COM3` + 按 `RESET`）前必须关闭 `AgyQuotaTray.exe`，防止自动连接最高编号串口抢占 `COM3` 打乱波特率同步；烧录完成后切回 `B0 -> GND` + `USB_SLAVE COM5` + 按 `RESET` 再重启托盘。

## 维护规则

- 新增关键权威文件、目录职责变化或发现版本冲突时更新本导航。
- 日常编辑普通源码或文档无需逐条登记。
