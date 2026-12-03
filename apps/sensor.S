// sensor.S - sample runtime driver (DRVP payload, position-independent)
//
// Entry convention (drv_loader.c): payload offset 0 = entry
//   void drv_entry(const drv_api_t *api);   // x0 = api table pointer
// api table offset 0: int (*register_drv)(name, init, status)
//
// IMPORTANT: drv_entry must be the first symbol in .text (objcopy extracts .bin from .text start).
// AAPCS: any function that uses blr must save x30 (LR) on stack first,
//   otherwise blr overwrites LR and we lose the return address to drv_load_payload.
//
// Build: apps/build_drv.ps1 (outputs sensor.drvp)

.section .text
.p2align 2

// void drv_entry(const drv_api_t *api) - entry (must be first)
.globl drv_entry
drv_entry:
    // Save frame: blr x8 will clobber x30 (LR); must preserve return to drv_load_payload
    stp  x29, x30, [sp, #-16]!
    mov  x29, sp
    ldr  x8, [x0]                 // x8 = api->register_drv
    adr  x0, name                 // x0 = "sensor"
    adr  x1, sensor_init          // x1 = init
    adr  x2, sensor_status        // x2 = status
    blr  x8
    ldp  x29, x30, [sp], #16
    ret

// int sensor_init(void) - return 0 = OK
sensor_init:
    mov  x0, #0
    ret

// int sensor_status(char *buf, int max) - write one status line
sensor_status:
    adr  x8, stxt
    mov  x9, #0
1:  cmp  x9, x1
    b.ge 2f
    ldrb w10, [x8, x9]
    cbz  w10, 2f
    strb w10, [x0, x9]
    add  x9, x9, #1
    b    1b
2:  mov  x0, x9
    ret

name:  .ascii "sensor\0"
stxt:  .ascii "temp sensor TMP1075 @I2C\0"
