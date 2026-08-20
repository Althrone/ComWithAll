#include "common.h"
#include "fdcanfmt.h"

static const uint16_t fd_dlc_len_tbl[16] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64
};

int fdcan_dlc_to_len(uint8_t dlc)
{
    if (dlc > 15) dlc = 15;
    return fd_dlc_len_tbl[dlc];
}

uint8_t fdcan_len_to_dlc(int len)
{
    int d;
    if (len <= 8)
        return (uint8_t)(len < 0 ? 0 : len);
    for (d = 9; d <= 15; d++) {
        if (fd_dlc_len_tbl[d] >= len)
            return (uint8_t)d;
    }
    return 15;
}


/* 数据段线上字节数: 按 DLCtoBytes 表(与 MCU ParseCanDataLen 一致) 4 字节对齐
 * 经典帧 DLC>8 时数据长度按 FD 表取(与 MCU 发送侧一致) */
static int data_wire_len(const CanFrame *f)
{
    int dlen = fd_dlc_len_tbl[f->dlc & 0x0F];
    return ((dlen + 3) / 4) * 4;
}

int fdcan_encode(const CanFrame *f, uint8_t *out, int max_out)
{
    uint32_t r0, r1;
    int dlen, i;

    if (!f || !out || max_out < FDCAN_HEAD_LEN)
        return -1;

    dlen = data_wire_len(f);
    if (FDCAN_HEAD_LEN + dlen > max_out)
        return -1;

    r0 = ((uint32_t)(f->esi & 1) << 31)
       | ((uint32_t)(f->xtd & 1) << 30)
       | ((uint32_t)(f->rtr & 1) << 29);
    if (f->xtd)
        r0 |= f->id & 0x1FFFFFFFu;                 /* 扩展帧: 29位ID直接放 ID[28:0] */
    else
        r0 |= ((uint32_t)(f->id & 0x7FFu)) << 18;  /* 标准帧: 11位ID放 ID[28:18] */
    r1 = ((uint32_t)(f->anmf & 1) << 31)
       | ((uint32_t)(f->fidx & 0x7F) << 24)
       | ((uint32_t)(f->fdf & 1) << 21)
       | ((uint32_t)(f->brs & 1) << 20)
       | ((uint32_t)(f->dlc & 0x0F) << 16)
       | (f->rxts & 0xFFFFu);

    /* R0/R1 小端: 每32位字低字节在前 */
    out[0] = (uint8_t)r0;
    out[1] = (uint8_t)(r0 >> 8);
    out[2] = (uint8_t)(r0 >> 16);
    out[3] = (uint8_t)(r0 >> 24);
    out[4] = (uint8_t)r1;
    out[5] = (uint8_t)(r1 >> 8);
    out[6] = (uint8_t)(r1 >> 16);
    out[7] = (uint8_t)(r1 >> 24);

    /* 数据段: 字节顺序存放(data[0]在前), 超出 len 的部分补0 */
    for (i = 0; i < dlen; i++) {
        uint8_t b = (i < f->len) ? f->data[i] : 0;
        out[FDCAN_HEAD_LEN + i] = b;
    }
    return FDCAN_HEAD_LEN + dlen;
}

int fdcan_frame_len(const uint8_t *in, int in_len)
{
    int dlc;
    if (!in || in_len < FDCAN_HEAD_LEN)
        return 0;
    /* 与 MCU (CanUart) CAN->串口 发送侧一致:
     * MCU: HAL_UART_Transmit(..., 2*4 + DLCtoBytes[dlc], ...)
     * 帧长 = 8 + DLCtoBytes[dlc], 不按4字节对齐
     * (经典/FD 一律用 FD 长度表 {0,1,2,3,4,5,6,7,8,12,16,20,24,32,48,64}) */
    dlc = in[6] & 0x0F;
    return FDCAN_HEAD_LEN + fd_dlc_len_tbl[dlc];
}

int fdcan_decode(const uint8_t *in, int in_len, CanFrame *f)
{
    int total, dlen, i;
    uint32_t r0, r1;

    if (!in || !f)
        return 0;
    total = fdcan_frame_len(in, in_len);
    if (total <= 0 || total > in_len)
        return 0;

    memset(f, 0, sizeof(*f));

    /* R0/R1 小端 */
    r0 = (uint32_t)in[0] | ((uint32_t)in[1] << 8)
       | ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
    r1 = (uint32_t)in[4] | ((uint32_t)in[5] << 8)
       | ((uint32_t)in[6] << 16) | ((uint32_t)in[7] << 24);

    f->esi   = (int)((r0 >> 31) & 1);
    f->xtd   = (int)((r0 >> 30) & 1);
    f->rtr   = (int)((r0 >> 29) & 1);
    if (f->xtd)
        f->id = r0 & 0x1FFFFFFFu;
    else
        f->id = (r0 >> 18) & 0x7FFu; /* 标准帧: ID 在 ID[28:18] */

    f->anmf  = (int)((r1 >> 31) & 1);
    f->fidx  = (uint8_t)((r1 >> 24) & 0x7F);
    f->fdf   = (int)((r1 >> 21) & 1);
    f->brs   = (int)((r1 >> 20) & 1);
    f->dlc   = (uint8_t)((r1 >> 16) & 0x0F);
    f->rxts  = (uint16_t)(r1 & 0xFFFF);

    if (f->rtr)
        f->len = 0; /* 远程帧无数据 */
    else if (f->fdf)
        f->len = (uint8_t)fdcan_dlc_to_len(f->dlc);
    else
        f->len = (uint8_t)(f->dlc <= 8 ? f->dlc : 8);

    /* 数据: 字节顺序读取(含padding, 有效长度以 len 为准) */
    dlen = total - FDCAN_HEAD_LEN;
    for (i = 0; i < dlen && i < (int)sizeof(f->data); i++)
        f->data[i] = in[FDCAN_HEAD_LEN + i];
    return total;
}

void frame_to_string(const CanFrame *f, char *buf, size_t sz)
{
    char type[48];
    char datahex[192];
    int i, n;

    if (f->rtr)
        snprintf(type, sizeof(type), "%s%s%s", f->xtd ? "EXT" : "STD",
                 f->fdf ? "-FD" : "", "-RTR");
    else
        snprintf(type, sizeof(type), "%s%s%s", f->xtd ? "EXT" : "STD",
                 f->fdf ? "-FD" : "", f->brs ? "-BRS" : "");

    datahex[0] = 0;
    if (!f->rtr) {
        n = f->len > 32 ? 32 : (int)f->len;
        for (i = 0; i < n; i++) {
            if (i > 0)
                strncat(datahex, " ", sizeof(datahex) - strlen(datahex) - 1);
            char b[4];
            snprintf(b, sizeof(b), "%02X", f->data[i]);
            strncat(datahex, b, sizeof(datahex) - strlen(datahex) - 1);
        }
        if (f->len > 32)
            strncat(datahex, " ...", sizeof(datahex) - strlen(datahex) - 1);
    }

    snprintf(buf, sz, "ID=0x%X\tDLC=%d\tLEN=%d\t%s\t[%s]",
             f->id, f->dlc, f->len, type, f->rtr ? "无数据" : datahex);
}

void fdcan_parser_reset(FdcanParser *p)
{
    if (p) {
        p->len = 0;
        p->discard_cnt = 0;
    }
}

void fdcan_parser_feed(FdcanParser *p, const uint8_t *data, int n,
                       FdcanParserCb cb, void *ud)
{
    if (!p || !data || n <= 0)
        return;

    while (n > 0) {
        int room = (int)sizeof(p->buf) - p->len;
        int got = MIN(n, room);

        memcpy(p->buf + p->len, data, (size_t)got);
        p->len += got;
        data += got;
        n -= got;

        /* 循环解析缓冲区内所有完整帧 */
        for (;;) {
            int total;

            if (p->len < FDCAN_HEAD_LEN)
                break;
            total = fdcan_frame_len(p->buf, p->len);
            if (total <= 0) {
                /* 非法头部, 丢弃1字节重新同步 */
                memmove(p->buf, p->buf + 1, (size_t)(p->len - 1));
                p->len--;
                continue;
            }
            if (total > (int)sizeof(p->buf))
                total = (int)sizeof(p->buf);
            if (p->len < total)
                break; /* 帧不完整, 等待更多数据 */

            if (cb) {
                CanFrame f;
                fdcan_decode(p->buf, p->len, &f);
                cb(&f, p->buf, total, ud);
            }
            memmove(p->buf, p->buf + total, (size_t)(p->len - total));
            p->len -= total;
        }
    }
}
