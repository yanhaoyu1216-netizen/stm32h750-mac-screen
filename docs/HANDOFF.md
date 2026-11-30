# 项目交接文档（Handoff）— 麦金塔桌面副屏系统

> 更新时间：2026-11-26  
> 适用范围：下一位接手调试、加功能或排查硬件/串口/UI 问题的 Agent 与开发者

---

## 1. 一句话现状

- **STM32 固件（`V10`，`125,704` 字节）**：已编译（Keil `0 Error(s), 0 Warning(s)`）并经 `COM3` 成功烧录上板，修复了 `HSE_VALUE=25MHz -> 8MHz` 时基慢 3.125 倍的问题、全局防闪烁合批与文字剪切错位。
- **PC 端推流伴侣**：`AgyQuotaTray.exe` 正常运行在 Windows `Default` 桌面，经 `USB_SLAVE (COM5)` 实时推送时间、江宁天气、CPU/RAM/网络延迟、AI 额度与 25Hz WASAPI 双声卡频谱。
- **已清理错误资料**：已从工作区删除早期误传入的「正点原子 北极星 `STM32H750XBH6`」例程包（原 `../stm32h750-examples`）与根目录 `readme.txt`。

---

## 2. 权威目录与核心文件

请修改或排查前先读 [SOURCE_OF_TRUTH.md](file:///C:/Users/28705/.gemini/antigravity/scratch/stm32h750-mac-screen/SOURCE_OF_TRUTH.md)。

| 模块 | 权威文件路径 | 说明 |
|---|---|---|
| 知识库总导航 | `SOURCE_OF_TRUTH.md` | 文件真源、目录职责与 5 条强制工程约束 |
| 全流程踩坑与版本演进 | `docs/踩坑与串口排错复盘.md` | 详细记录 V1~V10 根因、硬件对比与排错复盘 |
| 离线网页仿真预览 | `docs/mac_subscreen_preview.html` | 单文件 HTML5 Canvas（`72,527B`，无外部依赖，直接浏览器打开） |
| **STM32 主逻辑固件** | `User/main.c` | `#pragma O1` 编译，含 3 页看板、Happy Mac AI、物理弹跳、频谱耳机听歌、D2 SRAM 零闪合成 |
| **HAL 时钟头文件** | `User/stm32h7xx_hal_conf.h` | **已改 `HSE_VALUE = 8000000`**（切勿改回 25MHz） |
| 触摸与按键驱动 | `User/touch_cap.h` | GT9xxx I2C 软模拟 + KEY0 (`PA1`)，避开 `PB0/PB1` LED 冲突 |
| USB CDC 多包接收 | `Middlewares/USB/USB_APP/usbd_cdc_if.c` | 独立收包缓冲 + `\n` 行拼装，支持 >64B 帧 |
| Keil 工程与固件输出 | `Projects/MDK-ARM/atk_h750.uvprojx` / `Output/atk_h750.bin` | `0x08000000` 片内 128KB Bank-1，当前 `.bin = 125,704B`（余 `5,368B`） |
| 一键串口烧录脚本 | `scripts/flash_com3.ps1` | 走 `USB_UART (COM3)` 原厂串口 Bootloader |
| **PC 伴侣程序** | `../agy-quota-tray/Program.cs` / `build.ps1` / `config.json` | 编译输出 `../agy-quota-tray/AgyQuotaTray.exe`，日志 `agy-quota-tray.log` |

---

## 3. 硬件口径（绝不能与「北极星」混淆）

- **主控**：正点原子 MiniPro **`STM32H750VBT6`**（LQFP100）
  - **外部晶振**：**`8 MHz`**（`sys_stm32_clock_init(240, 2, 2, 4)` 实际运行于 **`480 MHz`**）
  - **片内 Flash**：Bank-1 **`128 KB`（`131,072B` @ `0x08000000`）**，当前固件直跑片内
  - **板载外部 Flash**：已焊 `W25Q128`（16MB QSPI），当前未使用；无外部 SDRAM
- **屏幕与触摸**：正点原子 **4.3 寸 `ATK-MD0430`**（`800×480` RGB565，16-bit 8080 MCU 并口）+ GT9xxx 电容触摸
  - 引脚：`CT_SCL=PB0`、`CT_INT=PB1`、`CT_SDA=PB3`、`CT_RST=PC5`、`KEY0=PA1`（严禁调用原厂 `LED_Init` 抢占 `PB0/PB1`）
- **双 USB 口**：
  - `USB_UART`（CH340，`COM3`）：用于串口 Bootloader 烧录（`B0 -> 3.3V` + `RESET`）
  - `USB_SLAVE`（PA11/PA12 CDC，`COM5`）：用于运行期高速数据与 25Hz 音频推流（`B0 -> GND` + `RESET`）

---

## 4. 关键历史演进（V6 ~ V10）

1. **V6（`123,724B`，已备案最稳兜底基线）**：
   - 修复了 P1 穿边瞬移（`mac_portal_done` / `p1_jump_target`），新增 `MAC_POSE_LISTEN` 戴耳机站立于第 `3..13` 根频谱峰值帽点头听歌 `9.5~11.5s`，并在 `User/main.c` 开启 `#pragma O1` 腾出 Flash 空间。
   - 当时主循环用 `delay_ms(10)` 手数 `30ms`，意外躲过了 `HSE_VALUE=25MHz` 的 `HAL_GetTick` 缺陷，动作流畅，仅在频谱/冲浪/翻跟头/P1推子上存在部分局部闪烁。
2. **V7 ~ V9（防闪烁探索与排错）**：
   - V7 启用了 `288KB` D2 SRAM (`0x30000000`) 合批，但存在 `mac_capture_bg` 自读 `s_saved_bg` 导致文字剪切、双脏互斥 `else if` 抢占 P2 冲浪、以及全框过度 `lcd_read_point()` 拖慢帧率。
   - V8/V9 通过 `codex.exe -m gpt-6.2-astra` 审查修掉了背景生命周期与 P2 冲浪竞争，但切用 `HAL_GetTick()` 后触发全局 3.125 倍降速。
3. **V10（当前已烧录版本，`125,704B`）**：
   - `gpt-6.2-astra` 定位到 `stm32h7xx_hal_conf.h` 遗留 `HSE_VALUE = 25000000`（误算出 1.5GHz，令 `1 tick = 3.125ms`）及 `main()` 漏调 `HAL_Init()`；
   - 修正 `HSE_VALUE = 8000000` 并补全 `HAL_Init()` 后以 `UV4 -r` 全量重编译通过，兼具 `1.000ms` 精准定步追帧与 V8/V9 全部防闪烁/防文字破坏修复。

---

## 5. 标准构建与烧录 SOP（必看防坑）

### 编译固件（Keil MDK）
1. `atk_h750.uvprojx` 默认只导出 `.hex`，**务必额外运行 `fromelf --bin` 刷新 `Output/atk_h750.bin`**：
```powershell
cd C:\Users\28705\.gemini\antigravity\scratch\stm32h750-mac-screen
$p = Start-Process -FilePath 'D:\Keil_v5\UV4\UV4.exe' -ArgumentList @('-b', 'Projects\MDK-ARM\atk_h750.uvprojx', '-j0', '-o', "$env:TEMP\keil_h750_build.log") -Wait -PassThru
Get-Content "$env:TEMP\keil_h750_build.log"
& 'D:\Keil_v5\ARM\ARMCC\bin\fromelf.exe' --bin --output 'Output\atk_h750.bin' 'Output\atk_h750.axf'
Remove-Item -Force -ErrorAction SilentlyContinue Output\*.o,Output\*.d,Output\*.htm,Output\*.lnp,Output\*.map,Output\*.dep,Output\*.lst,Output\*.crf,Output\*.__i,Output\*.build_log.htm
```
2. 强制验收门槛：**`0 Error(s), 0 Warning(s)`** 且 `atk_h750.bin <= 131,072` 字节；修改过 `.h` 头文件（如 `hal_conf.h`）时把 `-b` 换成 `-r` 全量重编。

### 串口烧录（`COM3`）与重启托盘
1. **烧录前**：先停止 `AgyQuotaTray.exe`（防止抢占高编号串口），请用户将硬件切到 **`B0 -> 3.3V` + `USB_UART (COM3)` + 按 `RESET`**：
```powershell
Stop-Process -Name AgyQuotaTray -Force -ErrorAction SilentlyContinue
powershell -ExecutionPolicy Bypass -File C:\Users\28705\.gemini\antigravity\scratch\stm32h750-mac-screen\scripts\flash_com3.ps1
```
2. **烧录后**：请用户切回 **`B0 -> GND` + `USB_SLAVE (COM5)` + 按 `RESET`**，再通过 **WMI `Win32_Process.Create`** 将托盘拉起至 `Default` 桌面（避免被命令行 Job Object 回收）：
```powershell
Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{
  CommandLine = '"C:\Users\28705\.gemini\antigravity\scratch\agy-quota-tray\AgyQuotaTray.exe"'
  CurrentDirectory = 'C:\Users\28705\.gemini\antigravity\scratch\agy-quota-tray'
}
```

---

## 6. 建议下一轮优先验证/待办

1. **V10 实机最终验收**：确认动作速度已彻底恢复原生 30ms 手感、P2 冲浪与左栏频谱同时运行不闪、经过 P2 右下角「网络哨兵 & 运行」「代理 10808」文字不破坏；如遇到特殊异常，可直接对比会话记录恢复 **V6 基线（`123,724B`）**。
2. **若后续功能超出 `128KB` 片内上限**（当前仅余 `5,368B`）：可在 `0x08000000` 部署轻量 QSPI XIP Bootloader，将主程序编译挂载到板载 `W25Q128`（`0x90000000`）。
3. **`malloc.c` 与 `0x30000000` D2 SRAM 归属梳理**（非紧急）：当前 `User/main.c` 直接复用未启用的 D2 SRAM (`0x30000000`)；若未来需开启正点原子 `SRAM12` 内存池，记得把 `Middlewares/MALLOC/malloc.h` 的 `MEM3_MAX_SIZE` 错开。
