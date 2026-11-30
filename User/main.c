/**
 ****************************************************************************************************
 * @file        main.c
 * @brief       STM32H750 Macintosh Subscreen (4.3-inch 800x480 LCD + USB CDC + GT9xxx Touch)
 ****************************************************************************************************
 */

#ifdef __CC_ARM
#pragma O1
#endif
#include "./SYSTEM/sys/sys.h"
#include "./SYSTEM/delay/delay.h"
#include "./SYSTEM/usart/usart.h"
#include "./BSP/LED/led.h"
#include "./BSP/MPU/mpu.h"
#include "./BSP/LCD/lcd.h"
#include "./BSP/LCD/ltdc.h"
#include "./BSP/SDRAM/sdram.h"
#include "./MALLOC/malloc.h"
#include "usbd_core.h"
#include "usbd_desc.h"
#include "usbd_cdc.h"
#include "usbd_cdc_if.h"
#include "zh_font.h"
#include "pet_sprites.h"
#include "touch_cap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

USBD_HandleTypeDef g_usbd_handle = {0};

/* 1984 Macintosh Platinum Palette (RGB565) */
#define MAC_PLATINUM    0xEF5D
#define MAC_WHITE       0xFFFF
#define MAC_BLACK       0x1082
#define MAC_MUTED       0x5AEB
#define MAC_TRACK       0xE73C
#define MAC_BEIGE       0xEF5C
#define MAC_GRID        0xCE59

/* Exact PC Subscreen Quota Colors */
#define MAC_GEMINI      0x3D4A  /* #3DA852 */
#define MAC_CODEX       0x6AF9  /* #6B5CC9 */
#define MAC_CLAUDE      0xC38A  /* #C67054 */

/* Apple 6-Color Rainbow */
#define MAC_GREEN       0x65C8
#define MAC_YELLOW      0xFDC4
#define MAC_ORANGE      0xF403
#define MAC_RED         0xE1C7
#define MAC_PURPLE      0x91F2
#define MAC_BLUE        0x04FB

/* Page 2 Hi-Fi Spectrum & Left Fader Telemetry Colors */
#define MAC_CPU_ORANGE  0xEAE0  /* #E85D04 Pulse Orange */
#define MAC_RAM_CYAN    0x0D3D  /* #0EA5E9 Electric Cyan */

/* Page 3 Sand-Gold Platinum Sequencer & Pixel Weather Icons */
#define MAC_SAND_LO     0xE71A  /* #E6E1D5 */
#define MAC_SAND_MD     0xD656  /* #D4CBB7 */
#define MAC_SAND_HI     0xBD92  /* #BFB297 */
#define MAC_SAND_ACC    0xACD0  /* #A89A7E */
#define MAC_SUN_GOLD    0xE547  /* #E5A93B */
#define MAC_CLOUD_GRY   0xC67A  /* #C5CCD6 */
#define MAC_RAIN_BLUE   0x4BD3  /* #4B7B9C */

#define HIST_LEN        48

typedef struct {
    char hour[6];
    char cond[12];
    int temp;
} ForecastSlot;

typedef struct {
    char time_str[12];
    char date_str[16];
    char weekday[12];
    char weather_cond[16];
    char weather_temp[8];
    char weather_min[8];
    char weather_max[8];
    int agy_5h, agy_1w; char agy_rst[16];
    int cdx_5h, cdx_1w; char cdx_rst[16];
    int cld_5h, cld_1w; char cld_rst[16];
    int cpu_pct, ram_pct, mem_used_t, mem_tot_t, cpu_temp;
    int rx_kbps, tx_kbps, proxy_ms, uptime_min;
    int app_c, hum_pct, wind_kmh, precip_pct;
    int hourly12[12];
    ForecastSlot slots[6];
    uint8_t pet_states[3];
    uint8_t has_data;
} MacScreenState;

static MacScreenState g_state;
static MacScreenState g_prev;
static uint8_t g_last_usb_conn = 0xFF;
static uint8_t g_page = 1;
static uint8_t g_last_page = 0;
static uint8_t g_cpu_hist[HIST_LEN];
static uint8_t g_ram_hist[HIST_LEN];
static uint8_t g_hist_count = 0;
static uint8_t g_manual_switch = 0;
static uint8_t g_sweep_col = 0;

static void state_init_defaults(void)
{
    int i;
    memset(&g_state, 0, sizeof(g_state)); /* All three pets start IDLE (0). */
    memset(&g_prev, 0xFF, sizeof(g_prev));
    strcpy(g_state.time_str, "--:--:--");
    strcpy(g_state.date_str, "2026-11-25");
    strcpy(g_state.weekday, "\xE5\x91\xA8\xE4\xB8\x89"); /* 周三 */
    strcpy(g_state.weather_cond, "\xE6\x99\xB4"); /* 晴 */
    strcpy(g_state.weather_temp, "--");
    strcpy(g_state.weather_min, "--");
    strcpy(g_state.weather_max, "--");
    g_state.agy_5h = -1; g_state.agy_1w = -1; strcpy(g_state.agy_rst, "--");
    g_state.cdx_5h = -1; g_state.cdx_1w = -1; strcpy(g_state.cdx_rst, "--");
    g_state.cld_5h = -1; g_state.cld_1w = -1; strcpy(g_state.cld_rst, "--");
    g_state.cpu_temp = -1;
    g_state.proxy_ms = -1;
    for (i = 0; i < 6; i++)
    {
        strcpy(g_state.slots[i].hour, "--");
        strcpy(g_state.slots[i].cond, "\xE6\x99\xB4");
        g_state.slots[i].temp = 0;
    }
    memset(g_cpu_hist, 0, sizeof(g_cpu_hist));
    memset(g_ram_hist, 0, sizeof(g_ram_hist));
}

static void draw_zh16_glyph(uint16_t x, uint16_t y, const uint8_t *bmp, uint16_t fg, uint16_t bg)
{
    uint8_t row, col;
    for (row = 0; row < 16; row++)
    {
        uint16_t bits = ((uint16_t)bmp[row * 2] << 8) | bmp[row * 2 + 1];
        for (col = 0; col < 16; col++)
        {
            lcd_draw_point(x + col, y + row, (bits & (0x8000 >> col)) ? fg : bg);
        }
    }
}


static void draw_utf8_16(uint16_t x, uint16_t y, const char *str, uint16_t fg, uint16_t bg)
{
    const uint8_t *p = (const uint8_t *)str;
    uint16_t cx = x;
    g_back_color = bg;
    while (*p != '\0')
    {
        if (*p < 0x80)
        {
            lcd_show_char(cx, y, (char)*p, 16, 0, fg);
            cx += 8;
            p += 1;
        }
        else if ((p[0] & 0xE0) == 0xE0 && p[1] != '\0' && p[2] != '\0')
        {
            uint32_t i;
            for (i = 0; i < ZH_FONT16_COUNT; i++)
            {
                if (g_zh_font16[i].u0 == p[0] && g_zh_font16[i].u1 == p[1] && g_zh_font16[i].u2 == p[2])
                {
                    draw_zh16_glyph(cx, y, g_zh_font16[i].bmp, fg, bg);
                    break;
                }
            }
            cx += 16;
            p += 3;
        }
        else
        {
            p += 1;
        }
    }
}


static uint16_t measure_utf8_16_width(const char *str)
{
    const uint8_t *p = (const uint8_t *)str;
    uint16_t w = 0;
    while (*p != '\0')
    {
        if (*p < 0x80) { w += 8; p += 1; }
        else if ((p[0] & 0xE0) == 0xE0 && p[1] && p[2]) { w += 16; p += 3; }
        else { p += 1; }
    }
    return w;
}

static void draw_str_bg(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint8_t size, const char *str, uint16_t fg, uint16_t bg)
{
    g_back_color = bg;
    lcd_show_string(x, y, w, h, size, (char *)str, fg);
}

static void draw_mac_card_frame(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    /* Draw only 3px bottom & right shadow strips (never fill interior with black!) */
    lcd_fill(x + 3, y + h, x + w + 2, y + h + 2, MAC_BLACK);
    lcd_fill(x + w, y + 3, x + w + 2, y + h + 2, MAC_BLACK);
    lcd_fill(x, y, x + w - 1, y + h - 1, MAC_WHITE);
    lcd_draw_rectangle(x, y, x + w - 1, y + h - 1, MAC_BLACK);
}

/* Unified D2 SRAM buffers (0x30000000, 288KB total) & fast single-window blit */
#define MAC_BOX_W       50
#define MAC_BOX_H       50
#define COMP_BUF_PIXELS 65536
static uint16_t s_saved_bg[MAC_BOX_W * MAC_BOX_H];
static uint16_t s_next_bg[MAC_BOX_W * MAC_BOX_H];
static uint16_t s_glitch_bg[18 * 48];
#define s_comp_buf ((uint16_t *)0x30000000UL) /* 128KB D2 SRAM1 */
#define s_aux_buf  ((uint16_t *)0x30020000UL) /* 64KB  D2 SRAM2 (slider / P2 swept strip) */
#define s_spec_buf ((uint16_t *)0x30030000UL) /* 44KB  D2 SRAM2 (288x76 audio spectrum) */
static uint8_t  g_aud_spec_dirty = 0U, g_p2_aux_ready = 0U;
static int16_t  g_p2_ax0 = 0, g_p2_ax1 = 0;
static int16_t  s_saved_x = 0, s_saved_y = 0;
static uint16_t s_saved_w = 0, s_saved_h = 0;
static int16_t  s_drawn_x = 0, s_drawn_y = 0;
static uint32_t s_drawn_tick = 0U;
static int      s_drawn_ram = 38;
static uint8_t  s_drawn_mv = 0U, s_drawn_pose = 0U;

static void patch_fill(uint16_t *patch, int16_t pw, int16_t ph, int16_t rx0, int16_t ry0, int16_t rx1, int16_t ry1, uint16_t col)
{
    int16_t y, x;
    if (rx0 < 0) rx0 = 0;
    if (ry0 < 0) ry0 = 0;
    if (rx1 >= pw) rx1 = pw - 1;
    if (ry1 >= ph) ry1 = ph - 1;
    for (y = ry0; y <= ry1; y++)
        for (x = rx0; x <= rx1; x++)
            patch[(int32_t)y * pw + x] = col;
}

static void patch_rect(uint16_t *patch, int16_t pw, int16_t ph, int16_t rx0, int16_t ry0, int16_t rx1, int16_t ry1, uint16_t col)
{
    patch_fill(patch, pw, ph, rx0, ry0, rx1, ry0, col);
    patch_fill(patch, pw, ph, rx0, ry1, rx1, ry1, col);
    patch_fill(patch, pw, ph, rx0, ry0, rx0, ry1, col);
    patch_fill(patch, pw, ph, rx1, ry0, rx1, ry1, col);
}

extern const unsigned char asc2_1206[95][12];

static void patch_str_12(uint16_t *patch, int16_t pw, int16_t ph, int16_t rx, int16_t ry, const char *str, uint16_t fg)
{
    while (str != NULL && *str != '\0')
    {
        unsigned char uc = (unsigned char)(*str++);
        if (uc >= ' ' && uc <= '~')
        {
            const unsigned char *pfont = asc2_1206[uc - ' '];
            int16_t x = rx, y = ry;
            uint8_t t, t1;
            for (t = 0; t < 12U; t++)
            {
                uint8_t temp = pfont[t];
                for (t1 = 0; t1 < 8U; t1++)
                {
                    if ((temp & 0x80U) != 0U && x >= 0 && x < pw && y >= 0 && y < ph)
                        patch[(int32_t)y * pw + x] = fg;
                    temp <<= 1;
                    y++;
                    if ((y - ry) == 12)
                    {
                        y = ry;
                        x++;
                        break;
                    }
                }
            }
        }
        rx += 6;
    }
}

static uint16_t mac_read_scanline(uint8_t *ok)
{
    uint16_t hi = 0, lo = 0;
    volatile uint16_t dummy;
    *ok = 0;
    if (lcdltdc.pwidth != 0) return 0;
    if (lcddev.id == 0x5510)
    {
        lcd_wr_regno(0x4500); __NOP(); hi = LCD->LCD_RAM;
        lcd_wr_regno(0x4501); __NOP(); lo = LCD->LCD_RAM;
        *ok = 1;
        return ((hi & 0x03U) << 8) | (lo & 0xFFU);
    }
    else if (lcddev.id == 0x9806 || lcddev.id == 0x5310 || lcddev.id == 0x7796)
    {
        lcd_wr_regno(0x45);
        __NOP(); dummy = LCD->LCD_RAM; (void)dummy;
        __NOP(); hi = LCD->LCD_RAM;
        __NOP(); lo = LCD->LCD_RAM;
        *ok = 1;
        return ((hi & 0x03U) << 8) | (lo & 0xFFU);
    }
    return 0;
}

/* Wait briefly if the 60Hz raster beam is inside [sx..ex] (landscape MV=1 scans along X 0..799) */
static void mac_wait_safe_beam(uint16_t sx, uint16_t ex)
{
    uint8_t ok = 0;
    uint16_t prev = mac_read_scanline(&ok);
    uint16_t tries = 0, same = 0;
    if (!ok) return;
    while (tries < 140U)
    {
        uint16_t sl = mac_read_scanline(&ok);
        if (sl != prev) { prev = sl; same = 0; }
        else if (++same > 10U) break;
        if (sl >= 800U || (sl + 12U < sx) || (sl > ex + 16U)) break;
        tries++;
    }
}

/* Single hardware-window burst write (~70us for 46x44 vs 44 cursor resets in lcd_color_fill) */
static void mac_lcd_blit(uint16_t sx, uint16_t sy, uint16_t ex, uint16_t ey, const uint16_t *buf)
{
    uint32_t total, i;
    if (ex < sx || ey < sy) return;
    if (lcdltdc.pwidth != 0)
    {
        ltdc_color_fill(sx, sy, ex, ey, (uint16_t *)buf);
        return;
    }
    total = (uint32_t)(ex - sx + 1U) * (uint32_t)(ey - sy + 1U);
    lcd_set_window(sx, sy, (uint16_t)(ex - sx + 1U), (uint16_t)(ey - sy + 1U));
    lcd_write_ram_prepare();
    for (i = 0; i < total; i++)
    {
        LCD->LCD_RAM = buf[i];
    }
    lcd_set_window(0, 0, lcddev.width, lcddev.height);
}

static void mac_blit_buf_with_sprite(uint16_t cx, uint16_t cy, uint16_t cw, uint16_t ch);

static void fader_clip_fill(uint16_t *dst, int16_t cw, int16_t ch, int16_t ox,
                            int16_t bx0, int16_t by0, int16_t bx1, int16_t by1, uint16_t col)
{
    int16_t lx0 = bx0 - ox, lx1 = bx1 - ox;
    if (lx0 < 0) lx0 = 0;
    if (lx1 >= cw) lx1 = cw - 1;
    if (lx0 <= lx1 && by0 <= by1)
        patch_fill(dst, cw, ch, lx0, by0, lx1, by1, col);
}

static void draw_synth_fader_to_buf(uint16_t *dst, uint16_t w, uint16_t h, int pct,
                                    uint16_t fill_col, uint8_t segs, uint8_t active_flags,
                                    int ghost_pct, int8_t v_off, uint8_t bounce_pad)
{
    int clamped = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    int8_t vo = bounce_pad ? (v_off < -2 ? -2 : (v_off > 3 ? 3 : v_off)) : 0;
    int16_t ch = bounce_pad ? (int16_t)(h + 5U) : (int16_t)h;
    int16_t cw = (int16_t)w;
    int16_t base_ry = bounce_pad ? (int16_t)(2 + vo) : 0;
    int16_t slot_ry0 = base_ry + 3;
    int16_t slot_ry1 = base_ry + (int16_t)h - 4;
    uint16_t cap_w = 9;
    int16_t cap_rx0 = 2 + (int16_t)((uint32_t)(w - 4U - cap_w) * (uint32_t)clamped / 100U);
    int16_t cap_rx1 = cap_rx0 + (int16_t)cap_w - 1;
    int16_t cap_mid = cap_rx0 + 4;
    int16_t ghost_rx = -1;
    uint16_t i, q;
    uint16_t total_seg_w = w - 4U - (uint16_t)(segs - 1U) * 2U;
    uint16_t seg_w = total_seg_w / segs;
    int lit_px = (int)((uint32_t)(w - 4U) * (uint32_t)clamped / 100U);

    if (ghost_pct >= 0)
    {
        int gc = ghost_pct > 100 ? 100 : ghost_pct;
        ghost_rx = 2 + (int16_t)((uint32_t)(w - 4U - cap_w) * (uint32_t)gc / 100U) + (int16_t)(cap_w / 2U);
    }

    patch_fill(dst, cw, ch, 0, 0, cw - 1, ch - 1, MAC_WHITE);
    for (q = 1U; q <= 3U; q++)
    {
        int16_t tx = 2 + (int16_t)(((uint32_t)(w - 4U) * q) / 4U);
        fader_clip_fill(dst, cw, ch, 0, tx, base_ry + 1, tx, base_ry + 2, MAC_MUTED);
        fader_clip_fill(dst, cw, ch, 0, tx, base_ry + (int16_t)h - 3, tx, base_ry + (int16_t)h - 2, MAC_MUTED);
    }
    patch_fill(dst, cw, ch, 0, slot_ry0, cw - 1, slot_ry1, MAC_BEIGE);
    patch_fill(dst, cw, ch, 0, slot_ry0, cw - 1, slot_ry0, MAC_BLACK);
    patch_fill(dst, cw, ch, 0, slot_ry1, cw - 1, slot_ry1, MAC_BLACK);
    patch_fill(dst, cw, ch, 0, slot_ry0, 0, slot_ry1, MAC_BLACK);
    patch_fill(dst, cw, ch, cw - 1, slot_ry0, cw - 1, slot_ry1, MAC_BLACK);

    if (pct >= 0 && clamped > 0)
    {
        for (i = 0; i < segs; i++)
        {
            int16_t sx0 = (int16_t)(2 + i * (seg_w + 2));
            int rel = (int)(sx0 - 2);
            int16_t sx1;
            if (rel >= lit_px) break;
            if (rel + (int)seg_w <= lit_px) sx1 = sx0 + (int16_t)seg_w - 1;
            else if (lit_px - rel >= 2) sx1 = (int16_t)(2 + lit_px - 1);
            else continue;
            fader_clip_fill(dst, cw, ch, 0, sx0, slot_ry0 + 2, sx1, slot_ry1 - 2, fill_col);
        }
    }
    if (ghost_rx >= 0 && ghost_rx < cw)
    {
        int16_t ry;
        fader_clip_fill(dst, cw, ch, 0, ghost_rx - 1, slot_ry0 + 1, ghost_rx + 1, slot_ry0 + 2, MAC_BLACK);
        fader_clip_fill(dst, cw, ch, 0, ghost_rx - 1, slot_ry1 - 2, ghost_rx + 1, slot_ry1 - 1, MAC_BLACK);
        for (ry = slot_ry0 + 3; ry <= slot_ry1 - 3; ry += 2)
            fader_clip_fill(dst, cw, ch, 0, ghost_rx, ry, ghost_rx, ry, MAC_BLACK);
    }
    fader_clip_fill(dst, cw, ch, 0, cap_rx1 + 1, base_ry + 2, cap_rx1 + 2, base_ry + (int16_t)h - 2, MAC_SAND_ACC);
    fader_clip_fill(dst, cw, ch, 0, cap_rx0, base_ry, cap_rx1, base_ry + (int16_t)h - 1, MAC_BLACK);
    fader_clip_fill(dst, cw, ch, 0, cap_rx0 + 1, base_ry + 1, cap_rx1 - 1, base_ry + (int16_t)h - 2, MAC_PLATINUM);
    fader_clip_fill(dst, cw, ch, 0, cap_rx0 + 1, base_ry + 1, cap_rx1 - 2, base_ry + 1, MAC_WHITE);
    fader_clip_fill(dst, cw, ch, 0, cap_rx0 + 1, base_ry + 1, cap_rx0 + 1, base_ry + (int16_t)h - 3, MAC_WHITE);
    fader_clip_fill(dst, cw, ch, 0, cap_rx0 + 2, base_ry + (int16_t)h - 2, cap_rx1 - 1, base_ry + (int16_t)h - 2, MAC_TRACK);
    fader_clip_fill(dst, cw, ch, 0, cap_rx1 - 1, base_ry + 2, cap_rx1 - 1, base_ry + (int16_t)h - 2, MAC_TRACK);
    if (active_flags & 1U)
    {
        fader_clip_fill(dst, cw, ch, 0, cap_mid, base_ry + 2, cap_mid, base_ry + 2, MAC_BLACK);
        fader_clip_fill(dst, cw, ch, 0, cap_mid, base_ry + 3, cap_mid, base_ry + (int16_t)h - 4, fill_col);
        fader_clip_fill(dst, cw, ch, 0, cap_mid, base_ry + (int16_t)h - 3, cap_mid, base_ry + (int16_t)h - 3, MAC_BLACK);
    }
    else
    {
        fader_clip_fill(dst, cw, ch, 0, cap_mid, base_ry + 3, cap_mid, base_ry + (int16_t)h - 4, MAC_BLACK);
    }
}

static void draw_synth_fader_ex(uint16_t x, uint16_t y, uint16_t w, uint16_t h, int pct,
                                uint16_t fill_col, uint8_t segs, uint8_t active_flags,
                                int ghost_pct, int8_t v_off, uint8_t bounce_pad)
{
    uint16_t y_outer = bounce_pad ? (uint16_t)((int16_t)y - 2) : y;
    uint16_t ch = bounce_pad ? (uint16_t)(h + 5U) : h;
    draw_synth_fader_to_buf(s_comp_buf, w, h, pct, fill_col, segs, active_flags, ghost_pct, v_off, bounce_pad);
    mac_blit_buf_with_sprite(x, y_outer, w, ch);
}

static void draw_synth_fader(uint16_t x, uint16_t y, uint16_t w, uint16_t h, int pct, uint16_t fill_col, uint8_t segs)
{
    draw_synth_fader_ex(x, y, w, h, pct, fill_col, segs, 0U, -1, 0, 0U);
}

static uint8_t mac_is_hour_night(int h)
{
    return (h >= 18 || h < 6) ? 1U : 0U;
}

static uint8_t mac_is_night(void)
{
    return mac_is_hour_night(atoi(g_state.time_str));
}

static const char * const *mac_weather_grid(const char *cond, uint8_t night)
{
    static const char * const sun12[12] = {
        ".....SS.....",".S...SS...S.","..S..KK..S..","...KKSSKK...",
        "..KSSSSSSK..","SSKSSSSSSKSS","SSKSSSSSSKSS","..KSSSSSSK..",
        "...KKSSKK...","..S..KK..S..",".S...SS...S.",".....SS....."
    };
    static const char * const moon12[12] = {
        "....KKKK....","..KKSSSSK...",".KSSSSK.....",".KSSSK......",
        "KSSSK.......","KSSSK.......","KSSSK.......","KSSSK.......",
        ".KSSSK..K...",".KSSSSKK....","..KKSSSSKK..","....KKKK...."
    };
    static const char * const partly12[12] = {
        "......SS....","....S.KK.S..",".....KSSK...","...KKKSSKS..",
        "..KWWWKKSS..",".KWWWWWK....","KWWWWWWWKK..","KWWWWWWWWWK.",
        "KWWWWWWWWWK.",".KKKKKKKKK..","............","............"
    };
    static const char * const partly_night12[12] = {
        "......KKK...","....KKSSSK..","....KSSK....","...KKKSS....",
        "..KWWWKKS...",".KWWWWWK....","KWWWWWWWKK..","KWWWWWWWWWK.",
        "KWWWWWWWWWK.",".KKKKKKKKK..","............","............"
    };
    static const char * const cloud12[12] = {
        "............","...KKKK.....","..KGGGGK....",".KGGGGGGKK..",
        "KGGGGGGGGGK.","KGGGGGGGGGGK","KGGGGGGGGGGK",".KKKKKKKKKK.",
        "..KKKKKKKK..","............","............","............"
    };
    static const char * const rain12[12] = {
        "...KKKK.....","..KGGGGK....",".KGGGGGGKK..","KGGGGGGGGGK.",
        "KGGGGGGGGGGK",".KKKKKKKKKK.","..B..B..B...",".B..B..B....",
        "..B..B..B...",".B..B..B....","............","............"
    };
    if (strstr(cond, "\xE9\x9B\xA8") || strstr(cond, "\xE9\x9B\xB7")) return rain12; /* 雨 / 雷 */
    if (strstr(cond, "\xE5\xA4\x9A\xE4\xBA\x91")) return night ? partly_night12 : partly12; /* 多云 */
    if (strstr(cond, "\xE6\x99\xB4")) return night ? moon12 : sun12; /* 晴 */
    return cloud12;
}

static uint16_t mac_weather_pixel(char ch)
{
    if (ch == 'S') return MAC_SUN_GOLD;
    if (ch == 'K') return MAC_BLACK;
    if (ch == 'W') return MAC_WHITE;
    if (ch == 'G') return MAC_CLOUD_GRY;
    if (ch == 'B') return MAC_RAIN_BLUE;
    return 0U;
}

static void patch_weather_icon_ex(uint16_t *patch, int16_t pw, int16_t ph, int16_t rx, int16_t ry,
                                  const char *cond, uint8_t scale, uint8_t night)
{
    const char * const *grid = mac_weather_grid(cond, night);
    uint8_t r, c;
    for (r = 0; r < 12U; r++)
    {
        for (c = 0; c < 12U; c++)
        {
            uint16_t col = mac_weather_pixel(grid[r][c]);
            if (col != 0U)
                patch_fill(patch, pw, ph, rx + (int16_t)c * (int16_t)scale, ry + (int16_t)r * (int16_t)scale,
                           rx + (int16_t)(c + 1U) * (int16_t)scale - 1, ry + (int16_t)(r + 1U) * (int16_t)scale - 1, col);
        }
    }
}

static void draw_weather_icon_ex(uint16_t x, uint16_t y, const char *cond, uint8_t scale, uint8_t night)
{
    const char * const *grid = mac_weather_grid(cond, night);
    uint8_t r, c;
    for (r = 0; r < 12U; r++)
    {
        for (c = 0; c < 12U; c++)
        {
            uint16_t col = mac_weather_pixel(grid[r][c]);
            if (col != 0U)
            {
                if (scale == 1U) lcd_draw_point(x + c, y + r, col);
                else lcd_fill(x + c * scale, y + r * scale, x + (c + 1U) * scale - 1U, y + (r + 1U) * scale - 1U, col);
            }
        }
    }
}

static void draw_weather_icon(uint16_t x, uint16_t y, const char *cond, uint8_t scale)
{
    draw_weather_icon_ex(x, y, cond, scale, mac_is_night());
}


/* Borderless 18x19 (rendered 2x -> 36x38) 1984 Happy Mac Companion + Living-Pet Motion AI */
enum { MAC_POSE_NORM = 0, MAC_POSE_NAP = 1, MAC_POSE_NOTE = 2, MAC_POSE_SURF = 3, MAC_POSE_PING = 4, MAC_POSE_ALERT = 5, MAC_POSE_SQUISH = 6, MAC_POSE_YAWN = 7, MAC_POSE_LISTEN = 8 };
enum { EMOTE_NONE = 0, EMOTE_HAPPY = 1, EMOTE_WINCE = 2, EMOTE_CURIOUS = 3, EMOTE_STARTLED = 4, EMOTE_SLEEPY = 5, EMOTE_WINK = 6 };
enum { JSTAGE_NONE = 0, JSTAGE_WINDUP = 1, JSTAGE_AIR = 2, JSTAGE_LAND = 3 };

typedef struct {
    int16_t x, y, prev_x, prev_y;
    int16_t sx, sy, tx, ty;
    uint8_t zone;       /* 0: Left Stage, 1: Right Page */
    uint8_t plat;       /* 0: Weather/Spectrum, 1: RAM, 2: Proxy */
    uint8_t t_plat;
    uint8_t jumping;
    uint8_t sliding;
    uint8_t idle_beh;   /* 0: walk, 1: nap, 2: note, 3: faderPush */
    uint8_t left_acts;
    uint32_t phase_ms;
    uint32_t dur_ms;
    uint32_t pause_ms;
    uint32_t anim_tick;
    /* Living-Pet Physics, Gaze & Event AI */
    int8_t   gaze_x, gaze_y;
    uint8_t  emote;
    uint16_t emote_ms;
    uint8_t  jump_stage;
    uint8_t  stage_ticks;
    uint8_t  walk_phase;
    uint8_t  hesitate;
    uint8_t  curious_jump;
    int16_t  last_cpu, last_rx, last_proxy;
    /* Somersault & Left Spectrum Interaction */
    uint8_t  flip_active;
    int8_t   flip_dir;
    uint8_t  spec_col;
    /* Page 1 Mixer Play (Dual-Fader & Motorized Spring) */
    uint8_t p1_card, p1_row;
    int p1_true_pct, p1_slide_pct, p1_far_pct;
    uint8_t p1_sec_active, p1_sec_card, p1_sec_row;
    int16_t p1_sec_true, p1_sec_far;
    uint16_t p1_sec_ms;
    /* Page 2 Surf & Hardware Card Play */
    int8_t surf_dir;
    uint32_t right_ms;
    uint8_t p2_sub;     /* 0: RAM EQ surf, 1: Net Oscilloscope, 2: Sentinel ECG */
    uint8_t act_style;  /* Per-visit randomized choreography variant */
    /* Page 3 Staircase & Weather */
    uint8_t p3_step, p3_prev_step, p3_hops, p3_sub; /* p3_sub: 0=steps, 1=weather */
    uint8_t p3_wtype;   /* 0=partly, 1=rain, 2=sun, 3=cloud */
    uint8_t p3_rb_idx;  /* 0..5 top-bar Apple rainbow index */
    /* Card-Edge Portals & Peek-a-boo (0=off, 1=to_exit, 2=exit_peek, 3=hidden, 4=emerge, 5=emerge_peek) */
    uint8_t portal_st;
    uint8_t portal_mode; /* 0=wraparound, 1=peek-a-boo, 2=P2 surf wrap */
    int8_t  portal_dir;  /* -1=exit left->enter right, +1=exit right->enter left */
    int16_t portal_ret_x;
    uint8_t drew_once;
} MacWorld;

static MacWorld g_mac = {
    180, 130, 180, 130, 180, 130, 180, 130,
    0, 0, 0, 0, 0, 1, 0, 0, 400, 3500, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, 0, 1, 5,
    0, 0, 86, 86, 50, 0, 0, 0, 86, 50, 0,
    1, 0, 0, 0, 5, 5, 4, 0, 0, 0,
    0, 0, 0, 0, 0
};
static int8_t  s_p1_bounce_d[6] = { 0, 0, 0, 0, 0, 0 };
static uint8_t s_p1_bounce_t[6] = { 0, 0, 0, 0, 0, 0 };
static uint8_t s_aud_lvl[16];
static uint8_t s_aud_prev_bar[16];
static int16_t s_aud_peak_q4[16];
static int16_t s_aud_vel_q4[16];
static uint8_t g_audio_on = 0U;
static int16_t g_aud_yoff = 0, g_aud_yoff_tgt = 0;
static int16_t s_glitch_x = -1, s_glitch_y = -1;
static uint8_t s_glitch_w = 18U, s_glitch_h = 48U;
static uint16_t s_exit_glitch_ms = 0U;
static uint32_t g_audio_last_ms = 0U;
static uint32_t g_rng = 0x19840124U;
static const uint16_t g_apple_rb[6] = { MAC_GREEN, MAC_YELLOW, MAC_ORANGE, MAC_RED, MAC_PURPLE, MAC_BLUE };

static uint32_t mac_rand(void)
{
    g_rng ^= (uint32_t)HAL_GetTick() * 0x9E3779B9U;
    g_rng ^= ((uint32_t)g_state.rx_kbps << 11) ^ ((uint32_t)g_state.cpu_pct << 5) ^ g_mac.anim_tick;
    g_rng = g_rng * 1664525U + 1013904223U;
    return (g_rng >> 16);
}

static const int16_t g_plat_y[3] = { 130, 215, 380 };
static const int16_t g_plat_min[3] = { 30, 78, 30 };
static const int16_t g_plat_max[3] = { 268, 182, 268 };
static const uint16_t g_p1_cy[3] = { 48, 191, 334 };
static const uint16_t g_p1_cols[3] = { MAC_GEMINI, MAC_CODEX, MAC_CLAUDE };
static uint16_t quota_color(int pct, uint16_t normal_col);
static uint16_t mac_p2_wave_top_y(int16_t x_center);

static int p1_quota_pct(uint8_t card, uint8_t row)
{
    int p = 50;
    if (card == 0U) p = (row == 0U) ? g_state.agy_5h : g_state.agy_1w;
    else if (card == 1U) p = (row == 0U) ? g_state.cdx_5h : g_state.cdx_1w;
    else p = (row == 0U) ? g_state.cld_5h : g_state.cld_1w;
    return (p < 0) ? 50 : p;
}

static uint16_t p1_setup_target(uint8_t card, uint8_t row, uint8_t dmin, uint8_t drnd)
{
    int far2, delta = (int)(dmin + (mac_rand() % drnd));
    g_mac.p1_card = card;
    g_mac.p1_row = row;
    g_mac.p1_true_pct = p1_quota_pct(card, row);
    g_mac.p1_slide_pct = g_mac.p1_true_pct;
    far2 = (g_mac.p1_true_pct > 50) ? (g_mac.p1_true_pct - delta) : (g_mac.p1_true_pct + delta);
    if (far2 < 4) far2 = 4;
    if (far2 > 96) far2 = 96;
    g_mac.p1_far_pct = far2;
    return g_p1_cy[card] + (row == 0U ? 61U : 93U);
}

static void p1_draw_slider_ui(uint8_t card, uint8_t row, int pct, uint8_t active, int ghost, int8_t voff)
{
    char pbuf[12];
    uint16_t fy = g_p1_cy[card] + (row == 0U ? 61U : 93U);
    draw_synth_fader_ex(414, fy, 304, 19, pct, quota_color(pct, g_p1_cols[card]), 10, active, ghost, voff, 1U);
    sprintf(pbuf, "%d%% ", pct);
    draw_str_bg(734, fy + 1, 46, 16, 16, pbuf, MAC_BLACK, MAC_WHITE);
}

static uint8_t mac_step_to(int16_t *v, int16_t tgt, int16_t spd)
{
    int16_t dx = tgt - *v;
    if (dx > spd) *v += spd;
    else if (dx < -spd) *v -= spd;
    else { *v = tgt; return 1U; }
    return (*v == tgt) ? 1U : 0U;
}

static int16_t mac_p2_wave_feet_y(int16_t x)
{
    int16_t yl = (int16_t)mac_p2_wave_top_y(x + 10) - 38;
    int16_t yr = (int16_t)mac_p2_wave_top_y(x + 26) - 38;
    return (yl < yr) ? yl : yr;
}

static uint8_t mac_overlaps_box(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
    if (s_saved_w == 0 || s_saved_h == 0) return 0;
    return !(x1 < s_saved_x || x0 >= s_saved_x + (int16_t)s_saved_w ||
             y1 < s_saved_y || y0 >= s_saved_y + (int16_t)s_saved_h);
}

static void mac_hide_and_restore(void)
{
    if (s_saved_w > 0 && s_saved_h > 0)
    {
        mac_wait_safe_beam((uint16_t)s_saved_x, (uint16_t)(s_saved_x + (int16_t)s_saved_w - 1));
        mac_lcd_blit((uint16_t)s_saved_x, (uint16_t)s_saved_y,
                     (uint16_t)(s_saved_x + (int16_t)s_saved_w - 1),
                     (uint16_t)(s_saved_y + (int16_t)s_saved_h - 1), s_saved_bg);
        s_saved_w = 0;
        s_saved_h = 0;
    }
}

static void mac_clip_bounds(int16_t *cx0, int16_t *cx1)
{
    if (g_mac.portal_st != 0U ||
        (g_mac.zone == 1U && g_page == 2U && g_mac.p2_sub == 0U && !g_mac.jumping))
    {
        *cx0 = (g_mac.zone == 0U) ? 15 : 341;
        *cx1 = (g_mac.zone == 0U) ? 324 : 784;
    }
    else
    {
        *cx0 = 0;
        *cx1 = 799;
    }
}

static void mac_calc_box(int16_t x0, int16_t y0, int16_t *out_sx, int16_t *out_sy, uint16_t *out_w, uint16_t *out_h)
{
    int16_t cx0, cx1;
    int16_t sy_min = (g_mac.portal_st == 6U) ? 49 : 38;
    int16_t sx = x0 - 7, sy = y0 - 6;
    int16_t ex = sx + MAC_BOX_W - 1, ey = sy + MAC_BOX_H - 1;
    uint16_t nw, nh;
    mac_clip_bounds(&cx0, &cx1);
    if (sx < cx0) sx = cx0;
    if (sy < sy_min) sy = sy_min;
    if (ex > cx1) ex = cx1;
    if (ey > 477) ey = 477;
    if (ex < sx || ey < sy)
    {
        *out_sx = cx0; *out_sy = sy_min; *out_w = 0U; *out_h = 0U;
        return;
    }
    nw = (uint16_t)(ex - sx + 1);
    nh = (uint16_t)(ey - sy + 1);
    if (nw > MAC_BOX_W) nw = MAC_BOX_W;
    if (nh > MAC_BOX_H) nh = MAC_BOX_H;
    *out_sx = sx; *out_sy = sy; *out_w = nw; *out_h = nh;
}

static void mac_draw_cd_blocks(int16_t pw, int16_t ph, int16_t rx0, int16_t ry0, int16_t rw, int16_t rh, uint8_t nblk, uint8_t nslice)
{
    static const uint16_t g_pal[8] = { MAC_RED, MAC_GEMINI, MAC_BLUE, MAC_RAM_CYAN, 0xF81FU, 0xFFE0U, MAC_BLACK, MAC_WHITE };
    uint8_t i;
    if (rw <= 2 || rh <= 2) return;
    for (i = 0U; i < nblk; i++)
    {
        int16_t bw = 4 + (int16_t)(mac_rand() % 6U);
        int16_t bh = 4 + (int16_t)(mac_rand() % 6U);
        int16_t rx, ry;
        if (bw > rw) bw = rw;
        if (bh > rh) bh = rh;
        rx = rx0 + (int16_t)(mac_rand() % (uint32_t)(rw - bw + 1));
        ry = ry0 + (int16_t)(mac_rand() % (uint32_t)(rh - bh + 1));
        patch_fill(s_comp_buf, pw, ph, rx, ry, rx + bw - 1, ry + bh - 1, g_pal[mac_rand() & 7U]);
    }
    for (i = 0U; i < nslice; i++)
    {
        int16_t sh = 2 + (int16_t)(mac_rand() & 1U);
        int16_t sw = 8 + (int16_t)(mac_rand() % (uint32_t)(rw > 8 ? (rw - 7) : 1));
        int16_t rx, ry;
        if (sw > rw) sw = rw;
        if (sh > rh) sh = rh;
        rx = rx0 + (int16_t)(mac_rand() % (uint32_t)(rw - sw + 1));
        ry = ry0 + (int16_t)(mac_rand() % (uint32_t)(rh - sh + 1));
        patch_fill(s_comp_buf, pw, ph, rx, ry, rx + sw - 1, ry + sh - 1, g_pal[mac_rand() & 7U]);
    }
}

static void mac_glitch_step(uint8_t mode, uint8_t is_top, int8_t edge_dir, int16_t coord)
{
    if (mode == 2U)
    {
        if (s_glitch_y >= 0)
        {
            mac_wait_safe_beam((uint16_t)s_glitch_x, (uint16_t)(s_glitch_x + (int16_t)s_glitch_w - 1));
            mac_lcd_blit((uint16_t)s_glitch_x, (uint16_t)s_glitch_y,
                         (uint16_t)(s_glitch_x + (int16_t)s_glitch_w - 1),
                         (uint16_t)(s_glitch_y + (int16_t)s_glitch_h - 1), s_glitch_bg);
            s_glitch_x = -1; s_glitch_y = -1;
        }
        return;
    }
    if (mode == 0U)
    {
        int16_t gx, gy;
        uint8_t gw, gh;
        uint16_t r, c;
        mac_hide_and_restore();
        g_mac.drew_once = 0U;
        if (is_top)
        {
            gx = coord - 5;
            if (gx < 342) gx = 342;
            if (gx > 736) gx = 736;
            gy = 41; gw = 46U; gh = 18U;
        }
        else
        {
            gx = (g_mac.zone == 0U) ? ((edge_dir < 0) ? 6 : 315) : ((edge_dir < 0) ? 331 : 776);
            gy = coord;
            if (gy < 52) gy = 52;
            if (gy > 414) gy = 414;
            gw = 18U; gh = 48U;
        }
        s_glitch_x = gx; s_glitch_y = gy; s_glitch_w = gw; s_glitch_h = gh;
        for (r = 0U; r < gh; r++)
            for (c = 0U; c < gw; c++)
                s_glitch_bg[r * gw + c] = (uint16_t)lcd_read_point((uint16_t)(gx + (int16_t)c), (uint16_t)(gy + (int16_t)r));
    }
    if (s_glitch_y < 0) return;
    memcpy(s_comp_buf, s_glitch_bg, (size_t)s_glitch_w * (size_t)s_glitch_h * 2U);
    mac_draw_cd_blocks((int16_t)s_glitch_w, (int16_t)s_glitch_h, 0, 0, (int16_t)s_glitch_w, (int16_t)s_glitch_h, 8U, 3U);
    mac_wait_safe_beam((uint16_t)s_glitch_x, (uint16_t)(s_glitch_x + (int16_t)s_glitch_w - 1));
    mac_lcd_blit((uint16_t)s_glitch_x, (uint16_t)s_glitch_y,
                 (uint16_t)(s_glitch_x + (int16_t)s_glitch_w - 1),
                 (uint16_t)(s_glitch_y + (int16_t)s_glitch_h - 1), s_comp_buf);
}

static uint16_t mac_sample_bg_px(int16_t px, int16_t py,
                                 int16_t ax0, int16_t ay0, int16_t ax1, int16_t ay1,
                                 uint16_t ax_stride, const uint16_t *aux_buf)
{
    if (aux_buf && px >= ax0 && px <= ax1 && py >= ay0 && py <= ay1)
        return aux_buf[(int32_t)(py - ay0) * (int32_t)ax_stride + (px - ax0)];
    if (g_audio_on && g_aud_yoff >= 46 && px >= 28 && px <= 315 && py >= 138 && py <= 213)
        return s_spec_buf[(int32_t)(py - 138) * 288 + (px - 28)];
    if (g_mac.drew_once && s_saved_w > 0U &&
        px >= s_saved_x && px < s_saved_x + (int16_t)s_saved_w &&
        py >= s_saved_y && py < s_saved_y + (int16_t)s_saved_h)
        return s_saved_bg[(int32_t)(py - s_saved_y) * (int32_t)s_saved_w + (px - s_saved_x)];
    return (uint16_t)lcd_read_point((uint16_t)px, (uint16_t)py);
}

static void mac_capture_bg(int16_t x0, int16_t y0)
{
    int16_t nx = 0, ny = 0;
    uint16_t nw = 0U, nh = 0U, r, c;
    mac_calc_box(x0, y0, &nx, &ny, &nw, &nh);
    s_saved_w = 0U; s_saved_h = 0U;
    g_mac.drew_once = 0U;
    if (nw == 0U || nh == 0U) return;
    for (r = 0; r < nh; r++)
        for (c = 0; c < nw; c++)
            s_saved_bg[r * nw + c] = mac_sample_bg_px(nx + (int16_t)c, ny + (int16_t)r,
                                                      0, 0, -1, -1, 0U, NULL);
    s_saved_x = nx; s_saved_y = ny; s_saved_w = nw; s_saved_h = nh;
}

static void mac_prepare_overlap_bg(int16_t sx, int16_t sy, uint16_t nw, uint16_t nh,
                                   int16_t ax0, int16_t ay0, int16_t ax1, int16_t ay1,
                                   uint16_t ax_stride, const uint16_t *aux_buf)
{
    uint16_t r, c;
    for (r = 0; r < nh; r++)
    {
        int16_t py = sy + (int16_t)r;
        for (c = 0; c < nw; c++)
            s_comp_buf[(int32_t)r * nw + c] = mac_sample_bg_px(sx + (int16_t)c, py,
                                                               ax0, ay0, ax1, ay1, ax_stride, aux_buf);
    }
}

static void mac_restore_subrect(int16_t rx0, int16_t ry0, int16_t rx1, int16_t ry1)
{
    int16_t h, r;
    if (rx0 > rx1 || ry0 > ry1) return;
    h = ry1 - ry0 + 1;
    for (r = 0; r < h; r++)
    {
        int16_t sr = (ry0 + r) - s_saved_y;
        int16_t sc = rx0 - s_saved_x;
        mac_lcd_blit((uint16_t)rx0, (uint16_t)(ry0 + r), (uint16_t)rx1, (uint16_t)(ry0 + r),
                     &s_saved_bg[(int32_t)sr * (int16_t)s_saved_w + sc]);
    }
}

static void mac_restore_trailing_only(int16_t nx, int16_t ny, uint16_t nw, uint16_t nh)
{
    int16_t ox0 = s_saved_x, oy0 = s_saved_y;
    int16_t ox1 = s_saved_x + (int16_t)s_saved_w - 1;
    int16_t oy1 = s_saved_y + (int16_t)s_saved_h - 1;
    int16_t nx1 = nx + (int16_t)nw - 1;
    int16_t ny1 = ny + (int16_t)nh - 1;
    if (s_saved_w == 0 || s_saved_h == 0) return;
    if (ox1 < nx || ox0 > nx1 || oy1 < ny || oy0 > ny1)
    {
        mac_lcd_blit((uint16_t)ox0, (uint16_t)oy0, (uint16_t)ox1, (uint16_t)oy1, s_saved_bg);
        return;
    }
    if (nx > ox0) mac_restore_subrect(ox0, oy0, nx - 1, oy1);
    if (nx1 < ox1) mac_restore_subrect(nx1 + 1, oy0, ox1, oy1);
    {
        int16_t cx0 = nx > ox0 ? nx : ox0;
        int16_t cx1 = nx1 < ox1 ? nx1 : ox1;
        if (ny > oy0) mac_restore_subrect(cx0, oy0, cx1, ny - 1);
        if (ny1 < oy1) mac_restore_subrect(cx0, ny1 + 1, cx1, oy1);
    }
}

static uint8_t mac_somersault_rot(void)
{
    if (g_mac.jumping && g_mac.jump_stage == JSTAGE_AIR && g_mac.flip_active && g_mac.dur_ms > 0U)
    {
        uint32_t fu = (g_mac.phase_ms * 100U) / g_mac.dur_ms;
        uint8_t step;
        if (fu < 12U || fu >= 88U) return 0U;
        if (fu < 31U) step = 1U;
        else if (fu < 50U) step = 2U;
        else if (fu < 69U) step = 3U;
        else step = 4U;
        return (g_mac.flip_dir >= 0) ? step : (uint8_t)(5U - step);
    }
    return 0U;
}

static uint16_t mac_grid_col(char ch)
{
    if (ch == 'K') return MAC_BLACK;
    if (ch == 'W') return MAC_WHITE;
    if (ch == 'P') return MAC_PLATINUM;
    if (ch == 'S') return MAC_GRID;
    if (ch == 'O') return MAC_CPU_ORANGE;
    if (ch == 'C') return MAC_RAM_CYAN;
    if (ch == 'G') return MAC_GEMINI;
    if (ch == 'A') return MAC_SAND_ACC;
    return 0x7F1F;
}

static void sprite_fill_clip(int16_t pw, int16_t ph, int16_t lx0, int16_t lx1,
                             int16_t rx0, int16_t ry0, int16_t rx1, int16_t ry1, uint16_t col)
{
    if (rx0 < lx0) rx0 = lx0;
    if (rx1 > lx1) rx1 = lx1;
    if (rx0 <= rx1) patch_fill(s_comp_buf, pw, ph, rx0, ry0, rx1, ry1, col);
}

static void mac_overlay_sprite_in_buf(int16_t ux0, int16_t uy0, int16_t pw, int16_t ph,
                                      int16_t x0, int16_t y0, uint32_t tick, int ram_pct, uint8_t is_moving, uint8_t pose)
{
    static const char *mac_tmpl[19] = {
        ".KKKKKKKKKKKKKKKK.",
        "KPPPPPPPPPPPPPPPPK",
        "KPWWWWWWWWWWWWWWPK",
        "KPWKKKKKKKKKKKKWPK",
        "KPWKWWWWWWWWWWKWPK",
        "KPWKWWKWWWWKWWKWPK",
        "KPWKWWKWWWWKWWKWPK",
        "KPWKWWWWKWWWWWKWPK",
        "KPWKWWWKWWWWWWKWPK",
        "KPWKWWKKWWWWWWKWPK",
        "KPWKWWKWWWWKWWKWPK",
        "KPWKWWWKKKKWWWKWPK",
        "KPWKWWWWWWWWWWKWPK",
        "KPWKKKKKKKKKKKKWPK",
        "KPSSSSSSSSSSSSSSPK",
        "KPSKKKKKKSSSSCPSPK",
        "KPPPPPPPPPPPPPPPPK",
        "KPPPPPPPPPPPPPPPPK",
        ".KKKKKKKKKKKKKKKK."
    };
    char grid[19][18];
    uint8_t r, c;
    uint8_t mode = (ram_pct > 82) ? 2 : ((ram_pct >= 60) ? 1 : 0);
    uint8_t rot = mac_somersault_rot();
    int16_t cx0, cx1, lx0, lx1;
    int16_t bob = (is_moving && !g_mac.jumping && !g_mac.sliding)
                ? ((g_mac.walk_phase == 2U) ? 2 : ((g_mac.walk_phase & 1U) ? 1 : 0)) : 0;
    int16_t dy = (pose == MAC_POSE_SQUISH) ? (y0 + 2)
               : ((pose == MAC_POSE_NAP) ? (y0 + 1 + ((tick & 2U) ? 1 : 0))
               : ((pose == MAC_POSE_LISTEN && ((tick & 3U) == 1U || (tick & 3U) == 2U)) ? (y0 + 1) : (y0 - bob)));
    uint8_t em = g_mac.emote;

    mac_clip_bounds(&cx0, &cx1);
    lx0 = (cx0 > ux0) ? (cx0 - ux0) : 0;
    lx1 = (cx1 < ux0 + pw - 1) ? (cx1 - ux0) : (pw - 1);
    if (lx0 > lx1) return;

    for (r = 0; r < 19; r++)
        for (c = 0; c < 18; c++)
            grid[r][c] = mac_tmpl[r][c];

    if (pose == MAC_POSE_YAWN)
    {
        grid[5][6] = 'W'; grid[5][11] = 'W';
        grid[6][5] = 'K'; grid[6][6] = 'K'; grid[6][7] = 'K';
        grid[6][10] = 'K'; grid[6][11] = 'K'; grid[6][12] = 'K';
        grid[9][8] = 'K'; grid[9][9] = 'K';
        for (c = 7U; c <= 10U; c++) { grid[10][c] = 'K'; grid[11][c] = 'K'; }
        grid[15][13] = 'C';
    }
    else if (pose == MAC_POSE_NAP)
    {
        grid[5][6] = 'W'; grid[5][11] = 'W';
        grid[6][5] = 'K'; grid[6][6] = 'K'; grid[6][7] = 'K';
        grid[6][10] = 'K'; grid[6][11] = 'K'; grid[6][12] = 'K';
        grid[15][13] = 'C';
    }
    else if (pose == MAC_POSE_LISTEN)
    {
        uint8_t ny = ((tick & 3U) == 2U) ? 1U : 0U;
        grid[5][6] = 'W'; grid[5][11] = 'W';
        grid[6][6] = 'W'; grid[6][11] = 'W';
        if ((tick % 8U) == 7U)
        {
            grid[5 + ny][6] = 'K'; grid[5 + ny][11] = 'K';
        }
        else
        {
            grid[5 + ny][6] = 'K'; grid[6 + ny][5] = 'K'; grid[6 + ny][7] = 'K';
            grid[5 + ny][11] = 'K'; grid[6 + ny][10] = 'K'; grid[6 + ny][12] = 'K';
        }
        if (ny)
        {
            grid[10][6] = 'W'; grid[10][11] = 'W';
            grid[11][6] = 'K'; grid[11][11] = 'K';
            for (c = 7U; c <= 10U; c++) { grid[11][c] = 'W'; grid[12][c] = 'K'; }
        }
        grid[15][13] = ((tick & 1U) == 0U) ? 'O' : 'C';
    }
    else if (pose == MAC_POSE_ALERT || em == EMOTE_STARTLED)
    {
        grid[4][5] = 'K'; grid[4][12] = 'K';
        grid[15][13] = ((tick % 2U) == 0U) ? 'O' : 'K';
    }
    else if (pose == MAC_POSE_SQUISH || em == EMOTE_WINCE)
    {
        grid[5][6] = 'W'; grid[5][11] = 'W';
        grid[4][5] = 'K'; grid[5][6] = 'K'; grid[6][5] = 'K';
        grid[4][12] = 'K'; grid[5][11] = 'K'; grid[6][12] = 'K';
        grid[15][13] = 'C';
    }
    else if (em == EMOTE_HAPPY)
    {
        grid[6][6] = 'W'; grid[6][11] = 'W';
        grid[5][6] = 'K'; grid[6][5] = 'K'; grid[6][7] = 'K';
        grid[5][11] = 'K'; grid[6][10] = 'K'; grid[6][12] = 'K';
        if (pose == MAC_POSE_PING) grid[15][13] = ((tick % 2U) == 0U) ? 'K' : 'A';
    }
    else if (em == EMOTE_SLEEPY)
    {
        grid[5][6] = 'W'; grid[5][11] = 'W';
        grid[15][13] = 'C';
    }
    else if (em == EMOTE_WINK)
    {
        grid[5][11] = 'W';
        grid[6][10] = 'K'; grid[6][11] = 'K'; grid[6][12] = 'K';
    }
    else if (pose == MAC_POSE_PING)
    {
        grid[15][13] = ((tick % 2U) == 0U) ? 'K' : 'A';
        if (g_mac.gaze_x != 0 || g_mac.gaze_y != 0)
        {
            uint8_t lx = (uint8_t)(6 + g_mac.gaze_x);
            uint8_t rx = (uint8_t)(11 + g_mac.gaze_x);
            uint8_t ey = (uint8_t)(5 + g_mac.gaze_y);
            grid[5][6] = 'W'; grid[6][6] = 'W'; grid[5][11] = 'W'; grid[6][11] = 'W';
            grid[ey][lx] = 'K'; grid[ey + 1U][lx] = 'K';
            grid[ey][rx] = 'K'; grid[ey + 1U][rx] = 'K';
        }
    }
    else if (mode == 0)
    {
        uint32_t t = tick % 36U;
        if (t == 24U || t == 25U)
        {
            grid[5][6] = 'W'; grid[5][11] = 'W';
            grid[6][5] = 'K'; grid[6][6] = 'K'; grid[6][7] = 'K';
            grid[6][10] = 'K'; grid[6][11] = 'K'; grid[6][12] = 'K';
        }
        else if (t == 10U || t == 11U)
        {
            grid[5][11] = 'W';
            grid[6][10] = 'K'; grid[6][11] = 'K'; grid[6][12] = 'K';
        }
        else if (g_mac.gaze_x != 0 || g_mac.gaze_y != 0)
        {
            uint8_t lx = (uint8_t)(6 + g_mac.gaze_x);
            uint8_t rx = (uint8_t)(11 + g_mac.gaze_x);
            uint8_t ey = (uint8_t)(5 + g_mac.gaze_y);
            grid[5][6] = 'W'; grid[6][6] = 'W'; grid[5][11] = 'W'; grid[6][11] = 'W';
            grid[ey][lx] = 'K'; grid[ey + 1U][lx] = 'K';
            grid[ey][rx] = 'K'; grid[ey + 1U][rx] = 'K';
        }
        grid[15][13] = 'C';
    }
    else if (mode == 1)
    {
        uint32_t p = tick % 10U;
        uint8_t bar_col = (uint8_t)(5U + (p < 6U ? p : (10U - p)));
        for (c = 5; c <= 12; c++) grid[12][c] = 'S';
        grid[12][bar_col] = 'C';
        grid[12][bar_col + 1] = 'C';
        grid[12][bar_col + 2] = 'L';
        if ((tick % 20U) == 18U) { grid[5][6] = 'W'; grid[5][11] = 'W'; }
        else if (g_mac.gaze_x != 0 || g_mac.gaze_y != 0)
        {
            uint8_t lx = (uint8_t)(6 + g_mac.gaze_x);
            uint8_t rx = (uint8_t)(11 + g_mac.gaze_x);
            uint8_t ey = (uint8_t)(5 + g_mac.gaze_y);
            grid[5][6] = 'W'; grid[6][6] = 'W'; grid[5][11] = 'W'; grid[6][11] = 'W';
            grid[ey][lx] = 'K'; grid[ey + 1U][lx] = 'K';
            grid[ey][rx] = 'K'; grid[ey + 1U][rx] = 'K';
        }
        grid[15][13] = ((tick % 3U) == 0U) ? 'L' : 'W';
    }
    else
    {
        if ((tick % 4U) < 2U)
        {
            for (r = 4; r <= 12; r++)
                for (c = 4; c <= 13; c++)
                    if (grid[r][c] == 'W') grid[r][c] = 'P';
        }
        grid[5][6] = 'W'; grid[6][6] = 'W';
        grid[5][11] = 'W'; grid[6][11] = 'W';
        grid[5][5] = 'K'; grid[6][6] = 'K'; grid[7][5] = 'K';
        grid[5][12] = 'K'; grid[6][11] = 'K'; grid[7][12] = 'K';
        grid[10][6] = 'W'; grid[10][11] = 'W';
        for (c = 6; c <= 11; c++) grid[11][c] = 'O';
        grid[15][13] = ((tick % 2U) == 0U) ? 'O' : 'K';
    }

    if (rot == 0U)
    {
        for (r = 0; r < 19; r++)
        {
            uint8_t sq = (pose == MAC_POSE_SQUISH) ? 1U : 0U;
            uint8_t rr;
            if (sq && r == 16U) continue;
            rr = (sq && r > 16U) ? (uint8_t)(r - 1U) : r;
            for (c = 0; c < 18; c++)
            {
                char ch = grid[r][c];
                int16_t rx, ry;
                if (ch == '.') continue;
                rx = x0 + (int16_t)c * 2 - ux0;
                ry = dy + (int16_t)rr * 2 - uy0;
                sprite_fill_clip(pw, ph, lx0, lx1, rx, ry, rx + 1, ry + 1, mac_grid_col(ch));
            }
        }
    }
    else
    {
        /* Backward inverse-mapped 45/135/225/315 deg rotation at true 1:1 scale (181/256 ~= 1/sqrt(2)) */
        int16_t bx0 = x0 - 7 - ux0, by0 = dy - 6 - uy0;
        int16_t bx1 = x0 + 42 - ux0, by1 = dy + 43 - uy0;
        int16_t by, bx;
        if (bx0 < lx0) bx0 = lx0;
        if (by0 < 0) by0 = 0;
        if (bx1 > lx1) bx1 = lx1;
        if (by1 >= ph) by1 = ph - 1;
        for (by = by0; by <= by1; by++)
        {
            int16_t ty2 = (uy0 + by - dy) * 2 - 37;
            for (bx = bx0; bx <= bx1; bx++)
            {
                int16_t tx2 = (ux0 + bx - x0) * 2 - 35;
                int32_t u, v, sx_q9, sy_q9;
                char ch;
                if (rot == 1U)      { u = (int32_t)tx2 + ty2;  v = (int32_t)-tx2 + ty2; }
                else if (rot == 2U) { u = (int32_t)-tx2 + ty2; v = (int32_t)-tx2 - ty2; }
                else if (rot == 3U) { u = (int32_t)-tx2 - ty2; v = (int32_t)tx2 - ty2;  }
                else                { u = (int32_t)tx2 - ty2;  v = (int32_t)tx2 + ty2;  }
                sx_q9 = u * 181 + (36 << 8);
                sy_q9 = v * 181 + (38 << 8);
                if (sx_q9 < 0 || sx_q9 >= (36 << 9) || sy_q9 < 0 || sy_q9 >= (38 << 9)) continue;
                ch = grid[sy_q9 >> 10][sx_q9 >> 10];
                if (ch == '.') continue;
                s_comp_buf[(int32_t)by * pw + bx] = mac_grid_col(ch);
            }
        }
    }

    if (bob > 0 && rot == 0U)
    {
        int16_t fx = x0 - ux0, fy = y0 + 36 - uy0;
        int16_t l_off = (g_mac.walk_phase == 1U) ? -2 : 2;
        sprite_fill_clip(pw, ph, lx0, lx1, fx + 6 + l_off, fy, fx + 11 + l_off, fy + 1, MAC_BLACK);
        sprite_fill_clip(pw, ph, lx0, lx1, fx + 24 - l_off, fy, fx + 29 - l_off, fy + 1, MAC_BLACK);
    }
    if (pose == MAC_POSE_SURF)
    {
        int16_t rx = x0 - ux0, ry = dy - uy0;
        sprite_fill_clip(pw, ph, lx0, lx1, rx - 4, ry + 36, rx + 39, ry + 39, MAC_BLACK);
        sprite_fill_clip(pw, ph, lx0, lx1, rx - 3, ry + 37, rx + 38, ry + 38, MAC_SAND_HI);
        sprite_fill_clip(pw, ph, lx0, lx1, rx + 4, ry + 37, rx + 29, ry + 38, MAC_WHITE);
    }
    if (pose == MAC_POSE_NAP)
    {
        int16_t zo = (int16_t)(tick % 3U);
        int16_t zx = x0 + 34 - ux0, zy = y0 - zo - 1 - uy0;
        sprite_fill_clip(pw, ph, lx0, lx1, zx, zy, zx + 4, zy, MAC_MUTED);
        sprite_fill_clip(pw, ph, lx0, lx1, zx + 2, zy + 1, zx + 3, zy + 2, MAC_MUTED);
        sprite_fill_clip(pw, ph, lx0, lx1, zx, zy + 3, zx + 4, zy + 3, MAC_MUTED);
    }
    if (pose == MAC_POSE_LISTEN && rot == 0U)
    {
        int16_t rx = x0 - ux0, ry = dy - uy0;
        /* Retro over-ear headphones: padded headband arch + left/right earcups */
        sprite_fill_clip(pw, ph, lx0, lx1, rx + 4, ry - 4, rx + 31, ry - 1, MAC_BLACK);
        sprite_fill_clip(pw, ph, lx0, lx1, rx + 6, ry - 3, rx + 29, ry - 2, MAC_CPU_ORANGE);
        sprite_fill_clip(pw, ph, lx0, lx1, rx - 2, ry - 2, rx, ry + 8, MAC_BLACK);
        sprite_fill_clip(pw, ph, lx0, lx1, rx + 35, ry - 2, rx + 37, ry + 8, MAC_BLACK);
        sprite_fill_clip(pw, ph, lx0, lx1, rx - 5, ry + 7, rx, ry + 21, MAC_BLACK);
        sprite_fill_clip(pw, ph, lx0, lx1, rx - 4, ry + 9, rx - 2, ry + 19, MAC_CPU_ORANGE);
        sprite_fill_clip(pw, ph, lx0, lx1, rx - 1, ry + 9, rx - 1, ry + 19, MAC_PLATINUM);
        sprite_fill_clip(pw, ph, lx0, lx1, rx + 35, ry + 7, rx + 40, ry + 21, MAC_BLACK);
        sprite_fill_clip(pw, ph, lx0, lx1, rx + 37, ry + 9, rx + 39, ry + 19, MAC_CPU_ORANGE);
        sprite_fill_clip(pw, ph, lx0, lx1, rx + 36, ry + 9, rx + 36, ry + 19, MAC_PLATINUM);
    }
    if (pose == MAC_POSE_NOTE || pose == MAC_POSE_LISTEN)
    {
        int16_t no = (int16_t)((tick % 2U) * 2U);
        int16_t nx = x0 + 34 - ux0, ny = y0 - no - 1 - uy0;
        uint16_t ncol = (pose == MAC_POSE_LISTEN && (tick & 2U) == 0U) ? MAC_CPU_ORANGE : MAC_BLACK;
        sprite_fill_clip(pw, ph, lx0, lx1, nx + 2, ny, nx + 5, ny + 1, ncol);
        sprite_fill_clip(pw, ph, lx0, lx1, nx + 2, ny + 2, nx + 3, ny + 6, ncol);
        sprite_fill_clip(pw, ph, lx0, lx1, nx, ny + 5, nx + 3, ny + 7, ncol);
    }
    if (pose == MAC_POSE_PING)
    {
        int16_t rx = x0 - ux0, ry = dy - uy0;
        uint16_t outer_c = (g_state.proxy_ms >= 200) ? MAC_SUN_GOLD : MAC_SAND_ACC;
        sprite_fill_clip(pw, ph, lx0, lx1, rx - 2, ry + 13, rx - 1, ry + 21, MAC_BLACK);
        if ((tick % 2U) != 0U)
            sprite_fill_clip(pw, ph, lx0, lx1, rx - 4, ry + 10, rx - 3, ry + 24, outer_c);
    }
    if (em == EMOTE_CURIOUS)
    {
        int16_t ex_x = x0 + 36;
        int16_t qx, qy = ((dy < y0) ? (y0 - 2) : (dy - 2)) - uy0;
        if (ex_x + 5 > cx1) ex_x = x0 - 6;
        qx = ex_x - ux0;
        sprite_fill_clip(pw, ph, lx0, lx1, qx + 1, qy, qx + 2, qy + 1, MAC_BLUE);
        sprite_fill_clip(pw, ph, lx0, lx1, qx + 2, qy + 1, qx + 3, qy + 3, MAC_BLUE);
        sprite_fill_clip(pw, ph, lx0, lx1, qx + 1, qy + 3, qx + 2, qy + 4, MAC_BLUE);
        sprite_fill_clip(pw, ph, lx0, lx1, qx + 1, qy + 6, qx + 2, qy + 7, MAC_BLUE);
    }
    else if ((mode == 2 || pose == MAC_POSE_ALERT || em == EMOTE_STARTLED) && (tick % 4U) < 2U)
    {
        int16_t ex_x = x0 + 37;
        int16_t ax, ay = ((dy < y0) ? (y0 - 2) : (dy - 2)) - uy0;
        uint16_t acol = (pose == MAC_POSE_ALERT || em == EMOTE_STARTLED) ? MAC_RED : MAC_CPU_ORANGE;
        if (ex_x + 3 > cx1) ex_x = x0 - 5;
        ax = ex_x - ux0;
        sprite_fill_clip(pw, ph, lx0, lx1, ax, ay, ax + 1, ay + 5, acol);
        sprite_fill_clip(pw, ph, lx0, lx1, ax, ay + 7, ax + 1, ay + 8, acol);
    }
    if (s_exit_glitch_ms > 0U && (g_mac.portal_st == 4U || g_mac.portal_st == 6U))
    {
        int16_t bx0 = x0 - 7 - ux0, by0 = y0 - 6 - uy0;
        int16_t bx1 = x0 + 42 - ux0, by1 = y0 + 43 - uy0;
        int16_t rw, rh, rx0;
        if (bx0 < lx0) bx0 = lx0;
        if (by0 < 0) by0 = 0;
        if (bx1 > lx1) bx1 = lx1;
        if (by1 >= ph) by1 = ph - 1;
        rw = bx1 - bx0 + 1;
        rh = by1 - by0 + 1;
        rx0 = bx0;
        if (g_mac.portal_st == 6U) { if (rh > 16) rh = 16; }
        else { if (g_mac.portal_dir < 0 && rw > 16) { rx0 = bx1 - 15; rw = 16; } else if (rw > 16) { rw = 16; } }
        if (rw > 2 && rh > 2) mac_draw_cd_blocks(pw, ph, rx0, by0, rw, rh, 6U, 2U);
    }
}

/* Composite Happy Mac over a given background buffer in SRAM, then blit in one hardware burst */
static void mac_draw_composited_bg(const uint16_t *bg, int16_t ux0, int16_t uy0, int16_t pw, int16_t ph,
                                   int16_t x0, int16_t y0, uint32_t tick, int ram_pct, uint8_t is_moving, uint8_t pose)
{
    if (pw <= 0 || ph <= 0) return;
    memcpy(s_comp_buf, bg, (size_t)pw * (size_t)ph * 2U);
    mac_overlay_sprite_in_buf(ux0, uy0, pw, ph, x0, y0, tick, ram_pct, is_moving, pose);
    mac_wait_safe_beam((uint16_t)ux0, (uint16_t)(ux0 + pw - 1));
    mac_lcd_blit((uint16_t)ux0, (uint16_t)uy0,
                 (uint16_t)(ux0 + pw - 1), (uint16_t)(uy0 + ph - 1), s_comp_buf);
}

/* Single atomic union-box composite+erase+widget in 1 blit! Zero double-edge / trailing / chunk flicker! */
static uint8_t mac_draw_unified_atomic(int16_t nsx, int16_t nsy, uint16_t nw, uint16_t nh,
                                       int16_t x0, int16_t y0, uint32_t tick, int ram_pct,
                                       uint8_t is_moving, uint8_t pose,
                                       int16_t ax0, int16_t ay0, int16_t ax1, int16_t ay1,
                                       uint16_t ax_stride, const uint16_t *aux_buf)
{
    int16_t nx1 = nsx + (int16_t)nw - 1, ny1 = nsy + (int16_t)nh - 1;
    int16_t ux0 = nsx, uy0 = nsy, ux1 = nx1, uy1 = ny1;
    int16_t pw, ph, r, c;
    if (g_mac.drew_once && s_saved_w > 0U)
    {
        int16_t ox0 = s_saved_x, oy0 = s_saved_y;
        int16_t ox1 = s_saved_x + (int16_t)s_saved_w - 1, oy1 = s_saved_y + (int16_t)s_saved_h - 1;
        if (ox0 < ux0) ux0 = ox0;
        if (oy0 < uy0) uy0 = oy0;
        if (ox1 > ux1) ux1 = ox1;
        if (oy1 > uy1) uy1 = oy1;
    }
    if (aux_buf)
    {
        if (ax0 < ux0) ux0 = ax0;
        if (ay0 < uy0) uy0 = ay0;
        if (ax1 > ux1) ux1 = ax1;
        if (ay1 > uy1) uy1 = ay1;
    }
    pw = ux1 - ux0 + 1;
    ph = uy1 - uy0 + 1;
    if (pw <= 0 || ph <= 0 || (int32_t)pw * (int32_t)ph > COMP_BUF_PIXELS) return 0U;
    if (!aux_buf && (pw > 64 || ph > 64)) return 0U;

    for (r = 0; r < ph; r++)
    {
        int16_t py = uy0 + r;
        for (c = 0; c < pw; c++)
            s_comp_buf[(int32_t)r * pw + c] = mac_sample_bg_px(ux0 + c, py,
                                                               ax0, ay0, ax1, ay1, ax_stride, aux_buf);
    }
    for (r = 0; r < (int16_t)nh; r++)
    {
        int16_t sr = (nsy + r) - uy0;
        int16_t sc = nsx - ux0;
        memcpy(&s_saved_bg[(int32_t)r * (int16_t)nw], &s_comp_buf[(int32_t)sr * pw + sc], (size_t)nw * 2U);
    }
    s_saved_x = nsx; s_saved_y = nsy; s_saved_w = nw; s_saved_h = nh;
    mac_overlay_sprite_in_buf(ux0, uy0, pw, ph, x0, y0, tick, ram_pct, is_moving, pose);
    mac_wait_safe_beam((uint16_t)ux0, (uint16_t)ux1);
    mac_lcd_blit((uint16_t)ux0, (uint16_t)uy0, (uint16_t)ux1, (uint16_t)uy1, s_comp_buf);
    return 1U;
}

static void mac_draw_composited(int16_t x0, int16_t y0, uint32_t tick, int ram_pct, uint8_t is_moving, uint8_t pose)
{
    mac_draw_composited_bg(s_saved_bg, s_saved_x, s_saved_y, (int16_t)s_saved_w, (int16_t)s_saved_h,
                           x0, y0, tick, ram_pct, is_moving, pose);
}

static uint16_t mac_p3_step_top_y(uint8_t idx)
{
    int i, tmax_v = g_state.hourly12[0], tmin_v = g_state.hourly12[0], t;
    uint16_t bh;
    uint8_t slices;
    for (i = 1; i < 12; i++)
    {
        if (g_state.hourly12[i] > tmax_v) tmax_v = g_state.hourly12[i];
        if (g_state.hourly12[i] < tmin_v) tmin_v = g_state.hourly12[i];
    }
    if (tmax_v <= tmin_v) tmax_v = tmin_v + 4;
    if (tmin_v > 0) tmin_v = 0;
    t = g_state.hourly12[idx];
    bh = (uint16_t)((t - tmin_v) * 104 / (tmax_v - tmin_v + 1));
    if (bh < 14) bh = 14;
    slices = (uint8_t)(bh / 7U);
    if (slices < 2) slices = 2;
    return 224U - (uint16_t)slices * 7U;
}

static uint16_t mac_p2_wave_top_y(int16_t x_center)
{
    const uint16_t sx = 354, sy = 219, sw = 418, sh = 90;
    const uint8_t cols = 24, max_b = 15;
    const uint16_t col_w = (sw - (cols - 1) * 3) / cols;
    int c = (x_center - (int)sx) / (int)(col_w + 3);
    uint8_t idx, val, act_b;
    if (c < 0) c = 0;
    if (c >= cols) c = cols - 1;
    idx = (uint8_t)((uint16_t)c * (HIST_LEN - 1) / (cols - 1));
    val = g_ram_hist[idx];
    act_b = (uint8_t)((uint32_t)val * max_b / 100U);
    if (act_b < 1) act_b = 1;
    if ((c == (int)g_sweep_col || c + 1 == (int)g_sweep_col) && act_b < max_b) act_b++;
    return sy + sh - (uint16_t)act_b * 6U;
}

static uint16_t quota_color(int pct, uint16_t normal_col);
static void draw_spectrum_eq(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint8_t *hist, uint16_t col, uint8_t sweep_c, uint8_t prev_sweep_c, uint8_t only_sweep);
static uint16_t sand_color(int t, int is_cur);
static void draw_quota_card_content(uint16_t cy, uint8_t card_idx, const char *title, const char *sub, int p5, int prev_p5, int p1, const char *rst, uint16_t col, int prev_p1, uint8_t draw_static);

static uint8_t mac_current_pose(void)
{
    if (g_mac.jumping)
    {
        if (g_mac.jump_stage == JSTAGE_WINDUP ||
            (g_mac.jump_stage == JSTAGE_LAND && g_mac.stage_ticks == 2U))
            return MAC_POSE_SQUISH;
        return MAC_POSE_NORM;
    }
    if (g_mac.sliding) return MAC_POSE_NORM;
    if (g_mac.zone == 1 && g_page == 1)
    {
        if (g_mac.phase_ms < 120U) return MAC_POSE_SQUISH;
        if (g_mac.phase_ms >= 1440U) return MAC_POSE_NOTE;
        return MAC_POSE_NORM;
    }
    if (g_mac.zone == 1 && g_page == 2)
    {
        if (g_mac.p2_sub == 0) return MAC_POSE_SURF;
        if (g_mac.p2_sub == 1) return (g_mac.phase_ms < 450U) ? MAC_POSE_NOTE : MAC_POSE_PING;
        if (g_mac.phase_ms < 400U) return MAC_POSE_NORM;
        return (g_state.proxy_ms < 0) ? MAC_POSE_ALERT : MAC_POSE_PING;
    }
    if (g_mac.zone == 1 && g_page == 3 && g_mac.p3_sub == 0)
        return (g_mac.phase_ms < 100U) ? MAC_POSE_SQUISH : MAC_POSE_NOTE;
    if (g_mac.zone == 1 && g_page == 3 && g_mac.p3_sub == 1 && g_mac.p3_wtype == 2) return MAC_POSE_NAP;
    if (g_mac.zone == 0 && g_audio_on && g_mac.plat == 0U) return MAC_POSE_LISTEN;
    if (g_mac.zone == 0 && g_mac.pause_ms > 0)
    {
        if (g_mac.idle_beh == 1) return MAC_POSE_NAP;
        if (g_mac.idle_beh == 2) return MAC_POSE_NOTE;
    }
    return MAC_POSE_NORM;
}

static uint8_t s_rx_hist40[40];
static uint8_t s_tx_hist40[40];
static int8_t  s_ecg_y[196];
static uint8_t s_p2_sweep_x = 0;
static uint8_t s_p2_ecg_ph = 0;
static uint32_t s_p2_tick = 0;

static void p2_draw_clock_icon(uint16_t x, uint16_t y, uint8_t grain_step)
{
    static const char * const p2_clock_icon[16] = {
        ".KKKKKKKKKKKK.",
        ".KPPPPPPPPPPK.",
        ".KKKKKKKKKKKK.",
        "..KWWWWWWWWK..",
        "..KWYYYYYYWK..",
        "...KWYYYYWK...",
        "....KWYYWK....",
        ".....KWWK.....",
        ".....KWWK.....",
        "....KWWWWK....",
        "...KWWYYWWK...",
        "..KWWYYYYWWK..",
        "..KYYYYYYYYK..",
        ".KKKKKKKKKKKK.",
        ".KPPPPPPPPPPK.",
        ".KKKKKKKKKKKK."
    };
    uint8_t r, c;
    for (r = 0; r < 16U; r++)
    {
        for (c = 0; c < 14U; c++)
        {
            char ch = p2_clock_icon[r][c];
            uint16_t col = MAC_WHITE;
            if (ch == 'K') col = MAC_BLACK;
            else if (ch == 'P') col = MAC_PLATINUM;
            else if (ch == 'Y') col = MAC_SAND_ACC;
            lcd_draw_point(x + c, y + r, col);
        }
    }
    if (grain_step > 0U)
        lcd_draw_point(x + 6U, y + 6U + (uint16_t)grain_step, MAC_SAND_ACC);
}

static uint8_t p2_net_height26(int kbps, uint32_t tk)
{
    if (kbps <= 0) return ((tk & 15U) == 0U) ? 2U : 0U;
    if (kbps < 16) return (uint8_t)(3 + kbps / 3);
    if (kbps < 128) return (uint8_t)(8 + (kbps - 16) / 14);
    if (kbps < 1024) return (uint8_t)(16 + (kbps - 128) / 150);
    {
        int h = 22 + (kbps - 1024) / 1024;
        return (uint8_t)(h > 25 ? 25 : h);
    }
}

static void p2_draw_ping_bars(int proxy_ms, uint16_t bar_col)
{
    uint8_t bars = (proxy_ms < 0) ? 1U : ((proxy_ms < 50) ? 5U : ((proxy_ms < 120) ? 4U : ((proxy_ms < 220) ? 3U : 2U)));
    uint8_t i;
    lcd_fill(606, 421, 638, 432, MAC_WHITE);
    for (i = 0; i < 5U; i++)
    {
        uint16_t bx = 606U + (uint16_t)i * 7U;
        uint16_t bh = (uint16_t)(3U + i * 2U);
        lcd_fill(bx, 432U - bh + 1U, bx + 4U, 432U, (i < bars) ? bar_col : MAC_TRACK);
    }
}

static void mac_blit_buf_with_sprite(uint16_t cx, uint16_t cy, uint16_t cw, uint16_t ch)
{
    if (g_mac.drew_once &&
        mac_overlaps_box((int16_t)cx, (int16_t)cy, (int16_t)(cx + cw - 1U), (int16_t)(cy + ch - 1U)))
    {
        int16_t ix0 = ((int16_t)cx > s_saved_x) ? (int16_t)cx : s_saved_x;
        int16_t iy0 = ((int16_t)cy > s_saved_y) ? (int16_t)cy : s_saved_y;
        int16_t ix1 = ((int16_t)(cx + cw - 1U) < s_saved_x + (int16_t)s_saved_w - 1)
                    ? (int16_t)(cx + cw - 1U) : (s_saved_x + (int16_t)s_saved_w - 1);
        int16_t iy1 = ((int16_t)(cy + ch - 1U) < s_saved_y + (int16_t)s_saved_h - 1)
                    ? (int16_t)(cy + ch - 1U) : (s_saved_y + (int16_t)s_saved_h - 1);
        int16_t py, px;
        for (py = iy0; py <= iy1; py++)
            for (px = ix0; px <= ix1; px++)
                s_saved_bg[(py - s_saved_y) * (int16_t)s_saved_w + (px - s_saved_x)] =
                    s_comp_buf[(py - (int16_t)cy) * (int16_t)cw + (px - (int16_t)cx)];
        mac_overlay_sprite_in_buf((int16_t)cx, (int16_t)cy, (int16_t)cw, (int16_t)ch,
                                  s_drawn_x, s_drawn_y, s_drawn_tick,
                                  s_drawn_ram, s_drawn_mv, s_drawn_pose);
    }
    mac_wait_safe_beam(cx, cx + cw - 1U);
    mac_lcd_blit(cx, cy, cx + cw - 1U, cy + ch - 1U, s_comp_buf);
}

#define PET_BAND_X 28U
#define PET_BAND_Y 354U
#define PET_BAND_W 288U
#define PET_BAND_H 64U

static uint8_t g_pet_tick;

static uint16_t pet_offline_pixel(uint16_t pixel)
{
    unsigned r = pixel >> 11;
    unsigned g = (pixel >> 5) & 63U;
    unsigned b = pixel & 31U;
    unsigned gray;

    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    gray = (77U * r + 150U * g + 29U * b) >> 8;
    gray = (gray * 72U + 255U * 184U) >> 8;
    return (uint16_t)(((gray >> 3) << 11) | ((gray >> 2) << 5) | (gray >> 3));
}

static void pet_draw_badge(int16_t x, uint8_t state)
{
    int16_t d;
    patch_fill(s_comp_buf, PET_BAND_W, PET_BAND_H, x, 3, x + 8, 11,
               state == 5U ? MAC_YELLOW : MAC_RED);
    if (state == 5U)
    {
        patch_rect(s_comp_buf, PET_BAND_W, PET_BAND_H, x, 3, x + 8, 11, MAC_BLACK);
        patch_fill(s_comp_buf, PET_BAND_W, PET_BAND_H, x + 4, 5, x + 4, 7, MAC_BLACK);
        s_comp_buf[9U * PET_BAND_W + x + 4] = MAC_BLACK;
    }
    else
    {
        for (d = 0; d < 5; d++)
        {
            uint16_t *line = &s_comp_buf[(5 + d) * PET_BAND_W + x];
            line[2 + d] = MAC_WHITE;
            line[6 - d] = MAC_WHITE;
        }
    }
}

static void pets_draw_stage(uint8_t force)
{
    static const uint16_t * const sheets[3] = {
        g_pet_clawd_rgb565, g_pet_cloudling_rgb565, g_pet_byteghost_rgb565
    };
    static const int16_t rel_x[3] = { 16, 110, 204 };
    static uint8_t last_states[3], last_cols[3];
    uint8_t cols[3], i;

    for (i = 0U; i < 3U; i++)
    {
        uint8_t st = g_state.pet_states[i];
        uint8_t tick = (st <= 1U) ? (uint8_t)(g_pet_tick / 2U) : g_pet_tick;
        cols[i] = (st == 7U) ? 0U : (uint8_t)(tick % PET_SHEET_COLS);
        if (st != last_states[i] || cols[i] != last_cols[i]) force = 1U;
    }
    if (!force) return;

    memset(s_comp_buf, 0xFF, PET_BAND_W * PET_BAND_H * sizeof(uint16_t)); /* MAC_WHITE */
    for (i = 0U; i < 3U; i++)
    {
        uint8_t st = g_state.pet_states[i];
        uint8_t row = (st == 7U) ? 0U : st;
        int16_t x = rel_x[i];
        const uint16_t *frame = sheets[i] + row * PET_FRAME_SZ * PET_SHEET_W + cols[i] * PET_FRAME_SZ;
        unsigned py, px;
        if (st != 7U)
        {
            patch_fill(s_comp_buf, PET_BAND_W, PET_BAND_H, x + 14, 61, x + 50, 61, MAC_TRACK);
            patch_fill(s_comp_buf, PET_BAND_W, PET_BAND_H, x + 19, 62, x + 45, 62, MAC_TRACK);
        }
        for (py = 0U; py < PET_FRAME_SZ; py++)
        {
            const uint16_t *src = frame + py * PET_SHEET_W;
            uint16_t *dst = &s_comp_buf[py * PET_BAND_W + x];
            for (px = 0U; px < PET_FRAME_SZ; px++)
            {
                uint16_t pixel = src[px];
                if (pixel != PET_TRANSP_KEY)
                    dst[px] = (st == 7U) ? pet_offline_pixel(pixel) : pixel;
            }
        }
        if (st == 5U || st == 6U) pet_draw_badge(x + 52, st);
        last_states[i] = st;
        last_cols[i] = cols[i];
    }
    mac_blit_buf_with_sprite(PET_BAND_X, PET_BAND_Y, PET_BAND_W, PET_BAND_H);
}

static void p2_animate_hw_instruments(uint8_t reset_traces)
{
    static const uint8_t env8[8] = { 10, 6, 4, 8, 10, 7, 3, 7 };
    static const int8_t ecg_fast[12] = { -1, -3, -1, 0, 3, -19, -9, 6, 0, -2, -4, -1 };
    static const int8_t ecg_slow[12] = { -1, -2, -4, -6, -9, -6, -3, 2, 3, 1, 0, 0 };
    uint8_t i, off, warn, period;
    uint16_t ecg_col, bead_col;

    if (reset_traces)
    {
        uint8_t rx_b = p2_net_height26(g_state.rx_kbps, 0);
        uint8_t tx_b = p2_net_height26(g_state.tx_kbps, 3);
        for (i = 0; i < 40U; i++)
        {
            s_rx_hist40[i] = (uint8_t)((rx_b * env8[i & 7U] + 5U) / 10U);
            s_tx_hist40[i] = (uint8_t)((tx_b * env8[(i + 3U) & 7U] + 5U) / 10U);
        }
        memset(s_ecg_y, 0, sizeof(s_ecg_y));
        s_p2_sweep_x = 0;
        s_p2_ecg_ph = 0;
    }

    s_p2_tick++;
    {
        uint8_t rxb = p2_net_height26(g_state.rx_kbps, s_p2_tick);
        uint8_t txb = p2_net_height26(g_state.tx_kbps, s_p2_tick + 3U);
        uint8_t rv = (rxb == 0U) ? 0U : (uint8_t)((rxb * env8[s_p2_tick & 7U] + 5U) / 10U);
        uint8_t tv = (txb == 0U) ? 0U : (uint8_t)((txb * env8[(s_p2_tick + 3U) & 7U] + 5U) / 10U);
        if (g_state.rx_kbps > 0 && rv < 2U) rv = 2U;
        if (g_state.tx_kbps > 0 && tv < 2U) tv = 2U;
        if (g_mac.zone == 1 && g_page == 2 && !g_mac.jumping && g_mac.p2_sub == 1 && (s_p2_tick & 7U) == 0U)
            rv = (rv + 6U > 25U) ? 25U : (uint8_t)(rv + 6U);
        memmove(s_rx_hist40, s_rx_hist40 + 1, 39U);
        memmove(s_tx_hist40, s_tx_hist40 + 1, 39U);
        s_rx_hist40[39] = rv;
        s_tx_hist40[39] = tv;
    }

    /* Render Full Oscilloscope Strip in 1 atomic blit (354..553, 376..436 -> 200x61 = 12200 px) */
    {
        uint8_t col_idx;
        patch_fill(s_comp_buf, 200, 61, 0, 0, 199, 60, MAC_WHITE);
        patch_fill(s_comp_buf, 200, 61, 0, 0, 199, 0, MAC_GRID);
        patch_fill(s_comp_buf, 200, 61, 0, 60, 199, 60, MAC_GRID);
        patch_fill(s_comp_buf, 200, 61, 0, 30, 199, 30, MAC_GRID);
        patch_fill(s_comp_buf, 200, 61, 0, 28, 0, 32, MAC_BLACK);
        patch_fill(s_comp_buf, 200, 61, 199, 28, 199, 32, MAC_BLACK);
        for (i = 0; i < 40U; i += 25U)
            patch_fill(s_comp_buf, 200, 61, (int16_t)i, 29, (int16_t)i, 31, MAC_GRID);
        for (col_idx = 0; col_idx < 40U; col_idx++)
        {
            int16_t lx = 1 + (int16_t)col_idx * 5;
            uint8_t rh = s_rx_hist40[col_idx];
            uint8_t th = s_tx_hist40[col_idx];
            if (rh > 25U) rh = 25U;
            if (th > 25U) th = 25U;
            if (rh > 0U)
                patch_fill(s_comp_buf, 200, 61, lx, 29 - (int16_t)rh, lx + 2, 28, MAC_BLACK);
            if (th > 0U)
            {
                uint8_t y;
                for (y = 0; y < th; y++)
                    if ((y % 3U) < 2U)
                        patch_fill(s_comp_buf, 200, 61, lx, 32 + (int16_t)y, lx + 2, 32 + (int16_t)y, MAC_MUTED);
            }
        }
        mac_blit_buf_with_sprite(354, 376, 200, 61);
    }

    /* Update Sentinel ECG Buffer */
    off = (g_state.proxy_ms < 0) ? 1U : 0U;
    warn = (!off && g_state.proxy_ms >= 200) ? 1U : 0U;
    period = off ? 255U : ((g_state.proxy_ms < 80) ? 12U : ((g_state.proxy_ms < 200) ? 18U : 28U));
    ecg_col = off ? MAC_RED : (warn ? MAC_SUN_GOLD : MAC_BLACK);
    bead_col = off ? MAC_RED : (warn ? MAC_SUN_GOLD : MAC_SAND_ACC);

    for (i = 0; i < 3U; i++)
    {
        uint8_t x = (uint8_t)((s_p2_sweep_x + i) % 196U);
        if (off)
        {
            s_ecg_y[x] = ((x % 14U) >= 8U) ? 127 : 0;
        }
        else
        {
            if (s_p2_ecg_ph < 12U)
            {
                int8_t v = warn ? ecg_slow[s_p2_ecg_ph] : ecg_fast[s_p2_ecg_ph];
                if (!warn && g_state.proxy_ms >= 80) v = (int8_t)((int)v * 4 / 5);
                s_ecg_y[x] = v;
            }
            else
            {
                s_ecg_y[x] = 0;
            }
            if (i == 2U) s_p2_ecg_ph = (uint8_t)((s_p2_ecg_ph + 1U) % period);
        }
    }
    s_p2_sweep_x = (uint8_t)((s_p2_sweep_x + 3U) % 196U);

    /* Render Full Sentinel ECG in 1 atomic blit (572..771, 376..416 -> 200x41 = 8200 px) */
    {
        int16_t lx, gx, prev_y = 25;
        patch_fill(s_comp_buf, 200, 41, 0, 0, 199, 40, MAC_WHITE);
        patch_fill(s_comp_buf, 200, 41, 0, 0, 199, 0, MAC_GRID);
        patch_fill(s_comp_buf, 200, 41, 0, 40, 199, 40, MAC_GRID);
        patch_fill(s_comp_buf, 200, 41, 0, 25, 199, 25, MAC_GRID);
        for (gx = 25; gx < 200; gx += 25)
            patch_fill(s_comp_buf, 200, 41, gx, 24, gx, 26, MAC_GRID);
        for (lx = 0; lx < 200; lx++)
        {
            int16_t tx = lx - 2;
            uint16_t gap, age;
            int16_t cy, y0, y1;
            if (tx < 0 || tx >= 196) continue;
            gap = (uint16_t)((tx - (int16_t)s_p2_sweep_x + 196) % 196);
            if (gap >= 1U && gap <= 14U) { prev_y = 25; continue; }
            if (s_ecg_y[tx] == 127) { prev_y = 25; continue; }
            cy = 25 + (int16_t)s_ecg_y[tx];
            if (cy < 2) cy = 2;
            if (cy > 38) cy = 38;
            age = (uint16_t)(((int16_t)s_p2_sweep_x - tx + 196) % 196);
            y0 = (prev_y < cy) ? prev_y : cy;
            y1 = (prev_y > cy) ? prev_y : cy;
            patch_fill(s_comp_buf, 200, 41, lx, y0, lx, (age <= 18U && y1 < 39) ? (y1 + 1) : y1, ecg_col);
            prev_y = cy;
        }
        {
            int16_t hx = 2 + (int16_t)s_p2_sweep_x;
            if (hx >= 1 && hx <= 198 && (!off || (s_p2_tick & 1U)))
            {
                int16_t hy = 25 + (s_ecg_y[s_p2_sweep_x] == 127 ? 0 : (int16_t)s_ecg_y[s_p2_sweep_x]);
                if (hy < 2) hy = 2;
                if (hy > 38) hy = 38;
                patch_fill(s_comp_buf, 200, 41, hx - 1, hy - 1, hx + 1, hy + 1, bead_col);
                patch_fill(s_comp_buf, 200, 41, hx, hy, hx, hy, MAC_BLACK);
            }
        }
        if (off)
        {
            int16_t d;
            for (d = -3; d <= 3; d++)
            {
                patch_fill(s_comp_buf, 200, 41, (int16_t)(100 + d), (int16_t)(25 + d), (int16_t)(100 + d), (int16_t)(25 + d), MAC_RED);
                patch_fill(s_comp_buf, 200, 41, (int16_t)(100 + d), (int16_t)(25 - d), (int16_t)(100 + d), (int16_t)(25 - d), MAC_RED);
            }
        }
        mac_blit_buf_with_sprite(572, 376, 200, 41);
    }
}

static void mac_draw_p3_step_col(uint8_t idx, uint8_t depressed)
{
    int i, tmax_v = g_state.hourly12[0], tmin_v = g_state.hourly12[0], t;
    int cur_h = atoi(g_state.time_str);
    int cur_idx = cur_h / 2;
    uint16_t bx = 362 + (uint16_t)idx * 34;
    const int16_t pw = 25, ph = 146; /* bx..bx+24, y=78..223 -> 3650 px <= 4096 in s_comp_buf */
    uint16_t bh, top_y, col;
    uint8_t slices, s;
    char buf[12];

    for (i = 1; i < 12; i++)
    {
        if (g_state.hourly12[i] > tmax_v) tmax_v = g_state.hourly12[i];
        if (g_state.hourly12[i] < tmin_v) tmin_v = g_state.hourly12[i];
    }
    if (tmax_v <= tmin_v) tmax_v = tmin_v + 4;
    if (tmin_v > 0) tmin_v = 0;
    t = g_state.hourly12[idx];
    bh = (uint16_t)((t - tmin_v) * 104 / (tmax_v - tmin_v + 1));
    if (bh < 14) bh = 14;
    slices = (uint8_t)(bh / 7U);
    if (slices < 2) slices = 2;

    patch_fill(s_comp_buf, pw, ph, 0, 0, pw - 1, ph - 1, MAC_WHITE);
    col = depressed ? g_apple_rb[g_mac.p3_rb_idx % 6U] : sand_color(t, (int)idx == cur_idx);
    {
        uint16_t dep_px = (depressed == 2U) ? 5U : ((depressed == 1U) ? 2U : 0U);
        uint16_t den = (slices > 1U) ? (uint16_t)(slices - 1U) : 1U;
        for (s = 0; s < slices; s++)
        {
            uint16_t off = (uint16_t)(((uint32_t)dep_px * (uint32_t)s) / (uint32_t)den);
            int16_t sy_rel = (int16_t)(224U - (uint16_t)(s + 1U) * 7U + off) - 78;
            uint16_t sc = ((int)idx == cur_idx && s == slices - 1 && !depressed) ? MAC_BLACK : col;
            patch_fill(s_comp_buf, pw, ph, 1, sy_rel + 1, 22, sy_rel + 4, sc);
            patch_rect(s_comp_buf, pw, ph, 0, sy_rel, 23, sy_rel + 5, MAC_BLACK);
        }
        top_y = 224U - (uint16_t)slices * 7U + dep_px;
    }
    if (!depressed)
    {
        int16_t top_rel = (int16_t)top_y - 78;
        if ((int)idx == cur_idx)
        {
            patch_fill(s_comp_buf, pw, ph, 9, top_rel - 21, 14, top_rel - 20, MAC_BLACK);
            patch_fill(s_comp_buf, pw, ph, 10, top_rel - 19, 13, top_rel - 18, MAC_BLACK);
        }
        sprintf(buf, "%d", t);
        patch_str_12(s_comp_buf, pw, ph, 4, top_rel - 15, buf, MAC_BLACK);
    }
    mac_blit_buf_with_sprite(bx, 78, (uint16_t)pw, (uint16_t)ph);
}

static void mac_restore_rect(int16_t x, int16_t y)
{
    (void)x; (void)y;
    mac_hide_and_restore();
}

static int16_t p1_cap_mac_x(int pct)
{
    int c = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
    int16_t mx = (int16_t)(420 + (291 * c) / 100 - 18);
    if (mx < 398) mx = 398;
    if (mx > 693) mx = 693;
    return mx;
}

static uint8_t mac_mood(void)
{
    int ram_pct = (g_state.ram_pct > 0) ? g_state.ram_pct : 38;
    return (ram_pct > 82) ? 2U : ((ram_pct >= 60) ? 1U : 0U);
}

static int16_t mac_spec_top_y(uint8_t col)
{
    int16_t c = (col > 15U) ? 15 : (int16_t)col;
    int16_t py = 212 - (s_aud_peak_q4[c] >> 4) - 2;
    if (py < 138) py = 138;
    if (py > 210) py = 210;
    return py - 38;
}

static int16_t mac_plat_y(uint8_t plat)
{
    if (plat == 2U) return g_plat_y[2];
    if (plat == 1U) return g_plat_y[1] + g_aud_yoff;
    if (g_audio_on && g_aud_yoff >= 44) return mac_spec_top_y(g_mac.spec_col);
    return g_plat_y[0] + g_aud_yoff;
}

static void mac_begin_portal(int8_t dir, uint8_t portal_mode, int16_t ret_x)
{
    g_mac.portal_st = 1U;
    g_mac.portal_mode = portal_mode;
    g_mac.portal_dir = dir;
    g_mac.portal_ret_x = ret_x;
    g_mac.jumping = 0U;
    g_mac.sliding = 0U;
    g_mac.flip_active = 0U;
    g_mac.jump_stage = JSTAGE_NONE;
    g_mac.pause_ms = 0U;
    g_mac.phase_ms = 0U;
    g_mac.gaze_x = dir;
    g_mac.gaze_y = 0;
}

static void mac_begin_jump_ex(int16_t tx, int16_t ty, uint32_t dur, uint8_t force_flip)
{
    int16_t adx = (tx >= g_mac.x) ? (tx - g_mac.x) : (g_mac.x - tx);
    int16_t ady = (ty >= g_mac.y) ? (ty - g_mac.y) : (g_mac.y - ty);
    uint32_t dist = (uint32_t)((adx > ady) ? adx : ady);
    uint32_t min_dur;
    g_mac.jumping = 1;
    g_mac.sliding = 0;
    g_mac.portal_st = 0U;
    g_mac.phase_ms = 0;
    /* Only flip when flying across a clear trajectory (no random in-place spins) */
    g_mac.flip_active = (force_flip || (!g_mac.curious_jump && adx >= 44 && (mac_rand() & 3U) == 0U)) ? 1U : 0U;
    g_mac.flip_dir = (tx >= g_mac.x) ? 1 : -1;
    min_dur = g_mac.flip_active ? (560U + (dist * 3U) / 4U) : (420U + (dist * 2U) / 3U);
    if (min_dur > 920U) min_dur = 920U;
    g_mac.dur_ms = (dur < min_dur) ? min_dur : dur;
    g_mac.sx = g_mac.x;
    g_mac.sy = g_mac.y;
    g_mac.tx = tx;
    g_mac.ty = ty;
    g_mac.jump_stage = JSTAGE_WINDUP;
    g_mac.stage_ticks = (mac_mood() == 2U) ? 2U : 3U;
    g_mac.gaze_x = (tx > g_mac.x + 6) ? 1 : ((tx < g_mac.x - 6) ? -1 : 0);
    g_mac.gaze_y = 0;
    g_mac.hesitate = 0;
    g_mac.walk_phase = 0;
}

static void mac_begin_jump(int16_t tx, int16_t ty, uint32_t dur)
{
    mac_begin_jump_ex(tx, ty, dur, 0U);
}

static void mac_on_page_switch(uint8_t manual)
{
    mac_glitch_step(2U, 0U, 0, 0);
    s_exit_glitch_ms = 0U;
    g_mac.p1_sec_active = 0;
    g_mac.p1_sec_ms = 0;
    g_mac.hesitate = 0;
    g_mac.curious_jump = manual ? 1U : 0U;
    if (manual)
    {
        g_mac.emote = EMOTE_CURIOUS;
        g_mac.emote_ms = 900U;
    }
}

static void p1_jump_target(uint8_t card, uint8_t row, uint8_t dmin, uint32_t dur)
{
    uint16_t fy = p1_setup_target(card, row, dmin, 6U);
    mac_begin_jump(p1_cap_mac_x(g_mac.p1_true_pct), (int16_t)(fy - 36U), dur);
}

static void mac_send_to_right(void)
{
    g_mac.zone = 1;
    g_mac.left_acts = 0;
    g_mac.portal_st = 0U;
    g_mac.p1_sec_active = 0;
    g_mac.p1_sec_ms = 0;
    g_mac.act_style = (uint8_t)(mac_rand() % 3U);

    if (g_page == 1)
    {
        p1_jump_target((uint8_t)(mac_rand() % 3U),
                       (g_mac.act_style == 1U) ? 0U : (uint8_t)(mac_rand() % 2U),
                       18U, 440U + (mac_rand() % 160U));
    }
    else if (g_page == 2)
    {
        uint32_t roll = mac_rand() % 100U;
        int16_t tx, ty;
        g_mac.surf_dir = ((mac_rand() % 4U) != 0U) ? 1 : -1;
        g_mac.right_ms = 3600U + (mac_rand() % 2200U); /* enough runway for full-card surf & wraparound */
        if (roll < 55U)
        {
            g_mac.p2_sub = 0;
            tx = (g_mac.surf_dir > 0) ? (int16_t)(364 + (mac_rand() % 140U))
                                      : (int16_t)(540 + (mac_rand() % 160U));
            ty = (int16_t)mac_p2_wave_top_y(tx + 18) - 38;
        }
        else if (roll < 75U)
        {
            g_mac.p2_sub = 1;
            tx = (int16_t)(392 + (mac_rand() % 96U));
            ty = 398;
        }
        else
        {
            g_mac.p2_sub = 2;
            tx = (int16_t)(612 + (mac_rand() % 92U));
            ty = 378;
        }
        mac_begin_jump(tx, ty, 440U + (mac_rand() % 180U));
    }
    else
    {
        g_mac.p3_step = (uint8_t)(mac_rand() % 12U);
        g_mac.p3_prev_step = g_mac.p3_step;
        g_mac.p3_sub = 0;
        g_mac.p3_hops = (uint8_t)(2U + (mac_rand() % 6U));
        g_mac.p3_rb_idx = (uint8_t)((g_mac.p3_rb_idx + 1U + (mac_rand() % 5U)) % 6U);
        mac_begin_jump((int16_t)(356 + (uint16_t)g_mac.p3_step * 34U),
                       (int16_t)mac_p3_step_top_y(g_mac.p3_step) - 38,
                       440U + (mac_rand() % 160U));
    }
}

static void mac_send_to_left(void)
{
    uint8_t tp = g_audio_on ? (((mac_rand() % 100U) < 70U) ? 0U : (uint8_t)(1U + mac_rand() % 2U)) : (uint8_t)(mac_rand() % 3U);
    int16_t nx;
    if (g_audio_on && tp == 0U)
    {
        g_mac.spec_col = (uint8_t)(3U + (mac_rand() % 11U));
        nx = (int16_t)(28 + (int16_t)g_mac.spec_col * 18 - 11);
    }
    else
    {
        nx = g_plat_min[tp] + (int16_t)(mac_rand() % (uint32_t)(g_plat_max[tp] - g_plat_min[tp]));
    }
    g_mac.zone = 0;
    g_mac.portal_st = 0U;
    g_mac.left_acts = 0;
    g_mac.p2_sub = 0;
    g_mac.right_ms = 0;
    g_mac.p1_sec_active = 0;
    g_mac.p1_sec_ms = 0;
    g_mac.t_plat = tp;
    mac_begin_jump(nx, mac_plat_y(tp), 460U + (mac_rand() % 160U));
}

static void mac_portal_done(uint8_t pm, uint16_t base_pause)
{
    g_mac.portal_st = 0U;
    g_mac.tx = g_mac.x;
    g_mac.walk_phase = 0U;
    g_mac.phase_ms = 0U;
    if (pm == 2U)
    {
        if ((mac_rand() % 5U) == 0U) g_mac.surf_dir = (int8_t)(-g_mac.surf_dir);
        g_mac.right_ms = 2200U + (mac_rand() % 1400U);
    }
    else if (g_mac.zone == 1U && g_page == 3U)
    {
        g_mac.act_style = 0U;
        g_mac.p3_hops = 2U;
    }
    else if (g_mac.zone == 1U && g_page == 1U)
    {
        int16_t cx = p1_cap_mac_x(g_mac.p1_true_pct);
        g_mac.act_style = 0U;
        g_mac.left_acts |= 0x80U;
        if (g_mac.x < cx - 4 || g_mac.x > cx + 4)
            p1_jump_target((uint8_t)(mac_rand() % 3U), (uint8_t)(mac_rand() % 2U), 18U, 320U);
    }
    else
    {
        g_mac.pause_ms = base_pause + (mac_rand() % 700U);
    }
}

static void mac_step_world(uint32_t dt_ms, uint8_t do_draw)
{
    static const int8_t g_p1_spring_lut[20] = { 96, 84, 66, 46, 26, 6, -12, -24, -28, -22, -10, 4, 14, 17, 13, 5, -3, -6, -4, 0 };
    static int8_t s_p1_last_voff = 0;
    int ram_pct = (g_state.ram_pct > 0) ? g_state.ram_pct : 38;
    uint8_t mode = mac_mood();
    int16_t speed_px = (mode == 2U) ? 3 : ((mode == 1U) ? 2 : 1); /* px per 30ms step */
    uint8_t is_moving = 0;
    uint8_t pose = MAC_POSE_NORM;
    uint8_t p1_dirty = 0;
    uint16_t p1_fy = 0;
    int p1_draw_pct = g_mac.p1_true_pct;
    int8_t p1_voff = 0;

    g_mac.anim_tick++;

    if (g_mac.emote != EMOTE_NONE)
    {
        if (g_mac.emote_ms > dt_ms) g_mac.emote_ms -= (uint16_t)dt_ms;
        else { g_mac.emote = EMOTE_NONE; g_mac.emote_ms = 0; }
    }

    /* Live Telemetry Event Interrupts (Proxy offline / CPU spike / RX burst) */
    if (g_mac.last_proxy >= 0 && g_state.proxy_ms < 0)
    {
        g_mac.emote = EMOTE_STARTLED;
        g_mac.emote_ms = 1400U;
        if (g_mac.zone == 0 && !g_mac.jumping && !g_mac.sliding)
        {
            g_mac.t_plat = 2U;
            mac_begin_jump(160, mac_plat_y(g_mac.t_plat), 320U);
        }
    }
    else if (g_state.cpu_pct >= (int)g_mac.last_cpu + 22 && g_state.cpu_pct >= 65)
    {
        g_mac.emote = EMOTE_STARTLED;
        g_mac.emote_ms = 900U;
        g_mac.gaze_x = -1;
    }
    else if (g_state.rx_kbps >= 1024 && g_mac.last_rx < 512)
    {
        g_mac.emote = EMOTE_HAPPY;
        g_mac.emote_ms = 900U;
    }
    g_mac.last_cpu = (int16_t)g_state.cpu_pct;
    g_mac.last_rx = (int16_t)g_state.rx_kbps;
    g_mac.last_proxy = (int16_t)g_state.proxy_ms;

    if (g_mac.jumping)
    {
        if (g_mac.jump_stage == JSTAGE_WINDUP)
        {
            g_mac.y = g_mac.sy;
            pose = MAC_POSE_SQUISH;
            if (g_mac.stage_ticks > 1U) g_mac.stage_ticks--;
            else
            {
                g_mac.jump_stage = JSTAGE_AIR;
                g_mac.phase_ms = 0;
                g_mac.gaze_y = -1;
            }
        }
        else if (g_mac.jump_stage == JSTAGE_LAND)
        {
            if (g_mac.stage_ticks >= 2U)
            {
                g_mac.y = g_mac.ty + 2;
                pose = MAC_POSE_SQUISH;
                g_mac.stage_ticks--;
            }
            else if (g_mac.stage_ticks == 1U)
            {
                g_mac.y = g_mac.ty - 2;
                g_mac.stage_ticks--;
            }
            else
            {
                g_mac.y = g_mac.ty;
                g_mac.jumping = 0;
                g_mac.jump_stage = JSTAGE_NONE;
                g_mac.phase_ms = 0;
                g_mac.gaze_y = 0;
                if (g_mac.zone == 0)
                {
                    g_mac.plat = g_mac.t_plat;
                    if (g_audio_on && g_mac.plat == 0U)
                    {
                        g_mac.idle_beh = 3U;
                        g_mac.pause_ms = 9500U + (mac_rand() % 2000U);
                        g_mac.gaze_x = 0;
                    }
                    else
                    {
                        g_mac.idle_beh = (mode == 0U && (mac_rand() % 3U) == 0U)
                                       ? (uint8_t)((g_mac.plat == 0 && g_mac.x < 72) ? 2U : 1U) : 0U;
                        g_mac.pause_ms = (mode == 2U) ? (120U + (mac_rand() % 240U))
                                       : ((mode == 1U) ? (380U + (mac_rand() % 650U)) : (900U + (mac_rand() % 2600U)));
                    }
                    if (g_mac.curious_jump)
                    {
                        g_mac.curious_jump = 0;
                        g_mac.emote = EMOTE_CURIOUS;
                        g_mac.emote_ms = 900U;
                    }
                }
            }
        }
        else
        {
            if (g_mac.zone == 0 && g_audio_on && g_mac.t_plat == 0U)
                g_mac.ty = mac_spec_top_y(g_mac.spec_col);
            g_mac.phase_ms += dt_ms;
            if (g_mac.phase_ms >= g_mac.dur_ms)
            {
                g_mac.x = g_mac.tx;
                g_mac.y = g_mac.ty;
                g_mac.flip_active = 0U;
                g_mac.phase_ms = 0;
                g_mac.gaze_y = 0;
                if (g_mac.zone == 1 && g_page == 3 && g_mac.p3_sub == 0)
                {
                    /* P3 uses accordion spring squish instead of JSTAGE_LAND (zero-flicker composite!) */
                    g_mac.jumping = 0;
                    g_mac.jump_stage = JSTAGE_NONE;
                    g_mac.y = g_mac.ty + 4;
                    g_mac.act_style = 0;
                    g_mac.p3_rb_idx = (uint8_t)((g_mac.p3_rb_idx + 1U + (mac_rand() % 5U)) % 6U);
                    mac_draw_p3_step_col(g_mac.p3_step, 2);
                }
                else if (g_mac.zone == 1 && g_page == 1)
                {
                    /* P1 instant fader-bar impact squish (same accordion spring feel as P3!) */
                    g_mac.jumping = 0;
                    g_mac.jump_stage = JSTAGE_NONE;
                    g_mac.phase_ms = 0;
                    g_mac.p1_slide_pct = g_mac.p1_true_pct;
                    p1_fy = g_p1_cy[g_mac.p1_card] + (g_mac.p1_row == 0 ? 61U : 93U);
                    g_mac.x = p1_cap_mac_x(g_mac.p1_true_pct);
                    g_mac.y = (int16_t)p1_fy - 36 + 3;
                    p1_voff = 3;
                    p1_dirty = 1;
                    p1_draw_pct = g_mac.p1_true_pct;
                    s_p1_last_voff = 3;
                    pose = MAC_POSE_SQUISH;
                    g_mac.emote = EMOTE_WINCE;
                    g_mac.emote_ms = 120U;
                }
                else
                {
                    if (g_mac.zone == 1 && g_page == 2 && g_mac.p2_sub == 2) s_p2_ecg_ph = 0;
                    if (g_mac.zone == 1 && g_page == 3 && g_mac.p3_sub == 1)
                    {
                        g_mac.emote = EMOTE_CURIOUS;
                        g_mac.emote_ms = 650U;
                    }
                    g_mac.jump_stage = JSTAGE_LAND;
                    g_mac.stage_ticks = 3U;
                    g_mac.y = g_mac.ty + 2;
                    pose = MAC_POSE_SQUISH;
                    if (g_mac.emote != EMOTE_STARTLED)
                    {
                        g_mac.emote = EMOTE_WINCE;
                        g_mac.emote_ms = 240U;
                    }
                }
            }
            else
            {
                uint32_t u = (g_mac.phase_ms * 1000U) / g_mac.dur_ms;
                int32_t peak_h = g_mac.flip_active ? 54 : 42;
                int32_t arc = -(int32_t)(peak_h * 4 * (int32_t)u * (int32_t)(1000U - u) / 1000000);
                g_mac.x = (int16_t)(g_mac.sx + ((int32_t)(g_mac.tx - g_mac.sx) * (int32_t)u) / 1000);
                g_mac.y = (int16_t)(g_mac.sy + ((int32_t)(g_mac.ty - g_mac.sy) * (int32_t)u) / 1000 + arc);
                g_mac.gaze_y = (u < 500U) ? -1 : 1;
                if (g_mac.flip_active || (u >= 250U && u <= 680U && g_mac.emote == EMOTE_NONE))
                {
                    g_mac.emote = EMOTE_HAPPY;
                    g_mac.emote_ms = 220U;
                }
            }
            is_moving = 1;
        }
    }
    else if (g_mac.sliding)
    {
        g_mac.phase_ms += dt_ms;
        g_mac.jump_stage = JSTAGE_NONE;
        g_mac.gaze_x = 1;
        g_mac.gaze_y = 1;
        if (g_mac.phase_ms >= g_mac.dur_ms)
        {
            g_mac.sliding = 0;
            g_mac.plat = g_mac.t_plat;
            g_mac.x = g_mac.tx;
            g_mac.y = mac_plat_y(g_mac.plat);
            g_mac.idle_beh = 1;
            g_mac.pause_ms = 2600U + (mac_rand() % 2800U);
            g_mac.gaze_y = 0;
            g_mac.emote = EMOTE_HAPPY;
            g_mac.emote_ms = 600U;
        }
        else
        {
            uint32_t u = (g_mac.phase_ms * 100U) / g_mac.dur_ms;
            g_mac.x = (int16_t)(g_mac.sx + ((int32_t)(g_mac.tx - g_mac.sx) * (int32_t)u) / 100);
            g_mac.y = (int16_t)(g_mac.sy + ((int32_t)(mac_plat_y(g_mac.t_plat) - g_mac.sy) * (int32_t)u) / 100);
        }
        is_moving = 1;
    }
    else if (g_mac.portal_st != 0U)
    {
        int16_t cx0, cx1;
        int16_t exit_hide, exit_peek, opp_hide, opp_peek;
        uint8_t pm = g_mac.portal_mode & 0x7FU;
        uint8_t startled = (g_mac.portal_mode & 0x80U) ? 1U : 0U;
        int16_t spd = (pm == 2U) ? 5 : ((g_mac.portal_st == 2U && startled) ? 6 : 3);
        mac_clip_bounds(&cx0, &cx1);
        exit_hide = (g_mac.portal_dir < 0) ? (cx0 - 44) : (cx1 + 8);
        exit_peek = (g_mac.portal_dir < 0) ? (cx0 - 18) : (cx1 - 17);
        opp_hide  = (g_mac.portal_dir < 0) ? (cx1 + 8)  : (cx0 - 44);
        opp_peek  = (g_mac.portal_dir < 0) ? (cx1 - 17) : (cx0 - 18);
        if (s_exit_glitch_ms > 0U && g_mac.portal_st != 8U)
            s_exit_glitch_ms = (s_exit_glitch_ms > dt_ms) ? (uint16_t)(s_exit_glitch_ms - dt_ms) : 0U;

        if (pm == 2U && g_mac.portal_st != 3U && g_mac.portal_st < 6U)
        {
            int16_t sy = mac_p2_wave_feet_y(g_mac.x);
            int16_t dy = sy - g_mac.y;
            if (dy > 2) g_mac.y += 2;
            else if (dy < -2) g_mac.y -= 2;
            else g_mac.y = sy;
            pose = MAC_POSE_SURF;
        }

        if (g_mac.portal_st == 1U)
        {
            int16_t tgt = (pm == 1U) ? exit_peek : exit_hide;
            g_mac.gaze_x = g_mac.portal_dir;
            is_moving = 1U;
            g_mac.walk_phase = (g_mac.walk_phase & 3U) + 1U;
            if (mac_step_to(&g_mac.x, tgt, spd))
            {
                g_mac.phase_ms = 0U;
                g_mac.walk_phase = 0U;
                if (pm == 1U)
                {
                    g_mac.portal_st = 2U;
                    g_mac.dur_ms = 550U + (mac_rand() % 450U);
                    if ((mac_rand() & 3U) == 0U) g_mac.portal_mode |= 0x80U;
                    g_mac.gaze_x = (int8_t)(-g_mac.portal_dir);
                    g_mac.emote = EMOTE_CURIOUS;
                    g_mac.emote_ms = (uint16_t)g_mac.dur_ms;
                    is_moving = 0U;
                }
                else
                {
                    uint8_t seam = ((g_mac.zone == 0U && g_mac.portal_dir > 0) ||
                                    (g_mac.zone == 1U && g_mac.portal_dir < 0)) ? 1U : 0U;
                    uint8_t do_glitch = (pm == 3U) || (seam && ((pm != 2U && (mac_rand() & 3U) != 0U) || (mac_rand() % 3U) == 0U)) ||
                                        ((mac_rand() & 3U) == 0U);
                    g_mac.portal_st = 3U;
                    if (do_glitch)
                    {
                        g_mac.portal_mode = (uint8_t)((g_mac.portal_mode & 0x80U) | 3U);
                        g_mac.dur_ms = 240U + (mac_rand() % 110U);
                        mac_glitch_step(0U, 0U, g_mac.portal_dir, g_mac.y);
                    }
                    else
                    {
                        g_mac.dur_ms = (pm == 2U) ? 240U : 320U;
                    }
                }
            }
        }
        else if (g_mac.portal_st == 2U)
        {
            g_mac.phase_ms += dt_ms;
            if (!startled && g_mac.phase_ms < g_mac.dur_ms / 2U &&
                (g_state.cpu_pct >= (int)g_mac.last_cpu + 18 || g_state.proxy_ms < 0))
            {
                g_mac.portal_mode |= 0x80U;
                startled = 1U;
            }
            if (startled && g_mac.phase_ms >= g_mac.dur_ms / 2U && g_mac.emote != EMOTE_STARTLED)
            {
                g_mac.emote = EMOTE_STARTLED;
                g_mac.emote_ms = 220U;
                if (g_mac.dur_ms > g_mac.phase_ms + 180U) g_mac.dur_ms = g_mac.phase_ms + 180U;
            }
            if (g_mac.phase_ms < g_mac.dur_ms)
            {
                g_mac.gaze_x = (int8_t)(-g_mac.portal_dir);
            }
            else
            {
                if (!startled) { g_mac.emote = EMOTE_NONE; g_mac.emote_ms = 0U; }
                g_mac.gaze_x = g_mac.portal_dir;
                is_moving = 1U;
                g_mac.walk_phase = (g_mac.walk_phase & 3U) + 1U;
                if (mac_step_to(&g_mac.x, exit_hide, spd))
                {
                    uint8_t seam = ((g_mac.zone == 0U && g_mac.portal_dir > 0) ||
                                    (g_mac.zone == 1U && g_mac.portal_dir < 0)) ? 1U : 0U;
                    g_mac.portal_st = 3U;
                    g_mac.phase_ms = 0U;
                    g_mac.walk_phase = 0U;
                    if ((seam && (mac_rand() % 3U) != 0U) || ((mac_rand() & 3U) == 0U))
                    {
                        g_mac.portal_mode = (uint8_t)((g_mac.portal_mode & 0x80U) | 3U);
                        g_mac.dur_ms = 240U + (mac_rand() % 110U);
                        mac_glitch_step(0U, 0U, g_mac.portal_dir, g_mac.y);
                    }
                    else
                    {
                        g_mac.dur_ms = startled ? (360U + (mac_rand() % 280U)) : (600U + (mac_rand() % 700U));
                    }
                }
            }
        }
        else if (g_mac.portal_st == 3U)
        {
            g_mac.phase_ms += dt_ms;
            if (pm == 3U) mac_glitch_step(1U, 0U, 0, 0);
            if (g_mac.phase_ms >= g_mac.dur_ms)
            {
                uint8_t open_exit = (pm == 3U) ? 1U : 0U;
                if (pm == 3U)
                {
                    uint32_t outc = mac_rand() % 3U;
                    mac_glitch_step(2U, 0U, 0, 0);
                    if (outc == 2U)
                    {
                        /* Outcome C: Misrouted Sky-Drop onto Right Card (open top-border glitch first!) */
                        g_mac.zone = 1U;
                        g_mac.portal_mode = 4U;
                        g_mac.portal_dir = 1;
                        g_mac.phase_ms = 0U;
                        g_mac.dur_ms = 220U;
                        g_mac.y = -12;
                        g_mac.emote = EMOTE_STARTLED;
                        g_mac.emote_ms = 850U;
                        if (g_page == 1)
                        {
                            uint16_t fy = p1_setup_target((uint8_t)(mac_rand() % 3U), (uint8_t)(mac_rand() % 2U), 18U, 11U);
                            g_mac.x = p1_cap_mac_x(g_mac.p1_true_pct);
                            g_mac.ty = (int16_t)(fy - 36U);
                        }
                        else if (g_page == 2)
                        {
                            g_mac.p2_sub = 0U;
                            g_mac.x = (int16_t)(410 + (mac_rand() % 240U));
                            g_mac.ty = (int16_t)mac_p2_wave_top_y(g_mac.x + 18) - 38;
                        }
                        else
                        {
                            g_mac.p3_sub = 0U;
                            g_mac.p3_step = (uint8_t)(3U + (mac_rand() % 6U));
                            g_mac.x = (int16_t)(356 + (uint16_t)g_mac.p3_step * 34U);
                            g_mac.ty = (int16_t)mac_p3_step_top_y(g_mac.p3_step) - 38;
                        }
                        g_mac.tx = g_mac.x;
                        g_mac.portal_st = 8U;
                        mac_glitch_step(0U, 1U, 0, g_mac.x);
                        goto draw_step;
                    }
                    else if (outc == 0U)
                    {
                        /* Outcome A: Cross-Seam Emergence (Left <-> Right) */
                        g_mac.zone ^= 1U;
                        g_mac.portal_mode = 1U;
                        if (g_mac.zone == 1U)
                        {
                            g_mac.portal_dir = 1;
                            g_mac.portal_ret_x = (int16_t)(364 + (mac_rand() % 44U));
                        }
                        else
                        {
                            g_mac.portal_dir = -1;
                            g_mac.portal_ret_x = (int16_t)(220 + (mac_rand() % 44U));
                        }
                    }
                    else
                    {
                        /* Outcome B: Random Card-Edge Emergence */
                        g_mac.zone = (uint8_t)(mac_rand() & 1U);
                        g_mac.portal_dir = (mac_rand() & 1U) ? 1 : -1;
                        g_mac.portal_mode = 1U;
                        g_mac.portal_ret_x = (g_mac.zone == 0U)
                            ? ((g_mac.portal_dir < 0) ? (int16_t)(220 + (mac_rand() % 44U)) : (int16_t)(48 + (mac_rand() % 44U)))
                            : ((g_mac.portal_dir < 0) ? (int16_t)(700 - (mac_rand() % 44U)) : (int16_t)(364 + (mac_rand() % 44U)));
                    }
                    /* Sync valid platform Y for target zone/page */
                    if (g_mac.zone == 0U)
                    {
                        g_mac.plat = (uint8_t)(1U + (mac_rand() % 2U));
                        if (!g_audio_on && (mac_rand() & 1U)) g_mac.plat = 0U;
                        g_mac.t_plat = g_mac.plat;
                        g_mac.y = mac_plat_y(g_mac.plat);
                    }
                    else if (g_page == 1)
                    {
                        uint16_t fy = p1_setup_target((uint8_t)(mac_rand() % 3U), (uint8_t)(mac_rand() % 2U), 18U, 6U);
                        g_mac.portal_ret_x = p1_cap_mac_x(g_mac.p1_true_pct);
                        g_mac.y = (int16_t)(fy - 36U);
                    }
                    else if (g_page == 2)
                    {
                        g_mac.p2_sub = 0U; g_mac.portal_mode = 2U;
                        g_mac.surf_dir = (g_mac.portal_dir > 0) ? 1 : -1;
                        g_mac.y = (int16_t)mac_p2_wave_top_y(g_mac.portal_ret_x + 18) - 38;
                    }
                    else
                    {
                        g_mac.p3_sub = 0U;
                        g_mac.p3_step = (g_mac.portal_dir < 0) ? 11U : 0U;
                        g_mac.portal_ret_x = (int16_t)(356 + (uint16_t)g_mac.p3_step * 34U);
                        g_mac.y = (int16_t)mac_p3_step_top_y(g_mac.p3_step) - 38;
                    }
                    mac_clip_bounds(&cx0, &cx1);
                    opp_hide = (g_mac.portal_dir < 0) ? (cx1 + 8) : (cx0 - 44);
                    opp_peek = (g_mac.portal_dir < 0) ? (cx1 - 17) : (cx0 - 18);
                    pm = g_mac.portal_mode & 0x7FU;
                }

                g_mac.x = opp_hide;
                if (g_mac.zone == 1U && g_page == 3U && pm != 1U)
                {
                    g_mac.p3_step = (g_mac.portal_dir < 0) ? 11U : 0U;
                    g_mac.p3_prev_step = g_mac.p3_step;
                    g_mac.y = (int16_t)mac_p3_step_top_y(g_mac.p3_step) - 38;
                    g_mac.ty = g_mac.y;
                }
                else if (pm == 2U)
                {
                    g_mac.y = mac_p2_wave_feet_y(opp_peek);
                }
                if (pm == 1U)
                {
                    g_mac.emote = startled ? EMOTE_WINK : EMOTE_HAPPY;
                    g_mac.emote_ms = 900U;
                }
                if (open_exit)
                {
                    g_mac.portal_st = 8U;
                    g_mac.dur_ms = 210U;
                    mac_glitch_step(0U, 0U, (int8_t)(-g_mac.portal_dir), g_mac.y);
                }
                else
                {
                    g_mac.portal_st = 4U;
                }
                g_mac.phase_ms = 0U;
            }
        }
        else if (g_mac.portal_st == 8U)
        {
            g_mac.phase_ms += dt_ms;
            mac_glitch_step(1U, 0U, 0, 0);
            if (g_mac.phase_ms >= g_mac.dur_ms)
            {
                mac_glitch_step(2U, 0U, 0, 0);
                s_exit_glitch_ms = 240U;
                g_mac.phase_ms = 0U;
                if (pm == 4U)
                {
                    g_mac.portal_mode = 0U;
                    g_mac.portal_st = 6U;
                    g_mac.y = 14;
                }
                else
                {
                    g_mac.portal_st = 4U;
                }
            }
        }
        else if (g_mac.portal_st == 4U)
        {
            int16_t tgt = (pm == 1U) ? opp_peek : g_mac.portal_ret_x;
            g_mac.gaze_x = g_mac.portal_dir;
            is_moving = 1U;
            g_mac.walk_phase = (g_mac.walk_phase & 3U) + 1U;
            if (mac_step_to(&g_mac.x, tgt, spd))
            {
                g_mac.walk_phase = 0U;
                g_mac.phase_ms = 0U;
                if (pm == 1U)
                {
                    g_mac.portal_st = 5U;
                    g_mac.dur_ms = 500U + (mac_rand() % 400U);
                    g_mac.emote = (startled || (mac_rand() & 1U)) ? EMOTE_WINK : EMOTE_HAPPY;
                    g_mac.emote_ms = 700U;
                    is_moving = 0U;
                }
                else
                {
                    is_moving = 0U;
                    mac_portal_done(pm, 500U);
                }
            }
        }
        else if (g_mac.portal_st == 5U)
        {
            g_mac.phase_ms += dt_ms;
            if (g_mac.phase_ms >= g_mac.dur_ms)
            {
                g_mac.gaze_x = g_mac.portal_dir;
                is_moving = 1U;
                g_mac.walk_phase = (g_mac.walk_phase & 3U) + 1U;
                if (mac_step_to(&g_mac.x, g_mac.portal_ret_x, spd))
                {
                    is_moving = 0U;
                    mac_portal_done(pm, 550U);
                }
            }
        }
        else if (g_mac.portal_st == 6U)
        {
            /* Misrouted Sky-Drop fall from top edge y=49 */
            int16_t vy = 3 + (int16_t)(g_mac.phase_ms / 45U);
            if (vy > 11) vy = 11;
            g_mac.phase_ms += dt_ms;
            g_mac.y += vy;
            g_mac.gaze_y = 1;
            is_moving = 1U;
            if (g_mac.y >= g_mac.ty)
            {
                g_mac.y = g_mac.ty;
                g_mac.gaze_y = 0;
                g_mac.phase_ms = 0U;
                if (g_page == 1)
                {
                    g_mac.portal_st = 0U;
                    g_mac.act_style = 3U; /* P1 smash askew -> two-foot push upright! */
                    p1_setup_target(g_mac.p1_card, g_mac.p1_row, 18U, 11U);
                    g_mac.y = g_mac.ty + 3;
                    pose = MAC_POSE_SQUISH;
                    g_mac.emote = EMOTE_WINCE;
                    g_mac.emote_ms = 260U;
                }
                else if (g_page == 2)
                {
                    g_mac.portal_st = 0U;
                    g_mac.p2_sub = 0U;
                    g_mac.surf_dir = (mac_rand() & 1U) ? 1 : -1;
                    g_mac.right_ms = 2600U + (mac_rand() % 1400U);
                    g_mac.jumping = 1U;
                    g_mac.jump_stage = JSTAGE_LAND;
                    g_mac.stage_ticks = 2U;
                    g_mac.y = g_mac.ty + 2;
                    g_mac.emote = EMOTE_HAPPY;
                    g_mac.emote_ms = 400U;
                }
                else
                {
                    g_mac.portal_st = 7U;
                    g_mac.y = g_mac.ty + 4;
                    pose = MAC_POSE_SQUISH;
                    g_mac.emote = EMOTE_WINCE;
                    g_mac.emote_ms = 400U;
                    mac_draw_p3_step_col(g_mac.p3_step, 2U);
                }
            }
        }
        else /* portal_st == 7U: P3 Sky-Drop wobble -> tumble off temp step */
        {
            g_mac.phase_ms += dt_ms;
            pose = MAC_POSE_SQUISH;
            if (g_mac.phase_ms >= 150U)
            {
                mac_draw_p3_step_col(g_mac.p3_step, 0U);
                g_mac.portal_st = 0U;
                g_mac.p3_sub = 1U;
                g_mac.p3_wtype = 2U;
                g_mac.phase_ms = 2500U;
                g_mac.x += 5;
                mac_begin_jump_ex(432, 368, 420U, 0U);
            }
        }
    }
    else if (g_mac.zone == 1)
    {
        if (g_page == 1)
        {
            uint16_t fy = g_p1_cy[g_mac.p1_card] + (g_mac.p1_row == 0 ? 61U : 93U);
            int prev_sp = g_mac.p1_slide_pct;
            uint32_t prev_ms = g_mac.phase_ms;
            g_mac.phase_ms += dt_ms;
            p1_fy = fy;

            if (g_mac.act_style == 3U)
            {
                /* Sky-Drop P1: Smash slider askew (0..150ms) -> hold squished -> two-foot push back to true! */
                if (g_mac.phase_ms < 150U)
                {
                    uint32_t u = g_mac.phase_ms * 100U / 150U;
                    int sp = g_mac.p1_true_pct + ((g_mac.p1_far_pct - g_mac.p1_true_pct) * (int32_t)u) / 100;
                    p1_voff = (g_mac.phase_ms < 90U) ? 2 : 0;
                    g_mac.p1_slide_pct = sp;
                    g_mac.x = p1_cap_mac_x(sp);
                    g_mac.y = (int16_t)fy - 36 + p1_voff;
                    pose = MAC_POSE_SQUISH;
                    g_mac.emote = EMOTE_WINCE;
                    g_mac.emote_ms = 180U;
                }
                else if (g_mac.phase_ms < 330U)
                {
                    p1_voff = 0;
                    g_mac.p1_slide_pct = g_mac.p1_far_pct;
                    g_mac.gaze_x = (g_mac.p1_true_pct > g_mac.p1_far_pct) ? 1 : -1;
                    g_mac.x = p1_cap_mac_x(g_mac.p1_far_pct);
                    g_mac.y = (int16_t)fy - 36;
                    pose = (g_mac.phase_ms < 240U) ? MAC_POSE_SQUISH : MAC_POSE_NORM;
                }
                else if (g_mac.phase_ms < 1050U)
                {
                    uint32_t u = (g_mac.phase_ms - 330U) * 100U / 720U;
                    int sp = g_mac.p1_far_pct + ((g_mac.p1_true_pct - g_mac.p1_far_pct) * (int32_t)u) / 100;
                    p1_voff = (((g_mac.phase_ms / 60U) & 1U) != 0U) ? 1 : 0;
                    g_mac.p1_slide_pct = sp;
                    g_mac.gaze_x = (g_mac.p1_true_pct > g_mac.p1_far_pct) ? 1 : -1;
                    g_mac.x = p1_cap_mac_x(sp);
                    g_mac.y = (int16_t)fy - 36 + p1_voff;
                    is_moving = (sp != prev_sp);
                    g_mac.walk_phase = (g_mac.walk_phase & 3U) + 1U;
                }
                else if (g_mac.phase_ms < 1320U)
                {
                    p1_voff = 0;
                    g_mac.p1_slide_pct = g_mac.p1_true_pct;
                    g_mac.x = p1_cap_mac_x(g_mac.p1_true_pct);
                    g_mac.y = (int16_t)fy - 36;
                    pose = MAC_POSE_NOTE;
                    g_mac.emote = EMOTE_HAPPY;
                    g_mac.emote_ms = 260U;
                }
                else
                {
                    g_mac.p1_slide_pct = g_mac.p1_true_pct;
                    s_p1_last_voff = 0;
                    p1_draw_slider_ui(g_mac.p1_card, g_mac.p1_row, g_mac.p1_true_pct, 0U, -1, 0);
                    mac_send_to_left();
                    goto draw_step;
                }
            }
            else if (g_mac.phase_ms < 180U)
            {
                /* Rebound from +3px impact -> -1px -> 0px while hugging cap */
                p1_voff = (g_mac.phase_ms < 120U) ? -1 : 0;
                g_mac.p1_slide_pct = g_mac.p1_true_pct;
                g_mac.gaze_x = (g_mac.p1_far_pct > g_mac.p1_true_pct) ? 1 : -1;
                g_mac.x = p1_cap_mac_x(g_mac.p1_true_pct);
                g_mac.y = (int16_t)fy - 36 + p1_voff;
                pose = (g_mac.phase_ms >= 120U) ? MAC_POSE_SQUISH : MAC_POSE_NORM;
                if (g_mac.phase_ms < 120U) { g_mac.emote = EMOTE_HAPPY; g_mac.emote_ms = 240U; }
            }
            else if (g_mac.phase_ms < 720U)
            {
                /* 9-frame Smoothstep Elastic Pull -> zero cap separation */
                uint32_t u = (g_mac.phase_ms - 180U) * 100U / 540U;
                uint32_t e = (u * u * (300U - 2U * u)) / 10000U;
                int sp = g_mac.p1_true_pct + ((g_mac.p1_far_pct - g_mac.p1_true_pct) * (int32_t)e) / 100;
                p1_voff = (((g_mac.phase_ms / 60U) & 1U) != 0U) ? 1 : 0;
                g_mac.p1_slide_pct = sp;
                g_mac.x = p1_cap_mac_x(sp);
                g_mac.y = (int16_t)fy - 36 + p1_voff;
                is_moving = (sp != prev_sp);
                if (is_moving) g_mac.walk_phase = (g_mac.walk_phase & 3U) + 1U;
            }
            else if (g_mac.phase_ms < 1920U)
            {
                /* 20-frame Q-Elastic Spring Snapback — Mac rides cap flush with ZERO lag! */
                uint32_t idx = (g_mac.phase_ms - 720U) / 60U;
                int32_t sp;
                if (idx > 19U) idx = 19U;
                if (prev_ms < 720U)
                {
                    g_mac.emote = EMOTE_HAPPY;
                    g_mac.emote_ms = 1100U;
                    if (g_mac.act_style == 1U)
                    {
                        g_mac.p1_sec_active = 1U;
                        g_mac.p1_sec_card = g_mac.p1_card;
                        g_mac.p1_sec_row = g_mac.p1_row;
                        g_mac.p1_sec_true = (int16_t)g_mac.p1_true_pct;
                        g_mac.p1_sec_far = (int16_t)g_mac.p1_far_pct;
                        g_mac.p1_sec_ms = 0U;

                        g_mac.act_style = 0U;
                        s_p1_last_voff = 0;
                        p1_jump_target(g_mac.p1_card, 1U, 18U, 260U);
                        goto draw_step;
                    }
                }
                sp = g_mac.p1_true_pct + ((g_mac.p1_far_pct - g_mac.p1_true_pct) * (int32_t)g_p1_spring_lut[idx]) / 100;
                if (sp < 0) sp = 0;
                if (sp > 100) sp = 100;
                p1_voff = (idx == 0U || idx == 5U) ? 2 : ((idx == 1U || idx == 6U) ? -1 : 0);
                g_mac.p1_slide_pct = (int)sp;
                g_mac.x = p1_cap_mac_x(g_mac.p1_slide_pct);
                g_mac.y = (int16_t)fy - 36 + p1_voff;
                pose = (g_mac.phase_ms >= 1680U) ? MAC_POSE_NOTE : MAC_POSE_NORM;
            }
            else
            {
                g_mac.p1_slide_pct = g_mac.p1_true_pct;
                s_p1_last_voff = 0;
                if (g_mac.act_style == 2U)
                {
                    p1_draw_slider_ui(g_mac.p1_card, g_mac.p1_row, g_mac.p1_true_pct, 0U, -1, 0);
                    g_mac.act_style = 0U;
                    p1_jump_target((uint8_t)((g_mac.p1_card + 1U + (mac_rand() % 2U)) % 3U),
                                   (uint8_t)(mac_rand() % 2U), 16U, 300U);
                    goto draw_step;
                }
                p1_draw_slider_ui(g_mac.p1_card, g_mac.p1_row, g_mac.p1_true_pct, 0U, -1, 0);
                if ((g_mac.left_acts & 0x80U) == 0U && (mac_rand() & 3U) == 0U)
                {
                    g_mac.left_acts |= 0x80U;
                    mac_begin_portal(1, (uint8_t)(mac_rand() & 1U), (int16_t)(388 + (mac_rand() % 44U)));
                    goto draw_step;
                }
                mac_send_to_left();
                goto draw_step;
            }
            if (g_mac.p1_slide_pct != prev_sp || p1_voff != s_p1_last_voff)
            {
                p1_dirty = 1;
                p1_draw_pct = g_mac.p1_slide_pct;
                s_p1_last_voff = p1_voff;
            }
        }
        else if (g_page == 2)
        {
            if (g_mac.p2_sub == 0)
            {
                /* Phase 0: Bidirectional wave surf with edge wraparound portals & smooth crest ride */
                uint8_t crest_c = (g_sweep_col < 24U) ? g_sweep_col : 23U;
                int16_t target_x = (int16_t)(354 + (int16_t)crest_c * 17 - 19);
                int16_t dx, surf_y, dy;
                if (target_x < 358) target_x = 358;
                if (target_x > 728) target_x = 728;
                g_mac.phase_ms += dt_ms;
                dx = target_x - g_mac.x;

                if (g_mac.surf_dir > 0)
                {
                    if ((g_mac.x >= 705 || (dx < -160 && g_mac.x > 580)) && g_mac.phase_ms + 450U < g_mac.right_ms)
                    {
                        if ((mac_rand() & 3U) != 0U)
                        {
                            mac_begin_portal(1, 2U, (int16_t)(362 + (mac_rand() % 44U)));
                        }
                        else
                        {
                            int16_t jx = (int16_t)(target_x + 34);
                            if (jx > 728) jx = 728;
                            mac_begin_jump(jx, (int16_t)mac_p2_wave_top_y(jx + 18) - 38, 500U);
                        }
                        goto draw_step;
                    }
                    g_mac.gaze_x = (dx > 4) ? 1 : ((dx < -4) ? -1 : 0);
                    if (dx > 48) g_mac.x += 8;
                    else if (dx > 6) g_mac.x += 6;
                    else if (dx < -10) g_mac.x -= 10;
                    else g_mac.x = target_x;
                }
                else
                {
                    if (g_mac.x <= 366 && g_mac.phase_ms + 450U < g_mac.right_ms)
                    {
                        if ((mac_rand() & 3U) != 0U)
                        {
                            mac_begin_portal(-1, 2U, (int16_t)(700 - (mac_rand() % 44U)));
                        }
                        else
                        {
                            g_mac.surf_dir = 1;
                            mac_begin_jump((int16_t)(target_x + 20), (int16_t)mac_p2_wave_top_y(target_x + 38) - 38, 500U);
                        }
                        goto draw_step;
                    }
                    g_mac.gaze_x = -1;
                    g_mac.x -= 4;
                    if (g_mac.x < 358) g_mac.x = 358;
                }

                /* Sample both surfboard edges + damp vertical steps (<=2px/30ms) to stop 1-brick edge twitching */
                surf_y = mac_p2_wave_feet_y(g_mac.x);
                dy = surf_y - g_mac.y;
                if (dy > 2) g_mac.y += 2;
                else if (dy < -2) g_mac.y -= 2;
                else g_mac.y = surf_y;

                is_moving = 1;
                pose = MAC_POSE_SURF;
                if (g_mac.phase_ms > 500U && g_mac.phase_ms + 700U < g_mac.right_ms && (mac_rand() % 180U) == 0U)
                {
                    int8_t d = (g_mac.x > 620) ? -1 : ((g_mac.x < 460) ? 1 : g_mac.surf_dir);
                    int16_t ntx = g_mac.x + (int16_t)d * (int16_t)(60 + (mac_rand() % 45U));
                    if (ntx < 358) ntx = 358;
                    if (ntx > 728) ntx = 728;
                    g_mac.surf_dir = d;
                    mac_begin_jump_ex(ntx, (int16_t)mac_p2_wave_top_y(ntx + 18) - 38, 600U, 1U);
                    goto draw_step;
                }
                if (g_mac.phase_ms >= g_mac.right_ms)
                {
                    uint32_t next_roll = mac_rand() % 100U;
                    g_mac.phase_ms = 0;
                    if (next_roll < 28U)
                    {
                        mac_restore_rect(g_mac.prev_x, g_mac.prev_y);
                        g_mac.drew_once = 0;
                        mac_send_to_left();
                        goto draw_step;
                    }
                    g_mac.p2_sub = (next_roll < 64U) ? 1U : 2U;
                    g_mac.act_style = (uint8_t)(mac_rand() % 3U);
                    mac_begin_jump((g_mac.p2_sub == 1)
                                   ? (int16_t)(392 + (mac_rand() % 96U))
                                   : (int16_t)(612 + (mac_rand() % 92U)),
                                   (g_mac.p2_sub == 1) ? 398 : 378,
                                   420U + (mac_rand() % 140U));
                }
            }
            else if (g_mac.p2_sub == 1)
            {
                /* Phase 1: Tap on Net Dual-Polarity Oscilloscope rail */
                uint8_t tap = ((g_mac.phase_ms > 520U && g_mac.phase_ms < 760U) ||
                               (g_mac.act_style != 1 && g_mac.phase_ms > 1550U && g_mac.phase_ms < 1800U));
                uint32_t exit_ms = (g_mac.act_style == 2) ? 2500U : 3300U;
                g_mac.phase_ms += dt_ms;
                g_mac.x = g_mac.tx;
                g_mac.y = tap ? 396 : 398;
                pose = MAC_POSE_NOTE;
                if (g_mac.phase_ms >= exit_ms)
                {
                    mac_restore_rect(g_mac.prev_x, g_mac.prev_y);
                    g_mac.drew_once = 0;
                    mac_send_to_left();
                    goto draw_step;
                }
            }
            else
            {
                /* Phase 2: Pulse/Alert on Sentinel ECG rail */
                uint8_t hop = (g_state.proxy_ms >= 0)
                    ? ((g_mac.phase_ms > 600U && g_mac.phase_ms < 860U) ||
                       (g_mac.act_style != 0 && g_mac.phase_ms > 1750U && g_mac.phase_ms < 2000U))
                    : ((g_mac.phase_ms > 550U && g_mac.phase_ms < 770U) ||
                       (g_mac.phase_ms > 1250U && g_mac.phase_ms < 1470U) ||
                       (g_mac.phase_ms > 1950U && g_mac.phase_ms < 2170U));
                uint32_t exit_ms = (g_mac.act_style == 2) ? 2600U : 3400U;
                g_mac.phase_ms += dt_ms;
                g_mac.x = g_mac.tx;
                g_mac.y = hop ? ((g_state.proxy_ms < 0) ? 375 : 376) : 378;
                pose = (g_mac.phase_ms < 350U) ? MAC_POSE_NORM
                     : ((g_state.proxy_ms < 0) ? MAC_POSE_ALERT : MAC_POSE_PING);
                if (g_mac.phase_ms >= exit_ms)
                {
                    mac_restore_rect(g_mac.prev_x, g_mac.prev_y);
                    g_mac.drew_once = 0;
                    mac_send_to_left();
                    goto draw_step;
                }
            }
        }
        else
        {
            g_mac.phase_ms += dt_ms;
            if (g_mac.p3_sub == 0)
            {
                uint32_t hold_ms = (mode == 2U) ? 320U : 560U;
                if (g_mac.phase_ms < 100U)
                {
                    g_mac.y = g_mac.ty + 4;
                    pose = MAC_POSE_SQUISH;
                }
                else
                {
                    if (g_mac.act_style == 0U)
                    {
                        g_mac.act_style = 1U;
                        mac_draw_p3_step_col(g_mac.p3_step, 1);
                    }
                    if (g_mac.phase_ms < 160U) g_mac.y = g_mac.ty - 5;
                    else if (g_mac.phase_ms < 230U) g_mac.y = g_mac.ty - 2;
                    else g_mac.y = g_mac.ty + 2;
                    pose = MAC_POSE_NOTE;
                }
                if (g_mac.phase_ms >= hold_ms)
                {
                    mac_draw_p3_step_col(g_mac.p3_step, 0);
                    if (g_mac.p3_hops <= 1)
                    {
                        if ((mac_rand() % 100U) < 25U)
                        {
                            mac_send_to_left();
                            goto draw_step;
                        }
                        /* Smooth parabolic jump down to interact with Weather Icon at (438, 338)! */
                        g_mac.p3_sub = 1;
                        g_mac.phase_ms = 0;
                        if (strstr(g_state.weather_cond, "\xE9\x9B\xA8")) g_mac.p3_wtype = 1;
                        else if (strstr(g_state.weather_cond, "\xE9\x98\xB4")) g_mac.p3_wtype = 3;
                        else if (strstr(g_state.weather_cond, "\xE5\xA4\x9A\xE4\xBA\x91")) g_mac.p3_wtype = 0;
                        else g_mac.p3_wtype = 2;
                        mac_begin_jump(432, (g_mac.p3_wtype == 3) ? 336 : 368, 440U + (mac_rand() % 140U));
                    }
                    else if ((g_mac.p3_step <= 1U || g_mac.p3_step >= 10U) && (mac_rand() & 3U) == 0U)
                    {
                        int8_t dir = (g_mac.p3_step <= 1U) ? -1 : 1;
                        int16_t ret_x = (dir < 0) ? (int16_t)(356 + 11U * 34U) : 356;
                        g_mac.p3_hops--;
                        mac_begin_portal(dir, (uint8_t)(mac_rand() & 1U), ret_x);
                    }
                    else
                    {
                        int step_mag = (int)(1U + (mac_rand() % 3U));
                        int delta = step_mag * ((mac_rand() % 2U) == 0U ? 1 : -1);
                        int ns = (int)g_mac.p3_step + delta;
                        if (ns < 0) ns = step_mag;
                        if (ns > 11) ns = 11 - step_mag;
                        g_mac.p3_hops--;
                        g_mac.p3_prev_step = g_mac.p3_step;
                        g_mac.p3_step = (uint8_t)ns;
                        g_mac.act_style = (uint8_t)(mac_rand() % 3U);
                        mac_begin_jump((int16_t)(356 + (uint16_t)g_mac.p3_step * 34U),
                                       (int16_t)mac_p3_step_top_y(g_mac.p3_step) - 38,
                                       (mode == 2U) ? 220U : (280U + (mac_rand() % 130U)));
                    }
                }
            }
            else
            {
                /* Weather Icon Interaction: 0=partly Mario bump, 1=rain, 2=sunbathe, 3=overcast peek */
                if (g_mac.p3_wtype == 0)
                {
                    uint8_t bump = ((g_mac.phase_ms > 600U && g_mac.phase_ms < 1000U) ||
                                    (g_mac.phase_ms > 1800U && g_mac.phase_ms < 2200U)) ? 1U : 0U;
                    uint8_t want_st = (uint8_t)(bump | ((g_mac.phase_ms > 1900U) ? 2U : 0U));
                    uint8_t night_now = mac_is_night();
                    g_mac.y = bump ? 356 : 368;
                    if (g_mac.phase_ms <= dt_ms || (uint8_t)(g_mac.act_style) != want_st)
                    {
                        g_mac.act_style = want_st;
                        patch_fill(s_comp_buf, 29, 51, 0, 0, 28, 50, MAC_WHITE);
                        if (g_mac.phase_ms > 1900U)
                            patch_weather_icon_ex(s_comp_buf, 29, 51, 8, 4, "\xE6\x99\xB4", 1, night_now);
                        patch_weather_icon_ex(s_comp_buf, 29, 51, 2, bump ? 18 : 24, g_state.weather_cond, 2, night_now);
                        mac_blit_buf_with_sprite(436, 314, 29, 51);
                    }
                    if (g_mac.phase_ms >= 2200U && g_mac.phase_ms < 2400U)
                    {
                        g_mac.emote = EMOTE_WINK;
                        g_mac.emote_ms = 500U;
                    }
                }
                else if (g_mac.p3_wtype == 1)
                {
                    uint16_t dy = (uint16_t)((g_mac.anim_tick % 4U) * 4U);
                    patch_fill(s_comp_buf, 29, 15, 0, 0, 28, 14, MAC_WHITE);
                    patch_fill(s_comp_buf, 29, 15, 4, (int16_t)dy, 5, (int16_t)dy + 3, MAC_RAIN_BLUE);
                    patch_fill(s_comp_buf, 29, 15, 16, (int16_t)dy + 2, 17, (int16_t)dy + 5, MAC_RAIN_BLUE);
                    mac_blit_buf_with_sprite(436, 362, 29, 15);
                }
                else if (g_mac.p3_wtype == 2)
                {
                    if (mac_is_night())
                    {
                        if (g_mac.phase_ms < 700U)
                        {
                            g_mac.emote = EMOTE_SLEEPY;
                            g_mac.emote_ms = 240U;
                        }
                        else if (g_mac.phase_ms < 2200U)
                        {
                            pose = MAC_POSE_YAWN;
                            g_mac.y = 367;
                        }
                        else
                        {
                            g_mac.y = 368;
                            g_mac.emote = EMOTE_SLEEPY;
                            g_mac.emote_ms = 240U;
                            pose = MAC_POSE_NAP;
                        }
                    }
                    else
                    {
                        pose = MAC_POSE_NAP;
                    }
                }
                else
                {
                    int16_t peek = (g_mac.phase_ms > 900U && g_mac.phase_ms < 2300U) ? 20 : 0;
                    g_mac.x = 432 + peek;
                    if (g_mac.phase_ms >= 900U && g_mac.phase_ms < 1020U)
                    {
                        g_mac.emote = EMOTE_WINK;
                        g_mac.emote_ms = 550U;
                    }
                }
                if (g_mac.phase_ms >= 3500U)
                {
                    mac_restore_rect(g_mac.prev_x, g_mac.prev_y);
                    g_mac.drew_once = 0;
                    draw_weather_icon(438, 338, g_state.weather_cond, 2);
                    mac_send_to_left();
                    goto draw_step;
                }
            }
        }
    }
    else
    {
        /* Left Stage Living-Pet & Music Headphones Appreciation */
        if (g_audio_on && g_mac.plat == 0U)
        {
            g_mac.y = mac_plat_y(0U);
            g_mac.ty = g_mac.y;
            pose = MAC_POSE_LISTEN;
        }
        else if (!g_audio_on && g_mac.idle_beh == 3U)
        {
            g_mac.idle_beh = 0U;
            if (g_mac.pause_ms > 900U) g_mac.pause_ms = 900U;
        }
        if (g_mac.pause_ms > dt_ms)
        {
            g_mac.pause_ms -= dt_ms;
            if (g_audio_on && g_mac.plat == 0U)
            {
                pose = MAC_POSE_LISTEN;
                g_mac.gaze_x = 0;
            }
            else if (g_mac.idle_beh == 1U)
            {
                pose = MAC_POSE_NAP;
                if (g_mac.pause_ms <= 600U)
                {
                    g_mac.emote = EMOTE_SLEEPY;
                    g_mac.emote_ms = (uint16_t)g_mac.pause_ms;
                }
            }
            else if (g_mac.idle_beh == 2U) pose = MAC_POSE_NOTE;
            if (!(g_audio_on && g_mac.plat == 0U) && (g_mac.anim_tick % 32U) == 0U && g_mac.hesitate == 0U)
                g_mac.gaze_x = (int8_t)((int)(mac_rand() % 3U) - 1);
        }
        else if (g_mac.hesitate == 2U)
        {
            g_mac.pause_ms = 0;
            g_mac.hesitate = 0;
            if ((mac_rand() % 100U) < 75U)
            {
                mac_send_to_right();
                goto draw_step;
            }
            else
            {
                uint8_t next_p = g_audio_on ? (uint8_t)(1U + mac_rand() % 2U) : (uint8_t)((g_mac.plat + 1U + (mac_rand() % 2U)) % 3U);
                int16_t nx = g_plat_min[next_p] + (int16_t)(mac_rand() % (uint32_t)(g_plat_max[next_p] - g_plat_min[next_p]));
                g_mac.t_plat = next_p;
                mac_begin_jump(nx, mac_plat_y(next_p), 420U + (mac_rand() % 140U));
            }
        }
        else
        {
            int16_t dx = g_mac.tx - g_mac.x;
            g_mac.pause_ms = 0;
            g_mac.idle_beh = 0;
            if (dx > speed_px || dx < -speed_px)
            {
                if (g_mac.walk_phase == 0U)
                {
                    g_mac.gaze_x = (dx > 0) ? 1 : -1;
                    g_mac.walk_phase = 1U;
                }
                else
                {
                    int16_t abs_dx = (dx > 0) ? dx : (int16_t)(-dx);
                    int16_t step = speed_px;
                    if (g_mac.walk_phase < 3U && step > 1) step--;
                    else if (abs_dx < 16)
                    {
                        step = (int16_t)((abs_dx + 3) / 4);
                        if (step < 1) step = 1;
                        if (step > speed_px) step = speed_px;
                    }
                    g_mac.gaze_x = (dx > 0) ? 1 : -1;
                    g_mac.x += (dx > 0) ? step : (int16_t)(-step);
                    g_mac.walk_phase = (g_mac.walk_phase & 3U) + 1U;
                }
                is_moving = 1;
            }
            else
            {
                g_mac.x = g_mac.tx;
                g_mac.walk_phase = 0;
                if (g_mac.hesitate == 1U)
                {
                    g_mac.hesitate = 2U;
                    g_mac.pause_ms = 540U;
                    g_mac.emote = EMOTE_CURIOUS;
                    g_mac.emote_ms = 540U;
                    g_mac.gaze_x = 1;
                    goto draw_step;
                }
                else
                {
                    uint32_t roll = mac_rand() % 100U;
                    uint8_t next_p = g_mac.plat;
                    int16_t nx;
                    g_mac.left_acts++;

                    if (g_audio_on && g_mac.plat == 0U)
                    {
                        if ((mac_rand() % 100U) < 60U)
                        {
                            mac_send_to_right();
                            goto draw_step;
                        }
                        next_p = (uint8_t)(1U + mac_rand() % 2U);
                        nx = g_plat_min[next_p] + (int16_t)(mac_rand() % (uint32_t)(g_plat_max[next_p] - g_plat_min[next_p]));
                        g_mac.t_plat = next_p;
                        mac_begin_jump(nx, mac_plat_y(next_p), 420U + (mac_rand() % 120U));
                        goto draw_step;
                    }

                    if (mode == 0U && roll < 30U)
                    {
                        g_mac.idle_beh = ((mac_rand() % 100U) < 55U) ? 1U : 2U;
                        g_mac.pause_ms = 1600U + (mac_rand() % 3200U);
                        if ((mac_rand() % 4U) == 0U)
                        {
                            g_mac.emote = EMOTE_WINK;
                            g_mac.emote_ms = 600U;
                        }
                        goto draw_step;
                    }
                    if (g_mac.left_acts >= 1U &&
                        ((g_mac.left_acts >= 4U) ||
                         (mode == 0U && roll < (uint32_t)(35U + g_mac.left_acts * 12U)) ||
                         (mode > 0U && roll < (uint32_t)(40U + g_mac.left_acts * 12U))))
                    {
                        if ((mac_rand() % 2U) == 0U)
                        {
                            g_mac.tx = g_plat_max[g_mac.plat] - 6;
                            g_mac.hesitate = 1U;
                            goto draw_step;
                        }
                        mac_send_to_right();
                        goto draw_step;
                    }

                    if (g_audio_on) next_p = ((mac_rand() % 100U) < 65U) ? 0U : (uint8_t)(1U + mac_rand() % 2U);
                    else if (mode == 2U && roll < 60U) next_p = (uint8_t)(mac_rand() % 2U);
                    else next_p = (uint8_t)(mac_rand() % 3U);

                    if (g_audio_on && next_p == 0U)
                    {
                        g_mac.spec_col = (uint8_t)(3U + (mac_rand() % 11U));
                        nx = (int16_t)(28 + (int16_t)g_mac.spec_col * 18 - 11);
                        g_mac.t_plat = 0U;
                        mac_begin_jump(nx, mac_plat_y(0U), 420U + (mac_rand() % 120U));
                    }
                    else
                    {
                        nx = g_plat_min[next_p] + (int16_t)(mac_rand() % (uint32_t)(g_plat_max[next_p] - g_plat_min[next_p]));
                        if (next_p != g_mac.plat)
                        {
                            if (!g_audio_on && g_mac.plat < next_p && g_mac.x > 165 && (mac_rand() % 2U) == 0U)
                            {
                                g_mac.sliding = 1;
                                g_mac.jump_stage = JSTAGE_NONE;
                                g_mac.phase_ms = 0;
                                g_mac.dur_ms = 480U + (mac_rand() % 220U);
                                g_mac.sx = g_mac.x; g_mac.sy = g_mac.y;
                                g_mac.t_plat = next_p;
                                g_mac.tx = (int16_t)(210 + (mac_rand() % 50U));
                            }
                            else
                            {
                                g_mac.t_plat = next_p;
                                mac_begin_jump(nx, mac_plat_y(next_p),
                                               (mode == 2U) ? 280U : ((mode == 1U) ? 380U : (440U + (mac_rand() % 160U))));
                            }
                        }
                        else if (!g_audio_on && (g_mac.plat == 0U || g_mac.plat == 2U) &&
                                 (mac_rand() & 3U) == 0U)
                        {
                            int8_t dir = (g_mac.x < 160) ? -1 : 1;
                            uint8_t pm = ((mac_rand() % 100U) < 55U) ? 1U : 0U;
                            int16_t ret_x = (dir < 0) ? (int16_t)(220 + (mac_rand() % 45U)) : (int16_t)(48 + (mac_rand() % 45U));
                            mac_begin_portal(dir, pm, ret_x);
                        }
                        else
                        {
                            g_mac.tx = nx;
                            g_mac.gaze_x = (nx > g_mac.x) ? 1 : -1;
                            if (mode == 0U && next_p == 0U && nx < 72) g_mac.idle_beh = 2U;
                            g_mac.pause_ms = (mode == 2U) ? (100U + (mac_rand() % 180U))
                                           : ((mode == 1U) ? (350U + (mac_rand() % 650U)) : (900U + (mac_rand() % 3000U)));
                        }
                    }
                }
            }
        }
    }

draw_step:
    if (do_draw)
    {
        static uint32_t s_last_sig = 0xFFFFFFFFUL;
        static int s_p1_pct_drawn = -1;
        uint32_t t4 = g_mac.anim_tick / 6U;
        uint8_t mode_sig = (ram_pct > 82) ? 2 : ((ram_pct >= 60) ? 1 : 0);
        uint32_t frame_key = 0;
        int16_t ax0 = 0, ay0 = 0, ax1 = -1, ay1 = -1;
        uint16_t ax_stride = 0U;
        const uint16_t *aux_ptr = NULL;
        uint8_t force_blit = 0U;

        if (g_aud_spec_dirty)
        {
            g_aud_spec_dirty = 0U;
            if (g_mac.zone == 0U && !p1_dirty && !g_p2_aux_ready &&
                (g_mac.plat == 0U || (g_mac.drew_once && mac_overlaps_box(28, 138, 315, 213))))
            {
                /* Fast path: blit spectrum+old sprite cleanly (0 lcd_read_point), then draw_step merges small Mac box */
                memcpy(s_comp_buf, s_spec_buf, 288U * 76U * 2U);
                mac_blit_buf_with_sprite(28U, 138U, 288U, 76U);
                force_blit = 1U;
            }
            else
            {
                memcpy(s_comp_buf, s_spec_buf, 288U * 76U * 2U);
                mac_blit_buf_with_sprite(28U, 138U, 288U, 76U);
            }
        }
        if (p1_dirty && p1_fy > 0U)
        {
            if (p1_draw_pct != s_p1_pct_drawn)
            {
                char pbuf[12];
                sprintf(pbuf, "%d%% ", p1_draw_pct);
                draw_str_bg(734, p1_fy + 1, 46, 16, 16, pbuf, MAC_BLACK, MAC_WHITE);
                s_p1_pct_drawn = p1_draw_pct;
            }
            draw_synth_fader_to_buf(s_aux_buf, 304, 19, p1_draw_pct,
                                    quota_color(p1_draw_pct, g_p1_cols[g_mac.p1_card]),
                                    10, 1U, g_mac.p1_true_pct, p1_voff, 1U);
            ax0 = 414; ay0 = (int16_t)p1_fy - 2; ax1 = 717; ay1 = (int16_t)p1_fy + 21;
            ax_stride = 304U; aux_ptr = s_aux_buf; force_blit = 1U;
        }
        else if (g_p2_aux_ready)
        {
            g_p2_aux_ready = 0U;
            if ((g_mac.drew_once && mac_overlaps_box(g_p2_ax0, 219, g_p2_ax1, 308)) ||
                (g_mac.zone == 1U && g_page == 2U && g_mac.x + 42 >= g_p2_ax0 && g_mac.x - 7 <= g_p2_ax1 &&
                 g_mac.y + 43 >= 219 && g_mac.y - 6 <= 308))
            {
                ax0 = g_p2_ax0; ay0 = 219; ax1 = g_p2_ax1; ay1 = 308;
                ax_stride = (uint16_t)(g_p2_ax1 - g_p2_ax0 + 1);
                aux_ptr = s_aux_buf; force_blit = 1U;
            }
            else
            {
                mac_wait_safe_beam((uint16_t)g_p2_ax0, (uint16_t)g_p2_ax1);
                mac_lcd_blit((uint16_t)g_p2_ax0, 219, (uint16_t)g_p2_ax1, 308, s_aux_buf);
            }
        }
        if (g_page != 1 || !p1_dirty) s_p1_pct_drawn = -1;

        if (pose == MAC_POSE_NAP) frame_key = t4 % 3U;
        else if (pose == MAC_POSE_NOTE) frame_key = t4 % 2U;
        else if (pose == MAC_POSE_PING || pose == MAC_POSE_ALERT || pose == MAC_POSE_LISTEN) frame_key = t4 % 4U;
        else if (mode_sig == 0) { uint32_t m = t4 % 36U; frame_key = (m == 24U || m == 25U) ? 1U : ((m == 10U || m == 11U) ? 2U : 0U); }
        else if (mode_sig == 1) frame_key = t4 % 20U;
        else frame_key = t4 % 4U;
        {
            uint32_t walk_sig = is_moving ? (uint32_t)g_mac.walk_phase : 0U;
            uint32_t gaze_sig = ((uint32_t)(g_mac.gaze_x + 1) & 3U) | (((uint32_t)(g_mac.gaze_y + 1) & 3U) << 2);
            uint32_t rot_sig = (uint32_t)mac_somersault_rot();
            uint32_t sig = (frame_key & 0xFFUL)
                         | ((walk_sig & 7UL) << 8)
                         | (((uint32_t)g_mac.jump_stage & 3UL) << 11)
                         | ((gaze_sig & 0xFUL) << 13)
                         | (((uint32_t)g_mac.emote & 0xFUL) << 17)
                         | (((uint32_t)pose & 0xFUL) << 21)
                         | (((uint32_t)mode_sig & 3UL) << 25)
                         | ((rot_sig & 7UL) << 27)
                         | ((s_exit_glitch_ms > 0U ? 1UL : 0UL) << 30);
            uint8_t moved = (!g_mac.drew_once || g_mac.x != g_mac.prev_x || g_mac.y != g_mac.prev_y || s_saved_w == 0);
            if (moved || sig != s_last_sig || force_blit)
            {
                int16_t nsx, nsy;
                uint16_t nw, nh;
                mac_calc_box(g_mac.x, g_mac.y, &nsx, &nsy, &nw, &nh);
                if (nw == 0U || nh == 0U)
                {
                    if (g_mac.drew_once) { mac_hide_and_restore(); g_mac.drew_once = 0U; }
                    if (aux_ptr)
                    {
                        mac_wait_safe_beam((uint16_t)ax0, (uint16_t)ax1);
                        mac_lcd_blit((uint16_t)ax0, (uint16_t)ay0, (uint16_t)ax1, (uint16_t)ay1, aux_ptr);
                    }
                    g_mac.prev_x = g_mac.x;
                    g_mac.prev_y = g_mac.y;
                    s_last_sig = sig;
                }
                else
                {
                    if (!mac_draw_unified_atomic(nsx, nsy, nw, nh, g_mac.x, g_mac.y, t4, ram_pct, is_moving, pose,
                                                 ax0, ay0, ax1, ay1, ax_stride, aux_ptr))
                    {
                        if (aux_ptr)
                        {
                            mac_wait_safe_beam((uint16_t)ax0, (uint16_t)ax1);
                            mac_lcd_blit((uint16_t)ax0, (uint16_t)ay0, (uint16_t)ax1, (uint16_t)ay1, aux_ptr);
                        }
                        mac_prepare_overlap_bg(nsx, nsy, nw, nh, ax0, ay0, ax1, ay1, ax_stride, aux_ptr);
                        memcpy(s_next_bg, s_comp_buf, (size_t)nw * (size_t)nh * 2U);
                        mac_overlay_sprite_in_buf(nsx, nsy, (int16_t)nw, (int16_t)nh,
                                                  g_mac.x, g_mac.y, t4, ram_pct, is_moving, pose);
                        mac_wait_safe_beam((uint16_t)nsx, (uint16_t)(nsx + nw - 1U));
                        mac_lcd_blit((uint16_t)nsx, (uint16_t)nsy,
                                     (uint16_t)(nsx + nw - 1U), (uint16_t)(nsy + nh - 1U), s_comp_buf);
                        if (g_mac.drew_once) mac_restore_trailing_only(nsx, nsy, nw, nh);
                        memcpy(s_saved_bg, s_next_bg, (size_t)nw * (size_t)nh * 2U);
                        s_saved_x = nsx; s_saved_y = nsy; s_saved_w = nw; s_saved_h = nh;
                    }
                    if (g_page == 3 && g_mac.zone == 1 && g_mac.p3_sub == 1 && g_mac.p3_wtype == 3)
                        draw_weather_icon(438, 338, g_state.weather_cond, 2);
                    s_drawn_x = g_mac.x; s_drawn_y = g_mac.y;
                    s_drawn_tick = t4; s_drawn_ram = ram_pct;
                    s_drawn_mv = is_moving; s_drawn_pose = pose;
                    g_mac.prev_x = g_mac.x;
                    g_mac.prev_y = g_mac.y;
                    g_mac.drew_once = 1;
                    s_last_sig = sig;
                }
            }
        }
    }

    if (g_page == 1)
    {
        uint8_t idx_i;
        int cur_arr[6] = { g_state.agy_5h, g_state.agy_1w, g_state.cdx_5h, g_state.cdx_1w, g_state.cld_5h, g_state.cld_1w };
        if (g_mac.p1_sec_active)
        {
            uint32_t s_idx = g_mac.p1_sec_ms / 60U;
            g_mac.p1_sec_ms += (uint16_t)dt_ms;
            if (s_idx >= 19U)
            {
                p1_draw_slider_ui(g_mac.p1_sec_card, g_mac.p1_sec_row, g_mac.p1_sec_true, 0U, -1, 0);
                g_mac.p1_sec_active = 0U;
            }
            else if (do_draw)
            {
                int8_t sv = (s_idx == 0U || s_idx == 5U) ? 2 : ((s_idx == 1U || s_idx == 6U) ? -1 : 0);
                int32_t sp = (int32_t)g_mac.p1_sec_true +
                             (((int32_t)g_mac.p1_sec_far - (int32_t)g_mac.p1_sec_true) * (int32_t)g_p1_spring_lut[s_idx]) / 100;
                if (sp < 0) sp = 0;
                if (sp > 100) sp = 100;
                p1_draw_slider_ui(g_mac.p1_sec_card, g_mac.p1_sec_row, (int)sp, 0U, g_mac.p1_sec_true, sv);
            }
        }
        for (idx_i = 0; idx_i < 6U; idx_i++)
        {
            if (s_p1_bounce_t[idx_i] > 0U)
            {
                uint8_t c_i = idx_i / 2U, r_i = idx_i % 2U;
                uint8_t busy = ((g_mac.zone == 1 && !g_mac.jumping && g_mac.p1_card == c_i && g_mac.p1_row == r_i) ||
                                (g_mac.p1_sec_active && g_mac.p1_sec_card == c_i && g_mac.p1_sec_row == r_i));
                if (busy || cur_arr[idx_i] < 0)
                {
                    s_p1_bounce_t[idx_i] = 0U;
                }
                else
                {
                    if (do_draw || s_p1_bounce_t[idx_i] == 1U)
                    {
                        uint8_t lidx = 20U - s_p1_bounce_t[idx_i];
                        int8_t bv = (lidx == 0U || lidx == 5U) ? 2 : ((lidx == 1U || lidx == 6U) ? -1 : 0);
                        int32_t d = ((int32_t)s_p1_bounce_d[idx_i] * (int32_t)g_p1_spring_lut[lidx]) / 100;
                        int bp = cur_arr[idx_i] - (int)d;
                        if (bp < 0) bp = 0;
                        if (bp > 100) bp = 100;
                        p1_draw_slider_ui(c_i, r_i, bp, 0U, -1, bv);
                    }
                    s_p1_bounce_t[idx_i]--;
                }
            }
        }
    }
}

static uint16_t quota_color(int pct, uint16_t normal_col)
{
    if (pct < 0) return MAC_MUTED;
    if (pct <= 20) return MAC_RED;
    if (pct <= 40) return MAC_ORANGE;
    return normal_col;
}

static void draw_pill_capsule_frame(int16_t pill_x, uint16_t pill_w)
{
    const uint16_t tx = 622, ty = 6, tw = 102, th = 20;
    uint8_t p;
    char lbl[4];

    lcd_fill(tx, ty, tx + tw - 1, ty + th - 1, MAC_WHITE);
    lcd_draw_rectangle(tx, ty, tx + tw - 1, ty + th - 1, MAC_BLACK);

    /* Clip pill inside capsule [tx+2 .. tx+tw-3] */
    if (pill_w > 0)
    {
        int16_t x0 = pill_x < (int16_t)(tx + 2) ? (int16_t)(tx + 2) : pill_x;
        int16_t x1 = (pill_x + (int16_t)pill_w - 1) > (int16_t)(tx + tw - 3) ? (int16_t)(tx + tw - 3) : (pill_x + (int16_t)pill_w - 1);
        if (x1 >= x0)
            lcd_fill((uint16_t)x0, ty + 2, (uint16_t)x1, ty + th - 3, MAC_BLACK);
    }

    for (p = 1; p <= 3; p++)
    {
        uint16_t lx = tx + 2 + (p - 1) * 33 + 8;
        uint16_t cx = lx + 6;
        uint8_t covered = (pill_w > 0 && (int16_t)cx >= pill_x && (int16_t)cx <= pill_x + (int16_t)pill_w);
        sprintf(lbl, "P%u", p);
        draw_str_bg(lx, ty + 4, 18, 12, 12, lbl, covered ? MAC_WHITE : MAC_BLACK, covered ? MAC_BLACK : MAC_WHITE);
    }
}


static void draw_page_pills(uint8_t active_page)
{
    uint16_t px = 624 + (active_page - 1) * 33;
    draw_pill_capsule_frame((int16_t)px, 32);
}

static void animate_liquid_pill(uint8_t old_p, uint8_t new_p)
{
    const uint16_t tx = 622, tw = 102, slot_w = 32;
    int16_t sx = (int16_t)(tx + 2 + (old_p - 1) * 33);
    int16_t ex = (int16_t)(tx + 2 + (new_p - 1) * 33);
    int step;

    if (old_p == new_p) { draw_page_pills(new_p); return; }

    for (step = 1; step <= 8; step++)
    {
        if (old_p == 3 && new_p == 1)
        {
            /* 3 -> 1 wrap-around: exit right edge, enter left edge */
            int16_t exit_x = sx + (step * 40) / 8;
            int16_t enter_x = (int16_t)(tx - slot_w) + ((step * (ex - (int16_t)(tx - slot_w))) / 8);
            draw_pill_capsule_frame(exit_x, slot_w);
            if (step >= 3)
            {
                int16_t x0 = enter_x < (int16_t)(tx + 2) ? (int16_t)(tx + 2) : enter_x;
                int16_t x1 = enter_x + (int16_t)slot_w - 1;
                if (x1 >= x0) lcd_fill((uint16_t)x0, 8, (uint16_t)x1, 23, MAC_BLACK);
                if (x1 >= (int16_t)(tx + 12)) draw_str_bg(tx + 10, 10, 18, 12, 12, "P1", MAC_WHITE, MAC_BLACK);
            }
        }
        else if (old_p == 1 && new_p == 3)
        {
            int16_t exit_x = sx - (step * 40) / 8;
            int16_t enter_x = (int16_t)(tx + tw) - ((step * ((int16_t)(tx + tw) - ex)) / 8);
            draw_pill_capsule_frame(exit_x, slot_w);
            if (step >= 3)
            {
                int16_t x0 = enter_x;
                int16_t x1 = (enter_x + (int16_t)slot_w - 1) > (int16_t)(tx + tw - 3) ? (int16_t)(tx + tw - 3) : (enter_x + (int16_t)slot_w - 1);
                if (x1 >= x0) lcd_fill((uint16_t)x0, 8, (uint16_t)x1, 23, MAC_BLACK);
                if (x0 <= (int16_t)(tx + 78)) draw_str_bg(tx + 76, 10, 18, 12, 12, "P3", MAC_WHITE, MAC_BLACK);
            }
        }
        else
        {
            /* Stretchy Liquid Pill between P1/P2/P3 */
            int lead_s = step <= 5 ? (step * 8) / 5 : 8;
            int trail_s = step <= 2 ? 0 : ((step - 2) * 8) / 6;
            int16_t pl, pr;
            if (ex > sx)
            {
                pl = sx + ((ex - sx) * trail_s) / 8;
                pr = (sx + (int16_t)slot_w) + ((ex - sx) * lead_s) / 8;
            }
            else
            {
                pl = sx + ((ex - sx) * lead_s) / 8;
                pr = (sx + (int16_t)slot_w) + ((ex - sx) * trail_s) / 8;
            }
            draw_pill_capsule_frame(pl, (uint16_t)(pr - pl));
        }
        delay_ms(18);
    }
    draw_page_pills(new_p);
}

static void animate_venetian_blinds(void)
{
    uint16_t step, y;
    for (step = 0; step < 4; step++)
    {
        for (y = 44 + step * 4; y < 472; y += 16)
        {
            uint16_t y1 = y + 3;
            if (y1 > 472) y1 = 472;
            lcd_fill(336, y, 792, y1, MAC_PLATINUM);
        }
        delay_ms(22);
    }
}


static void draw_usb_led(uint8_t connected, uint8_t has_data)
{
    uint16_t led_col = connected ? (has_data ? MAC_GEMINI : MAC_YELLOW) : MAC_MUTED;
    const char *txt = connected ? (has_data ? "\xE5\x90\x8C\xE6\xAD\xA5" : "\xE5\xBE\x85\xE6\x9C\xBA") : "\xE7\xA6\xBB\xE7\xBA\xBF";
    lcd_fill(29, 12, 36, 19, led_col);
    lcd_draw_rectangle(29, 12, 36, 19, MAC_BLACK);
    lcd_fill(734, 7, 787, 24, MAC_WHITE);
    lcd_draw_rectangle(734, 7, 787, 24, MAC_BLACK);
    draw_utf8_16(744, 8, txt, led_col, MAC_WHITE);
}

static void draw_left_static_body(int16_t y_off)
{
    lcd_fill(24, 168 + y_off, 315, 198 + y_off, MAC_TRACK);
    lcd_draw_rectangle(24, 168 + y_off, 315, 198 + y_off, MAC_BLACK);
    draw_utf8_16(28, 205 + y_off, "\xE4\xB8\xBB\xE6\x9C\xBA\xE7\x94\x9F\xE5\x91\xBD\xE4\xBD\x93\xE5\xBE\x81", MAC_BLACK, MAC_WHITE); /* 主机生命体征 */
    draw_str_bg(28, 228 + y_off, 36, 16, 16, "CPU", MAC_BLACK, MAC_WHITE);
    draw_utf8_16(28, 254 + y_off, "\xE5\x86\x85\xE5\xAD\x98", MAC_BLACK, MAC_WHITE); /* 内存 */
}

static void audio_draw_spectrum(uint8_t force_bg)
{
    static uint8_t s_aud_drawn_bricks[16];
    static int8_t  s_aud_drawn_capy[16];
    const int16_t sw = 288, sh = 76;
    uint8_t idx, dirty = force_bg;

    for (idx = 0U; idx < 16U; idx++)
    {
        uint8_t nb = (uint8_t)(s_aud_lvl[idx] / 4U);
        int16_t py = 74 - (s_aud_peak_q4[idx] >> 4) - 2;
        if (nb > 15U) nb = 15U;
        if (py < 0) py = 0;
        if (py > 72) py = 72;
        if (nb != s_aud_drawn_bricks[idx] || (int8_t)py != s_aud_drawn_capy[idx])
            dirty = 1U;
    }
    if (!dirty) return;

    patch_fill(s_spec_buf, sw, sh, 0, 0, sw - 1, sh - 1, MAC_WHITE);
    patch_fill(s_spec_buf, sw, sh, 0, 74, sw - 1, 74, MAC_BLACK);
    for (idx = 0U; idx < 16U; idx++)
    {
        uint8_t n_bricks = (uint8_t)(s_aud_lvl[idx] / 4U);
        uint8_t b;
        int16_t bx = (int16_t)(idx * 18U);
        int16_t py = 74 - (s_aud_peak_q4[idx] >> 4) - 2;
        if (n_bricks > 15U) n_bricks = 15U;
        if (py < 0) py = 0;
        if (py > 72) py = 72;
        for (b = 0U; b < n_bricks; b++)
        {
            int16_t by = 74 - (int16_t)((b + 1U) * 4U);
            uint16_t bcol = (b < 9U) ? MAC_GRID : MAC_MUTED;
            patch_fill(s_spec_buf, sw, sh, bx, by, bx + 13, by + 2, bcol);
        }
        patch_fill(s_spec_buf, sw, sh, bx, py, bx + 13, py + 1, MAC_BLACK);
        s_aud_drawn_bricks[idx] = n_bricks;
        s_aud_drawn_capy[idx] = (int8_t)py;
    }

    if (force_bg)
    {
        g_aud_spec_dirty = 0U;
        memcpy(s_comp_buf, s_spec_buf, (size_t)sw * (size_t)sh * 2U);
        mac_blit_buf_with_sprite(28U, 138U, (uint16_t)sw, (uint16_t)sh);
    }
    else
    {
        g_aud_spec_dirty = 1U;
    }
}

static void audio_step_physics(void)
{
    uint8_t i;
    for (i = 0U; i < 16U; i++)
    {
        int16_t bar_q4 = (int16_t)s_aud_lvl[i] * 16;
        int16_t delta = (int16_t)s_aud_lvl[i] - (int16_t)s_aud_prev_bar[i];
        s_aud_prev_bar[i] = s_aud_lvl[i];
        if (bar_q4 + 32 >= s_aud_peak_q4[i])
        {
            s_aud_peak_q4[i] = bar_q4 + 32;
            if (delta >= 4)
            {
                int16_t v = (int16_t)(24 + delta * 3);
                if (v > 64) v = 64;
                s_aud_vel_q4[i] = v;
            }
            else if (delta > 0)
            {
                s_aud_vel_q4[i] = 10;
            }
        }
        s_aud_peak_q4[i] += s_aud_vel_q4[i];
        s_aud_vel_q4[i] -= 5;
        if (s_aud_peak_q4[i] < bar_q4 + 32)
        {
            s_aud_peak_q4[i] = bar_q4 + 32;
            s_aud_vel_q4[i] = 0;
        }
        if (s_aud_peak_q4[i] > 1120) s_aud_peak_q4[i] = 1120;
    }
    audio_draw_spectrum(0U);
}

static void draw_chrome(void)
{
    uint16_t y, i;
    uint16_t rb[6] = { MAC_GREEN, MAC_YELLOW, MAC_ORANGE, MAC_RED, MAC_PURPLE, MAC_BLUE };
    const char *title = "\xE9\xBA\xA6\xE9\x87\x91\xE5\xA1\x94\xE5\xB0\x8F\xE5\xB1\x8F"; /* 麦金塔小屏 */

    lcd_fill(0, 0, 799, 479, MAC_PLATINUM);
    lcd_draw_rectangle(0, 0, 799, 479, MAC_BLACK);
    lcd_draw_rectangle(1, 1, 798, 478, MAC_BLACK);

    for (y = 5; y < 30; y += 4)
    {
        lcd_draw_line(10, y, 789, y, MAC_BLACK);
    }
    lcd_fill(10, 9, 23, 22, MAC_PLATINUM);
    lcd_fill(12, 11, 21, 20, MAC_WHITE);
    lcd_draw_rectangle(12, 11, 21, 20, MAC_BLACK);

    lcd_fill(340, 3, 459, 28, MAC_PLATINUM);
    draw_utf8_16(360, 8, title, MAC_BLACK, MAC_PLATINUM);

    draw_page_pills(g_page);
    draw_usb_led(g_usb_conn_state, g_state.has_data);

    lcd_draw_line(0, 32, 799, 32, MAC_BLACK);
    for (i = 0; i < 6; i++)
    {
        uint16_t sx = 2 + i * 133;
        lcd_fill(sx, 33, sx + 132, 36, rb[i]);
    }
    lcd_draw_line(0, 37, 799, 37, MAC_BLACK);

    /* Unified Left Stage Static Frame */
    draw_mac_card_frame(14, 48, 312, 416);
    draw_utf8_16(28, 56, "\xE5\x8C\x97\xE4\xBA\xAC\xE6\x97\xB6\xE9\x97\xB4", MAC_MUTED, MAC_WHITE); /* 北京时间 */
    draw_left_static_body(g_aud_yoff);
    lcd_fill(26, 418, 313, 450, MAC_BEIGE);
    lcd_draw_rectangle(26, 418, 313, 450, MAC_BLACK);
}

static void fmt_kbps(char *buf, const char *lbl, int kbps)
{
    if (kbps >= 1024)
        sprintf(buf, "%s %d.%dM/s", lbl, kbps / 1024, (kbps % 1024) * 10 / 1024);
    else
        sprintf(buf, "%s %dK/s", lbl, kbps);
}

static void update_left_column(uint8_t force)
{
    char buf[64];
    int16_t y_off = g_aud_yoff;

    if (force || strcmp(g_state.time_str, g_prev.time_str) != 0)
    {
        draw_str_bg(28, 76, 210, 32, 32, g_state.time_str, MAC_BLACK, MAC_WHITE);
    }
    if (force || strcmp(g_state.date_str, g_prev.date_str) != 0 || strcmp(g_state.weekday, g_prev.weekday) != 0)
    {
        lcd_fill(28, 114, 248, 134, MAC_WHITE);
        sprintf(buf, "%s  %s", g_state.date_str, g_state.weekday);
        draw_utf8_16(28, 114, buf, MAC_MUTED, MAC_WHITE);
    }
    if (force || strcmp(g_state.weather_cond, g_prev.weather_cond) != 0 ||
        strcmp(g_state.weather_temp, g_prev.weather_temp) != 0 ||
        strcmp(g_state.weather_min, g_prev.weather_min) != 0 ||
        strcmp(g_state.weather_max, g_prev.weather_max) != 0)
    {
        lcd_fill(28, 171 + y_off, 311, 195 + y_off, MAC_TRACK);
        draw_weather_icon(30, 177 + y_off, g_state.weather_cond, 1);
        sprintf(buf, "\xE6\xB1\x9F\xE5\xAE\x81: %s %sC (%s~%sC)",
            g_state.weather_cond, g_state.weather_temp, g_state.weather_min, g_state.weather_max);
        draw_utf8_16(46, 175 + y_off, buf, MAC_BLACK, MAC_TRACK);
    }

    /* Host Vitals: USB status */
    if (force || g_state.has_data != g_prev.has_data)
    {
        lcd_fill(244, 205 + y_off, 316, 223 + y_off, MAC_WHITE);
        draw_utf8_16(246, 205 + y_off,
            g_state.has_data ? "USB \xE5\x9C\xA8\xE7\xBA\xBF" : "USB \xE7\xAD\x89\xE5\xBE\x85",
            g_state.has_data ? MAC_GEMINI : MAC_MUTED, MAC_WHITE);
    }

    /* CPU (Compact Synth Fader - Pulse Orange) */
    if (force || g_state.cpu_pct != g_prev.cpu_pct || g_state.cpu_temp != g_prev.cpu_temp)
    {
        draw_synth_fader(78, 227 + y_off, 140, 18, g_state.cpu_pct, MAC_CPU_ORANGE, 6);
        lcd_fill(224, 227 + y_off, 318, 245 + y_off, MAC_WHITE);
        if (g_state.cpu_temp > 0) sprintf(buf, "%d%% %dC", g_state.cpu_pct, g_state.cpu_temp);
        else sprintf(buf, "%d%%", g_state.cpu_pct);
        draw_str_bg(226, 229 + y_off, 90, 12, 12, buf, MAC_BLACK, MAC_WHITE);
    }

    /* RAM (Compact Synth Fader - Electric Cyan) */
    if (force || g_state.ram_pct != g_prev.ram_pct || g_state.mem_used_t != g_prev.mem_used_t)
    {
        draw_synth_fader(78, 253 + y_off, 140, 18, g_state.ram_pct, MAC_RAM_CYAN, 6);
        lcd_fill(224, 253 + y_off, 318, 271 + y_off, MAC_WHITE);
        sprintf(buf, "%d%% %d.%dG", g_state.ram_pct, g_state.mem_used_t / 10, g_state.mem_used_t % 10);
        draw_str_bg(226, 255 + y_off, 90, 12, 12, buf, MAC_BLACK, MAC_WHITE);
    }

    /* Net RX / TX */
    if (force || g_state.rx_kbps != g_prev.rx_kbps || g_state.tx_kbps != g_prev.tx_kbps)
    {
        lcd_fill(26, 280 + y_off, 318, 298 + y_off, MAC_WHITE);
        fmt_kbps(buf, "\xE4\xB8\x8B\xE8\xBD\xBD", g_state.rx_kbps);
        draw_utf8_16(28, 282 + y_off, buf, MAC_BLACK, MAC_WHITE);

        fmt_kbps(buf, "\xE4\xB8\x8A\xE4\xBC\xA0", g_state.tx_kbps);
        draw_utf8_16(182, 282 + y_off, buf, MAC_MUTED, MAC_WHITE);
    }

    /* Proxy & Uptime */
    if (force || g_state.proxy_ms != g_prev.proxy_ms || (g_state.uptime_min / 1) != (g_prev.uptime_min / 1))
    {
        int days = g_state.uptime_min / 1440;
        int hrs = (g_state.uptime_min % 1440) / 60;
        int mins = g_state.uptime_min % 60;
        lcd_fill(30, 422, 309, 446, MAC_BEIGE);
        {
            char pstr[16], ustr[16];
            if (g_state.proxy_ms >= 0) sprintf(pstr, "%dms", g_state.proxy_ms);
            else strcpy(pstr, "\xE7\xA6\xBB\xE7\xBA\xBF");
            if (days > 0) sprintf(ustr, "%dd%dh", days, hrs);
            else sprintf(ustr, "%dh%dm", hrs, mins);
            sprintf(buf, "\xE4\xBB\xA3\xE7\x90\x86 10808: %s  \xE8\xBF\x90\xE8\xA1\x8C %s", pstr, ustr);
        }
        draw_utf8_16(36, 426, buf, MAC_BLACK, MAC_BEIGE);
    }
}

static void audio_set_mode(uint8_t on)
{
    if (g_audio_on == on) return;
    g_audio_on = on;
    g_aud_yoff_tgt = on ? 46 : 0;
    if (!on)
    {
        memset(s_aud_lvl, 0, sizeof(s_aud_lvl));
        memset(s_aud_prev_bar, 0, sizeof(s_aud_prev_bar));
        memset(s_aud_peak_q4, 0, sizeof(s_aud_peak_q4));
        memset(s_aud_vel_q4, 0, sizeof(s_aud_vel_q4));
    }
    if (g_mac.zone == 0U && on && !g_mac.jumping && !g_mac.sliding)
    {
        int col = ((int)g_mac.x - 8) / 18;
        if (col < 3) col = 3;
        if (col > 13) col = 13;
        g_mac.spec_col = (uint8_t)col;
        if (g_mac.plat != 0U)
        {
            g_mac.t_plat = 0U;
            g_mac.pause_ms = 0U;
        }
        else
        {
            g_mac.tx = (int16_t)(28 + col * 18 - 11);
            g_mac.idle_beh = 3U;
            g_mac.pause_ms = 9500U + (mac_rand() % 2000U);
        }
        g_mac.hesitate = 0U;
    }
}

static void audio_step_shift(void)
{
    int16_t prev = g_aud_yoff;
    int16_t diff = g_aud_yoff_tgt - prev;
    int16_t step, next;
    uint8_t hid_mac = 0U;

    if (diff == 0) return;
    mac_glitch_step(2U, 0U, 0, 0);
    s_exit_glitch_ms = 0U;
    step = (diff > 0) ? ((diff + 1) / 2 + 1) : ((diff - 1) / 2 - 1);
    if (step > 12) step = 12;
    if (step < -12) step = -12;
    next = prev + step;
    if ((diff > 0 && next > g_aud_yoff_tgt) || (diff < 0 && next < g_aud_yoff_tgt))
        next = g_aud_yoff_tgt;

    if (g_mac.drew_once && (g_mac.zone == 0U || s_saved_x < 330))
    {
        mac_hide_and_restore();
        g_mac.drew_once = 0U;
        hid_mac = 1U;
    }

    g_aud_yoff = next;
    {
        static const int16_t yt[5] = { 168, 205, 225, 251, 280 };
        static const int16_t yb[5] = { 199, 222, 248, 274, 299 };
        uint8_t k;
        for (k = 0U; k < 5U; k++)
        {
            uint16_t x1 = (k == 0U) ? 315U : 318U;
            if (next > prev) lcd_fill(24, (uint16_t)(yt[k] + prev), x1, (uint16_t)(yt[k] + next - 1), MAC_WHITE);
            else lcd_fill(24, (uint16_t)(yb[k] + next), x1, (uint16_t)(yb[k] + prev), MAC_WHITE);
        }
        if (next <= prev && next == 0) lcd_fill(24, 136, 315, 167, MAC_WHITE);
    }

    draw_left_static_body(next);
    update_left_column(1U);
    if (g_audio_on && next == 46) audio_draw_spectrum(1U);

    if (hid_mac)
    {
        if (g_mac.zone == 0U)
        {
            if (!g_mac.jumping && !g_mac.sliding)
            {
                g_mac.y = mac_plat_y(g_mac.plat);
                g_mac.ty = g_mac.y;
            }
            else
            {
                g_mac.ty = mac_plat_y(g_mac.t_plat);
            }
        }
        mac_capture_bg(g_mac.x, g_mac.y);
        {
            uint32_t dtick = g_mac.anim_tick / 3U;
            int dram = (g_state.ram_pct > 0) ? g_state.ram_pct : 38;
            uint8_t dmv = (g_mac.jumping || g_mac.sliding) ? 1U : 0U;
            uint8_t dpose = mac_current_pose();
            mac_draw_composited(g_mac.x, g_mac.y, dtick, dram, dmv, dpose);
            s_drawn_x = g_mac.x; s_drawn_y = g_mac.y;
            s_drawn_tick = dtick; s_drawn_ram = dram;
            s_drawn_mv = dmv; s_drawn_pose = dpose;
        }
        g_mac.prev_x = g_mac.x;
        g_mac.prev_y = g_mac.y;
        g_mac.drew_once = 1U;
    }
}


static void draw_quota_card_content(uint16_t cy, uint8_t card_idx, const char *title, const char *sub,
                                    int p5, int prev_p5, int p1, const char *rst, uint16_t col,
                                    int prev_p1, uint8_t draw_static)
{
    char buf[32];
    int cur[2]  = { p5, p1 };
    int prev[2] = { prev_p5, prev_p1 };
    uint8_t r;

    if (draw_static)
    {
        draw_utf8_16(354, cy + 10, title, MAC_BLACK, MAC_WHITE);
        draw_utf8_16(354, cy + 34, sub, MAC_MUTED, MAC_WHITE);
        draw_utf8_16(354, cy + 62, "5\xE5\xB0\x8F\xE6\x97\xB6", MAC_BLACK, MAC_WHITE);
        draw_utf8_16(354, cy + 94, "1\xE5\x91\xA8", MAC_BLACK, MAC_WHITE);
    }
    lcd_fill(660, cy + 10, 774, cy + 28, MAC_WHITE);
    sprintf(buf, "\xE9\x87\x8D\xE7\xBD\xAE %s", rst);
    draw_utf8_16(774 - measure_utf8_16_width(buf), cy + 10, buf, MAC_MUTED, MAC_WHITE);

    for (r = 0U; r < 2U; r++)
    {
        uint8_t held = (g_mac.zone == 1 && !g_mac.jumping && g_mac.p1_card == card_idx && g_mac.p1_row == r);
        uint8_t sec  = (g_mac.p1_sec_active && g_mac.p1_sec_card == card_idx && g_mac.p1_sec_row == r);
        int dp = held ? g_mac.p1_slide_pct : cur[r];
        uint16_t fy = cy + (r == 0U ? 61U : 93U);

        if (!draw_static && !held && !sec && cur[r] >= 0 && prev[r] >= 0 && cur[r] != prev[r])
        {
            int d = cur[r] - prev[r];
            if (d > 40) d = 40;
            if (d < -40) d = -40;
            s_p1_bounce_d[card_idx * 2U + r] = (int8_t)d;
            s_p1_bounce_t[card_idx * 2U + r] = 20U;
        }
        if (!held)
        {
            draw_synth_fader_ex(414, fy, 304, 19, dp, quota_color(dp, col), 10, 0U, -1, 0, 1U);
            lcd_fill(732, fy + 1, 780, fy + 19, MAC_WHITE);
            if (dp >= 0) sprintf(buf, "%d%%", dp); else strcpy(buf, "--");
            draw_str_bg(734, fy + 1, 46, 16, 16, buf, MAC_BLACK, MAC_WHITE);
        }
        else
        {
            g_mac.p1_true_pct = (cur[r] >= 0) ? cur[r] : 50;
        }
    }
}

static void render_page1(uint8_t force)
{
    if (force)
    {
        draw_mac_card_frame(340, 48, 446, 416);
        lcd_draw_line(354, 185, 771, 185, MAC_GRID);
        lcd_draw_line(354, 322, 771, 322, MAC_GRID);
    }
    if (force || g_state.agy_5h != g_prev.agy_5h || g_state.agy_1w != g_prev.agy_1w || strcmp(g_state.agy_rst, g_prev.agy_rst) != 0)
        draw_quota_card_content(48, 0U, "AGY - Gemini \xE6\xA8\xA1\xE5\x9E\x8B", "Gemini 4 / Pro / Flash \xE5\x85\xB1\xE4\xBA\xAB\xE6\xB1\xA0",
            g_state.agy_5h, g_prev.agy_5h, g_state.agy_1w, g_state.agy_rst, MAC_GEMINI, g_prev.agy_1w, force);
    if (force || g_state.cdx_5h != g_prev.cdx_5h || g_state.cdx_1w != g_prev.cdx_1w || strcmp(g_state.cdx_rst, g_prev.cdx_rst) != 0)
        draw_quota_card_content(191, 1U, "Codex (GPT \xE8\xAE\xA2\xE9\x98\x85)", "ChatGPT Plus - 5\xE5\xB0\x8F\xE6\x97\xB6/1\xE5\x91\xA8\xE9\xA2\x9D\xE5\xBA\xA6",
            g_state.cdx_5h, g_prev.cdx_5h, g_state.cdx_1w, g_state.cdx_rst, MAC_CODEX, g_prev.cdx_1w, force);
    if (force || g_state.cld_5h != g_prev.cld_5h || g_state.cld_1w != g_prev.cld_1w || strcmp(g_state.cld_rst, g_prev.cld_rst) != 0)
        draw_quota_card_content(334, 2U, "Claude Code \xE8\xAE\xA2\xE9\x98\x85", "Claude Code \xE7\x8B\xAC\xE7\xAB\x8B\xE8\xAE\xA2\xE9\x98\x85",
            g_state.cld_5h, g_prev.cld_5h, g_state.cld_1w, g_state.cld_rst, MAC_CLAUDE, g_prev.cld_1w, force);
}

static void draw_spectrum_eq_strip(uint16_t *dst, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                                   const uint8_t *hist, uint16_t col, uint8_t sweep_c,
                                   uint8_t c0, uint8_t c1, uint8_t to_aux)
{
    const uint8_t cols = 24;
    const uint16_t gap_x = 3;
    const uint16_t col_w = (w - (cols - 1) * gap_x) / cols;
    const uint16_t brick_h = 4, step_y = 6;
    const uint8_t max_b = (uint8_t)(h / step_y);
    uint16_t bx0 = x + (uint16_t)c0 * (col_w + gap_x);
    uint16_t sw = (uint16_t)(c1 - c0 + 1U) * col_w + (uint16_t)(c1 - c0) * gap_x;
    uint8_t c, b;

    patch_fill(dst, (int16_t)sw, (int16_t)h, 0, 0, (int16_t)sw - 1, (int16_t)h - 1, MAC_WHITE);
    for (c = c0; c <= c1; c++)
    {
        uint8_t idx = (uint8_t)((uint16_t)c * (HIST_LEN - 1) / (cols - 1));
        uint8_t act_b = (uint8_t)((uint32_t)hist[idx] * max_b / 100U);
        int16_t rx = (int16_t)((uint16_t)(c - c0) * (col_w + gap_x));
        uint8_t swept = (c == sweep_c || c + 1 == sweep_c);
        uint8_t total_b;
        if (act_b < 1U) act_b = 1U;
        total_b = act_b + ((swept && act_b < max_b) ? 1U : 0U);
        for (b = 0; b < total_b; b++)
        {
            int16_t by_rel = (int16_t)h - (int16_t)(b + 1) * (int16_t)step_y;
            uint16_t bc = (b == act_b || (b == act_b - 1 && act_b >= 2 && !swept)) ? MAC_BLACK : col;
            patch_fill(dst, (int16_t)sw, (int16_t)h, rx, by_rel, rx + (int16_t)col_w - 1, by_rel + (int16_t)brick_h - 1, bc);
        }
    }
    if (to_aux)
    {
        g_p2_ax0 = (int16_t)bx0;
        g_p2_ax1 = (int16_t)(bx0 + sw - 1U);
        g_p2_aux_ready = 1U;
    }
    else
    {
        mac_blit_buf_with_sprite(bx0, y, sw, h);
    }
}

static void draw_spectrum_eq(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint8_t *hist, uint16_t col, uint8_t sweep_c, uint8_t prev_sweep_c, uint8_t only_sweep)
{
    const uint8_t cols = 24;
    const uint16_t gap_x = 3;
    const uint16_t col_w = (w - (cols - 1) * gap_x) / cols;
    const uint16_t brick_h = 4, step_y = 6;
    const uint8_t max_b = (uint8_t)(h / step_y);
    uint8_t c, b;

    if (!only_sweep)
    {
        uint16_t bh = h + 1U;
        patch_fill(s_comp_buf, (int16_t)w, (int16_t)bh, 0, 0, (int16_t)w - 1, (int16_t)h - 1, MAC_WHITE);
        patch_fill(s_comp_buf, (int16_t)w, (int16_t)bh, 0, (int16_t)h, (int16_t)w - 1, (int16_t)h, MAC_BLACK);
        for (c = 0; c < cols; c++)
        {
            uint8_t idx = (uint8_t)((uint16_t)c * (HIST_LEN - 1) / (cols - 1));
            uint8_t act_b = (uint8_t)((uint32_t)hist[idx] * max_b / 100U);
            int16_t rx = (int16_t)((uint16_t)c * (col_w + gap_x));
            uint8_t swept = (c == sweep_c || c + 1 == sweep_c);
            uint8_t total_b;
            if (act_b < 1) act_b = 1;
            total_b = act_b + ((swept && act_b < max_b) ? 1U : 0U);
            for (b = 0; b < total_b; b++)
            {
                int16_t by_rel = (int16_t)h - (int16_t)(b + 1) * (int16_t)step_y;
                uint16_t bc = (b == act_b || (b == act_b - 1 && act_b >= 2 && !swept)) ? MAC_BLACK : col;
                patch_fill(s_comp_buf, (int16_t)w, (int16_t)bh, rx, by_rel,
                           rx + (int16_t)col_w - 1, by_rel + (int16_t)brick_h - 1, bc);
            }
        }
        mac_blit_buf_with_sprite(x, y, w, bh);
        return;
    }

    {
        uint8_t c_min = 24U, c_max = 0U;
        uint8_t to_aux = (y == 219U && g_mac.zone == 1U && g_page == 2U && g_mac.p2_sub == 0U) ? 1U : 0U;
        for (c = 0; c < cols; c++)
        {
            if (c == sweep_c || c + 1 == sweep_c || c == prev_sweep_c || c + 1 == prev_sweep_c)
            {
                if (c < c_min) c_min = c;
                if (c > c_max) c_max = c;
            }
        }
        if (c_min >= cols) return;
        if (c_max - c_min <= 2U)
        {
            draw_spectrum_eq_strip(to_aux ? s_aux_buf : s_comp_buf, x, y, w, h, hist, col, sweep_c, c_min, c_max, to_aux);
        }
        else
        {
            /* Sweep wraparound: draw right & left clusters in 2 clean strips */
            draw_spectrum_eq_strip(s_comp_buf, x, y, w, h, hist, col, sweep_c, 0U, 1U, 0U);
            draw_spectrum_eq_strip(s_comp_buf, x, y, w, h, hist, col, sweep_c, 22U, 23U, 0U);
        }
    }
}


static void render_page2(uint8_t force)
{
    static int s_rx_peak = 0;
    static uint8_t s_p2_cpu_hist[HIST_LEN];
    static uint8_t s_p2_ram_hist[HIST_LEN];
    static uint8_t s_p2_hist_ok = 0U;
    char buf[64];
    if (force) s_p2_hist_ok = 0U;
    if (force)
    {
        /* Unified Dual-Pane Right Console (aligns symmetrically with Left 14,48,312,416) */
        draw_mac_card_frame(340, 48, 446, 416);

        draw_utf8_16(354, 56, "CPU 60\xE7\xA7\x92\xE5\xAE\x9E\xE6\x97\xB6\xE9\xA2\x91\xE8\xB0\xB1", MAC_BLACK, MAC_WHITE);
        lcd_draw_line(354, 185, 771, 185, MAC_GRID);

        draw_utf8_16(354, 193, "\xE5\x86\x85\xE5\xAD\x98 60\xE7\xA7\x92\xE5\xAE\x9E\xE6\x97\xB6\xE9\xA2\x91\xE8\xB0\xB1", MAC_BLACK, MAC_WHITE);
        lcd_draw_line(354, 322, 771, 322, MAC_GRID);
        lcd_draw_line(562, 332, 562, 452, MAC_GRID);

        /* Band 3 Left: Monochrome Net Dual-Polarity Oscilloscope */
        draw_utf8_16(354, 330, "\xE5\xAE\x9E\xE6\x97\xB6\xE7\xBD\x91\xE7\xBB\x9C\xE5\x90\x9E\xE5\x90\x90", MAC_BLACK, MAC_WHITE);
        lcd_fill(354, 445, 358, 449, MAC_BLACK);
        draw_str_bg(362, 442, 16, 12, 12, "RX", MAC_BLACK, MAC_WHITE);
        lcd_fill(386, 445, 390, 449, MAC_MUTED);
        draw_str_bg(394, 442, 16, 12, 12, "TX", MAC_MUTED, MAC_WHITE);

        /* Band 3 Right: Braun Strip-Recorder Sentinel */
        draw_utf8_16(572, 330, "\xE7\xBD\x91\xE7\xBB\x9C\xE5\x93\xA8\xE5\x85\xB5 & \xE8\xBF\x90\xE8\xA1\x8C", MAC_BLACK, MAC_WHITE);
        draw_utf8_16(572, 354, "\xE4\xBB\xA3\xE7\x90\x86 10808", MAC_MUTED, MAC_WHITE);
        draw_str_bg(572, 421, 28, 12, 12, "PING", MAC_MUTED, MAC_WHITE);
        lcd_draw_line(572, 437, 771, 437, MAC_GRID);
        p2_draw_clock_icon(572, 441, 0);
        draw_utf8_16(591, 441, "\xE5\xBC\x80\xE6\x9C\xBA\xE6\x97\xB6\xE9\x95\xBF", MAC_MUTED, MAC_WHITE);
    }

    if (force || g_state.cpu_pct != g_prev.cpu_pct || g_state.cpu_temp != g_prev.cpu_temp)
    {
        lcd_fill(600, 56, 772, 74, MAC_WHITE);
        if (g_state.cpu_temp > 0) sprintf(buf, "%d%% (%dC)", g_state.cpu_pct, g_state.cpu_temp);
        else sprintf(buf, "%d%%", g_state.cpu_pct);
        draw_str_bg(772 - (uint16_t)strlen(buf) * 8, 58, 120, 12, 12, buf, MAC_CPU_ORANGE, MAC_WHITE);
    }
    if (force || (g_hist_count > 0 && (!s_p2_hist_ok || memcmp(g_cpu_hist, s_p2_cpu_hist, HIST_LEN) != 0)))
    {
        draw_spectrum_eq(354, 82, 418, 90, g_cpu_hist, MAC_CPU_ORANGE, g_sweep_col, g_sweep_col, 0);
        memcpy(s_p2_cpu_hist, g_cpu_hist, HIST_LEN);
    }

    if (force || g_state.ram_pct != g_prev.ram_pct || g_state.mem_used_t != g_prev.mem_used_t)
    {
        lcd_fill(556, 193, 772, 211, MAC_WHITE);
        sprintf(buf, "%d%%  \xE5\xB7\xB2\xE7\x94\xA8 %d.%d/%d.%dG",
            g_state.ram_pct, g_state.mem_used_t / 10, g_state.mem_used_t % 10,
            g_state.mem_tot_t / 10, g_state.mem_tot_t % 10);
        draw_utf8_16(772 - measure_utf8_16_width(buf), 193, buf, MAC_RAM_CYAN, MAC_WHITE);
    }
    if (force || (g_hist_count > 0 && (!s_p2_hist_ok || memcmp(g_ram_hist, s_p2_ram_hist, HIST_LEN) != 0)))
    {
        draw_spectrum_eq(354, 219, 418, 90, g_ram_hist, MAC_RAM_CYAN, g_sweep_col, g_sweep_col, 0);
        memcpy(s_p2_ram_hist, g_ram_hist, HIST_LEN);
    }
    if (g_hist_count > 0) s_p2_hist_ok = 1U;

    if (force || g_state.rx_kbps != g_prev.rx_kbps || g_state.tx_kbps != g_prev.tx_kbps)
    {
        if (g_state.rx_kbps > s_rx_peak) s_rx_peak = g_state.rx_kbps;
        lcd_fill(354, 354, 553, 371, MAC_WHITE);
        fmt_kbps(buf, "\xE4\xB8\x8B\xE8\xBD\xBD", g_state.rx_kbps);
        draw_utf8_16(354, 354, buf, MAC_BLACK, MAC_WHITE);

        fmt_kbps(buf, "\xE4\xB8\x8A\xE4\xBC\xA0", g_state.tx_kbps);
        draw_utf8_16(553 - measure_utf8_16_width(buf), 354, buf, MAC_MUTED, MAC_WHITE);

        lcd_fill(468, 442, 553, 455, MAC_WHITE);
        if (s_rx_peak >= 1024)
            sprintf(buf, "PK %d.%dM", s_rx_peak / 1024, (s_rx_peak % 1024) * 10 / 1024);
        else
            sprintf(buf, "PK %dK", s_rx_peak);
        draw_str_bg(553 - (uint16_t)strlen(buf) * 6, 442, 84, 12, 12, buf, MAC_MUTED, MAC_WHITE);
    }

    if (force || g_state.proxy_ms != g_prev.proxy_ms)
    {
        uint8_t off = (g_state.proxy_ms < 0) ? 1U : 0U;
        uint8_t warn = (!off && g_state.proxy_ms >= 200) ? 1U : 0U;
        uint16_t bar_col = off ? MAC_RED : (warn ? MAC_SUN_GOLD : MAC_BLACK);
        uint16_t pill_bg = off ? MAC_RED : (warn ? MAC_SUN_GOLD : MAC_BLACK);
        uint16_t pill_fg = warn ? MAC_BLACK : MAC_WHITE;
        const char *pill_txt = off ? "DOWN" : (warn ? "WARN" : "LIVE");
        const char *grade = off ? "OFF " : ((g_state.proxy_ms < 80) ? "FAST" : (warn ? "SLOW" : "GOOD"));

        lcd_fill(736, 331, 771, 344, pill_bg);
        lcd_draw_rectangle(736, 331, 771, 344, MAC_BLACK);
        draw_str_bg(742, 332, 28, 12, 12, pill_txt, pill_fg, pill_bg);

        lcd_fill(680, 354, 771, 371, MAC_WHITE);
        if (!off) sprintf(buf, "%dms", g_state.proxy_ms);
        else strcpy(buf, "\xE7\xA6\xBB\xE7\xBA\xBF");
        draw_utf8_16(771 - measure_utf8_16_width(buf), 354, buf, off ? MAC_RED : MAC_BLACK, MAC_WHITE);

        p2_draw_ping_bars(g_state.proxy_ms, bar_col);
        lcd_fill(736, 421, 772, 433, MAC_WHITE);
        draw_str_bg(745, 421, 28, 12, 12, grade, off ? MAC_RED : (warn ? MAC_BLACK : MAC_MUTED), MAC_WHITE);
    }

    if (force || g_state.uptime_min != g_prev.uptime_min)
    {
        int days = g_state.uptime_min / 1440;
        int hrs = (g_state.uptime_min % 1440) / 60;
        int mins = g_state.uptime_min % 60;
        if (!force && !(g_mac.zone == 1 && g_page == 2 && !g_mac.jumping && g_mac.p2_sub == 2))
            p2_draw_clock_icon(572, 441, (uint8_t)((g_state.uptime_min % 3) + 1));
        lcd_fill(668, 441, 771, 457, MAC_WHITE);
        if (days > 0) sprintf(buf, "%d\xE5\xA4\xA9%d\xE5\xB0\x8F\xE6\x97\xB6", days, hrs);
        else sprintf(buf, "%d\xE6\x97\xB6%d\xE5\x88\x86", hrs, mins);
        draw_utf8_16(771 - measure_utf8_16_width(buf), 441, buf, MAC_BLACK, MAC_WHITE);
    }

    if (force)
    {
        p2_animate_hw_instruments(1);
    }
}


static uint16_t sand_color(int t, int is_cur)
{
    if (is_cur || t >= 13) return MAC_SAND_HI;
    if (t >= 9) return MAC_SAND_MD;
    return MAC_SAND_LO;
}

static void render_page3(uint8_t force)
{
    char buf[48];
    int i;
    int cur_h = atoi(g_state.time_str);
    int cur_idx = cur_h / 2;

    if (!force && strcmp(g_state.weather_temp, g_prev.weather_temp) == 0 &&
        memcmp(g_state.hourly12, g_prev.hourly12, sizeof(g_state.hourly12)) == 0)
        return;

    if (force)
    {
        /* Unified Dual-Pane Page 3 Console (aligns symmetrically with P1 & P2 & Left 14,48,312,416) */
        draw_mac_card_frame(340, 48, 446, 416);
        lcd_draw_line(354, 260, 771, 260, MAC_GRID);
    }
    else
    {
        lcd_fill(352, 54, 774, 250, MAC_WHITE);
        lcd_fill(352, 272, 774, 456, MAC_WHITE);
    }
    draw_utf8_16(354, 58, "\xE6\xB1\x9F\xE5\xAE\x81\xE4\xBB\x8A\xE6\x97\xA5 \xE9\x80\x90\xE6\x97\xB6\xE6\xB0\x94\xE6\xB8\xA9\xE9\x9F\xB3\xE5\xBA\x8F\xE5\x99\xA8", MAC_BLACK, MAC_WHITE); /* 江宁今日 逐时气温音序器 */
    sprintf(buf, "\xE6\x9C\x80\xE9\xAB\x98 %sC / \xE6\x9C\x80\xE4\xBD\x8E %sC", g_state.weather_max, g_state.weather_min);
    draw_utf8_16(772 - measure_utf8_16_width(buf), 58, buf, MAC_MUTED, MAC_WHITE);

    lcd_draw_line(356, 224, 770, 224, MAC_BLACK);

    for (i = 0; i < 12; i++)
    {
        mac_draw_p3_step_col((uint8_t)i, 0U);
        sprintf(buf, "%02d", i * 2);
        draw_str_bg(362 + (uint16_t)i * 34 + 5, 229, 18, 12, 12, buf, i == cur_idx ? MAC_BLACK : MAC_MUTED, MAC_WHITE);
    }

    /* Bottom Half: Current Weather Left (2x Pixel Icon) + 2x3 Future Forecast Right */
    draw_utf8_16(354, 276, "\xE5\xAE\x9E\xE6\x97\xB6\xE5\xA4\xA9\xE6\xB0\x94\xE4\xB8\x8E\xE6\x9C\xAA\xE6\x9D\xA5\xE9\xA2\x84\xE6\x8A\xA5", MAC_BLACK, MAC_WHITE);

    lcd_fill(356, 314, 359, 448, MAC_SAND_ACC);
    sprintf(buf, "\xE5\xBD\x93\xE5\x89\x8D - %02d:00", cur_h);
    draw_utf8_16(368, 314, buf, MAC_MUTED, MAC_WHITE);
    sprintf(buf, "%sC", g_state.weather_temp);
    draw_str_bg(368, 340, 68, 24, 24, buf, MAC_BLACK, MAC_WHITE);
    draw_weather_icon(438, 338, g_state.weather_cond, 2);
    draw_utf8_16(468, 344, g_state.weather_cond, MAC_BLACK, MAC_WHITE);
    lcd_draw_line(368, 380, 524, 380, MAC_GRID);
    sprintf(buf, "\xE4\xBD\x93\xE6\x84\x9F\xE6\xB8\xA9\xE5\xBA\xA6: %dC", g_state.app_c);
    draw_utf8_16(368, 390, buf, MAC_BLACK, MAC_WHITE);
    sprintf(buf, "\xE7\x9B\xB8\xE5\xAF\xB9\xE6\xB9\xBF\xE5\xBA\xA6: %d%%", g_state.hum_pct);
    draw_utf8_16(368, 412, buf, MAC_BLACK, MAC_WHITE);
    sprintf(buf, "\xE9\xA3\x8E\xE9\x80\x9F %dkm/h  \xE9\x99\x8D\xE6\xB0\xB4 %d%%", g_state.wind_kmh, g_state.precip_pct);
    draw_utf8_16(368, 434, buf, MAC_MUTED, MAC_WHITE);

    lcd_draw_line(536, 312, 536, 448, MAC_GRID);
    for (i = 0; i < 6; i++)
    {
        uint16_t sx = 550 + (uint16_t)(i % 2) * 116;
        uint16_t sy = 314 + (uint16_t)(i / 2) * 48;
        lcd_fill(sx, sy + 2, sx + 1, sy + 35, MAC_GRID);
        sprintf(buf, "%s\xE6\x97\xB6", g_state.slots[i].hour);
        draw_utf8_16(sx + 6, sy, buf, MAC_MUTED, MAC_WHITE);
        sprintf(buf, "%dC", g_state.slots[i].temp);
        draw_str_bg(sx + 64, sy, 36, 16, 16, buf, MAC_BLACK, MAC_WHITE);
        draw_weather_icon_ex(sx + 6, sy + 20, g_state.slots[i].cond, 1, mac_is_hour_night(atoi(g_state.slots[i].hour)));
        draw_utf8_16(sx + 22, sy + 18, g_state.slots[i].cond, MAC_BLACK, MAC_WHITE);
        if (i / 2 < 2) lcd_draw_line(sx, sy + 42, sx + 104, sy + 42, MAC_GRID);
    }
}


static uint8_t mac_ui_will_overlap(void)
{
    int16_t y_off = g_aud_yoff;
    if (!g_mac.drew_once || s_saved_w == 0) return 0;
    if (strcmp(g_state.time_str, g_prev.time_str) != 0 && mac_overlaps_box(28, 76, 238, 108)) return 1;
    if ((strcmp(g_state.date_str, g_prev.date_str) != 0 || strcmp(g_state.weekday, g_prev.weekday) != 0) &&
        mac_overlaps_box(28, 114, 248, 134)) return 1;
    if ((strcmp(g_state.weather_cond, g_prev.weather_cond) != 0 ||
         strcmp(g_state.weather_temp, g_prev.weather_temp) != 0 ||
         strcmp(g_state.weather_min, g_prev.weather_min) != 0 ||
         strcmp(g_state.weather_max, g_prev.weather_max) != 0) &&
        mac_overlaps_box(24, 168 + y_off, 315, 198 + y_off)) return 1;
    if (g_state.has_data != g_prev.has_data && mac_overlaps_box(244, 205 + y_off, 316, 223 + y_off)) return 1;
    if ((g_state.cpu_pct != g_prev.cpu_pct || g_state.cpu_temp != g_prev.cpu_temp) &&
        mac_overlaps_box(78, 227 + y_off, 318, 245 + y_off)) return 1;
    if ((g_state.ram_pct != g_prev.ram_pct || g_state.mem_used_t != g_prev.mem_used_t) &&
        mac_overlaps_box(78, 253 + y_off, 318, 271 + y_off)) return 1;
    if ((g_state.rx_kbps != g_prev.rx_kbps || g_state.tx_kbps != g_prev.tx_kbps) &&
        mac_overlaps_box(26, 280 + y_off, 318, 298 + y_off)) return 1;
    if ((g_state.proxy_ms != g_prev.proxy_ms || g_state.uptime_min != g_prev.uptime_min) &&
        mac_overlaps_box(30, 422, 309, 446)) return 1;
    if (s_saved_x + (int16_t)s_saved_w >= 336)
    {
        if (g_page == 1 && (g_state.agy_5h != g_prev.agy_5h || g_state.agy_1w != g_prev.agy_1w ||
            g_state.cdx_5h != g_prev.cdx_5h || g_state.cdx_1w != g_prev.cdx_1w ||
            g_state.cld_5h != g_prev.cld_5h || g_state.cld_1w != g_prev.cld_1w ||
            strcmp(g_state.agy_rst, g_prev.agy_rst) != 0 ||
            strcmp(g_state.cdx_rst, g_prev.cdx_rst) != 0 ||
            strcmp(g_state.cld_rst, g_prev.cld_rst) != 0)) return 1;
        if (g_page == 2)
        {
            if ((g_state.cpu_pct != g_prev.cpu_pct || g_state.cpu_temp != g_prev.cpu_temp) &&
                mac_overlaps_box(600, 56, 772, 74)) return 1;
            if ((g_state.ram_pct != g_prev.ram_pct || g_state.mem_used_t != g_prev.mem_used_t) &&
                mac_overlaps_box(556, 193, 772, 211)) return 1;
            if ((g_state.rx_kbps != g_prev.rx_kbps || g_state.tx_kbps != g_prev.tx_kbps) &&
                (mac_overlaps_box(354, 354, 553, 371) || mac_overlaps_box(468, 442, 553, 455))) return 1;
            if (g_state.proxy_ms != g_prev.proxy_ms &&
                (mac_overlaps_box(736, 331, 771, 344) || mac_overlaps_box(680, 354, 771, 371) ||
                 mac_overlaps_box(606, 421, 772, 433))) return 1;
            if (g_state.uptime_min != g_prev.uptime_min &&
                (mac_overlaps_box(572, 441, 585, 456) || mac_overlaps_box(668, 441, 771, 457))) return 1;
        }
        if (g_page == 3 && (strcmp(g_state.weather_temp, g_prev.weather_temp) != 0 ||
            memcmp(g_state.hourly12, g_prev.hourly12, sizeof(g_state.hourly12)) != 0)) return 1;
    }
    return 0;
}

static void render_dashboard(uint8_t full_init)
{
    uint8_t page_switched = (g_page != g_last_page);
    uint8_t hid_mac = 0;
    if (!full_init && !page_switched && mac_ui_will_overlap())
    {
        mac_restore_rect(g_mac.prev_x, g_mac.prev_y);
        hid_mac = 1;
    }
    if (full_init)
    {
        g_mac.drew_once = 0U;
        draw_chrome();
        pets_draw_stage(1U);
    }
    else if (page_switched)
    {
        uint8_t on_right = (g_mac.zone == 1) ||
                           (g_mac.drew_once && (s_saved_x + (int16_t)s_saved_w >= 336));
        if (on_right || mac_ui_will_overlap())
        {
            if (g_mac.drew_once)
            {
                mac_restore_rect(g_mac.prev_x, g_mac.prev_y);
            }
            g_mac.drew_once = 0;
            hid_mac = 1;
        }
        if (g_mac.zone == 1)
        {
            if (g_mac.x < 341) g_mac.x = 341;
            if (g_mac.x > 748) g_mac.x = 748;
            mac_send_to_left();
        }
        mac_on_page_switch(g_manual_switch);

        if (g_manual_switch)
        {
            animate_liquid_pill(g_last_page, g_page);
            animate_venetian_blinds();
            g_manual_switch = 0;
        }
        else
        {
            draw_page_pills(g_page);
            lcd_fill(336, 44, 792, 472, MAC_PLATINUM);
        }
    }

    if (g_state.has_data != g_prev.has_data)
    {
        draw_usb_led(g_usb_conn_state, g_state.has_data);
    }

    update_left_column(full_init);

    if (g_page == 1) render_page1(full_init || page_switched);
    else if (g_page == 2) render_page2(full_init || page_switched);
    else render_page3(full_init || page_switched);

    if (full_init || hid_mac || !g_mac.drew_once)
    {
        mac_capture_bg(g_mac.x, g_mac.y);
        if (s_saved_w > 0U && s_saved_h > 0U)
        {
            uint32_t dtick = g_mac.anim_tick / 6U;
            int dram = (g_state.ram_pct > 0) ? g_state.ram_pct : 38;
            uint8_t dmv = (g_mac.jumping || g_mac.sliding) ? 1U : 0U;
            uint8_t dpose = mac_current_pose();
            mac_draw_composited(g_mac.x, g_mac.y, dtick, dram, dmv, dpose);
            s_drawn_x = g_mac.x; s_drawn_y = g_mac.y;
            s_drawn_tick = dtick; s_drawn_ram = dram;
            s_drawn_mv = dmv; s_drawn_pose = dpose;
            g_mac.prev_x = g_mac.x;
            g_mac.prev_y = g_mac.y;
            g_mac.drew_once = 1;
        }
        else
        {
            g_mac.drew_once = 0;
        }
    }

    g_last_page = g_page;
    g_prev = g_state;
}

static void parse_quota_triplet(const char *tok, int *p5h, int *p1w, char *rst, uint16_t rst_sz)
{
    int a = -1, b = -1;
    char rbuf[24] = "--";
    if (sscanf(tok, "%d,%d,%23s", &a, &b, rbuf) >= 2)
    {
        *p5h = a; *p1w = b;
        strncpy(rst, rbuf, rst_sz - 1);
        rst[rst_sz - 1] = '\0';
    }
}


static uint8_t parse_serial_frame(char *line)
{
    char *fields[18];
    int n = 0;
    char *p = line;

    if (line[0] == 'A' && line[1] == '|')
    {
        if (line[2] == '0')
        {
            audio_set_mode(0U);
            return 0U;
        }
        if (line[2] == '1')
        {
            char *q = line + 3;
            uint8_t idx = 0U;
            if (*q == ',') q++;
            while (*q != '\0' && idx < 16U)
            {
                int val = 0;
                while (*q >= '0' && *q <= '9') { val = val * 10 + (*q - '0'); q++; }
                if (val > 15) val = 15;
                s_aud_lvl[idx++] = (uint8_t)(val * 4);
                if (*q == ',') q++;
                else break;
            }
            g_audio_last_ms = HAL_GetTick();
            if (!g_audio_on) audio_set_mode(1U);
            return 0U;
        }
        return 0U;
    }

    if (line[0] != 'S' || line[1] != '|') return 0U;
    while (p != NULL && n < 18)
    {
        fields[n++] = p;
        p = strchr(p, '|');
        if (p != NULL) { *p = '\0'; p++; }
    }
    if (n < 12) return 0U;

    strncpy(g_state.time_str, fields[1], sizeof(g_state.time_str) - 1);
    strncpy(g_state.date_str, fields[2], sizeof(g_state.date_str) - 1);
    strncpy(g_state.weekday, fields[3], sizeof(g_state.weekday) - 1);
    strncpy(g_state.weather_cond, fields[4], sizeof(g_state.weather_cond) - 1);
    strncpy(g_state.weather_temp, fields[5], sizeof(g_state.weather_temp) - 1);
    strncpy(g_state.weather_min, fields[6], sizeof(g_state.weather_min) - 1);
    strncpy(g_state.weather_max, fields[7], sizeof(g_state.weather_max) - 1);

    parse_quota_triplet(fields[8], &g_state.agy_5h, &g_state.agy_1w, g_state.agy_rst, sizeof(g_state.agy_rst));
    parse_quota_triplet(fields[9], &g_state.cdx_5h, &g_state.cdx_1w, g_state.cdx_rst, sizeof(g_state.cdx_rst));
    parse_quota_triplet(fields[10], &g_state.cld_5h, &g_state.cld_1w, g_state.cld_rst, sizeof(g_state.cld_rst));

    if (sscanf(fields[11], "%d,%d,%d,%d,%d", &g_state.cpu_pct, &g_state.ram_pct, &g_state.mem_used_t, &g_state.mem_tot_t, &g_state.cpu_temp) < 4)
        sscanf(fields[11], "%d,%d,%d", &g_state.cpu_pct, &g_state.ram_pct, &g_state.cpu_temp);

    if (n >= 13) sscanf(fields[12], "%d,%d,%d,%d", &g_state.rx_kbps, &g_state.tx_kbps, &g_state.proxy_ms, &g_state.uptime_min);
    if (n >= 14) sscanf(fields[13], "%d,%d,%d,%d", &g_state.app_c, &g_state.hum_pct, &g_state.wind_kmh, &g_state.precip_pct);
    if (n >= 15)
    {
        char *hp = fields[14];
        int hi = 0;
        while (hp && hi < 12)
        {
            g_state.hourly12[hi++] = atoi(hp);
            hp = strchr(hp, ',');
            if (hp) hp++;
        }
    }
    if (n >= 16)
    {
        char *sp = fields[15];
        int si = 0;
        while (sp && si < 6)
        {
            char *next = strchr(sp, ';');
            char *c1, *c2;
            if (next) *next++ = '\0';
            c1 = strchr(sp, ':');
            if (c1)
            {
                *c1++ = '\0';
                c2 = strchr(c1, ':');
                if (c2)
                {
                    *c2++ = '\0';
                    strncpy(g_state.slots[si].hour, sp, 5);
                    strncpy(g_state.slots[si].cond, c1, 11);
                    g_state.slots[si].temp = atoi(c2);
                }
            }
            si++;
            sp = next;
        }
    }

    if (n >= 17)
    {
        int p0, p1, p2;
        if (sscanf(fields[16], "%d,%d,%d", &p0, &p1, &p2) == 3)
        {
            g_state.pet_states[0] = (uint8_t)(p0 < 0 ? 0 : (p0 > 7 ? 7 : p0));
            g_state.pet_states[1] = (uint8_t)(p1 < 0 ? 0 : (p1 > 7 ? 7 : p1));
            g_state.pet_states[2] = (uint8_t)(p2 < 0 ? 0 : (p2 > 7 ? 7 : p2));
            pets_draw_stage(0U);
        }
    }

    /* Append CPU & RAM to 60s ring history */
    memmove(&g_cpu_hist[0], &g_cpu_hist[1], HIST_LEN - 1);
    memmove(&g_ram_hist[0], &g_ram_hist[1], HIST_LEN - 1);
    g_cpu_hist[HIST_LEN - 1] = (uint8_t)(g_state.cpu_pct < 0 ? 0 : (g_state.cpu_pct > 100 ? 100 : g_state.cpu_pct));
    g_ram_hist[HIST_LEN - 1] = (uint8_t)(g_state.ram_pct < 0 ? 0 : (g_state.ram_pct > 100 ? 100 : g_state.ram_pct));
    if (g_hist_count < HIST_LEN) g_hist_count++;

    g_state.has_data = 1;
    return 1U;
}

int main(void)
{
    HAL_Init();
    sys_stm32_clock_init(240, 2, 2, 4);
    delay_init(480);
    usart_init(115200);
    mpu_memory_protection();
    sys_cache_enable();
    __HAL_RCC_D2SRAM1_CLK_ENABLE();
    __HAL_RCC_D2SRAM2_CLK_ENABLE();
    __HAL_RCC_D2SRAM3_CLK_ENABLE();
    lcd_init();
    lcd_display_dir(1);
    touch_and_key_init();

    state_init_defaults();
    render_dashboard(1);

    USBD_Init(&g_usbd_handle, &CDC_Desc, 0);
    USBD_RegisterClass(&g_usbd_handle, USBD_CDC_CLASS);
    USBD_CDC_RegisterInterface(&g_usbd_handle, &USBD_CDC_fops);
    USBD_Start(&g_usbd_handle);

    {
        uint32_t last_auto_ms = HAL_GetTick();
        uint32_t auto_wait_ms = 16000;
        uint32_t last_sweep_ms = last_auto_ms;
        uint32_t last_pet_ms = last_auto_ms;
        uint32_t last_30_ms = last_auto_ms;
        while (1)
        {
            uint32_t now_ms = HAL_GetTick();
            uint16_t tx = 0, ty = 0;
            uint8_t evt = poll_input_event(&tx, &ty);
            if (evt == 2)
            {
                g_page = (g_page % 3) + 1;
                g_manual_switch = 1;
                render_dashboard(0);
                now_ms = HAL_GetTick();
                last_auto_ms = now_ms;
                last_sweep_ms = now_ms;
                last_30_ms = now_ms;
                auto_wait_ms = 45000;
            }
            else if (evt == 1)
            {
                if (ty < 36 && tx >= 622 && tx <= 656) g_page = 1;
                else if (ty < 36 && tx >= 657 && tx <= 690) g_page = 2;
                else if (ty < 36 && tx >= 691 && tx <= 724) g_page = 3;
                else if (tx < 400) g_page = (g_page == 1) ? 3 : (g_page - 1);
                else g_page = (g_page % 3) + 1;
                g_manual_switch = 1;
                render_dashboard(0);
                now_ms = HAL_GetTick();
                last_auto_ms = now_ms;
                last_sweep_ms = now_ms;
                last_30_ms = now_ms;
                auto_wait_ms = 45000;
            }

            if (g_last_usb_conn != g_usb_conn_state)
            {
                g_last_usb_conn = g_usb_conn_state;
                draw_usb_led(g_usb_conn_state, g_state.has_data);
            }

            if ((g_usbd_cdc_rx_sta & (1 << 15)) != 0)
            {
                uint8_t need_render = parse_serial_frame((char *)g_usbd_cdc_rx_buffer);
                g_usbd_cdc_rx_sta = 0;
                if (need_render) render_dashboard(0);
            }

            now_ms = HAL_GetTick();
            if ((uint32_t)(now_ms - last_pet_ms) >= 200U)
            {
                last_pet_ms = now_ms;
                g_pet_tick = (uint8_t)((g_pet_tick + 1U) % 60U);
                pets_draw_stage(0U);
            }

            if (g_page == 2 && (uint32_t)(now_ms - last_sweep_ms) >= 90U)
            {
                last_sweep_ms = now_ms;
                if (g_hist_count > 0)
                {
                    uint8_t prev_c = g_sweep_col;
                    g_sweep_col = (g_sweep_col + 1) % 26;
                    draw_spectrum_eq(354, 82, 418, 90, g_cpu_hist, MAC_CPU_ORANGE, g_sweep_col, prev_c, 1);
                    draw_spectrum_eq(354, 219, 418, 90, g_ram_hist, MAC_RAM_CYAN, g_sweep_col, prev_c, 1);
                }
                p2_animate_hw_instruments(0);
            }
            if ((uint32_t)(now_ms - last_30_ms) >= 30U)
            {
                uint8_t steps, s_i;
                if ((uint32_t)(now_ms - last_30_ms) >= 150U) last_30_ms = now_ms - 30U;
                steps = (uint8_t)((uint32_t)(now_ms - last_30_ms) / 30U);
                if (steps > 3U) steps = 3U;
                for (s_i = 0U; s_i < steps; s_i++)
                {
                    uint8_t is_last = (s_i == (uint8_t)(steps - 1U)) ? 1U : 0U;
                    last_30_ms += 30U;
                    if (g_audio_on && (HAL_GetTick() - g_audio_last_ms) >= 1000U)
                        audio_set_mode(0U);
                    if (g_aud_yoff != g_aud_yoff_tgt)
                        audio_step_shift();
                    if (g_audio_on && g_aud_yoff >= 46)
                        audio_step_physics();
                    mac_step_world(30U, is_last);
                }
                if (g_aud_spec_dirty)
                {
                    g_aud_spec_dirty = 0U;
                    memcpy(s_comp_buf, s_spec_buf, 288U * 76U * 2U);
                    mac_blit_buf_with_sprite(28U, 138U, 288U, 76U);
                }
                if (g_p2_aux_ready)
                {
                    g_p2_aux_ready = 0U;
                    memcpy(s_comp_buf, s_aux_buf, (size_t)(g_p2_ax1 - g_p2_ax0 + 1) * 90U * 2U);
                    mac_blit_buf_with_sprite((uint16_t)g_p2_ax0, 219U, (uint16_t)(g_p2_ax1 - g_p2_ax0 + 1), 90U);
                }
            }
            now_ms = HAL_GetTick();
            if ((uint32_t)(now_ms - last_auto_ms) >= auto_wait_ms)
            {
                uint8_t busy_anim = (g_mac.portal_st != 0U || g_mac.jumping ||
                                     (g_mac.zone == 1U && g_page == 1 && g_mac.act_style == 3U)) ? 1U : 0U;
                if (!busy_anim || (uint32_t)(now_ms - last_auto_ms) >= auto_wait_ms + 4000U)
                {
                    g_page = (g_page % 3) + 1;
                    g_manual_switch = 0;
                    render_dashboard(0);
                    last_auto_ms = HAL_GetTick();
                    last_sweep_ms = last_auto_ms;
                    last_30_ms = last_auto_ms;
                    auto_wait_ms = 16000;
                }
            }
            delay_ms(1);
        }
    }
}

