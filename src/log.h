#ifndef LOG_H
#define LOG_H

#include "common.h"
#include "fdcanfmt.h"
#include "randgen.h"

void log_init(const char *file);
void log_flush(void);
void log_close(void);
void log_msg(const char *tag, const char *fmt, ...);

/* 系统当前UTC时间(微秒, 自1601), 用于ZLG设备时间戳转UTC */
uint64_t log_utc_now_us(void);

/* 记录发送帧(帧序号index); src为来源标识(如"TX1"/"TX2"/"CAN0"/"CAN1"); raw为串口原始字节 */
void log_tx_frame(const char *src, const CanFrame *f, uint64_t frame_index,
                  const uint8_t *raw, int raw_len);
/* 记录接收帧(带校验结果); src为接收端标识; ts_us为设备接收时间戳(us); raw为串口原始字节 */
void log_rx_frame(const char *src, const CanFrame *f, const VerifyResult *vr,
                  uint64_t ts_us, const uint8_t *raw, int raw_len);

#endif /* LOG_H */
