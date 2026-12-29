/*
 * MiniC IDE 基础构建测试程序
 */
int counter;

void main(void)
{
    int i;
    counter = 0;
    i = 10;
    while (i > 0) {
        ++counter;
        --i;
    }
    $LED_LOW = counter;
}
