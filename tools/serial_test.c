/* 串口写入 + 高精度定时测试 (需要真实串口, 链接 libcserialport) */
#include <stdio.h>
#include <string.h>
#include "common.h"
#include "serial.h"
#include "fdcanfmt.h"
#include "timer.h"
#include "config.h"
#include "randgen.h"

int main(int argc, char **argv)
{
    SerialCfg scfg;
    char err[256];
    uintptr_t h;
    int fails = 0;
    const char *port = (argc > 1) ? argv[1] : "COM6";

    timer_init();
    config_default(&(AppConfig){0});
    snprintf(scfg.port, sizeof(scfg.port), "%s", port);
    scfg.baud = 115200;
    scfg.parity = 0;
    scfg.databits = 8;
    scfg.stopbits = 1;

    printf("打开串口 %s ...\n", port);
    h = serial_open(&scfg, err, sizeof(err));
    if (!h) {
        printf("打开失败: %s\n", err);
        return 1;
    }
    printf("串口已打开\n");

    /* 生成3帧并写入 */
    {
        GenConfig g;
        uint32_t seq;
        memset(&g, 0, sizeof(g));
        g.can_fd = 1;
        g.len_min = 4;
        g.len_max = 8;
        g.rnd_xtd = 1;
        g.rnd_rtr = 0;
        g.rnd_brs = 1;
        g.rnd_fd = 1;
        g.frame_count = 3;

        for (seq = 1; seq <= 3; seq++) {
            CanFrame f;
            uint8_t buf[FDCAN_MAX_FRAME];
            int n, wr;
            gen_frame(seq, &g, &f);
            n = fdcan_encode(&f, buf, sizeof(buf));
            wr = serial_write(h, buf, n);
            if (wr != n) {
                printf("FAIL: 写入帧%u 不完整 %d/%d\n", seq, wr, n);
                fails++;
            } else {
                printf("PASS: 写入帧%u wire=%d 字节\n", seq, n);
            }
        }
    }

    /* 高精度定时测试: 连续测量 20 次 5ms 间隔的耗时 */
    {
        int k;
        double worst = 0, sum = 0;
        printf("定时精度测试(目标5ms, 20次):\n");
        for (k = 0; k < 20; k++) {
            uint64_t t0 = timer_now_us();
            timer_sleep_ms(5);
            uint64_t dt = timer_now_us() - t0;
            double ms = (double)dt / 1000.0;
            double dev = ms - 5.0;
            if (dev < 0) dev = -dev;
            if (dev > worst) worst = dev;
            sum += ms;
        }
        printf("  平均 %.2fms, 最大偏差 %.3fms\n", sum / 20.0, worst);
        if (worst > 1.5) { printf("FAIL: 定时偏差过大\n"); fails++; }
        else printf("PASS: 定时精度达标(<=1.5ms)\n");
    }

    /* 1ms 精度测试 (最高1ms要求) */
    {
        int k;
        double worst = 0, sum = 0;
        printf("定时精度测试(目标1ms, 30次):\n");
        for (k = 0; k < 30; k++) {
            uint64_t t0 = timer_now_us();
            timer_sleep_ms(1);
            uint64_t dt = timer_now_us() - t0;
            double ms = (double)dt / 1000.0;
            double dev = ms - 1.0;
            if (dev < 0) dev = -dev;
            if (dev > worst) worst = dev;
            sum += ms;
        }
        printf("  平均 %.3fms, 最大偏差 %.3fms\n", sum / 30.0, worst);
        if (worst > 1.0) { printf("FAIL: 1ms定时偏差过大\n"); fails++; }
        else printf("PASS: 1ms定时精度达标\n");
    }

    serial_close(h);
    timer_deinit();
    printf(fails ? "测试失败 %d 项\n" : "全部通过\n", fails);
    return fails ? 1 : 0;
}
