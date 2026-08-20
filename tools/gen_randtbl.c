/* 生成伪随机数表 randtbl.inc (xorshift32, 4096字节) */
#include <stdio.h>
#include <stdint.h>

int main(void)
{
    uint32_t x = 0x9E3779B9u;
    unsigned char t[4096];
    int i;
    FILE *f;

    for (i = 0; i < 4096; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        t[i] = (unsigned char)(x & 0xFF);
    }

    f = fopen("src/randtbl.inc", "w");
    if (!f) { perror("fopen"); return 1; }
    fprintf(f, "/* 伪随机数表 (xorshift32, 4096字节), 由 tools/gen_randtbl.c 生成 */\n");
    fprintf(f, "static const uint8_t RAND_TBL[4096] = {\n");
    for (i = 0; i < 4096; i++) {
        if (i % 16 == 0) fprintf(f, "    ");
        fprintf(f, "0x%02X%s", t[i], i == 4095 ? "" : ",");
        if ((i % 16) == 15) fprintf(f, "\n");
    }
    fprintf(f, "};\n#define RAND_TBL_SIZE 4096\n");
    fclose(f);
    printf("ok\n");
    return 0;
}
