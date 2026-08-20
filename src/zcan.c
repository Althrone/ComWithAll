#include "common.h"
#include "zcan.h"
#include "fdcanfmt.h"
static int timing_lookup(int baud, uint8_t *t0, uint8_t *t1);

#include <windows.h>

/* zlgcan.h 内 CANFD过滤相关结构在C语言中缺少 typedef,
 * 在包含前补充标签 typedef, 使C语言能正确解析 */
typedef union unionCANFDFilterRulePresent unionCANFDFilterRulePresent;
typedef struct CANFD_FILTER_RULE CANFD_FILTER_RULE;
typedef struct CANFD_FILTER_CFG CANFD_FILTER_CFG;

#include "zlgcan.h"

/* 经典CAN波特率 -> SJA1000 时序 (16MHz时钟) */


uintptr_t zcan_open_device(int dev_type, int dev_index, char *err, size_t errsz)
{
    DEVICE_HANDLE dev;
    if (errsz) err[0] = 0;

    dev = ZCAN_OpenDevice((UINT)dev_type, (UINT)dev_index, 0);
    if (dev == INVALID_DEVICE_HANDLE) {
        if (errsz)
            snprintf(err, errsz, "ZCAN_OpenDevice(%s, index=%d) 失败, 请检查设备驱动/连接",
                     zcan_dev_type_name(dev_type), dev_index);
        return 0;
    }
    return (uintptr_t)dev;
}

/* 查询设备实际支持的CAN通道数: 打开设备 -> GetDeviceInfoEx -> 关闭.
 * 返回值: >0 通道数; -1 失败(设备离线/库不支持) */
int zcan_get_channel_count(int dev_type, int dev_index)
{
    DEVICE_HANDLE dev;
    ZCAN_DEVICE_INFO_EX info;
    int n = -1;

    dev = ZCAN_OpenDevice((UINT)dev_type, (UINT)dev_index, 0);
    if (dev == INVALID_DEVICE_HANDLE)
        return -1;

    memset(&info, 0, sizeof(info));
    if (ZCAN_GetDeviceInfoEx(dev, &info) == STATUS_OK && info.can_channel_number > 0)
        n = info.can_channel_number;

    ZCAN_CloseDevice(dev);
    return n;
}

ZcanCh *zcan_init_channel(uintptr_t dev, const CanInitCfg *cfg, char *err, size_t errsz)
{
    ZCAN_CHANNEL_INIT_CONFIG init;
    CHANNEL_HANDLE ch;
    char buf[64];
    char path[64];
    ZcanCh *zc;

    if (errsz) err[0] = 0;
    if (!dev || !cfg) {
        if (errsz) snprintf(err, errsz, "无效参数");
        return NULL;
    }

    memset(&init, 0, sizeof(init));

    if (!cfg->fd) {
        /* 经典CAN */
        uint8_t t0, t1;
        init.can_type = TYPE_CAN;
        init.can.acc_code = 0;
        init.can.acc_mask = 0xFFFFFFFFu;
        init.can.filter = 0;
        init.can.mode = 0;
        if (timing_lookup(cfg->baud, &t0, &t1)) {
            init.can.timing0 = t0;
            init.can.timing1 = t1;
        } else {
            init.can.timing0 = 0x00;
            init.can.timing1 = 0x1C; /* 默认500k */
            if (errsz)
                snprintf(err, errsz, "未找到波特率%d的时序, 已使用默认500k", cfg->baud);
        }
    } else {
        /* CANFD */
        init.can_type = TYPE_CANFD;
        init.canfd.acc_code = 0;
        init.canfd.acc_mask = 0xFFFFFFFFu; /* 接收所有帧 */
        init.canfd.filter = 0;
        init.canfd.mode = 0;
        init.canfd.brp = 0;
        init.canfd.pad = 0;
        init.canfd.reserved = 0;
        /* 时序值全部保持0(自动), 波特率完全依赖 SetValue 设置(官方例程方式) */

        /* ---- 通道初始化前(at_initcan="pre")的设备属性, 官方例程字符串方式 ---- */
        snprintf(path, sizeof(path), "%d/canfd_standard", cfg->channel);
        ZCAN_SetValue((DEVICE_HANDLE)dev, path, "0"); /* CANFD标准: ISO */
        snprintf(path, sizeof(path), "%d/canfd_exp", cfg->channel);
        ZCAN_SetValue((DEVICE_HANDLE)dev, path, "1"); /* CANFD加速使能 */
        snprintf(path, sizeof(path), "%d/canfd_abit_baud_rate", cfg->channel);
        snprintf(buf, sizeof(buf), "%d", cfg->fd_arb_baud);
        if (ZCAN_SetValue((DEVICE_HANDLE)dev, path, buf) != STATUS_OK) {
            if (errsz)
                snprintf(err, errsz, "ZCAN_SetValue(%s, %s) 失败: 仲裁波特率未设置",
                         path, buf);
        }
        snprintf(path, sizeof(path), "%d/canfd_dbit_baud_rate", cfg->channel);
        snprintf(buf, sizeof(buf), "%d", cfg->fd_data_baud);
        if (ZCAN_SetValue((DEVICE_HANDLE)dev, path, buf) != STATUS_OK) {
            if (errsz && !err[0])
                snprintf(err, errsz, "ZCAN_SetValue(%s, %s) 失败: 数据波特率未设置",
                         path, buf);
        }
    }

    ch = ZCAN_InitCAN((DEVICE_HANDLE)dev, (UINT)cfg->channel, &init);
    if (ch == INVALID_CHANNEL_HANDLE) {
        if (errsz && !err[0])
            snprintf(err, errsz, "ZCAN_InitCAN(通道%d) 失败", cfg->channel);
        return NULL;
    }

    /* ---- 通道初始化后(at_initcan="post")的设备属性(在 StartCAN 之前, 与ZCANPRO一致) ---- */
    if (cfg->fd) {
        /* 清除接收过滤 */
        snprintf(path, sizeof(path), "%d/filter_clear", cfg->channel);
        ZCAN_SetValue((DEVICE_HANDLE)dev, path, "0");
        /* 禁用接收过滤(filter_mode=2), 接收所有帧
         * 设备默认 filter_mode=0(标准帧过滤), 不设置会滤掉非过滤范围内的帧 */
        snprintf(path, sizeof(path), "%d/filter_mode", cfg->channel);
        if (ZCAN_SetValue((DEVICE_HANDLE)dev, path, "2") != STATUS_OK) {
            if (errsz && !err[0])
                snprintf(err, errsz, "ZCAN_SetValue(%s) 失败: 接收过滤可能仍启用", path);
        }
        /* 滤波生效确认 */
        snprintf(path, sizeof(path), "%d/filter_ack", cfg->channel);
        ZCAN_SetValue((DEVICE_HANDLE)dev, path, "1");
    }

    /* 终端电阻(0=禁用 1=使能), 经典/CANFD 均适用 */
    snprintf(path, sizeof(path), "%d/initenal_resistance", cfg->channel);
    snprintf(buf, sizeof(buf), "%d", cfg->res ? 1 : 0);
    if (ZCAN_SetValue((DEVICE_HANDLE)dev, path, buf) != STATUS_OK) {
        if (errsz && !err[0])
            snprintf(err, errsz, "ZCAN_SetValue(%s, %s) 失败: 终端电阻未设置", path, buf);
    }

    if (ZCAN_StartCAN(ch) != STATUS_OK) {
        if (errsz && !err[0])
            snprintf(err, errsz, "ZCAN_StartCAN(通道%d) 失败", cfg->channel);
        return NULL;
    }

    /* ---- StartCAN 后再次禁用过滤(部分设备 StartCAN 会重置通道配置) ---- */
    if (cfg->fd) {
        snprintf(path, sizeof(path), "%d/filter_mode", cfg->channel);
        ZCAN_SetValue((DEVICE_HANDLE)dev, path, "2");
        snprintf(path, sizeof(path), "%d/filter_ack", cfg->channel);
        ZCAN_SetValue((DEVICE_HANDLE)dev, path, "1");
    }

    zc = (ZcanCh *)malloc(sizeof(ZcanCh));
    if (!zc) {
        if (errsz && !err[0]) snprintf(err, errsz, "内存不足");
        return NULL;
    }
    zc->dev = (uintptr_t)dev;
    zc->ch = (uintptr_t)ch;
    zc->fd = cfg->fd;
    return zc;
}

int zcan_transmit(ZcanCh *zc, const CanFrame *f)
{
    UINT n;
    if (!zc || !f)
        return 0;

    if (zc->fd && f->fdf) {
        /* ---- CAN FD 帧: 用 FD 发送接口 ----
         * CAN FD 协议不支持 RTR 远程帧(FDF=1时RTR位为保留位), 故FD帧无RTR */
        ZCAN_TransmitFD_Data tx;
        memset(&tx, 0, sizeof(tx));
        tx.frame.can_id = MAKE_CAN_ID(f->id, f->xtd, 0, 0);
        tx.frame.len = f->len;
        tx.frame.flags = f->brs ? CANFD_BRS : 0;
        tx.frame.__res0 = 0;
        tx.frame.__res1 = 0;
        memcpy(tx.frame.data, f->data, sizeof(tx.frame.data));
        tx.transmit_type = 0;
        n = ZCAN_TransmitFD((CHANNEL_HANDLE)zc->ch, &tx, 1);
        return n > 0 ? 1 : 0;
    } else {
        /* ---- 经典帧(含RTR远程帧): 用经典发送接口 ----
         * FD 通道也支持混合发送经典帧; RTR帧 can_dlc=请求长度 */
        ZCAN_Transmit_Data tx;
        memset(&tx, 0, sizeof(tx));
        tx.frame.can_id = MAKE_CAN_ID(f->id, f->xtd, f->rtr, 0);
        tx.frame.can_dlc = f->rtr ? (f->dlc > 8 ? 8 : f->dlc) : f->len;
        tx.frame.__pad = 0;
        tx.frame.__res0 = 0;
        tx.frame.__res1 = 0;
        memcpy(tx.frame.data, f->data, sizeof(tx.frame.data));
        tx.transmit_type = 0;
        n = ZCAN_Transmit((CHANNEL_HANDLE)zc->ch, &tx, 1);
        return n > 0 ? 1 : 0;
    }
}

int zcan_receive(ZcanCh *zc, CanFrame *f, uint64_t *ts_us, int wait_ms)
{
    UINT n;
    if (!zc || !f)
        return -1;

    if (zc->fd) {
        /* 优先尝试经典帧接收(MCU转发的多为经典帧) */
        UINT num_can = ZCAN_GetReceiveNum((CHANNEL_HANDLE)zc->ch, TYPE_CAN);
        if (num_can > 0) {
            ZCAN_Receive_Data rx;
            memset(&rx, 0, sizeof(rx));
            n = ZCAN_Receive((CHANNEL_HANDLE)zc->ch, &rx, 1, 0);
            if (n > 0) {
                memset(f, 0, sizeof(*f));
                f->id  = GET_ID(rx.frame.can_id);
                f->xtd = IS_EFF(rx.frame.can_id) ? 1 : 0;
                f->rtr = IS_RTR(rx.frame.can_id) ? 1 : 0;
                if (f->rtr) {
                    /* RTR帧无数据字段, len=0, dlc为请求长度 */
                    f->len = 0;
                    f->dlc = rx.frame.can_dlc > 8 ? 8 : rx.frame.can_dlc;
                } else {
                    f->len = rx.frame.can_dlc > 8 ? 8 : rx.frame.can_dlc;
                    f->dlc = f->len;
                }
                /* 经典帧数据只有8字节, 超出len的尾部保持0(不越界读取) */
                memcpy(f->data, rx.frame.data, (size_t)MIN(f->len, (int)sizeof(rx.frame.data)));
                if (ts_us) *ts_us = rx.timestamp;
                return 1;
            }
        }
        /* 尝试FD帧接收 */
        UINT num_fd = ZCAN_GetReceiveNum((CHANNEL_HANDLE)zc->ch, TYPE_CANFD);
        if (num_fd > 0) {
            ZCAN_ReceiveFD_Data rx;
            memset(&rx, 0, sizeof(rx));
            n = ZCAN_ReceiveFD((CHANNEL_HANDLE)zc->ch, &rx, 1, 0);
            if (n > 0) {
                memset(f, 0, sizeof(*f));
                f->id  = GET_ID(rx.frame.can_id);
                f->xtd = IS_EFF(rx.frame.can_id) ? 1 : 0;
                f->rtr = IS_RTR(rx.frame.can_id) ? 1 : 0;
                if (f->rtr) {
                    /* RTR帧无数据, len=0 */
                    f->len = 0;
                    f->dlc = rx.frame.len > 8 ? 8 : rx.frame.len;
                } else {
                    f->len = rx.frame.len > 64 ? 64 : rx.frame.len;
                    /* ZCAN_ReceiveFD 返回的一定是 CAN FD 帧 */
                    f->fdf = 1;
                    f->dlc = fdcan_len_to_dlc(f->len);
                }
                f->brs = (rx.frame.flags & CANFD_BRS) ? 1 : 0;
                f->esi = (rx.frame.flags & CANFD_ESI) ? 1 : 0;
                memcpy(f->data, rx.frame.data, (size_t)MIN(f->len, (int)sizeof(rx.frame.data)));
                if (ts_us) *ts_us = rx.timestamp;
                return 1;
            }
        }
        /* 无数据, 等待 */
        if (wait_ms > 0)
            Sleep((DWORD)wait_ms);
        return 0;
    } else {
        ZCAN_Receive_Data rx;
        memset(&rx, 0, sizeof(rx));
        n = ZCAN_Receive((CHANNEL_HANDLE)zc->ch, &rx, 1, wait_ms);
        if (n == 0)
            return 0;
        memset(f, 0, sizeof(*f));
        f->id  = GET_ID(rx.frame.can_id);
        f->xtd = IS_EFF(rx.frame.can_id) ? 1 : 0;
        f->rtr = IS_RTR(rx.frame.can_id) ? 1 : 0;
        f->len = rx.frame.can_dlc > 8 ? 8 : rx.frame.can_dlc;
        f->dlc = f->len;
        memcpy(f->data, rx.frame.data, sizeof(f->data));
        if (ts_us) *ts_us = rx.timestamp;
        return 1;
    }
}

void zcan_close(ZcanCh *zc)
{
    if (!zc)
        return;
    if (zc->dev)
        ZCAN_CloseDevice((DEVICE_HANDLE)zc->dev);
    free(zc);
}

unsigned int zcan_get_rx_num(ZcanCh *zc)
{
    if (!zc || !zc->ch)
        return 0;
    /* 分别统计经典帧和FD帧缓冲 */
    return ZCAN_GetReceiveNum((CHANNEL_HANDLE)zc->ch, TYPE_CAN)
         + ZCAN_GetReceiveNum((CHANNEL_HANDLE)zc->ch, TYPE_CANFD);
}

void zcan_close_device(uintptr_t dev)
{
    if (dev)
        ZCAN_CloseDevice((DEVICE_HANDLE)dev);
}




/* 经典CAN波特率→时序值查找 (SJA1000 BTR0/BTR1, 与ZLG驱动兼容) */
/* 经典CAN波特率→时序值查找 (SJA1000 BTR0/BTR1, 与ZLG驱动兼容) */
static int timing_lookup(int baud, uint8_t *t0, uint8_t *t1)
{
    static const struct { int baud; uint8_t t0, t1; } tbl[] = {
        { 1000000, 0x00, 0x14 },
        { 800000,  0x00, 0x16 },
        { 500000,  0x00, 0x1C },
        { 250000,  0x01, 0x1C },
        { 125000,  0x03, 0x1C },
        { 100000,  0x04, 0x1C },
        { 50000,   0x09, 0x1C },
        { 20000,   0x18, 0x1C },
        { 10000,   0x31, 0x1C },
    };
    int i;
    for (i = 0; i < (int)(sizeof(tbl)/sizeof(tbl[0])); i++) {
        if (tbl[i].baud == baud) {
            *t0 = tbl[i].t0;
            *t1 = tbl[i].t1;
            return 1;
        }
    }
    return 0;
}

const char *zcan_dev_type_name(int t)
{
    static char buf[32];
    switch (t) {
    case 3:  return "USBCAN-1";
    case 4:  return "USBCAN-2";
    case 21: return "USBCAN-2E-U";
    case 34: return "USBCAN-8E-U";
    case 38: return "PCIE-CANFD-100U";
    case 39: return "PCIE-CANFD-200U";
    case 40: return "PCIE-CANFD-400U";
    case 41: return "USBCANFD-200U";
    case 42: return "USBCANFD-100U";
    case 43: return "USBCANFD-MINI";
    case 44: return "CANFDCOM-100IE";
    case 59: return "USBCANFD-800U";
    case 76: return "USBCANFD-400U";
    case 82: return "PCIE-CANFD-800U";
    case 99: return "VirtualUSBCAN";
    default:
        snprintf(buf, sizeof(buf), "TYPE-%d", t);
        return buf;
    }
}
