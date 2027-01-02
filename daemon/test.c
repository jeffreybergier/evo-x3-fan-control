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
    for (int i = 0; i < 20; i++) {
        step(&p, 66, 4250, 4240);
        assert(p.target == 4300 && p.fan[0].pwm == 100);
    }
    step(&p, 66, 4200, 4200);
    assert(p.target == 4270);
    /* Simulate a full cooldown without a firmware stop. */
    for (int i = 2; i <= 106; i++) {
        step(&p, 45, 1900, 1900);
        assert(p.target == 4300 - 30*i);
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

static void test_midrange(void)
{
    struct policy p = {0};
    step(&p, 70, 1800, 1800);
    step(&p, 75, 1800, 1800);
    assert(p.target == 1920); /* Existing 120 RPM/sample rise limit. */
    step(&p, 75, 1920, 1920);
    assert(p.target == 2040);
    for (int i = 0; i < 36; i++) {
        int t = 75 + (i*5)%9;
        assert(demand(t) == 2100);
        step(&p, t, 2100, 2100);
        assert(p.target == 2100 && p.fan[0].pwm == 38 && p.fan[1].pwm == 37);
    }
    step(&p, 84, 2100, 2100);
    assert(p.target == 2300);
    for (int i = 0; i < 20; i++) step(&p, 80, 2300, 2300);
    assert(p.target == 2300);
    step(&p, 80, 2300, 2300);
    assert(p.target == 2270);
    const int hot[] = {2700, 3100, 3500, 4100, 4200, 4300};
    for (int t = 85; t <= 90; t++) {
        step(&p, t, 2100, 2100);
        assert(p.target == hot[t-85]);
    }
    assert(p.fan[0].pwm == 100 && p.fan[1].pwm == 100);
}

static void test_warm_plateau(void)
{
    struct policy p = {0};
    step(&p, 70, 1800, 1800);
    assert(p.target == 1800);
    step(&p, 71, 1800, 1800);
    assert(p.target == 1830);
    /* A small temperature drop during spin-up must not cancel the plateau. */
    for (int i = 0; i < 9; i++) step(&p, 69 + i%2, p.target, p.target);
    assert(p.target == 2100 && p.fan[0].pwm == 38 && p.fan[1].pwm == 37);
    for (int i = 0; i < 30; i++) {
        step(&p, 69 + i%2, 2100, 2100);
        assert(p.target == 2100);
    }
    step(&p, 68, 2100, 2100);
    assert(p.target == 2100 && p.hold == 19);
    /* Warming to 70 again isn't enough to re-enter the plateau. */
    for (int i = 0; i < 29; i++) step(&p, 70, p.target, p.target);
    assert(p.target == 1800);
    p = (struct policy){0};
    step(&p, 73, 1980, 1980);
    assert(p.target == 2100);
}

static void test_feedback(void)
{
    struct policy p = {0};
    for (int i = 0; i < 30; i++) step(&p, 80, 2100, 2100);
    assert(p.target == 2100);
    int a = p.fan[0].pwm, b = p.fan[1].pwm;
    assert(a == 38 && b == 37);
    for (int i = 0; i < 40; i++) {
        step(&p, i%2 ? 80 : 55, 2025, 2175);
        assert(p.fan[0].pwm == a && p.fan[1].pwm == b);
    }
    for (int i = 0; i < 10; i++) step(&p, 80, 1800, 2400);
    assert(p.fan[0].pwm == a+1 && p.fan[1].pwm == b-1);
    for (int i = 0; i < 200; i++) step(&p, 80, 1800, 2400);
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
    assert(!update(&c, fd, 80, 101, true));
    assert(!update(&c, fd, 14, 20, true));
    assert(update(&c, fd, 20, 20, true));
    expected[1] = expected[6] = 20;
    expected[2] = expected[7] = 25;
    expected[9] = 20;
    expected[5] = expected[10] = 0;
    assert(pread(fd, data, 11, BASE) == 11 && !memcmp(data, expected, 11));
    assert(update(&c, fd, 100, 96, true));
    assert(restore(&c, fd));
    expected[1] = expected[6] = 40;
    expected[2] = expected[7] = 50;
    expected[9] = 15;
    expected[5] = expected[10] = 1;
    assert(pread(fd, data, 11, BASE) == 11 && !memcmp(data, expected, 11));
    assert(update(&c, fd, 35, 36, true));
    unsigned char other = 31;
    assert(pwrite(fd, &other, 1, BASE+4) == 1);
    assert(!update(&c, fd, 36, 37, true));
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
    c.value = 20;
    assert(pwrite(fd, &c.value, 1, BASE+1) == 1);
    assert(restore(&c, fd));
    assert(update(&c, fd, 85, 90, true));
    /* Last journal entry reached the guard, but no confirmation followed. */
    c.pending = 4;
    c.value = 95;
    assert(pwrite(fd, &c.value, 1, BASE+4) == 1);
    assert(restore(&c, fd));
    assert(update(&c, fd, 85, 90, true));
    unsigned char other = 3;
    assert(pwrite(fd, &other, 1, BASE+5) == 1);
    assert(!restore(&c, fd));
    assert(pread(fd, data, 11, BASE) == 11);
    assert(data[4] == 85 && data[5] == 3 && data[9] == 15 && data[10] == 1);
    /* Never raise off to 40 if a foreign start setting would invert the pair. */
    assert(pwrite(fd, stock, 11, BASE) == 11 && begin(&c, fd));
    assert(update(&c, fd, 60, 60, true));
    other = 35;
    assert(pwrite(fd, &other, 1, BASE+2) == 1);
    assert(!restore(&c, fd));
    assert(pread(fd, data, 11, BASE) == 11);
    assert(data[1] == 20 && data[2] == 35 && data[6] == 40 && data[7] == 50);
    fclose(file);
}

static void test_threshold_cycle(void)
{
    FILE *file = tmpfile();
    assert(file);
    int fd = fileno(file);
    struct controller c;
    struct policy p = {0};
    assert(pwrite(fd, stock, 11, BASE) == 11 && begin(&c, fd));
    for (int n = 0; n < 2; n++) {
        step(&p, 49, 0, 0);
        assert(apply_sample(&c, fd, &p, 49, 0, 0));
        assert(c.expected[1] == 40 && c.expected[7] == 50 && !c.expected[5]);
        step(&p, 50, 0, 0);
        assert(apply_sample(&c, fd, &p, 50, 0, 0));
        assert(c.expected[1] == 20 && c.expected[7] == 25);
        step(&p, 90, 1050, 1100);
        assert(apply_sample(&c, fd, &p, 90, 1050, 1100));
        if (!n) {
            for (int i = 0; i < 40; i++) {
                step(&p, 36, 3500, 3500);
                assert(apply_sample(&c, fd, &p, 36, 3500, 3500));
            }
            assert(c.expected[4] < 100);
            step(&p, 92, 3500, 3500);
            assert(apply_sample(&c, fd, &p, 92, 3500, 3500));
            assert(c.expected[4] == 100 && c.expected[9] == 100);
        }
        for (int i = 0; i < 127; i++) {
            step(&p, 36, 1080, 2100);
            assert(apply_sample(&c, fd, &p, 36, 1080, 2100));
            assert(c.expected[1] == 20 && c.expected[2] == 25);
            assert(c.expected[6] == 20 && c.expected[7] == 25);
            assert(c.expected[3] == 90 && c.expected[8] == 90);
        }
        assert(c.expected[4] == 15 && c.expected[9] == 15);
        step(&p, 42, 1100, 1100);
        assert(apply_sample(&c, fd, &p, 42, 1100, 1100));
        assert(c.expected[1] == 20 && c.expected[7] == 25);
        step(&p, 40, 1100, 1100);
        assert(apply_sample(&c, fd, &p, 40, 1100, 1100));
        assert(c.expected[1] == 40 && c.expected[2] == 50);
        assert(c.expected[6] == 40 && c.expected[7] == 50);
    }
    assert(restore(&c, fd));
    fclose(file);
}

static void test_crash(int fault)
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
    assert(kill(pid, fault) == 0);
    /* Bound the test even if a stopped writer is never detected. */
    int done = 0;
    for (int i = 0; i < 800 && !done; i++) {
        done = waitpid(pid, &status, WNOHANG);
        if (!done) nanosleep(&delay, NULL);
    }
    if (!done) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
    }
    assert(done == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    assert(!data[5] && !data[10] && data[4] == 100 && data[9] == 100);
    assert(data[1] == 20 && data[6] == 20 && data[2] == 25 && data[7] == 25);
    for (int i = 0; i < 300; i++) {
        assert(pread(fd, data, 11, BASE) == 11);
        if (!memcmp(data, stock, 11)) break;
        nanosleep(&delay, NULL);
    }
    assert(!memcmp(data, stock, 11));
    fclose(file);
}

static void test_telemetry(void)
{
    struct history h = {0};
    char dir[] = "/tmp/evo-test-XXXXXX";
    assert(mkdtemp(dir));
    char path[128];
    snprintf(path, sizeof path, "%s/status", dir);
    assert(!publish("/dev/null/status", &h, 73, 1000, 1100, 2100));
    for (int i = 1; i <= 61; ++i)
        assert(publish(path, &h, 73, 1000+i, 1100+i, 2100));
    struct stat st;
    assert(!stat(path, &st) && (st.st_mode & 0777) == 0644);
    FILE *f = fopen(path, "r");
    char buf[4096];
    assert(f && fgets(buf, sizeof buf, f));
    assert(strstr(buf, "\"ecTemperature\":73,\"targetRpm\":2100,\"history\":[[1002,1102],"));
    assert(strstr(buf, ",[1061,1161]]}"));
    assert(!fclose(f) && !unlink(path) && !rmdir(dir));
}

int main(void)
{
    test_telemetry();
    test_curve();
    test_midrange();
    test_warm_plateau();
    test_feedback();
    test_ec();
    test_partial_restore();
    test_threshold_cycle();
    test_crash(SIGKILL);
    test_crash(SIGSTOP);
    return 0;
}
