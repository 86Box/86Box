/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "physical_storage.h"
#include "../thermal.h"
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"failed at %d: %s\n",__LINE__,#x); return 1; } } while (0)
enum { RATE = 48000, N = RATE / 4 };
static float pcm[N], load[N], other[N], other_load[N];

static double energy(const float *signal, int n)
{
    double sum = 0;
    for (int i = 0; i < n; ++i)
        sum += signal[i] * signal[i];
    return sum / n;
}

/* Energy in a 20 Hz band around a predicted rotor order. */
static double band(const float *signal, double hz)
{
    double power = 0;
    for (int k = -2; k <= 2; ++k) {
        double coeff = 2 * cos(6.283185307179586 * (hz / RATE + (double)k / N));
        double a = 0, b = 0;
        for (int i = 0; i < N; ++i) {
            double next = signal[i] + coeff * a - b;
            b = a;
            a = next;
        }
        power += a*a + b*b - coeff*a*b;
    }
    return power;
}

static ps_cooling run_for(ps_fans *fans, unsigned ticks, float load, unsigned manual,
                           const uint8_t duty[PS_FAN_COUNT])
{
    for (unsigned i = 0; i < ticks; ++i) {
        ps_fans_control(fans, .1f, load, manual, duty);
        ps_fans_render(fans, NULL, NULL, RATE / 10);
    }
    ps_cooling state;
    ps_fans_sample(fans, &state);
    return state;
}

static int test_control(void)
{
    /* A DC PSU must stay at rated RPM, including on an all-zero write. */
    const char *models[] = { "p-22a", "adda-ad0812mx-a70gl", "panaflo-fba08a12l1a" };
    ps_fans *fans = ps_fans_create_models(RATE, "bench", 4500, 2400, 1900, models);
    CHECK(fans);
    ps_cooling idle = run_for(fans, 300, 0, 0, NULL);
    CHECK(idle.enabled == 7 && idle.rpm[0] > 1900 && idle.rpm[0] < 2150);
    CHECK(abs(idle.rpm[1] - 2400) < 40 && abs(idle.rpm[2] - 1900) < 40);
    ps_cooling hot = run_for(fans, 900, 1, 0, NULL);
    CHECK(hot.cpu_c > idle.cpu_c + 15 && hot.case_c > idle.case_c + 3);
    CHECK(hot.rpm[0] > idle.rpm[0] + 800);
    CHECK(abs(hot.rpm[1] - idle.rpm[1]) < 40 && abs(hot.rpm[2] - idle.rpm[2]) < 40);
    ps_cooling cold = run_for(fans, 1000, 0, 0, NULL);
    CHECK(cold.rpm[0] < hot.rpm[0] && cold.cpu_c < hot.cpu_c);
    printf("CPU idle / load / recovery: %.1f C %u rpm / %.1f C %u rpm / %.1f C %u rpm\n",
           idle.cpu_c, idle.rpm[0], hot.cpu_c, hot.rpm[0], cold.cpu_c, cold.rpm[0]);
    uint8_t pwm[] = { 0, 0, 0 };
    ps_cooling coast = run_for(fans, 1, 0, 7, pwm);
    CHECK(coast.rpm[0] && coast.rpm[0] < cold.rpm[0]);
    ps_cooling stopped = run_for(fans, 150, 0, 7, pwm);
    CHECK(!stopped.rpm[0] && !stopped.rpm[2] && abs(stopped.rpm[1] - 2400) < 40);
    pwm[0] = 128;
    ps_cooling half = run_for(fans, 70, 0, 7, pwm);
    CHECK(half.rpm[0] > 2200 && half.rpm[0] < 3300 && !half.rpm[2]);
    pwm[0] = pwm[2] = 255;
    ps_cooling full = run_for(fans, 70, 0, 7, pwm);
    CHECK(abs(full.rpm[0] - 4500) < 50 && abs(full.rpm[2] - 1900) < 40);
    CHECK(abs(full.rpm[1] - 2400) < 40);
    ps_fans_destroy(fans);

    fans = ps_fans_create(RATE, "bench", 0, 2400, 0);
    CHECK(fans);
    ps_cooling psu = run_for(fans, 1200, 1, 7, pwm);
    CHECK(psu.enabled == (1u << PS_FAN_PSU) && !psu.rpm[0] && !psu.rpm[2]);
    CHECK(psu.cpu_c >= 45 && psu.cpu_c < 80 && abs(psu.rpm[1] - 2400) < 40);
    ps_fans_destroy(fans);
    return 0;
}

static int test_reset(void)
{
    const char *models[] = { "p-22a", "eg365p-ve-max", "panaflo-fba08a12l1a" };
    ps_fans *a = ps_fans_create_models(RATE, "desktop-coupled", 4500, 3000, 1900, models);
    ps_fans *b = ps_fans_create_models(RATE, "desktop-coupled", 4500, 3000, 1900, models);
    CHECK(a && b);
    const uint8_t duty[] = { 135, 0, 190 };
    run_for(a, 50, 1, 5, duty);
    run_for(b, 50, 1, 5, duty);
    ps_fans_render(a, NULL, NULL, 137);
    ps_fans_render(b, NULL, NULL, 137);
    ps_fans *fresh = ps_fans_create_models(RATE, "desktop-coupled", 4500, 3000, 1900, models);
    CHECK(fresh);
    ps_fans_resume(fresh, b);
    ps_fans_destroy(b);
    ps_fans_render(a, pcm, load, N);
    ps_fans_render(fresh, other, other_load, N);
    CHECK(energy(pcm, N) > 0 && !memcmp(pcm, other, sizeof(pcm)));
    CHECK(!memcmp(load, other_load, sizeof(load)));
    ps_cooling before, after;
    ps_fans_sample(fresh, &before);
    b = ps_fans_create_models(RATE, "tower", 4500, 2400, 0, models);
    CHECK(b);
    ps_fans_resume(b, fresh);
    ps_fans_sample(b, &after);
    CHECK(before.cpu_c == after.cpu_c && before.case_c == after.case_c);
    CHECK(before.rpm[0] == after.rpm[0] && after.rpm[0] && !after.rpm[1] && !after.rpm[2]);
    ps_fans_power_cut(fresh);
    ps_fans_render(fresh, NULL, NULL, RATE/10);
    ps_fans_sample(fresh, &after);
    for (int i=0; i<PS_FAN_COUNT; ++i)
        CHECK(after.rpm[i] > 0 && after.rpm[i] < before.rpm[i]);
    ps_fans *restarted = ps_fans_create_models(RATE, "desktop-coupled", 4500, 3000, 1900, models);
    CHECK(restarted);
    ps_fans_resume(restarted, fresh);
    ps_cooling powered;
    ps_fans_sample(restarted, &powered);
    for (int i=0; i<PS_FAN_COUNT; ++i)
        CHECK(powered.rpm[i] == after.rpm[i] && powered.duty[i] == 255);
    ps_fans_render(restarted, NULL, NULL, RATE/10);
    ps_fans_sample(restarted, &powered);
    for (int i=0; i<PS_FAN_COUNT; ++i)
        CHECK(powered.rpm[i] > after.rpm[i]);
    ps_fans_destroy(restarted);
    ps_fans_render(fresh, NULL, NULL, 18*RATE);
    ps_fans_sample(fresh, &after);
    CHECK(!after.rpm[0] && !after.rpm[1] && !after.rpm[2]);
    ps_fans_destroy(a);
    ps_fans_destroy(b);
    ps_fans_destroy(fresh);
    return 0;
}

static ps_cooling compare_cooler(const char *id, int rpm, const char *box, const ps_heat *heat)
{
    const char *ids[] = { id, "adda-ad0812mx-a70gl", "panaflo-fba08a12l1a" };
    ps_fans *fans = ps_fans_create_models(RATE, box, rpm, 2400, 1900, ids);
    ps_cooling sample = {0};
    if (!fans) return sample;
    for (unsigned i = 0; i < 1200; ++i) {
        if (heat) ps_fans_control_heat(fans, .1f, 1, 0, NULL, heat);
        else ps_fans_control(fans, .1f, 1, 0, NULL);
        ps_fans_render(fans, NULL, NULL, RATE/10);
    }
    ps_fans_sample(fans, &sample);
    ps_fans_destroy(fans);
    printf("%s %s %d -> %u RPM, CPU %.2f C case %.2f C\n", box, id, rpm,
           sample.rpm[0], sample.cpu_c, sample.case_c);
    return sample;
}

static int test_heat(void)
{
    ps_cooling normal = compare_cooler("fanp1003ld", 4500, "desktop", NULL);
    ps_cooling twin = compare_cooler("p-22a", 4500, "desktop", NULL);
    ps_cooling slow = compare_cooler("fanp1003ld", 2250, "desktop", NULL);
    ps_cooling small = compare_cooler("sunon-kd0502pfb3-8", 7000, "desktop", NULL);
    ps_cooling large = compare_cooler("vantec-gsn-7015", 5400, "desktop", NULL);
    CHECK(normal.enabled == 7 && twin.enabled == 7 && slow.enabled == 7 &&
          small.enabled == 7 && large.enabled == 7);
    CHECK(slow.cpu_c > normal.cpu_c + 2 && twin.cpu_c < normal.cpu_c - 2);
    CHECK(small.cpu_c > normal.cpu_c && large.cpu_c < normal.cpu_c);
    ps_cooling closed = compare_cooler("fanp1003ld", 4500, "damped", NULL);
    CHECK(closed.case_c > normal.case_c && closed.cpu_c > normal.cpu_c);

    CPU p54 = { .cpu_type=CPU_PENTIUM, .voltage=3300, .rspeed=100000000 };
    thermal_point base = thermal_cpu(&p54, 3300), raised = thermal_cpu(&p54, 3630);
    CHECK(fabsf(base.active - 10.1f) < .001f);
    CHECK(fabsf((raised.active-raised.idle)/(base.active-base.idle) - 1.21f) < .001f);
    p54.rspeed /= 2;
    CHECK(fabsf(thermal_cpu(&p54, 3300).active - (base.active+base.idle)*.5f) < .001f);
    const CPU p2 = { .cpu_type=CPU_PENTIUM2D, .voltage=2000, .rspeed=450000000 };
    CHECK(thermal_cpu(&p2, 2000).active > base.active * 2);
    ps_heat heat = { base.idle, base.active, 4, 3, 5 };
    ps_cooling cool = compare_cooler("fanp1003ld", 4500, "desktop", &heat);
    CHECK(cool.enabled == 7 && cool.cpu_c < normal.cpu_c - 5);
    heat.disks += 8;
    heat.graphics += 10;
    heat.chipset += 3;
    ps_cooling extra = compare_cooler("fanp1003ld", 4500, "desktop", &heat);
    CHECK(extra.case_c > cool.case_c + 2 && extra.cpu_c > cool.cpu_c);

    thermal_activity activity = {0};
    for (int i = 0; i < 100; ++i) thermal_sample(&activity, 100 + (i % 5));
    CHECK(thermal_load(&activity, 0, 100) == .75f);
    for (int i = 0; i < 100; ++i) thermal_sample(&activity, i * 128);
    CHECK(thermal_load(&activity, 0, 100) == 1.f);
    CHECK(thermal_load(&activity, 100, 100) == 0.f);
    return 0;
}

int main(void)
{
    CHECK(test_heat() == 0);
    CHECK(test_reset() == 0);
    CHECK(test_control() == 0);
    CHECK(!ps_fans_create(RATE, "bench", 0, 0, 0));
    CHECK(!ps_fans_create(RATE, "bench", -1, 0, 8001));
    CHECK(!ps_fans_create(0, "bench", 2000, 0, 0));
    pcm[0] = 1;
    ps_fans_render(NULL, pcm, NULL, 1);
    CHECK(pcm[0] == 1);
    ps_fans_destroy(NULL);

    CHECK(!ps_fan_profile_at(PS_FAN_COUNT, 0));
    CHECK(!ps_fan_profile_find(PS_FAN_CPU, "rotron-su2c1"));
    CHECK(!ps_fan_profile_find(PS_FAN_PSU, NULL));
    for (unsigned role = 0; role < PS_FAN_COUNT; ++role) {
        const ps_fan_profile *model;
        CHECK(ps_fan_profile_at(role, 0));
        for (unsigned j = 0; (model = ps_fan_profile_at(role, j)); ++j) {
            CHECK(ps_fan_profile_find(role, model->id) == model);
            CHECK(model->width_mm > 0 && model->rpm > 0 && model->rpm <= 8000);
            const char *ids[PS_FAN_COUNT] = {0};
            int speeds[PS_FAN_COUNT] = {0};
            ids[role] = model->id;
            /* Vary AC shaft speed to separate fixed line hum from
             * commutation at four times shaft frequency. */
            speeds[role] = model->line_hz ? 1350 : model->rpm;
            ps_fans *p = ps_fans_create_models(RATE, "bench", speeds[0], speeds[1], speeds[2], ids);
            CHECK(p);
            ps_fans_render(p, NULL, NULL, 4*RATE);
            memset(pcm, 0, sizeof(pcm));
            memset(load, 0, sizeof(load));
            ps_fans_render(p, pcm, load, N);
            double shaft = speeds[role] / 60.;
            double passage = shaft * (model->blades ? model->blades : 7);
            CHECK(band(pcm, passage) > 5 * band(pcm, passage + 48));
            if (model->line_hz)
                CHECK(band(load, 120) > 5 * band(load, 4 * shaft));
            else if (!strcmp(model->id, "sunon-kde1203pfb3-8"))
                CHECK(band(load, 8 * shaft) > 5 * band(load, 4 * shaft));
            else if (!strcmp(model->id, "sunon-kde1205phb2"))
                CHECK(band(load, 4 * shaft) > 5 * band(load, 8 * shaft));
            ps_fans_destroy(p);
        }
    }

    /* The two 50 mm P-22A rotors use the same primary model as a
     * single 50 mm fan. Isolate the independent secondary contribution. */
    const char *slot[] = { "p-22a", NULL, NULL };
    const char *socket[] = { "fanp1003ld", NULL, NULL };
    ps_fans *pair = ps_fans_create_models(RATE, "bench", 4500, 0, 0, slot);
    ps_fans *single = ps_fans_create_models(RATE, "bench", 4500, 0, 0, socket);
    CHECK(pair && single);
    ps_fans_render(pair, NULL, NULL, 3*RATE);
    ps_fans_render(single, NULL, NULL, 3*RATE);
    memset(pcm, 0, sizeof(pcm));
    memset(other, 0, sizeof(other));
    ps_fans_render(pair, pcm, NULL, N);
    ps_fans_render(single, other, NULL, N);
    for (int i = 0; i < N; ++i)
        pcm[i] -= other[i];
    CHECK(band(pcm, 525) > 5 * band(pcm, 575));
    CHECK(memcmp(pcm, other, sizeof(pcm)) != 0);
    ps_fans_destroy(pair);
    ps_fans_destroy(single);

    const int rpm[] = { 4500, 2400, 1600 };
    const int blades[] = { 7, 7, 9 };
    for (int j = 0; j < 3; ++j) {
        int speeds[3] = {0};
        speeds[j] = rpm[j];
        ps_fans *f = ps_fans_create(RATE, "bench", speeds[0], speeds[1], speeds[2]);
        CHECK(f);
        memset(pcm, 0, sizeof(pcm));
        memset(load, 0, sizeof(load));
        ps_fans_render(f, pcm, NULL, N);
        double initial = energy(pcm, RATE/20);
        ps_fans_render(f, NULL, NULL, 4*RATE);
        memset(pcm, 0, sizeof(pcm));
        ps_fans_render(f, pcm, load, N);
        CHECK(energy(pcm, N) > 100 * initial);
        double shaft = rpm[j] / 60.;
        double passage = shaft * blades[j];
        CHECK(band(pcm, passage) > 5 * band(pcm, passage + 48));
        CHECK(band(load, shaft) > 5 * band(load, shaft + 48));
        ps_fans_destroy(f);
    }

    /* Rendering must depend on sample time alone. Exercise a room and
     * an uneven mixer cadence, including existing drive contributions. */
    const char *ac[] = { NULL, "rotron-su2c1", NULL };
    ps_fans *a = ps_fans_create_models(RATE, "tower-coupled", 4500, 1900, 1600, ac);
    ps_fans *b = ps_fans_create_models(RATE, "tower-coupled", 4500, 1900, 1600, ac);
    CHECK(a && b);
    memset(pcm, 0, sizeof(pcm));
    memset(load, 0, sizeof(load));
    for (int i = 0; i < N; ++i) {
        other[i] = .125f;
        other_load[i] = -.125f;
    }
    ps_fans_render(a, pcm, load, N);
    for (int i = 0; i < N; i += 317)
        ps_fans_render(b, other+i, other_load+i, N-i < 317 ? N-i : 317);
    for (int i = 0; i < N; ++i) {
        CHECK(other[i] == .125f + pcm[i]);
        CHECK(other_load[i] == -.125f + load[i]);
    }
    ps_fans_destroy(a);
    ps_fans_destroy(b);

    for (unsigned j = 0; ps_case_name(j); ++j) {
        ps_fans *f = ps_fans_create(22050, ps_case_name(j), 8000, 8000, 8000);
        CHECK(f);
        ps_fans_render(f, NULL, NULL, 22050);
        memset(pcm, 0, sizeof(pcm));
        ps_fans_render(f, pcm, NULL, N);
        CHECK(energy(pcm, N) > 0);
        for (int i = 0; i < N; ++i)
            CHECK(fabsf(pcm[i]) < 1.f);
        ps_fans_destroy(f);
    }

    /* Fully populated paired CPU and PSU with one case fan. */
    const char *all[] = { "p-22a", "eg365p-ve-max", "panaflo-fba12g12l1a" };
    ps_fans *five = ps_fans_create_models(RATE, "desktop", 4500, 3000, 1700, all);
    CHECK(five);
    ps_fans_render(five, NULL, NULL, 4 * RATE);
    memset(pcm, 0, sizeof(pcm));
    ps_fans_render(five, pcm, NULL, N);
    CHECK(energy(pcm, N) > 0);
    for (int i = 0; i < N; ++i)
        CHECK(fabsf(pcm[i]) < 1.f);
    ps_fans_destroy(five);

    /* Report throughput without a machine-dependent pass threshold. */
    ps_fans *f = ps_fans_create(RATE, "desktop", 4500, 2400, 1600);
    CHECK(f);
    clock_t start = clock();
    for (int i = 0; i < 240; ++i) {
        memset(pcm, 0, sizeof(pcm));
        memset(load, 0, sizeof(load));
        ps_fans_control(f, (float)N / RATE, 1.f, 0, NULL);
        ps_fans_render(f, pcm, load, N);
    }
    printf("Three fans at 48 kHz, dry desktop, 60 s rendered in %.3f s\n",
           (double)(clock()-start) / CLOCKS_PER_SEC);
    ps_fans_destroy(f);
    return 0;
}
