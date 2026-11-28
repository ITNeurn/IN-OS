// sched.c — 超级调度器 (从 kernel_full.c 移植, 纯 C 无 x86 依赖)
#include "inOS.h"

static task_t task_pool[MAX_TASK];
task_t *task_pool_peek(int idx){ if(idx<0||idx>=MAX_TASK) idx=0; return &task_pool[idx]; }
static sched_stats_t g_stat;
static uint64_t g_kernel_tick = 0;
static uint64_t g_watchdog_tick = 0;
static int g_sched_inited = 0;

// P3: 定时器 ISR 每 tick 调用此钩子 (irq.c 的 timer_isr 是唯一入口)
void (*g_sched_tick_hook)(void) = 0;
void sched_install_tick_hook(void (*fn)(void)) { g_sched_tick_hook = fn; }

void tick_advance(void) { g_kernel_tick++; }
uint64_t sys_get_tick(void) { return g_kernel_tick; }

const char *state_name(task_state_t s) {
    switch (s) {
        case TASK_IDLE: return "IDLE"; case TASK_WAIT_IR: return "WAIT_IR";
        case TASK_COMPILE_ARM: return "COMPILE"; case TASK_TRANS_X86: return "TRANS";
        case TASK_CACHE_STORE: return "CACHE"; case TASK_FORWARD_SCHED: return "FORWARD";
        case TASK_RUNNING: return "RUNNING"; case TASK_CRASH_RECOVER: return "CRASH";
        case TASK_FINISH: return "FINISH"; case TASK_STUCK_DETECT: return "STUCK";
        case TASK_RETRY_QUEUE: return "RETRY"; default: return "?";
    }
}
const char *prio_name(task_prio_t p) {
    switch (p) {
        case PRIORITY_IDLE: return "IDLE"; case PRIORITY_LOW: return "LOW";
        case PRIORITY_NORMAL: return "NORMAL"; case PRIORITY_HIGH: return "HIGH";
        case PRIORITY_REAL_TIME: return "RT"; default: return "?";
    }
}
void sched_reset(void) {
    kmemset(task_pool, 0, sizeof(task_pool));
    kmemset(&g_stat, 0, sizeof(g_stat));
    g_watchdog_tick = 0;
}
int sched_watchdog(void) {
    uint64_t now = sys_get_tick();
    if (now - g_watchdog_tick < WATCHDOG_INTERVAL) return 0;
    g_watchdog_tick = now;
    int stuck = 0;
    for (int i = 0; i < MAX_TASK; i++) {
        task_t *t = &task_pool[i];
        if (t->state == TASK_IDLE || t->state == TASK_FINISH) continue;
        if (now - t->last_run_tick > DEADLOCK_TICK) { t->is_stuck = 1; t->state = TASK_STUCK_DETECT; g_stat.total_stuck++; stuck++; }
        // 修复: 原来超时判断是独立的 if, 死锁任务(阈值更大)会先被标 STUCK 又被标 CRASH。
        // 死锁更严重, 应保留 STUCK 判定, 故用 else if。
        else if (now - t->last_run_tick > TIMEOUT_TICK) { t->is_timeout = 1; t->state = TASK_CRASH_RECOVER; }
    }
    return stuck;
}
int sched_create_task(uint32_t pid, task_prio_t prio, uint32_t seg_id, const unsigned char *ir, uint32_t ir_len) {
    for (int i = 0; i < MAX_TASK; i++) {
        if (task_pool[i].state == TASK_IDLE || task_pool[i].state == TASK_FINISH) {
            task_t *t = &task_pool[i];
            kmemset(t, 0, sizeof(*t));
            t->pid = pid; t->priority = prio; t->state = TASK_WAIT_IR; t->seg_id = seg_id;
            t->create_tick = sys_get_tick(); t->last_run_tick = t->create_tick;
            t->ir_len = ir_len > IR_MAX_BUF ? IR_MAX_BUF : ir_len;
            if (ir && t->ir_len > 0) kmemcpy(t->ir_data, ir, t->ir_len);
            g_stat.total_create++;
            return i;
        }
    }
    return -1;
}
int sched_run_task(int idx) {
    if (idx < 0 || idx >= MAX_TASK) return 0;
    task_t *t = &task_pool[idx];
    if (t->state != TASK_WAIT_IR && t->state != TASK_RETRY_QUEUE) return 0;
    if (t->suspended) return 0;   // 冻结任务不参与调度
    // P3: tick 只由定时器 ISR 推进 (唯一入口), 这里不再手动 tick_advance
    int x86_len = (int)t->ir_len; if (x86_len <= 0) x86_len = 64;
    t->state = TASK_COMPILE_ARM;
    t->state = TASK_TRANS_X86;
    t->state = TASK_CACHE_STORE;
    t->state = TASK_FORWARD_SCHED; g_stat.total_forward_byte += x86_len;
    t->state = TASK_RUNNING; t->last_run_tick = sys_get_tick();
    t->state = TASK_FINISH; g_stat.total_finish++;
    return 1;
}
int sched_run_all(void) {
    sched_watchdog();
    int succ = 0;
    for (int p = PRIORITY_REAL_TIME; p >= PRIORITY_LOW; p--)
        for (int i = 0; i < MAX_TASK; i++) {
            task_t *t = &task_pool[i];
            if (t->priority == (task_prio_t)p && !t->suspended &&
                (t->state == TASK_WAIT_IR || t->state == TASK_RETRY_QUEUE))
                if (sched_run_task(i)) succ++;
        }
    return succ;
}
int sched_snapshot(uint32_t pid, uint32_t vaddr, uint32_t len) {
    (void)pid; (void)vaddr;
    g_stat.total_snap_byte += len;
    return (int)len;
}
int sched_recover_crash(void) {
    int cnt = 0;
    for (int i = 0; i < MAX_TASK; i++) {
        task_t *t = &task_pool[i];
        if (t->state == TASK_CRASH_RECOVER || t->state == TASK_STUCK_DETECT) { g_stat.total_crash++; t->state = TASK_IDLE; cnt++; }
    }
    return cnt;
}
// 故障注入: 运行中剔除指定槽位 -> 崩溃恢复态 (模拟模块运行中异常被剔除)
int sched_kill_task(int idx) {
    if (idx < 0 || idx >= MAX_TASK) return 0;
    task_t *t = &task_pool[idx];
    if (t->state == TASK_IDLE || t->state == TASK_FINISH) return 0;  // 该槽位无运行模块可剔除
    t->state = TASK_CRASH_RECOVER; t->is_timeout = 1;
    g_stat.total_crash++;
    return 1;
}
// 故障注入: 指定槽位死锁 -> 卡死检测态 (模拟模块 hang 住不再推进)
int sched_hang_task(int idx) {
    if (idx < 0 || idx >= MAX_TASK) return 0;
    task_t *t = &task_pool[idx];
    if (t->state == TASK_IDLE || t->state == TASK_FINISH) return 0;
    t->state = TASK_STUCK_DETECT; t->is_stuck = 1;
    g_stat.total_stuck++;
    return 1;
}
int sched_count_active(void) {
    int n = 0;
    for (int i = 0; i < MAX_TASK; i++)
        if (task_pool[i].state != TASK_IDLE && task_pool[i].state != TASK_FINISH) n++;
    return n;
}
void sched_init(void) {
    sched_reset();
    g_sched_inited = 1;
    kprintf("[sched] super_scheduler initialized (pool=%d)\n", MAX_TASK);
}
void sched_pipeline_step(void) {
    uint64_t now = sys_get_tick();
    for (int i = 0; i < MAX_TASK; i++) {
        task_t *t = &task_pool[i];
        if (t->suspended) continue;   // 冻结任务流水线暂停推进
        switch (t->state) {
            case TASK_WAIT_IR: t->state = TASK_COMPILE_ARM; t->last_run_tick = now; break;
            case TASK_COMPILE_ARM: t->state = TASK_TRANS_X86; t->last_run_tick = now; break;
            case TASK_TRANS_X86: t->state = TASK_CACHE_STORE; t->last_run_tick = now; break;
            case TASK_CACHE_STORE: t->state = TASK_FORWARD_SCHED; t->last_run_tick = now; break;
            case TASK_FORWARD_SCHED: g_stat.total_forward_byte += t->ir_len ? t->ir_len : 64; t->state = TASK_RUNNING; t->last_run_tick = now; break;
            case TASK_RUNNING: t->state = TASK_FINISH; t->last_run_tick = now; g_stat.total_finish++; break;
            case TASK_RETRY_QUEUE: t->state = TASK_COMPILE_ARM; t->last_run_tick = now; break;
            default: break;
        }
    }
}

void sched_print_tasks(void) {
    cons_puts("idx  pid   state      prio    seg  retry timeout stuck\n");
    int shown = 0;
    for (int i = 0; i < MAX_TASK; i++) {
        task_t *t = &task_pool[i];
        if (t->state == TASK_IDLE) continue;
        shown++;
        kprintf("%d    %-5u %-10s %-6s %-4u %-5u %-7d %-7d\n",
                i, t->pid, state_name(t->state), prio_name(t->priority),
                t->seg_id, t->retry_times, t->is_timeout, t->is_stuck);
    }
    if (!shown) cons_puts("(no active tasks)\n");
}
void sched_print_stat(void) {
    cons_puts("===== Scheduler Statistics =====\n");
    kprintf("total_create   : %lu\n", g_stat.total_create);
    kprintf("total_finish   : %lu\n", g_stat.total_finish);
    kprintf("total_crash    : %lu\n", g_stat.total_crash);
    kprintf("total_retry    : %lu\n", g_stat.total_retry);
    kprintf("total_stuck    : %lu\n", g_stat.total_stuck);
    kprintf("total_forward  : %lu bytes\n", g_stat.total_forward_byte);
    kprintf("total_snapshot : %lu bytes\n", g_stat.total_snap_byte);
    kprintf("active_tasks   : %d / %d\n", sched_count_active(), MAX_TASK);
    kprintf("kernel_tick    : %lu\n", g_kernel_tick);
}

const sched_stats_t *sched_stats(void) { return &g_stat; }
int sched_find_slot(uint32_t pid) {
    for (int i = 0; i < MAX_TASK; i++)
        if (task_pool[i].state != TASK_IDLE && task_pool[i].pid == pid) return i;
    return -1;
}
int sched_suspend(uint32_t pid) {
    int i = sched_find_slot(pid);
    if (i < 0) return 0;
    task_pool[i].suspended = 1;
    return 1;
}
int sched_resume(uint32_t pid) {
    int i = sched_find_slot(pid);
    if (i < 0) return 0;
    task_pool[i].suspended = 0;
    return 1;
}
int sched_is_live(uint32_t pid) { return sched_find_slot(pid) >= 0; }

// 测试钩子: 把任务的 last_run_tick 回拨 ticks, 使看门狗阈值立即触发 (免去真实等待)
int sched_age_task(int idx, uint64_t ticks) {
    if (idx < 0 || idx >= MAX_TASK) return 0;
    task_t *t = &task_pool[idx];
    if (t->state == TASK_IDLE || t->state == TASK_FINISH) return 0;
    t->last_run_tick -= ticks;   // 无符号回绕在 now-last 计算中仍得到正确差值
    return 1;
}
int sched_count_crash(void) {
    int n = 0;
    for (int i = 0; i < MAX_TASK; i++)
        if (task_pool[i].state == TASK_CRASH_RECOVER || task_pool[i].state == TASK_STUCK_DETECT) n++;
    return n;
}

static int in_pipeline(task_state_t s) {
    return s == TASK_WAIT_IR || s == TASK_COMPILE_ARM || s == TASK_TRANS_X86 ||
           s == TASK_CACHE_STORE || s == TASK_FORWARD_SCHED || s == TASK_RUNNING;
}
static uint32_t g_rng = 0x12345678u;
static uint32_t g_demo_pid = 1;
void sched_demo_tick(void) {
    g_rng = g_rng * 1103515245u + 12345u;
    uint32_t r = g_rng;
    int flowing = 0;
    for (int i = 0; i < MAX_TASK; i++) if (in_pipeline(task_pool[i].state)) flowing++;
    if (flowing < 10) {
        int prio = 1 + (int)((r >> 8) % 4);
        uint32_t seg = 1 + (r >> 16) % 40;
        unsigned char sample[64];
        for (int i = 0; i < 64; i++) sample[i] = (unsigned char)(i + (unsigned char)g_demo_pid);
        sched_create_task(g_demo_pid++, (task_prio_t)prio, seg, sample, 64);
    }
    uint32_t kt = (uint32_t)sys_get_tick();
    if ((kt % 47) == 0) {
        int idx = (int)(r % MAX_TASK);
        for (int k = 0; k < MAX_TASK; k++) {
            task_t *t = &task_pool[(idx + k) % MAX_TASK];
            if (in_pipeline(t->state)) { t->state = TASK_RETRY_QUEUE; t->retry_times++; g_stat.total_retry++; break; }
        }
    }
    if ((kt % 89) == 0) {
        int idx = (int)((r >> 11) % MAX_TASK);
        for (int k = 0; k < MAX_TASK; k++) {
            task_t *t = &task_pool[(idx + k) % MAX_TASK];
            if (in_pipeline(t->state)) { t->state = TASK_CRASH_RECOVER; t->is_timeout = 1; g_stat.total_crash++; break; }
        }
    }
    sched_pipeline_step();
    sched_watchdog();
    if (sched_count_crash() >= 8) sched_recover_crash();
}
