// boot.S — AArch64 内核入口 (QEMU virt / 真机通用)
// QEMU -kernel 加载 ELF 到 0x40080000 并在 EL1 跳转 _start
// 真机: Android boot.img 把 kernel 加载到约定地址后跳转, 同样到 _start

// ===================== 异常向量表 (VBAR_EL1, 需 2048 对齐) =====================
.section .vectors,"ax"
.p2align 11               // 2^11 = 2048, 满足 VBAR_EL1 对齐要求 (p2align = 幂对齐, 无歧义)
.globl vectors
vectors:
    // 每项 0x80 (128) 字节; .p2align 7 把下一项放到 128 边界
    .p2align 7; b exc_handler_asm   // 0x000 Current EL, SP_EL0: Synchronous
    .p2align 7; b irq_handler_asm   // 0x080 Current EL, SP_EL0: IRQ
    .p2align 7; b exc_handler_asm   // 0x100 Current EL, SP_EL0: FIQ
    .p2align 7; b exc_handler_asm   // 0x180 Current EL, SP_EL0: SError
    .p2align 7; b exc_handler_asm   // 0x200 Current EL, SP_ELx: Synchronous
    .p2align 7; b irq_handler_asm   // 0x280 Current EL, SP_ELx: IRQ   <-- 我们运行在这
    .p2align 7; b exc_handler_asm   // 0x300 Current EL, SP_ELx: FIQ
    .p2align 7; b exc_handler_asm   // 0x380 Current EL, SP_ELx: SError
    .p2align 7; b svc_handler_asm   // 0x400 Lower EL, AArch64: Synchronous (M2: svc 系统调用)
    .p2align 7; b irq_handler_asm   // 0x480 Lower EL, AArch64: IRQ
    .p2align 7; b exc_handler_asm   // 0x500 Lower EL, AArch64: FIQ
    .p2align 7; b exc_handler_asm   // 0x580 Lower EL, AArch64: SError
    .p2align 7; b exc_handler_asm   // 0x600 Lower EL, AArch32: Synchronous
    .p2align 7; b irq_handler_asm   // 0x680 Lower EL, AArch32: IRQ
    .p2align 7; b exc_handler_asm   // 0x700 Lower EL, AArch32: FIQ
    .p2align 7; b exc_handler_asm   // 0x780 Lower EL, AArch32: SError

// ===================== 异常/中断处理汇编 =====================
.section .text

// 保存 x0..x30 (31 个寄存器) 到 0x100 字节栈帧 (保持 16 对齐)
.macro SAVE_REGS
    sub  sp, sp, #0x100
    stp  x0, x1,   [sp, #0x00]
    stp  x2, x3,   [sp, #0x10]
    stp  x4, x5,   [sp, #0x20]
    stp  x6, x7,   [sp, #0x30]
    stp  x8, x9,   [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x19, [sp, #0x90]
    stp  x20, x21, [sp, #0xa0]
    stp  x22, x23, [sp, #0xb0]
    stp  x24, x25, [sp, #0xc0]
    stp  x26, x27, [sp, #0xd0]
    stp  x28, x29, [sp, #0xe0]
    str  x30,      [sp, #0xf0]
.endm

.macro RESTORE_REGS
    ldp  x0, x1,   [sp, #0x00]
    ldp  x2, x3,   [sp, #0x10]
    ldp  x4, x5,   [sp, #0x20]
    ldp  x6, x7,   [sp, #0x30]
    ldp  x8, x9,   [sp, #0x40]
    ldp  x10, x11, [sp, #0x50]
    ldp  x12, x13, [sp, #0x60]
    ldp  x14, x15, [sp, #0x70]
    ldp  x16, x17, [sp, #0x80]
    ldp  x18, x19, [sp, #0x90]
    ldp  x20, x21, [sp, #0xa0]
    ldp  x22, x23, [sp, #0xb0]
    ldp  x24, x25, [sp, #0xc0]
    ldp  x26, x27, [sp, #0xd0]
    ldp  x28, x29, [sp, #0xe0]
    ldr  x30,      [sp, #0xf0]
    add  sp, sp, #0x100
.endm

// IRQ: 保存现场 -> C 分发 -> 恢复 -> eret
.globl irq_handler_asm
irq_handler_asm:
    SAVE_REGS
    bl   irq_dispatch
    RESTORE_REGS
    eret

// 同步异常 / FIQ / SError: 打印 ESR/ELR 后停机
.globl exc_handler_asm
exc_handler_asm:
    SAVE_REGS
    mrs  x0, esr_el1
    mrs  x1, elr_el1
    bl   exc_panic
1:  wfe
    b    1b

// ===================== 内核入口 =====================
.section .text.boot
.globl _start
_start:
    // 1. 关中断
    msr daifset, #0xf          // DAIF = 1111 (关 IRQ/FIQ/SError/调试)

    // 1b. 读 MPIDR 核号 (Aff0) 分叉: 只有 core0 做完整初始化, 从核走最小路径
    mrs  x0, mpidr_el1
    and  x0, x0, #0xFF          // x0 = core id (0..N)
    cbnz x0, smpboot_trampoline

    // ---------------- core 0 完整初始化 ----------------
    // 清 SCTLR_EL1.A (bit 1): 关闭对齐检查, 允许非对齐内存访问
    mrs  x1, sctlr_el1
    bic  x1, x1, #(1 << 1)
    msr  sctlr_el1, x1
    isb

    // 2. 设置当前异常级栈 (EL1)
    adrp x1, stack_top
    add  x1, x1, :lo12:stack_top
    mov  sp, x1

    // 3. 清零 BSS  (仅 core0; 从核不动全局)
    adrp x2, __bss_start__
    add  x2, x2, :lo12:__bss_start__
    adrp x3, __bss_end__
    add  x3, x3, :lo12:__bss_end__
1:  cmp  x2, x3
    b.ge 2f
    str  xzr, [x2], #8
    b    1b
2:
    // 4. 安装异常向量表
    adrp x0, vectors
    add  x0, x0, :lo12:vectors
    msr  vbar_el1, x0

    // 5. 跳转 C 入口
    bl   kernel_main
    // kernel_main 不应返回; 若返回则死循环
3:  wfe
    b    3b

// ===================== 从核入口 =====================
// QEMU virt -kernel: 所有核 reset 到镜像加载地址 (_start, 0x40080000)。
// 从核 MPIDR!=0 在 _start 被 cbnz 导到这里。
// 此时 core0 可能还在清 BSS/初始化全局, 从核不能直接跑 C。
// 从核: 设栈 -> 装向量 -> WFE 等 core0 置 g_cpu_release=1 并 SEV 唤醒。
.section .text.smp
.globl smpboot_trampoline
smpboot_trampoline:
    msr daifset, #0xf              // 关中断

    // 设自己栈 (每核 64KB, stack_top - coreid*65536)
    mrs  x0, mpidr_el1
    and  x0, x0, #0xFF
    adrp x1, stack_top
    add  x1, x1, :lo12:stack_top
    mov  x2, #65536
    mul  x3, x0, x2
    sub  sp, x1, x3

    // 装同一个异常向量表
    adrp x4, vectors
    add  x4, x4, :lo12:vectors
    msr  vbar_el1, x4

    // 跳 C 从核入口 (x0 = coreid) — PSCI 唤醒后直接跑
    b    secondary_c_main

.section .bss
.align 16
stack_bottom:
    .skip 262144             // 256KB = 4 核 x 64KB (core0 在最高处, 从核向下偏移)
stack_top:
