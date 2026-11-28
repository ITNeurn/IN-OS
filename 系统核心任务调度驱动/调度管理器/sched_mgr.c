// sched_mgr.c 全局任务调度管理器
// 修复要点:
//   1) 槽位不再"前移压缩"销毁 —— 原实现 destroy 时把后续 TCB 整体前移,
//      会使外部持有的槽位索引/指针全部失效; 改为原地墓碑 (used 标记), 索引稳定。
//   2) create 复用第一个空槽, 不再依赖"末尾追加", 天然支持槽位回收。
//   3) sched_switch 执行一个时间片后把仍处于 RUN 的任务退回 READY,
//      使任务可被重复调度 (原实现执行完就一直是 RUN, 再也选不到)。
//   4) 全部接口补 null/越界检查。
#ifndef SCHED_MGR_H
#define SCHED_MGR_H

// 任务优先级定义
#define TASK_PRIO_IDLE    0
#define TASK_PRIO_NORMAL  1
#define TASK_PRIO_HIGH    2
#define TASK_PRIO_CRIT    3

// 任务状态枚举
typedef enum {
    TASK_STAT_READY,
    TASK_STAT_RUN,
    TASK_STAT_BLOCK,
    TASK_STAT_SUSPEND,
    TASK_STAT_EXIT
} task_stat_t;

// 任务控制块TCB
typedef struct {
    unsigned int task_id;
    char task_name[32];
    int priority;
    task_stat_t status;
    unsigned int mem_base;
    unsigned int mem_size;
    int used;                       // 新增: 槽位占用标记 (墓碑式, 索引稳定)
    void (*task_entry)(void);
} task_tcb_t;

// 最大同时运行任务数量
#define MAX_TASK_COUNT 16
static task_tcb_t task_pool[MAX_TASK_COUNT];
static int task_active_cnt = 0;
static unsigned int task_auto_id = 1;

// 清空单个TCB
static inline void tcb_clear(task_tcb_t *tcb)
{
    tcb->task_id = 0;
    tcb->priority = TASK_PRIO_IDLE;
    tcb->status = TASK_STAT_EXIT;
    tcb->mem_base = 0;
    tcb->mem_size = 0;
    tcb->used = 0;
    tcb->task_entry = 0;
    for(int i=0; i<32; i++) tcb->task_name[i] = 0;
}

// 初始化调度管理器
void sched_mgr_init(void)
{
    task_active_cnt = 0;
    task_auto_id = 1;
    for(int i=0; i<MAX_TASK_COUNT; i++)
        tcb_clear(&task_pool[i]);
}

// 创建新任务，返回任务ID，0代表失败
unsigned int sched_task_create(const char *name, int prio, unsigned int mem_base, unsigned int mem_size, void (*entry)(void))
{
    if(task_active_cnt >= MAX_TASK_COUNT || !entry)
        return 0;
    // 复用第一个空槽 (索引稳定, 不压缩)
    int idx = -1;
    for(int i=0; i<MAX_TASK_COUNT; i++)
    {
        if(!task_pool[i].used) { idx = i; break; }
    }
    if(idx < 0) return 0;

    task_tcb_t *t = &task_pool[idx];
    tcb_clear(t);
    t->used = 1;
    t->task_id = task_auto_id++;
    t->priority = prio;
    t->status = TASK_STAT_READY;
    t->mem_base = mem_base;
    t->mem_size = mem_size;
    t->task_entry = entry;
    if(name)
    {
        int i = 0;
        for(; name[i] && i<31; i++) t->task_name[i] = name[i];
        t->task_name[i] = 0;
    }
    task_active_cnt++;
    return t->task_id;
}

// 根据任务ID查找TCB指针
static task_tcb_t *sched_find_tcb(unsigned int tid)
{
    for(int i=0; i<MAX_TASK_COUNT; i++)
    {
        if(task_pool[i].used && task_pool[i].task_id == tid)
            return &task_pool[i];
    }
    return 0;
}

// 设置任务状态
int sched_task_set_stat(unsigned int tid, task_stat_t new_stat)
{
    task_tcb_t *t = sched_find_tcb(tid);
    if(!t) return 0;
    t->status = new_stat;
    return 1;
}

// 获取任务当前状态
task_stat_t sched_task_get_stat(unsigned int tid)
{
    task_tcb_t *t = sched_find_tcb(tid);
    if(!t) return TASK_STAT_EXIT;
    return t->status;
}

// 当前活动任务数
int sched_mgr_active_count(void) { return task_active_cnt; }

// 调度核心：按优先级选出最高就绪任务并执行一个时间片
int sched_switch(void)
{
    int best_idx = -1;
    int best_prio = -1;
    for(int i=0; i<MAX_TASK_COUNT; i++)
    {
        task_tcb_t *t = &task_pool[i];
        if(t->used && t->status == TASK_STAT_READY && t->priority > best_prio)
        {
            best_prio = t->priority;
            best_idx = i;
        }
    }
    if(best_idx == -1)
        return -1;
    task_tcb_t *run_t = &task_pool[best_idx];
    run_t->status = TASK_STAT_RUN;
    // 执行任务入口 (协作式时间片); 若任务没有主动改状态, 退回 READY 以便下轮再调度
    run_t->task_entry();
    if(run_t->status == TASK_STAT_RUN)
        run_t->status = TASK_STAT_READY;
    return (int)run_t->task_id;
}

// 销毁任务，回收TCB资源 (原地墓碑, 不移动其他槽位)
int sched_task_destroy(unsigned int tid)
{
    task_tcb_t *t = sched_find_tcb(tid);
    if(!t) return 0;
    tcb_clear(t);
    if(task_active_cnt > 0) task_active_cnt--;
    return 1;
}

#endif
