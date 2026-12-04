// inOS.h — AArch64 移植版共享头 (类型/平台抽象/调度器+CLI 接口)
#ifndef INOS_H
#define INOS_H

typedef unsigned char      uint8_t;
typedef unsigned short     uint16_t;
typedef unsigned int       uint32_t;
typedef unsigned long long uint64_t;
typedef unsigned long      uintptr_t;
#ifndef NULL
#define NULL ((void*)0)
#endif

// ---- 平台抽象 (plat_qemu.c 实现; 真机另写 plat_k20.c) ----
void     plat_init(void);
void     plat_putc(char c);
int      plat_getc(void);          // 非阻塞轮询: 返回 ASCII, 无数据返回 -1
int      plat_rx_pending(void);    // 非消费探测: 接收 FIFO 有数据返回 1 (开机动画跳过用)
uint64_t plat_tick_ms(void);       // 上电以来毫秒数 (ARM Generic Timer)
uint64_t plat_freq(void);          // Generic Timer 频率 (Hz)
void     plat_halt(void);

// ---- 中断 / 定时器 (irq.c: GICv2 + ARM Generic Timer, P3 抢占式调度) ----
void     plat_irq_init(void);          // 初始化 GICv2 并使能定时器 PPI
void     plat_irq_enable(void);        // CPU 级开 IRQ (daifclr I)
void     plat_timer_start(uint64_t freq, unsigned hz); // 启动周期定时器中断
unsigned long irq_save(void);          // 关 IRQ 返回旧 DAIF (临界区)
void     irq_restore(unsigned long flags);
uint64_t plat_irq_count(void);         // 定时器 ISR 已触发次数 (诊断)

// ---- MMU (mmu.c, M1: 恒等映射; 虚拟地址 = 物理地址) ----
void        mmu_init(void);            // 建立页表并开启 MMU/D-Cache/I-Cache
int         mmu_enabled(void);         // SCTLR_EL1.M
uint64_t    mmu_read_sctlr(void);
const char *mmu_region_name(int idx);  // 0..3 区域描述
const uint64_t *mmu_l1_table(void);    // 内核一级页表 (用户任务页表以其为副本)

// ---- 用户任务 (user.c / user_asm.S, M2: EL0 + svc + 协作式切换) ----
uint64_t    user_run(int count);       // 启动 count 个 EL0 用户任务, 全部退出后返回
uint64_t    user_run_bin(int slot, const unsigned char *code, uint32_t len);  // L2: 注入外部二进制到槽位并执行

// ---- 文件系统 (core_backend.c: 真实 RAM 盘, 按路径持久) ----
int  fs_file_open(const char *path, int mode);
int  fs_file_write(unsigned int fid, unsigned int offset, unsigned char *buf, int len);
int  fs_file_read(unsigned int fid, unsigned int offset, unsigned char *buf, int len);
void fs_file_close(unsigned int fid);
int  fs_file_get_size(unsigned int fid);
int  fs_file_count(void);                          // 现存文件数 (供资源管理器枚举)
int  fs_file_stat(int idx, char *name, int *size); // 按索引枚举: 成功 0, 越界 -1

// 调度器 tick 钩子: 定时器 ISR 作为唯一 tick 入口调用 (主循环不得再调 tick_advance)
extern void (*g_sched_tick_hook)(void);
void sched_install_tick_hook(void (*fn)(void));

// ---- 控制台 (kernel.c 提供, 路由到 plat_putc; P2 会同时写帧缓冲) ----
void cons_putc(char c);
void cons_puts(const char *s);
void cons_clear(void);
void kprintf(const char *fmt, ...);

// ---- klib ----
void *kmemset(void *dst, int c, unsigned long n);
void *kmemcpy(void *dst, const void *src, unsigned long n);
int   kstrcmp(const char *a, const char *b);
int   katoi(const char *s);
unsigned long kstrtoul(const char *s, int base);

// ---- 调度器 (sched.c) ----
#define MAX_TASK 64
#define IR_MAX_BUF 1024
#define TIMEOUT_TICK 5000
#define DEADLOCK_TICK 80000
#define WATCHDOG_INTERVAL 1000

typedef enum {
    PRIORITY_IDLE=0, PRIORITY_LOW=1, PRIORITY_NORMAL=2,
    PRIORITY_HIGH=3, PRIORITY_REAL_TIME=4
} task_prio_t;
typedef enum {
    TASK_IDLE, TASK_WAIT_IR, TASK_COMPILE_ARM, TASK_TRANS_X86,
    TASK_CACHE_STORE, TASK_FORWARD_SCHED, TASK_RUNNING,
    TASK_CRASH_RECOVER, TASK_FINISH, TASK_STUCK_DETECT, TASK_RETRY_QUEUE
} task_state_t;
typedef struct {
    uint32_t pid; task_prio_t priority; task_state_t state;
    uint64_t create_tick, last_run_tick;
    uint32_t seg_id, ir_len; unsigned char ir_data[IR_MAX_BUF];
    uint8_t retry_times, is_timeout, is_stuck;
    uint8_t suspended;   // 任务冻结 (task_freeze_core 通过 sys_interrupt_task 置位, 调度器跳过)
} task_t;

void        sched_reset(void);
int         sched_watchdog(void);
int         sched_create_task(uint32_t pid, task_prio_t prio, uint32_t seg_id, const unsigned char *ir, uint32_t ir_len);
int         sched_run_task(int idx);
int         sched_run_all(void);
int         sched_snapshot(uint32_t pid, uint32_t vaddr, uint32_t len);
int         sched_recover_crash(void);
int         sched_kill_task(int idx);   // 故障注入: 运行中剔除模块 -> 崩溃恢复
int         sched_hang_task(int idx);   // 故障注入: 模块死锁 -> 卡死检测
int         sched_count_active(void);
void        sched_init(void);
void        sched_pipeline_step(void);
const char *state_name(task_state_t s);
const char *prio_name(task_prio_t p);
uint64_t    sys_get_tick(void);
void        tick_advance(void);
void        sched_print_tasks(void);
void        sched_print_stat(void);

// GUI 用统计快照 + 演示流水线驱动
typedef struct {
    uint64_t total_create, total_finish, total_crash, total_retry, total_stuck,
             total_forward_byte, total_snap_byte;
} sched_stats_t;
const sched_stats_t *sched_stats(void);
int         sched_count_crash(void);
void        sched_demo_tick(void);   // 每 tick 推进演示流水线 + 偶发故障
task_t     *task_pool_peek(int idx); // GUI 只读访问任务槽

// 冻结/查询 (供 task_freeze_core 的 sys_interrupt_task/resume/is_running 后端使用)
int         sched_find_slot(uint32_t pid);   // pid -> 槽位, 无则 -1
int         sched_suspend(uint32_t pid);     // 冻结任务 (成功 1)
int         sched_resume(uint32_t pid);      // 解冻任务 (成功 1)
int         sched_is_live(uint32_t pid);     // 任务存在且未结束
int         sched_age_task(int idx, uint64_t ticks);  // 测试钩子: 回拨运行时间戳

// ---- 备份/恢复主链自检 (core_chain.c) ----
int         core_selftest(void);     // 跑完整条链, 打印每步结果, 返回失败项数 (0=全通过)
int         core_faulttest(int rounds);  // 容错压测: 损坏/位翻转/批量故障/看门狗/池耗尽/冻结风暴

// ---- X86->ARM 翻译层 (trans_chain.c, 与 x86 端 arm2x86 对称) ----
int         trans_demo_run(void);    // 端到端演示: X86镜像->编译->转换->注入EL0执行 (L1桩翻译)

// ---- 软件包管理 (pkg.c: INPK 私有包格式 + 注册表 + 桌面管理器) ----
int         pkg_install_buffer(const char *name, const char *type, uint32_t total); // 包体已收完, 校验并落盘
void        pkg_list(void);
int         pkg_uninstall(const char *name);
int         pkg_run(const char *name);
void        pkg_set_desktop(const char *name);
void        pkg_clear_desktop(void);
const char *pkg_desktop_name(void);  // 当前设为桌面的包名, NULL = 默认手机 UI

// ---- 驱动总线 (drv.c: 最小自注册接口) ----
typedef struct {
    const char *name;
    int  (*init)(void);
    int  (*status)(char *buf, int max);
} drv_t;
int         drv_register(const char *name, int (*init)(void), int (*status)(char *, int));
int         drv_init_all(void);      // 启动时统一调用所有驱动 init
void        drv_register_platform(void);  // 登记内置平台驱动 (uart/irq/mmu)
void        drv_list(void);
void        drv_status(const char *name);
int         drv_count(void);

// ---- 多核启动 (smpboot.c, QEMU virt SMP via PSCI) ----
void        smpboot_bringup_secondaries(void);  // core0 唤醒 core1..3
void        secondary_c_main(int coreid);       // 从核入口 (boot.S trampoline 调)
void        smpboot_status(void);               // 每核计数器/上线状态
extern volatile int g_cpu_online[];

// ---- PSCI 调用层 (psci.c) ----
long        psci_version(void);
long        psci_cpu_on(uint64_t mpidr, uint64_t entry);
long        psci_affinity_info(uint64_t mpidr);

// ---- 运行时驱动加载器 (drv_loader.c, DRVP 格式) ----
int         drv_load_from_file(const char *name);   // 从 /apps/<名>.drvp 加载
int         drv_load_payload(const char *name, const unsigned char *payload, int paylen);

// ---- CLI (cli.c) ----
#define CLI_BUF_SIZE 256
void cli_main(void);   // 进入交互式终端循环 (永不返回)

// ---- GUI (gui.c) ----
void gui_main(void);   // 帧缓冲图形桌面主循环 (永不返回)
void gui_bootanim_play(void);   // 开机动画 (ramfb + fw_cfg 外部帧数据; 缺失则跳过)

// ---- Input (input.c: 事件队列) ----
#include "input.h"

// ---- UI main loop (ui_main.c) ----
void ui_start(void);
void ui_stop(void);
int  ui_is_running(void);
int  ui_heartbeat(void);

#endif
