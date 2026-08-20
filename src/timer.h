#ifndef TIMER_H
#define TIMER_H

#include <stdint.h>

/* 初始化高精度定时器(提升Windows定时器分辨率到1ms), 进程启动/结束时调用 */
void timer_init(void);
void timer_deinit(void);

/* 高精度延时, 最高1ms精度, 兼容任意 ms>=0 */
void timer_sleep_ms(uint32_t ms);

/* 单调时钟(毫秒), 基于 QueryPerformanceCounter */
uint64_t timer_now_ms(void);

/* 单调时钟(微秒) */
uint64_t timer_now_us(void);

/* 高精度延时(微秒), QPC忙等 */
void timer_sleep_us(uint64_t us);

/* 固定节奏: 按 next_us 推进 interval_ms, 睡到目标时刻
 * 保证发送周期精确(即使单帧处理耗时<interval), 处理耗时超时则校准 */
void timer_sleep_until(uint64_t *next_us, uint32_t interval_ms);

#endif /* TIMER_H */
