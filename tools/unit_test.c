/* 单元测试: fdcanfmt + randgen (无需硬件) */
#include <stdio.h>
#include <string.h>
#include "common.h"
#include "fdcanfmt.h"
#include "randgen.h"

static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); g_fail++; } \
    else { printf("PASS: %s\n", msg); } \
} while (0)

typedef struct { CanFrame frames[4]; int n; } Collect;
static void cb_collect(CanFrame *f, const uint8_t *raw, int raw_len, void *ud)
{
    Collect *c = (Collect *)ud;
    (void)raw; (void)raw_len;
    if (c->n < 4)
        c->frames[c->n++] = *f;
}

static void test_dlc(void)
{
    CHECK(fdcan_dlc_to_len(0) == 0 && fdcan_dlc_to_len(8) == 8, "DLC0/8 长度");
    CHECK(fdcan_dlc_to_len(9) == 12 && fdcan_dlc_to_len(15) == 64, "DLC9/15 长度");
    CHECK(fdcan_len_to_dlc(0) == 0 && fdcan_len_to_dlc(8) == 8, "len0/8 -> DLC");
    CHECK(fdcan_len_to_dlc(12) == 9 && fdcan_len_to_dlc(64) == 15, "len12/64 -> DLC");
    CHECK(fdcan_len_to_dlc(9) == 9 && fdcan_len_to_dlc(13) == 10, "len9/13 -> DLC");
}

/* 数据段必须是4字节倍数, 超出len的部分用0填充 */
static void test_padding(void)
{
    CanFrame f;
    uint8_t buf[80];
    int n, i, k;

    /* 经典帧 dlc=1: 整帧12字节(4倍数), 数据段4字节=[随机数,0,0,0] */
    memset(&f, 0, sizeof(f));
    f.id = 0x100; f.dlc = 1; f.len = 1;
    f.data[0] = 0xAB;
    n = fdcan_encode(&f, buf, sizeof(buf));
    CHECK(n == 12 && n % 4 == 0, "经典dlc=1 整帧12字节(4的倍数)");
    CHECK(buf[8] == 0xAB && buf[9] == 0 && buf[10] == 0 && buf[11] == 0,
          "经典dlc=1 数据段=[随机数,0,0,0]");
    /* MCU端一致: pbuf[6]&0x0F 应等于1(DLC) */
    CHECK((buf[6] & 0x0F) == 1, "经典dlc=1 字节6低4位=DLC(与MCU ParseCanDataLen一致)");

    /* FD帧 len=1: 整帧12字节(4倍数), 数据段=[随机数,0,0,0] */
    memset(&f, 0, sizeof(f));
    f.id = 0x100; f.fdf = 1; f.dlc = 1; f.len = 1;
    f.data[0] = 0xCD;
    n = fdcan_encode(&f, buf, sizeof(buf));
    CHECK(n == 12 && n % 4 == 0, "FD dlc=1 整帧12字节(4的倍数)");
    CHECK(buf[8] == 0xCD && buf[9] == 0 && buf[10] == 0 && buf[11] == 0,
          "FD dlc=1 数据段=[随机数,0,0,0]");
    CHECK((buf[6] & 0x0F) == 1 && ((buf[6] >> 5) & 1) == 1,
          "FD dlc=1 字节6=DLC|FDF(bit5)");

    /* FD帧 len=3: 数据段4字节 = [0x11,0x22,0x33,0] */
    memset(&f, 0, sizeof(f));
    f.id = 0x100; f.fdf = 1; f.dlc = 3; f.len = 3;
    f.data[0] = 0x11; f.data[1] = 0x22; f.data[2] = 0x33;
    n = fdcan_encode(&f, buf, sizeof(buf));
    CHECK(n == 12, "FD dlc=3 整帧12字节");
    CHECK(buf[8] == 0x11 && buf[9] == 0x22 && buf[10] == 0x33 && buf[11] == 0,
          "FD dlc=3 数据段=[0x11,0x22,0x33,0]");

    /* 所有经典len(0..8): 整帧=8+4*ceil(len/4), padding全0 */
    for (i = 0; i <= 8; i++) {
        int dlen;
        memset(&f, 0, sizeof(f));
        f.id = 0x200; f.dlc = (uint8_t)i; f.len = (uint8_t)i;
        if (i > 0) f.data[0] = 0x5A;
        n = fdcan_encode(&f, buf, sizeof(buf));
        dlen = 4 * ((i + 3) / 4);
        CHECK(n == 8 + dlen, "经典len<=8 整帧=8+4*ceil(len/4)");
        CHECK(n % 4 == 0, "整帧为4倍数");
        /* 有效数据顺序存放 */
        for (k = 0; k < i && k < 8; k++)
            CHECK(buf[8 + k] == f.data[k], "数据顺序存放");
        /* padding全0 */
        for (k = i; k < dlen; k++)
            CHECK(buf[8 + k] == 0, "padding字节为0");
    }
}

static void roundtrip(const CanFrame *f, const char *name, int expect_wire, int expect_decode)
{
    CanFrame d;
    uint8_t buf[80];
    int n, dn;

    n = fdcan_encode(f, buf, sizeof(buf));
    if (n != expect_wire) {
        printf("FAIL: %s 编码长度=%d (期望%d, 上行4对齐给MCU接收)\n", name, n, expect_wire);
        g_fail++;
        return;
    }
    dn = fdcan_decode(buf, n, &d);
    if (dn != expect_decode) {
        printf("FAIL: %s 解码长度=%d (期望%d, 下行非对齐匹配MCU发送)\n", name, dn, expect_decode);
        g_fail++;
        return;
    }
    if (d.id != f->id || d.xtd != f->xtd || d.rtr != f->rtr ||
        d.fdf != f->fdf || d.brs != f->brs || d.dlc != f->dlc || d.len != f->len) {
        printf("FAIL: %s 字段不一致\n", name);
        g_fail++;
        return;
    }
    if (f->len > 0 && memcmp(d.data, f->data, f->len) != 0) {
        printf("FAIL: %s 数据不一致\n", name);
        g_fail++;
        return;
    }
    printf("PASS: %s (wire=%d)\n", name, n);
}

static void test_encode_decode(void)
{
    CanFrame f;
    int i;

    memset(&f, 0, sizeof(f));
    f.id = 0x123; f.dlc = 8; f.len = 8;
    for (i = 0; i < 8; i++) f.data[i] = (uint8_t)i;
    roundtrip(&f, "经典标准帧 8B", 16, 16);

    memset(&f, 0, sizeof(f));
    f.id = 0x55; f.dlc = 3; f.len = 3;
    f.data[0] = 0xAA; f.data[1] = 0xBB; f.data[2] = 0xCC;
    roundtrip(&f, "经典标准帧 3B", 12, 11);

    memset(&f, 0, sizeof(f));
    f.id = 0x1ABCDEF; f.xtd = 1; f.dlc = 8; f.len = 8;
    for (i = 0; i < 8; i++) f.data[i] = (uint8_t)(0xF0 + i);
    roundtrip(&f, "经典扩展帧 8B", 16, 16);

    memset(&f, 0, sizeof(f));
    f.id = 0x321; f.fdf = 1; f.brs = 1;
    f.len = 64; f.dlc = fdcan_len_to_dlc(64);
    for (i = 0; i < 64; i++) f.data[i] = (uint8_t)(i * 3);
    roundtrip(&f, "CANFD 64B BRS", 72, 72);

    memset(&f, 0, sizeof(f));
    f.id = 0x10; f.fdf = 1; f.len = 12; f.dlc = 9;
    for (i = 0; i < 12; i++) f.data[i] = (uint8_t)i;
    roundtrip(&f, "CANFD 12B", 20, 20);

    memset(&f, 0, sizeof(f));
    f.id = 0x5; f.fdf = 1; f.len = 5; f.dlc = 5;
    for (i = 0; i < 5; i++) f.data[i] = (uint8_t)(0x10 + i);
    roundtrip(&f, "CANFD 5B", 16, 13);

    memset(&f, 0, sizeof(f));
    f.id = 0x200; f.rtr = 1; f.dlc = 8; f.len = 0;
    roundtrip(&f, "远程帧 RTR", 16, 16);
}

static void test_stream_parser(void)
{
    FdcanParser p;
    CanFrame f1, f2;
    uint8_t stream[80];
    int n1, n2, i;
    Collect col;

    memset(&col, 0, sizeof(col));
    memset(&f1, 0, sizeof(f1)); f1.id = 0x111; f1.dlc = 8; f1.len = 8;
    memset(&f2, 0, sizeof(f2)); f2.id = 0x222; f2.xtd = 1; f2.fdf = 1; f2.len = 12; f2.dlc = 9;
    for (i = 0; i < 8; i++) f1.data[i] = (uint8_t)i;
    for (i = 0; i < 12; i++) f2.data[i] = (uint8_t)(i + 0x50);
    n1 = fdcan_encode(&f1, stream, sizeof(stream));
    n2 = fdcan_encode(&f2, stream + n1, sizeof(stream) - n1);

    fdcan_parser_reset(&p);
    /* 逐字节喂入模拟串口分包 */
    for (i = 0; i < n1 + n2; i++)
        fdcan_parser_feed(&p, stream + i, 1, cb_collect, &col);

    CHECK(col.n == 2, "流式解析 帧数=2");
    CHECK(col.n == 2 && col.frames[0].id == 0x111 && col.frames[0].len == 8,
          "流式解析 帧1正确");
    CHECK(col.n == 2 && col.frames[1].id == 0x222 && col.frames[1].len == 12 &&
          col.frames[1].xtd == 1, "流式解析 帧2正确");
}

static void test_randgen(void)
{
    GenConfig cfg;
    CanFrame a, f, saved_frames[500];
    uint32_t seq;
    VerifyResult vr;

    memset(&cfg, 0, sizeof(cfg));
    cfg.can_fd = 1;
    cfg.len_min = 4;
    cfg.len_max = 64;
    cfg.rnd_xtd = 1;
    cfg.rnd_rtr = 1;
    cfg.rnd_brs = 1;
    cfg.rnd_fd = 1;

    {
        uint8_t buf[80];
        CanFrame d;
        gen_frame(0, &cfg, &a);
        int n = fdcan_encode(&a, buf, sizeof(buf));
        int dn = fdcan_decode(buf, n, &d);
        /* 上行encode=4对齐(n), 下行decode=非对齐(dn<=n) */
        CHECK(dn >= 8 && dn <= n && d.id == a.id && d.len == a.len, "随机帧编解码往返");
    }

    {
        int min_len = 100, max_len = 0;
        for (seq = 0; seq < 500; seq++) {
            gen_frame(seq, &cfg, &f);
            if (!f.rtr) {
                if ((int)f.len < min_len) min_len = f.len;
                if ((int)f.len > max_len) max_len = f.len;
            }
        }
        CHECK(min_len >= 4, "随机帧长 >= min");
        CHECK(max_len <= 64, "随机帧长 <= max");
    }

    /* 内容匹配测试: 忽略接收顺序, 在发送历史中查找内容一致的帧 */
    tx_history_init();

    /* 第0帧: 发送并接收(内容一致) */
    memset(&f, 0, sizeof(f));
    gen_frame(0, &cfg, &f);
    tx_history_add(&f);
    vr = verify_frame(&f);
    CHECK(vr.found && vr.frame_index == 0 && !vr.mismatch, "verify_frame 内容一致");

    /* 修改数据后: 无法匹配任何发送帧 */
    memset(&f, 0, sizeof(f));
    gen_frame(1, &cfg, &f);
    tx_history_add(&f);
    f.data[0] ^= 0xFF;
    vr = verify_frame(&f);
    CHECK(!vr.found, "verify_frame 数据修改后内容不匹配");

    /* 修改ID后: 无法匹配 */
    memset(&f, 0, sizeof(f));
    gen_frame(2, &cfg, &f);
    saved_frames[2] = f;
    tx_history_add(&f);
    f.id = 0x999;
    vr = verify_frame(&f);
    CHECK(!vr.found, "verify_frame ID修改后内容不匹配");

    /* 忽略顺序: 乱序接收也能在历史中找到匹配帧(用已保存的帧) */
    vr = verify_frame(&saved_frames[2]);
    CHECK(vr.found && vr.frame_index == 2 && !vr.mismatch, "verify_frame 忽略顺序匹配");

    /* 完全随机的接收帧: 历史中不存在 */
    memset(&f, 0, sizeof(f));
    gen_frame(0, &cfg, &f);
    f.id = 0x7FF; /* 强制改成历史中没有的ID */
    vr = verify_frame(&f);
    CHECK(!vr.found, "verify_frame 未匹配检测");

    /* RTR帧/任意帧内容一致 */
    tx_history_init();
    memset(&f, 0, sizeof(f));
    gen_frame(5, &cfg, &f); /* 可能是任意帧 */
    tx_history_add(&f);
    vr = verify_frame(&f);
    CHECK(vr.found && !vr.mismatch, "verify_frame RTR/任意帧内容一致");
}

/* 标准帧ID必须放在 ID[28:18] (左移18位), 扩展帧直接放 ID[28:0] */
static void test_id_position(void)
{
    CanFrame f;
    uint8_t buf[80];
    int n;
    uint32_t r0;

    /* 标准帧 id=0x99, FD 64字节 BRS */
    memset(&f, 0, sizeof(f));
    f.id = 0x99; f.fdf = 1; f.brs = 1; f.dlc = 15; f.len = 64;
    f.data[0] = 0x01;
    n = fdcan_encode(&f, buf, sizeof(buf));
    CHECK(n == 72, "标准帧0x99 FD64 整帧72字节");
    r0 = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8)
       | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
    CHECK(((r0 >> 18) & 0x7FFu) == 0x99, "标准帧ID=0x99位于ID[28:18]");
    CHECK(((r0 >> 30) & 1) == 0, "标准帧XTD=0");
    CHECK(buf[6] == 0x3F, "字节6=0x3F (DLC=15, FDF=1, BRS=1)");
    CHECK(buf[8] == 0x01 && buf[9] == 0, "数据段[0]=0x01, [1]=0");

    /* 标准帧 max id=0x7FF */
    memset(&f, 0, sizeof(f));
    f.id = 0x7FF; f.dlc = 8; f.len = 8;
    n = fdcan_encode(&f, buf, sizeof(buf));
    r0 = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8)
       | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
    CHECK(((r0 >> 18) & 0x7FFu) == 0x7FF, "标准帧ID=0x7FF边界");

    /* 扩展帧 id=0x12345 */
    memset(&f, 0, sizeof(f));
    f.id = 0x12345; f.xtd = 1; f.dlc = 8; f.len = 8;
    n = fdcan_encode(&f, buf, sizeof(buf));
    r0 = (uint32_t)buf[0] | ((uint32_t)buf[1] << 8)
       | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
    CHECK((r0 & 0x1FFFFFFFu) == 0x12345, "扩展帧ID直接放ID[28:0]");
    CHECK(((r0 >> 30) & 1) == 1, "扩展帧XTD=1");

    /* 解码回验 */
    memset(&f, 0, sizeof(f));
    f.id = 0x55; f.dlc = 8; f.len = 8;
    n = fdcan_encode(&f, buf, sizeof(buf));
    {
        CanFrame d;
        fdcan_decode(buf, n, &d);
        CHECK(d.id == 0x55 && d.xtd == 0, "标准帧解码ID=0x55");
    }
    memset(&f, 0, sizeof(f));
    f.id = 0x1ABCDEF; f.xtd = 1; f.dlc = 8; f.len = 8;
    n = fdcan_encode(&f, buf, sizeof(buf));
    {
        CanFrame d;
        fdcan_decode(buf, n, &d);
        CHECK(d.id == 0x1ABCDEF && d.xtd == 1, "扩展帧解码ID=0x1ABCDEF");
    }
}

/* 帧格式合规性: FD无RTR, 经典无ESI/BRS/FDF, XTD决定ID位数, RTR无数据 */
static void test_format_rules(void)
{
    GenConfig cfg;
    CanFrame f;
    uint32_t seq;
    int bad = 0;
    int fd_cnt = 0, classic_cnt = 0, rtr_cnt = 0;

    memset(&cfg, 0, sizeof(cfg));
    cfg.can_fd = 1;
    cfg.len_min = 0;
    cfg.len_max = 64;
    cfg.rnd_xtd = 1;
    cfg.rnd_rtr = 1;
    cfg.rnd_brs = 1;
    cfg.rnd_fd = 1;

    for (seq = 0; seq < 3000; seq++) {
        gen_frame(seq, &cfg, &f);

        if (f.fdf) {
            fd_cnt++;
            /* FD帧: 不允许RTR */
            if (f.rtr) {
                bad++;
                if (bad < 4) printf("FAIL: seq%u FD帧不应有RTR\n", seq);
            }
            /* FD帧允许ESI/BRS */
        } else {
            classic_cnt++;
            /* 经典帧: 不允许ESI/BRS/FDF */
            if (f.esi || f.brs || f.fdf) {
                bad++;
                if (bad < 4) printf("FAIL: seq%u 经典帧不应有ESI/BRS/FDF\n", seq);
            }
        }
        /* XTD决定ID位数 */
        if (f.xtd) {
            if (f.id > 0x1FFFFFFFu) { bad++; if (bad < 4) printf("FAIL: seq%u 扩展ID超29位\n", seq); }
        } else {
            if (f.id > 0x7FFu) { bad++; if (bad < 4) printf("FAIL: seq%u 标准ID超11位\n", seq); }
        }
        /* RTR帧: 无数据, DLC 0-8 */
        if (f.rtr) {
            rtr_cnt++;
            if (f.len != 0) { bad++; if (bad < 4) printf("FAIL: seq%u RTR帧应有len=0\n", seq); }
            if (f.dlc > 8) { bad++; if (bad < 4) printf("FAIL: seq%u RTR帧DLC>8\n", seq); }
        }
    }
    CHECK(bad == 0, "帧格式合规(3000帧): FD无RTR, 经典无ESI/BRS, ID位数正确");
    CHECK(fd_cnt > 0 && classic_cnt > 0, "经典与FD帧均有产生");
    CHECK(rtr_cnt > 0, "RTR帧有产生(仅经典)");
}

int main(void)
{
    printf("=== ComWithAll 单元测试 ===\n");
    test_dlc();
    test_padding();
    test_id_position();
    test_encode_decode();
    test_stream_parser();
    test_randgen();
    test_format_rules();
    if (g_fail == 0)
        printf("\n全部测试通过!\n");
    else
        printf("\n%d 项测试失败!\n", g_fail);
    return g_fail ? 1 : 0;
}

