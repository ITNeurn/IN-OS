// mmu.c — M1: 开启 MMU，建立恒等映射（虚拟地址 = 物理地址）
//
// 目的：把"裸地址直通"换成有页表的内存访问，为后续 EL0 用户任务与权限隔离打地基。
// 本次只做恒等映射，不改任何地址，因此对所有既有代码是透明的。
//
// 映射方案（4KB 粒度，T0SZ=32 → 4GB VA 空间，使用 1GB 块映射）：
//   0x0000_0000 - 0x3FFF_FFFF  Device-nGnRnE  （GIC / 串口 / fw_cfg / 外设，禁止取指）
//   0x4000_0000 - 0x7FFF_FFFF  Normal WBWA    （RAM / 内核 / 栈 / 帧缓冲）
//   0x8000_0000 - 0xBFFF_FFFF  Device-nGnRnE
//   0xC000_0000 - 0xFFFF_FFFF  Device-nGnRnE
#include "inOS.h"

// 一级页表：512 项，每项覆盖 1GB（4KB 粒度下 level-1 block）。必须 4KB 对齐。
static uint64_t l1_table[512] __attribute__((aligned(4096)));

#define DESC_BLOCK      (1ULL << 0)          // 块描述符
#define DESC_AF         (1ULL << 10)         // Access Flag (注意: 是 bit 10; bit 11 是 nG)
#define DESC_SH_INNER   (3ULL << 8)          // Inner Shareable (bits 9:8)
#define DESC_ATTR(idx)  ((uint64_t)(idx) << 2)
#define DESC_XN         ((1ULL << 53) | (1ULL << 54))   // PXN | UXN
#define DESC_ADDR(a)    ((uint64_t)(a) & 0x0000FFFFC0000000ULL)   // 1GB 块输出地址位 [47:30]

#define ATTR_DEV        0                    // MAIR attr0 = Device-nGnRnE
#define ATTR_NORMAL     1                    // MAIR attr1 = Normal WBWA

static const char *const g_region_desc[4] = {
    "Device  0x00000000-0x3FFFFFFF",
    "Normal  0x40000000-0x7FFFFFFF",
    "Device  0x80000000-0xBFFFFFFF",
    "Device  0xC0000000-0xFFFFFFFF",
};

uint64_t mmu_read_sctlr(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(v));
    return v;
}

int mmu_enabled(void)
{
    return (int)(mmu_read_sctlr() & 1ULL);
}

const char *mmu_region_name(int idx)
{
    return (idx >= 0 && idx < 4) ? g_region_desc[idx] : "?";
}

// 供用户任务页表复制: 内核 L1 对用户态只读暴露
const uint64_t *mmu_l1_table(void)
{
    return l1_table;
}

void mmu_init(void)
{
    // ---- 1. 只填 4 个块描述符，其余保持 0（无效项，由 BSS 清零保证）----
    l1_table[0] = DESC_ADDR(0x00000000ULL) | DESC_BLOCK | DESC_ATTR(ATTR_DEV)    | DESC_SH_INNER | DESC_AF | DESC_XN;
    l1_table[1] = DESC_ADDR(0x40000000ULL) | DESC_BLOCK | DESC_ATTR(ATTR_NORMAL) | DESC_SH_INNER | DESC_AF;
    l1_table[2] = DESC_ADDR(0x80000000ULL) | DESC_BLOCK | DESC_ATTR(ATTR_DEV)    | DESC_SH_INNER | DESC_AF | DESC_XN;
    l1_table[3] = DESC_ADDR(0xC0000000ULL) | DESC_BLOCK | DESC_ATTR(ATTR_DEV)    | DESC_SH_INNER | DESC_AF | DESC_XN;

    // ---- 2. 内存属性：attr0=Device-nGnRnE(0x00)，attr1=Normal WBWA(0xFF) ----
    uint64_t mair = 0x00ULL | (0xFFULL << 8);

    // ---- 3. 翻译控制 ----
    uint64_t tcr = 32ULL;                       // T0SZ=32 → 4GB VA
    tcr |= (1ULL << 8)  | (1ULL << 10);         // IRGN0/ORGN0 = Write-Back Write-Allocate
    tcr |= (3ULL << 12);                        // SH0 = Inner Shareable
    tcr |= (0ULL << 14);                        // TG0 = 4KB
    tcr |= (1ULL << 23);                        // EPD1 = 1：不使用 TTBR1

    // 物理地址宽度：读 ID_AA64MMFR0_EL1.PARange，上限钳到 40 位
    uint64_t mmfr0;
    __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(mmfr0));
    uint64_t pa_range = mmfr0 & 0xFULL;
    if (pa_range > 2ULL) pa_range = 2ULL;       // 0b010 = 40-bit PA
    tcr |= (pa_range << 32);

    __asm__ volatile("msr mair_el1, %0"  :: "r"(mair));
    __asm__ volatile("msr tcr_el1, %0"   :: "r"(tcr));
    __asm__ volatile("msr ttbr0_el1, %0" :: "r"((uint64_t)l1_table));
    __asm__ volatile("dsb ish" ::: "memory");
    __asm__ volatile("isb");
    __asm__ volatile("tlbi vmalle1" ::: "memory");
    __asm__ volatile("dsb ish" ::: "memory");
    __asm__ volatile("isb");

    // ---- 4. 打开 MMU + D-Cache + I-Cache ----
    // 恒等映射保证：开启后 PC、SP、所有全局变量地址全部仍然有效。
    uint64_t sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= (1ULL << 0);    // M: MMU
    sctlr |= (1ULL << 2);    // C: Data cache
    sctlr |= (1ULL << 12);   // I: Instruction cache
    __asm__ volatile("dsb ish" ::: "memory");
    __asm__ volatile("msr sctlr_el1, %0" :: "r"(sctlr) : "memory");
    __asm__ volatile("isb");
}
