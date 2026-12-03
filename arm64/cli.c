// cli.c — 交互式终端 (从 kernel_full.c 移植, I/O 走 plat 抽象)
// P3.5: 接入原版中文命令系统 (cn_cmds.h), 支持中文/拼音/英文别名, UTF-8 串口
#include "inOS.h"
#include "cn_cmds.h"

static char cli_buf[CLI_BUF_SIZE];
static int  g_priv = 0;       // 权限层: 0=用户层, 1=最高权限 (原版特色移植)

static int getc_block(void) {
    int c;
    // 忙等轮询: wfe 可能在数据已入 FIFO 时死等不到事件, 故不使用 wfe
    for (;;) { c = plat_getc(); if (c >= 0) return c; }
}

static void cli_readline(const char *prompt) {
    cons_puts(prompt);
    int n = 0;
    for (;;) {
        int c = getc_block();
        if (c == 0) continue;
        if (c == 0x1B) { while (n > 0) { cons_putc('\b'); n--; } continue; }   // Esc 清行
        if (c == 0x08 || c == 0x7F) {   // backspace: UTF-8 感知, 一次删一个完整字符
            if (n > 0) {
                do { cons_putc('\b'); n--; }
                while (n > 0 && ((unsigned char)cli_buf[n] & 0xC0) == 0x80);
            }
            continue;
        }
        if (c == 0x0A || c == 0x0D) { cons_putc('\n'); cli_buf[n] = 0; return; }
        // 接受所有可打印字节 (含 UTF-8 中文 0x80-0xFF)
        if (c >= 0x20 && n < CLI_BUF_SIZE - 1) { cli_buf[n++] = (char)c; cons_putc((char)c); }
    }
}
static int cli_tokenize(char *buf, char *args[], int max_args) {
    int n = 0; char *p = buf;
    while (*p && n < max_args) {
        while (*p == ' ') *p++ = 0;
        if (!*p) break;
        args[n++] = p;
        while (*p && *p != ' ') p++;
    }
    if (*p) *p = 0;
    return n;
}

// ===================== 中文输出 (适配 AArch64 平台) =====================
static void cn_help(void) {
    kprintf("================ 可用命令 ================\n");
    kprintf("  帮助            显示本帮助 (help / bangzhu)\n");
    kprintf("  关于            系统信息 (about / guanyu)\n");
    kprintf("  统计            调度器统计 (stat / tongji)\n");
    kprintf("  任务            查看任务池 (tasks / renwu)\n");
    kprintf("  时间            墙钟与内核节拍 (time)\n");
    kprintf("  清屏            清空屏幕 (clear / qingping)\n");
    kprintf("  提权 / 降权     切换最高权限 / 回到用户层 (su / tiquan)\n");
    kprintf("  ---- 以下命令需先[提权] ----\n");
    kprintf("  创建 <进程号> <段号> <优先级1-4>   (create)\n");
    kprintf("  运行 / 单步     批量调度 / 流水线推进一拍 (runall / step)\n");
    kprintf("  快照 <进程号> <十六进制地址> <长度> (snap)\n");
    kprintf("  恢复 / 看门狗 / 自动 / 停止 / 初始化\n");
    kprintf("  剔除 <槽位> / 卡死 <槽位>   故障注入: 运行中剔除模块 / 模拟死锁 (kill/hang)\n");
    kprintf("  备份自检        快照/校验/恢复/冻结/缓存 全链路自检 (selftest/cftest)\n");
    kprintf("  容错压测 [轮数] 损坏/位翻转/批量故障/看门狗/池耗尽/冻结风暴 (stress/yace)\n");
    kprintf("  内存            查看 MMU 状态与恒等映射区域 (mmu/paging)\n");
    kprintf("  用户任务 [数量] 在 EL0 运行用户任务演示, 协作式切换 (utask/usertask/yonghu)\n");
    kprintf("  翻译运行       X86镜像->编译->ARM翻译->注入EL0执行 流水线演示 (transrun/xlat/fanyi)\n");
    kprintf("  软件列表       查看已安装软件 (pkgs/apps/list)\n");
    kprintf("  驱动列表       查看已注册驱动 (drivers/drvs)\n");
    kprintf("  驱动状态 <名>   查看单个驱动详情 (drvstat/drvinfo)\n");
    kprintf("  运行软件 <名称> 运行已安装软件 (runapp/start)\n");
    kprintf("  ---- 以下命令需先[提权] ----\n");
    kprintf("  软件安装 <名称> [桌面管理器|系统工具|应用]  串口流式上传 INPK 包 (install/anzhuang)\n");
    kprintf("  软件卸载 <名称> 移除已安装软件 (uninstall/remove)\n");
    kprintf("  设为桌面 <名称>  把已装的桌面管理器设为系统桌面 (setdesktop)\n");
    kprintf("  恢复默认        回退默认手机 UI 桌面 (defdesktop)\n");
    kprintf("  重启 / 关机\n");
    kprintf("提示: 不会打中文可直接敲拼音/英文, 如 bangzhu、help、su;\n");
    kprintf("      也可输入英文后回车直接执行 (命令名支持中英双语别名)。\n");
}

static void cn_about(void) {
    kprintf("==================================================\n");
    kprintf("  IN OS  (c) 2026  裸机微内核操作系统\n");
    kprintf("  AArch64 EL1 freestanding 移植版 (QEMU virt 验证)\n");
    kprintf("  平台: PL011 串口 @0x09000000, ARM 通用定时器 %lu Hz\n",
            (unsigned long)plat_freq());
    kprintf("        GICv2 中断控制器, 抢占式调度 (100Hz 定时器驱动)\n");
    kprintf("  核心: 超级调度器 (任务池 %d / 四级优先级 / 看门狗 / 自愈)\n", MAX_TASK);
    kprintf("  流水线: 等待→X86编译→ARM翻译→缓存→转发→运行\n");
    kprintf("  当前权限: %s\n", g_priv ? "最高权限" : "用户层");
    kprintf("==================================================\n");
}

static void cn_stat(void) {
    const sched_stats_t *st = sched_stats();
    kprintf("================ 调度器统计 ================\n");
    kprintf("总创建任务 : %lu\n", (unsigned long)st->total_create);
    kprintf("总完成任务 : %lu\n", (unsigned long)st->total_finish);
    kprintf("崩溃任务   : %lu\n", (unsigned long)st->total_crash);
    kprintf("重试任务   : %lu\n", (unsigned long)st->total_retry);
    kprintf("卡死任务   : %lu\n", (unsigned long)st->total_stuck);
    kprintf("转发字节   : %lu\n", (unsigned long)st->total_forward_byte);
    kprintf("快照字节   : %lu\n", (unsigned long)st->total_snap_byte);
    kprintf("活动任务   : %d / %d\n", sched_count_active(), MAX_TASK);
    kprintf("内核节拍   : %lu\n", (unsigned long)sys_get_tick());
    kprintf("中断计数   : %lu\n", (unsigned long)plat_irq_count());
}

static void cn_tasks(void) {
    int shown = 0;
    kprintf("槽位  进程号  状态        优先级  段号  重试  标志\n");
    for (int i = 0; i < MAX_TASK; i++) {
        task_t *t = task_pool_peek(i);
        if (!t || t->state == TASK_IDLE) continue;
        shown++;
        kprintf("槽位%-2d 进程号%-3u 状态%-8s 优先级%-3s 段号%-3u 重试%-2u",
                i, t->pid, cn_state(t->state), cn_prio((int)t->priority),
                t->seg_id, (uint32_t)t->retry_times);
        if (t->is_timeout) kprintf(" 超时");
        if (t->is_stuck)   kprintf(" 卡死");
        kprintf("\n");
    }
    if (!shown) kprintf("(当前没有活动任务, 可在提权后用「创建」命令建立)\n");
}

// ===================== 命令分发 (中文/拼音/英文别名) =====================
static void cli_exec(char *args[], int argc) {
    if (argc == 0) return;
    const char *cmd = args[0];

    if (cmd_is(cmd, "帮助", AL_HELP))  { cn_help(); return; }
    if (cmd_is(cmd, "关于", AL_ABOUT)) { cn_about(); return; }
    if (cmd_is(cmd, "统计", AL_STAT))  { cn_stat(); return; }
    if (cmd_is(cmd, "内存", AL_MMU)) {
        uint64_t sctlr = mmu_read_sctlr();
        kprintf("MMU: %s  SCTLR_EL1=0x%lx (M=%lu C=%lu I=%lu)\n",
                mmu_enabled() ? "已开启(恒等映射)" : "关闭",
                (unsigned long)sctlr,
                (unsigned long)(sctlr & 1), (unsigned long)((sctlr >> 2) & 1),
                (unsigned long)((sctlr >> 12) & 1));
        for (int i = 0; i < 4; i++) kprintf("  L1[%d] %s\n", i, mmu_region_name(i));
        return;
    }
    if (cmd_is(cmd, "任务", AL_TASKS)) { cn_tasks(); return; }
    if (cmd_is(cmd, "时间", AL_TIME))  {
        kprintf("墙钟=%lu ms  内核节拍=%lu  中断次数=%lu\n",
                (unsigned long)plat_tick_ms(), (unsigned long)sys_get_tick(),
                (unsigned long)plat_irq_count());
        return;
    }
    if (cmd_is(cmd, "清屏", AL_CLEAR)) { cons_clear(); return; }
    if (cmd_is(cmd, "启动UI", AL_UI)) {
        kprintf("正在进入图形界面…… 进入后输入「退出」(exit) 返回中文终端。\n");
        gui_main();
        return;
    }
    if (cmd_is(cmd, "软件列表", AL_PKGLIST)) { pkg_list(); return; }
    if (cmd_is(cmd, "驱动列表", AL_DRVLIST)) { drv_list(); return; }
    if (cmd_is(cmd, "驱动加载", AL_DRVLOAD)) {
        if (argc < 2) { kprintf("用法: 驱动加载 <已安装的驱动名> (drvload/loaddrv)\n"); return; }
        drv_load_from_file(args[1]);
        return;
    }
    if (cmd_is(cmd, "多核状态", AL_MPSTAT)) { smpboot_status(); return; }
    if (cmd_is(cmd, "驱动状态", AL_DRVSTAT)) {
        if (argc < 2) { kprintf("用法: 驱动状态 <驱动名>   (驱动列表 查看全部)\n"); return; }
        drv_status(args[1]);
        return;
    }
    if (cmd_is(cmd, "运行软件", AL_PKGRUN)) {
        if (argc < 2) { kprintf("用法: 运行软件 <已安装名称>\n"); return; }
        pkg_run(args[1]);
        return;
    }
    if (cmd_is(cmd, "提权", AL_SU)) {
        if (g_priv) { kprintf("已经是最高权限。\n"); return; }
        g_priv = 1; kprintf("已获得最高权限 (提示符 #)。可用「降权」退回用户层。\n");
        return;
    }
    if (cmd_is(cmd, "降权", AL_EXIT)) {
        g_priv = 0; kprintf("已回到用户层 (提示符 >)。\n"); return;
    }
    if (cmd_is(cmd, "irq", AL_IRQ)) {
        kprintf("中断控制器: GICv2, 定时器 PPI id=30 (group0), 频率=%lu Hz\n",
                (unsigned long)plat_freq());
        kprintf("内核节拍=%lu  中断触发次数=%lu\n",
                (unsigned long)sys_get_tick(), (unsigned long)plat_irq_count());
        return;
    }
    if (cmd_is(cmd, "echo", AL_ECHO)) {
        for (int i = 1; i < argc; i++) { cons_puts(args[i]); if (i < argc - 1) cons_putc(' '); }
        cons_putc('\n'); return;
    }

    // ---- 以下需要最高权限 ----
    if (!g_priv) {
        if (cmd_need_admin(cmd))
            kprintf("权限不足: 「%s」需要最高权限, 请先执行 提权 (su)。\n", cmd);
        else
            kprintf("未知命令: %s  (输入 帮助 查看全部命令)\n", cmd);
        return;
    }

    if (cmd_is(cmd, "初始化", AL_INIT)) { sched_init(); kprintf("超级调度器已重新初始化。\n"); return; }
    if (cmd_is(cmd, "创建", AL_CREATE)) {
        if (argc < 4) { kprintf("用法: 创建 <进程号> <段号> <优先级1-4>\n"); return; }
        uint32_t pid = (uint32_t)katoi(args[1]);
        uint32_t seg = (uint32_t)katoi(args[2]);
        int p = katoi(args[3]); if (p < 1) p = 1; if (p > 4) p = 4;
        unsigned char sample[64]; for (int i = 0; i < 64; i++) sample[i] = (unsigned char)(i & 0xFF);
        int tid = sched_create_task(pid, (task_prio_t)p, seg, sample, 64);
        if (tid >= 0) kprintf("任务已创建: 槽位=%d 进程号=%u 段号=%u 优先级=%s\n",
                              tid, pid, seg, cn_prio(p));
        else kprintf("创建失败: 任务池已满, 请先 恢复。\n");
        return;
    }
    if (cmd_is(cmd, "运行", AL_RUN)) {
        int ok = sched_run_all(); kprintf("批量调度完成, %d 个任务成功执行。\n", ok); return;
    }
    if (cmd_is(cmd, "单步", AL_STEP)) {
        sched_pipeline_step();
        kprintf("流水线推进一拍, 当前活动任务 %d。\n", sched_count_active()); return;
    }
    if (cmd_is(cmd, "快照", AL_SNAP)) {
        if (argc < 4) { kprintf("用法: 快照 <进程号> <十六进制地址> <长度>\n"); return; }
        uint32_t pid = (uint32_t)katoi(args[1]);
        uint32_t vaddr = (uint32_t)kstrtoul(args[2], 16);
        uint32_t len = (uint32_t)katoi(args[3]);
        int got = sched_snapshot(pid, vaddr, len);
        kprintf("快照完成: 进程号=%u 地址=0x%x 字节数=%d\n", pid, vaddr, got); return;
    }
    if (cmd_is(cmd, "恢复", AL_RECV)) {
        int n = sched_recover_crash(); kprintf("已回收 %d 个崩溃/卡死任务槽位。\n", n); return;
    }
    if (cmd_is(cmd, "看门狗", AL_WDOG)) {
        int stuck = sched_watchdog(); kprintf("看门狗扫描完成, 发现 %d 个卡死任务。\n", stuck); return;
    }
    if (cmd_is(cmd, "备份自检", AL_SELFTEST)) {
        int fail = core_selftest();
        kprintf("备份自检完成: %s\n", fail == 0 ? "全部通过" : "存在失败项");
        return;
    }
    if (cmd_is(cmd, "用户任务", AL_UTASK)) {
        int n = (argc > 1) ? katoi(args[1]) : 2;
        if (n < 1) n = 1; if (n > 4) n = 4;
        kprintf("正在启动 %d 个 EL0 用户任务 (每任务独立页表 + ASID)...\n", n);
        uint64_t done = user_run(n);
        kprintf("用户任务演示结束: %lu 个任务已退出, 已返回 EL1 内核终端。\n",
                (unsigned long)done);
        return;
    }
    if (cmd_is(cmd, "翻译运行", AL_TRANSRUN)) {
        kprintf("正在运行 X86->ARM 翻译流水线演示 (L1 桩翻译: 输入原样输出, 产物注入 EL0)...\n");
        int rc = trans_demo_run();
        kprintf("翻译运行演示结束: %s\n", rc == 0 ? "成功" : "失败");
        return;
    }
    if (cmd_is(cmd, "软件安装", AL_PKGINST)) {
        if (argc < 2) { kprintf("用法: 软件安装 <名称> [桌面管理器|系统工具|应用]\n"); return; }
        const char *name = args[1];
        const char *type = (argc > 2) ? args[2] : "应用";
        // 协议: 上位机先发 4 字节大端 total_len, 再发 total_len 字节包体
        // 包体格式: 魔数INPK(4) + 载荷长度be32(4) + 载荷
        kprintf("[pkg] READY type=%s, 等待 4 字节大端长度前缀...\n", type);
        extern unsigned char g_pkg_rxbuf[];
        uint32_t total = 0;
        int b = 0;
        uint64_t ddl = plat_tick_ms() + 30000;
        while (b < 4) {
            if (plat_tick_ms() > ddl) { kprintf("[pkg] 等待长度前缀超时\n"); return; }
            int c = plat_getc();
            if (c < 0) continue;
            total = (total << 8) | (uint32_t)(unsigned char)c;
            b++;
        }
        if (total < 8 || total > 4104) { kprintf("[pkg] 长度异常 (%u), 取消\n", (unsigned)total); return; }
        kprintf("[pkg] 收到总长 = %u 字节, 接收包体...\n", (unsigned)total);
        int got = 0;
        ddl = plat_tick_ms() + 30000;
        while (got < (int)total) {
            if (plat_tick_ms() > ddl) { kprintf("[pkg] 接收超时 (%d/%u)\n", got, (unsigned)total); return; }
            int c = plat_getc();
            if (c < 0) continue;
            g_pkg_rxbuf[got++] = (unsigned char)c;
        }
        int rc = pkg_install_buffer(name, type, total);
        kprintf("[pkg] 安装结果: %s\n", rc == 0 ? "成功" : "失败");
        return;
    }
    if (cmd_is(cmd, "软件卸载", AL_PKGUNINST)) {
        if (argc < 2) { kprintf("用法: 软件卸载 <名称>\n"); return; }
        pkg_uninstall(args[1]);
        return;
    }
    if (cmd_is(cmd, "设为桌面", AL_SETDESK)) {
        if (argc < 2) { kprintf("用法: 设为桌面 <已安装的桌面管理器名称>\n"); return; }
        pkg_set_desktop(args[1]);
        return;
    }
    if (cmd_is(cmd, "恢复默认", AL_DEFDESK)) {
        pkg_clear_desktop();
        return;
    }
    if (cmd_is(cmd, "容错压测", AL_STRESS)) {
        int rounds = (argc > 1) ? katoi(args[1]) : 20;
        int fail = core_faulttest(rounds);
        kprintf("容错压测完成: %s\n", fail == 0 ? "全部通过" : "存在失败项");
        return;
    }
    if (cmd_is(cmd, "剔除", AL_KILL)) {
        if (argc < 2) { kprintf("用法: 剔除 <槽位>   (故障注入: 运行中剔除模块)\n"); return; }
        int idx = katoi(args[1]);
        if (sched_kill_task(idx)) kprintf("已剔除槽位 %d 的运行模块 (置为崩溃恢复)。\n", idx);
        else kprintf("剔除失败: 槽位 %d 无运行模块。\n", idx);
        return;
    }
    if (cmd_is(cmd, "卡死", AL_HANG)) {
        if (argc < 2) { kprintf("用法: 卡死 <槽位>   (故障注入: 模拟模块死锁)\n"); return; }
        int idx = katoi(args[1]);
        if (sched_hang_task(idx)) kprintf("已注入死锁: 槽位 %d (置为卡死检测)。\n", idx);
        else kprintf("注入失败: 槽位 %d 无运行模块。\n", idx);
        return;
    }
    if (cmd_is(cmd, "自动", AL_AUTO)) {
        sched_install_tick_hook(sched_demo_tick);
        kprintf("自动演示已开启 (定时器中断驱动流水线)。\n"); return;
    }
    if (cmd_is(cmd, "停止", AL_STOP)) {
        sched_install_tick_hook(0);
        kprintf("自动演示已停止。\n"); return;
    }
    if (cmd_is(cmd, "关机", AL_HALT)) {
        kprintf("系统正在关机, 请按电源键重启。\n"); plat_halt(); return;
    }
    if (cmd_is(cmd, "重启", AL_REBOOT)) {
        kprintf("正在重启……\n"); plat_halt(); return;   // AArch64: 后续用 PSCI SYSTEM_RESET
    }
    kprintf("未知命令: %s  (输入 帮助 查看全部命令)\n", cmd);
}

void cli_main(void) {
    cons_puts("IN OS 中文命令终端已就绪。输入「帮助」查看全部命令；不会打中文可直接输入拼音/英文。\n");
    for (;;) {
        cli_readline(g_priv ? "sys_sched # " : "sys_sched > ");
        char *args[16];
        int argc = cli_tokenize(cli_buf, args, 16);
        cli_exec(args, argc);
    }
}
