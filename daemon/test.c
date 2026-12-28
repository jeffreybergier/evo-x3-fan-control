#define main daemon_entry
#include "main.c"
#undef main
#include <assert.h>

static const unsigned char stock[11] = {3,40,50,90,15,1,40,50,90,15,1};

static void test_curve(void)
{
    struct policy p = {0};
    for (int i = 0; i < 60; i++) step(&p, 46, 0, 0);
    assert(p.target == 1200 && p.fan[0].pwm == 15);
    step(&p, 70, 1300, 1300);
    assert(p.target == 1240);
    step(&p, 91, 2200, 2100);
    assert(p.target == 4300);
    int hot = p.fan[0].pwm;
    for (int i = 0; i < 45; i++) {
        step(&p, 66, 3700, 3800);
        assert(p.target == 4300);
    }
    assert(p.fan[0].pwm > hot && p.fan[0].pwm <= 80);
    step(&p, 66, 3800, 3800);
    assert(p.target == 4290);
    for (int i = 0; i < 400; i++) step(&p, 45, 0, 0);
    assert(p.target == 1200 && p.fan[0].pwm == 15);
    for (int i = 0; i < 100; i++) {
        step(&p, i % 10 == 0 ? 91 : 74, 4100, 4100);
        assert(p.target == 4300);
    }
}

static void test_feedback(void)
{
    struct policy p = {0};
    for (int i = 0; i < 30; i++) step(&p, 80, 3000, 3000);
    assert(p.target == 3000 && p.fan[0].pwm == p.fan[1].pwm);
    int nominal = p.fan[0].pwm;
    for (int i = 0; i < 10; i++) step(&p, 80, 2951, 3049);
    assert(p.fan[0].pwm == nominal && p.fan[1].pwm == nominal);
    for (int i = 0; i < 12; i++) step(&p, 80, 2600, 3400);
    assert(p.fan[0].pwm > nominal && p.fan[1].pwm < nominal);
    for (int i = 0; i < 100; i++) step(&p, 90, 4300, 4300);
    assert(p.fan[0].pwm == p.fan[1].pwm);
    for (int i = 0; i < 500; i++) {
        step(&p, (i*37)%85+20, 500, 5000);
        for (int j = 0; j < 2; j++) assert(p.fan[j].pwm >= 15 && p.fan[j].pwm <= 80);
    }
}

static void test_cold_restart(void)
{
    struct policy p = {0};
    step(&p, 91, 3900, 3900);
    step(&p, 42, 3800, 3800);
    assert(p.target == 4300);
    step(&p, 41, 0, 0);
    assert(p.target == IDLE_RPM && p.fan[0].pwm == 15 && p.fan[1].pwm == 15);
    step(&p, 58, 958, 1000);
    assert(p.target == 1240 && p.fan[0].pwm == 15);
    step(&p, 90, 0, 0);
    assert(p.target == HOT_RPM);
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
    assert(!update(&c, fd, 80, 81));
    assert(!update(&c, fd, 14, 20));
    assert(update(&c, fd, 20, 20));
    expected[9] = 20;
    assert(pread(fd, data, 11, BASE) == 11 && !memcmp(data, expected, 11));
    assert(update(&c, fd, 80, 63));
    assert(pread(fd, data, 11, BASE) == 11 && data[4] == 80 && data[9] == 63);
    assert(restore(&c, fd));
    expected[9] = 15;
    assert(pread(fd, data, 11, BASE) == 11 && !memcmp(data, expected, 11));
    assert(update(&c, fd, 35, 36));
    unsigned char other = 31;
    assert(pwrite(fd, &other, 1, BASE+4) == 1);
    assert(!update(&c, fd, 36, 37));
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
    test_feedback();
    test_cold_restart();
    test_ec();
    return 0;
}
