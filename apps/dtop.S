// dtop.S — 示例"桌面管理器" EL0 载荷 (INPK 包的载荷)
//
// 这是 IN-OS 官方示例应用: 一个桌面管理器。
// 它是合法的 AArch64 EL0 程序, 经 svc 系统调用输出信息, 然后 exit。
// 用 apps/build_pkg.ps1 一键打包成 dtop.inpk。
//
// svc ABI (见 user.c):  x0=调用号 (1=write, x1=buf,x2=len; 0=exit)
// 运行环境: 代码页 0x80001000, x0 入口 = 任务号
.section .text
.p2align 2
.globl _start
_start:
    adr  x1, s1
    mov  x2, s1e - s1
    mov  x0, #1
    svc  #0

    adr  x1, s2
    mov  x2, s2e - s2
    mov  x0, #1
    svc  #0

    adr  x1, s3
    mov  x2, s3e - s3
    mov  x0, #1
    svc  #0

    adr  x1, s4
    mov  x2, s4e - s4
    mov  x0, #1
    svc  #0

    mov  x0, #0
    svc  #0          // exit
1:  b 1b            // 兜底, 不会执行到

s1: .ascii "===== Desktop Manager v1.0 =====\n"
s1e:
s2: .ascii "wallpaper: #0A1327 -> #16294C -> #33518A\n"
s2e:
s3: .ascii "dock: weather  music  schedule  steps\n"
s3e:
s4: .ascii "tap clock to unlock ... (demo, exiting)\n"
s4e:
