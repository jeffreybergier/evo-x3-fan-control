#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/pidfd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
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
    int guard, pending;
    unsigned char value;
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
    *c = (struct controller){.guard = -1};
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

/* Journal the old and proposed byte before issuing a write. The reader
 * inherits the EC descriptor and exclusive lock, even on SIGKILL. */
static bool notify(const struct controller *c)
{
    return c->guard < 0 || send(c->guard, c, sizeof *c, MSG_NOSIGNAL | MSG_DONTWAIT) == sizeof *c;
}

static bool set_byte(struct controller *c, int fd, int index, int value)
{
    if (value == c->expected[index]) return true;
    c->pending = index;
    c->value = value;
    if (!notify(c) || pwrite(fd, &c->value, 1, BASE+index) != 1) return false;
    c->expected[index] = c->value;
    c->pending = 0;
    return unchanged(c, fd);
}

static bool update(struct controller *c, int fd, int first, int second, bool active)
{
    if (first < MIN_PWM || first > MAX_PWM || second < MIN_PWM || second > MAX_PWM ||
        !unchanged(c, fd)) return false;
    /* Preserve off < start even between individual writes. On the way
     * down, apply minimum PWM while the EC still evaluates changes. */
    if (!set_byte(c, fd, 4, floor_pwm(c, 4, first)) ||
        !set_byte(c, fd, 9, floor_pwm(c, 9, second))) return false;
    for (int off = 1; off <= 6; off += 5) {
        int start = off+1;
        if (active) {
            if (!set_byte(c, fd, off, 20) || !set_byte(c, fd, start, 25)) return false;
        } else {
            if (!set_byte(c, fd, start, c->original[start]) ||
                !set_byte(c, fd, off, c->original[off])) return false;
        }
    }
    if (!set_byte(c, fd, 5, 0) || !set_byte(c, fd, 10, 0)) return false;
    return notify(c); /* Also detect guard loss during steady operation. */
}

/* The EC can latch its last speed below the start threshold. Keep the
 * lower pair through cooldown, until both tachs are near their PWM floors. */
static bool apply_sample(struct controller *c, int fd, const struct policy *p,
                         int temp, int first, int second)
{
    bool active = c->expected[1] == 20;
    if (temp >= 50) active = true;
    else if (!first && !second) active = false;
    else if (temp <= 40 && p->target == IDLE_RPM &&
             calibrated(0, first - 150) <= c->original[4] &&
             calibrated(1, second - 150) <= c->original[9]) active = false;
    return update(c, fd, p->fan[0].pwm, p->fan[1].pwm, active);
}

/* Don't overwrite another writer's value or write into a changed mode. */
static bool restore(struct controller *c, int fd)
{
    unsigned char now[11];
    const int indices[] = {5, 10, 4, 9, 2, 7, 1, 6}; /* Start before off. */
    for (size_t j = 0; j < sizeof indices / sizeof indices[0]; j++) {
        int i = indices[j];
        if (pread(fd, now, 11, BASE) != 11 || now[0] != 3) return false;
        if (now[i] == c->original[i]) continue;
        if (now[i] != c->expected[i] && !(i == c->pending && now[i] == c->value)) continue;
        /* Never lower PWM while slope restoration is unverified. */
        if ((i == 4 || i == 9) && now[i+1] != c->original[i+1]) continue;
        if ((i == 1 || i == 6) && now[i+1] <= c->original[i]) continue;
        if ((i == 2 || i == 7) && (now[i-1] >= c->original[i] || now[i+1] <= c->original[i])) continue;
        if (pwrite(fd, c->original+i, 1, BASE+i) != 1) perror("restore fan curve");
    }
    if (pread(fd, now, 11, BASE) != 11 || memcmp(now, c->original, 11)) return false;
    memcpy(c->expected, c->original, 11);
    c->pending = 0;
    return true;
}

static pid_t start_guard(struct controller *c, int fd)
{
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair)) return -1;
    /* Pin this writer before fork: a timeout must never signal a reused PID. */
    int writer = pidfd_open(getpid(), 0);
    if (writer < 0) {
        close(pair[0]);
        close(pair[1]);
        return -1;
    }
    pid_t pid = fork();
    if (pid == 0) {
        close(pair[0]);
        struct pollfd journal = {.fd = pair[1], .events = POLLIN};
        struct controller last = *c, next;
        for (;;) {
            int ready = poll(&journal, 1, 5000);
            if (ready < 0 && errno == EINTR) continue;
            if (ready == 0) {
                /* Wait for EOF even after SIGKILL. Never race a blocked write. */
                if (pidfd_send_signal(writer, SIGKILL, NULL, 0) && errno != ESRCH)
                    perror("watchdog could not stop controller");
                else
                    fprintf(stderr, "controller heartbeat lost; requesting recovery\n");
                continue;
            }
            ssize_t n = recv(pair[1], &next, sizeof next, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n == 0) break;
            if (n != sizeof next) {
                fprintf(stderr, "invalid recovery journal; check cooling immediately\n");
                _exit(1);
            }
            last = next;
        }
        /* EOF follows normal shutdown or loss of the controller. */
        if (!restore(&last, fd)) {
            fprintf(stderr, "recovery could not verify BIOS curves; check cooling immediately\n");
            _exit(1);
        }
        _exit(0);
    }
    close(writer);
    close(pair[1]);
    if (pid < 0) close(pair[0]);
    else c->guard = pair[0];
    return pid;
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

/* Public measurements only. The EC ownership directory remains private. */
#define TELEMETRY "/run/evo-x3-fand-telemetry.json"
enum { SAMPLES = 60 };
struct history {
    int rpm[SAMPLES][2];
    int count;
};

static bool publish(const char *path, struct history *h, int temp, int a, int b, int target)
{
    if (h->count == SAMPLES) {
        --h->count;
        memmove(h->rpm, h->rpm + 1, h->count * sizeof h->rpm[0]);
    }
    h->rpm[h->count][0] = a;
    h->rpm[h->count++][1] = b;

    char tmp[256];
    int len = snprintf(tmp, sizeof tmp, "%s.XXXXXX", path);
    if (len < 0 || (size_t)len >= sizeof tmp) return false;
    int fd = mkstemp(tmp);
    if (fd < 0) return false;
    FILE *out = fdopen(fd, "w");
    if (out) {
        fprintf(out, "{\"timestamp\":%lld,\"ecTemperature\":%d,\"targetRpm\":%d,\"history\":[",
                (long long)time(NULL), temp, target);
        for (int i = 0; i < h->count; ++i)
            fprintf(out, "%s[%d,%d]", i ? "," : "", h->rpm[i][0], h->rpm[i][1]);
        fputs("]}\n", out);
        bool ok = !ferror(out) && !fflush(out) && !fchmod(fd, 0644);
        if (!fclose(out) && ok && !rename(tmp, path)) return true;
    } else close(fd);
    unlink(tmp);
    return false;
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
    pid_t guard = control ? start_guard(&c, fd) : 0;
    if (guard < 0) {
        perror("start recovery process");
        return 1;
    }
    struct history history = {0};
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
        if (control ? !apply_sample(&c, fd, &p, t, first, second) : !unchanged(&c, fd)) {
            fprintf(stderr, "EC access failed or settings changed externally\n");
            status = 1;
            break;
        }
        /* Best effort only: never gate cooling or recovery on the dashboard. */
        if (control) (void)publish(TELEMETRY, &history, t, first, second, p.target);
        else report(n++, t, first, second, duty1, duty2, p.target);
        struct timespec delay = {1,0};
        nanosleep(&delay, NULL);
    }
    if (control) {
        if (!restore(&c, fd)) {
            fprintf(stderr, "could not verify original settings; check BIOS and cooling\n");
            status = 1;
        } else {
            notify(&c);
        }
        close(c.guard);
        int result;
        pid_t done;
        do { done = waitpid(guard, &result, 0); } while (done < 0 && errno == EINTR);
        if (done != guard || !WIFEXITED(result) || WEXITSTATUS(result)) {
            fprintf(stderr, "recovery process failed; check cooling\n");
            status = 1;
        }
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
    if (control) unlink(TELEMETRY);
    close(fd);
    close(lock);
    return result;
}
