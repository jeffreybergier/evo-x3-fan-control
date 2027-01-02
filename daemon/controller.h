#ifndef EVO_CONTROLLER_H
#define EVO_CONTROLLER_H

#include <stdbool.h>

/* One sample per second. RPM targets are not firmware limits. */
enum { MIN_PWM = 15, MAX_PWM = 100, IDLE_RPM = 1100, WARM_RPM = 2100, HOT_RPM = 4300 };
enum { WARM_ON_C = 71, WARM_OFF_C = 68 };

struct feedback {
    int pwm, trim, settled;
};

struct policy {
    int target, hold;
    bool warm_plateau;
    struct feedback fan[2];
};

static int clamp(int x, int low, int high)
{
    return x < low ? low : x > high ? high : x;
}

static int interpolate(int x, int left, int right, int a, int b)
{
    return a + ((x-left)*(b-a) + (right-left)/2)/(right-left);
}

static int demand(int temp)
{
    static const int points[][2] = {
        {50, IDLE_RPM}, {60, 1500}, {70, 1800},
        {WARM_ON_C, WARM_RPM}, {83, WARM_RPM}, /* Avoid dwelling near 2000 RPM. */
        {84, 2300}, {87, 3500}, {88, 4100}, {90, HOT_RPM}
    };
    if (temp <= 50) return IDLE_RPM;
    for (unsigned i = 1; i < sizeof points / sizeof points[0]; i++) {
        const int *a = points[i-1], *b = points[i];
        if (temp <= b[0]) return interpolate(temp, a[0], b[0], a[1], b[1]);
    }
    return HOT_RPM;
}

/* Measured slope-zero medians on one EVO-X3. Columns: PWM, Fan 1, Fan 2. */
static int calibrated(int fan, int rpm)
{
    static const int table[][3] = {
        {15,1047,1089}, {25,1517,1556}, {35,1976,2013}, {45,2395,2425},
        {55,2814,2837}, {65,3199,3213}, {75,3581,3584}, {80,3766,3769},
        {85,3889,3889}, {90,4126,4122}, {95,4252,4227}, {100,4269,4236}
    };
    int col = fan+1;
    if (rpm <= IDLE_RPM) return MIN_PWM;
    for (unsigned i = 1; i < sizeof table / sizeof table[0]; i++) {
        const int *a = table[i-1], *b = table[i];
        if (rpm <= b[col]) return interpolate(rpm, a[col], b[col], a[0], b[0]);
    }
    return MAX_PWM;
}

static void correct(struct feedback *f, int fan, int target, int rpm)
{
    int nominal = calibrated(fan, target);
    /* Only learn from settled speeds. Never trim down a maximum command. */
    if (nominal == MAX_PWM || target == IDLE_RPM || rpm < 500) {
        f->trim = f->settled = 0;
    } else if (nominal + f->trim != f->pwm) {
        f->settled = 0;
    } else if (++f->settled >= 10) {
        int error = target - rpm;
        f->trim = clamp(f->trim + (error > 75) - (error < -75), -3, 3);
        f->settled = 0;
    }
    f->pwm = clamp(nominal + f->trim, MIN_PWM, MAX_PWM);
}

static void step(struct policy *p, int temp, int first, int second)
{
    /* Clear stale peaks only when both fans have stopped below the start point. */
    if (temp < 50 && !first && !second) *p = (struct policy){0};

    /* Extra airflow may cool the EC below the entry point; don't hunt. */
    if (temp >= WARM_ON_C) p->warm_plateau = true;
    if (temp <= WARM_OFF_C) p->warm_plateau = false;
    int request = demand(temp);
    if (p->warm_plateau && request < WARM_RPM) request = WARM_RPM;

    /* Don't take over a hot machine with a cold ramp. */
    if (!p->target) p->target = request;
    if (request >= p->target) {
        int rise = temp >= 85 ? HOT_RPM : temp >= 80 ? 300 : temp >= 75 ? 120 : 30;
        p->target = clamp(request, IDLE_RPM, p->target + rise);
        p->hold = 20;
    } else if (p->hold) {
        p->hold--;
    } else {
        p->target = clamp(p->target - 30, request, HOT_RPM);
    }
    correct(&p->fan[0], 0, p->target, first);
    correct(&p->fan[1], 1, p->target, second);
}
#endif
