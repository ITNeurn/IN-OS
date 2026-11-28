// irq.c — GICv2 + ARM Generic Timer 中断 (QEMU virt, P3 抢占式调度)
// 唯一 tick 入口: 定时器 ISR -> tick_advance() + 调度钩子, 主循环不再轮询调 tick。
#include "inOS.h"

// ===================== GICv2 (QEMU virt 内存映射) =====================
#define GICD_BASE 0x08000000u
#define GICC_BASE 0x08010000u
#define GICD_CTLR        (*(volatile uint32_t*)(GICD_BASE + 0x000))
#define GICD_TYPER       (*(volatile uint32_t*)(GICD_BASE + 0x004))
#define GICD_IGROUPR0    (*(volatile uint32_t*)(GICD_BASE + 0x080))
#define GICD_ISENABLER0  (*(volatile uint32_t*)(GICD_BASE + 0x100))
#define GICD_ICENABLER0  (*(volatile uint32_t*)(GICD_BASE + 0x180))
#define GICD_ISPENDR0    (*(volatile uint32_t*)(GICD_BASE + 0x200))
#define GICD_ICPENDR0    (*(volatile uint32_t*)(GICD_BASE + 0x280))
#define GICC_CTLR        (*(volatile uint32_t*)(GICC_BASE + 0x000))
#define GICC_PMR         (*(volatile uint32_t*)(GICC_BASE + 0x004))
#define GICC_IAR         (*(volatile uint32_t*)(GICC_BASE + 0x00C))
#define GICC_EOIR        (*(volatile uint32_t*)(GICC_BASE + 0x010))

#define GICD_EN_GRP0 (1u << 0)
#define GICD_EN_GRP1 (1u << 1)
#define GICC_EN_GRP0 (1u << 0)
#define GICC_EN_GRP1 (1u << 1)

// CNTP: 非安全 EL1 物理定时器 = PPI#14 -> GIC intid = 16 + 14 = 30
#define TIMER_INTID 30u

// ===================== ARM Generic Timer =====================
static inline uint64_t rd_cntpct(void) { uint64_t r; __asm__ volatile("mrs %0, cntpct_el0" : "=r"(r)); return r; }
static inline void     wr_cntp_cval(uint64_t v) { __asm__ volatile("msr cntp_cval_el0, %0" : : "r"(v)); }
static inline uint32_t rd_cntp_ctl(void) { uint64_t r; __asm__ volatile("mrs %0, cntp_ctl_el0" : "=r"(r)); return (uint32_t)r; }
static inline void     wr_cntp_ctl(uint32_t v)   { uint64_t x=(uint64_t)v; __asm__ volatile("msr cntp_ctl_el0, %0" : : "r"(x)); }
#define CNTP_CTL_ENABLE (1u << 0)   // bit0 使能; bit1 IMASK(1=屏蔽); bit2 ISTATUS(只读)

// ===================== 状态 =====================
static uint64_t g_period;       // 每 tick 的计数 = freq / hz
static uint64_t g_next_cval;    // 下一次到期的绝对比较值
static volatile uint64_t g_irq_count = 0;   // 诊断: ISR 触发次数

uint64_t plat_irq_count(void) { return g_irq_count; }

// ===================== 定时器 ISR (唯一 tick 入口) =====================
static void timer_isr(void) {
    // 先补时 (catch-up): 即使 ISR 被延迟也不丢周期, 立即为下一次排程
    g_next_cval += g_period;
    wr_cntp_cval(g_next_cval);
    g_irq_count++;
    tick_advance();                       // 推进内核 tick
    if (g_sched_tick_hook) g_sched_tick_hook();  // 调度流水线 (sched.c 安装)
}

// ===================== C 中断分发 (被 irq_handler_asm 调用) =====================
void irq_dispatch(void) {
    uint32_t iar = GICC_IAR;          // 一次读快照 intid (先 IAR 后 EOIR, 保持一致)
    uint32_t id  = iar & 0x3FFu;
    if (id == 1023u) return;          // 虚假中断 (spurious)
    if (id == TIMER_INTID) timer_isr();
    GICC_EOIR = id;                   // 用同一个 intid 结束中断
}

// 同步异常 / FIQ / SError (被 exc_handler_asm 调用)
void exc_panic(unsigned long esr, unsigned long elr) {
    kprintf("\n[exc] PANIC  esr=0x%lx  elr=0x%lx  irq_count=%lu\n",
            esr, elr, (unsigned long)g_irq_count);
    plat_halt();
}

// ===================== GICv2 初始化 =====================
void plat_irq_init(void) {
    GICD_CTLR = 0;                       // 1. 关分发器
    // QEMU virt 启动在 Secure EL1: group0(安全)中断才会被呈现为 IRQ;
    // 若设为 group1(非安全), 在安全态 IAR 读回 1022 (中断不呈现)。故全设 group0。
    GICD_IGROUPR0 = 0x00000000u;         // 2. 全部设为 group0 (安全 -> IRQ 送达)
    GICD_ICPENDR0  = 0xFFFFFFFFu;        // 3. 清挂起, 从干净状态开始
    GICD_ICENABLER0 = 0xFFFFFFFFu;       //    先关所有使能
    GICD_ISENABLER0 = (1u << TIMER_INTID); // 4. 只使能定时器 PPI (bit30)
    GICD_CTLR = GICD_EN_GRP0 | GICD_EN_GRP1; // 5. 开分发器
    GICC_PMR = 0xFFu;                    // 6. 优先级掩码全开
    // GICC_CTLR: bit0 EnableGrp0=1, bit3 FIQEnGrp0=0 -> group0 中断作为 IRQ (非 FIQ)
    GICC_CTLR = GICC_EN_GRP0 | GICC_EN_GRP1;
    kprintf("[irq] GICv2 ready (TYPER=0x%x), timer PPI id=%u enabled (group0)\n",
            GICD_TYPER, TIMER_INTID);
}

// ===================== 启动周期定时器 =====================
void plat_timer_start(uint64_t freq, unsigned hz) {
    if (hz == 0) hz = 100;
    g_period = freq / (uint64_t)hz;
    if (g_period == 0) g_period = 1;
    g_next_cval = rd_cntpct() + g_period;
    wr_cntp_cval(g_next_cval);
    wr_cntp_ctl(CNTP_CTL_ENABLE);          // ENABLE=1, IMASK=0 -> 允许中断
    kprintf("[irq] CNTP timer: freq=%lu Hz, tick=%u Hz (period=%lu cnts)\n",
            (unsigned long)freq, hz, (unsigned long)g_period);
}

// ===================== CPU 级中断开关 / 临界区 =====================
void plat_irq_enable(void) {
    __asm__ volatile("msr daifclr, #2" : : : "memory");   // 清 I 位 -> 开 IRQ
}
unsigned long irq_save(void) {
    unsigned long flags;
    __asm__ volatile("mrs %0, daif" : "=r"(flags));
    __asm__ volatile("msr daifset, #2" : : : "memory");   // 关 IRQ
    return flags;
}
void irq_restore(unsigned long flags) {
    __asm__ volatile("msr daif, %0" : : "r"(flags) : "memory");
}
