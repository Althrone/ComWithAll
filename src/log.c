#include "common.h"
#include "log.h"

#include <windows.h>
#include <process.h>
#include <stdarg.h>

#define LOG_RING_SIZE 4096    /* 日志行环形缓冲容量(通用日志) */
#define LOG_LINE_MAX  768     /* 单行最大长度 */
#define RX_LOG_MAX    8192    /* RX日志排序缓冲容量 */

typedef struct {
    char lines[LOG_RING_SIZE][LOG_LINE_MAX];
    int  head;
    int  count;
} LogRing;

/* RX日志专用排序缓冲区：按时间戳排序后输出 */
typedef struct {
    uint64_t ts_us;        /* 排序用的时间戳key */
    char     line[LOG_LINE_MAX];
} RxLogEntry;

static FILE *g_fp = NULL;
static CRITICAL_SECTION g_lock;
static int g_lock_init = 0;
static LogRing g_ring;
static RxLogEntry g_rx_log[RX_LOG_MAX];
static volatile int g_rx_log_count = 0;
static HANDLE g_flush_thread = NULL;
static volatile int g_flush_running = 0;

/* 系统当前UTC时间(微秒, 自1601) */
uint64_t log_utc_now_us(void)
{
    FILETIME ft;
    ULARGE_INTEGER li;
    GetSystemTimeAsFileTime(&ft);
    li.LowPart = ft.dwLowDateTime;
    li.HighPart = ft.dwHighDateTime;
    return li.QuadPart / 10; /* 100ns -> us */
}

/* 微秒转UTC字符串(精确到微秒): YYYY-MM-DD HH:MM:SS.mmmuuu */
static void us_to_str(uint64_t us, char *buf, size_t sz)
{
    FILETIME ft;
    SYSTEMTIME st;
    ULARGE_INTEGER li;

    li.QuadPart = us * 10;
    ft.dwLowDateTime = li.LowPart;
    ft.dwHighDateTime = li.HighPart;
    FileTimeToSystemTime(&ft, &st); /* FILETIME为UTC基准 */
    snprintf(buf, sz, "%04d-%02d-%02d %02d:%02d:%02d.%03u%03u",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
             (unsigned)st.wMilliseconds, (unsigned)(us % 1000));
}

/* 写入环形缓冲(带指定时间戳) */
static void log_write(const char *ts, const char *tag, const char *line)
{
    int idx;

    if (!g_lock_init)
        return;
    EnterCriticalSection(&g_lock);
    if (g_ring.count >= LOG_RING_SIZE) {
        /* 缓冲满则丢弃最旧一行 */
        g_ring.head = (g_ring.head + 1) % LOG_RING_SIZE;
        g_ring.count--;
    }
    idx = (g_ring.head + g_ring.count) % LOG_RING_SIZE;
    snprintf(g_ring.lines[idx], LOG_LINE_MAX, "[%s] %-6s %s", ts, tag, line);
    g_ring.count++;
    LeaveCriticalSection(&g_lock);
}

void log_msg(const char *tag, const char *fmt, ...)
{
    va_list ap;
    char line[LOG_LINE_MAX];
    char ts[48];

    if (!g_lock_init)
        return;

    us_to_str(log_utc_now_us(), ts, sizeof(ts));
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    log_write(ts, tag, line);
}

/* RX日志排序比较函数 */
static int rx_log_cmp(const void *a, const void *b)
{
    const RxLogEntry *ea = (const RxLogEntry *)a;
    const RxLogEntry *eb = (const RxLogEntry *)b;
    if (ea->ts_us < eb->ts_us) return -1;
    if (ea->ts_us > eb->ts_us) return 1;
    return 0;
}

/* 把环形缓冲中的日志批量输出到控制台和文件 */
static void log_flush_all(void)
{
    int i, n;

    if (!g_lock_init)
        return;
    EnterCriticalSection(&g_lock);

    /* 1. 排序并输出RX日志(按时间戳升序) */
    if (g_rx_log_count > 1)
        qsort(g_rx_log, g_rx_log_count, sizeof(RxLogEntry), rx_log_cmp);
    for (i = 0; i < g_rx_log_count; i++) {
        printf("%s\n", g_rx_log[i].line);
        if (g_fp)
            fprintf(g_fp, "%s\n", g_rx_log[i].line);
    }
    g_rx_log_count = 0;

    /* 2. 输出环形缓冲区通用日志(TX/消息等, 保持原顺序) */
    n = g_ring.count;
    for (i = 0; i < n; i++) {
        int idx = (g_ring.head + i) % LOG_RING_SIZE;
        printf("%s\n", g_ring.lines[idx]);
        if (g_fp)
            fprintf(g_fp, "%s\n", g_ring.lines[idx]);
    }
    if (g_fp)
        fflush(g_fp);
    g_ring.head = (g_ring.head + n) % LOG_RING_SIZE;
    g_ring.count = 0;

    LeaveCriticalSection(&g_lock);
}

/* 后台日志刷新线程: 周期性批量刷出, 避免阻塞发送线程 */
static unsigned __stdcall log_flush_thread(void *arg)
{
    (void)arg;
    while (g_flush_running) {
        Sleep(100);
        log_flush_all();
    }
    log_flush_all(); /* 退出前刷完 */
    return 0;
}

void log_init(const char *file)
{
    if (!g_lock_init) {
        InitializeCriticalSection(&g_lock);
        g_lock_init = 1;
        memset(&g_ring, 0, sizeof(g_ring));
        g_rx_log_count = 0;
    }
    if (file && file[0]) {
        g_fp = fopen(file, "w");  /* 追加写入, 不覆盖已有日志 */
        if (g_fp)
            setvbuf(g_fp, NULL, _IONBF, 0);
        else
            fprintf(stderr, "[log] 无法打开日志文件 %s\n", file);
    }
    if (!g_flush_thread) {
        g_flush_running = 1;
        g_flush_thread = (HANDLE)_beginthreadex(NULL, 0, log_flush_thread, NULL, 0, NULL);
    }
}

void log_flush(void)
{
    log_flush_all();
}

void log_close(void)
{
    if (g_flush_thread) {
        g_flush_running = 0;
        WaitForSingleObject(g_flush_thread, 3000);
        CloseHandle(g_flush_thread);
        g_flush_thread = NULL;
    }
    log_flush_all();
    if (g_fp) {
        fclose(g_fp);
        g_fp = NULL;
    }
    if (g_lock_init) {
        DeleteCriticalSection(&g_lock);
        g_lock_init = 0;
    }
}

static const char *vrf_str(const VerifyResult *vr)
{
    if (!vr->found)
        return "未找到对应发送帧(丢帧/错位)";
    if (!vr->mismatch)
        return "一致";
    {
        static char buf[128];
        char *p = buf;
        *p = 0;
        if (vr->mask & VM_ESI)  p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "ESI ");
        if (vr->mask & VM_XTD)  p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "XTD ");
        if (vr->mask & VM_RTR)  p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "RTR ");
        if (vr->mask & VM_ID)   p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "ID ");
        if (vr->mask & VM_FDF)  p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "FDF ");
        if (vr->mask & VM_BRS)  p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "BRS ");
        if (vr->mask & VM_DLC)  p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "DLC ");
        if (vr->mask & VM_LEN)  p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "LEN ");
        if (vr->mask & VM_DATA) p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "DATA ");
        snprintf(p, sizeof(buf) - (size_t)(p - buf), "不一致");
        return buf;
    }
}

/* 日志来源字符串→通道号(用于分屏显示) */

void log_tx_frame(const char *src, const CanFrame *f, uint64_t frame_index,
                  const uint8_t *raw, int raw_len)
{
    char s[256];
    char s2[640];
    (void)raw;
    (void)raw_len;
    frame_to_string(f, s, sizeof(s));
    snprintf(s2, sizeof(s2), "#%-6d\t%s\t%s", (int)frame_index, src, s);
    log_msg("TX", "%s", s2);
}

void log_rx_frame(const char *src, const CanFrame *f, const VerifyResult *vr,
                  uint64_t ts_us, const uint8_t *raw, int raw_len)
{
    char ts[48];
    char s[256];
    char s2[768];
    uint64_t usec = ts_us ? ts_us : log_utc_now_us();

    (void)raw;
    (void)raw_len;
    frame_to_string(f, s, sizeof(s));
    us_to_str(usec, ts, sizeof(ts));
    snprintf(s2, sizeof(s2), "[%s] %-6s #%-6d\t%s\t%s\t%s", ts, "RX",
             (int)vr->frame_index, src, s, vrf_str(vr));

    /* 存储到RX排序缓冲区(按时间戳排序后输出) */
    EnterCriticalSection(&g_lock);
    if (g_rx_log_count < RX_LOG_MAX) {
        g_rx_log[g_rx_log_count].ts_us = usec;
        strncpy(g_rx_log[g_rx_log_count].line, s2, LOG_LINE_MAX - 1);
        g_rx_log[g_rx_log_count].line[LOG_LINE_MAX - 1] = 0;
        g_rx_log_count++;
    } else {
        /* 缓冲满则丢弃最旧条目(索引0, 覆盖后整体前移) */
        memmove(g_rx_log, g_rx_log + 1, (RX_LOG_MAX - 1) * sizeof(RxLogEntry));
        g_rx_log[RX_LOG_MAX - 1].ts_us = usec;
        strncpy(g_rx_log[RX_LOG_MAX - 1].line, s2, LOG_LINE_MAX - 1);
        g_rx_log[RX_LOG_MAX - 1].line[LOG_LINE_MAX - 1] = 0;
    }
    LeaveCriticalSection(&g_lock);
}
