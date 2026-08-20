#ifndef ZCAN_H
#define ZCAN_H

#include "common.h"

typedef struct {
    int fd;            /* 0=经典CAN 1=CANFD */
    int channel;       /* 通道号 */
    int baud;          /* 经典CAN波特率 */
    int fd_arb_baud;   /* CANFD仲裁段波特率 */
    int fd_data_baud;  /* CANFD数据段波特率 */
    int res;           /* 终端电阻使能(0=禁用 1=使能) */
} CanInitCfg;

typedef struct {
    uintptr_t dev;     /* 设备句柄 */
    uintptr_t ch;      /* 通道句柄 */
    int       fd;      /* 通道类型 */
} ZcanCh;

/* 打开ZLG设备, 成功返回设备句柄(非0) */
uintptr_t zcan_open_device(int dev_type, int dev_index, char *err, size_t errsz);

/* 初始化并启动CAN通道, 成功返回ZcanCh指针(需zcan_close释放) */
ZcanCh *zcan_init_channel(uintptr_t dev, const CanInitCfg *cfg, char *err, size_t errsz);

/* 发送一帧, 返回1成功 0失败 */
int zcan_transmit(ZcanCh *zc, const CanFrame *f);

/* 接收一帧, 阻塞最多wait_ms毫秒, 返回1成功 0超时 -1错误 */
int zcan_receive(ZcanCh *zc, CanFrame *f, uint64_t *ts_us, int wait_ms);

/* 关闭通道与设备 */
void zcan_close(ZcanCh *zc);

/* 仅关闭设备句柄(通道初始化失败时使用) */
void zcan_close_device(uintptr_t dev);

/* 设备类型名称 */
const char *zcan_dev_type_name(int t);

/* 查询设备支持的CAN通道数量(需设备在线; 失败返回-1) */
int zcan_get_channel_count(int dev_type, int dev_index);

/* 查询CAN接收缓冲中待处理帧数(诊断用) */
unsigned int zcan_get_rx_num(ZcanCh *zc);

#endif /* ZCAN_H */
