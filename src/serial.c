#include "common.h"
#include "serial.h"
#include "cserialport.h"

/* 串口事件驱动上下文 */
#define MAX_SERIAL_EVENTS 8
typedef struct {
    i_handle_t handle;
    char src[16];               /* 拷贝来源标签, 避免悬垂指针 */
    void (*cb)(const uint8_t *data, int len, const char *src);
} SerialEventCtx;
static SerialEventCtx g_ev_ctx[MAX_SERIAL_EVENTS];
static int g_ev_count = 0;

/* 读事件回调(在库内部线程中执行) - 暂未启用, 保留供事件驱动调试 */
__attribute__((unused)) static void on_serial_read_event(i_handle_t handle, const char *portName, unsigned int readBufferLen)
{
    int i;
    uint8_t buf[4096];
    (void)portName;
    if (readBufferLen == 0) return;
    for (i = 0; i < g_ev_count; i++) {
        if (g_ev_ctx[i].handle == handle) {
            int n = CSerialPortReadAllData(handle, buf);
            if (n > 0 && g_ev_ctx[i].cb)
                g_ev_ctx[i].cb(buf, n, g_ev_ctx[i].src);
            return;
        }
    }
}

int serial_list_ports(PortEntry *out, int max)
{
    struct SerialPortInfoArray arr;
    unsigned int i;
    int cnt = 0;

    if (!out || max <= 0)
        return 0;

    memset(&arr, 0, sizeof(arr));
    CSerialPortAvailablePortInfosMalloc(&arr);
    for (i = 0; i < arr.size && cnt < max; i++) {
        snprintf(out[cnt].name, sizeof(out[cnt].name), "%s", arr.portInfo[i].portName);
        snprintf(out[cnt].desc, sizeof(out[cnt].desc), "%s", arr.portInfo[i].description);
        cnt++;
    }
    CSerialPortAvailablePortInfosFree(&arr);
    return cnt;
}

uintptr_t serial_open(const SerialCfg *cfg, char *err, size_t errsz)
{
    i_handle_t h;

    if (errsz) err[0] = 0;
    h = CSerialPortMalloc();
    if (!h) {
        if (errsz) snprintf(err, errsz, "CSerialPortMalloc 失败");
        return 0;
    }

    CSerialPortInit(h, cfg->port, cfg->baud, cfg->parity, cfg->databits,
                    cfg->stopbits, FlowNone, 4096);
    CSerialPortSetOperateMode(h, AsynchronousOperate);
    /* 事件驱动初始化(暂注释, 压测用轮询; 后续自行调试)
    CSerialPortSetReadIntervalTimeout(h, 0);
    CSerialPortSetMinByteReadNotify(h, 1);
    CSerialPortSetByteReadBufferFullNotify(h, 4);
    */

    if (!CSerialPortOpen(h)) {
        if (errsz)
            snprintf(err, errsz, "打开串口失败: %s", CSerialPortGetLastErrorMsg(h));
        CSerialPortFree(h);
        return 0;
    }
    /* 注册事件驱动读回调(暂注释, 压测用轮询)
    CSerialPortConnectReadEvent(h, on_serial_read_event); */
    return (uintptr_t)h;
}

/* 注册串口数据回调(在事件驱动回调中调用) */
int serial_register_data_cb(uintptr_t h, void (*cb)(const uint8_t *data, int len, const char *src), const char *src)
{
    int i;
    if (g_ev_count >= MAX_SERIAL_EVENTS) return -1;
    for (i = 0; i < g_ev_count; i++) {
        if (g_ev_ctx[i].handle == (i_handle_t)h) return -1;
    }
    i = g_ev_count++;
    g_ev_ctx[i].handle = (i_handle_t)h;
    snprintf(g_ev_ctx[i].src, sizeof(g_ev_ctx[i].src), "%s", src ? src : "?");
    g_ev_ctx[i].cb = cb;
    return 0;
}

void serial_close(uintptr_t h)
{
    int i;
    if (!h)
        return;
    /* 先断开读事件, 避免关闭后回调使用已释放句柄 */
    CSerialPortDisconnectReadEvent((i_handle_t)h);
    CSerialPortClose((i_handle_t)h);
    /* 清除注册表 */
    for (i = 0; i < g_ev_count; i++) {
        if (g_ev_ctx[i].handle == (i_handle_t)h) {
            memmove(&g_ev_ctx[i], &g_ev_ctx[i + 1],
                    (size_t)(g_ev_count - i - 1) * sizeof(g_ev_ctx[0]));
            g_ev_count--;
            break;
        }
    }
    CSerialPortFree((i_handle_t)h);
}

int serial_write(uintptr_t h, const uint8_t *d, int n)
{
    int wr;
    if (!h || !d || n <= 0)
        return -1;
    wr = CSerialPortWriteData((i_handle_t)h, d, n);
    if (wr < 0)
        fprintf(stderr, "[ser] 写入失败: %s\n",
                CSerialPortGetLastErrorMsg((i_handle_t)h));
    return wr;
}

int serial_read_all(uintptr_t h, uint8_t *d, int max)
{
    if (!h || !d || max <= 0)
        return -1;
    return CSerialPortReadAllData((i_handle_t)h, d);
}

uint32_t serial_used(uintptr_t h)
{
    if (!h)
        return 0;
    return CSerialPortGetReadBufferUsedLen((i_handle_t)h);
}
