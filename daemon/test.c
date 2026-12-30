#define main daemon_entry
#include "main.c"
#undef main
#include <assert.h>
#include <sys/wait.h>

static const unsigned char stock[11] = {3,40,50,90,15,1,40,50,90,15,1};

static void test_curve(void)
{
    struct policy p = {0};
    step(&p, 46, 0, 0);
    assert(p.target == 1100 && p.fan[0].pwm == 15);
    step(&p, 70, 1300, 1300);
    assert(p.target == 1130);
    step(&p, 88, 2200, 2100);
    assert(p.target == 4100 && p.fan[0].pwm == 89 && p.fan[1].pwm == 90);
    step(&p, 90, 0, 0);
    assert(p.target == 4300 && p.fan[0].pwm == 100 && p.fan[1].pwm == 100);
    for (int i = 0; i < 30; i++) {
        step(&p, 66, 4250, 4240);
        assert(p.target == 4300 && p.fan[0].pwm == 100);
    }
    step(&p, 66, 4200, 4200);
    assert(p.target == 4285);
    /* Simulate a full cooldown without a firmware stop. */
    for (int i = 2; i <= 213; i++) {
        step(&p, 45, 1900, 1900);
        assert(p.target == 4300 - 15*i);
    }
    step(&p, 45, 1100, 1100);
    assert(p.target == IDLE_RPM && p.fan[0].pwm == 15 && p.fan[1].pwm == 15);
    step(&p, 90, 1100, 1100);
    assert(p.target == HOT_RPM);
    step(&p, 41, 0, 0);
    assert(p.target == 1100 && p.fan[0].pwm == 15 && p.fan[1].pwm == 15);
    step(&p, 58, 958, 1000);
    assert(p.target == 1130);
    for (int t = 50; t <= 90; t++) assert(demand(t) >= demand(t-1));
}

static void test_feedback(void)
{
    struct policy p = {0};
    for (int i = 0; i < 30; i++) step(&p, 80, 3000, 3000);
    assert(p.target == 3000);
    int a = p.fan[0].pwm, b = p.fan[1].pwm;
    assert(a == 60 && b == 59);
    for (int i = 0; i < 40; i++) {
        step(&p, i%2 ? 80 : 55, 2925, 3075);
        assert(p.fan[0].pwm == a && p.fan[1].pwm == b);
    }
    for (int i = 0; i < 10; i++) step(&p, 80, 2700, 3300);
    assert(p.fan[0].pwm == a+1 && p.fan[1].pwm == b-1);
    for (int i = 0; i < 200; i++) step(&p, 80, 2700, 3300);
    assert(p.fan[0].pwm == a+3 && p.fan[1].pwm == b-3);
    step(&p, 90, 5000, 5000);
    assert(p.fan[0].pwm == 100 && p.fan[1].pwm == 100);
    for (int i = 0; i < 500; i++) {
        step(&p, (i*37)%85+20, 500, 5000);
        for (int j = 0; j < 2; j++) assert(p.fan[j].pwm >= 15 && p.fan[j].pwm <= 100);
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
    assert(!update(&c, fd, 80, 101));
    assert(!update(&c, fd, 14, 20));
    assert(update(&c, fd, 20, 20));
    expected[1] = expected[6] = 30;
    expected[9] = 20;
    expected[5] = expected[10] = 0;
    assert(pread(fd, data, 11, BASE) == 11 && !memcmp(data, expected, 11));
    assert(update(&c, fd, 100, 96));
    assert(restore(&c, fd));
    expected[1] = expected[6] = 40;
    expected[9] = 15;
    expected[5] = expected[10] = 1;
    assert(pread(fd, data, 11, BASE) == 11 && !memcmp(data, expected, 11));
    assert(update(&c, fd, 35, 36));
    unsigned char other = 31;
    assert(pwrite(fd, &other, 1, BASE+4) == 1);
    assert(!update(&c, fd, 36, 37));
    assert(!restore(&c, fd));
    assert(pread(fd, data, 11, BASE) == 11 && data[4] == other && data[9] == 15);
    assert(data[5] == 1 && data[10] == 1 && data[1] == 40 && data[6] == 40);
    expected[0] = 2;
    assert(pwrite(fd, expected, 11, BASE) == 11 && !begin(&c, fd));
    expected[0] = 3;
    expected[10] = 0;
    assert(pwrite(fd, expected, 11, BASE) == 11 && !begin(&c, fd));
    fclose(file);
}

static void test_partial_restore(void)
{
    FILE *file = tmpfile();
    assert(file);
    int fd = fileno(file);
    struct controller c;
    unsigned char data[11];
    assert(pwrite(fd, stock, 11, BASE) == 11 && begin(&c, fd));
    /* A crash during the first off-threshold write must also recover. */
    c.pending = 1;
    c.value = 30;
    assert(pwrite(fd, &c.value, 1, BASE+1) == 1);
    assert(restore(&c, fd));
    assert(update(&c, fd, 85, 90));
    /* Last journal entry reached the guard, but no confirmation followed. */
    c.pending = 4;
    c.value = 95;
    assert(pwrite(fd, &c.value, 1, BASE+4) == 1);
    assert(restore(&c, fd));
    assert(update(&c, fd, 85, 90));
    unsigned char other = 3;
    assert(pwrite(fd, &other, 1, BASE+5) == 1);
    assert(!restore(&c, fd));
    assert(pread(fd, data, 11, BASE) == 11);
    assert(data[4] == 85 && data[5] == 3 && data[9] == 15 && data[10] == 1);
    fclose(file);
}

static void test_crash(void)
{
    FILE *file = tmpfile();
    assert(file);
    int fd = fileno(file), status;
    unsigned char sensor[11] = {90,0,0,0,0,0,8,0,0,8,0}, data[11];
    assert(pwrite(fd, stock, 11, BASE) == 11 && pwrite(fd, sensor, 11, 0x70) == 11);
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) _exit(run(fd, true));
    struct timespec delay = {0,10000000};
    for (int i = 0; i < 300; i++) {
        assert(pread(fd, data, 11, BASE) == 11);
        if (!data[10]) break;
        nanosleep(&delay, NULL);
    }
    assert(kill(pid, SIGKILL) == 0 && waitpid(pid, &status, 0) == pid && WIFSIGNALED(status));
    assert(!data[5] && !data[10] && data[4] == 100 && data[9] == 100);
    assert(data[1] == 30 && data[6] == 30);
    for (int i = 0; i < 300; i++) {
        assert(pread(fd, data, 11, BASE) == 11);
        if (!memcmp(data, stock, 11)) break;
        nanosleep(&delay, NULL);
    }
    assert(!memcmp(data, stock, 11));
    fclose(file);
}

int main(void)
{
    test_curve();
    test_feedback();
    test_ec();
    test_partial_restore();
    test_crash();
    return 0;
}
