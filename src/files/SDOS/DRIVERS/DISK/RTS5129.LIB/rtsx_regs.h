/* SPDX-License-Identifier: GPL-2.0-only */
/* Register definitions derived from Linux v6.12 include/linux/rtsx_usb.h.
 * Copyright(c) 2009-2013 Realtek Semiconductor Corp. All rights reserved.
 * Author: Roger Tseng <rogerable@realtek.com>
 */
#ifndef SDOS_RTSX_REGS_H
#define SDOS_RTSX_REGS_H
#define FPDCTL 0xFC00
#define HW_VERSION 0xFC01
#define CLK_DIV 0xFC03
#define SFSM_ED 0xFC04
#define SSC_DIV_N_0 0xFC07
#define SSC_CTL1 0xFC09
#define SSC_CTL2 0xFC0A
#define CFG_MODE 0xFC0E
#define SYS_DUMMY0 0xFC30
#define CD_DEGLITCH_WIDTH 0xFC20
#define CD_DEGLITCH_EN 0xFC21
#define CARD_CLK_SOURCE 0xFC2E
#define CARD_SHARE_MODE 0xFD51
#define CARD_DRIVE_SEL 0xFD52
#define CARD_STOP 0xFD53
#define CARD_OE 0xFD54
#define SD30_DRIVE_SEL 0xFD57
#define CARD_DMA1_CTL 0xFD5C
#define CARD_DATA_SOURCE 0xFD5D
#define CARD_SELECT 0xFD5E
#define CARD_PULL_CTL1 0xFD60
#define CARD_EXIST 0xFD6F
#define CARD_INT_PEND 0xFD71
#define CARD_CLK_EN 0xFD79
#define CARD_PWR_CTL 0xFD7A
#define LDO_POWER_CFG 0xFD7B
#define OCPSTAT 0xFD83
#define SD_CFG1 0xFDA0
#define SD_CFG2 0xFDA1
#define SD_STAT1 0xFDA3
#define SD_BUS_STAT 0xFDA5
#define SD_PAD_CTL 0xFDA6
#define SD_SAMPLE_POINT_CTL 0xFDA7
#define SD_PUSH_POINT_CTL 0xFDA8
#define SD_CMD0 0xFDA9
#define SD_CMD1 0xFDAA
#define SD_BYTE_CNT_L 0xFDAF
#define SD_BYTE_CNT_H 0xFDB0
#define SD_BLOCK_CNT_L 0xFDB1
#define SD_BLOCK_CNT_H 0xFDB2
#define SD_TRANSFER 0xFDB3
#define HS_VCONTROL 0xFE26
#define HS_VSTAIN 0xFE27
#define HS_VLOADM 0xFE28
#define MC_FIFO_CTL 0xFF02
#define MC_DMA_CTL 0xFF10
#define MC_DMA_TC0 0xFF11
#define MC_DMA_RST 0xFF15
#define PPBUF_BASE2 0xFA00
#define SD_CD 0x01
#define SD_WP 0x08
#define MS_XD_CD 0x06
#define SD_TRANSFER_START 0x80
#define SD_TRANSFER_END 0x40
#define SD_STAT_IDLE 0x20
#define SD_TRANSFER_ERR 0x10
#define SD_TM_CMD_RSP 0x08
#define SD_TM_AUTO_READ_3 0x05
#define SD_TM_AUTO_WRITE_3 0x01
#define SD_TM_AUTO_WRITE_2 0x0A
#define SD_TM_NORMAL_READ 0x0C
#define SD_RSP_R0 0x04
#define SD_RSP_R1 0x01
#define SD_RSP_R1B 0x09
#define SD_RSP_R2 0x02
#define SD_RSP_R3 0x05
#define SD_NO_CHECK_CRC7 0x04
#define SD_CRC7_ERR 0x80
#define SD_DATA_ERRORS 0x62
#define R1_ERRORS 0xFFF98008U
#define R1_OUT_OF_RANGE 0x80000000U
#endif
