/**
 ****************************************************************************************************
 * @file        usbd_desc.h
 * @author      正点原子团队(ALIENTEK)
 * @version     V1.0
 * @date        2023-06-12
 * @brief       USB设备描述符配置文件
 * @license     Copyright (c) 2020-2032, 广州市星翼电子科技有限公司
 ****************************************************************************************************
 * @attention
 * 
 * 实验平台:正点原子 北极星 H750开发板
 * 在线视频:www.yuanzige.com
 * 技术论坛:www.openedv.com
 * 公司网址:www.alientek.com
 * 购买地址:openedv.taobao.com
 * 
 ****************************************************************************************************
 */

#ifndef __USBD_DESC__H
#define __USBD_DESC__H

#include "usbd_def.h"

#define USB_SIZ_STRING_SERIAL 0x1AU

/* 导出USB CDC设备描述符 */
extern USBD_DescriptorsTypeDef CDC_Desc;

#endif
