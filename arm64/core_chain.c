// core_chain.c — 把"系统核心任务调度驱动"的 14 个主链模块编进一个翻译单元,
// 并提供 core_selftest() 端到端自检 (真实内存 / 真实 RAM 盘 / 真实冻结)。
//
// 包含顺序即依赖顺序: 哈希底层 -> 比较/解析 -> 恢复器 -> 内存/缓存 -> 映射 -> 冻结 -> 调度管理器
#include "inOS.h"

// ---- 系统恢复器: 哈希校验链 ----
#include "../系统核心任务调度驱动/系统恢复器/读写器检验器/读写器哈希值/rw_hash.c"
#include "../系统核心任务调度驱动/系统恢复器/读写器检验器/读写器哈希值的哈希值/hash_of_hash.c"
#include "../系统核心任务调度驱动/系统恢复器/读写器检验器/哈希值校验器/哈希值校验核心/比较器/备用哈希/backup_hash.c"
#include "../系统核心任务调度驱动/系统恢复器/读写器检验器/哈希值校验器/哈希值校验核心/比较器/比较核心/compare_core.c"
#include "../系统核心任务调度驱动/系统恢复器/读写器检验器/哈希值校验器/哈希值获取核心/读取器/hash_reader.c"
#include "../系统核心任务调度驱动/系统恢复器/读写器检验器/哈希值校验器/哈希值获取核心/解析器/hash_parser.c"
#include "../系统核心任务调度驱动/系统恢复器/读写器检验器/哈希值校验器/哈希值校验核心/拦截器/hash_interceptor.c"
#include "../系统核心任务调度驱动/系统恢复器/读写器/recovery_rw.c"

// ---- 系统运行备份管理器 ----
#include "../系统核心任务调度驱动/系统运行备份管理器/快照处理器/快照缓存器/基础内存读写器/mem_rw.c"
#include "../系统核心任务调度驱动/系统运行备份管理器/快照处理器/快照缓存器/基础读写器/cache_rw.c"
#include "../系统核心任务调度驱动/系统运行备份管理器/快照处理器/快照映射器/snap_mapper.c"
#include "../系统核心任务调度驱动/系统运行备份管理器/内存读写器/ackup_mem_rw.c"
#include "../系统核心任务调度驱动/系统运行备份管理器/中断器/冻结核心/task_freeze_core.c"

// ---- 调度管理器 ----
#include "../系统核心任务调度驱动/调度管理器/sched_mgr.c"

//===================== 端到端自检 =====================
static int cs_pass = 0, cs_fail = 0;
static void cs(const char *name, int ok)
{
    if (ok) { cs_pass++; kprintf("  [OK]   %s\n", name); }
    else    { cs_fail++; kprintf("  [FAIL] %s\n", name); }
}

static unsigned char cs_pat[4096];
static unsigned char cs_chk[4096];
static unsigned char cs_tmp[64];

static void cs_dummy_task(void) { }

int core_selftest(void)
{
    cs_pass = 0; cs_fail = 0;
    kprintf("\n===== 备份恢复主链自检 =====\n");

    // 0) 环境: 建一个真实任务 pid=1
    sched_init();
    unsigned char ir[64];
    for (int i = 0; i < 64; i++) ir[i] = (unsigned char)i;
    int slot = sched_create_task(1, PRIORITY_NORMAL, 1, ir, 64);
    cs("创建任务 pid=1", slot >= 0);

    // 1) 真实任务内存读写 + 权限
    for (int i = 0; i < 4096; i++) cs_pat[i] = (unsigned char)(i * 7 + 3);
    cs("sys_mem_write 4096 字节", sys_mem_write(1, 0, cs_pat, 4096) == 4096);
    int same = (sys_mem_read(1, 0, cs_chk, 4096) == 4096);
    if (same) for (int i = 0; i < 4096; i++) if (cs_chk[i] != cs_pat[i]) { same = 0; break; }
    cs("sys_mem_read 回读一致", same);
    cs("越界地址被拒绝", sys_mem_read(1, 65536, cs_chk, 16) == 0);
    cs("不存在的任务不可访问", sys_mem_check_perm(999, 0) == 0);

    // 2) 快照写盘 + 校验
    cs("快照写盘", recovery_write_snap("snap0", 1, 0, 4096) == 1);
    cs("快照校验(完好)", recovery_verify_snap("snap0") == 0);

    // 3) 篡改任务内存 -> 快照仍完好 -> 用快照恢复
    unsigned char evil[16];
    for (int i = 0; i < 16; i++) evil[i] = 0xAA;
    sys_mem_write(1, 100, evil, 16);
    int tampered = (sys_mem_read(1, 100, cs_tmp, 16) == 16);
    if (tampered) for (int i = 0; i < 16; i++) if (cs_tmp[i] != 0xAA) { tampered = 0; break; }
    cs("任务内存已被篡改", tampered);
    cs("快照未受影响", recovery_verify_snap("snap0") == 0);
    cs("恢复字节数", recovery_load_snap("snap0", 1, 0, 4096) == 4096);
    same = (sys_mem_read(1, 0, cs_chk, 4096) == 4096);
    if (same) for (int i = 0; i < 4096; i++) if (cs_chk[i] != cs_pat[i]) { same = 0; break; }
    cs("恢复后内存与原始一致", same);

    // 4) 篡改快照文件 -> 必须被 CRC 检出
    int fid = fs_file_open("snap0", 1);
    unsigned char z = 0x5A;
    fs_file_write(fid, 1024 + 100, &z, 1);   // 数据区 = 1024 起
    fs_file_close(fid);
    cs("篡改快照被检出", recovery_verify_snap("snap0") > 0);
    cs("重写干净快照", recovery_write_snap("snap0", 1, 0, 4096) == 1);
    cs("重写后校验通过", recovery_verify_snap("snap0") == 0);

    // 5) 快照头解析
    fid = fs_file_open("snap0", 0);
    snap_header_t h;
    int hok = hash_parser_read_header(fid, &h);
    cs("头部解析/魔数/块数", hok == 1 && h.magic == 0x534E4150u && h.block_count == 1);
    cs("数据区偏移正确", h.data_start_offset == 1024);
    fs_file_close(fid);

    // 6) 哈希算法
    unsigned int crc = rw_hash_calc(cs_pat, 4096);
    cs("CRC32 校验", rw_hash_check(cs_pat, 4096, crc) == 1);
    unsigned int fnv = backup_hash_calc(cs_pat, 4096);
    cs("FNV 备用哈希", backup_hash_verify(cs_pat, 4096, fnv) == 1);
    cs("哈希的哈希自洽", hash_of_hash_verify(hash_of_hash_calc()) == 1);

    // 7) 比较器: 200 次调用不越界 (原第 65 次就越界写)
    compare_reset();
    for (int i = 0; i < 200; i++) compare_single_block(i, cs_pat, 64, rw_hash_calc(cs_pat, 64), 0);
    cs("比较器 200 次无越界", compare_get_fail_count() == 0);

    // 8) 拦截器: 多块哈希偏移递增 (原恒为 0)
    hash_record_clear();
    intercept_write_capture(cs_pat, 4096);
    intercept_write_capture(cs_pat, 4096);
    unsigned int o0 = 0, o1 = 0, c0 = 0, c1 = 0;
    int g0 = hash_record_get(0, &o0, &c0);
    int g1 = hash_record_get(1, &o1, &c1);
    cs("拦截器多块偏移递增", g0 && g1 && o0 == 0 && o1 == 4096);

    // 9) 缓存: 80 块全部写入 (原满 64 块后恒失败)
    cache_pool_clear();
    int okw = 0;
    unsigned char blk[64];
    for (int i = 0; i < 80; i++) {
        for (int k = 0; k < 64; k++) blk[k] = (unsigned char)(i + k);
        if (cache_write((unsigned)(i * 4096), blk, 64)) okw++;
    }
    cs("缓存 80 块全部写入(LRU)", okw == 80);
    cs("最近块可读回", cache_read((unsigned)(79 * 4096), blk, 64) == 1 && blk[0] == 79);

    // 10) 映射器
    mapper_clear_all();
    unsigned int mo = 0, mc = 0;
    mapper_add_entry(0x1000, 0, 0x1234);
    int mok = mapper_lookup_by_vaddr(0x1000, &mo, &mc);
    cs("映射器登记/查询", mok == 1 && mo == 0 && mc == 0x1234);
    mapper_add_entry(0x1000, 0x2000, 0x5678);
    mok = mapper_lookup_by_vaddr(0x1000, &mo, &mc);
    cs("重复登记原地更新", mok == 1 && mo == 0x2000 && mc == 0x5678);

    // 11) 冻结真实生效
    int s2 = sched_create_task(2, PRIORITY_HIGH, 2, ir, 64);
    cs("创建任务 pid=2", s2 >= 0);
    task_t *t2 = task_pool_peek(s2);
    t2->state = TASK_WAIT_IR; t2->suspended = 0;
    cs("冻结任务", freeze_task(2, 1000) == 1);
    sched_pipeline_step();
    cs("冻结后流水线不推进", t2->state == TASK_WAIT_IR);
    cs("解冻任务", unfreeze_task(2) == 1);
    sched_pipeline_step();
    cs("解冻后流水线恢复", t2->state == TASK_COMPILE_ARM);

    // 12) 冻结超时自动解冻 (ms -> tick 换算)
    sched_create_task(3, PRIORITY_LOW, 3, ir, 64);
    cs("冻结 20ms(=2tick)", freeze_task(3, 20) == 1);
    tick_advance(); tick_advance(); tick_advance();
    cs("超时自动解冻", freeze_check_timeout() == 1);

    // 13) 调度管理器
    sched_mgr_init();
    cs("sched_mgr 初始为空", sched_mgr_active_count() == 0);
    unsigned int id1 = sched_task_create("A", TASK_PRIO_HIGH, 0, 4096, cs_dummy_task);
    unsigned int id2 = sched_task_create("B", TASK_PRIO_NORMAL, 0, 4096, cs_dummy_task);
    cs("创建 2 个任务", id1 != 0 && id2 != 0 && sched_mgr_active_count() == 2);
    cs("优先级选优", sched_switch() == (int)id1);
    cs("时间片后回 READY", sched_task_get_stat(id1) == TASK_STAT_READY);
    cs("销毁任务", sched_task_destroy(id1) == 1 && sched_mgr_active_count() == 1);
    unsigned int id3 = sched_task_create("C", TASK_PRIO_CRIT, 0, 4096, cs_dummy_task);
    cs("销毁后槽位可复用", id3 != 0 && sched_mgr_active_count() == 2);

    kprintf("----- 自检结果: 通过 %d / 失败 %d -----\n", cs_pass, cs_fail);
    if (cs_fail == 0) kprintf("===== 主链全部通过 =====\n");
    return cs_fail;
}

//===================== 容错能力压测 =====================
static uint32_t ft_rng = 0x2468ACE1u;
static uint32_t ft_rand(void) { ft_rng = ft_rng * 1664525u + 1013904223u; return ft_rng; }

int core_faulttest(int rounds)
{
    if (rounds <= 0) rounds = 20;
    cs_pass = 0; cs_fail = 0;
    kprintf("\n===== 容错能力压测 (rounds=%d) =====\n", rounds);

    unsigned char ir[64];
    for (int i = 0; i < 64; i++) ir[i] = (unsigned char)i;

    // ---- S1: 运行中内存损坏 -> 快照校验不受影响 -> 快照恢复逐字节修回 ----
    sched_init();
    int slot = sched_create_task(1, PRIORITY_NORMAL, 1, ir, 64);
    int s1_ok = (slot >= 0), s1_rounds = 0;
    for (int rnd = 0; s1_ok && rnd < rounds; rnd++) {
        for (int i = 0; i < 4096; i++) cs_pat[i] = (unsigned char)(i * 13 + rnd * 7 + 1);
        if (sys_mem_write(1, 0, cs_pat, 4096) != 4096) { s1_ok = 0; break; }
        if (recovery_write_snap("ft0", 1, 0, 4096) != 1) { s1_ok = 0; break; }
        int ncorrupt = 1 + (int)(ft_rand() % 8u);
        for (int k = 0; k < ncorrupt; k++) {
            unsigned char bad = (unsigned char)(0xA5u ^ (ft_rand() & 0xFFu));
            unsigned long off = (unsigned long)(ft_rand() % 4096u);
            if (sys_mem_write(1, off, &bad, 1) != 1) { s1_ok = 0; break; }
        }
        if (!s1_ok) break;
        if (recovery_verify_snap("ft0") != 0) { s1_ok = 0; break; }
        if (recovery_load_snap("ft0", 1, 0, 4096) != 4096) { s1_ok = 0; break; }
        if (sys_mem_read(1, 0, cs_chk, 4096) != 4096) { s1_ok = 0; break; }
        for (int i = 0; i < 4096; i++) if (cs_chk[i] != cs_pat[i]) { s1_ok = 0; break; }
        if (!s1_ok) break;
        s1_rounds++;
    }
    cs("S1 内存损坏->恢复 (逐轮字节一致)", s1_ok && s1_rounds == rounds);

    // ---- S2: 快照位翻转 -> 坏块跳过, 好块仍恢复 ----
    for (int i = 0; i < 4096; i++) cs_pat[i] = 0x11;
    sys_mem_write(1, 0, cs_pat, 4096);
    for (int i = 0; i < 4096; i++) cs_pat[i] = 0x22;
    sys_mem_write(1, 4096, cs_pat, 4096);
    int s2 = (recovery_write_snap("ft1", 1, 0, 8192) == 1);
    int fid = fs_file_open("ft1", 1);
    unsigned char b = 0;
    fs_file_read(fid, 1024 + 4096 + 10, &b, 1);
    b ^= 0x01;                                   // 翻转块1数据区一个 bit
    fs_file_write(fid, 1024 + 4096 + 10, &b, 1);
    fs_file_close(fid);
    int detected = (recovery_verify_snap("ft1") > 0);
    unsigned char zbuf[16];
    for (int i = 0; i < 16; i++) zbuf[i] = 0xEE;
    sys_mem_write(1, 0, zbuf, 16);
    sys_mem_write(1, 4096, zbuf, 16);
    int rest = recovery_load_snap("ft1", 1, 0, 8192);
    unsigned char v = 0;
    sys_mem_read(1, 0, &v, 1);    int blk0ok = (v == 0x11);
    sys_mem_read(1, 4096, &v, 1); int blk1skip = (v == 0xEE);
    cs("S2 快照位翻转被 CRC 检出", s2 && detected);
    cs("S2 坏块跳过/好块恢复", blk0ok && blk1skip && rest == 4096);

    // ---- S3: 批量故障注入 -> recover 精确回收 ----
    sched_init();
    int made = 0;
    for (int i = 0; i < 20; i++)
        if (sched_create_task(100u + (uint32_t)i, PRIORITY_NORMAL, (uint32_t)i, ir, 64) >= 0) made++;
    for (int i = 0; i < 5; i++) sched_kill_task(i);
    for (int i = 5; i < 10; i++) sched_hang_task(i);
    int before = sched_count_active();
    int rec = sched_recover_crash();
    int after = sched_count_active();
    cs("S3 批量注入 10 个故障", made == 20 && before == 20);
    cs("S3 recover 精确回收 10 个", rec == 10 && after == 10);

    // ---- S4: 看门狗真实阈值 (超时/死锁) ----
    sched_init();
    int a = sched_create_task(201, PRIORITY_NORMAL, 1, ir, 64);
    int b2 = sched_create_task(202, PRIORITY_NORMAL, 2, ir, 64);
    for (int k = 0; k < WATCHDOG_INTERVAL + 1; k++) tick_advance();
    sched_age_task(a, (uint64_t)TIMEOUT_TICK + 1);
    sched_age_task(b2, (uint64_t)DEADLOCK_TICK + 1);
    sched_watchdog();
    cs("S4 超时阈值->崩溃恢复", task_pool_peek(a)->state == TASK_CRASH_RECOVER);
    cs("S4 死锁阈值->卡死检测", task_pool_peek(b2)->state == TASK_STUCK_DETECT);
    cs("S4 看门狗后可回收", sched_recover_crash() == 2);

    // ---- S5: 任务池耗尽 -> 优雅失败 ----
    sched_init();
    int all = 0;
    for (int i = 0; i < MAX_TASK; i++)
        if (sched_create_task(1000u + (uint32_t)i, PRIORITY_LOW, 1, ir, 8) >= 0) all++;
    int overflow = sched_create_task(9999, PRIORITY_LOW, 1, ir, 8);
    cs("S5 64 个任务全部创建", all == MAX_TASK);
    cs("S5 第 65 个优雅失败", overflow == -1);

    // ---- S6: 冻结风暴 -> 只暂停目标, 其余照常 ----
    sched_init();
    int ids[20];
    for (int i = 0; i < 20; i++) ids[i] = sched_create_task(2000u + (uint32_t)i, PRIORITY_NORMAL, 1, ir, 8);
    for (int i = 0; i < 10; i++) freeze_task(2000u + (uint32_t)i, 0);
    sched_pipeline_step();
    int frozen_still = 1, others_moved = 1;
    for (int i = 0; i < 10; i++) if (task_pool_peek(ids[i])->state != TASK_WAIT_IR) frozen_still = 0;
    for (int i = 10; i < 20; i++) if (task_pool_peek(ids[i])->state != TASK_COMPILE_ARM) others_moved = 0;
    cs("S6 冻结任务不推进", frozen_still);
    cs("S6 其余任务照常推进", others_moved);
    freeze_unfreeze_all();
    sched_pipeline_step();
    int all_moved = 1;
    for (int i = 0; i < 10; i++) if (task_pool_peek(ids[i])->state != TASK_COMPILE_ARM) all_moved = 0;
    cs("S6 全部解冻后恢复推进", all_moved);

    kprintf("----- 容错压测结果: 通过 %d / 失败 %d -----\n", cs_pass, cs_fail);
    return cs_fail;
}
