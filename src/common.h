#ifndef COMMON_H
#define COMMON_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

/* CAN 帧结构(内部通用表示) */
typedef struct {
    uint32_t id;    /* 帧ID(不含标志位), 11bit标准帧 或 29bit扩展帧 */
    int      xtd;   /* 1=扩展帧(29bit), 0=标准帧(11bit) */
    int      rtr;   /* 1=远程帧 */
    int      fdf;   /* 1=CANFD帧 */
    int      brs;   /* 1=比特率切换(仅CANFD) */
    int      esi;   /* 1=发送节点错误被动 */
    int      anmf;  /* 1=未匹配过滤(接收) */
    uint8_t  fidx;  /* 过滤索引 */
    uint16_t rxts;  /* 接收时间戳 */
    uint8_t  dlc;   /* DLC 0-15 */
    uint8_t  len;   /* 实际数据长度 0-64 */
    uint8_t  data[64];
} CanFrame;

#endif /* COMMON_H */
