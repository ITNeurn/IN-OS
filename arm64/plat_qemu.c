// plat_qemu.c — QEMU virt 平台实现 (PL011 串口 + ARM Generic Timer)
#include "inOS.h"

#define UART0_BASE 0x09000000u
#define UART_DR  (*(volatile uint32_t*)(UART0_BASE + 0x000))
#define UART_FR  (*(volatile uint32_t*)(UART0_BASE + 0x018))
#define FR_TXFF  (1u << 5)   // 发送 FIFO 满
#define FR_RXFE  (1u << 4)   // 接收 FIFO 空

static uint64_t g_timer_freq = 0;

static inline uint64_t mrs_cntfrq(void) { uint64_t r; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(r)); return r; }
static inline uint64_t mrs_cntpct(void) { uint64_t r; __asm__ volatile("mrs %0, cntpct_el0" : "=r"(r)); return r; }

void plat_init(void) {
    g_timer_freq = mrs_cntfrq();
    if (g_timer_freq == 0) g_timer_freq = 62500000ull;  // QEMU virt 默认 62.5MHz
}

void plat_putc(char c) {
    while (UART_FR & FR_TXFF) { __asm__ volatile("yield"); }
    UART_DR = (uint32_t)(unsigned char)c;
}

int plat_getc(void) {
    if (UART_FR & FR_RXFE) return -1;
    return (int)(UART_DR & 0xFF);
}

// 非消费探测: 接收 FIFO 有数据返回 1 (不取走, 供开机动画提前跳过)
int plat_rx_pending(void) {
    return (UART_FR & FR_RXFE) ? 0 : 1;
}

uint64_t plat_tick_ms(void) {
    return (mrs_cntpct() * 1000ull) / g_timer_freq;
}
uint64_t plat_freq(void) { return g_timer_freq; }

void plat_halt(void) {
    for (;;) __asm__ volatile("wfe");
}
