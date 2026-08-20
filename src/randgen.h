#ifndef RANDGEN_H
#define RANDGEN_H

#include "common.h"

/* 随机帧生成参数 */
typedef struct {
    int can_fd;     /* 1=启用CANFD */
    int len_min;    /* 数据帧最小长度 */
    int len_max;    /* 数据帧最大长度 */
    int rnd_xtd;    /* 1=随机标准/扩展帧 */
    int rnd_rtr;    /* 1=随机数据/远程帧 */
    int rnd_brs;    /* 1=随机BRS/ESI(仅FD) */
    int rnd_fd;     /* 1=FD模式下随机经典/FD帧 */
    int frame_count;/* 发送帧数, 0=无限 */
} GenConfig;

/* 发送历史环形缓冲(按发送顺序存储, 用于收发逐帧对比) */
#define TX_HIST_SIZE 8192

void tx_history_init(void);
/* 记录一帧发送(按发送顺序) */
void tx_history_add(const CanFrame *f);
/* 已发送总帧数 */
uint64_t tx_history_count(void);
/* 取第 index 帧(发送顺序); 超出历史返回NULL */
const CanFrame *tx_history_get(uint64_t index);

/* 校验结果字段掩码 */
#define VM_ESI   0x001
#define VM_XTD   0x002
#define VM_RTR   0x004
#define VM_ID    0x008
#define VM_FDF   0x010
#define VM_BRS   0x020
#define VM_DLC   0x040
#define VM_LEN   0x080
#define VM_DATA  0x100

typedef struct {
    uint64_t frame_index; /* 接收帧对应的发送序号(顺序匹配) */
    int      found;       /* 是否在发送历史中找到对应帧 */
    int      mismatch;    /* 是否不一致 */
    int      mask;        /* 不一致字段掩码 */
} VerifyResult;

/* 生成第 seq 个随机帧(数据全部来自伪随机数表, 不嵌入额外信息) */
void gen_frame(uint32_t seq, const GenConfig *cfg, CanFrame *f);

/* 返回一个随机起始序号(每次测试不同, 保证帧序列不同) */
uint32_t tx_rand_seed(void);

/* 顺序校验: 接收帧与发送历史中对应序号的帧逐一对比全部字段 */
VerifyResult verify_frame(const CanFrame *rx);

/* 重置接收校验序号(每次测试开始时调用) */
void verify_reset(void);

#endif /* RANDGEN_H */

