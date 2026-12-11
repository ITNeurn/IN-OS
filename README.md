# IN-OS

从零实现的操作系统：自研引导（BIOS / UEFI）、内核、中文像素与编码字库、终端与图形界面、
任务调度、系统恢复与快照，以及系统编译器与 ARM→X86 翻译层。

> **关于开发方式**：本系统的代码编写、架构移植、驱动实现与调试等工作**主要由 AI 完成**。
> 作者本人仅负责**系统结构设计、功能定义与代码审计**——即决定"要做什么、架构怎么分层、
> 哪些功能该有/不该有、代码是否正确"，而具体的 C/汇编/PowerShell 代码由 AI 生成并经作者审计后合入。
> 此外，AI 的部分思考记录（设计规划、架构方案、任务拆解等）也保存在仓库的 [`.trae/`](.trae/) 目录中，可供查阅。

## 目录结构

| 路径 | 说明 |
| --- | --- |
| `system/` | 微内核、任务调度核心、通用驱动（内存 / 磁盘 / 显示 / 键盘鼠标） |
| `用户/` | 用户层：图形界面、命令行、调用器、高速内存读写 |
| `字库/` | 像素字库、编码字库、显示驱动与字库管理器 |
| `系统核心任务调度驱动/` | 调度管理器、系统恢复器（哈希校验）、运行备份与快照 |
| `翻译层/` | ARM 指令 → X86 指令翻译、编译核心与编译缓存 |
| `超级调度器/` | 顶层调度器 |
| 根目录 | 引导扇区（`mbr.asm`）、UEFI 引导（`efi64.asm`）、内核（`kernel_full.c`）、镜像构建与烧写脚本、硬件探测头文件（`hwprobe.h`、`usb_xhci.h`、`i2c_hid.h` 等） |

## 构建

依赖 Python 3 与对应汇编 / 编译工具链：

- `python build_iso.py` —— 生成可启动 ISO
- `python build_fat32_iso.py` / `python build_kernel_iso.py` —— 其他镜像构建方式
- `burn_usb.py` —— 把镜像烧写到 U 盘

根目录下以 `_qemu_*.py` / `_test_*.py` 命名的脚本是调试与验证用的临时用例，可按需参考。

## 镜像下载

系统镜像体积较大，未纳入仓库，请在 [Releases](https://github.com/ITNeurn/IN-OS/releases) 下载：

| 镜像 | 说明 |
| --- | --- |
| `system.iso` | 可启动 ISO，可直接挂载到虚拟机 |
| `uefi_boot.img` | UEFI 启动盘镜像，可烧写 U 盘或在 QEMU 中作为磁盘启动 |
| `os.img` | 原始磁盘镜像 |
| `os.vhdx` | Hyper-V 虚拟磁盘镜像 |

QEMU 快速体验：

```
qemu-system-x86_64 -drive file=uefi_boot.img,format=raw
```

## AArch64 移植版

`arm64/` 是面向 AArch64（QEMU `virt` / cortex-a72）的独立移植版，不影响上面的 x86 内核。
已实现：PL011 串口、GICv2 中断、CNTP 100Hz 定时器、ramfb 图形桌面、16px 中文字库渲染、中文命令终端、任务调度与故障注入、快照/哈希/恢复主链。

### 构建与运行

需要 LLVM/NDK clang、QEMU（`qemu-system-aarch64`）与 PowerShell：

```powershell
cd arm64
powershell -File build_arm64.ps1    # 编译 + 启动 QEMU
powershell -File run_gui.ps1        # 图形桌面像素校验
```

进入串口终端后可输入中文命令（也支持拼音/英文别名）：

```
帮助 / 关于 / 统计 / 任务 / 启动UI / 备份自检 / 容错压测 / 退出
```

### 自动化测试

| 脚本 | 覆盖内容 | 结果 |
|---|---|---|
| `run_gui.ps1` | 图形桌面 5 点像素断言 | 5/5 |
| `fault_test.ps1` | 运行中剔除/卡死模块、recover 回收 | 7/7 |
| `core_test.ps1` | 快照/校验/恢复/冻结/缓存/调度主链 | 38/38 |
| `tolerance_test.ps1` | 内存损坏恢复、快照位翻转、看门狗、池耗尽、冻结风暴 | 13/13（支持 `-Rounds 200` 耐久） |

### 文档

- [AArch64 版本说明](arm64/README.md) — 该版本的功能清单、架构、内存布局、命令表与已知限制
- [启动流程](docs/启动流程.md) — 从 `_start` 到第一个中断、串口终端与图形桌面
- [驱动开发指南](docs/驱动开发指南.md) — HAL 契约、移植步骤、中断/显示驱动、调试与验收清单
- [X86 修复记录](docs/X86修复记录.md) — 共享调度/备份模块中修复的 16 项缺陷（含根因与验证）

## 许可证

[MIT](LICENSE)
