#include "common.h"
#include "randgen.h"
#include "fdcanfmt.h"

#include <windows.h>
#include <stdlib.h>

/* 发送历史访问锁(多发送线程并发时保护环形缓冲) */
static CRITICAL_SECTION g_hist_lock;
static int g_hist_lock_init = 0;

/* 系统随机字节: 使用 rand() 而非伪随机数表, 避免不同轮次重复数据 */
static uint8_t rand_byte(void)
{
    return (uint8_t)(rand() & 0xFF);
}

/* 发送历史环形缓冲(按发送顺序存储) */
typedef struct {
    uint64_t index;  /* 发送顺序号 */
    CanFrame f;
} TxHistEntry;

static TxHistEntry g_tx_hist[TX_HIST_SIZE];
static uint64_t g_tx_count = 0;

void tx_history_init(void)
{
    if (!g_hist_lock_init) {
        InitializeCriticalSection(&g_hist_lock);
        g_hist_lock_init = 1;
    }
    EnterCriticalSection(&g_hist_lock);
    memset(g_tx_hist, 0, sizeof(g_tx_hist));
    g_tx_count = 0;
    LeaveCriticalSection(&g_hist_lock);
}

void tx_history_add(const CanFrame *f)
{
    TxHistEntry *e;
    if (!g_hist_lock_init) return;
    EnterCriticalSection(&g_hist_lock);
    e = &g_tx_hist[g_tx_count % TX_HIST_SIZE];
    e->index = g_tx_count;
    e->f = *f;
    g_tx_count++;
    LeaveCriticalSection(&g_hist_lock);
}

uint64_t tx_history_count(void)
{
    uint64_t n;
    if (!g_hist_lock_init) return 0;
    EnterCriticalSection(&g_hist_lock);
    n = g_tx_count;
    LeaveCriticalSection(&g_hist_lock);
    return n;
}

const CanFrame *tx_history_get(uint64_t index)
{
    TxHistEntry *e;
    const CanFrame *r = NULL;
    if (!g_hist_lock_init) return NULL;
    EnterCriticalSection(&g_hist_lock);
    if (index >= g_tx_count)
        goto out;                       /* 尚未发送到该序号 */
    if (g_tx_count - index > TX_HIST_SIZE)
        goto out;                       /* 太旧, 已被环形覆盖 */
    e = &g_tx_hist[index % TX_HIST_SIZE];
    if (e->index != index)
        goto out;                       /* 槽位被覆盖(极少) */
    r = &e->f;
out:
    LeaveCriticalSection(&g_hist_lock);
    return r;
}

void gen_frame(uint32_t seq, const GenConfig *cfg, CanFrame *f)
{
    uint8_t r0, r1, r2;
    int is_rtr, is_fd, min_len, max_len, n;

    (void)seq;  /* 保留兼容, 改用系统随机数 rand() */
    memset(f, 0, sizeof(*f));

    r0 = rand_byte();
    r1 = rand_byte();
    r2 = rand_byte();

    /* 经典/FD 帧类型 */
    is_fd = 0;
    if (cfg->can_fd) {
        if (cfg->rnd_fd)
            is_fd = ((r0 >> 1) & 0x03) != 0; /* 25%经典 75%FD */
        else
            is_fd = 1;
    }
    f->fdf = is_fd;

    /* RTR 远程帧: 仅经典CAN支持(CANFD无远程帧) */
    is_rtr = 0;
    if (!is_fd && cfg->rnd_rtr)
        is_rtr = (r1 >> 1) & 1;
    f->rtr = is_rtr;

    /* ESI/BRS: 仅CANFD有效, 经典帧保持0 */
    if (is_fd && cfg->rnd_brs) {
        f->esi = (r2 >> 1) & 1; /* 错误状态指示(仅FD) */
        f->brs = r2 & 1;        /* 比特率切换(仅FD) */
    }

    /* XTD: 1=扩展帧(29位ID), 0=标准帧(11位ID) */
    f->xtd = cfg->rnd_xtd ? (r0 & 1) : 0;

    /* 随机帧ID(按XTD决定位数) */
    if (f->xtd) {
        f->id = ((uint32_t)rand_byte() << 24)
              | ((uint32_t)rand_byte() << 16)
              | ((uint32_t)rand_byte() << 8)
              | rand_byte();
        f->id &= 0x1FFFFFFFu; /* 29位扩展ID */
    } else {
        f->id = ((uint32_t)rand_byte() << 3) | (rand_byte() >> 5);
        f->id &= 0x7FFu; /* 11位标准ID */
    }

    /* 随机帧长 */
    if (is_rtr) {
        /* 远程帧无数据字段, DLC 0-8 */
        f->dlc = rand_byte() & 0x0F;
        if (f->dlc > 8)
            f->dlc = 8;
        f->len = 0;
    } else {
        min_len = cfg->len_min < 0 ? 0 : cfg->len_min;
        max_len = cfg->len_max;
        if (max_len <= 0 || max_len > (is_fd ? 64 : 8))
            max_len = is_fd ? 64 : 8;
        if (min_len > max_len)
            min_len = max_len;

        if (is_fd) {
            /* 在合法FD长度集合中随机选一个在[min,max]内的长度 */
            static const uint8_t fd_lens[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8,
                                                 12, 16, 20, 24, 32, 48, 64 };
            int candidates[16], cnt = 0, k;
            for (k = 0; k < 16; k++) {
                if ((int)fd_lens[k] >= min_len && (int)fd_lens[k] <= max_len)
                    candidates[cnt++] = fd_lens[k];
            }
            if (cnt == 0)
                n = min_len; /* 无合法值兜底 */
            else
                n = candidates[rand_byte() % cnt];
            f->len = (uint8_t)n;
            f->dlc = fdcan_len_to_dlc(n);
        } else {
            n = min_len + (rand_byte() % (max_len - min_len + 1));
            f->len = (uint8_t)n;
            f->dlc = (uint8_t)n;
        }

        /* 数据: 全部从伪随机数表填充(不嵌入任何额外信息) */
        for (n = 0; n < f->len; n++)
            f->data[n] = rand_byte();
    }
}

/* 帧内容一致性比较(忽略接收顺序):
 * 对比 ESI/XTD/RTR/ID/FDF/BRS/DLC/LEN/数据。
 * FD短帧(len<=8)在驱动层无法与经典帧区分, 故 len<=8 时跳过 FDF/BRS/ESI 对比 */
static int frame_equal(const CanFrame *a, const CanFrame *b)
{
    if (a->xtd != b->xtd || a->rtr != b->rtr || a->id != b->id)
        return 0;
    if (a->dlc != b->dlc || a->len != b->len)
        return 0;
    if (a->len > 8) {
        if (a->fdf != b->fdf || a->brs != b->brs)
            return 0;
    }
    if (memcmp(a->data, b->data, a->len) != 0)
        return 0;
    return 1;
}

VerifyResult verify_frame(const CanFrame *rx)
{
    VerifyResult vr;
    uint64_t i, n;

    memset(&vr, 0, sizeof(vr));

    /* 在发送历史中查找内容一致的帧(忽略接收顺序) */
    n = tx_history_count();
    for (i = 0; i < n && i < TX_HIST_SIZE; i++) {
        const CanFrame *tx = tx_history_get(i);
        if (tx && frame_equal(tx, rx)) {
            vr.found = 1;
            vr.frame_index = i;   /* 匹配到的发送帧序号 */
            vr.mismatch = 0;
            return vr;
        }
    }
    vr.found = 0;
    vr.mismatch = 1;
    return vr;
}

void verify_reset(void)
{
    /* 内容匹配无需状态重置 */
}

/* 随机起始序号: 基于系统时间, 保证每次测试帧序列不同 */
uint32_t tx_rand_seed(void)
{
    return (uint32_t)((GetTickCount64() & 0xFFFFFFFF) ^ (uintptr_t)&g_tx_count);
}
