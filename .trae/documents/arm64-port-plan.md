# IN OS → ARM64 移植计划 (红米 K20 全功能图形桌面)

## 目标与策略
- 最终目标: 红米 K20 (骁龙 730 / SM7150, AArch64) 上原生运行 IN OS 全功能图形桌面 (开机动画 + HarmonyOS UI + 超级调度器 + 输入)
- 开发策略: 同一份 AArch64 内核代码同时支持两个平台
  - QEMU `-M virt`: 秒级迭代 + PL011 串口调试 (开发台)
  - K20 真机: 薄适配层 (帧缓冲/输入/启动), 不重写业务逻辑
- 编译器: Android NDK aarch64 clang (`--target=aarch64-none-elf -ffreestanding -nostdlib`)

## 架构分层
```
业务层 (纯 C, 跨平台):  调度器流水线 / CLI / 桌面 UI / 中文字库 / 开机动画
平台抽象层 (plat_*):    plat_serial / plat_fb / plat_timer / plat_input
平台实现:               qemu_virt (PL011+ramfb)  |  k20 (继承 bootloader FB + 触摸)
启动层:                 boot.S (AArch64 入口) + 链接脚本  |  真机 Android boot.img 打包
```

## 已完成
- **P0** 工具链+启动验证: NDK clang 编译 AArch64 ELF, QEMU virt 跑通 PL011 串口 + Generic Timer tick (kernel.elf 132KB, QEMU 10.2)
- **P1** 调度器+CLI 移植到 AArch64: 跑通调度流水线 + 中文命令终端 (串口)
- **P2** 帧缓冲桌面: QEMU virt ramfb, 移植 LFB 渲染 (去 x86 paging/VBE), 显示 IN OS 桌面
- **P3** 中断+定时器抢占调度: GICv2 + CNTP 100Hz, ISR 驱动调度器 tick (QEMU Secure EL1 → group0)
- **P3.5** 串口↔图形界面往返: `启动UI`/`ui` 进 ramfb 桌面, `退出`/`exit` 返回串口终端; 修复 run_gui 脚本中文编码导致串口读不到数据、gui 对齐 panic (packed cfg 加 aligned(8))
- **B2** 原版中文特色移植 (已真实验证):
  - 共享别名层 `cn_cmds.h` (中文/拼音/英文三语命令别名) 同时服务串口 CLI 与图形终端
  - 图形终端中文字库渲染: 移植 `font_cn16.h` (Noto Sans SC 16px) + 裁剪版 `gui_cn.h`, 终端改为字节缓冲+像素光标, fcn16 逐码点渲染 UTF-8 (ASCII 8px / CJK 16px)
  - GUI 终端文案全部中文化 (帮助/关于/统计/任务/irq 及所有命令反馈), 欢迎语/提示语中文化
  - 权限层移植到图形终端: `提权`/`降权` (su/jiangquan), 管理类命令 (创建/运行/快照/关机等) 需先提权, 与串口终端一致
  - 验证: `gui_cn_test.ps1` 进 GUI 发中文命令 → 截屏, 无 panic、桌面像素 5/5 PASS、终端区域 2870 个非背景像素 (确认中文字形真实渲染)
  - 关键修复: fcn16_text 的 y 应为行顶部 (原误传 baseline=top+19 致整行下移 24px/末行飞出屏幕); 每码点拷入临时 NUL 缓冲再渲染 (原传行缓冲裸指针致读到行尾旧数据); TERM_ROWH 20→24 (匹配 FCN16_LH/ASC, 与原版 cterm.h 一致)


- **故障注入鲁棒性实测** (fault_test.ps1): 新增「剔除 kill」「卡死 hang」命令 (sched_kill_task/sched_hang_task), QEMU 实测 7/7 通过 — 运行中剔除模块不卡死且无级联, recover 精确回收崩溃/卡死槽位并复用, 自动 demo 批量剔除后定时器中断持续 (无 panic)
- **系统核心任务调度驱动 主链修复 + 真实后端** (core_test.ps1 实测 38/38 通过):
  - 真实后端 `arm64/core_backend.c`: sys_mem_read/write/check_perm 走按 pid 分区的真实内存; fs_file_* 为按路径持久的 RAM 盘; 冻结接口真实生效 (调度器跳过 suspended 任务)
  - `arm64/core_chain.c`: 按依赖顺序把 14 个主链模块编入单翻译单元, 提供 core_selftest() 端到端自检
  - 修复: sched_mgr 销毁不再前移压缩(索引稳定)/时间片后退回 READY; 冻结 ms→tick 单位换算 + 冻池上限; 缓存 LRU 淘汰(原满 64 块恒失败); 比较器环形缓冲(原第 65 次越界写); 拦截器哈希偏移递增(原恒 0); mem_rw 乘法溢出; >16KB 写出分批; 快照写盘/恢复两处数据断链改为 sys_mem_read/write 直读真实内存; 定义真实快照格式(头+哈希表+全局哈希+数据区)并与 hash_parser 对齐; 哈希 reader/parser 改逐字节读避免非对齐异常; 重复 typedef 加宏保护
  - 未纳入(按约定后补): 系统镜像 5 个模块
- **容错能力压测** (tolerance_test.ps1, 命令「容错压测」/stress): 13/13 通过, 200 轮随机损坏耐久也全通过
  - S1 运行中内存随机损坏 -> 快照逐字节恢复 (20/200 轮随机位置, 每轮全量比对)
  - S2 快照文件位翻转 -> CRC 检出, 坏块跳过、好块照常恢复
  - S3 批量注入 10 个 kill/hang -> recover 精确回收 10 个
  - S4 看门狗真实阈值: 超时->崩溃恢复, 死锁->卡死检测 (新增 sched_age_task 测试钩子, 免真实等待)
  - S5 任务池 64 个耗尽 -> 第 65 个优雅返回失败
  - S6 冻结风暴: 10 个冻结任务不推进, 其余照常, 全解冻后恢复
  - 顺带修复: sched_watchdog 原为两个独立 if, 死锁任务(阈值更大)会被超时覆盖成 CRASH; 改为 else if 保留 STUCK
  - 回归: core_test 38/38, fault_test 7/7, run_gui 像素 5/5
- **M1 开启 MMU（恒等映射）** ✅: `arm64/mmu.c`
  - 4KB 粒度 + 1GB 块，4 个区域: Device(0-1G) / Normal(1-2G, 含内核/栈/帧缓冲) / Device(2-3G,3-4G)
  - MAIR(attr0=Device-nGnRnE, attr1=Normal WBWA) + TCR(T0SZ=32, WBWA, Inner Shareable, 4KB, EPD1=1, IPS≤40bit)
  - 置 SCTLR_EL1.M/C/I, 开前后地址探针一致, 串口命令「内存」/mmu 可查状态
  - 踩坑: 描述符 AF 是 bit 10(不是 11); 写错导致取指 fault + 异常向量取指再 fault 的递归死锁(无输出)
  - 回归: core_test 38/38, run_gui 5/5, fault_test 7/7, tolerance 13/13 全通过
  - 注意: 目前仍是全局恒等映射, 任务共享同一地址空间; 按任务页表/EL0 属 M2

## 待执行阶段
| 阶段 | 内容 | 产物 | 验证 |
|------|------|------|------|
| **P1** | 把 kernel_full.c 的调度器+CLI 移植到 AArch64 (去 inb/outb/VGA/32位假设), 跑在 QEMU 串口上 | arm64 内核能跑调度流水线 + help/about CLI | QEMU 串口 |
| **P2** | 帧缓冲桌面: QEMU virt 接 ramfb/virtio-gpu, 移植 cterm/ui_shell/gui_cn 的 LFB 渲染 (去掉 x86 paging/VBE) | QEMU 显示 IN OS 文本桌面 | QEMU 图形窗口 |
| **P3** | 开机动画 + HarmonyOS 桌面全渲染; bootanim.h 改物理直读/恒等映射 | QEMU 播放开机动画并进桌面 | QEMU 图形窗口 |
| **P4** | 真机部署: 打包 Android boot.img (kernel+dtb), `fastboot boot` 不刷写; 运行时解析 DTB 取 bootloader 帧缓冲地址/分辨率 | K20 屏幕显示 IN OS 桌面 (先只读 demo) | 真机 |
| **P5** | 输入: QEMU 端 USB-OTG/PS2 键盘; 真机端触摸 (Qualcomm GENI I2C + Goodix/Focaltech 驱动, 参考现有 i2c_hid.h) | 桌面可交互 | 真机/QEMU |
| **P6** | 真机打磨: 分辨率适配、性能 (Generic Timer 节拍)、稳定启动 | 可日常演示 | 真机 |

## 主要风险与对策
1. **K20 显示**: 不重写 MIPI DSI 面板初始化 (极难) → 继承 bootloader 已点亮的帧缓冲, 从 ABL 传入的 DTB 解析 `simple-framebuffer` 节点取基址/分辨率/像素格式。QEMU 端用 ramfb 验证同一套 FB 写入逻辑。
2. **K20 无键盘**: P4 先做只读自动演示 (播放动画→进桌面→调度器自跑), P5 再接触摸 / USB-OTG 键盘。
3. **bootloader 解锁**: `fastboot boot` 需要 K20 已解锁 (小米解锁工具, 通常 7 天等待)。需用户确认已解锁并装有 adb/fastboot。
4. **指针宽度**: 原内核大量用 `uint32_t` 存地址/指针; AArch64 上指针 64 位, 需系统性替换为 `uintptr_t`/`uint64_t` (P1 处理)。

## 启动协议 (真机)
- ABL (Qualcomm UEFI bootloader) 加载 Android boot.img → 把 kernel 跳到入口, 传入 DTB 指针 (x0 约定)
- 内核解析 DTB: 找 `/chosen` framebuffer / `reserved-memory` 显示区 → 获得 FB 物理地址
- 用 MMU 恒等映射或直接物理写入 FB (EL1 可直写未映射的普通内存? 需要页表; 初期关 MMU 直写物理, 或建恒等映射)
