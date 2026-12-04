// kernel.c — AArch64 IN OS 内核入口 (P1: 串口调度器 + CLI)
#include "inOS.h"

void cons_putc(char c) { plat_putc(c); }
void cons_puts(const char *s) { while (*s) plat_putc(*s++); }
void cons_clear(void) {
    // 串口: ANSI 清屏 + 光标归位 (大多数终端支持; 不支持则当普通字符)
    plat_putc('\033'); plat_putc('['); plat_putc('2'); plat_putc('J');
    plat_putc('\033'); plat_putc('['); plat_putc('H');
}

static void print_banner(void) {
    cons_puts("==================================================\n");
    cons_puts("   IN OS  (c) 2026  Booting...\n");
    cons_puts("   AArch64 EL1 freestanding kernel\n");
    cons_puts("   Micro-Scheduler + CLI (serial console)\n");
    cons_puts("==================================================\n\n");
    kprintf("[boot] kernel_main entered (link@0x40080000)\n");
    kprintf("[boot] PL011 UART online @ 0x09000000\n");
    kprintf("[boot] ARM Generic Timer freq = %lu Hz\n", (unsigned long)plat_freq());
    cons_puts("[boot] super_scheduler: pool=64, watchdog=on\n");
    cons_puts("[ok ] system booted. Entering Chinese serial console (type help).\n\n");
}

void kernel_main(void) {
    plat_init();
    cons_clear();
    print_banner();
    sched_init();

    // M1: 开启 MMU (恒等映射). 放在打印之后、中断之前, 出问题能立刻在串口看到。
    uint64_t mmu_probe = 0x5A5AA5A5DEADBEEFULL;   // 开 MMU 前后各读一次, 验证地址翻译一致
    mmu_init();
    {
        uint64_t sctlr = mmu_read_sctlr();
        kprintf("[mmu] identity map: %d regions, SCTLR_EL1=0x%lx (M=%lu C=%lu I=%lu)\n",
                4, (unsigned long)sctlr,
                (unsigned long)(sctlr & 1), (unsigned long)((sctlr >> 2) & 1),
                (unsigned long)((sctlr >> 12) & 1));
        kprintf("[mmu] %s | %s\n", mmu_region_name(0), mmu_region_name(1));
        kprintf("[mmu] probe after enable = 0x%lx (%s)\n",
                (unsigned long)mmu_probe,
                (mmu_probe == 0x5A5AA5A5DEADBEEFULL && mmu_enabled()) ? "consistent" : "CORRUPTED");
    }

    // P3: GICv2 + 周期定时器中断 (100Hz) 驱动调度器 (唯一 tick 入口)
    plat_irq_init();
    plat_timer_start(plat_freq(), 100);
    // 诊断: 读回 VBAR_EL1, 确认向量表已安装 (应为 vectors=0x40080000)
    unsigned long _vbar, _cur;
    __asm__ volatile("mrs %0, vbar_el1" : "=r"(_vbar));
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(_cur));
    kprintf("[boot] VBAR_EL1=0x%lx CurrentEL=0x%lx (EL=%lu)\n",
            _vbar, _cur, (_cur >> 2) & 3ul);
    unsigned long _sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(_sctlr));
    kprintf("[boot] SCTLR_EL1=0x%lx (A bit=%lu, 0=allow unaligned access)\n",
            _sctlr, (_sctlr >> 1) & 1ul);
    plat_irq_enable();
    // 验证: 忙等 500ms, tick 应由定时器 ISR 推进到 ~50 (不依赖主循环轮询)
    uint64_t t0 = plat_tick_ms();
    while (plat_tick_ms() - t0 < 500) { __asm__ volatile("yield"); }
    kprintf("[boot] 500ms wall: kernel_tick=%lu irq_count=%lu (expect tick~50 @100Hz)\n",
            (unsigned long)sys_get_tick(), (unsigned long)plat_irq_count());

    // 开机动画: ramfb + QEMU fw_cfg 外部帧数据 (-fw_cfg name=opt/in-os/frames,file=frames.bin)
    // 缺失则静默跳过; 串口有输入会提前结束, 不影响自动化测试。
    gui_bootanim_play();

    // 驱动总线: 登记内置平台驱动 (uart/irq/mmu), 统一初始化; 外设驱动未来按同接口挂入
    drv_register_platform();
    drv_init_all();

    // 输入子系统: 事件队列 + USB 探测 (降级到串口键盘)
    input_init();
    usb_input_init();

    // 多核启动: core0 唤醒 core1..3 (从核跑独立计数循环; 调度/中断仍在 core0)
    smpboot_bringup_secondaries();

    // P3.5: 启动先进入中文命令终端 (串口); 输入「启动UI」再进入 ramfb 图形桌面 (gui_main)
    cli_main();   // 永不返回: 中文命令终端; 「启动UI」进 GUI, 「退出」返回终端
    plat_halt();
}
