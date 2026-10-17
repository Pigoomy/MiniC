/* 静态语义演示：窄类型、数组传参、普通递归与运行时 $ 地址。 */
int result;
short samples[4];

short sum(short values[1], int length)
{
    int index;
    int total;
    index = 0;
    total = 0;
    while (index < length) {
        total = total + values[index];
        ++index;
    }
    return total;
}

int factorial(int value)
{
    if (value <= 1) return 1;
    return value * factorial(value - 1);
}

void main(void)
{
    int address;
    samples[0] = 32767;
    samples[1] = 32768;
    samples[2] = -1;
    samples[3] = 2;
    result = sum(samples, 4) + factorial(5);
    address = 0x1000;
    $address = result;
}
