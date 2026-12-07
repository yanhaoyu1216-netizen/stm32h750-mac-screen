# stm32h750-mac-screen（正点原子 MiniPro STM32H750 麦金塔副屏）

基于 **正点原子 MiniPro `STM32H750VBT6`** + **4.3 寸 `ATK-MD0430`（800×480 MCU 并口屏）** 打造的 1984 麦金塔复古桌面副屏，配合 PC 端 [agy-quota-tray](https://github.com/yanhaoyu1216-netizen/agy-quota-tray) 实时显示时间、天气、AI 配额/三只桌面宠物状态、音频频谱与系统性能。

---

## 一、开发板真实硬件型号（拿来做别的项目时直接看这里）

| 项目 | 真实参数 | 注意事项 |
| :--- | :--- | :--- |
| **开发板型号** | **正点原子 MiniPro `STM32H750VBT6`**（LQFP100 封装） | **不是**北极星（Polaris `STM32H750XBH6`） |
| **外部高速晶振 (`HSE_VALUE`)** | **`8 MHz`**（`8000000`） | 务必在 `stm32h7xx_hal_conf.h` 确认 `HSE_VALUE = 8000000`，默认 `25MHz` 会导致主频和 `HAL_GetTick()` 慢 3.125 倍 |
| **片内 Flash / RAM** | `128 KB` Bank-1 Flash（`0x08000000`），`1 MB` SRAM | 本板 **无外部 SDRAM** |
| **片外 QSPI Flash** | 板载 `16 MB` QSPI（实测 JEDEC ID `0x00184068`，`BY25Q128AS` / 兼容 `W25Q128`） | 引脚：`CLK=PB2(AF9)`, `NCS=PB6(AF10)`, `IO0=PD11(AF9)`, `IO1=PD12(AF9)`, `IO2=PE2(AF9)`, `IO3=PD13(AF9)` |
| **配套屏幕** | **4.3 寸 `ATK-MD0430`（800×480）** MCU 8080 16-bit 并口屏 | **不是** RGB LTDC 屏；`LCD_RS` 在 **`PE3 (FMC_A19)`** |
| **电容触摸 / 按键** | `GT9xxx`：`CT_SCL=PB0`, `CT_INT=PB1`, `CT_SDA=PB3`, `CT_RST=PC5`；`KEY0=PA1` | `PB0/PB1` 已被触摸占用，**不要调用 `led_init()`** 抢占引脚 |
| **串口 / USB** | `USB_UART`（CH340，ISP 下载用）；`USB_SLAVE`（PA11/PA12 USB CDC） | 串口烧录：`B0 -> 3.3V` + 按 `RESET`；正常跑程序：`B0 -> GND` + 按 `RESET` |

---

## 二、官方例程与资料下载（买板子后该下哪一份）

> [!IMPORTANT]
> 下载资料时 **一定要认准「正点原子 MiniPro STM32H750（`STM32H750VBT6`）」**，**不要下成「北极星 Polaris STM32H750（`STM32H750XBH6`）」**！  
> 北极星是 240 脚带外部 SDRAM、QSPI 在 `PF6~PF9` 的板子，例程直接烧到本板会无法点亮屏幕或触发 HardFault。

- **官方资料网盘（A 盘：含全部 MiniPro H750 例程源码、原理图、开发指南）**：
  - 链接：https://pan.baidu.com/s/1fp5wiiIziNFnP708u8X5cA
  - 提取码：`ld2n`
  - 解压后认准目录：**`【正点原子】MiniPro STM32H750开发板`**（里面按基础外设拆分的实验，例如 `实验12 TFTLCD（MCU屏）实验`、`实验25 QSPI实验`、`实验48 USB虚拟串口实验` 等，直接拿来改最稳）。
- **正点原子开源电子网（论坛搜 `MiniPro STM32H750`）**：https://www.openedv.com
- **正点原子官方文档中心**：https://wiki.alientek.com
- **原子哥在线视频教程**：https://www.yuanzige.com

---

## 三、烧录方式说明

1. **片内 128KB 固件（Keil MDK / 串口 ISP）**：
   - 使用 **ATK-HS-DAP**（CMSIS-DAP SWD）直接 Keil `Download`，或用 `B0 -> 3.3V` + `USB_UART` 运行 [scripts/flash_com3.ps1](scripts/flash_com3.ps1)。
2. **片外 16MB QSPI Flash（`0x90000000`）提示**：
   - Keil 自带的 `ATK-DNH750_QSPI_W25Q64JV.FLM` 对本板实测的 `BY25Q128AS`（`0x684018`）会超时；如需向 `0x90000000` 写大资源，请在 `uvoptx` 里只保留片内 `STM32H7x_128k.FLM`（`-FN1`），外部 QSPI 改用自写 QSPI Loader 或自己基于 MiniPro `PB2/PB6/PD11..13/PE2` 生成的 `.FLM` 算法下载。

---

## 四、项目文件与知识库索引

- [SOURCE_OF_TRUTH.md](SOURCE_OF_TRUTH.md)：工程基准规范、编译器与串口独占规则
- [docs/HANDOFF.md](docs/HANDOFF.md)：硬件参数与联调交接清单
- [docs/踩坑与串口排错复盘.md](docs/踩坑与串口排错复盘.md)：`HSE 8MHz`、`PE3` RS 引脚、LCD/触摸冲突、USB 多包解析等全部踩坑记录
- [docs/mac_subscreen_preview.html](docs/mac_subscreen_preview.html)：浏览器可视化 UI 预览
- [User/main.c](User/main.c)：STM32 端主程序源码
