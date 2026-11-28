// core_backend.c — "系统核心任务调度驱动" 的真实后端 (arm64 裸机)
//
// 模块目录里的每个底层 extern 依赖都在这里落地为真实实现, 不再是 stub:
//   sys_mem_read / sys_mem_write / sys_mem_check_perm  真实任务内存区 (静态 RAM, 按 pid 分区)
//   sys_interrupt_task / sys_resume_task / sys_task_is_running  真实冻结 (调度器跳过任务)
//   fs_file_open/read/write/close/get_size             真实 RAM 盘 (按路径持久, close 不丢数据)
//   recovery_file_*                                    转发到 fs_file_*
//   main_hash_check_status                             主哈希可用性探测
#include "inOS.h"

//===================== 真实任务内存区 =====================
// 每个 pid 映射到一块 64KB 的真实内存; 任务不存在则不可访问 (真实权限语义)
#define CORE_MEM_REGIONS   8
#define CORE_MEM_REGION_SZ 65536
static unsigned char g_task_mem[CORE_MEM_REGIONS][CORE_MEM_REGION_SZ];

static int core_region_of(uint32_t pid) { return (int)(pid % CORE_MEM_REGIONS); }

int sys_mem_check_perm(unsigned int pid, unsigned long vaddr)
{
    if (vaddr >= CORE_MEM_REGION_SZ) return 0;   // 超出该任务地址空间
    if (sched_find_slot(pid) < 0) return 0;      // 任务不存在 -> 无内存可访问
    return 1;
}

int sys_mem_read(unsigned int pid, unsigned long vaddr, unsigned char *buf, int len)
{
    if (!buf || len <= 0) return 0;
    if (!sys_mem_check_perm(pid, vaddr)) return 0;
    if (vaddr + (unsigned long)len > CORE_MEM_REGION_SZ)
        len = (int)(CORE_MEM_REGION_SZ - vaddr);
    kmemcpy(buf, &g_task_mem[core_region_of(pid)][vaddr], (unsigned long)len);
    return len;
}

int sys_mem_write(unsigned int pid, unsigned long vaddr, unsigned char *buf, int len)
{
    if (!buf || len <= 0) return 0;
    if (!sys_mem_check_perm(pid, vaddr)) return 0;
    if (vaddr + (unsigned long)len > CORE_MEM_REGION_SZ)
        len = (int)(CORE_MEM_REGION_SZ - vaddr);
    kmemcpy(&g_task_mem[core_region_of(pid)][vaddr], buf, (unsigned long)len);
    return len;
}

//===================== 任务冻结 (真实生效) =====================
int sys_task_is_running(unsigned int pid) { return sched_is_live(pid); }
int sys_interrupt_task(unsigned int pid)  { return sched_suspend(pid); }
int sys_resume_task(unsigned int pid)     { return sched_resume(pid); }

//===================== 真实 RAM 盘 =====================
// 以路径为键持久保存: 关闭后再打开内容仍在, 快照才能"写盘->校验->恢复"闭环。
#define CORE_FS_MAX      8          // 槽位数: 容纳快照(snap0/ft1) + 文件管理器预置文件 + 用户文件
#define CORE_FS_NAME     32
#define CORE_FS_SIZE     262144     // 每个文件 256KB (足够 64 个 4KB 快照块)

typedef struct {
    int  exists;
    int  writable;
    int  size;
    char name[CORE_FS_NAME];
    unsigned char data[CORE_FS_SIZE];
} core_file_t;

static core_file_t g_files[CORE_FS_MAX];

static int core_find_file(const char *path)
{
    if (!path) return -1;
    for (int i = 0; i < CORE_FS_MAX; i++)
        if (g_files[i].exists && kstrcmp(g_files[i].name, path) == 0) return i;
    return -1;
}

int fs_file_open(const char *path, int mode)
{
    if (!path) return 0;
    int i = core_find_file(path);
    if (i < 0) {
        for (int k = 0; k < CORE_FS_MAX; k++) {
            if (!g_files[k].exists) { i = k; break; }
        }
        if (i < 0) return 0;
        g_files[i].exists = 1;
        g_files[i].size = 0;
        g_files[i].writable = 0;
        kmemset(g_files[i].name, 0, CORE_FS_NAME);
        int n = 0;
        while (path[n] && n < CORE_FS_NAME - 1) { g_files[i].name[n] = path[n]; n++; }
        kmemset(g_files[i].data, 0, CORE_FS_SIZE);
    }
    g_files[i].writable = (mode != 0) ? 1 : 0;
    return i + 1;   // fd 从 1 开始, 0 表示失败 (与模块约定一致)
}

int fs_file_write(unsigned int fid, unsigned int offset, unsigned char *buf, int len)
{
    if (!buf || len <= 0) return 0;
    int i = (int)fid - 1;
    if (i < 0 || i >= CORE_FS_MAX || !g_files[i].exists || !g_files[i].writable) return 0;
    if ((int)offset >= CORE_FS_SIZE || (int)offset < 0) return 0;
    if ((int)offset + len > CORE_FS_SIZE) len = CORE_FS_SIZE - (int)offset;
    kmemcpy(g_files[i].data + offset, buf, (unsigned long)len);
    if ((int)offset + len > g_files[i].size) g_files[i].size = (int)offset + len;
    return len;
}

int fs_file_read(unsigned int fid, unsigned int offset, unsigned char *buf, int len)
{
    if (!buf || len <= 0) return 0;
    int i = (int)fid - 1;
    if (i < 0 || i >= CORE_FS_MAX || !g_files[i].exists) return 0;
    if ((int)offset >= g_files[i].size) return 0;
    int avail = g_files[i].size - (int)offset;
    if (len > avail) len = avail;
    kmemcpy(buf, g_files[i].data + offset, (unsigned long)len);
    return len;
}

void fs_file_close(unsigned int fid)
{
    int i = (int)fid - 1;
    if (i < 0 || i >= CORE_FS_MAX) return;
    g_files[i].writable = 0;   // 只关闭句柄, 数据保留 (RAM 盘持久)
}

int fs_file_get_size(unsigned int fid)
{
    int i = (int)fid - 1;
    if (i < 0 || i >= CORE_FS_MAX || !g_files[i].exists) return -1;
    return g_files[i].size;
}

//===================== 枚举 (供文件资源管理器列目录) =====================
int fs_file_count(void)
{
    int n = 0;
    for (int i = 0; i < CORE_FS_MAX; i++)
        if (g_files[i].exists) n++;
    return n;
}

// 按索引(idx 从 0 起, 仅计现存文件)取文件名与大小; 成功返回 0, 越界返回 -1
int fs_file_stat(int idx, char *name, int *size)
{
    if (idx < 0 || !name) return -1;
    int seen = 0;
    for (int i = 0; i < CORE_FS_MAX; i++) {
        if (!g_files[i].exists) continue;
        if (seen == idx) {
            int n = 0;
            while (g_files[i].name[n] && n < CORE_FS_NAME - 1) { name[n] = g_files[i].name[n]; n++; }
            name[n] = 0;
            if (size) *size = g_files[i].size;
            return 0;
        }
        seen++;
    }
    return -1;
}

//===================== 恢复器文件接口 =====================
int recovery_file_open(const char *path, int mode) { return fs_file_open(path, mode); }
int recovery_file_read(unsigned int fid, unsigned int offset, unsigned char *buf, int len)
{ return fs_file_read(fid, offset, buf, len); }
void recovery_file_close(unsigned int fid) { fs_file_close(fid); }

//===================== 哈希可用性 =====================
int main_hash_check_status(void) { return 1; }   // rw_hash(CRC32) 已编入, 主哈希始终可用
