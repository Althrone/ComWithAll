#ifndef CONFIG_H
#define CONFIG_H

#include "common.h"
#include "randgen.h"
#include "serial.h"

/* 最多可配置串口数量 */
#define MAX_SERIALS 8

/* 最多可配置CAN设备数量, 每设备最多通道数(zlgcan支持上限32) */
#define MAX_CAN_DEVS 8
#define MAX_CH_PER_DEV 32

/* 单个CAN通道独立配置(波特率/是否FD/终端电阻均按通道设置) */
typedef struct {
    int channel;         /* 设备通道号 */
    int fd;              /* 0=经典CAN 1=CANFD */
    int baud;            /* 经典CAN波特率(bps) */
    int fd_arb_baud;     /* CANFD仲裁段波特率(bps) */
    int fd_data_baud;    /* CANFD数据段波特率(bps) */
    int res;             /* 终端电阻使能(0=禁用 1=使能) */
} CanChCfg;

/* 单个CAN设备配置(一个设备可含多个通道, 设备只打开一次; 通道上限由zlgcan查询) */
typedef struct {
    int dev_type;           /* zlgcan 设备类型 */
    int dev_index;          /* 设备索引 */
    CanChCfg ch[MAX_CH_PER_DEV];  /* 各通道独立配置 */
    int nch;                /* 通道数量 */
} CanDevItem;

/* 完整应用配置 */
typedef struct {
    /* 串口列表(可动态添加/删除) */
    SerialCfg serials[MAX_SERIALS];
    int  ser_count;   /* 已配置串口数量 */

    /* CAN设备列表(可动态添加/删除, 每设备多通道) */
    CanDevItem cdevs[MAX_CAN_DEVS];
    int  cdev_count;  /* 已配置CAN设备数量 */

    /* 发送参数 */
    int interval_ms;        /* 发送周期ms, 最小1 */
    int len_min;            /* 帧长范围 */
    int len_max;
    int rnd_xtd;            /* 随机标准/扩展 */
    int rnd_rtr;            /* 随机数据/远程 */
    int rnd_brs;            /* 随机BRS */
    int rnd_fd;             /* FD模式随机经典/FD */
    int frame_count;        /* 发送帧数, 0=无限 */

    char log_file[256];
} AppConfig;

void config_default(AppConfig *c);
void config_to_gen(const AppConfig *c, GenConfig *g);
int  config_load(AppConfig *c, const char *path);
int  config_save(const AppConfig *c, const char *path);

#endif /* CONFIG_H */
