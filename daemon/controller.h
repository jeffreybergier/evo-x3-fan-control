#ifndef EVO_CONTROLLER_H
#define EVO_CONTROLLER_H

/* One step per second. RPM is a target, not a cap on the firmware. */
enum { MIN_PWM = 15, MAX_PWM = 80, IDLE_RPM = 1200, HOT_RPM = 4300 };

struct feedback {
    int pwm;
    int trim;
    int wait;
};

struct policy {
    int target;
    int hold;
    struct feedback fan[2];
};

static int clamp(int x, int low, int high)
{
    return x < low ? low : x > high ? high : x;
}

static int demand(int temp)
{
    static const int points[][2] = {
        {50, IDLE_RPM}, {60, 1500}, {70, 2000}, {75, 2450},
        {80, 3000}, {85, 3650}, {90, HOT_RPM}
    };
    if (temp <= 50) return IDLE_RPM;
    for (unsigned i = 1; i < sizeof points / sizeof points[0]; i++) {
        const int *a = points[i-1], *b = points[i];
        if (temp <= b[0])
            return a[1] + (temp-a[0]) * (b[1]-a[1]) / (b[0]-a[0]);
    }
    return HOT_RPM;
}

static void correct(struct feedback *f, int target, int temp, int rpm)
{
    /* Slope 1 adds roughly one PWM unit per degree above start. Offset
     * that contribution as the machine cools, even during the RPM hold.
     * The measured midrange gain is about 35 RPM per raw PWM unit. */
    int bonus = clamp(temp - 50, 0, 40);
    int nominal = MIN_PWM + (target - 1100 + 17) / 35 - bonus;
    int error = target - rpm;
    if (target == IDLE_RPM || temp >= 90 || rpm < 500) {
        /* No usable feedback when stopped or under firmware override. */
        f->trim = 0;
        f->wait = 3;
    } else if (f->wait) {
        f->wait--;
    } else {
        /* Bound the integral and ignore errors that push into saturation.
         * Don't integrate a delayed tach reading every second. */
        int command = nominal + f->trim;
        if ((error > 50 && command < MAX_PWM) || (error < -50 && command > MIN_PWM)) {
            int delta = clamp(error / 50, -3, 3);
            f->trim = clamp(f->trim + delta, -10, 10);
        }
        f->wait = 2;
    }
    f->pwm = target == IDLE_RPM ? MIN_PWM : clamp(nominal + f->trim, MIN_PWM, MAX_PWM);
}

static void step(struct policy *p, int temp, int first, int second)
{
    /* After firmware has stopped both fans, don't carry a hot target
     * into the next cold start. Never reset on a hot zero tach reading. */
    if (!p->target || (temp < 50 && !first && !second))
        *p = (struct policy){.target = IDLE_RPM};
    int request = demand(temp);
    if (request >= p->target) {
        int rise = temp >= 85 ? HOT_RPM : temp >= 80 ? 300 : temp >= 75 ? 120 : 40;
        p->target = clamp(request, IDLE_RPM, p->target + rise);
        p->hold = 45;
    } else if (p->hold) {
        p->hold--;
    } else {
        p->target = clamp(p->target - 10, request, HOT_RPM);
    }
    correct(&p->fan[0], p->target, temp, first);
    correct(&p->fan[1], p->target, temp, second);
}
#endif
