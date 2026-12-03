// pkg.c — 软件安装与应用注册表 (私有包格式 INPK)
//
// 包格式 (裸字节, 无头文件依赖):
//   偏移  内容
//   0    魔数 'I' 'N' 'P' 'K'        (4 字节)
//   4    载荷长度 be32                (4 字节, 大端, <= 4096)
//   8    载荷 (AArch64 EL0 字节码)
//
// 安装流程 (串口):
//   安装 <包名> [桌面管理器|系统工具|应用]   -> 内核打印 "[pkg] WAIT"
//   上位机发送 4 字节大端 total_len, 再发送 total_len 字节包体
//   内核校验魔数 -> 写入 /apps/<包名>.inpk -> 写入/更新注册表 /apps/reg.inpk
//
// 运行: user_run_bin(slot0, 载荷, len) 注入 EL0 执行 (与翻译层同一容器)
// 桌面: 注册表标记 "桌面管理器" 的包, 被 gui_main (启动UI) 优先选用, 回退默认手机 UI
#include "inOS.h"

#define PKG_MAGIC0 'I'
#define PKG_MAGIC1 'N'
#define PKG_MAGIC2 'P'
#define PKG_MAGIC3 'K'
// DRVP 魔数 (驱动包, 与 INPK 同构, 仅魔数不同)
#define DRVP_MAGIC0 'D'
#define DRVP_MAGIC1 'R'
#define DRVP_MAGIC2 'V'
#define DRVP_MAGIC3 'P'
#define PKG_MAX_PAYLOAD 4096
#define PKG_REG_PATH "/apps/reg.inpk"
#define PKG_DIR_PREFIX "/apps/"
#define PKG_MAX_NAME 24
#define PKG_MAX_TYPE 16

// 接收缓冲 (cli.c 收完整个包后交给 pkg_install_buffer)
unsigned char g_pkg_rxbuf[PKG_MAX_PAYLOAD + 16];
static char g_pkg_desktop[PKG_MAX_NAME];                // "设为桌面" 的包名, 空 = 默认 UI

// ---------- 工具 ----------
static uint32_t be32_load(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

// 构造 /apps/<name>.<ext> 路径 (dst 至少 40 字节)
static void pkg_path_ex(const char *name, const char *ext, char *dst) {
    int i = 0;
    while (PKG_DIR_PREFIX[i]) { dst[i] = PKG_DIR_PREFIX[i]; i++; }
    int n = 0;
    while (name[n] && n < PKG_MAX_NAME) { dst[i++] = name[n]; n++; }
    dst[i++] = '.';
    int e = 0;
    while (ext[e]) { dst[i++] = ext[e++]; }
    dst[i] = 0;
}

// 构造 /apps/<name>.inpk 路径 (dst 至少 40 字节)
static void pkg_path(const char *name, char *dst) {
    pkg_path_ex(name, "inpk", dst);
}

// ---------- 注册表 ----------
static int pkg_reg_load(unsigned char *buf, int max) {
    int fid = fs_file_open(PKG_REG_PATH, 0);
    if (fid <= 0) return 0;
    int sz = fs_file_get_size(fid);
    if (sz > max) sz = max;
    int got = fs_file_read((unsigned int)fid, 0, buf, sz);
    fs_file_close((unsigned int)fid);
    if (got < 0) got = 0;
    return got;
}

static void pkg_reg_save(const unsigned char *buf, int len) {
    int fid = fs_file_open(PKG_REG_PATH, 1);
    if (fid <= 0) return;
    fs_file_write((unsigned int)fid, 0, (unsigned char *)buf, len);
    fs_file_close((unsigned int)fid);
}

// 在注册表找 name 行, 返回该行在 buf 中的偏移, 未找到返回 -1
static int pkg_reg_find(const unsigned char *buf, int len, const char *name) {
    int i = 0;
    while (i < len) {
        int j = i;
        int nlen = 0;
        while (j < len && buf[j] != '|' && buf[j] != '\n') { nlen++; j++; }
        if (j - i == 0) { i = j + 1; continue; }
        int expected = 0;
        while (name[expected]) expected++;
        int match = (nlen == expected);
        for (int k = 0; match && k < nlen; k++) if (buf[i + k] != name[k]) match = 0;
        if (match && name[nlen] == 0) return i;
        while (j < len && buf[j] != '\n') j++;
        i = j + 1;
    }
    return -1;
}

static int pkg_reg_delete(unsigned char *buf, int len, const char *name) {
    int off = pkg_reg_find(buf, len, name);
    if (off < 0) return len;
    int end = off;
    while (end < len && buf[end] != '\n') end++;
    if (end < len) end++;
    int remain = len - end;
    for (int k = 0; k < remain; k++) buf[off + k] = buf[end + k];
    return len - (end - off);
}

static void pkg_reg_upsert(const char *name, const char *type, const char *path) {
    unsigned char buf[512];
    int len = pkg_reg_load(buf, sizeof(buf) - 1);
    len = pkg_reg_delete(buf, len, name);
    int o = len;
    int k = 0;
    while (name[k] && o < (int)sizeof(buf) - 2) buf[o++] = (unsigned char)name[k++];
    buf[o++] = '|';
    k = 0;
    while (type[k] && o < (int)sizeof(buf) - 2) buf[o++] = (unsigned char)type[k++];
    buf[o++] = '|';
    k = 0;
    while (path[k] && o < (int)sizeof(buf) - 2) buf[o++] = (unsigned char)path[k++];
    buf[o++] = '\n';
    buf[o] = 0;
    pkg_reg_save(buf, o);
}

// ---------- 安装 (包体已收完, cli.c 填充 g_pkg_rxbuf) ----------
// total = 整个包字节数 (含魔数 + 长度前缀 + 载荷)
int pkg_install_buffer(const char *name, const char *type, uint32_t total) {
    if (total < 8 || total > PKG_MAX_PAYLOAD + 8) {
        kprintf("[pkg] 长度异常: %u (应为 8..%d)\n", (unsigned)total, PKG_MAX_PAYLOAD + 8);
        return -1;
    }
    unsigned char *buf = g_pkg_rxbuf;
    int is_drvp = (buf[0] == DRVP_MAGIC0 && buf[1] == DRVP_MAGIC1 &&
                   buf[2] == DRVP_MAGIC2 && buf[3] == DRVP_MAGIC3);
    int is_inpk = (buf[0] == PKG_MAGIC0 && buf[1] == PKG_MAGIC1 &&
                   buf[2] == PKG_MAGIC2 && buf[3] == PKG_MAGIC3);
    if (!is_drvp && !is_inpk) {
        kprintf("[pkg] 魔数不符: %c%c%c%c (期望 INPK 或 DRVP) — 已丢弃\n",
                buf[0], buf[1], buf[2], buf[3]);
        return -1;
    }
    uint32_t paylen = be32_load(buf + 4);
    if (paylen != total - 8) {
        kprintf("[pkg] 长度前缀 %u 与实际 %u 不符\n", (unsigned)paylen, (unsigned)(total - 8));
        return -1;
    }

    // 驱动包类型自动修正为 "驱动"
    if (is_drvp) type = "驱动";

    char path[48];
    pkg_path_ex(name, is_drvp ? "drvp" : "inpk", path);
    int fid = fs_file_open(path, 1);
    if (fid <= 0) { kprintf("[pkg] 无法创建 %s\n", path); return -1; }
    fs_file_write((unsigned int)fid, 0, buf, total);
    fs_file_close((unsigned int)fid);

    pkg_reg_upsert(name, type, path);
    kprintf("[pkg] 安装成功: %s (%s, %u 字节) -> %s\n", name, type, (unsigned)total, path);
    return 0;
}

// ---------- 列表 ----------
void pkg_list(void) {
    unsigned char buf[512];
    int len = pkg_reg_load(buf, sizeof(buf) - 1);
    kprintf("================ 已安装软件 ================\n");
    if (len <= 0) { kprintf("(空, 使用「安装 <名称> [类型]」从串口装包)\n"); return; }
    kprintf("名称            类型\n");
    int i = 0;
    while (i < len) {
        int j = i; while (j < len && buf[j] != '|') j++;
        for (int k = i; k < j; k++) cons_putc((char)buf[k]);
        cons_putc('\n');
        i = j + 1; while (i < len && buf[i] != '\n') i++; i++;
    }
    if (g_pkg_desktop[0]) kprintf("当前桌面: %s (「恢复默认」可回退)\n", g_pkg_desktop);
    else kprintf("当前桌面: 默认手机 UI (「设为桌面 <名称>」可切换)\n");
}

// ---------- 卸载 ----------
int pkg_uninstall(const char *name) {
    unsigned char buf[512];
    int len = pkg_reg_load(buf, sizeof(buf) - 1);
    if (pkg_reg_find(buf, len, name) < 0) { kprintf("[pkg] 未安装: %s\n", name); return -1; }
    len = pkg_reg_delete(buf, len, name);
    pkg_reg_save(buf, len);

    char path[48]; pkg_path(name, path);
    int fid = fs_file_open(path, 1);
    if (fid > 0) { unsigned char zero[1] = {0}; fs_file_write((unsigned int)fid, 0, zero, 1); fs_file_close((unsigned int)fid); }

    if (g_pkg_desktop[0] && kstrcmp(g_pkg_desktop, name) == 0) g_pkg_desktop[0] = 0;
    kprintf("[pkg] 已卸载: %s\n", name);
    return 0;
}

// ---------- 运行 ----------
int pkg_run(const char *name) {
    char path[48]; pkg_path(name, path);
    int fid = fs_file_open(path, 0);
    if (fid <= 0) { kprintf("[pkg] 未找到包文件: %s\n", path); return -1; }
    int sz = fs_file_get_size(fid);
    if (sz < 8) { fs_file_close((unsigned int)fid); kprintf("[pkg] 包过短\n"); return -1; }
    if (sz > (int)sizeof(g_pkg_rxbuf)) { fs_file_close((unsigned int)fid); kprintf("[pkg] 包过大\n"); return -1; }
    int got = fs_file_read((unsigned int)fid, 0, g_pkg_rxbuf, sz);
    fs_file_close((unsigned int)fid);
    if (got < 8) { kprintf("[pkg] 读取失败\n"); return -1; }

    unsigned char *buf = g_pkg_rxbuf;
    if (buf[0] != PKG_MAGIC0 || buf[1] != PKG_MAGIC1 ||
        buf[2] != PKG_MAGIC2 || buf[3] != PKG_MAGIC3) {
        kprintf("[pkg] 魔数不符, 非 INPK 包\n"); return -1;
    }
    uint32_t paylen = be32_load(buf + 4);
    if (paylen > (uint32_t)got - 8 || paylen == 0) { kprintf("[pkg] 载荷长度异常\n"); return -1; }

    kprintf("[pkg] 运行 %s: 载荷 %u 字节, 注入 EL0...\n", name, (unsigned)paylen);
    uint64_t done = user_run_bin(0, buf + 8, paylen);
    kprintf("[pkg] %s 运行结束 (退出任务数=%lu)\n", name, (unsigned long)done);
    return done > 0 ? 0 : -1;
}

// ---------- 设为桌面 ----------
void pkg_set_desktop(const char *name) {
    unsigned char buf[512];
    int len = pkg_reg_load(buf, sizeof(buf) - 1);
    if (pkg_reg_find(buf, len, name) < 0) { kprintf("[pkg] 未安装: %s (先安装)\n", name); return; }
    int i = 0, k = 0;
    while (name[k] && k < PKG_MAX_NAME - 1) g_pkg_desktop[i++] = name[k++];
    g_pkg_desktop[i] = 0;
    kprintf("[pkg] 已将 %s 设为系统桌面管理器, 下次「启动UI」将运行它 (「恢复默认」可回退)\n", name);
}

void pkg_clear_desktop(void) {
    g_pkg_desktop[0] = 0;
    kprintf("[pkg] 已恢复默认手机 UI 桌面\n");
}

const char *pkg_desktop_name(void) {
    return g_pkg_desktop[0] ? g_pkg_desktop : (const char *)0;
}
