// cn_cmds.h - 中文命令别名共享层 (从原版 cterm.h 移植到 AArch64)
// 只提供: cmd_is 匹配 + AL_* 别名表 + 中文状态/优先级名; 不绑定输出通道
// 串口 CLI (cli.c) 与图形桌面 (gui.c) 各自 include 后实现中文命令执行逻辑。
// 源文件须为 UTF-8 (clang 默认按 UTF-8 处理字符串字面量)。
#ifndef CN_CMDS_H
#define CN_CMDS_H

#include "inOS.h"

// 匹配: s 等于中文 cn 或别名表 al 中任一项 (英文/拼音) 即命中
static int cmd_is(const char *s, const char *cn, const char *const *al) {
    if (kstrcmp(s, cn) == 0) return 1;
    for (; *al; al++) if (kstrcmp(s, *al) == 0) return 1;
    return 0;
}

// 别名表: {英文, 拼音, 0} —— 输入任一即可触发对应中文命令
static const char *const AL_HELP[]   = {"help","?","bangzhu",0};
static const char *const AL_ABOUT[]  = {"about","guanyu",0};
static const char *const AL_CLEAR[]  = {"clear","cls","qingping",0};
static const char *const AL_STAT[]   = {"stat","tongji",0};
static const char *const AL_TASKS[]  = {"tasks","ps","renwu",0};
static const char *const AL_HW[]     = {"hardware","usb","yingjian",0};
static const char *const AL_UI[]     = {"ui","qidong","qidongui",0};   // 启动UI (进图形桌面)
static const char *const AL_QUIT[]   = {"exit","quit","tuichu",0};      // 退出 GUI 返回终端
static const char *const AL_SU[]     = {"su","tiquan",0};
static const char *const AL_EXIT[]   = {"logout","jiangquan",0};
static const char *const AL_CREATE[] = {"create","chuangjian",0};
static const char *const AL_RUN[]    = {"runall","run","yunxing",0};
static const char *const AL_STEP[]   = {"step","danbu",0};
static const char *const AL_SNAP[]   = {"snap","kuaizhao",0};
static const char *const AL_RECV[]   = {"recover","huifu",0};
static const char *const AL_WDOG[]   = {"watchdog","kanmengou","kanmen",0};
static const char *const AL_KILL[]   = {"kill","crash","tichu",0};      // 剔除 (故障注入: 运行中崩溃)
static const char *const AL_HANG[]   = {"hang","stuck","kasi",0};       // 卡死 (故障注入: 死锁)
static const char *const AL_SELFTEST[] = {"selftest","cftest","beifenzijian",0};  // 备份自检
static const char *const AL_STRESS[] = {"stress","yace","rongcuo",0};            // 容错压测
static const char *const AL_MMU[] = {"mmu","paging","neicun",0};                 // MMU 状态
static const char *const AL_UTASK[] = {"utask","usertask","yonghu",0};           // 用户任务 (EL0)
static const char *const AL_TRANSRUN[] = {"transrun","xlat","fanyi",0};          // 翻译运行 (X86->ARM 流水线演示)
static const char *const AL_AUTO[]   = {"auto","zidong",0};
static const char *const AL_STOP[]   = {"stop","tingzhi",0};
static const char *const AL_INIT[]   = {"init","chushihua",0};
static const char *const AL_REBOOT[] = {"reboot","chongqi",0};
static const char *const AL_HALT[]   = {"halt","poweroff","guanji",0};
static const char *const AL_TIME[]   = {"time","shijian",0};
static const char *const AL_ECHO[]   = {"echo",0};
static const char *const AL_IRQ[]    = {"irq",0};
static const char *const AL_FILE[]   = {"file","filemgr","wenjian","wenjianguanliqi",0};   // 文件(资源管理器)
static const char *const AL_FMCLOSE[]= {"close","guanbi","zhongduan","terminal",0};         // 关闭/返回终端
static const char *const AL_PKGINST[]= {"install","anzhuang","software","ruanjian",0};        // 软件安装
static const char *const AL_PKGLIST[]= {"pkgs","apps","list","ruanjianliebiao","yiruanzhuang",0}; // 软件列表
static const char *const AL_PKGUNINST[]={"uninstall","remove","xiezai","ruanjianxiezai",0};    // 软件卸载
static const char *const AL_PKGRUN[] = {"runapp","start","yunxingruanjian","qidongruanjian",0}; // 运行软件
static const char *const AL_SETDESK[]= {"setdesktop","desktop","sheweizhuomian","zhuomian",0}; // 设为桌面
static const char *const AL_DEFDESK[]= {"defdesktop","default","huifumoren","zhuomianhuifu",0}; // 恢复默认桌面
static const char *const AL_DRVLIST[]={"drivers","drvs","qudongqi","qudongliebiao",0};        // 驱动列表
static const char *const AL_DRVSTAT[]= {"drvstat","drvinfo","qudongzhuangtai","qudong",0};     // 驱动状态
static const char *const AL_MPSTAT[] = {"mpstat","cpuinfo","duohe","duohezhuangtai",0};        // 多核状态
static const char *const AL_DRVLOAD[] = {"drvload","loaddrv","qudongjiazai","qudong",0};     // 驱动加载

// 中文任务状态名 (对应 task_state_t)
// arm64 平台语义与 x86 端相反: 流水线是 X86编译 -> ARM翻译 (cn_cmds.h 随平台对称)
static const char *cn_state(int s) {
    switch (s) {
        case TASK_WAIT_IR:       return "等待指令";
        case TASK_COMPILE_ARM:   return "X86编译";
        case TASK_TRANS_X86:     return "ARM翻译";
        case TASK_CACHE_STORE:   return "缓存入库";
        case TASK_FORWARD_SCHED: return "转发调度";
        case TASK_RUNNING:       return "运行中";
        case TASK_CRASH_RECOVER: return "崩溃恢复";
        case TASK_FINISH:        return "已完成";
        case TASK_STUCK_DETECT:  return "卡死检测";
        case TASK_RETRY_QUEUE:   return "重试排队";
        default:                 return "空闲";
    }
}

// 中文优先级名 (对应 task_prio_t)
static const char *cn_prio(int p) {
    switch (p) {
        case PRIORITY_LOW:       return "低";
        case PRIORITY_NORMAL:    return "普通";
        case PRIORITY_HIGH:      return "高";
        case PRIORITY_REAL_TIME: return "实时";
        default:                 return "空闲";
    }
}

// 需要最高权限 (提权后) 才能执行的命令判别
static int cmd_need_admin(const char *s) {
    return cmd_is(s,"初始化",AL_INIT) || cmd_is(s,"创建",AL_CREATE) ||
           cmd_is(s,"运行",AL_RUN)    || cmd_is(s,"单步",AL_STEP)   ||
           cmd_is(s,"快照",AL_SNAP)   || cmd_is(s,"恢复",AL_RECV)   ||
           cmd_is(s,"看门狗",AL_WDOG) || cmd_is(s,"自动",AL_AUTO)   ||
           cmd_is(s,"停止",AL_STOP)   || cmd_is(s,"关机",AL_HALT)   ||
           cmd_is(s,"重启",AL_REBOOT) || cmd_is(s,"剔除",AL_KILL)   ||
           cmd_is(s,"卡死",AL_HANG)   || cmd_is(s,"备份自检",AL_SELFTEST) ||
           cmd_is(s,"容错压测",AL_STRESS) || cmd_is(s,"用户任务",AL_UTASK) ||
           cmd_is(s,"翻译运行",AL_TRANSRUN) || cmd_is(s,"软件安装",AL_PKGINST) ||
           cmd_is(s,"软件卸载",AL_PKGUNINST) || cmd_is(s,"设为桌面",AL_SETDESK) ||
           cmd_is(s,"恢复默认",AL_DEFDESK);
}

#endif // CN_CMDS_H
