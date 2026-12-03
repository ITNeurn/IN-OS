// drv_loader.c — 运行时驱动加载器 (DRVP 格式, 不重编内核)
//
// 问题: 之前所有驱动都静态编进内核 (drv_register_platform), 加新驱动必须重编内核。
// 解决: 驱动可以像软件一样从串口装成 DRVP 包, 运行时加载进可执行 RAM, 自注册进总线。
//
// DRVP 包格式 (与 INPK 同构, 仅魔数不同):
//   偏移  内容
//   0    魔数 'D' 'R' 'V' 'P'     (4 字节)
//   4    载荷长度 be32            (4 字节, 大端, <= 2048)
//   8    载荷 (位置无关 AArch64 代码)
//
// 载荷入口约定 (偏移 8 即 entry):
//   void drv_entry(const drv_api_t *api);
//   api->register(name, init, status): 转发到内核 drv_register()
//   驱动在 entry 里调 api->register() 完成自注册, 之后由 drv_init_all/总线管理。
//
// 可执行内存: 内核 MMU 把 0x4000_0000-0x7FFF_FFFF 映射为 Normal WBWA 且无 XN,
//   所以拷进静态 .data/.bss 缓冲的代码可以直接取指, 无需改页表。
#include "inOS.h"

#define DRVP_MAX_PAYLOAD 2048
#define DRVP_MAX_LOADED 4

// 可执行加载缓冲 (放在 Normal RAM, 默认可执行)
static unsigned char g_drv_code[DRVP_MAX_PAYLOAD] __attribute__((aligned(16)));

// 已加载驱动记录 (防止重复加载同一包)
static const char *g_loaded_names[DRVP_MAX_LOADED];
static int g_loaded_n = 0;

// 内核给驱动的 API 表 (驱动载荷通过它回调内核, 不直接链接内核符号)
typedef struct {
    int  (*register_drv)(const char *name, int (*init)(void), int (*status)(char *, int));
    void *(*alloc)(int size);          // 简单堆分配 (这里复用静态缓冲后续段, 可选)
} drv_api_t;

static int api_register(const char *name, int (*init)(void), int (*status)(char *, int)) {
    return drv_register(name, init, status);
}
static drv_api_t g_drv_api = { api_register, 0 };

// dsb + isb + icache flush (AArch64 手动维护: 改了内存要执行必须刷指令缓存)
// 关键: BSS 写入后, 新值只在 D-cache; 不取指前必须 clean D-cache 到 PoU,
// 再 invalidate I-cache (全刷), 否则 CPU 从 I-cache 读到旧的 0 (BSS) = udf 指令挂死。
static void drv_flush_icache(void) {
    register unsigned long ctr_el0;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr_el0));
    unsigned long dminline = (ctr_el0 >> 16) & 0xF;   // D-cache line size (words)
    unsigned long dline = 4UL << dminline;            // bytes

    // clean D-cache 覆盖 g_drv_code (按行)
    unsigned long start = (unsigned long)g_drv_code & ~(dline - 1);
    unsigned long end   = (unsigned long)g_drv_code + DRVP_MAX_PAYLOAD;
    for (unsigned long addr = start; addr < end; addr += dline) {
        __asm__ volatile("dc cvac, %0" : : "r"(addr) : "memory");
    }
    __asm__ volatile("dsb ish" ::: "memory");
    // 全刷 I-cache (ialluis = invalidate all to PoU, inner shareable)
    __asm__ volatile("ic ialluis" ::: "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    __asm__ volatile("isb" ::: "memory");
}

// 加载一个 DRVP 包文件 (从 /apps/<name>.drvp 读出, 解析后调 drv_load_payload)
// 返回 0=OK
int drv_load_payload(const char *name, const unsigned char *payload, int paylen);
int drv_load_from_file(const char *name) {
    char path[48];
    int i = 0;
    const char *pre = "/apps/";
    while (pre[i]) { path[i] = pre[i]; i++; }
    int n = 0;
    while (name[n] && n < 24) { path[i++] = name[n]; n++; }
    path[i++] = '.'; path[i++] = 'd'; path[i++] = 'r'; path[i++] = 'v'; path[i++] = 'p'; path[i] = 0;

    int fid = fs_file_open(path, 0);
    if (fid <= 0) { kprintf("[drv] 未找到驱动包: %s (先 软件安装 <名> 上传)\n", path); return -1; }
    int sz = fs_file_get_size(fid);
    if (sz < 8) { fs_file_close((unsigned int)fid); kprintf("[drv] 包过短\n"); return -1; }

    static unsigned char buf[DRVP_MAX_PAYLOAD + 8];
    if (sz > (int)sizeof(buf)) { fs_file_close((unsigned int)fid); kprintf("[drv] 包过大\n"); return -1; }
    int got = fs_file_read((unsigned int)fid, 0, buf, sz);
    fs_file_close((unsigned int)fid);
    if (got < 8) { kprintf("[drv] 读取失败\n"); return -1; }

    if (buf[0] != 'D' || buf[1] != 'R' || buf[2] != 'V' || buf[3] != 'P') {
        kprintf("[drv] 魔数不符, 非 DRVP 包\n"); return -1;
    }
    uint32_t paylen = ((uint32_t)buf[4] << 24) | ((uint32_t)buf[5] << 16) |
                      ((uint32_t)buf[6] << 8)  |  (uint32_t)buf[7];
    if (paylen > (uint32_t)got - 8 || paylen == 0) { kprintf("[drv] 载荷长度异常\n"); return -1; }

    return drv_load_payload(name, buf + 8, (int)paylen);
}

// 加载一个 DRVP 载荷 (payload 已去掉魔数和长度前缀, 直接是代码)
// 返回 0=OK
int drv_load_payload(const char *name, const unsigned char *payload, int paylen) {
    if (paylen <= 0 || paylen > DRVP_MAX_PAYLOAD) {
        kprintf("[drv] 载荷长度异常: %d (1..%d)\n", paylen, DRVP_MAX_PAYLOAD);
        return -1;
    }
    // 防重复加载
    for (int i = 0; i < g_loaded_n; i++) {
        if (g_loaded_names[i] && kstrcmp(g_loaded_names[i], name) == 0) {
            kprintf("[drv] %s 已加载过 (驱动列表 查看)\n", name);
            return -1;
        }
    }
    if (g_loaded_n >= DRVP_MAX_LOADED) { kprintf("[drv] 加载槽已满 (%d)\n", DRVP_MAX_LOADED); return -1; }

    // 拷进可执行缓冲
    for (int i = 0; i < paylen; i++) g_drv_code[i] = payload[i];
    drv_flush_icache();

    // 调载荷入口: void drv_entry(const drv_api_t *api)
    typedef void (*entry_fn)(const drv_api_t *);
    entry_fn entry = (entry_fn)(void *)g_drv_code;
    kprintf("[drv] 加载 %s: 载荷 %d 字节\n", name, paylen);
    entry(&g_drv_api);

    g_loaded_names[g_loaded_n++] = name;   // 记录 (名字指针由调用方保持)
    kprintf("[drv] %s 加载完成 (总驱动数=%d)\n", name, drv_count());
    return 0;
}
