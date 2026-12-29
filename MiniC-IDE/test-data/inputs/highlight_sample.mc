/*
 * MiniC IDE 高亮与构建演示
 * 包含：关键字、多行注释、十六进制、逻辑右移和命名端口访问
 */
int total;
short samples[4];

void main(void)
{
    int value;
    total = 0x00FF;
    samples[0] = 4;
    value = total >> 2;
    if (value != 0) {
        total = value >>> 1;
        $LED_LOW = total;
    }
    while (value > 0) {
        --value;
    }
    // 端口名仅在 $ 访问时突出显示，普通注释保持灰色。
    value = $SW_LOW;
    $LED_LOW = samples[0] + value;
}
