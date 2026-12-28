#ifndef EVO_CONTROLLER_H
#define EVO_CONTROLLER_H

/* One call per second. All quantities are raw EC units or degrees C.
 * Keep a peak envelope instead of integrating RPM error: the EC itself
 * changes RPM with temperature, and tachometers can lag by several seconds. */
struct policy {
    int pwm;
    int hold;
    int release;
    int average10;
};

static int demand(int temp)
{
    static const int points[][2] = {
        {50, 15}, {60, 18}, {70, 21}, {75, 25}, {80, 33}, {85, 41}, {88, 45}
    };
    if (temp <= 50) return 15;
    for (unsigned i = 1; i < sizeof points / sizeof points[0]; i++) {
        const int *a = points[i-1], *b = points[i];
        if (temp <= b[0])
            return a[1] + (temp-a[0]) * (b[1]-a[1]) / (b[0]-a[0]);
    }
    return 45;
}

static int step(struct policy *p, int temp)
{
    if (!p->pwm) {
        p->pwm = 15;
        p->average10 = temp * 10;
    }
    /* Smooth small fluctuations but never delay a hot reading. */
    p->average10 += temp - (p->average10 + 5) / 10;
    int target = demand(temp >= 75 ? temp : (p->average10 + 5) / 10);
    if (target >= p->pwm) {
        int rise = temp >= 85 ? 30 : temp >= 80 ? 5 : temp >= 75 ? 2 : 1;
        p->pwm = target < p->pwm + rise ? target : p->pwm + rise;
        p->hold = 45;
        p->release = 0;
    } else if (p->hold) {
        p->hold--;
    } else if (++p->release >= 5) {
        p->pwm--;
        p->release = 0;
    }
    return p->pwm;
}
#endif
