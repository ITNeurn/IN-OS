// drv.c — 驱动总线 (最小自注册接口, 不加具体设备)
//
// 设计目标: 新驱动按统一接口登记, 启动时统一初始化, 状态可查询。
// 底层驱动只返回状态码, 不反向依赖上层 (不直接 kprintf 打印细节)。
//
// 接口 (drv.h):
//   typedef struct {
//       const char *name;
//       int  (*init)(void);     // 返回 0=OK, 负数=失败
//       int  (*status)(char *buf, int max);  // 写一行状态描述, 返回长度
//   } drv_t;
//
// 注册方式: 驱动用静态全局 drv_t + __attribute__((constructor)) 或在自己的
// 注册函数里调 drv_register(); 启动时 kernel_main 调 drv_init_all()。
//
// 当前内核把现有平台抽象 (串口/中断/MMU/帧缓冲) 登记进来作示例,
// 真正的"硬件设备驱动"未来按同一接口挂载。
#include "inOS.h"

#define DRV_MAX 16

static drv_t g_drv[DRV_MAX];
static int   g_drv_n = 0;
static int   g_drv_ok[DRV_MAX];   // 各驱动 init 结果 (0=OK)

int drv_register(const char *name, int (*init)(void), int (*status)(char *, int)) {
    if (g_drv_n >= DRV_MAX) return -1;
    g_drv[g_drv_n].name = name;
    g_drv[g_drv_n].init = init;
    g_drv[g_drv_n].status = status;
    g_drv_ok[g_drv_n] = -99;   // 未初始化
    g_drv_n++;
    return g_drv_n - 1;
}

int drv_count(void) { return g_drv_n; }

// 启动时统一调用所有已注册驱动的 init
int drv_init_all(void) {
    int fail = 0;
    for (int i = 0; i < g_drv_n; i++) {
        if (!g_drv[i].init) { g_drv_ok[i] = 0; continue; }
        g_drv_ok[i] = g_drv[i].init();
        if (g_drv_ok[i] != 0) fail++;
    }
    return fail;
}

// 命令: 列出所有驱动及其状态
void drv_list(void) {
    kprintf("================ 已注册驱动 ================\n");
    kprintf("序号  名称            状态\n");
    char buf[48];
    for (int i = 0; i < g_drv_n; i++) {
        const char *st = g_drv_ok[i] == 0 ? "就绪" : (g_drv_ok[i] == -99 ? "未初始化" : "错误");
        kprintf("%-4d  %-14s %s", i, g_drv[i].name, st);
        if (g_drv[i].status) {
            int n = g_drv[i].status(buf, sizeof(buf) - 1);
            if (n > 0) { buf[n] = 0; kprintf("  (%s)", buf); }
        }
        kprintf("\n");
    }
    if (g_drv_n == 0) kprintf("(空)\n");
}

// 命令: 打印单个驱动详细状态
void drv_status(const char *name) {
    char buf[96];
    for (int i = 0; i < g_drv_n; i++) {
        if (kstrcmp(g_drv[i].name, name) != 0) continue;
        kprintf("驱动: %s  init结果=%d\n", g_drv[i].name, g_drv_ok[i]);
        if (g_drv[i].status) {
            int n = g_drv[i].status(buf, sizeof(buf) - 1);
            if (n > 0) { buf[n] = 0; kprintf("状态: %s\n", buf); }
        }
        return;
    }
    kprintf("未找到驱动: %s (驱动列表 查看全部)\n", name);
}

// ===================== 内置平台驱动 (示例登记) =====================
// 把现有平台抽象包成驱动条目, 走同一总线; 真正的硬件外设驱动未来按同接口加。
// init 返回 0 = 已就绪 (这些平台层在 kernel.c 已初始化, 这里只登记状态)。
static int uart_init(void) { return 0; }
static int uart_status(char *b, int m) {
    const char *s = "PL011 @0x09000000"; int n = 0;
    while (s[n] && n < m - 1) { b[n] = s[n]; n++; } b[n] = 0; return n;
}
static int irq_init(void) { return 0; }
static int irq_status(char *b, int m) {
    const char *s = "GICv2 Group0, 100Hz tick"; int n = 0;
    while (s[n] && n < m - 1) { b[n] = s[n]; n++; } b[n] = 0; return n;
}
static int mmu_status(char *b, int m) {
    const char *s = mmu_enabled() ? "identity map ON" : "identity map OFF"; int n = 0;
    while (s[n] && n < m - 1) { b[n] = s[n]; n++; } b[n] = 0; return n;
}

void drv_register_platform(void) {
    drv_register("uart",   uart_init, uart_status);
    drv_register("irq",    irq_init,  irq_status);
    drv_register("mmu",   0,         mmu_status);
}
