/*
 * ComWithAll - 串口 <-> CAN 转换工具 (纯C实现)
 *
 * 按《开发目标.md》开发:
 *  - 串口配置/收发 (cserialport 库 C 接口)
 *  - 串口数据按《串口数据格式.md》(FDCAN Rx FIFO element) 构造/解析
 *  - CAN 配置/收发 (zlgcan 库), 随机canid/数据/帧长/帧类型/BRS
 *  - 高精度定时发送 (最高1ms)
 *  - 收发日志对比校验
 */
#include "common.h"
#include "config.h"
#include "log.h"
#include "timer.h"
#include "serial.h"
#include "zcan.h"
#include "fdcanfmt.h"
#include "randgen.h"

#include <windows.h>
#include <time.h>
#include <process.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

#define MODE_A 1   /* 串口发送 -> CAN接收 */
#define MODE_B 2   /* CAN发送 -> 串口接收 */
#define MODE_C 3   /* 压力测试: 双串口+双CAN 同时双向收发 */

typedef unsigned(__stdcall *ThreadFn)(void *);

/* 全局状态 */
static AppConfig g_cfg;
static GenConfig g_gen;
static volatile int g_running = 0;
static volatile int g_mode = 0;
static HANDLE g_mode_thread = NULL;

static volatile LONG64 g_tx_cnt;
static volatile LONG64 g_rx_cnt;
static volatile LONG64 g_ok_cnt;
static volatile LONG64 g_mismatch_cnt;
static volatile LONG64 g_noseq_cnt;

/* 控制台控制处理: 捕获 Ctrl+C / 关闭窗口 / 注销 / 关机, 无论何种方式退出都保存配置 */
static BOOL WINAPI console_ctrl_handler(DWORD ctrl)
{
    switch (ctrl) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        printf("\n[退出] 保存配置...\n");
        config_save(&g_cfg, "comwithall.ini");
        if (g_running)
            g_running = 0; /* 通知测试线程停止 */
        log_close();       /* 刷新日志到文件 */
        ExitProcess(0);    /* 立即退出 */
        return TRUE;
    default:
        return FALSE;
    }
}

static HANDLE create_thread(ThreadFn fn, void *arg)
{
    return (HANDLE)_beginthreadex(NULL, 0, fn, arg, 0, NULL);
}

/* 前置声明(压力测试实现在 mode_worker 之后) */
static void pressure_run(void);
static unsigned __stdcall pressure_tx_thread(void *arg);
static unsigned __stdcall serial_rx_thread(void *arg);
static unsigned __stdcall can_rx_thread(void *arg);

static void read_line(char *buf, int sz)
{
    size_t n;
    if (!fgets(buf, sz, stdin)) {
        buf[0] = 0;
        return;
    }
    n = strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
        buf[--n] = 0;
}

static int ask_int(const char *prompt, int defval)
{
    char line[64];
    char *end;
    long v;

    printf("%s [%d]: ", prompt, defval);
    fflush(stdout);
    read_line(line, sizeof(line));
    if (!line[0])
        return defval;
    v = strtol(line, &end, 0);
    if (end == line)
        return defval;
    return (int)v;
}

static const char *parity_name(int p)
{
    switch (p) {
    case 0: return "无(N)";
    case 1: return "奇(O)";
    case 2: return "偶(E)";
    case 3: return "Mark";
    case 4: return "Space";
    default: return "?";
    }
}

static const char *stop_name(int s)
{
    switch (s) {
    case 1: return "1";
    case 2: return "2";
    case 3: return "1.5";
    default: return "?";
    }
}


static void menu_serial(void)
{
    for (;;) {
        char line[64];
        int cmd;
        int i;
        long idx;

    printf("\n--- 串口配置 ---\n");
    printf("已配置串口:\n");
    if (g_cfg.ser_count == 0) {
        printf("  (无, 请添加串口)\n");
    } else {
        for (i = 0; i < g_cfg.ser_count; i++)
            printf("  [%d] %-6s @ %-7d (%d位/%s校验/%s停止)\n",
                   i, g_cfg.serials[i].port, g_cfg.serials[i].baud,
                   g_cfg.serials[i].databits,
                   parity_name(g_cfg.serials[i].parity),
                   stop_name(g_cfg.serials[i].stopbits));
    }
    printf(" 1 添加串口   2 删除串口   3 配置串口   0 返回\n");
    printf("请选择: ");
    fflush(stdout);
    read_line(line, sizeof(line));
    cmd = (int)strtol(line, NULL, 0);

    if (cmd == 1) {
        /* 添加串口 */
        if (g_cfg.ser_count >= MAX_SERIALS) {
            printf("已达串口数量上限(%d)\n", MAX_SERIALS);
            continue;
        }
        {
            PortEntry list[64];
            int cnt = serial_list_ports(list, (int)ARRAY_LEN(list));
            char line2[64];
            long idx;
            int ni = g_cfg.ser_count;
            printf("可用串口:\n");
            printf("   0. 手动输入端口名\n");
            for (i = 0; i < cnt; i++)
                printf("  %d. %-8s %s\n", i + 1, list[i].name, list[i].desc);
            printf("输入序号选择端口: ");
            fflush(stdout);
            read_line(line2, sizeof(line2));
            idx = strtol(line2, NULL, 0);
            if (idx == 0) {
                printf("输入端口名(如 COM5): ");
                fflush(stdout);
                read_line(line2, sizeof(line2));
                if (!line2[0]) continue;
                snprintf(g_cfg.serials[ni].port, sizeof(g_cfg.serials[ni].port), "%s", line2);
            } else if (idx >= 1 && idx <= cnt) {
                snprintf(g_cfg.serials[ni].port, sizeof(g_cfg.serials[ni].port), "%s", list[idx - 1].name);
            } else {
                printf("无效序号\n");
                continue;
            }
            if (ni > 0) {
                g_cfg.serials[ni].baud = g_cfg.serials[ni - 1].baud;
                g_cfg.serials[ni].parity = g_cfg.serials[ni - 1].parity;
                g_cfg.serials[ni].databits = g_cfg.serials[ni - 1].databits;
                g_cfg.serials[ni].stopbits = g_cfg.serials[ni - 1].stopbits;
            }
            g_cfg.ser_count++;
            printf("已添加串口 %s, 可用选项3继续配置\n", g_cfg.serials[ni].port);
        }
    } else if (cmd == 2) {
        /* 删除串口 */
        if (g_cfg.ser_count == 0) {
            printf("没有串口可删除\n");
            continue;
        }
        printf("输入要删除的串口序号(0-%d): ", g_cfg.ser_count - 1);
        fflush(stdout);
        read_line(line, sizeof(line));
        idx = (int)strtol(line, NULL, 0);
        if (idx < 0 || idx >= g_cfg.ser_count) {
            printf("无效序号\n");
            continue;
        }
        printf("已删除 %s\n", g_cfg.serials[idx].port);
        for (i = idx; i < g_cfg.ser_count - 1; i++)
            g_cfg.serials[i] = g_cfg.serials[i + 1];
        g_cfg.serials[g_cfg.ser_count - 1].port[0] = 0;
        g_cfg.ser_count--;
    } else if (cmd == 3) {
        /* 配置指定串口 */
        if (g_cfg.ser_count == 0) {
            printf("没有串口可配置\n");
            continue;
        }
        printf("输入要配置的串口序号(0-%d): ", g_cfg.ser_count - 1);
        fflush(stdout);
        read_line(line, sizeof(line));
        idx = (int)strtol(line, NULL, 0);
        if (idx < 0 || idx >= g_cfg.ser_count) {
            printf("无效序号\n");
            continue;
        }
        for (;;) {
            char line2[64];
            int c2;
            printf("\n--- 串口%d [%s] 配置 ---\n", (int)idx, g_cfg.serials[idx].port);
            printf(" 1 端口      当前 %s\n", g_cfg.serials[idx].port);
            printf(" 2 波特率    当前 %d\n", g_cfg.serials[idx].baud);
            printf(" 3 校验位    当前 %s\n", parity_name(g_cfg.serials[idx].parity));
            printf(" 4 数据位    当前 %d\n", g_cfg.serials[idx].databits);
            printf(" 5 停止位    当前 %s\n", stop_name(g_cfg.serials[idx].stopbits));
            printf(" 0 返回\n请选择: ");
            fflush(stdout);
            read_line(line2, sizeof(line2));
            c2 = (int)strtol(line2, NULL, 0);
            if (c2 == 1) {
                PortEntry list[64];
                int cnt = serial_list_ports(list, (int)ARRAY_LEN(list));
                int j;
                long idx2;
                printf("可用串口:\n");
                printf("   0. 手动输入端口名\n");
                for (j = 0; j < cnt; j++)
                    printf("  %d. %-8s %s\n", j + 1, list[j].name, list[j].desc);
                printf("输入序号: ");
                fflush(stdout);
                read_line(line2, sizeof(line2));
                idx2 = strtol(line2, NULL, 0);
                if (idx2 == 0) {
                    printf("输入端口名: ");
                    fflush(stdout);
                    read_line(line2, sizeof(line2));
                    if (line2[0])
                        snprintf(g_cfg.serials[idx].port, sizeof(g_cfg.serials[idx].port), "%s", line2);
                } else if (idx2 >= 1 && idx2 <= cnt) {
                    snprintf(g_cfg.serials[idx].port, sizeof(g_cfg.serials[idx].port), "%s", list[idx2 - 1].name);
                }
            } else if (c2 == 2) {
                g_cfg.serials[idx].baud = ask_int("波特率", g_cfg.serials[idx].baud);
            } else if (c2 == 3) {
                printf("校验位: 0=无 1=奇 2=偶 3=Mark 4=Space\n");
                g_cfg.serials[idx].parity = ask_int("校验位", g_cfg.serials[idx].parity);
            } else if (c2 == 4) {
                g_cfg.serials[idx].databits = ask_int("数据位(5-8)", g_cfg.serials[idx].databits);
            } else if (c2 == 5) {
                printf("停止位: 1=1位 2=2位 3=1.5位\n");
                g_cfg.serials[idx].stopbits = ask_int("停止位", g_cfg.serials[idx].stopbits);
            } else {
                break;
            }
        }
    } else if (cmd == 0) {
        return;
    } else {
        if (line[0]) printf("无效命令\n");
    }
}
}

/* 显示常用ZLG设备类型列表 */
static void show_dev_types(void)
{
    printf("\n常用ZLG设备类型:\n");
    printf("   3  USBCAN-1       4  USBCAN-2\n");
    printf("  21  USBCAN-2E-U   34  USBCAN-8E-U\n");
    printf("  38  PCIE-CANFD-100U  39  PCIE-CANFD-200U\n");
    printf("  40  PCIE-CANFD-400U  41  USBCANFD-200U\n");
    printf("  42  USBCANFD-100U  43  USBCANFD-MINI\n");
    printf("  44  CANFDCOM-100IE 59  USBCANFD-800U\n");
    printf("  76  USBCANFD-400U  82  PCIE-CANFD-800U\n");
    printf("  99  虚拟设备(VirtualUSBCAN)\n");
}

/* 显示设备及全部通道配置摘要 */
static void show_dev_cfg(const CanDevItem *d)
{
    int k;
    printf("  [%d] %s(类型%d) 索引%d  通道数:%d\n", 0,
           zcan_dev_type_name(d->dev_type), d->dev_type, d->dev_index, d->nch);
    for (k = 0; k < d->nch && k < MAX_CH_PER_DEV; k++) {
        printf("      ch[%d] 通道号=%d %s 经典%d / FD仲裁%d 数据%d 电阻=%s\n", k,
               d->ch[k].channel, d->ch[k].fd ? "CANFD" : "经典",
               d->ch[k].baud, d->ch[k].fd_arb_baud, d->ch[k].fd_data_baud,
               d->ch[k].res ? "使能" : "禁用");
    }
}

/* 查询设备支持通道上限(zlgcan实际通道数), 设备离线/查询失败返回-1 */
static int query_ch_limit(int dev_type, int dev_index)
{
    return zcan_get_channel_count(dev_type, dev_index);
}

/* 逐通道交互配置(用于添加设备) */
static void edit_dev_channels(CanDevItem *d)
{
    int k;
    for (k = 0; k < d->nch && k < MAX_CH_PER_DEV; k++) {
        CanChCfg *ch = &d->ch[k];
        ch->channel = ask_int("通道号", ch->channel);
        printf("--- 通道%d [设备通道%d] 配置 ---\n", k, ch->channel);
        ch->fd = ask_int("模式(0=经典CAN 1=CANFD)", ch->fd);
        ch->baud = ask_int("经典CAN波特率(bps)", ch->baud);
        ch->fd_arb_baud = ask_int("CANFD仲裁段波特率(bps)", ch->fd_arb_baud);
        ch->fd_data_baud = ask_int("CANFD数据段波特率(bps)", ch->fd_data_baud);
        ch->res = ask_int("终端电阻(0=禁用 1=使能)", ch->res);
    }
}

/* ---------------- CAN 配置菜单 ---------------- */
static void menu_can(void)
{
    for (;;) {
        char line[64];
        int cmd, i;
        long idx;

        printf("\n--- CAN 设备配置 ---\n");
        printf("已配置设备(%d):\n", g_cfg.cdev_count);
        if (g_cfg.cdev_count == 0) {
            printf("  (无, 请添加设备)\n");
        } else {
            for (i = 0; i < g_cfg.cdev_count; i++) {
                printf("  [%d] %s(类型%d) 索引%d  通道数:%d\n", i,
                       zcan_dev_type_name(g_cfg.cdevs[i].dev_type),
                       g_cfg.cdevs[i].dev_type, g_cfg.cdevs[i].dev_index,
                       g_cfg.cdevs[i].nch);
                for (cmd = 0; cmd < g_cfg.cdevs[i].nch && cmd < MAX_CH_PER_DEV; cmd++) {
                    CanChCfg *ch = &g_cfg.cdevs[i].ch[cmd];
                    printf("      ch[%d] 通道号=%d %s 经典%d/FD仲裁%d 数据%d 电阻=%s\n", cmd,
                           ch->channel, ch->fd ? "CANFD" : "经典",
                           ch->baud, ch->fd_arb_baud, ch->fd_data_baud,
                           ch->res ? "使能" : "禁用");
                }
            }
        }
        printf(" 1 添加设备   2 删除设备   3 配置设备   0 返回\n");
        printf("请选择: ");
        fflush(stdout);
        read_line(line, sizeof(line));
        cmd = (int)strtol(line, NULL, 0);

        if (cmd == 1) {
            if (g_cfg.cdev_count >= MAX_CAN_DEVS) {
                printf("已达设备数量上限(%d)\n", MAX_CAN_DEVS);
                continue;
            }
            show_dev_types();
            {
                int ni = g_cfg.cdev_count;
                int k, nch_limit;
                g_cfg.cdevs[ni].dev_type = ask_int("设备类型号", 43);
                g_cfg.cdevs[ni].dev_index = ask_int("设备索引", 0);
                /* 从zlgcan查询设备实际支持的通道数 */
                nch_limit = query_ch_limit(g_cfg.cdevs[ni].dev_type, g_cfg.cdevs[ni].dev_index);
                if (nch_limit < 1) {
                    printf("提示: 设备未在线或查询失败, 通道上限按默认 %d\n", MAX_CH_PER_DEV);
                    nch_limit = MAX_CH_PER_DEV;
                } else {
                    if (nch_limit > MAX_CH_PER_DEV) nch_limit = MAX_CH_PER_DEV;
                    printf("该设备支持通道数: %d\n", nch_limit);
                }
                g_cfg.cdevs[ni].nch = ask_int("通道数量", 1);
                if (g_cfg.cdevs[ni].nch < 1) g_cfg.cdevs[ni].nch = 1;
                if (g_cfg.cdevs[ni].nch > nch_limit) {
                    printf("超出设备通道上限(%d), 已调整为 %d\n", nch_limit, nch_limit);
                    g_cfg.cdevs[ni].nch = nch_limit;
                }
                /* 各通道默认配置 */
                for (k = 0; k < g_cfg.cdevs[ni].nch; k++) {
                    g_cfg.cdevs[ni].ch[k].channel = k;
                    g_cfg.cdevs[ni].ch[k].fd = 1;
                    g_cfg.cdevs[ni].ch[k].baud = 500000;
                    g_cfg.cdevs[ni].ch[k].fd_arb_baud = 1000000;
                    g_cfg.cdevs[ni].ch[k].fd_data_baud = 4000000;
                    g_cfg.cdevs[ni].ch[k].res = 1;
                }
                edit_dev_channels(&g_cfg.cdevs[ni]);
                g_cfg.cdev_count++;
                printf("已添加设备 %s, 可用选项3继续微调\n",
                       zcan_dev_type_name(g_cfg.cdevs[ni].dev_type));
            }
        } else if (cmd == 2) {
            if (g_cfg.cdev_count == 0) {
                printf("没有设备可删除\n");
                continue;
            }
            printf("输入要删除的设备序号(0-%d): ", g_cfg.cdev_count - 1);
            fflush(stdout);
            read_line(line, sizeof(line));
            idx = strtol(line, NULL, 0);
            if (idx < 0 || idx >= g_cfg.cdev_count) {
                printf("无效序号\n");
                continue;
            }
            printf("已删除 %s\n", zcan_dev_type_name(g_cfg.cdevs[idx].dev_type));
            for (i = (int)idx; i < g_cfg.cdev_count - 1; i++)
                g_cfg.cdevs[i] = g_cfg.cdevs[i + 1];
            memset(&g_cfg.cdevs[g_cfg.cdev_count - 1], 0, sizeof(CanDevItem));
            g_cfg.cdev_count--;
        } else if (cmd == 3) {
            if (g_cfg.cdev_count == 0) {
                printf("没有设备可配置\n");
                continue;
            }
            printf("输入要配置的设备序号(0-%d): ", g_cfg.cdev_count - 1);
            fflush(stdout);
            read_line(line, sizeof(line));
            idx = strtol(line, NULL, 0);
            if (idx < 0 || idx >= g_cfg.cdev_count) {
                printf("无效序号\n");
                continue;
            }
            int nch_limit = -1;   /* 设备通道上限缓存, -1=未查询(ZLG打开设备较慢, 惰性查询), 跨菜单循环保持 */
            for (;;) {
                char line2[64];
                int c2;
                CanDevItem *d = &g_cfg.cdevs[idx];
                printf("\n--- 设备%d [%s] 配置 ---\n", (int)idx, zcan_dev_type_name(d->dev_type));
                printf(" 1 设备类型    当前 %s(%d)\n", zcan_dev_type_name(d->dev_type), d->dev_type);
                printf(" 2 设备索引    当前 %d\n", d->dev_index);
                if (nch_limit > 0)
                    printf(" 3 通道数量    当前 %d (设备支持上限 %d)\n", d->nch, nch_limit);
                else
                    printf(" 3 通道数量    当前 %d (选此项时自动查询设备上限)\n", d->nch);
                printf(" 4 查看通道配置\n");
                printf(" 5 配置通道\n");
                printf(" 0 返回\n请选择: ");
                fflush(stdout);
                read_line(line2, sizeof(line2));
                c2 = (int)strtol(line2, NULL, 0);
                if (c2 == 1) {
                    show_dev_types();
                    d->dev_type = ask_int("设备类型号", d->dev_type);
                    nch_limit = -1;   /* 类型变化, 通道上限缓存失效 */
                } else if (c2 == 2) {
                    d->dev_index = ask_int("设备索引", d->dev_index);
                    nch_limit = -1;   /* 索引变化, 通道上限缓存失效 */
                } else if (c2 == 3) {
                    int ql, nn;
                    /* 仅在用户需要设置通道数时才打开设备查询(zlgcan打开设备较慢) */
                    ql = query_ch_limit(d->dev_type, d->dev_index);
                    if (ql < 1) {
                        printf("设备未在线或查询失败, 按默认上限 %d\n", MAX_CH_PER_DEV);
                        ql = MAX_CH_PER_DEV;
                    } else {
                        if (ql > MAX_CH_PER_DEV) ql = MAX_CH_PER_DEV;
                        printf("设备支持通道数: %d\n", ql);
                    }
                    nch_limit = ql;
                    nn = ask_int("通道数量", d->nch);
                    if (nn < 1) nn = 1;
                    if (nn > nch_limit) {
                        printf("超出设备通道上限(%d), 已调整为 %d\n", nch_limit, nch_limit);
                        nn = nch_limit;
                    }
                    d->nch = nn;
                } else if (c2 == 4) {
                    show_dev_cfg(d);
                } else if (c2 == 5) {
                    char l3[64];
                    long cj;
                    if (d->nch < 1) {
                        printf("无通道, 请先用选项3设置通道数量\n");
                        continue;
                    }
                    printf("输入通道序号(0-%d): ", d->nch - 1);
                    fflush(stdout);
                    read_line(l3, sizeof(l3));
                    cj = strtol(l3, NULL, 0);
                    if (cj < 0 || cj >= d->nch) {
                        printf("无效通道序号\n");
                        continue;
                    }
                    for (;;) {
                        char l4[64];
                        int c3;
                        CanChCfg *ch = &d->ch[cj];
                        printf("\n--- 设备%d 通道%d [设备通道号%d] 配置 ---\n",
                               (int)idx, (int)cj, ch->channel);
                        printf(" 1 通道号      当前 %d\n", ch->channel);
                        printf(" 2 工作模式    当前 %s\n", ch->fd ? "CANFD" : "经典CAN");
                        printf(" 3 经典CAN波特率 当前 %d\n", ch->baud);
                        printf(" 4 CANFD仲裁波特率 当前 %d\n", ch->fd_arb_baud);
                        printf(" 5 CANFD数据波特率 当前 %d\n", ch->fd_data_baud);
                        printf(" 6 终端电阻    当前 %s\n", ch->res ? "使能" : "禁用");
                        printf(" 0 返回\n请选择: ");
                        fflush(stdout);
                        read_line(l4, sizeof(l4));
                        c3 = (int)strtol(l4, NULL, 0);
                        if (c3 == 1) {
                            ch->channel = ask_int("通道号", ch->channel);
                        } else if (c3 == 2) {
                            ch->fd = ask_int("模式(0=经典CAN 1=CANFD)", ch->fd);
                        } else if (c3 == 3) {
                            ch->baud = ask_int("经典CAN波特率(bps)", ch->baud);
                        } else if (c3 == 4) {
                            ch->fd_arb_baud = ask_int("CANFD仲裁段波特率(bps)", ch->fd_arb_baud);
                        } else if (c3 == 5) {
                            ch->fd_data_baud = ask_int("CANFD数据段波特率(bps)", ch->fd_data_baud);
                        } else if (c3 == 6) {
                            ch->res = ask_int("终端电阻(0=禁用 1=使能)", ch->res);
                        } else {
                            break;
                        }
                    }
                } else {
                    break;
                }
            }
        } else if (cmd == 0) {
            return;
        } else {
            if (line[0]) printf("无效命令\n");
        }
    }
}

static void menu_send(void)
{
    for (;;) {
        char line[64];
        int cmd;

        printf("\n--- 发送参数配置 ---\n");
        printf(" 1 发送周期(ms, 最小1)    当前 %d\n", g_cfg.interval_ms);
        printf(" 2 帧长范围(min max)      当前 %d ~ %d\n", g_cfg.len_min, g_cfg.len_max);
        printf(" 3 随机标准/扩展帧        当前 %s\n", g_cfg.rnd_xtd ? "开" : "关");
        printf(" 4 随机数据/远程帧        当前 %s\n", g_cfg.rnd_rtr ? "开" : "关");
        printf(" 5 随机BRS(仅FD)          当前 %s\n", g_cfg.rnd_brs ? "开" : "关");
        printf(" 6 随机经典/FD帧(FD模式)  当前 %s\n", g_cfg.rnd_fd ? "开" : "关");
        printf(" 7 发送帧数(0=无限)       当前 %d\n", g_cfg.frame_count);
        printf(" 0 返回\n请选择: ");
        fflush(stdout);
        read_line(line, sizeof(line));
        cmd = (int)strtol(line, NULL, 0);

        switch (cmd) {
        case 1:
            g_cfg.interval_ms = ask_int("发送周期(ms, 最小1)", g_cfg.interval_ms);
            if (g_cfg.interval_ms < 1) g_cfg.interval_ms = 1;
            break;
        case 2:
            g_cfg.len_min = ask_int("最小帧长", g_cfg.len_min);
            g_cfg.len_max = ask_int("最大帧长", g_cfg.len_max);
            if (g_cfg.len_min > g_cfg.len_max)
                g_cfg.len_max = g_cfg.len_min;
            break;
        case 3:
            g_cfg.rnd_xtd = ask_int("随机标准/扩展(0/1)", g_cfg.rnd_xtd);
            break;
        case 4:
            g_cfg.rnd_rtr = ask_int("随机数据/远程(0/1)", g_cfg.rnd_rtr);
            break;
        case 5:
            g_cfg.rnd_brs = ask_int("随机BRS(0/1)", g_cfg.rnd_brs);
            break;
        case 6:
            g_cfg.rnd_fd = ask_int("随机经典/FD(0/1)", g_cfg.rnd_fd);
            break;
        case 7:
            g_cfg.frame_count = ask_int("发送帧数(0=无限)", g_cfg.frame_count);
            break;
        case 0:
            return;
        default:
            if (line[0]) printf("无效命令\n");
        }
    }
}

/* ---------------- 枚举可用串口 ---------------- */
static void menu_list_ports(void)
{
    PortEntry list[64];
    int cnt = serial_list_ports(list, (int)ARRAY_LEN(list));
    int i;

    printf("\n--- 可用串口 ---\n");
    if (cnt <= 0) {
        printf("未发现可用串口\n");
        return;
    }
    for (i = 0; i < cnt; i++)
        printf("  %-8s %s\n", list[i].name, list[i].desc);
}

/* ---------------- 测试模式: 串口发送 -> CAN接收 ---------------- */
static unsigned __stdcall modeA_tx_thread(void *arg)
{
    uintptr_t sh = (uintptr_t)arg;
    srand((unsigned)time(NULL) ^ (unsigned)(uintptr_t)&sh);  /* 线程本地种子 */
    uint32_t seq = tx_rand_seed(); /* 每次测试随机起始, 保证帧序列不同 */
    uint32_t total = (g_gen.frame_count > 0) ? (uint32_t)g_gen.frame_count : 0;
    uint32_t sent = 0, i;
    CanFrame *frames = NULL;
    uint8_t buf[FDCAN_MAX_FRAME];
    uint64_t next_tick = 0; /* 固定节奏 */

    /* 有限模式: 发送前预构造全部随机帧, 然后依次发送 */
    if (total > 0) {
        frames = (CanFrame *)malloc((size_t)total * sizeof(CanFrame));
        if (!frames)
            return 0;
        for (i = 0; i < total; i++) {
            gen_frame(seq + i, &g_gen, &frames[i]);
            tx_history_add(&frames[i]);
        }
    }

    while (g_running) {
        CanFrame f;
        CanFrame *pf;
        int n, wr;

        if (frames) {
            pf = &frames[sent]; /* 有限模式: 取预构造帧 */
        } else {
            /* 无限模式: 逐帧构造 */
            gen_frame(seq, &g_gen, &f);
            tx_history_add(&f);
            pf = &f;
        }

        n = fdcan_encode(pf, buf, (int)sizeof(buf));
        if (n > 0)
            wr = serial_write(sh, buf, n);
        else
            wr = -1;
        InterlockedIncrement64(&g_tx_cnt);
        if (wr != n)
            log_msg("警告", "串口写入不完整 %d/%d", wr < 0 ? 0 : wr, n);
        log_tx_frame("TX1", pf, sent, n > 0 ? buf : NULL, n);
        seq++;
        sent++;

        if (g_gen.frame_count > 0 && (int)sent >= g_gen.frame_count)
            break;
        /* 固定节奏 */
        if (g_running)
            timer_sleep_until(&next_tick, (uint32_t)g_cfg.interval_ms);
    }
    if (frames)
        free(frames);
    return 0;
}

/* ---- ZLG设备时间戳转UTC(以首次接收为基准校准) ---- */
static uint64_t g_ts_base_dev = 0;
static uint64_t g_ts_base_utc = 0;

static uint64_t dev_ts_to_utc(uint64_t dev_ts)
{
    if (g_ts_base_dev == 0) {
        g_ts_base_dev = dev_ts;
        g_ts_base_utc = log_utc_now_us();
    }
    return g_ts_base_utc + (dev_ts - g_ts_base_dev);
}

static void on_rx_frame(const char *src, CanFrame *f, const uint8_t *raw, int raw_len, uint64_t ts_us)
{
    VerifyResult vr;
    InterlockedIncrement64(&g_rx_cnt);
    vr = verify_frame(f);
    if (!vr.found)
        InterlockedIncrement64(&g_noseq_cnt);
    else if (vr.mismatch)
        InterlockedIncrement64(&g_mismatch_cnt);
    else
        InterlockedIncrement64(&g_ok_cnt);
    log_rx_frame(src, f, &vr, ts_us ? dev_ts_to_utc(ts_us) : 0, raw, raw_len);
}

/* CanChCfg + 通道号 -> CanInitCfg */
static void ch_to_ccfg(const CanChCfg *ch, int channel, CanInitCfg *ccfg)
{
    memset(ccfg, 0, sizeof(*ccfg));
    ccfg->fd = ch->fd;
    ccfg->channel = channel;
    ccfg->baud = ch->baud;
    ccfg->fd_arb_baud = ch->fd_arb_baud;
    ccfg->fd_data_baud = ch->fd_data_baud;
    ccfg->res = ch->res;
}

/* 串口解析回调: ud 为接收端来源标识("R1"/"R2"), 无设备时间戳 */
static void on_serial_frame(CanFrame *f, const uint8_t *raw, int raw_len, void *ud)
{
    on_rx_frame((const char *)ud, f, raw, raw_len, 0);
}

static void modeA_run(void)
{
    SerialCfg scfg;
    CanInitCfg ccfg;
    uintptr_t dev;
    ZcanCh *zc = NULL;
    char err[256];
    uintptr_t sh;
    HANDLE htx = NULL;

    if (g_cfg.ser_count < 1 || g_cfg.serials[0].port[0] == 0) {
        log_msg("错误", "未配置串口1, 请先在串口配置中添加");
        return;
    }
    scfg = g_cfg.serials[0];

    sh = serial_open(&scfg, err, sizeof(err));
    if (!sh) {
        log_msg("错误", "串口打开失败: %s", err);
        return;
    }
    log_msg("信息", "串口 %s 已打开", scfg.port);

    if (g_cfg.cdev_count < 1) {
        log_msg("错误", "未配置CAN设备, 请先在CAN配置中添加");
        serial_close(sh);
        return;
    }
    ch_to_ccfg(&g_cfg.cdevs[0].ch[0], g_cfg.cdevs[0].ch[0].channel, &ccfg);
    dev = zcan_open_device(g_cfg.cdevs[0].dev_type, g_cfg.cdevs[0].dev_index, err, sizeof(err));
    if (!dev) {
        log_msg("错误", "%s", err);
        serial_close(sh);
        return;
    }
    zc = zcan_init_channel(dev, &ccfg, err, sizeof(err));
    if (!zc) {
        log_msg("错误", "%s", err);
        zcan_close_device(dev);
        serial_close(sh);
        return;
    }
    if (err[0])
        log_msg("警告", "%s", err);
    log_msg("信息", "CAN通道已启动: %s 通道%d (%s)",
            zcan_dev_type_name(g_cfg.cdevs[0].dev_type), ccfg.channel,
            ccfg.fd ? "CANFD" : "经典CAN");
    if (ccfg.fd)
        log_msg("信息", "CANFD配置: 仲裁=%d 数据=%d",
                ccfg.fd_arb_baud, ccfg.fd_data_baud);
    else
        log_msg("信息", "CAN配置: 经典CAN 波特率=%d", ccfg.baud);
    log_msg("信息", "终端电阻: %s", ccfg.res ? "使能" : "禁用");

    htx = create_thread(modeA_tx_thread, (void *)sh);

    while (g_running) {
        CanFrame f;
        uint64_t ts;
        int r = zcan_receive(zc, &f, &ts, 100);
        if (r > 0)
            on_rx_frame("RC0", &f, NULL, 0, ts);
    }
    g_running = 0;

    if (htx) {
        WaitForSingleObject(htx, 30000);
        CloseHandle(htx);
    }
    zcan_close(zc);
    zcan_close_device(dev);
    serial_close(sh);
}

/* ---------------- 测试模式: CAN发送 -> 串口接收 ---------------- */
static unsigned __stdcall modeB_tx_thread(void *arg)
{
    ZcanCh *zc = (ZcanCh *)arg;
    srand((unsigned)time(NULL) ^ (unsigned)(uintptr_t)&zc);  /* 线程本地种子 */
    uint32_t seq = tx_rand_seed();
    uint32_t total = (g_gen.frame_count > 0) ? (uint32_t)g_gen.frame_count : 0;
    uint32_t sent = 0, i;
    CanFrame *frames = NULL;
    uint64_t next_tick = 0;

    if (total > 0) {
        frames = (CanFrame *)malloc((size_t)total * sizeof(CanFrame));
        if (!frames)
            return 0;
        for (i = 0; i < total; i++) {
            gen_frame(seq + i, &g_gen, &frames[i]);
            tx_history_add(&frames[i]);
        }
    }

    while (g_running) {
        CanFrame f;
        CanFrame *pf;
        int ok;

        if (frames) {
            pf = &frames[sent];
        } else {
            gen_frame(seq, &g_gen, &f);
            tx_history_add(&f);
            pf = &f;
        }

        ok = zcan_transmit(zc, pf);
        InterlockedIncrement64(&g_tx_cnt);
        if (!ok)
            log_msg("警告", "CAN发送失败 #%llu (总线可能无节点/未连接)",
                    (unsigned long long)sent);
        log_tx_frame("CAN0", pf, sent, NULL, 0);
        seq++;
        sent++;

        if (g_gen.frame_count > 0 && (int)sent >= g_gen.frame_count)
            break;
        if (g_running)
            timer_sleep_until(&next_tick, (uint32_t)g_cfg.interval_ms);
    }
    if (frames)
        free(frames);
    return 0;
}

static void modeB_run(void)
{
    SerialCfg scfg;
    CanInitCfg ccfg;
    uintptr_t dev;
    ZcanCh *zc = NULL;
    char err[256];
    uintptr_t sh;
    HANDLE htx = NULL;
    FdcanParser parser;

    if (g_cfg.ser_count < 1 || g_cfg.serials[0].port[0] == 0) {
        log_msg("错误", "未配置串口1, 请先在串口配置中添加");
        return;
    }
    scfg = g_cfg.serials[0];

    sh = serial_open(&scfg, err, sizeof(err));
    if (!sh) {
        log_msg("错误", "串口打开失败: %s", err);
        return;
    }
    log_msg("信息", "串口 %s 已打开", scfg.port);

    if (g_cfg.cdev_count < 1) {
        log_msg("错误", "未配置CAN设备, 请先在CAN配置中添加");
        serial_close(sh);
        return;
    }
    ch_to_ccfg(&g_cfg.cdevs[0].ch[0], g_cfg.cdevs[0].ch[0].channel, &ccfg);
    dev = zcan_open_device(g_cfg.cdevs[0].dev_type, g_cfg.cdevs[0].dev_index, err, sizeof(err));
    if (!dev) {
        log_msg("错误", "%s", err);
        serial_close(sh);
        return;
    }
    zc = zcan_init_channel(dev, &ccfg, err, sizeof(err));
    if (!zc) {
        log_msg("错误", "%s", err);
        zcan_close_device(dev);
        serial_close(sh);
        return;
    }
    if (err[0])
        log_msg("警告", "%s", err);
    log_msg("信息", "CAN通道已启动: %s 通道%d (%s)",
            zcan_dev_type_name(g_cfg.cdevs[0].dev_type), ccfg.channel,
            ccfg.fd ? "CANFD" : "经典CAN");
    if (ccfg.fd)
        log_msg("信息", "CANFD配置: 仲裁=%d 数据=%d",
                ccfg.fd_arb_baud, ccfg.fd_data_baud);
    else
        log_msg("信息", "CAN配置: 经典CAN 波特率=%d", ccfg.baud);
    log_msg("信息", "终端电阻: %s", ccfg.res ? "使能" : "禁用");

    htx = create_thread(modeB_tx_thread, zc);
    fdcan_parser_reset(&parser);

    while (g_running) {
        uint32_t used = serial_used(sh);
        if (used > 0) {
            uint8_t tmp[4096];
            int n = serial_read_all(sh, tmp, (int)sizeof(tmp));
            if (n > 0)
                fdcan_parser_feed(&parser, tmp, n, on_serial_frame, (void *)"R1");
        } else {
            Sleep(2);
        }
    }
    g_running = 0;

    if (htx) {
        WaitForSingleObject(htx, 30000);
        CloseHandle(htx);
    }
    zcan_close(zc);
    zcan_close_device(dev);
    serial_close(sh);
}

static unsigned __stdcall mode_worker(void *arg)
{
    int mode = (int)(intptr_t)arg;
    if (mode == MODE_A)
        modeA_run();
    else if (mode == MODE_B)
        modeB_run();
    else
        pressure_run();
    g_running = 0;
    log_flush();  /* 测试线程结束, 确保日志写入文件 */
    return 0;
}

/* ---------------- 压力测试: 多串口+双CAN 同时双向收发 ----------------
 * 拓扑: 硬件CAN1/CAN2 + ZLG通道0/1 在同一CAN总线(广播域)。
 * 多个串口(TX1/TX2/...) + CAN0/CAN1 同时发随机帧, 所有接收端接收校验。
 * ------------------------------------------------------------------- */
typedef struct {
    int       kind;   /* 0=串口发送 1=CAN发送 */
    uintptr_t h;      /* serial句柄 或 ZcanCh* */
    const char *src;  /* 日志来源 */
} PressureTxArg;

#define MAX_CANCH 16   /* 压测最多CAN通道总数 */
typedef struct {
    ZcanCh *zc[MAX_CANCH];     /* 各CAN通道句柄 */
    char zsrc[MAX_CANCH][8];   /* 各通道日志来源 C0/C1/... */
    int nzc;
} PressureRxArg;

/* 单CAN通道独立接收线程参数 */
typedef struct {
    ZcanCh *zc;
    const char *src;
} CanRxArg;

/* 单串口独立接收线程参数 */
/* 串口事件驱动数据回调: 在库内部线程中调用, 解析数据并送入校验
 * 每个串口使用独立 parser, 避免并发竞争(两个COM口不会互相污染) */
__attribute__((unused)) static void on_serial_data(const uint8_t *data, int len, const char *src)
{
    static FdcanParser p1, p2;   /* R1/R2 各一个 */
    FdcanParser *pp = (src && src[1] == '2') ? &p2 : &p1;
    fdcan_parser_feed(pp, data, len, on_serial_frame, (void *)src);
}

static unsigned __stdcall pressure_tx_thread(void *arg)
{
    PressureTxArg *ta = (PressureTxArg *)arg;
    /* 线程本地随机数种子: 用句柄异或, 确保各线程 rand() 序列不同 */
    srand((unsigned)time(NULL) ^ (unsigned)((uintptr_t)ta->h >> 2));
    uint32_t seq = tx_rand_seed() ^ ((uint32_t)((uintptr_t)ta->h >> 2));
    uint64_t next_tick = 0;
    uint32_t sent = 0;

    while (g_running) {
        CanFrame f;
        gen_frame(seq, &g_gen, &f);
        tx_history_add(&f);
        if (ta->kind == 0) {
            uint8_t buf[FDCAN_MAX_FRAME];
            int n = fdcan_encode(&f, buf, (int)sizeof(buf));
            if (n > 0) {
                int wr = (int)serial_write(ta->h, buf, n);
                if (wr != n)
                    log_msg("警告", "%s 串口写入不完整 %d/%d", ta->src, wr < 0 ? 0 : wr, n);
            }
        } else {
            if (!zcan_transmit((ZcanCh *)ta->h, &f))
                log_msg("警告", "%s CAN发送失败", ta->src);
        }
        InterlockedIncrement64(&g_tx_cnt);
        log_tx_frame(ta->src, &f, sent, NULL, 0);
        seq++;
        sent++;

        if (g_gen.frame_count > 0 && (int)sent >= g_gen.frame_count)
            break;
        if (g_running)
            timer_sleep_until(&next_tick, (uint32_t)g_cfg.interval_ms);
    }
    return 0;
}

/* 单串口独立接收线程参数 */
typedef struct {
    uintptr_t sh;
    char src[8];               /* 日志来源 "R1"/"R2" */
} SerialRxArg;

/* 单串口轮询接收线程: 每个COM口一个线程, 与modeB一致的稳定路径 */
static unsigned __stdcall serial_rx_thread(void *arg)
{
    SerialRxArg *sa = (SerialRxArg *)arg;
    FdcanParser parser;
    uint8_t tmp[4096];

    fdcan_parser_reset(&parser);
    while (g_running) {
        if (serial_used(sa->sh) > 0) {
            int n = serial_read_all(sa->sh, tmp, (int)sizeof(tmp));
            if (n > 0)
                fdcan_parser_feed(&parser, tmp, n, on_serial_frame, (void *)sa->src);
        } else {
            Sleep(1);
        }
    }
    return 0;
}

/* 单CAN通道独立接收线程 */
static unsigned __stdcall can_rx_thread(void *arg)
{
    CanRxArg *ra = (CanRxArg *)arg;
    while (g_running) {
        CanFrame f;
        uint64_t ts;
        if (zcan_receive(ra->zc, &f, &ts, 0) > 0)
            on_rx_frame(ra->src, &f, NULL, 0, ts);
        else
            Sleep(1);
    }
    return 0;
}

static void pressure_run(void)
{
    SerialCfg scfg;
    CanInitCfg ccfg;
    uintptr_t devs[MAX_CAN_DEVS] = { 0 };   /* 已打开的设备句柄(每设备一次) */
    char err[256];
    char serial_tx_src[MAX_SERIALS][8];   /* 串口发送源标签 TX1/TX2/..., 与串口索引对齐 */
    uintptr_t sh[MAX_SERIALS] = { 0 };
    /* serial_register_data_cb 在 serial_open 后调用, 注册事件驱动回调 */
    CanRxArg rxarg[MAX_CANCH];               /* 每个CAN通道独立接收参数 */
    SerialRxArg srxarg[MAX_SERIALS];           /* 每个串口轮询接收参数 */
    HANDLE h[MAX_SERIALS + MAX_CANCH +       /* TX线程: 串口 + CAN通道 */
             MAX_SERIALS + MAX_CANCH] = { 0 }; /* RX线程: 每串口 + 每CAN通道独立 */
    PressureTxArg tx[MAX_SERIALS + MAX_CANCH];
    PressureRxArg rx;
    int ntx = 0, nth = 0, ndev = 0;
    int nser, d, k, i;

    nser = g_cfg.ser_count;
    if (nser > MAX_SERIALS) nser = MAX_SERIALS;
    if (nser < 1 || g_cfg.serials[0].port[0] == 0) {
        log_msg("错误", "未配置串口, 请先在串口配置中添加");
        return;
    }
    if (g_cfg.cdev_count < 1) {
        log_msg("错误", "未配置CAN设备, 请先在CAN配置中添加");
        return;
    }

    /* 接收上下文初始化(必须先于通道填充) */
    memset(&rx, 0, sizeof(rx));

    /* 打开各CAN设备(每设备只打开一次)并初始化其所有通道 */
    for (d = 0; d < g_cfg.cdev_count && d < MAX_CAN_DEVS; d++) {
        CanDevItem *cd = &g_cfg.cdevs[d];
        uintptr_t dev = 0;
        if (cd->nch < 1 || cd->dev_type == 0)
            continue;
        dev = zcan_open_device(cd->dev_type, cd->dev_index, err, sizeof(err));
        if (!dev) {
            log_msg("错误", "%s", err);
            continue;
        }
        if (ndev < MAX_CAN_DEVS)
            devs[ndev++] = dev;
        log_msg("信息", "CAN设备已打开: %s", zcan_dev_type_name(cd->dev_type));
        for (k = 0; k < cd->nch && rx.nzc < MAX_CANCH; k++) {
            ch_to_ccfg(&cd->ch[k], cd->ch[k].channel, &ccfg);
            rx.zc[rx.nzc] = zcan_init_channel(dev, &ccfg, err, sizeof(err));
            if (!rx.zc[rx.nzc]) {
                log_msg("错误", "CAN通道%d启动失败: %s", ccfg.channel, err);
                continue;
            }
            snprintf(rx.zsrc[rx.nzc], sizeof(rx.zsrc[0]), "C%d", rx.nzc);
            log_msg("信息", "CAN通道%d已启动: %s", ccfg.channel,
                    zcan_dev_type_name(cd->dev_type));
            /* CAN发送源 */
            tx[ntx].kind = 1;
            tx[ntx].h = (uintptr_t)rx.zc[rx.nzc];
            tx[ntx].src = rx.zsrc[rx.nzc];
            ntx++;
            rx.nzc++;
        }
    }
    if (rx.nzc == 0) {
        log_msg("错误", "没有可用的CAN通道, 请检查CAN设备配置");
        for (i = 0; i < ndev; i++)
            if (devs[i]) zcan_close_device(devs[i]);
        return;
    }

    /* 打开所有串口(事件驱动, 无需 RX 线程) */
    for (i = 0; i < nser; i++) {
        if (g_cfg.serials[i].port[0] == 0) continue;
        scfg = g_cfg.serials[i];
        sh[i] = serial_open(&scfg, err, sizeof(err));
        if (!sh[i]) {
            log_msg("错误", "串口%d[%s]打开失败: %s", i, scfg.port, err);
            continue;
        }
        log_msg("信息", "串口%d %s 已打开 (句柄=%p)", i + 1, scfg.port, (void *)sh[i]);
        /*serial_register_data_cb(sh[i], on_serial_data, serial_tx_src[i]);*/  /* 事件驱动: 暂注释, 压测用轮询 */
    }

    /* 发送线程: 每个串口一个 + 每个CAN通道一个 */
    for (i = 0; i < nser; i++) {
        if (!sh[i]) continue;
        tx[ntx].kind = 0;
        tx[ntx].h = sh[i];
        /* TX标签与串口索引对齐 */
        snprintf(serial_tx_src[i], sizeof(serial_tx_src[i]), "TX%d", i + 1);
        tx[ntx].src = serial_tx_src[i];
        log_msg("信息", "发送源 %s <-> 串口%d %s", tx[ntx].src,
                i + 1, g_cfg.serials[i].port);
        ntx++;
    }

    /* 每串口独立轮询接收线程 */
    for (i = 0; i < nser; i++) {
        if (!sh[i]) continue;
        srxarg[i].sh = sh[i];
        snprintf(srxarg[i].src, sizeof(srxarg[i].src), "R%d", i + 1);
        h[nth++] = create_thread(serial_rx_thread, &srxarg[i]);
    }
    /* 每CAN通道独立接收线程 */
    for (i = 0; i < rx.nzc; i++) {
        rxarg[i].zc = rx.zc[i];
        rxarg[i].src = rx.zsrc[i];
        h[nth++] = create_thread(can_rx_thread, &rxarg[i]);
    }
    for (i = 0; i < ntx; i++)
        h[nth++] = create_thread(pressure_tx_thread, &tx[i]);
    log_msg("信息", "压力测试启动: %d个发送源 + %d个接收线程(%d串口+%dCAN)", ntx,
            nser + rx.nzc, nser, rx.nzc);

    while (g_running)
        Sleep(100);
    g_running = 0;

    for (i = 0; i < nth; i++) {
        if (h[i]) {
            WaitForSingleObject(h[i], 30000);
            CloseHandle(h[i]);
        }
    }
    for (i = 0; i < rx.nzc; i++)
        if (rx.zc[i]) zcan_close(rx.zc[i]);
    for (i = 0; i < ndev; i++)
        if (devs[i]) zcan_close_device(devs[i]);
    for (i = 0; i < nser; i++)
        if (sh[i]) serial_close(sh[i]);
}
static void logview_run(void)
{
    HANDLE hCon = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    const char *filters[4] = { "TX1|R1", "TX2|R2", "CAN0|RC0|C0", "CAN1|RC1|C1" };
    int col_start[4] = { 1, 29, 57, 85 };
    char last_lines[4][12][256];
    int last_count[4] = { 0 };
    int i;

    GetConsoleMode(hCon, &mode);
    SetConsoleMode(hCon, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    WriteConsoleA(hCon, "\033[2J", 4, NULL, NULL);

    WriteConsoleA(hCon, "\033[1;1H\033[44m\033[97m  COM1 (TX1/R1)   \033[0m", 30, NULL, NULL);
    WriteConsoleA(hCon, "\033[1;29H\033[44m\033[97m  COM2 (TX2/R2)   \033[0m", 30, NULL, NULL);
    WriteConsoleA(hCon, "\033[1;57H\033[44m\033[97m  CAN0 (CAN0/RC0) \033[0m", 31, NULL, NULL);
    WriteConsoleA(hCon, "\033[1;85H\033[44m\033[97m  CAN1 (CAN1/RC1) \033[0m", 31, NULL, NULL);

    memset(last_lines, 0, sizeof(last_lines));

    while (1) {
        FILE *fp = fopen("comwithall.log", "r");
        if (fp) {
            char buf[1024];
            while (fgets(buf, sizeof(buf), fp)) {
                int len = (int)strlen(buf);
                while (len > 0 && (buf[len-1] == '\n' || buf[len-1] == '\r'))
                    buf[--len] = 0;
                for (i = 0; i < 4; i++) {
                    if (strstr(buf, filters[i])) {
                        snprintf(last_lines[i][last_count[i] % 12],
                                 sizeof(last_lines[i][0]), "%s", buf);
                        last_count[i]++;
                    }
                }
            }
            fclose(fp);
        }

        for (i = 0; i < 4; i++) {
            int y, col = col_start[i];
            int cnt = last_count[i];
            int show = cnt > 12 ? 12 : cnt;
            for (y = 0; y < 12; y++) {
                char ansi[32];
                snprintf(ansi, sizeof(ansi), "\033[%d;%dH\033[K", 3 + y, col);
                WriteConsoleA(hCon, ansi, (DWORD)strlen(ansi), NULL, NULL);
                if (y < show) {
                    int idx = (cnt - show + y) % 12;
                    int slen = (int)strlen(last_lines[i][idx]);
                    if (slen > 27) slen = 27;
                    WriteConsoleA(hCon, last_lines[i][idx], (DWORD)slen, NULL, NULL);
                }
            }
        }
        Sleep(500);
    }
}

/* 启动日志查看窗口(独立控制台, 4分格显示) */
static void open_log_window(void)
{
    char cmd[1024];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    snprintf(cmd, sizeof(cmd), "\"%s\" --logview", "comwithall.exe");
    if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE,
                       CREATE_NEW_CONSOLE, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

/* ---------------- 测试控制 ---------------- */
static void start_test(int mode)
{
    if (g_running) {
        printf("测试已在运行中, 请先停止(命令7)\n");
        return;
    }
    if (g_mode_thread) {
        CloseHandle(g_mode_thread);
        g_mode_thread = NULL;
    }
    config_to_gen(&g_cfg, &g_gen);
    g_tx_cnt = g_rx_cnt = g_ok_cnt = g_mismatch_cnt = g_noseq_cnt = 0;
    tx_history_init();
    verify_reset();
    g_ts_base_dev = 0;
    g_mode = mode;
    g_running = 1;
    g_mode_thread = create_thread(mode_worker, (void *)(intptr_t)mode);
    if (!g_mode_thread) {
        g_running = 0;
        g_mode = 0;
        printf("创建测试线程失败\n");
        return;
    }
    printf("测试已启动: %s\n",
           mode == MODE_A ? "串口发送 -> CAN接收" :
           mode == MODE_B ? "CAN发送 -> 串口接收" : "压力测试(多串口+双CAN双向)");
    Sleep(200);
    open_log_window();
}

static void stop_test(void)
{
    if (!g_running) {
        printf("当前没有运行中的测试\n");
        return;
    }
    g_running = 0;
    WaitForSingleObject(g_mode_thread, 30000);
    CloseHandle(g_mode_thread);
    g_mode_thread = NULL;
    g_mode = 0;
    log_flush();  /* 将测试日志写入文件 */
    printf("测试已停止。汇总: TX=%I64d RX=%I64d 一致=%I64d 不一致=%I64d 无序列号=%I64d\n",
           (long long)g_tx_cnt, (long long)g_rx_cnt, (long long)g_ok_cnt,
           (long long)g_mismatch_cnt, (long long)g_noseq_cnt);
}

/* ---------------- 日志操作 ---------------- */
static void menu_log(void)
{
    char line[64];
    int cmd;

    printf("\n--- 日志操作 ---\n");
    printf(" 1 查看日志尾部\n 2 清除日志\n 0 返回\n请选择: ");
    fflush(stdout);
    read_line(line, sizeof(line));
    cmd = (int)strtol(line, NULL, 0);

    if (cmd == 1) {
        FILE *fp = fopen(g_cfg.log_file, "r");
        if (fp) {
            long sz, start;
            size_t n;
            char *buf;
            long want = 6000;
            fseek(fp, 0, SEEK_END);
            sz = ftell(fp);
            start = sz > want ? sz - want : 0;
            buf = (char *)malloc((size_t)(want + 2));
            if (buf) {
                fseek(fp, start, SEEK_SET);
                n = fread(buf, 1, (size_t)want, fp);
                buf[n] = 0;
                if (start > 0) {
                    char *p = buf;
                    while (*p && *p != '\n') p++;
                    printf("%s", p);
                } else {
                    printf("%s", buf);
                }
                if (n > 0 && buf[n - 1] != '\n')
                    printf("\n");
                free(buf);
            }
            fclose(fp);
        } else {
            printf("日志文件不可读: %s\n", g_cfg.log_file);
        }
    } else if (cmd == 2) {
        FILE *fp = fopen(g_cfg.log_file, "w");
        if (fp) fclose(fp);
        printf("日志已清除\n");
    }
}
static void print_config(void)
{
    int i;
    printf("\n--- 当前配置 ---\n");
    printf("串口列表(%d):\n", g_cfg.ser_count);
    for (i = 0; i < g_cfg.ser_count; i++)
        printf("  [%d] %s @ %d (%d位/%s校验/%s停止)\n", i,
               g_cfg.serials[i].port, g_cfg.serials[i].baud,
               g_cfg.serials[i].databits,
               parity_name(g_cfg.serials[i].parity),
               stop_name(g_cfg.serials[i].stopbits));
    printf("CAN设备列表(%d):\n", g_cfg.cdev_count);
    for (i = 0; i < g_cfg.cdev_count; i++) {
        int k;
        printf("  [%d] %s(类型%d) 索引%d  通道数=%d\n", i,
               zcan_dev_type_name(g_cfg.cdevs[i].dev_type),
               g_cfg.cdevs[i].dev_type, g_cfg.cdevs[i].dev_index,
               g_cfg.cdevs[i].nch);
        for (k = 0; k < g_cfg.cdevs[i].nch && k < MAX_CH_PER_DEV; k++) {
            printf("       ch[%d] 通道号=%d %s 经典%d / FD仲裁%d 数据%d 电阻=%s\n", k,
                   g_cfg.cdevs[i].ch[k].channel,
                   g_cfg.cdevs[i].ch[k].fd ? "CANFD" : "经典",
                   g_cfg.cdevs[i].ch[k].baud,
                   g_cfg.cdevs[i].ch[k].fd_arb_baud,
                   g_cfg.cdevs[i].ch[k].fd_data_baud,
                   g_cfg.cdevs[i].ch[k].res ? "使能" : "禁用");
        }
    }
    printf("发送: 周期=%dms 帧长=%d~%d\n", g_cfg.interval_ms, g_cfg.len_min, g_cfg.len_max);
    printf("      随机: 标准/扩展=%d 数据/远程=%d BRS=%d 经典/FD=%d 帧数=%d\n",
           g_cfg.rnd_xtd, g_cfg.rnd_rtr, g_cfg.rnd_brs, g_cfg.rnd_fd, g_cfg.frame_count);
    printf("日志: %s (配置文件: comwithall.ini)\n", g_cfg.log_file);
}

static void print_status(void)
{
    char baudstr[128];
    int i;

    printf("\n============================================================\n");
    printf("         串口 <-> CAN 转换工具  ComWithAll v1.0\n");
    printf("============================================================\n");
    if (g_running)
        printf("状态: 测试运行中 [%s]\n",
               g_mode == MODE_A ? "串口发送 -> CAN接收" :
               g_mode == MODE_B ? "CAN发送 -> 串口接收" : "压力测试(双向多源)");
    else
        printf("状态: 空闲\n");

    if (g_cfg.ser_count > 0) {
        for (i = 0; i < g_cfg.ser_count; i++) {
            if (g_cfg.serials[i].port[0] == 0) continue;
            printf("串口%d: %s @ %d (%d位/%s校验/%s停止)\n",
                   i + 1, g_cfg.serials[i].port, g_cfg.serials[i].baud,
                   g_cfg.serials[i].databits,
                   parity_name(g_cfg.serials[i].parity),
                   stop_name(g_cfg.serials[i].stopbits));
        }
    } else {
        printf("串口: 未配置\n");
    }

    for (i = 0; i < g_cfg.cdev_count; i++) {
        int k;
        printf("CAN%d: %s[%d] 通道数=%d\n", i + 1,
               zcan_dev_type_name(g_cfg.cdevs[i].dev_type),
               g_cfg.cdevs[i].dev_index, g_cfg.cdevs[i].nch);
        for (k = 0; k < g_cfg.cdevs[i].nch && k < MAX_CH_PER_DEV; k++) {
            if (g_cfg.cdevs[i].ch[k].fd)
                snprintf(baudstr, sizeof(baudstr), "CANFD %d/%d",
                         g_cfg.cdevs[i].ch[k].fd_arb_baud, g_cfg.cdevs[i].ch[k].fd_data_baud);
            else
                snprintf(baudstr, sizeof(baudstr), "经典CAN %d", g_cfg.cdevs[i].ch[k].baud);
            printf("   ch[%d] 通道号=%d %s 终端电阻=%s\n", k,
                   g_cfg.cdevs[i].ch[k].channel, baudstr,
                   g_cfg.cdevs[i].ch[k].res ? "使能" : "禁用");
        }
    }

    printf("发送: 周期%ums 帧长%d~%d 随机[标准/扩展:%s 数据/远程:%s BRS:%s] 帧数:%d\n",
           g_cfg.interval_ms, g_cfg.len_min, g_cfg.len_max,
           g_cfg.rnd_xtd ? "开" : "关", g_cfg.rnd_rtr ? "开" : "关",
           g_cfg.rnd_brs ? "开" : "关",
           g_cfg.frame_count == 0 ? -1 : g_cfg.frame_count);
    if (g_running)
        printf("统计: TX=%I64d RX=%I64d 一致=%I64d 不一致=%I64d 无序列号=%I64d\n",
               (long long)g_tx_cnt, (long long)g_rx_cnt, (long long)g_ok_cnt,
               (long long)g_mismatch_cnt, (long long)g_noseq_cnt);
    printf("------------------------------------------------------------\n");
}

static void print_menu(void)
{
    printf(" 1  串口配置             2  CAN配置\n");
    printf(" 3  发送参数配置         4  枚举可用串口\n");
    printf(" 5  启动测试: 串口发送 -> CAN接收\n");
    printf(" 6  启动测试: CAN发送 -> 串口接收\n");
    printf(" 7  停止测试\n");
    printf(" 8  显示当前配置\n");
    printf(" 9  日志操作\n");
    printf(" 10 启动压力测试(多串口+双CAN同时双向)\n");
    printf(" 0  保存配置并退出\n");
    printf("请选择: ");
    fflush(stdout);
}

int main(int argc, char *argv[])
{
    char line[64];

    if (argc > 1 && strcmp(argv[1], "--logview") == 0) {
        logview_run();
        return 0;
    }

    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);

    timer_init();
    srand((unsigned)time(NULL));  /* 系统随机数种子, 确保每次测试帧不同 */
    config_default(&g_cfg);
    if (config_load(&g_cfg, "comwithall.ini"))
        printf("已从 comwithall.ini 加载配置\n");
    else
        printf("未找到 comwithall.ini, 使用默认配置\n");
    config_to_gen(&g_cfg, &g_gen);
    tx_history_init();
    log_init(g_cfg.log_file);

    printf("ComWithAll 串口<->CAN转换工具启动...\n");
    printf("日志文件: %s\n", g_cfg.log_file);

    for (;;) {
        int cmd;

        print_status();
        print_menu();
        read_line(line, sizeof(line));
        cmd = (int)strtol(line, NULL, 0);

        if (g_running && (cmd == 1 || cmd == 2 || cmd == 3 || cmd == 5 || cmd == 6 || cmd == 10)) {
            printf("测试运行中, 请先停止测试(命令7)\n");
            continue;
        }

        switch (cmd) {
        case 1: menu_serial(); break;
        case 2: menu_can(); break;
        case 3: menu_send(); break;
        case 4: menu_list_ports(); break;
        case 5: start_test(MODE_A); break;
        case 6: start_test(MODE_B); break;
        case 7: stop_test(); break;
        case 8: print_config(); break;
        case 9: menu_log(); break;
        case 10: start_test(MODE_C); break;
        case 0:
            if (g_running) {
                printf("测试仍在运行, 正在停止...\n");
                g_running = 0;
                if (g_mode_thread) {
                    WaitForSingleObject(g_mode_thread, 30000);
                    CloseHandle(g_mode_thread);
                    g_mode_thread = NULL;
                }
                g_mode = 0;
            } else if (g_mode_thread) {
                CloseHandle(g_mode_thread);
                g_mode_thread = NULL;
            }
            config_save(&g_cfg, "comwithall.ini");
            printf("配置已保存到 comwithall.ini, 再见。\n");
            goto exit_loop;
        default:
            if (line[0]) printf("无效命令\n");
        }
    }

exit_loop:
    log_close();
    timer_deinit();
    return 0;
}
