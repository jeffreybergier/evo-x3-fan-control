#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
#include "controller.h"

#define BASE 0x50
#define DMI "/sys/class/dmi/id/"
#define EC "/sys/kernel/debug/ec/ec0/io"
#define LOCK "/run/evo-x3-fan-control.lock"

struct controller {
    unsigned char original[11], expected[11];
};

static volatile sig_atomic_t stopping;
static void stop(int sig) { (void)sig; stopping = 1; }

static bool matches(const char *path, const char *value)
{
    char buf[128];
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = fgets(buf, sizeof buf, f) != NULL;
    fclose(f);
    if (!ok) return false;
    buf[strcspn(buf, "\r\n")] = 0;
    return !strcmp(buf, value);
}

static bool begin(struct controller *c, int fd)
{
    unsigned char *p = c->original;
    if (pread(fd, p, 11, BASE) != 11 || p[0] != 3) return false;
    for (int i = 1; i <= 6; i += 5) {
        if (p[i] != 40 || p[i+1] != 50 || p[i+2] != 90 ||
            p[i+3] < 15 || p[i+3] > 45 || p[i+4] != 1) return false;
    }
    memcpy(c->expected, p, 11);
    return true;
}

static bool unchanged(const struct controller *c, int fd)
{
    unsigned char bytes[11];
    return pread(fd, bytes, 11, BASE) == 11 && !memcmp(bytes, c->expected, 11);
}

static int floor_pwm(const struct controller *c, int index, int request)
{
    return request > c->original[index] ? request : c->original[index];
}

static bool update(struct controller *c, int fd, int first, int second)
{
    if (first < MIN_PWM || first > MAX_PWM || second < MIN_PWM || second > MAX_PWM ||
        !unchanged(c, fd)) return false;
    for (int i = 4; i <= 9; i += 5) {
        unsigned char value = floor_pwm(c, i, i == 4 ? first : second);
        if (value == c->expected[i]) continue;
        if (pwrite(fd, &value, 1, BASE+i) != 1) return false;
        c->expected[i] = value;
        if (!unchanged(c, fd)) return false;
    }
    return true;
}

/* Don't overwrite another writer's value or write into a changed mode. */
static bool restore(struct controller *c, int fd)
{
    unsigned char now[11];
    for (int i = 4; i <= 9; i += 5) {
        if (c->original[i] == c->expected[i]) continue;
        if (pread(fd, now, 11, BASE) != 11 || now[0] != 3) return false;
        if (now[i] == c->expected[i] && pwrite(fd, c->original+i, 1, BASE+i) != 1)
            perror("restore start PWM");
    }
    memcpy(c->expected, c->original, 11);
    return unchanged(c, fd);
}

static void report(unsigned long sample, int temp, int a, int b, int first, int second, int target)
{
    printf("%lu,%d,%d,%d,%d,%d,%d\n", sample, temp, a, b, first, second, target);
    fflush(stdout);
}

static bool valid(int t, int a, int b)
{
    return t > 0 && t <= 110 && a >= 0 && b >= 0 && a < 7000 && b < 7000;
}

/* Replay is pure policy simulation; it cannot predict resulting temperatures. */
static int replay(void)
{
    struct policy p = {0};
    unsigned long n = 0;
    char line[128], extra;
    int t, a, b;
    while (fgets(line, sizeof line, stdin)) {
        if (sscanf(line, "%5d %5d %5d %c", &t, &a, &b, &extra) != 3 || !valid(t,a,b)) {
            fprintf(stderr, "expected one EC temperature and two RPMs per line\n");
            return 1;
        }
        step(&p, t, a, b);
        report(n++, t, a, b, p.fan[0].pwm, p.fan[1].pwm, p.target);
    }
    return ferror(stdin) || !n;
}

static int run(int fd, bool control)
{
    struct controller c;
    struct policy p = {0};
    unsigned long n = 0;
    int stalled = 0, status = 0;
    if (!begin(&c, fd)) {
        fprintf(stderr, "requires manual curves 40/50/90, starting PWM 15..45, slope 1\n");
        return 1;
    }
    while (!stopping) {
        unsigned char b[11];
        if (pread(fd, b, sizeof b, 0x70) != sizeof b) {
            fprintf(stderr, "EC sensor read failed\n");
            status = 1;
            break;
        }
        int t = b[0], first = b[6]*256+b[7], second = b[9]*256+b[10];
        stalled = t >= 60 && (first < 500 || second < 500) ? stalled+1 : 0;
        if (!valid(t, first, second) || stalled >= 6) {
            fprintf(stderr, "invalid sensor or suspected fan stall; check cooling\n");
            status = 1;
            break;
        }
        step(&p, t, first, second);
        int duty1 = floor_pwm(&c, 4, p.fan[0].pwm);
        int duty2 = floor_pwm(&c, 9, p.fan[1].pwm);
        if (control ? !update(&c, fd, duty1, duty2) : !unchanged(&c, fd)) {
            fprintf(stderr, "EC access failed or settings changed externally\n");
            status = 1;
            break;
        }
        if (!control) report(n++, t, first, second, duty1, duty2, p.target);
        struct timespec delay = {1,0};
        nanosleep(&delay, NULL);
    }
    if (control && !restore(&c, fd)) {
        fprintf(stderr, "could not verify original settings; check BIOS and cooling\n");
        return 1;
    }
    return status;
}

int main(int argc, char **argv)
{
    if (argc != 2 || (strcmp(argv[1], "--observe") && strcmp(argv[1], "--replay") &&
                      strcmp(argv[1], "--control"))) {
        fprintf(stderr, "usage: evo-x3-fand --observe | --replay | --control\n");
        return 2;
    }
    if (!strcmp(argv[1], "--replay")) return replay();
    bool control = !strcmp(argv[1], "--control");
    if (!matches(DMI "sys_vendor", "GMKtec") || !matches(DMI "product_name", "EVO-X3") ||
        !matches(DMI "bios_version", "EVO-X3_V1.01")) {
        fprintf(stderr, "unsupported hardware or firmware\n");
        return 1;
    }
    int lock = open(LOCK, O_CREAT|O_RDWR|O_NOFOLLOW, 0600);
    if (lock < 0 || flock(lock, LOCK_EX|LOCK_NB)) {
        perror("EC lock");
        return 1;
    }
    if (control && !matches("/sys/module/ec_sys/parameters/write_support", "Y")) {
        fprintf(stderr, "control requires ec_sys with write_support=1\n");
        return 1;
    }
    int fd = open(EC, control ? O_RDWR : O_RDONLY);
    if (fd < 0) {
        perror(EC);
        return 1;
    }
    struct sigaction action = {.sa_handler = stop, .sa_flags = SA_RESTART};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) || sigaction(SIGTERM, &action, NULL) ||
        sigaction(SIGHUP, &action, NULL)) {
        perror("signal setup");
        return 1;
    }
    int result = run(fd, control);
    close(fd);
    close(lock);
    return result;
}
