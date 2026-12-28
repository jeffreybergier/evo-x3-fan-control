#define main daemon_entry
#include "main.c"
#undef main
#include <assert.h>

static const unsigned char stock[11] = {3,40,50,90,15,1,40,50,90,15,1};

static void test_curve(void)
{
    struct policy p = {0};
    for (int i = 0; i < 60; i++) assert(step(&p, 46) == 15);
    assert(step(&p, 65) <= 16);
    assert(step(&p, 88) == 45);
    for (int i = 0; i < 45; i++) assert(step(&p, 45) == 45);
    for (int i = 0; i < 5; i++) step(&p, 45);
    assert(p.pwm == 44);
    for (int i = 0; i < 200; i++) step(&p, 45);
    assert(p.pwm == 15);
    for (int i = 0; i < 100; i++) {
        int t = (i % 10 == 0) ? 91 : 74;
        assert(step(&p, t) == 45);
    }
}

static void test_ec(void)
{
    FILE *file = tmpfile();
    assert(file);
    int fd = fileno(file);
    struct controller c = {0};
    unsigned char data[11], expected[11];
    memcpy(expected, stock, 11);
    expected[4] = 25;
    assert(pwrite(fd, expected, 11, BASE) == 11);
    assert(begin(&c, fd));
    assert(update(&c, fd, 20));
    expected[9] = 20;
    assert(pread(fd, data, 11, BASE) == 11 && !memcmp(data, expected, 11));
    assert(update(&c, fd, 45));
    assert(restore(&c, fd));
    expected[9] = 15;
    assert(pread(fd, data, 11, BASE) == 11 && !memcmp(data, expected, 11));
    assert(update(&c, fd, 35));
    unsigned char other = 31;
    assert(pwrite(fd, &other, 1, BASE+4) == 1);
    assert(!update(&c, fd, 36));
    assert(!restore(&c, fd));
    assert(pread(fd, data, 11, BASE) == 11 && data[4] == other && data[9] == 15);
    expected[0] = 2;
    assert(pwrite(fd, expected, 11, BASE) == 11 && !begin(&c, fd));
    expected[0] = 3;
    expected[10] = 0;
    assert(pwrite(fd, expected, 11, BASE) == 11 && !begin(&c, fd));
    fclose(file);
}

int main(void)
{
    test_curve();
    test_ec();
    return 0;
}
