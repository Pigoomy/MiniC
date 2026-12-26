# ==============================================================================
# Minisys-RV 正式系统 BIOS 固件源码 (v1.0)
# 适用平台：Minisys-RV 五级流水线 RV32IMC + Zicsr 哈佛架构 SoC (Artix-7 xc7a100tfgg484-1)
#
# 功能职责：
#   1. 0x0000_0000 复位入口 (_start)：屏蔽中断，初始化栈顶 sp = 0x0001_0000，
#      设置机器态异常/中断向量基址 mtvec = 0x0000_0100，跳转至主初始化 _bios_boot。
#   2. 0x0000_0100 机器态异常与中断入口 (_trap_entry)：
#      - 分配 64B 对齐中断栈帧，完整保存 16 个 caller-saved 寄存器 (ra, t0..t6, a0..a7)；
#      - 异步中断分发：
#          mcause == 0x80000007 (PIC 通道 0 / 定时器组) -> 累加 0x0014 计数并调用 interruptServer0
#          mcause == 0x8000000B (PIC 通道 1 / 外部外设组) -> 累加 0x0018 计数并调用 interruptServer1
#      - 同步异常硬件诊断：
#          将 mcause/mepc/mtval 记录至 BIOS 保留 DMEM (0x0008..0x0010)，关闭蜂鸣器与中断，
#          点亮红色告警 LED，在 8 位 7 段数码管显示 "E00X.<PC低16位>" 并通过串口告警停机。
#   3. 开机硬件自检 POST 与环境初始化 (_bios_boot)：
#      - 采样看门狗超时标志 WDT_CTRL[1] 记录启动原因 (0=冷启动/在线加载, 1=看门狗超时复位)，
#        随后解除看门狗并复位 PIC、双定时器、PWM 与排空残留按键/串口缓冲；
#      - 对 7 段数码管控制器、24 位 LED 控制器、PWM 周期寄存器与 PIC 分组寄存器执行回环自检，
#        自检通过后在数码管呈现 "b105.0100" 并通过 115200 UART 发送 "BIOS:OK\r\n"（或 "BIOS:WD\r\n"）；
#      - 开启 M 态中断使能 (mie = MTIE | MEIE, mstatus.MIE = 1)，调用用户入口 main。
#
# BIOS 保留 DMEM 诊断表 (0x0000_0000 .. 0x0000_001F)：
#   0x0000 : BIOS_MAGIC        (正常启动 0x42494F53 "BIOS"；同步异常 0xFA017E00 | mcause)
#   0x0004 : BOOT_REASON       (0 = 冷启动 / 硬复位 / 串口热加载；1 = 看门狗超时复位)
#   0x0008 : LAST_TRAP_MCAUSE  (最近一次同步异常 mcause)
#   0x000C : LAST_TRAP_MEPC    (最近一次同步异常指令地址 mepc)
#   0x0010 : LAST_TRAP_MTVAL   (最近一次同步异常附加值 mtval)
#   0x0014 : IRQ0_COUNT        (BIOS 累计分发的通道 0 中断次数)
#   0x0018 : IRQ1_COUNT        (BIOS 累计分发的通道 1 中断次数)
#   0x001C : POST_STATUS       (0x00000001 = POST 通过；0x80000000 | mask = POST 失败项)
# ==============================================================================

    .option rvc
    .text 0x00000000
    .globl _start

_start:
    csrrci zero, mstatus, 8          # 关闭全局中断 mstatus.MIE
    csrrw  zero, mie, zero           # 清零各路中断使能 mie
    li     sp, 0x00010000            # 初始化栈顶 INITIAL_SP (64 KiB DMEM 上界)
    li     t0, 0x00000100            # 配置 Direct 模式异常/中断入口 mtvec
    csrrw  zero, mtvec, t0
    j      _bios_boot

    .org   0x00000100
_trap_entry:
    addi   sp, sp, -64
    sw     ra, 60(sp)
    sw     t0, 56(sp)
    sw     t1, 52(sp)
    sw     t2, 48(sp)
    sw     t3, 44(sp)
    sw     t4, 40(sp)
    sw     t5, 36(sp)
    sw     t6, 32(sp)
    sw     a0, 28(sp)
    sw     a1, 24(sp)
    sw     a2, 20(sp)
    sw     a3, 16(sp)
    sw     a4, 12(sp)
    sw     a5, 8(sp)
    sw     a6, 4(sp)
    sw     a7, 0(sp)

    csrrs  t0, mcause, zero
    bge    t0, zero, _trap_sync_exc  # 最高位为 0 表示同步异常

    li     t1, -2147483641           # 0x80000007: Machine Timer Interrupt (PIC Ch0)
    bne    t0, t1, _trap_chk_ext
    lw     t2, 20(zero)
    addi   t2, t2, 1
    sw     t2, 20(zero)
    call   interruptServer0
    j      _trap_restore

_trap_chk_ext:
    li     t1, -2147483637           # 0x8000000B: Machine External Interrupt (PIC Ch1)
    bne    t0, t1, _trap_restore
    lw     t2, 24(zero)
    addi   t2, t2, 1
    sw     t2, 24(zero)
    call   interruptServer1
    j      _trap_restore

_trap_sync_exc:
    csrrs  t1, mepc, zero
    csrrs  t2, mtval, zero
    sh     zero, -972(zero)          # PWM_CTRL   = 0 (静音蜂鸣器)
    sh     zero, -894(zero)          # PIC_ENABLE = 0 (屏蔽外设中断)
    li     t3, 255
    sh     t3, -926(zero)            # LED_HIGH   = 0x00FF (红灯全亮告警)
    li     t3, 65296
    sh     t3, -1020(zero)           # DISP_CTRL  = 0xFF10 (点亮中间分隔小数点)
    andi   t4, t0, 255
    li     t3, 57344                 # 0xE000 | mcause
    or     t4, t4, t3
    sh     t4, -1022(zero)           # DISP_HIGH  = E00X
    sh     t1, -1024(zero)           # DISP_LOW   = mepc[15:0]
    sw     t0, 8(zero)
    sw     t1, 12(zero)
    sw     t2, 16(zero)
    andi   t4, t0, 255
    li     t3, -100565504            # 0xFA017E00
    or     t4, t4, t3
    sw     t4, 0(zero)
    li     a0, 33                    # '!'
    jal    t5, _bios_putc
_trap_exc_spin:
    j      _trap_exc_spin

_trap_restore:
    lw     a7, 0(sp)
    lw     a6, 4(sp)
    lw     a5, 8(sp)
    lw     a4, 12(sp)
    lw     a3, 16(sp)
    lw     a2, 20(sp)
    lw     a1, 24(sp)
    lw     a0, 28(sp)
    lw     t6, 32(sp)
    lw     t5, 36(sp)
    lw     t4, 40(sp)
    lw     t3, 44(sp)
    lw     t2, 48(sp)
    lw     t1, 52(sp)
    lw     t0, 56(sp)
    lw     ra, 60(sp)
    addi   sp, sp, 64
    mret

# 内部无栈串口单字节发送服务（返回地址存放在 t5）
_bios_putc:
    lhu    t4, -958(zero)            # UART_STATUS (0xFFFFFC42)
    andi   t4, t4, 2                 # bit[1] = tx_ready
    beqz   t4, _bios_putc
    sh     a0, -960(zero)            # UART_DATA   (0xFFFFFC40)
    jr     t5

_bios_boot:
    # 1. 读取看门狗超时标志 WDT_CTRL[1]，并立即解除看门狗及复位所有外设状态
    lhu    t0, -942(zero)            # WDT_CTRL (0xFFFFFC52)
    srli   s0, t0, 1
    andi   s0, s0, 1                 # s0 = 1 表示本次由看门狗超时复位启动
    li     t0, 2
    sh     t0, -942(zero)            # 关闭 WDT 并写 1 清除 TIMEOUT_FLAG
    sh     zero, -972(zero)          # PWM_CTRL   = 0
    sh     zero, -894(zero)          # PIC_ENABLE = 0
    li     t0, 28
    sh     t0, -892(zero)            # PIC_GROUP  = 0x001C (TIMER0/1->Ch0, KEY/UART/BTN->Ch1)
    li     t0, 31
    sh     t0, -890(zero)            # PIC_ACK    = 0x001F
    sh     zero, -992(zero)          # TIMER0_CSR = 0
    sh     zero, -990(zero)          # TIMER1_CSR = 0
    lhu    t0, -992(zero)            # 读清残留定时状态
    lhu    t0, -990(zero)
    lhu    t0, -1008(zero)           # 读清残留矩阵键盘键值 KEY_DATA
    lhu    t0, -960(zero)            # 读清残留串口接收字节 UART_DATA

    li     t0, 1112100691            # 0x42494F53 ("BIOS")
    sw     t0, 0(zero)
    sw     s0, 4(zero)
    sw     zero, 8(zero)
    sw     zero, 12(zero)
    sw     zero, 16(zero)
    sw     zero, 20(zero)
    sw     zero, 24(zero)

    # 2. 开机硬件回环自检 POST
    li     t3, 0                     # t3 = 自检错误掩码
    li     t1, 65296                 # 0xFF10
    sh     t1, -1020(zero)           # DISP_CTRL
    li     t1, 45317                 # 0xB105 ("b105")
    sh     t1, -1022(zero)           # DISP_HIGH
    li     t2, 256                   # 0x0100 ("0100")
    sh     t2, -1024(zero)           # DISP_LOW
    lhu    t0, -1022(zero)
    beq    t0, t1, _post_led
    ori    t3, t3, 1
_post_led:
    li     t1, 42330                 # 0xA55A
    sh     t1, -928(zero)            # LED_LOW
    li     t2, 90                    # 0x005A
    sh     t2, -926(zero)            # LED_HIGH
    lhu    t0, -928(zero)
    bne    t0, t1, _post_led_err
    lhu    t0, -926(zero)
    beq    t0, t2, _post_led_clr
_post_led_err:
    ori    t3, t3, 2
_post_led_clr:
    sh     zero, -928(zero)
    sh     zero, -926(zero)
    li     t1, 49999                 # 0xC34F
    sh     t1, -976(zero)            # PWM_MAX
    lhu    t0, -976(zero)
    beq    t0, t1, _post_pic
    ori    t3, t3, 4
_post_pic:
    li     t1, 28                    # 0x001C
    lhu    t0, -892(zero)            # PIC_GROUP
    beq    t0, t1, _post_check
    ori    t3, t3, 8
_post_check:
    beqz   t3, _post_pass
    li     t0, -2147483648
    or     t0, t0, t3
    sw     t0, 28(zero)
    li     t0, 255
    sh     t0, -926(zero)
    li     t0, 60333                 # 0xEBAD
    sh     t0, -1022(zero)
    sh     t3, -1024(zero)
_post_fail_spin:
    j      _post_fail_spin

_post_pass:
    li     t0, 1
    sw     t0, 28(zero)

    # 3. 串口输出开机标识 "BIOS:OK\r\n" 或 "BIOS:WD\r\n"
    li     a0, 66                    # 'B'
    jal    t5, _bios_putc
    li     a0, 73                    # 'I'
    jal    t5, _bios_putc
    li     a0, 79                    # 'O'
    jal    t5, _bios_putc
    li     a0, 83                    # 'S'
    jal    t5, _bios_putc
    li     a0, 58                    # ':'
    jal    t5, _bios_putc
    beqz   s0, _bios_msg_ok
    li     a0, 87                    # 'W'
    jal    t5, _bios_putc
    li     a0, 68                    # 'D'
    jal    t5, _bios_putc
    j      _bios_msg_crlf
_bios_msg_ok:
    li     a0, 79                    # 'O'
    jal    t5, _bios_putc
    li     a0, 75                    # 'K'
    jal    t5, _bios_putc
_bios_msg_crlf:
    li     a0, 13
    jal    t5, _bios_putc
    li     a0, 10
    jal    t5, _bios_putc

    # 4. 开启 M 态定时器中断与外部中断使能 (MTIE | MEIE = 0x880) 及全局 mstatus.MIE
    li     t0, 0x00000880
    csrrw  zero, mie, t0
    csrrsi zero, mstatus, 8
    li     s0, 0
    call   main

_halt:
    csrrci zero, mstatus, 8
    sh     zero, -972(zero)
_halt_spin:
    j      _halt_spin
