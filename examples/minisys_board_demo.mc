/*
 * Minisys-RV 板级综合验证 MiniC 示例程序
 *
 * 使用方法：
 *   ./bin/minic --ports=docs/ports_minisys_rv.txt --opt \
 *       --emit-bin --imem-bin=build/c_board_imem.bin --dmem-bin=build/c_board_dmem.bin \
 *       examples/minisys_board_demo.mc
 *
 * 覆盖特性：
 *   - 全局标量、一维数组与数组传参；
 *   - 硬件 RV32M 整数除法/取余（十进制 BCD 编码）；
 *   - 窄类型 char / short 边界提升与截断；
 *   - 全部核心 MMIO 外设访问（24位拨码开关、24位LED、8位7段数码管、4x4矩阵键盘、
 *     16位定时器0、PWM 蜂鸣器与 115200 运行时 UART 发送）。
 */
int seconds;
int keypad_history;
short banner[16];

void uart_putc(char ch)
{
    while (($UART_STATUS & 2) == 0) {
    }
    $UART_DATA = ch;
}

void send_banner(short chars[16], int len)
{
    int i;
    i = 0;
    while (i < len) {
        uart_putc(chars[i]);
        ++i;
    }
}

int to_bcd16(int value)
{
    int d0;
    int d1;
    int d2;
    int d3;
    d0 = value % 10;
    value = value / 10;
    d1 = value % 10;
    value = value / 10;
    d2 = value % 10;
    d3 = (value / 10) % 10;
    return d0 | (d1 << 4) | (d2 << 8) | (d3 << 12);
}

void interruptServer0(void)
{
    int dummy;
    dummy = $TIMER0_CSR;
    ++seconds;
    if (seconds >= 10000) {
        seconds = 0;
    }
}

void main(void)
{
    int btns;
    int key;
    int hex_ch;

    seconds = 0;
    keypad_history = 0;

    $DISP_CTRL = 0xFF10;
    $DISP_LOW  = 0;
    $DISP_HIGH = 0;

    $PWM_MAX  = 49999;
    $PWM_CMP  = 24999;
    $PWM_CTRL = 0;

    $TIMER0_CSR = 10;
    $TIMER0_VAL = 1000;

    /* "MiniC-RV32 OK!\r\n" */
    banner[0]  = 77;  banner[1]  = 105; banner[2]  = 110; banner[3]  = 105;
    banner[4]  = 67;  banner[5]  = 45;  banner[6]  = 82;  banner[7]  = 86;
    banner[8]  = 51;  banner[9]  = 50;  banner[10] = 32;  banner[11] = 79;
    banner[12] = 75;  banner[13] = 33;  banner[14] = 13;  banner[15] = 10;
    send_banner(banner, 16);

    while (1) {
        $LED_LOW  = $SW_LOW;
        $LED_HIGH = $SW_HIGH;

        btns = $BTN_DATA;
        $PWM_CTRL = btns & 1;
        if (btns & 2) {
            keypad_history = 0;
        }
        if (btns & 8) {
            seconds = 0;
        }

        if ($TIMER0_CSR & 1) {
            ++seconds;
            if (seconds >= 10000) {
                seconds = 0;
            }
        }

        if ($KEY_STATUS & 1) {
            key = $KEY_DATA & 15;
            keypad_history = ((keypad_history << 4) | key) & 0xFFFF;
            if (key < 10) {
                hex_ch = 48 + key;
            } else {
                hex_ch = 55 + key;
            }
            uart_putc(hex_ch);
            uart_putc(13);
            uart_putc(10);
        }

        $DISP_LOW  = keypad_history;
        $DISP_HIGH = to_bcd16(seconds);
    }
}
