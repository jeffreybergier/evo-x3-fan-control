#ifndef EVO_CONTROLLER_H
#define EVO_CONTROLLER_H

/* One step per second. RPM is a target, not a cap on the firmware. */
enum { MIN_PWM = 15, MAX_PWM = 80, IDLE_RPM = 1200, HOT_RPM = 4300 };

struct feedback {
    int pwm;
    int wait;
};

struct policy {
    int target;
    int hold;
    double filtered;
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

/* Approximate inverse of the slope-1 curve, not a fixed PWM command. */
static int estimate(int target, int temp)
{
    return MIN_PWM + (target - 1100 + 17) / 35 - clamp(temp - 50, 0, 40);
}

static void correct(struct feedback *f, int target, int temp, int filtered, int rpm)
{
    if (!f->pwm) f->pwm = MIN_PWM;
    /* Keep the hot path independent of the filter, hold and settling delay.
     * Use current demand, not a high target left over from a previous peak. */
    int boost = estimate(demand(temp), temp);
    if (temp >= 85 && boost > f->pwm) {
        f->pwm = clamp(boost, MIN_PWM, MAX_PWM);
        f->wait = 2;
        return;
    }
    if (rpm < 500) {
        f->wait = 2;  /* Allow the tachometer to settle on restart. */
        return;
    }
    if (f->wait) {
        f->wait--;
        return;
    }
    if (temp >= 90) return;

    /* Gate the actual output, not just the trim. A temperature change
     * alone must not cause a write while measured speed is on target. */
    int error = target - rpm;
    int nominal = estimate(target, filtered);
    int delta = 0;
    if (error > 150 && target > IDLE_RPM)
        delta = nominal > f->pwm + 1 ? 2 : 1;
    else if (error < -150 || target == IDLE_RPM)
        delta = nominal < f->pwm - 1 ? -2 : -1;
    /* Bound accumulated corrections without snapping to a changing estimate. */
    if (delta > 0) delta = clamp(nominal + 10 - f->pwm, 0, delta);
    if (delta < 0) delta = clamp(nominal - 10 - f->pwm, delta, 0);
    int next = clamp(f->pwm + delta, MIN_PWM, MAX_PWM);
    if (temp >= 85 && next < boost) return;
    if (next != f->pwm) {
        f->pwm = next;
        f->wait = 2;
    }
}

static void step(struct policy *p, int temp, int first, int second)
{
    /* After firmware has stopped both fans, don't carry a hot target
     * into the next cold start. Never reset on a hot zero tach reading. */
    if (!p->target || (temp < 50 && !first && !second))
        *p = (struct policy){.target = IDLE_RPM, .filtered = temp};
    p->filtered += (temp - p->filtered) / (temp > p->filtered ? 3.0 : 10.0);
    int filtered = (int)(p->filtered + 0.5);
    int request = demand(temp);
    if (request >= p->target) {
        int rise = temp >= 85 ? HOT_RPM : temp >= 80 ? 300 : temp >= 75 ? 120 : 30;
        p->target = clamp(request, IDLE_RPM, p->target + rise);
        p->hold = 60;
    } else if (p->hold) {
        p->hold--;
    } else {
        p->target = clamp(p->target - 8, request, HOT_RPM);
    }
    correct(&p->fan[0], p->target, temp, filtered, first);
    correct(&p->fan[1], p->target, temp, filtered, second);
}
#endif
