// =====================================================================
//  user_asm.S — M2: EL0 用户任务 / svc 系统调用 / 协作式上下文切换
//
//  user_ctx_t 内存布局 (必须与 user.c 严格一致):
//      x0..x30 @ 0x00 .. 0xF0    (31 * 8)
//      sp_el0  @ 0xF8
//      elr     @ 0x100
//      spsr    @ 0x108
// =====================================================================
.section .text

// ---------------------------------------------------------------------
// void user_resume(user_ctx_t *ctx, uint64_t ttbr0, uint64_t tlbi_op)
//   x0 = 上下文, x1 = TTBR0(含 ASID), x2 = TLBI 操作数
//   切换页表 -> 刷 TLB -> 恢复通用寄存器/SP_EL0/ELR/SPSR -> eret。永不返回。
// ---------------------------------------------------------------------
.globl user_resume
user_resume:
    msr  daifset, #0xf              // 切换期间屏蔽全部中断
    mov  x9, x0
    dsb  sy
    msr  ttbr0_el1, x1
    isb
    cbnz x2, 1f
    tlbi vmalle1                    // ASID=0 (内核): 整表失效
    b    2f
1:  tlbi aside1, x2                 // 只失效目标任务 ASID 的表项
2:  dsb  sy
    isb
    ldr  x10, [x9, #0xF8]
    msr  sp_el0, x10
    ldr  x10, [x9, #0x100]
    msr  elr_el1, x10
    ldr  x10, [x9, #0x108]
    msr  spsr_el1, x10
    isb
    ldp  x0,  x1,  [x9, #0x00]
    ldp  x2,  x3,  [x9, #0x10]
    ldp  x4,  x5,  [x9, #0x20]
    ldp  x6,  x7,  [x9, #0x30]
    ldr  x8,       [x9, #0x40]
    ldp  x10, x11, [x9, #0x50]
    ldp  x12, x13, [x9, #0x60]
    ldp  x14, x15, [x9, #0x70]
    ldp  x16, x17, [x9, #0x80]
    ldp  x18, x19, [x9, #0x90]
    ldp  x20, x21, [x9, #0xA0]
    ldp  x22, x23, [x9, #0xB0]
    ldp  x24, x25, [x9, #0xC0]
    ldp  x26, x27, [x9, #0xD0]
    ldp  x28, x29, [x9, #0xE0]
    ldr  x30,      [x9, #0xF0]
    ldr  x9,       [x9, #0x48]      // x9 必须最后恢复 (它同时是 ctx 指针)
    eret

// ---------------------------------------------------------------------
// svc 异常入口 (Lower EL, AArch64, 同步异常, 向量 0x400)
//   1. 把完整用户上下文压到内核栈 (布局 = user_ctx_t)
//   2. C 分发 (user_svc_dispatch) 处理系统调用/选择下一个任务
//   3. 归还内核栈帧, 用返回的 ctx 恢复执行
// ---------------------------------------------------------------------
.globl svc_handler_asm
svc_handler_asm:
    sub  sp, sp, #0x110
    stp  x0,  x1,  [sp, #0x00]
    stp  x2,  x3,  [sp, #0x10]
    stp  x4,  x5,  [sp, #0x20]
    stp  x6,  x7,  [sp, #0x30]
    stp  x8,  x9,  [sp, #0x40]
    stp  x10, x11, [sp, #0x50]
    stp  x12, x13, [sp, #0x60]
    stp  x14, x15, [sp, #0x70]
    stp  x16, x17, [sp, #0x80]
    stp  x18, x19, [sp, #0x90]
    stp  x20, x21, [sp, #0xA0]
    stp  x22, x23, [sp, #0xB0]
    stp  x24, x25, [sp, #0xC0]
    stp  x26, x27, [sp, #0xD0]
    stp  x28, x29, [sp, #0xE0]
    str  x30,      [sp, #0xF0]
    mrs  x0, sp_el0
    str  x0, [sp, #0xF8]
    mrs  x0, elr_el1
    str  x0, [sp, #0x100]
    mrs  x0, spsr_el1
    str  x0, [sp, #0x108]

    mov  x0, sp                     // frame
    mrs  x1, esr_el1                // 同步异常原因 (校验确为 SVC)
    bl   user_svc_dispatch          // 返回要恢复的 ctx 指针
    mov  x19, x0
    add  sp, sp, #0x110             // 归还内核栈帧 (内核栈不泄漏)

    adrp x1, g_resume_ttbr0
    add  x1, x1, :lo12:g_resume_ttbr0
    ldr  x1, [x1]
    adrp x2, g_resume_tlbi
    add  x2, x2, :lo12:g_resume_tlbi
    ldr  x2, [x2]
    mov  x0, x19
    b    user_resume                // 尾跳转: 不返回

// ---------------------------------------------------------------------
// uint64_t user_run_all(void)
//   保存内核续延 (callee-saved + sp + lr) 后进入 EL0;
//   全部用户任务退出后, user_kernel_return 恢复续延并返回调用者。
// ---------------------------------------------------------------------
.globl user_run_all
user_run_all:
    adrp x9, g_kern_ctx
    add  x9, x9, :lo12:g_kern_ctx
    stp  x19, x20, [x9, #0x00]
    stp  x21, x22, [x9, #0x10]
    stp  x23, x24, [x9, #0x20]
    stp  x25, x26, [x9, #0x30]
    stp  x27, x28, [x9, #0x40]
    stp  x29, x30, [x9, #0x50]
    mov  x10, sp
    str  x10, [x9, #0x60]
    bl   user_launch                // 建立任务并 eret 到 EL0 (不返回)
    mov  x0, #0
    ret

// 由 user_resume 以 EL1h + ELR=本符号 返回 (x0 = 退出任务数)
.globl user_kernel_return
user_kernel_return:
    adrp x9, g_kern_ctx
    add  x9, x9, :lo12:g_kern_ctx
    ldp  x19, x20, [x9, #0x00]
    ldp  x21, x22, [x9, #0x10]
    ldp  x23, x24, [x9, #0x20]
    ldp  x25, x26, [x9, #0x30]
    ldp  x27, x28, [x9, #0x40]
    ldp  x29, x30, [x9, #0x50]
    ldr  x10, [x9, #0x60]
    mov  sp, x10
    ret

// =====================================================================
//  EL0 用户程序 (.usertext)
//  启动时由 user.c 原样复制到 0x80001000 代码页; 所有任务共用同一份代码。
//  入口 x0 = 任务号; 数据页 0x80002000; 栈 0x80003000..0x80003FFF
//  系统调用 ABI: x0=号 (0 exit, 1 write, 2 yield, 3 gettick), x1..x2 参数, x0 返回
// =====================================================================
.section .usertext,"ax"
.p2align 2
.globl user_prog_begin
user_prog_begin:
    mov  x19, x0                    // 任务号
    mov  x25, #0x8000
    lsl  x25, x25, #16              // x25 = 0x80000000
    add  x25, x25, #0x2000          // 数据页
    add  x20, x19, #0x30            // 任务号 ASCII
    strb w20, [x25]

    // --- "用户任务 " ---
    adr  x1, s_pre
    mov  x2, #(s_pre_end - s_pre)
    mov  x0, #1
    svc  #0
    // --- 任务号 ---
    mov  x1, x25
    mov  x2, #1
    mov  x0, #1
    svc  #0
    // --- ": 进入 EL0, 开始 svc 系统调用\n" ---
    adr  x1, s_mid
    mov  x2, #(s_mid_end - s_mid)
    mov  x0, #1
    svc  #0

    // --- 3 轮: "[id=N]" + gettick + yield (协作式让出) ---
    mov  x22, #3
1:
    adr  x1, s_dot
    mov  x2, #(s_dot_end - s_dot)
    mov  x0, #1
    svc  #0
    mov  x1, x25
    mov  x2, #1
    mov  x0, #1
    svc  #0
    adr  x1, s_rb
    mov  x2, #(s_rb_end - s_rb)
    mov  x0, #1
    svc  #0
    adr  x1, s_nl
    mov  x2, #1
    mov  x0, #1
    svc  #0
    mov  x0, #3                     // gettick
    svc  #0
    mov  x23, x0                    // (演示: 保留内核节拍)
    mov  x0, #2                     // yield
    svc  #0
    subs x22, x22, #1
    b.ne 1b

    adr  x1, s_bye
    mov  x2, #(s_bye_end - s_bye)
    mov  x0, #1
    svc  #0
    mov  x0, #0                     // exit
    svc  #0
2:  b    2b

s_pre:   .ascii "用户任务 "
s_pre_end:
s_mid:   .ascii ": 进入 EL0, 开始 svc 系统调用\n"
s_mid_end:
s_nl:    .ascii "\n"
s_nl_end:
s_dot:   .ascii " [id="
s_dot_end:
s_rb:    .ascii "]"
s_rb_end:
s_bye:   .ascii " 结束, 调用 exit\n"
s_bye_end:
.globl user_prog_end
user_prog_end:
