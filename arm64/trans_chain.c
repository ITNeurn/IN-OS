// trans_chain.c — 把"翻译层"编入 arm64 翻译单元, 提供 X86->ARM 翻译后端
//
// 与 x86 端的 arm2x86_trans.c 严格对称, 方向相反:
//   X86 中间码 -> 编译(ARCH_X86) -> X86 二进制
//              -> x86_to_arm_convert (L1 桩: 原样拷贝; L3 填实真实解码)
//              -> ARM 二进制 -> sys_submit_exec_bin_arm 注入 EL0 任务槽执行
//
// include 顺序即依赖顺序: 编译核心 -> 缓存 -> 转发 -> 翻译分发
#include "inOS.h"

// 裸机环境 (-nostdinc) 无标准库头; 翻译层共享文件需 <stdint.h>/<string.h>,
// 定义 INOS_FREESTANDING 让它们跳过系统头 (类型由 inOS.h 提供, 字符串函数由下方映射)。
#define INOS_FREESTANDING
// 翻译层源码 + 编译器对大结构体赋值隐式生成的调用都用到 memcpy/memset/strcpy,
// klib.o 只提供 kmemcpy/kmemset, 在此提供全局标准名映射 (不能用宏: 拦不住编译器生成的调用)。
void *memcpy(void *dst, const void *src, unsigned long n) { return kmemcpy(dst, src, n); }
void *memset(void *dst, int c, unsigned long n) { return kmemset(dst, c, n); }
char *strcpy(char *dst, const char *src) {
    char *d = dst;
    while ((*d++ = *src++) != 0) { }
    return dst;
}

#include "../翻译层/编译器/编译核心/compile_core.c"
#include "../翻译层/编译器/编译缓存/cache_manager.c"
#include "../翻译层/编译器/编译转发/compile_forward.c"
#include "../翻译层/收取编译器翻译的X86转化为ARM提交给内核处理/x862arm_trans.c"

// ===================== 后端桩 (对称于 system/stub_syscalls.c, 签名与翻译层头文件严格对齐) =====================

// 中间码 -> 机器码 (桩: 原样拷贝, 忽略目标 arch; L3 按 arch 真实生成)
int ir_to_machine(arch_t arch, unsigned char *ir_data, int ir_len, unsigned char *out_bin)
{
    (void)arch;
    if (!ir_data || !out_bin || ir_len <= 0) return 0;
    if (ir_len > COMPILE_BLOCK) ir_len = COMPILE_BLOCK;
    kmemcpy(out_bin, ir_data, ir_len);
    return ir_len;
}

// X86 二进制 -> ARM 二进制 (桩: 原样拷贝, 对称于 arm_to_x86_convert; L3 填实 x86 解码 + ARM 生成)
int x86_to_arm_convert(unsigned char *x86_bin, uint32_t x86_len,
                       unsigned char *arm_out, uint32_t *arm_len)
{
    if (!x86_bin || !arm_out || !arm_len || x86_len == 0) {
        if (arm_len) *arm_len = 0;
        return 0;
    }
    if (x86_len > TRANS_BUF_MAX) x86_len = TRANS_BUF_MAX;
    kmemcpy(arm_out, x86_bin, x86_len);
    *arm_len = x86_len;
    return 1;
}

// 编译缓存持久化桩 (arm64 无磁盘缓存, 全部 no-op / 永远 miss 以触发翻译)
int cache_load_from_disk(const char *path) { (void)path; return 0; }
int cache_store_segment(const char *path, uint32_t seg_id, uint32_t arch,
                        unsigned char *ir, int ir_len,
                        unsigned char *bin, int bin_len)
{
    (void)path; (void)seg_id; (void)arch; (void)ir; (void)ir_len; (void)bin; (void)bin_len;
    return 1;
}
int cache_query_hit(uint32_t seg_id, uint64_t ir_hash, unsigned char *out_bin, uint32_t *out_len)
{
    (void)seg_id; (void)ir_hash; (void)out_bin; (void)out_len;
    return 0;   // 永远 miss -> 触发真实翻译
}
void cache_clear_all(const char *path) { (void)path; }
int cache_evict_expire(uint64_t expire_tick) { (void)expire_tick; return 0; }

// rw_hash_calc 由 core_chain.o (rw_hash.c) 提供
extern uint64_t rw_hash_calc(unsigned char *data, int len);

// ===================== 执行后端: 把 ARM 二进制注入 EL0 任务槽并执行 =====================
extern uint64_t user_run_bin(int slot, const unsigned char *code, uint32_t len);

// 翻译产物的执行槽位 (演示固定用 0 号槽; 真实系统应按 pid 分配)
static int g_trans_exec_slot = 0;

int sys_submit_exec_bin_arm(uint32_t pid, unsigned char *bin_data, uint32_t bin_len)
{
    (void)pid;
    if (!bin_data || bin_len == 0) return 0;
    kprintf("[trans] 提交 ARM 镜像到 EL0: %u 字节, 执行槽位 T%d\n",
            (unsigned)bin_len, g_trans_exec_slot);
    uint64_t done = user_run_bin(g_trans_exec_slot, bin_data, bin_len);
    return (done > 0) ? (int)bin_len : 0;
}

// ===================== 端到端演示 =====================
// 取内置 EL0 程序 (.usertext) 的机器码字节作为"待翻译的 X86 镜像":
// 桩翻译原样输出 -> 产物是合法 AArch64 码 -> 注入 EL0 真实执行并产生输出。
// 这验证整条流水线 (入队->缓存miss->编译->转换->提交->EL0执行->svc返回) 端到端贯通;
// L3 填实 x86_to_arm_convert 后, 换成真 x86 字节输入即可。
extern char user_prog_begin[];
extern char user_prog_end[];

int trans_demo_run(void)
{
    kprintf("\n===== X86->ARM 翻译流水线演示 =====\n");
    kprintf("[trans] 阶段说明: 输入 X86 镜像 -> 编译 -> x86_to_arm_convert(桩=原样拷贝) -> 注入 EL0 执行\n");

    trans_init_pipeline("trans_cache");
    trans_set_target_pid(7);

    uint32_t sz = (uint32_t)(user_prog_end - user_prog_begin);
    kprintf("[trans] 输入 X86 镜像: %u 字节 (内置演示程序, 桩阶段以合法 ARM 码充当输入)\n", sz);

    if (!trans_input_x86_ir(1, (unsigned char *)user_prog_begin, (int)sz)) {
        kprintf("[trans] 入队失败\n");
        trans_pipeline_clear();
        return -1;
    }
    int submitted = trans_convert_and_submit();
    if (submitted > 0)
        kprintf("[trans] 流水线完成: 产物 %d 字节已在 EL0 执行完毕 (翻译=L1桩, L3 将填实真实 x86 解码)\n", submitted);
    else
        kprintf("[trans] 流水线无有效产物\n");

    trans_pipeline_clear();
    return submitted > 0 ? 0 : -1;
}
