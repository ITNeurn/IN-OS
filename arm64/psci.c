// psci.c — PSCI (ARM Power State Coordination Interface) 调用层
//
// QEMU virt 直接 -kernel 启动时, QEMU 自带模拟 EL3 (BL31), 处理非安全 EL1 的 SMC。
// 从核 (secondary core) 启动必须通过 PSCI CPU_ON, 传统邮箱协议在新 QEMU 已废弃。
//
// conduit: smc #0 (非安全 EL1 -> EL3 监控器)
// PSCI 0.2+ 函数 ID (32/64 位):
//   PSCI_VERSION       0x84000000
//   CPU_OFF            0x84000002
//   CPU_ON (64-bit)    0xC4000003
//   AFFINITY_INFO      0xC4000004
#include "inOS.h"

#define PSCI_VERSION     0x84000000UL
#define PSCI_CPU_ON      0xC4000003UL
#define PSCI_AFFINITY_INFO 0xC4000004UL

#define PSCI_ON_SUCCESS  0

// 通用 PSCI 调用: HVC #0 (非安全 EL1 -> QEMU 内置 PSCI 监控器)
static uint64_t psci_call(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3) {
    register uint64_t x0 asm("x0") = fn;
    register uint64_t x1 asm("x1") = a1;
    register uint64_t x2 asm("x2") = a2;
    register uint64_t x3 asm("x3") = a3;
    __asm__ volatile("hvc #0"
                     : "+r"(x0)
                     : "r"(x1), "r"(x2), "r"(x3)
                     : "memory");
    return x0;
}

// 返回 PSCI 版本 (高16位主, 低16位次), 负数 = 不支持
long psci_version(void) {
    return (long)psci_call(PSCI_VERSION, 0, 0, 0);
}

// 启动指定 mpidr 的从核, entry = 物理入口地址 (恒等映射下 = 虚拟地址)。
// 返回 0 = 成功, 负数 = PSCI 错误码。
long psci_cpu_on(uint64_t mpidr, uint64_t entry) {
    return (long)psci_call(PSCI_CPU_ON, mpidr, entry, 0);
}

// 查询指定 mpidr 状态: 0=off, 1=on, 2=on_pending
long psci_affinity_info(uint64_t mpidr) {
    return (long)psci_call(PSCI_AFFINITY_INFO, mpidr, 0, 0);
}
