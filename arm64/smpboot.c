// smpboot.c — 多核启动 (QEMU virt SMP)
//
// QEMU -kernel: 所有核 reset 到 _start, 从核 MPIDR 分叉到 trampoline 后 WFE。
// core0 清完 BSS/初始化全局后, 置 g_cpu_release=1 并 SEV 唤醒从核。
//
// 本轮范围 (保持简单):
//   - core0: 放行从核
//   - 从核: secondary_c_main(coreid) 跑独立的空闲计数循环 (证明并行)
//   - 调度器/中断仍只在 core0 跑 (避免并发风险)
#include "inOS.h"

#define MAX_CPUS 4

// 每核的独立计数器 (从核在 secondary_c_main 里递增; core0 通过 stat 命令观察)
volatile unsigned long g_per_cpu_tick[MAX_CPUS];
volatile int g_cpu_online[MAX_CPUS];   // 从核置 1 表示已上线

// core0 调用: 用 PSCI HVC CPU_ON 唤醒从核。
// 从核被 PSCI 唤醒后, 直接跳到 entry (smpboot_trampoline), 不再 wfe。
void smpboot_bringup_secondaries(void) {
    extern char smpboot_trampoline;
    uint64_t entry = (uint64_t)&smpboot_trampoline;
    g_cpu_online[0] = 1;

    long ver = psci_version();
    kprintf("[smp] PSCI version = 0x%lx\n", (unsigned long)ver);
    kprintf("[smp] bring up secondaries via PSCI, entry=0x%lx\n", (unsigned long)entry);

    for (int c = 1; c < MAX_CPUS; c++) {
        uint64_t mpidr = (uint64_t)c;   // Aff0 = c
        long rc = psci_cpu_on(mpidr, entry);
        kprintf("[smp] CPU_ON(cpu%d) -> rc=%ld\n", c, rc);
    }
    // 等待从核上线 (最多 2 秒)
    uint64_t ddl = plat_tick_ms() + 2000;
    while (plat_tick_ms() < ddl) {
        int all = 1;
        for (int c = 1; c < MAX_CPUS; c++) if (!g_cpu_online[c]) all = 0;
        if (all) break;
    }
    kprintf("[smp] online: cpu0=%d cpu1=%d cpu2=%d cpu3=%d\n",
            g_cpu_online[0], g_cpu_online[1], g_cpu_online[2], g_cpu_online[3]);
}

// 从核入口 (boot.S trampoline 调用, x0 = coreid)
// 注意: 从核不打印 (避免与 core0 串口竞争造成乱序), 只递增自己的计数器
void secondary_c_main(int coreid) {
    if (coreid < 0 || coreid >= MAX_CPUS) return;
    g_cpu_online[coreid] = 1;
    // 关中断保持从核干净 (不参与 GIC, 定时器只在 core0)
    __asm__ volatile("msr daifset, #0xf" ::: "memory");
    // 独立计数循环
    while (1) {
        g_per_cpu_tick[coreid]++;
        for (volatile int i = 0; i < 100; i++) { }
    }
}

// 诊断命令: 报告每核计数器与上线状态
void smpboot_status(void) {
    kprintf("===== 多核状态 =====\n");
    for (int c = 0; c < MAX_CPUS; c++) {
        kprintf("  cpu%d: online=%d  tick=%lu\n", c, g_cpu_online[c], (unsigned long)g_per_cpu_tick[c]);
    }
}
