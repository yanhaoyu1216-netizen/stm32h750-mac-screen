#ifndef __TOUCH_CAP_H
#define __TOUCH_CAP_H

#include "./SYSTEM/sys/sys.h"
#include "./SYSTEM/delay/delay.h"
#include "./BSP/LCD/lcd.h"
#include <string.h>

/* Capacitive Touch Pins (ATK-MD0430 on MiniPro STM32H750):
 * CT_SCL = PB0, CT_INT = PB1, CT_SDA = PB3, CT_RST = PC5
 * KEY0   = PA1 (Active LOW)
 */
#define CT_SCL(x) HAL_GPIO_WritePin(GPIOB, GPIO_PIN_0, (x) ? GPIO_PIN_SET : GPIO_PIN_RESET)
#define CT_SDA(x) HAL_GPIO_WritePin(GPIOB, GPIO_PIN_3, (x) ? GPIO_PIN_SET : GPIO_PIN_RESET)
#define CT_RST(x) HAL_GPIO_WritePin(GPIOC, GPIO_PIN_5, (x) ? GPIO_PIN_SET : GPIO_PIN_RESET)
#define CT_READ_SDA() HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_3)

static uint8_t g_ctp_ready = 0;

static void ct_delay(void) { delay_us(2); }

static void ct_start(void)
{
    CT_SDA(1); CT_SCL(1); ct_delay();
    CT_SDA(0); ct_delay();
    CT_SCL(0); ct_delay();
}

static void ct_stop(void)
{
    CT_SDA(0); ct_delay();
    CT_SCL(1); ct_delay();
    CT_SDA(1); ct_delay();
}

static uint8_t ct_wait_ack(void)
{
    uint8_t t = 0;
    CT_SDA(1); ct_delay();
    CT_SCL(1); ct_delay();
    while (CT_READ_SDA())
    {
        if (++t > 250) { ct_stop(); return 1; }
        ct_delay();
    }
    CT_SCL(0); ct_delay();
    return 0;
}

static void ct_send_byte(uint8_t d)
{
    uint8_t i;
    for (i = 0; i < 8; i++)
    {
        CT_SDA((d & 0x80) ? 1 : 0);
        d <<= 1;
        ct_delay();
        CT_SCL(1); ct_delay();
        CT_SCL(0); ct_delay();
    }
    CT_SDA(1);
}

static uint8_t ct_read_byte(uint8_t ack)
{
    uint8_t i, r = 0;
    CT_SDA(1);
    for (i = 0; i < 8; i++)
    {
        r <<= 1;
        CT_SCL(0); ct_delay();
        CT_SCL(1); ct_delay();
        if (CT_READ_SDA()) r |= 1;
    }
    CT_SCL(0); ct_delay();
    CT_SDA(ack ? 0 : 1); ct_delay();
    CT_SCL(1); ct_delay();
    CT_SCL(0); ct_delay();
    CT_SDA(1);
    return r;
}

static uint8_t gt_wr(uint16_t reg, const uint8_t *buf, uint8_t len)
{
    uint8_t i, ret = 0;
    ct_start();
    ct_send_byte(0x28); ct_wait_ack();
    ct_send_byte(reg >> 8); ct_wait_ack();
    ct_send_byte(reg & 0xFF); ct_wait_ack();
    for (i = 0; i < len; i++)
    {
        ct_send_byte(buf[i]);
        if ((ret = ct_wait_ack()) != 0) break;
    }
    ct_stop();
    return ret;
}

static void gt_rd(uint16_t reg, uint8_t *buf, uint8_t len)
{
    uint8_t i;
    ct_start();
    ct_send_byte(0x28); ct_wait_ack();
    ct_send_byte(reg >> 8); ct_wait_ack();
    ct_send_byte(reg & 0xFF); ct_wait_ack();
    ct_start();
    ct_send_byte(0x29); ct_wait_ack();
    for (i = 0; i < len; i++) buf[i] = ct_read_byte(i == (len - 1) ? 0 : 1);
    ct_stop();
}

static void touch_and_key_init(void)
{
    GPIO_InitTypeDef gi = {0};
    uint8_t temp[5] = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();

    /* KEY0 = PA1 (active LOW) */
    gi.Pin = GPIO_PIN_1;
    gi.Mode = GPIO_MODE_INPUT;
    gi.Pull = GPIO_PULLUP;
    gi.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOA, &gi);

    /* CT_SCL (PB0) & CT_SDA (PB3) */
    gi.Pin = GPIO_PIN_0;
    gi.Mode = GPIO_MODE_OUTPUT_PP;
    gi.Pull = GPIO_PULLUP;
    gi.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    HAL_GPIO_Init(GPIOB, &gi);

    gi.Pin = GPIO_PIN_3;
    gi.Mode = GPIO_MODE_OUTPUT_OD;
    gi.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOB, &gi);
    ct_stop();

    /* CT_RST (PC5) & CT_INT (PB1) */
    gi.Pin = GPIO_PIN_5;
    gi.Mode = GPIO_MODE_OUTPUT_PP;
    gi.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOC, &gi);

    gi.Pin = GPIO_PIN_1;
    gi.Mode = GPIO_MODE_INPUT;
    gi.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOB, &gi);

    CT_RST(0); delay_ms(10);
    CT_RST(1); delay_ms(10);

    gi.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOB, &gi);
    delay_ms(80);

    gt_rd(0x8140, temp, 4);
    temp[4] = '\0';
    if (!strcmp((char *)temp, "911") || !strcmp((char *)temp, "9147") ||
        !strcmp((char *)temp, "1158") || !strcmp((char *)temp, "9271"))
    {
        uint8_t cmd = 0x02;
        gt_wr(0x8040, &cmd, 1);
        delay_ms(10);
        cmd = 0x00;
        gt_wr(0x8040, &cmd, 1);
        g_ctp_ready = 1;
    }
}

/* Returns: 0 = none, 1 = tap(tx, ty), 2 = KEY0 pressed */
static uint8_t poll_input_event(uint16_t *tx, uint16_t *ty)
{
    static uint8_t last_key0 = 1;
    static uint8_t was_down = 0;
    static uint32_t last_scan_ms = 0;
    uint32_t now = HAL_GetTick();
    uint8_t k0 = (HAL_GPIO_ReadPin(GPIOA, GPIO_PIN_1) == GPIO_PIN_RESET) ? 0 : 1;

    if (k0 == 0 && last_key0 == 1)
    {
        last_key0 = 0;
        return 2;
    }
    last_key0 = k0;

    if (!g_ctp_ready || (now - last_scan_ms) < 25) return 0;
    last_scan_ms = now;

    uint8_t sta = 0;
    gt_rd(0x814E, &sta, 1);
    if ((sta & 0x80) && (sta & 0x0F) <= 5)
    {
        uint8_t clr = 0;
        gt_wr(0x814E, &clr, 1);
    }
    if ((sta & 0x0F) > 0 && (sta & 0x0F) <= 5)
    {
        uint8_t buf[4] = {0};
        gt_rd(0x8150, buf, 4);
        uint16_t rx = ((uint16_t)buf[1] << 8) | buf[0];
        uint16_t ry = ((uint16_t)buf[3] << 8) | buf[2];
        if (lcddev.id == 0x5510 || lcddev.id == 0x9806 || lcddev.id == 0x7796)
        {
            *tx = (lcddev.width > ry) ? (lcddev.width - ry) : 0;
            *ty = rx;
        }
        else
        {
            *tx = rx;
            *ty = ry;
        }
        if (!was_down)
        {
            was_down = 1;
            return 1;
        }
    }
    else
    {
        was_down = 0;
    }
    return 0;
}

#endif
