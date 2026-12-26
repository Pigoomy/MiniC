/*
 * Minisys-RV 多模式综合演示应用程序 (M4 软硬件联调与原型验收旗舰固件)
 *
 * 编译命令：
 *   ./bin/minic --ports=docs/ports_minisys_rv.txt --opt \
 *       --emit-coe --prgmip32=build/showcase_prgm.coe --dmem32=build/showcase_dmem.coe \
 *       examples/minisys_showcase_app.mc
 *   ./bin/minic --ports=docs/ports_minisys_rv.txt --opt \
 *       --emit-bin --imem-bin=build/showcase_imem.bin --dmem-bin=build/showcase_dmem.bin \
 *       examples/minisys_showcase_app.mc
 *
 * 拨码开关模式选择（最低两位 SW1:SW0）：
 *   - SW1:SW0 = 00 (模式 0)：四则运算矩阵键盘计算器
 *       0..9 输入十进制数，A(+) B(-) C(*) D(/) 选择运算，#(=) 计算并串口打印算式，*(清零)。
 *   - SW1:SW0 = 01 (模式 1)：中断驱动数字时钟与倒计时音乐闹钟 + 双向跑马灯
 *       左 4 位显示 MM.SS 实时时钟（小数点 0.5s 闪烁），右 4 位显示倒计时秒数；
 *       0..9 设定倒计时秒数，# 启动/暂停倒计时，* 清零并停闹钟，A 时钟分钟+1，B 时钟归零。
 *   - SW1:SW0 = 10 (模式 2)：带 16 音录制与自动回放的 PWM 电子琴（默认内置《小星星》前奏）
 *       1..8 弹奏 C4..C5 八度音阶（数码管显示音符与 Hz 频率，RLD7 同步闪烁，200ms 自动消音）；
 *       A 开始/结束录音（最多 16 音），# 自动回放当前曲目，* 停止回放并静音。
 *   - SW1:SW0 = 11 (模式 3)：斐波那契数列与硬件脉冲计数/全开关巡检
 *       SW6..SW2 选择 N (0..23)，左 4 位显示 [S2硬件脉冲计数 | N]，右 4 位显示 Fib(N) 后四位；
 *       24 位红黄绿 LED 1:1 实时镜像 24 位拨码开关。
 *
 * 看门狗硬件复位演示：
 *   - 拨上最高位开关 SW23 开启硬件看门狗保护（主循环自动喂狗）；
 *   - 按住板载按键 S4 模拟程序死锁停止喂狗，约 0.67s 后触发看门狗 4 周期局部复位，
 *     BIOS 自动接管恢复并在串口输出 "BIOS:WD\r\n"！
 *
 * 串口双向交互（COM6, 115200 8N1）：
 *   - PC 串口可直接发送 '0'..'9', 'A'..'D', '*', '#' 等同矩阵键盘按键，发送 '?' 查询系统实时状态。
 */

/* ---------- 全局实时状态（由 BIOS 启动时确定性清零，由双通道中断协同更新） ---------- */
int tick_10ms;
int subsec_100ms;
int anim_step;
int clock_min;
int clock_sec;

int cd_sec;
int cd_running;
int alarm_beeps;
int alarm_uart_req;

int s2_pulse_cnt;
int btn_irq_cnt;

int key_event;
int key_valid;
int status_req;

/* 电子琴与录音回放状态 */
int note_max[9];
int note_hz[9];
int rec_notes[16];
int rec_len;
int rec_active;
int play_active;
int play_idx;
int play_div;
int tone_ticks;
int cur_note;

/* 四则计算器状态 */
int calc_lhs;
int calc_cur;
int calc_op;       /* 0:无, 1:+, 2:-, 3:*, 4:/ */
int calc_err;
int calc_entering;

/* 看门狗开关镜像 */
int wdt_armed;

/* ---------- 基础串口输出与十进制/BCD 转换辅助 ---------- */
void uart_putc(char ch)
{
    while (($UART_STATUS & 2) == 0) {
    }
    $UART_DATA = ch;
}

void uart_crlf(void)
{
    uart_putc(13);
    uart_putc(10);
}

void uart_hex4(int nib)
{
    int v;
    v = nib & 15;
    if (v < 10) {
        uart_putc(48 + v);
    } else {
        uart_putc(55 + v);
    }
}

void uart_print_int(int val)
{
    int digits[10];
    int n;
    int u;
    if (val < 0) {
        uart_putc(45); /* '-' */
        u = 0 - val;
    } else {
        u = val;
    }
    if (u == 0) {
        uart_putc(48);
        return;
    }
    n = 0;
    while (u > 0 && n < 10) {
        digits[n] = u % 10;
        u = u / 10;
        ++n;
    }
    while (n > 0) {
        --n;
        uart_putc(48 + digits[n]);
    }
}

int to_bcd4(int val)
{
    int v;
    int d0;
    int d1;
    int d2;
    int d3;
    v = val;
    if (v < 0) {
        v = 0 - v;
    }
    v = v % 10000;
    d0 = v % 10;
    v = v / 10;
    d1 = v % 10;
    v = v / 10;
    d2 = v % 10;
    d3 = (v / 10) % 10;
    return d0 | (d1 << 4) | (d2 << 8) | (d3 << 12);
}

int to_bcd2(int val)
{
    int v;
    v = val % 100;
    return (v % 10) | ((v / 10) << 4);
}

/* ---------- PWM 发音控制（50 MHz 主频，PRESCALE=7 即 6.25 MHz 步进） ---------- */
void play_note_hw(int note)
{
    int period;
    if (note < 1 || note > 8) {
        $PWM_CTRL = 0;
        return;
    }
    period = note_max[note];
    $PWM_MAX = period;
    $PWM_CMP = period >> 1;
    /* PRESCALE=7 (0x0700) | LED_MIRROR (0x02) | EN (0x01) = 0x0703 (1795) */
    $PWM_CTRL = 1795;
    cur_note = note;
    tone_ticks = 2; /* 持续 200 ms 自动消音，清爽不吵闹 */
}

void mute_pwm(void)
{
    $PWM_CTRL = 0;
    tone_ticks = 0;
}

/* ---------- PIC 通道 0 中断服务程序：TIMER0 (10ms 系统节拍) + TIMER1 (S2 外部脉冲计数) ---------- */
void interruptServer0(void)
{
    int t0_st;
    int t1_st;
    int n;
    int per;

    t0_st = $TIMER0_CSR;
    if ((t0_st & 3) != 0) {
        ++tick_10ms;
        if (tick_10ms >= 10) {
            tick_10ms = 0;
            ++subsec_100ms;
            ++anim_step;

            /* 电子琴单音自动消音定时 */
            if (tone_ticks > 0) {
                --tone_ticks;
                if (tone_ticks == 0 && alarm_beeps == 0) {
                    $PWM_CTRL = 0;
                }
            }

            /* 电子琴自动回放状态机（每 300ms 推进一拍，ISR 内直接操作寄存器满足 SS-FUNC-04） */
            if (play_active != 0) {
                ++play_div;
                if (play_div >= 3) {
                    play_div = 0;
                    if (play_idx < rec_len) {
                        n = rec_notes[play_idx];
                        ++play_idx;
                        if (n >= 1 && n <= 8) {
                            per = note_max[n];
                            $PWM_MAX  = per;
                            $PWM_CMP  = per >> 1;
                            $PWM_CTRL = 1795;
                            cur_note  = n;
                            tone_ticks = 2;
                        } else {
                            $PWM_CTRL = 0;
                            tone_ticks = 0;
                        }
                    } else {
                        play_active = 0;
                        play_idx = 0;
                        $PWM_CTRL = 0;
                        tone_ticks = 0;
                    }
                }
            }

            /* 倒计时闹钟三声短促提示音（880 Hz A5，响完自动停止） */
            if (alarm_beeps > 0) {
                --alarm_beeps;
                if ((alarm_beeps & 1) == 1) {
                    $PWM_MAX = 7101;
                    $PWM_CMP = 3550;
                    $PWM_CTRL = 1795;
                } else {
                    $PWM_CTRL = 0;
                }
            }

            /* 1.00 秒时钟进位与倒计时递减 */
            if (subsec_100ms >= 10) {
                subsec_100ms = 0;
                ++clock_sec;
                if (clock_sec >= 60) {
                    clock_sec = 0;
                    ++clock_min;
                    if (clock_min >= 60) {
                        clock_min = 0;
                    }
                }
                if (cd_running != 0) {
                    if (cd_sec > 0) {
                        --cd_sec;
                        if (cd_sec == 0) {
                            cd_running = 0;
                            alarm_beeps = 6;
                            alarm_uart_req = 1;
                        }
                    } else {
                        cd_running = 0;
                    }
                }
            }
        }
    }

    t1_st = $TIMER1_CSR;
    if ((t1_st & 3) != 0) {
        ++s2_pulse_cnt;
        if (s2_pulse_cnt >= 100) {
            s2_pulse_cnt = 0;
        }
    }
}

/* ---------- PIC 通道 1 中断服务程序：4x4 矩阵键盘 + UART 接收指令 + 十字按键边沿 ---------- */
void interruptServer1(void)
{
    int k;
    int ch;

    if (($KEY_STATUS & 1) != 0) {
        k = $KEY_DATA & 15;
        key_event = k;
        key_valid = 1;
    }

    if (($UART_STATUS & 1) != 0) {
        ch = $UART_DATA & 255;
        if (ch >= 48 && ch <= 57) {
            key_event = ch - 48;
            key_valid = 1;
        } else if (ch >= 65 && ch <= 68) {
            key_event = 10 + (ch - 65);
            key_valid = 1;
        } else if (ch >= 97 && ch <= 100) {
            key_event = 10 + (ch - 97);
            key_valid = 1;
        } else if (ch == 42) { /* '*' */
            key_event = 14;
            key_valid = 1;
        } else if (ch == 35 || ch == 61 || ch == 13) { /* '#' / '=' / CR */
            key_event = 15;
            key_valid = 1;
        } else if (ch == 63) { /* '?' */
            status_req = 1;
        }
    }

    if (($PIC_PENDING & 16) != 0) {
        $PIC_ACK = 16;
        ++btn_irq_cnt;
    }
}

/* ---------- 模式 0：四则运算矩阵键盘计算器 ---------- */
void calc_reset(void)
{
    calc_lhs = 0;
    calc_cur = 0;
    calc_op = 0;
    calc_err = 0;
    calc_entering = 0;
}

void calc_print_eq(int a, int op, int b, int res, int err)
{
    int op_ch;
    /* "CALC:" */
    uart_putc(67); uart_putc(65); uart_putc(76); uart_putc(67); uart_putc(58);
    uart_print_int(a);
    op_ch = 43;
    if (op == 2) { op_ch = 45; }
    else if (op == 3) { op_ch = 42; }
    else if (op == 4) { op_ch = 47; }
    uart_putc(op_ch);
    uart_print_int(b);
    uart_putc(61);
    if (err != 0) {
        uart_putc(69); uart_putc(82); uart_putc(82); /* "ERR" */
    } else {
        uart_print_int(res);
    }
    uart_crlf();
}

void handle_calc_key(int k)
{
    int res;
    if (k == 14) { /* '*' 清零 */
        calc_reset();
        return;
    }
    if (calc_err != 0) {
        calc_reset();
    }
    if (k <= 9) {
        if (calc_entering == 0) {
            calc_cur = k;
            calc_entering = 1;
        } else {
            calc_cur = (calc_cur * 10 + k) % 10000;
        }
    } else if (k >= 10 && k <= 13) { /* A:+ B:- C:* D:/ */
        if (calc_op != 0 && calc_entering != 0) {
            if (calc_op == 1) { calc_lhs = calc_lhs + calc_cur; }
            else if (calc_op == 2) { calc_lhs = calc_lhs - calc_cur; }
            else if (calc_op == 3) { calc_lhs = calc_lhs * calc_cur; }
            else if (calc_op == 4) {
                if (calc_cur == 0) { calc_err = 1; return; }
                calc_lhs = calc_lhs / calc_cur;
            }
            calc_cur = calc_lhs;
        } else {
            calc_lhs = calc_cur;
        }
        calc_op = k - 9;
        calc_entering = 0;
    } else if (k == 15) { /* '#' = */
        if (calc_op != 0) {
            res = 0;
            if (calc_op == 1) { res = calc_lhs + calc_cur; }
            else if (calc_op == 2) { res = calc_lhs - calc_cur; }
            else if (calc_op == 3) { res = calc_lhs * calc_cur; }
            else if (calc_op == 4) {
                if (calc_cur == 0) {
                    calc_err = 1;
                } else {
                    res = calc_lhs / calc_cur;
                }
            }
            calc_print_eq(calc_lhs, calc_op, calc_cur, res, calc_err);
            if (calc_err == 0) {
                calc_cur = res;
                calc_lhs = res;
            }
            calc_op = 0;
            calc_entering = 0;
        }
    }
}

/* ---------- 模式 1：实时数字时钟与倒计时闹钟按键处理 ---------- */
void handle_clock_key(int k)
{
    if (k <= 9) {
        if (cd_running == 0) {
            cd_sec = (cd_sec * 10 + k) % 10000;
        }
    } else if (k == 15) { /* '#' 启动 / 暂停倒计时 */
        if (cd_sec > 0) {
            cd_running = 1 - cd_running;
        }
    } else if (k == 14) { /* '*' 清零倒计时并停止闹钟 */
        cd_running = 0;
        cd_sec = 0;
        alarm_beeps = 0;
        mute_pwm();
    } else if (k == 10) { /* 'A' 时钟分钟 +1 */
        ++clock_min;
        if (clock_min >= 60) {
            clock_min = 0;
        }
    } else if (k == 11) { /* 'B' 时钟秒归零 */
        clock_min = 0;
        clock_sec = 0;
    }
}

/* ---------- 模式 2：PWM 电子琴与录音/回放按键处理 ---------- */
void handle_organ_key(int k)
{
    if (k >= 1 && k <= 8) {
        play_active = 0;
        play_note_hw(k);
        if (rec_active != 0 && rec_len < 16) {
            rec_notes[rec_len] = k;
            ++rec_len;
        }
    } else if (k == 0) { /* '0' 录制休止符 */
        mute_pwm();
        if (rec_active != 0 && rec_len < 16) {
            rec_notes[rec_len] = 0;
            ++rec_len;
        }
    } else if (k == 10) { /* 'A' 切换录音开始 / 结束 */
        play_active = 0;
        if (rec_active == 0) {
            rec_active = 1;
            rec_len = 0;
        } else {
            rec_active = 0;
        }
    } else if (k == 15) { /* '#' 自动回放 */
        rec_active = 0;
        if (rec_len > 0) {
            play_idx = 0;
            play_div = 2;
            play_active = 1;
        }
    } else if (k == 14) { /* '*' 停止并静音 */
        rec_active = 0;
        play_active = 0;
        mute_pwm();
    }
}

/* ---------- 模式 3：斐波那契数列计算 ---------- */
int compute_fib(int n)
{
    int a;
    int b;
    int t;
    int i;
    if (n <= 0) { return 0; }
    if (n == 1) { return 1; }
    a = 0;
    b = 1;
    i = 2;
    while (i <= n) {
        t = a + b;
        a = b;
        b = t;
        ++i;
    }
    return b;
}

/* ---------- 串口打印系统状态摘要 ---------- */
void send_status_line(int mode)
{
    /* "ST M=" */
    uart_putc(83); uart_putc(84); uart_putc(32); uart_putc(77); uart_putc(61);
    uart_hex4(mode);
    /* " T=" */
    uart_putc(32); uart_putc(84); uart_putc(61);
    uart_print_int(clock_min);
    uart_putc(58);
    uart_print_int(clock_sec);
    /* " P=" */
    uart_putc(32); uart_putc(80); uart_putc(61);
    uart_print_int(s2_pulse_cnt);
    uart_crlf();
}

/* ---------- 初始化音阶表与《小星星》默认旋律 ---------- */
void init_music_tables(void)
{
    note_max[0] = 0;
    note_max[1] = 23854; /* C4 262 Hz */
    note_max[2] = 21258; /* D4 294 Hz */
    note_max[3] = 18938; /* E4 330 Hz */
    note_max[4] = 17907; /* F4 349 Hz */
    note_max[5] = 15943; /* G4 392 Hz */
    note_max[6] = 14204; /* A4 440 Hz */
    note_max[7] = 12651; /* B4 494 Hz */
    note_max[8] = 11949; /* C5 523 Hz */

    note_hz[0] = 0;
    note_hz[1] = 262;
    note_hz[2] = 294;
    note_hz[3] = 330;
    note_hz[4] = 349;
    note_hz[5] = 392;
    note_hz[6] = 440;
    note_hz[7] = 494;
    note_hz[8] = 523;

    /* 默认预置《小星星》第一句：1 1 5 5 6 6 5 */
    rec_notes[0] = 1;
    rec_notes[1] = 1;
    rec_notes[2] = 5;
    rec_notes[3] = 5;
    rec_notes[4] = 6;
    rec_notes[5] = 6;
    rec_notes[6] = 5;
    rec_len = 7;
    cur_note = 1;
}

void main(void)
{
    int last_mode;
    int prev_s1;
    int sw_lo;
    int sw_hi;
    int btns;
    int mode;
    int s1_now;
    int k;
    int pos;
    int fib_n;
    int fib_v;
    int disp_hi;
    int disp_lo;
    int disp_ctrl;

    init_music_tables();
    calc_reset();

    $DISP_CTRL = 0xFF10;
    $DISP_HIGH = 0;
    $DISP_LOW  = 0;
    $PWM_CTRL  = 0;

    /* 配置双 16 位定时/计数器与 5 源 PIC 中断控制器 */
    $PIC_ENABLE = 0;
    $PIC_GROUP  = 28; /* TIMER0/1 -> Ch0 (ISR0); KEYPAD/UART_RX/BUTTON -> Ch1 (ISR1) */
    $PIC_ACK    = 31;

    $TIMER0_CSR = 10; /* 1ms 预分频 + 循环定时 */
    $TIMER0_VAL = 10; /* 10ms 中断周期 (100 Hz) */

    $TIMER1_CSR = 3;  /* S2 外部脉冲计数 + 循环重装 */
    $TIMER1_VAL = 1;  /* 每按一次 S2 触发一次计数中断 */

    $PIC_ENABLE = 31; /* 使能全部 5 路外设中断源 */

    /* 发送应用就绪标识 "APP:OK\r\n" */
    uart_putc(65); uart_putc(80); uart_putc(80); uart_putc(58);
    uart_putc(79); uart_putc(75); uart_crlf();

    last_mode = -1;
    prev_s1 = 0;

    while (1) {
        sw_lo = $SW_LOW;
        sw_hi = $SW_HIGH;
        btns  = $BTN_DATA;
        mode  = sw_lo & 3;

        /* 1. 看门狗动态使能与死锁复位实验：SW23 (sw_hi bit 7) 开启 WDT，按住 S4 (btns bit 3) 停止喂狗 */
        if ((sw_hi & 128) != 0) {
            if (wdt_armed == 0) {
                $WDT_CTRL = 2305; /* 0x0901: SHIFT=9 (~0.67s 超时), EN=1 */
                wdt_armed = 1;
            }
            if ((btns & 8) == 0) {
                $WDT_FEED = 1;
            }
        } else if (wdt_armed != 0) {
            $WDT_CTRL = 2; /* 关闭看门狗 */
            wdt_armed = 0;
        }

        /* 2. 模式切换通知与安全消音 */
        if (mode != last_mode) {
            last_mode = mode;
            play_active = 0;
            rec_active = 0;
            if (alarm_beeps == 0) {
                mute_pwm();
            }
            /* "M=X\r\n" */
            uart_putc(77); uart_putc(61); uart_hex4(mode); uart_crlf();
        }

        /* 3. S1 按键上升沿快捷动作 */
        s1_now = btns & 1;
        if (s1_now != 0 && prev_s1 == 0) {
            if (mode == 0) {
                calc_reset();
            } else if (mode == 1) {
                if (cd_sec > 0) { cd_running = 1 - cd_running; }
            } else if (mode == 2) {
                if (rec_len > 0) { play_idx = 0; play_div = 2; play_active = 1; }
            } else {
                status_req = 1;
            }
        }
        prev_s1 = s1_now;

        /* 4. 消费中断捕获的按键 / 串口指令事件 */
        if (key_valid != 0) {
            k = key_event;
            key_valid = 0;
            /* "K=X\r\n" */
            uart_putc(75); uart_putc(61); uart_hex4(k); uart_crlf();
            if (mode == 0) {
                handle_calc_key(k);
            } else if (mode == 1) {
                handle_clock_key(k);
            } else if (mode == 2) {
                handle_organ_key(k);
            }
        }

        if (alarm_uart_req != 0) {
            alarm_uart_req = 0;
            /* "ALARM!\r\n" */
            uart_putc(65); uart_putc(76); uart_putc(65);
            uart_putc(82); uart_putc(77); uart_putc(33); uart_crlf();
        }

        if (status_req != 0) {
            status_req = 0;
            send_status_line(mode);
        }

        /* 5. 按当前模式刷新 8 位 7 段数码管与 24 位红黄绿 LED */
        disp_ctrl = 0xFF10;
        if (mode == 0) {
            /* 模式 0：四则计算器 */
            if (calc_err != 0) {
                disp_hi = 0x0E12;
                disp_lo = 0xEEEE;
            } else {
                disp_hi = ((calc_op & 15) << 12) | (to_bcd4(calc_lhs) & 0x0FFF);
                if (calc_cur < 0) {
                    disp_ctrl = 0xFF90; /* 点亮最高位小数点提示负数结果 */
                }
                disp_lo = to_bcd4(calc_cur);
            }
            $LED_LOW  = ((calc_cur & 255) << 8) | ((sw_lo >> 2) & 255);
            $LED_HIGH = 1 | (wdt_armed << 6);
        } else if (mode == 1) {
            /* 模式 1：实时时钟 MM.SS + 倒计时秒表 + 双色往返跑马灯 */
            disp_hi = (to_bcd2(clock_min) << 8) | to_bcd2(clock_sec);
            disp_lo = to_bcd4(cd_sec);
            if (subsec_100ms < 5) {
                disp_ctrl = 0xFF10;
            } else {
                disp_ctrl = 0xFF00;
            }
            pos = anim_step & 31;
            if (pos >= 16) {
                pos = 31 - pos;
            }
            $LED_LOW  = 1 << pos;
            $LED_HIGH = 2 | (cd_running << 4) | (wdt_armed << 6);
        } else if (mode == 2) {
            /* 模式 2：PWM 录制回放电子琴 */
            if (rec_active != 0) {
                disp_hi = 0xA000 | to_bcd2(rec_len);
            } else if (play_active != 0) {
                disp_hi = 0xB000 | to_bcd2(play_idx);
            } else {
                disp_hi = 0xC000 | (cur_note & 15);
            }
            disp_lo = to_bcd4(note_hz[cur_note]);
            if (cur_note >= 1 && cur_note <= 8) {
                $LED_LOW = (1 << (cur_note - 1)) | (rec_len << 8);
            } else {
                $LED_LOW = rec_len << 8;
            }
            $LED_HIGH = 4 | (rec_active << 4) | (play_active << 5) | (wdt_armed << 6);
        } else {
            /* 模式 3：斐波那契数列 + S2 硬件脉冲计数 + 24 位拨码全镜像巡检 */
            fib_n = (sw_lo >> 2) & 31;
            if (fib_n > 23) {
                fib_n = 23;
            }
            fib_v = compute_fib(fib_n);
            disp_hi = (to_bcd2(s2_pulse_cnt) << 8) | to_bcd2(fib_n);
            disp_lo = to_bcd4(fib_v);
            $LED_LOW  = sw_lo;
            $LED_HIGH = sw_hi;
        }

        $DISP_CTRL = disp_ctrl;
        $DISP_HIGH = disp_hi;
        $DISP_LOW  = disp_lo;
    }
}
