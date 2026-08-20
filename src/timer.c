#include "common.h"
#include "timer.h"

#include <windows.h>
#include <mmsystem.h>

void timer_init(void)
{
    /* 将系统定时器分辨率提升到1ms */
    timeBeginPeriod(1);
}

void timer_deinit(void)
{
    timeEndPeriod(1);
}

void timer_sleep_ms(uint32_t ms)
{
    LARGE_INTEGER freq, start, now;
    uint64_t target_us, elapsed_us;

    if (ms == 0)
        return;

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    target_us = (uint64_t)ms * 1000u;

    /* 小延时(<10ms)直接QPC忙等, 保证1ms级精度;
     * 较大延时先 Sleep 一段再忙等校准 */
    if (ms >= 10)
        Sleep(ms - 5);

    do {
        QueryPerformanceCounter(&now);
        elapsed_us = (uint64_t)(now.QuadPart - start.QuadPart) * 1000000u
                     / (uint64_t)freq.QuadPart;
    } while (elapsed_us < target_us);
}

uint64_t timer_now_ms(void)
{
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)now.QuadPart * 1000u / (uint64_t)freq.QuadPart;
}

uint64_t timer_now_us(void)
{
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)now.QuadPart * 1000000u / (uint64_t)freq.QuadPart;
}

void timer_sleep_us(uint64_t us)
{
    LARGE_INTEGER freq, start, now;
    uint64_t elapsed;

    if (us == 0)
        return;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    /* 大段用Sleep, 剩余忙等校准 */
    if (us >= 5000)
        Sleep((DWORD)(us / 1000 - 2));
    do {
        QueryPerformanceCounter(&now);
        elapsed = (uint64_t)(now.QuadPart - start.QuadPart) * 1000000u
                  / (uint64_t)freq.QuadPart;
    } while (elapsed < us);
}

void timer_sleep_until(uint64_t *next_us, uint32_t interval_ms)
{
    uint64_t now, target;

    if (!next_us)
        return;
    now = timer_now_us();
    if (*next_us == 0)
        *next_us = now;
    target = *next_us + (uint64_t)interval_ms * 1000u;
    *next_us = target;
    if (target > now)
        timer_sleep_us(target - now);
}
