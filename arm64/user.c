// user.c — M2: 用户任务 (EL0) + svc 系统调用 + 每任务页表 + ASID
//
// 每个用户任务拥有:
//   - 独立一级页表: 内核 L1 的副本, 仅把覆盖 0x80000000 的 L1[2] 换成自己的表
//   - 独立 64KB 物理页, 映射到固定用户 VA 窗口:
//       0x80000000  guard  (不映射, 越界立即 Data Abort)
//       0x80001000  代码页 (EL0 只读可执行)
//       0x80002000  数据页 (EL0 读写, 不可执行)
//       0x80003000  栈页   (EL0 读写, 不可执行), SP = 0x80004000
//   - 独立 ASID (TCR_EL1.AS=0 -> TTBR0[63:56])
//
// 切换为协作式: EL0 下 SPSR 屏蔽 IRQ, 任务通过 svc yield/exit 主动让出。
#include "inOS.h"

// ===================== 用户地址空间 =====================
#define USER_VA_BASE   0x80000000ULL
#define USER_CODE_VA   (USER_VA_BASE + 0x1000ULL)
#define USER_DATA_VA   (USER_VA_BASE + 0x2000ULL)
#define USER_STACK_VA  (USER_VA_BASE + 0x3000ULL)
#define USER_STACK_TOP (USER_VA_BASE + 0x4000ULL)
#define USER_WIN_END   (USER_VA_BASE + 0x4000ULL)   // write 允许访问的上界
#define USER_PAGE      4096ULL
#define USER_MAX_TASKS 8

// ===================== 用户上下文 (须与 user_asm.S 一致) =====================
typedef struct {
    uint64_t x[31];      // 0x00 .. 0xF0
    uint64_t sp_el0;     // 0xF8
    uint64_t elr;        // 0x100
    uint64_t spsr;       // 0x108
} user_ctx_t;

typedef enum { US_FREE = 0, US_READY, US_RUNNING, US_DONE } utask_state_t;

typedef struct {
    uint64_t l1[512] __attribute__((aligned(4096)));
    uint64_t l2[512] __attribute__((aligned(4096)));
    uint64_t l3[512] __attribute__((aligned(4096)));
    unsigned char mem[65536] __attribute__((aligned(4096)));
    user_ctx_t ctx;
    uint64_t asid;
    utask_state_t state;
    int el_seen;        // 首次陷入时打印来源异常级 (M2-1 证据)
} user_task_t;

static user_task_t g_ut[USER_MAX_TASKS];

// 内核续延 (user_asm.S 的 user_run_all / user_kernel_return 使用)
typedef struct {
    uint64_t x19, x20, x21, x22, x23, x24;
    uint64_t x25, x26, x27, x28, x29, x30;
    uint64_t sp;
} kern_ctx_t;
kern_ctx_t g_kern_ctx;          // 偏移: x19@0x00 .. x30@0x50, sp@0x60

uint64_t g_resume_ttbr0;        // 下一次 user_resume 的 TTBR0 (含 ASID)
uint64_t g_resume_tlbi;         // 0 => vmalle1, 否则 aside1 操作数

// ===================== 外部符号 =====================
extern char user_prog_begin[];  // .usertext 中的 EL0 程序
extern char user_prog_end[];
extern void user_resume(user_ctx_t *ctx, uint64_t ttbr0, uint64_t tlbi_op)
                        __attribute__((noreturn));
extern void user_launch(void) __attribute__((noreturn));
extern void user_kernel_return(void);
extern uint64_t user_run_all(void);   // user_asm.S: 保存内核续延后进入 EL0

// ===================== 页表描述符 =====================
#define PTE_TABLE   3ULL                        // 表描述符 [1:0]=0b11
#define PTE_PAGE    3ULL                        // 页描述符 [1:0]=0b11
#define PTE_ATTR(i) ((uint64_t)(i) << 2)        // AttrIndx (1 = Normal WBWA)
#define PTE_SH      (3ULL << 8)                 // Inner Shareable
#define PTE_AF      (1ULL << 10)                // Access Flag
#define PTE_NG      (1ULL << 11)                // 非全局 (按 ASID 区分)
#define PTE_AP_RO   (3ULL << 6)                 // EL1 RO / EL0 RO
#define PTE_AP_RW   (1ULL << 6)                 // EL1 RW / EL0 RW
#define PTE_PXN     (1ULL << 53)                // EL1 不可执行
#define PTE_UXN     (1ULL << 54)                // EL0 不可执行
#define PTE_ADDR(a) ((uint64_t)(a) & 0x0000FFFFFFFFF000ULL)

// ===================== 内部状态 =====================
static int      g_user_inited = 0;
static int      g_task_count  = 0;
static int      g_done        = 0;
static int      g_cur         = -1;
static int      g_want        = 2;
static int      g_single_slot = -1;   // >=0: 单任务注入模式, user_launch 只启动该槽位 (user_run_bin 用)
static user_ctx_t g_kern_frame;   // "全部退出" 时返回内核用的伪上下文

// ===================== 工具 =====================
static void user_sync_icache(void *start, void *end)
{
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uint64_t dline = 4ULL << ((ctr >> 16) & 0xFu);
    uint64_t iline = 4ULL << (ctr & 0xFu);
    uint64_t a = (uint64_t)start & ~(dline - 1);
    for (; a < (uint64_t)end; a += dline)
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
    a = (uint64_t)start & ~(iline - 1);
    for (; a < (uint64_t)end; a += iline)
        __asm__ volatile("ic ivau, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
    __asm__ volatile("isb" ::: "memory");
}

// 建立任务的页表: 复制内核 L1, 只替换 L1[2]
static void user_build_pt(user_task_t *u)
{
    const uint64_t *kl1 = mmu_l1_table();
    for (int i = 0; i < 512; i++) u->l1[i] = kl1[i];
    kmemset(u->l2, 0, sizeof(u->l2));
    kmemset(u->l3, 0, sizeof(u->l3));

    u->l1[2] = PTE_ADDR(u->l2) | PTE_TABLE;   // 0x80000000 起 1GB -> 二级表
    u->l2[0] = PTE_ADDR(u->l3) | PTE_TABLE;   // 0x80000000 起 2MB  -> 三级表

    for (int i = 0; i < 16; i++) {            // 64KB 窗口 = 16 个 4KB 页
        if (i == 0) { u->l3[0] = 0; continue; }   // guard: 不映射
        uint64_t pa = (uint64_t)(u->mem + (unsigned long)i * USER_PAGE);
        uint64_t d = PTE_ADDR(pa) | PTE_PAGE | PTE_ATTR(1) | PTE_SH | PTE_AF | PTE_NG;
        if (i == 1) d |= PTE_AP_RO | PTE_PXN;                       // 代码页: 只读可执行
        else        d |= PTE_AP_RW | PTE_PXN | PTE_UXN;             // 数据/栈: 读写不可执行
        u->l3[i] = d;
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

static void user_task_reset(int i)
{
    user_task_t *u = &g_ut[i];
    kmemset(&u->ctx, 0, sizeof(u->ctx));
    u->ctx.x[0]   = (uint64_t)i;      // EL0 入口参数: 任务号
    u->ctx.sp_el0 = USER_STACK_TOP;
    u->ctx.elr    = USER_CODE_VA;
    u->ctx.spsr   = 0x3C0ULL;         // EL0t + DAIF 全屏蔽 (协作式)
    u->state      = US_READY;
    u->el_seen    = 0;
}

static void user_set_resume(int i)
{
    g_resume_ttbr0 = PTE_ADDR(g_ut[i].l1) | ((g_ut[i].asid & 0xFFULL) << 56);
    g_resume_tlbi  = (g_ut[i].asid & 0xFFULL) << 48;
}

static void user_set_resume_kernel(void)
{
    g_resume_ttbr0 = PTE_ADDR(mmu_l1_table());   // ASID = 0
    g_resume_tlbi  = 0;                          // -> vmalle1
}

// 一次性初始化: 建表 + 复制用户程序到每个任务的代码页
static void user_init_once(void)
{
    if (g_user_inited) return;

    uint64_t sz = (uint64_t)(user_prog_end - user_prog_begin);
    if (sz > USER_PAGE - 16) sz = USER_PAGE - 16;

    for (int i = 0; i < USER_MAX_TASKS; i++) {
        user_task_t *u = &g_ut[i];
        u->asid = (uint64_t)(i + 1);
        user_build_pt(u);
        kmemcpy(u->mem + USER_PAGE, user_prog_begin, sz);
        user_sync_icache(u->mem + USER_PAGE, u->mem + USER_PAGE + sz);
        u->state = US_FREE;
    }

    kmemset(&g_kern_frame, 0, sizeof(g_kern_frame));
    g_kern_frame.elr  = (uint64_t)user_kernel_return;
    g_kern_frame.spsr = 0x5ULL;      // EL1h + DAIF 全开 (与 CLI 一致)
    g_user_inited = 1;

    kprintf("[utask] EL0 环境就绪: 程序 %lu 字节, 窗口 0x%lx-0x%lx (guard/code/data/stack)\n",
            (unsigned long)sz, (unsigned long)USER_VA_BASE, (unsigned long)USER_WIN_END);
}

// ===================== 系统调用实现 =====================
static uint64_t user_sys_write(uint64_t buf, uint64_t len)
{
    if (len > 4096) len = 4096;
    if (buf < USER_CODE_VA || buf >= USER_WIN_END || len > USER_WIN_END - buf) {
        kprintf("[utask] write 越界被拒绝: buf=0x%lx len=%lu (允许 0x%lx-0x%lx)\n",
                (unsigned long)buf, (unsigned long)len,
                (unsigned long)USER_CODE_VA, (unsigned long)USER_WIN_END);
        return (uint64_t)-1;
    }
    const unsigned char *p = (const unsigned char *)buf;
    for (uint64_t i = 0; i < len; i++) plat_putc((char)p[i]);
    return len;
}

// 选择下一个可运行任务; 全部结束时切回内核
static user_ctx_t *user_pick_next(void)
{
    user_task_t *cur = &g_ut[g_cur];
    if (cur->state != US_DONE) cur->state = US_READY;

    int next = -1;
    for (int k = 1; k <= g_task_count; k++) {
        int i = (g_cur + k) % g_task_count;
        if (g_ut[i].state == US_READY) { next = i; break; }
    }
    if (next < 0) {
        if (cur->state == US_READY) {
            next = g_cur;                    // 只剩自己, 继续跑
        } else {
            kprintf("[utask] %d 个用户任务已全部退出, 切回内核 (EL1)\n", g_task_count);
            g_kern_frame.x[0] = (uint64_t)g_done;
            g_cur = -1;
            user_set_resume_kernel();
            return &g_kern_frame;
        }
    }

    int from = g_cur;
    g_ut[next].state = US_RUNNING;
    g_cur = next;
    user_set_resume(next);
    if (next != from)
        kprintf("[sched] 用户上下文切换 T%d -> T%d  (ASID=%lu, tick=%lu)\n",
                from, next, (unsigned long)g_ut[next].asid,
                (unsigned long)sys_get_tick());
    return &g_ut[next].ctx;
}

// C 侧 svc 分发 (从 svc_handler_asm 调用)
user_ctx_t *user_svc_dispatch(user_ctx_t *frame, uint64_t esr)
{
    user_task_t *cur = &g_ut[g_cur];
    kmemcpy(&cur->ctx, frame, sizeof(user_ctx_t));

    // M2-1: 首次陷入时用 SPSR_EL1.M 证明任务确实运行在 EL0
    if (!cur->el_seen) {
        cur->el_seen = 1;
        uint64_t m = cur->ctx.spsr & 0xFULL;
        uint64_t cel;
        __asm__ volatile("mrs %0, CurrentEL" : "=r"(cel));
        kprintf("[utask] T%d 首次陷入内核: SPSR.M=0x%lx (%s), 内核 CurrentEL=%lu\n",
                g_cur, (unsigned long)m,
                m == 0 ? "EL0t = 用户态" : "非 EL0",
                (unsigned long)((cel >> 2) & 3));
    }

    unsigned ec = (unsigned)((esr >> 26) & 0x3Fu);
    if (ec != 0x15u) {                    // 0x15 = SVC from AArch64
        uint64_t far;
        __asm__ volatile("mrs %0, far_el1" : "=r"(far));
        kprintf("\n[utask] T%d EL0 异常: EC=0x%x ESR=0x%lx ELR=0x%lx FAR=0x%lx\n",
                g_cur, ec, (unsigned long)esr,
                (unsigned long)cur->ctx.elr, (unsigned long)far);
        kprintf("[utask] 任务 T%d 已终止\n", g_cur);
        cur->state = US_DONE;
        g_done++;
        return user_pick_next();
    }

    uint64_t nr  = cur->ctx.x[0];
    uint64_t ret = 0;
    int sw = 0;

    switch (nr) {
        case 0:   // exit
            kprintf("[utask] T%d 调用 exit(0)\n", g_cur);
            cur->state = US_DONE;
            g_done++;
            sw = 1;
            break;
        case 1:   // write(buf, len)
            ret = user_sys_write(cur->ctx.x[1], cur->ctx.x[2]);
            break;
        case 2:   // yield
            sw = 1;
            break;
        case 3:   // gettick
            ret = sys_get_tick();
            break;
        default:
            kprintf("[utask] T%d 未知系统调用 nr=%lu (仅 0..3)\n",
                    g_cur, (unsigned long)nr);
            ret = (uint64_t)-1;
            break;
    }

    cur->ctx.x[0] = ret;
    // AArch64 的 SVC 异常: ELR_EL1 已指向 svc 之后的那条指令, 不能再 +4
    // (与 AArch32/AArch64 某些文档里 "ELR += 4" 的写法不同, 以实测为准)
    if (!sw) return &cur->ctx;
    return user_pick_next();
}

// ===================== 启动入口 (user_run_all 内部调用) =====================
void user_launch(void)
{
    user_init_once();

    // 单任务注入模式 (由 user_run_bin 设置): 只启动指定槽位, 不批量 reset 前 n 个
    if (g_single_slot >= 0) {
        int slot = g_single_slot;
        g_single_slot = -1;                 // 消费, 避免污染下次批量启动
        g_task_count = slot + 1;
        g_done = 0;
        for (int i = 0; i < slot; i++) g_ut[i].state = US_DONE;   // 不参与轮转
        // slot 已由 user_run_bin 装载代码 + user_task_reset (READY)
        g_cur = slot;
        g_ut[slot].state = US_RUNNING;
        user_set_resume(slot);
        kprintf("[utask] 注入执行: 槽位 T%d 进入 EL0 (代码页 0x%lx)\n",
                slot, (unsigned long)USER_CODE_VA);
        user_resume(&g_ut[slot].ctx, g_resume_ttbr0, g_resume_tlbi);
    }

    int n = g_want;
    if (n < 1) n = 1;
    if (n > 4) n = 4;                     // 演示上限, 避免刷屏

    g_task_count = n;
    g_done = 0;
    for (int i = 0; i < n; i++) user_task_reset(i);
    for (int i = n; i < USER_MAX_TASKS; i++) g_ut[i].state = US_FREE;

    g_cur = 0;
    g_ut[0].state = US_RUNNING;
    user_set_resume(0);

    kprintf("[utask] 进入 EL0: %d 个任务, 每任务独立页表 + ASID, 代码页 0x%lx\n",
            n, (unsigned long)USER_CODE_VA);
    user_resume(&g_ut[0].ctx, g_resume_ttbr0, g_resume_tlbi);
}

// CLI 入口: 运行 n 个用户任务, 全部退出后返回
uint64_t user_run(int count)
{
    g_want = count;
    return user_run_all();
}

// 翻译层执行后端 (L2): 把外部二进制注入到指定槽位的代码页 (0x80001000),
// 作为单任务在 EL0 执行, 全部退出后返回退出数 (>0 表示成功跑过)。
uint64_t user_run_bin(int slot, const unsigned char *code, uint32_t len)
{
    if (slot < 0 || slot >= USER_MAX_TASKS) return 0;
    if (!code || len == 0 || len > USER_PAGE) return 0;

    user_init_once();

    user_task_t *u = &g_ut[slot];
    kmemset(u->mem + USER_PAGE, 0, USER_PAGE);      // 清代码页残留
    kmemcpy(u->mem + USER_PAGE, code, len);         // 注入到 VA 0x80001000
    user_sync_icache(u->mem + USER_PAGE, u->mem + USER_PAGE + USER_PAGE);

    user_task_reset(slot);     // elr=USER_CODE_VA, spsr=0x3C0, sp=栈顶, x0=slot
    u->state = US_READY;
    u->el_seen = 0;

    g_single_slot = slot;
    g_want = 1;
    return user_run_all();     // 保存内核续延 -> user_launch(单任务分支) -> EL0, 跑完返回
}
