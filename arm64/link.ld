/* link.ld — AArch64 裸机链接脚本
   QEMU virt 默认 kernel 加载区起始 0x40080000;
   真机从 Android boot.img 加载, 基址不同但相对布局一致 (后续可配) */
ENTRY(_start)
SECTIONS {
    . = 0x40080000;
    .vectors : ALIGN(0x800) { *(.vectors) }   /* VBAR_EL1 要求 2048 字节对齐 */
    .text : {
        *(.text.boot)
        *(.text.smp)        /* 从核唤醒 trampoline (多核) */
        *(.text*)
        *(.usertext*)        /* M2: EL0 用户程序 (启动时复制到用户代码页) */
    }
    .rodata : ALIGN(16) { *(.rodata*) }
    .data   : ALIGN(16) { *(.data*) }
    . = ALIGN(16);
    __bss_start__ = .;
    .bss : { *(.bss*) *(COMMON) }
    __bss_end__ = .;
}
