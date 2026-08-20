#ifndef FDCANFMT_H
#define FDCANFMT_H

#include "common.h"

/*
 * 串口数据格式: FDCAN Tx/Rx FIFO element (STM32 RM0444), 小端字序
 *
 * 与 CanUart(STM32G0) 工程 MCU 端解析保持一致:
 *   - DLC 位于字节6的低4位 (ParseCanDataLen: pbuf[head+6] & 0x0F)
 *   - FDF 位于字节6的 bit5, BRS 位于 bit4
 *   - 数据段 = ceil(DLC数据长/4)*4, 不足补0
 *     (MCU: total_needed = 8 + frame_len + ((frame_len%4)?4-frame_len%4:0))
 *
 * 线上字节布局 (每个32位字小端存储, 与FDCAN message RAM一致):
 *   [0..3]   R0  小端  bit31 ESI | bit30 XTD | bit29 RTR | bit28..0 ID
 *   [4..7]   R1  小端  bit31 ANMF|bit30..24 FIDX|bit21 FDF|bit20 BRS|bit19..16 DLC|bit15..0 TS
 *   [8..]    数据段, 字节顺序存放(data[0]在前), 超出len补0
 *
 * 整帧长度 = 8 + ceil(实际数据长/4)*4
 *   经典CAN dlc<=8: 数据长 = dlc          -> 帧长 8 + 4*ceil(dlc/4)
 *   CANFD: 数据长按DLC查表(0-8/12/16/20/24/32/48/64) -> 帧长最大 72 字节
 */

#define FDCAN_HEAD_LEN   8
#define FDCAN_MAX_FRAME  72   /* 8 + 64 */

/* CANFD DLC 到实际数据长度映射 (ISO 11898-1) */
int fdcan_dlc_to_len(uint8_t dlc);
/* 实际数据长度到 DLC (取不小于 len 的最小合法FD长度对应的DLC; len<=8直接返回len) */
uint8_t fdcan_len_to_dlc(int len);

/* 编码: CanFrame -> FDCAN element 字节流, 返回帧字节数(<=72), 参数非法返回-1 */
int fdcan_encode(const CanFrame *f, uint8_t *out, int max_out);

/* 解码: 解析一帧。返回整帧字节数(consumed); 数据不足/非法返回0 */
int fdcan_decode(const uint8_t *in, int in_len, CanFrame *f);

/* 根据头部(R0 R1)计算整帧长度, 需 in_len>=8; 非法返回0 */
int fdcan_frame_len(const uint8_t *in, int in_len);

/* 帧格式化为字符串, 用于日志 */
void frame_to_string(const CanFrame *f, char *buf, size_t sz);

/* 流式解析器 */
typedef void (*FdcanParserCb)(CanFrame *f, const uint8_t *raw, int raw_len, void *ud);
typedef struct {
    uint8_t buf[80];
    int     len;
    uint32_t discard_cnt;  /* 非法头部重同步丢弃的字节数(诊断用) */
} FdcanParser;

void fdcan_parser_reset(FdcanParser *p);
void fdcan_parser_feed(FdcanParser *p, const uint8_t *data, int n,
                       FdcanParserCb cb, void *ud);

#endif /* FDCANFMT_H */
