#include "common.h"
#include "config.h"

void config_default(AppConfig *c)
{
    int i;
    memset(c, 0, sizeof(*c));

    /* 默认一个串口 COM15@9000000 */
    snprintf(c->serials[0].port, sizeof(c->serials[0].port), "COM15");
    c->serials[0].baud = 9000000;
    c->serials[0].parity = 0;
    c->serials[0].databits = 8;
    c->serials[0].stopbits = 1;
    c->ser_count = 1;
    for (i = 1; i < MAX_SERIALS; i++) {
        c->serials[i].port[0] = 0;
        c->serials[i].baud = 115200;
        c->serials[i].parity = 0;
        c->serials[i].databits = 8;
        c->serials[i].stopbits = 1;
    }

    /* 默认一个CAN设备 USBCANFD-800U 通道0, CANFD */
    c->cdevs[0].dev_type = 59;
    c->cdevs[0].dev_index = 0;
    c->cdevs[0].nch = 1;
    for (i = 0; i < MAX_CAN_DEVS; i++) {
        int k;
        if (i >= 1) c->cdevs[i].dev_type = 0;
        for (k = 0; k < MAX_CH_PER_DEV; k++) {
            c->cdevs[i].ch[k].channel = k;
            c->cdevs[i].ch[k].fd = 1;
            c->cdevs[i].ch[k].baud = 500000;
            c->cdevs[i].ch[k].fd_arb_baud = 1000000;
            c->cdevs[i].ch[k].fd_data_baud = 4000000;
            c->cdevs[i].ch[k].res = 1;
        }
        if (c->cdevs[i].nch == 0) c->cdevs[i].nch = 1;
    }
    c->cdev_count = 1;

    c->interval_ms = 10;
    c->len_min = 4;
    c->len_max = 8;
    c->rnd_xtd = 1;
    c->rnd_rtr = 1;
    c->rnd_brs = 1;
    c->rnd_fd = 1;
    c->frame_count = 0;

    snprintf(c->log_file, sizeof(c->log_file), "comwithall.log");
}

void config_to_gen(const AppConfig *c, GenConfig *g)
{
    memset(g, 0, sizeof(*g));
    g->can_fd = (c->cdev_count > 0 && c->cdevs[0].nch > 0) ? c->cdevs[0].ch[0].fd : 0;   /* 取第一个设备通道0模式 */
    g->len_min = c->len_min;
    g->len_max = c->len_max;
    g->rnd_xtd = c->rnd_xtd;
    g->rnd_rtr = c->rnd_rtr;
    g->rnd_brs = c->rnd_brs;
    g->rnd_fd = c->rnd_fd;
    g->frame_count = c->frame_count;
}

/* 简单的 INI 读写: [section] 忽略, 使用 key=value, key 含段前缀 */
static int parse_value(const char *s, const char *key, char *out, size_t outsz)
{
    size_t kl = strlen(key);
    const char *e;
    size_t n;
    if (strncmp(s, key, kl) != 0 || s[kl] != '=')
        return 0;
    s += kl + 1;
    while (*s == ' ' || *s == '\t')
        s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == '\r' || e[-1] == '\n' || e[-1] == ' ' || e[-1] == '\t'))
        e--;
    n = (size_t)(e - s);
    if (n >= outsz)
        n = outsz - 1;
    memcpy(out, s, n);
    out[n] = 0;
    return 1;
}

static int parse_int(const char *s, const char *key, int *val)
{
    char tmp[64];
    char *end;
    long v;
    if (!parse_value(s, key, tmp, sizeof(tmp)))
        return 0;
    v = strtol(tmp, &end, 0);
    if (end == tmp)
        return 0;
    *val = (int)v;
    return 1;
}

static void set_str(char *dst, size_t sz, const char *v)
{
    snprintf(dst, sz, "%s", v);
}

int config_load(AppConfig *c, const char *path)
{
    FILE *fp;
    char line[512];
    int  n = 0;
    int  dset[MAX_CAN_DEVS] = { 0 };   /* 旧格式设备级字段是否出现 */
    int  dfd[MAX_CAN_DEVS], dbaud[MAX_CAN_DEVS], darb[MAX_CAN_DEVS],
         ddata[MAX_CAN_DEVS], dres[MAX_CAN_DEVS];
    int  i2;

    for (i2 = 0; i2 < MAX_CAN_DEVS; i2++)
        dfd[i2] = dbaud[i2] = darb[i2] = ddata[i2] = dres[i2] = -1;

    fp = fopen(path, "r");
    if (!fp)
        return 0;

    while (fgets(line, sizeof(line), fp)) {
        char *s = line;
        char v[64];
        while (*s == ' ' || *s == '\t')
            s++;
        if (*s == 0 || *s == '#' || *s == ';' || *s == '[')
            continue;
        if (parse_value(s, "send.log_file", v, sizeof(v))) { set_str(c->log_file, sizeof(c->log_file), v); n++; continue; }
        if (parse_int(s, "serial.count", &c->ser_count)) { n++; continue; }
        if (c->ser_count > MAX_SERIALS) c->ser_count = MAX_SERIALS;
        if (c->ser_count < 0) c->ser_count = 0;
        if (strncmp(s, "serial[", 7) == 0) {
            /* serial[i].field=value */
            int idx = atoi(s + 7);
            const char *eq = strchr(s, '=');
            if (idx >= 0 && idx < MAX_SERIALS && eq) {
                if (strncmp(s + 8, "].port", 6) == 0) {
                    /* 去除尾部换行/空白 */
                    char v[64];
                    const char *p = eq + 1;
                    size_t plen = strlen(p);
                    while (plen > 0 && (p[plen-1] == '\r' || p[plen-1] == '\n' ||
                                        p[plen-1] == ' ' || p[plen-1] == '\t'))
                        plen--;
                    if (plen >= sizeof(v)) plen = sizeof(v) - 1;
                    memcpy(v, p, plen);
                    v[plen] = 0;
                    set_str(c->serials[idx].port, sizeof(c->serials[idx].port), v);
                    n++;
                } else if (strncmp(s + 8, "].baud", 6) == 0) {
                    c->serials[idx].baud = atoi(eq + 1); n++;
                } else if (strncmp(s + 8, "].parity", 8) == 0) {
                    c->serials[idx].parity = atoi(eq + 1); n++;
                } else if (strncmp(s + 8, "].databits", 10) == 0) {
                    c->serials[idx].databits = atoi(eq + 1); n++;
                } else if (strncmp(s + 8, "].stopbits", 10) == 0) {
                    c->serials[idx].stopbits = atoi(eq + 1); n++;
                }
            }
            continue;
        }
        if (parse_int(s, "can.count", &c->cdev_count)) { n++; continue; }
        if (c->cdev_count > MAX_CAN_DEVS) c->cdev_count = MAX_CAN_DEVS;
        if (c->cdev_count < 0) c->cdev_count = 0;
        if (strncmp(s, "cdev[", 5) == 0) {
            int idx = atoi(s + 5);
            const char *eq = strchr(s, '=');
            if (idx >= 0 && idx < MAX_CAN_DEVS && eq) {
                const char *br = strchr(s, ']');
                const char *f = br ? br + 1 : NULL;   /* 指向 ".字段" 或 ".chN.字段" */
                if (f && f[0] == '.') {
                    if (strncmp(f, ".ch", 3) == 0 && f[3] >= '0' && f[3] <= '9') {
                        /* 通道级: cdev[i].chN.field=value 或 旧 chN=通道号 */
                        int ci = atoi(f + 3);
                        const char *f2 = strchr(f + 3, '.');  /* 跳过 ".chN", 定位 ".field" */
                        if (f2 && ci >= 0 && ci < MAX_CH_PER_DEV) {
                            if (strncmp(f2, ".channel", 8) == 0 && f2[8] == '=') {
                                c->cdevs[idx].ch[ci].channel = atoi(eq + 1); n++;
                            } else if (strncmp(f2, ".fd", 3) == 0 && f2[3] == '=') {
                                c->cdevs[idx].ch[ci].fd = atoi(eq + 1); n++;
                            } else if (strncmp(f2, ".baud", 5) == 0 && f2[5] == '=') {
                                c->cdevs[idx].ch[ci].baud = atoi(eq + 1); n++;
                            } else if (strncmp(f2, ".fd_arb_baud", 12) == 0 && f2[12] == '=') {
                                c->cdevs[idx].ch[ci].fd_arb_baud = atoi(eq + 1); n++;
                            } else if (strncmp(f2, ".fd_data_baud", 13) == 0 && f2[13] == '=') {
                                c->cdevs[idx].ch[ci].fd_data_baud = atoi(eq + 1); n++;
                            } else if (strncmp(f2, ".res", 4) == 0 && f2[4] == '=') {
                                c->cdevs[idx].ch[ci].res = atoi(eq + 1); n++;
                            }
                        } else if (!f2 && ci >= 0 && ci < MAX_CH_PER_DEV) {
                            /* 旧格式 cdev[i].chN=通道号 */
                            c->cdevs[idx].ch[ci].channel = atoi(eq + 1);
                            if (c->cdevs[idx].nch <= ci) c->cdevs[idx].nch = ci + 1;
                            n++;
                        }
                    } else if (strncmp(f, ".dev_type", 9) == 0 && f[9] == '=') {
                        c->cdevs[idx].dev_type = atoi(eq + 1); n++;
                    } else if (strncmp(f, ".dev_index", 10) == 0 && f[10] == '=') {
                        c->cdevs[idx].dev_index = atoi(eq + 1); n++;
                    } else if (strncmp(f, ".nch", 4) == 0 && f[4] == '=') {
                        c->cdevs[idx].nch = atoi(eq + 1); n++;
                    } else if (strncmp(f, ".fd_arb_baud", 12) == 0 && f[12] == '=') {
                        /* 旧格式设备级: 广播到全部通道(load末归一化) */
                        dset[idx] = 1; darb[idx] = atoi(eq + 1); n++;
                    } else if (strncmp(f, ".fd_data_baud", 13) == 0 && f[13] == '=') {
                        dset[idx] = 1; ddata[idx] = atoi(eq + 1); n++;
                    } else if (strncmp(f, ".fd", 3) == 0 && f[3] == '=') {
                        dset[idx] = 1; dfd[idx] = atoi(eq + 1); n++;
                    } else if (strncmp(f, ".baud", 5) == 0 && f[5] == '=') {
                        dset[idx] = 1; dbaud[idx] = atoi(eq + 1); n++;
                    } else if (strncmp(f, ".res", 4) == 0 && f[4] == '=') {
                        dset[idx] = 1; dres[idx] = atoi(eq + 1); n++;
                    }
                }
            }
            continue;
        }
        /* 兼容旧格式 can.* 单设备配置 (迁移到 cdevs[0]) */
        if (strncmp(s, "can.dev_type", 12) == 0) {
            c->cdevs[0].dev_type = atoi(strchr(s, '=') + 1);
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.dev_index", 13) == 0) {
            c->cdevs[0].dev_index = atoi(strchr(s, '=') + 1);
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.channel2", 12) == 0) {
            int cv = atoi(strchr(s, '=') + 1);
            if (cv >= 0) {
                c->cdevs[0].ch[1].channel = cv;
                if (c->cdevs[0].nch < 2) c->cdevs[0].nch = 2;
            }
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.channel", 11) == 0) {
            c->cdevs[0].ch[0].channel = atoi(strchr(s, '=') + 1);
            if (c->cdevs[0].nch < 1) c->cdevs[0].nch = 1;
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.fd_arb_baud", 15) == 0) {
            dset[0] = 1; darb[0] = atoi(strchr(s, '=') + 1);
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.fd_data_baud", 16) == 0) {
            dset[0] = 1; ddata[0] = atoi(strchr(s, '=') + 1);
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.fd_brp", 10) == 0) {
            /* 已移除该功能, 忽略旧键 */
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.fd_abit", 11) == 0) {
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.fd_dbit", 11) == 0) {
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.fd", 6) == 0) {
            dset[0] = 1; dfd[0] = atoi(strchr(s, '=') + 1);
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.baud", 8) == 0) {
            dset[0] = 1; dbaud[0] = atoi(strchr(s, '=') + 1);
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (strncmp(s, "can.res", 7) == 0) {
            dset[0] = 1; dres[0] = atoi(strchr(s, '=') + 1);
            if (c->cdev_count < 1) c->cdev_count = 1;
            n++; continue;
        }
        if (parse_int(s, "send.interval_ms", &c->interval_ms)) { n++; continue; }
        if (parse_int(s, "send.len_min", &c->len_min)) { n++; continue; }
        if (parse_int(s, "send.len_max", &c->len_max)) { n++; continue; }
        if (parse_int(s, "send.rnd_xtd", &c->rnd_xtd)) { n++; continue; }
        if (parse_int(s, "send.rnd_rtr", &c->rnd_rtr)) { n++; continue; }
        if (parse_int(s, "send.rnd_brs", &c->rnd_brs)) { n++; continue; }
        if (parse_int(s, "send.rnd_fd", &c->rnd_fd)) { n++; continue; }
        if (parse_int(s, "send.frame_count", &c->frame_count)) { n++; continue; }
    }
    fclose(fp);

    /* ---- 归一化: 旧格式设备级值广播到全部通道; 通道号为默认 ---- */
    for (i2 = 0; i2 < MAX_CAN_DEVS; i2++) {
        int k;
        if (c->cdevs[i2].nch < 0) c->cdevs[i2].nch = 0;
        if (c->cdevs[i2].nch > MAX_CH_PER_DEV) c->cdevs[i2].nch = MAX_CH_PER_DEV;
        for (k = 0; k < c->cdevs[i2].nch; k++) {
            if (c->cdevs[i2].ch[k].channel < 0) c->cdevs[i2].ch[k].channel = k;
            if (dset[i2]) {
                if (dfd[i2] >= 0)  c->cdevs[i2].ch[k].fd = dfd[i2];
                if (dbaud[i2] > 0) c->cdevs[i2].ch[k].baud = dbaud[i2];
                if (darb[i2] > 0)  c->cdevs[i2].ch[k].fd_arb_baud = darb[i2];
                if (ddata[i2] > 0) c->cdevs[i2].ch[k].fd_data_baud = ddata[i2];
                if (dres[i2] >= 0) c->cdevs[i2].ch[k].res = dres[i2];
            }
        }
    }
    return n > 0;
}

int config_save(const AppConfig *c, const char *path)
{
    FILE *fp = fopen(path, "w");
    if (!fp)
        return 0;
    fprintf(fp, "; ComWithAll 串口<->CAN 转换工具 配置文件\n");
    fprintf(fp, "[serial]\n");
    fprintf(fp, "serial.count=%d\n", c->ser_count);
    {
        int i;
        for (i = 0; i < c->ser_count && i < MAX_SERIALS; i++) {
            fprintf(fp, "serial[%d].port=%s\n", i, c->serials[i].port);
            fprintf(fp, "serial[%d].baud=%d\n", i, c->serials[i].baud);
            fprintf(fp, "serial[%d].parity=%d\n", i, c->serials[i].parity);
            fprintf(fp, "serial[%d].databits=%d\n", i, c->serials[i].databits);
            fprintf(fp, "serial[%d].stopbits=%d\n", i, c->serials[i].stopbits);
        }
    }
    fprintf(fp, "[can]\n");
    fprintf(fp, "can.count=%d\n", c->cdev_count);
    {
        int i, k;
        for (i = 0; i < c->cdev_count && i < MAX_CAN_DEVS; i++) {
            fprintf(fp, "cdev[%d].dev_type=%d\n", i, c->cdevs[i].dev_type);
            fprintf(fp, "cdev[%d].dev_index=%d\n", i, c->cdevs[i].dev_index);
            fprintf(fp, "cdev[%d].nch=%d\n", i, c->cdevs[i].nch);
            for (k = 0; k < c->cdevs[i].nch && k < MAX_CH_PER_DEV; k++) {
                fprintf(fp, "cdev[%d].ch%d.channel=%d\n", i, k, c->cdevs[i].ch[k].channel);
                fprintf(fp, "cdev[%d].ch%d.fd=%d\n", i, k, c->cdevs[i].ch[k].fd);
                fprintf(fp, "cdev[%d].ch%d.baud=%d\n", i, k, c->cdevs[i].ch[k].baud);
                fprintf(fp, "cdev[%d].ch%d.fd_arb_baud=%d\n", i, k, c->cdevs[i].ch[k].fd_arb_baud);
                fprintf(fp, "cdev[%d].ch%d.fd_data_baud=%d\n", i, k, c->cdevs[i].ch[k].fd_data_baud);
                fprintf(fp, "cdev[%d].ch%d.res=%d\n", i, k, c->cdevs[i].ch[k].res);
            }
        }
    }
    fprintf(fp, "[send]\n");
    fprintf(fp, "send.interval_ms=%d\n", c->interval_ms);
    fprintf(fp, "send.len_min=%d\n", c->len_min);
    fprintf(fp, "send.len_max=%d\n", c->len_max);
    fprintf(fp, "send.rnd_xtd=%d\n", c->rnd_xtd);
    fprintf(fp, "send.rnd_rtr=%d\n", c->rnd_rtr);
    fprintf(fp, "send.rnd_brs=%d\n", c->rnd_brs);
    fprintf(fp, "send.rnd_fd=%d\n", c->rnd_fd);
    fprintf(fp, "send.frame_count=%d\n", c->frame_count);
    fprintf(fp, "send.log_file=%s\n", c->log_file);
    fclose(fp);
    return 1;
}
