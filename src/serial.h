#ifndef SERIAL_H
#define SERIAL_H

#include "common.h"

typedef struct {
    char port[32];
    int  baud;
    int  parity;    /* 0无 1奇 2偶 3Mark 4Space */
    int  databits;  /* 5-8 */
    int  stopbits;  /* 1 / 2 / 3(1.5) */
} SerialCfg;

typedef struct {
    char name[64];
    char desc[128];
} PortEntry;

/* 枚举可用串口, 返回数量 */
int serial_list_ports(PortEntry *out, int max);

/* 打开串口, 成功返回句柄(非0), 失败返回0 */
uintptr_t serial_open(const SerialCfg *cfg, char *err, size_t errsz);
void serial_close(uintptr_t h);

/* 发送, 返回实际写入字节数(负数为错误) */
int serial_write(uintptr_t h, const uint8_t *d, int n);

/* 读取当前缓冲区内全部数据, 返回字节数(<=max) */
int serial_read_all(uintptr_t h, uint8_t *d, int max);

/* 读取缓冲区内已用字节数 */
uint32_t serial_used(uintptr_t h);

/* 注册串口数据回调(事件驱动, 数据到达时在库内部线程中调用, 无轮询)
 * h: serial_open 返回的句柄
 * cb: 回调函数, 接收数据(data, len, src)
 * src: 来源标签, 传给回调
 * 返回值: 0成功, 非0失败 */
int serial_register_data_cb(uintptr_t h, void (*cb)(const uint8_t *data, int len, const char *src), const char *src);

#endif /* SERIAL_H */
