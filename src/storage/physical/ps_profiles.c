/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ps_profiles.h"
#include "ps_audio.h"
#include <stddef.h>
#include <string.h>

/* ST3120A estimates exclude the open ST3144A excerpt. */
static const ps_pivot st3120a_pivot = {
    {1131,1310,2390}, {5.4,4.0,3.0}, {.037,-.020,-.064}, .016, .96
};
static const ps_pivot bigfoot_pivot = {
    {952,1375,2555}, {10,7,5}, {.045,-.082,.057}, .032, .63
};
static const ps_pivot st314220a_pivot = {
    {503,1209,1475}, {9,7,4}, {.027,-.068,.055}, .032, .69
};

/* Fit targets are listed in era-profiles.md. Frequencies are rounded, gains
 * and damping are model coefficients. No PCM, FFT bins or IRs are embedded.
 * Idle orders follow physical phase. Fixed modes react to every force. */
static const ps_voice voices[] = {
    [PS_PROFILE_EPSON_SD800 - 1] = { "epson-sd800", { PS_FLOPPY_35,300,.0052,.035,
      {194,327,655,992,1298,1631,2650,3950,445,1469,2150,8150},
      {.24,.68,.39,.69,-.61,.62,1.08,.96,.53,.65,-.87,1.4},
      {10,6,6,6.9,5.2,3.8,2.4,1.6,4.4,6,2.6,.6},
      {39,50,78,115,155,206},{.00255,.00130,.00086,.00090,.00095,.00123},
      .17,.88,.74,.92,0,0 }, .compliant_guide = 1 },
    [PS_PROFILE_ALPS_DF354 - 1] = { "alps-df354", { PS_FLOPPY_35,300,.0065,.0055,
      {194,394,585,808,982,1373,1754,2148,767,868,1168,3680},
      {.68,-.58,.91,1.14,-.58,.95,.56,-.44,.37,.45,-.43,.26},
      {12,7,5.5,9,5,5.5,4,3,7,6,6,2.5},
      {48,98,144,165,192,287},{.00108,.00058,.00073,.00012,.0011,.00038},
      .042,.24,.70,.33,1,0 } },
    [PS_PROFILE_EPSON_SD700 - 1] = { "epson-sd700", { PS_FLOPPY_525,360,.0066,.042,
      {162,326,654,972,1305,1960,2120,2438,440,1144,1464,4680},
      {.49,-.64,1,.47,-1.2,.88,.70,-.82,.35,1.02,-.48,.76},
      {13,9,7,6,6,4,3,2,7,6,5,1.7},
      {32,55,76,108,151,192},{.003,.002,.001,.002,.001,.001},
      .37,.45,.84,.72,0,0 }, .compliant_guide = 1 },
    [PS_PROFILE_SEAGATE_ST3120A - 1] = { "seagate-st3120a", { PS_HDD,3211,.098,.005,
      {979,1135,2333,2590,3400,3106,3886,4177,2772,3891,4003,2658},
      {.76,-1.05,.74,1.15,1.14,.72,.68,.67,.45,.61,.45,.48},
      {18,12,8,7,9,8,5,4,6,5,4,4},
      {1,29,44,48,64,78},{.0034,.0012,.0017,.002,.002,.0012},
      .065,.39,.85,.58,0,0 }, .low_spindle = .24, .pivot = &st3120a_pivot },
    [PS_PROFILE_MINISCRIBE_8425 - 1] = { "miniscribe-8425", { PS_ST506,3600,.028,.022,
      {773,955,1523,1680,2501,2836,3068,3401,1440,1620,1919,3117},
      {1,-.66,.68,1.3,-1.1,1,.77,.53,.7,.62,-.51,.45},
      {20,12,10,9,8,7,5,4,7,8,4,5},
      {13,24,26,27,28,47},{.005,.002,.003,.0035,.009,.003},
      .16,.52,.68,.74,0,0, .mfm_controller = PS_MFM_M8425 } },
    [PS_PROFILE_QUANTUM_BIGFOOT - 1] = { "quantum-bigfoot", { PS_HDD,3600,.107,.010,
      {186,410,952,1710,2555,3149,3890,4373,3664,4019,4147,4409},
      {1,.9,.93,.9,.7,.7,.6,.51,.5,.5,.5,.42},
      {25,21,15,12,8,6,4,3,7,6,5,5},
      {1,43,52,64,69,73},{.024,.0006,.0009,.00085,.0012,.0017},
      .24,.34,1,.9,0,0 }, .pivot = &bigfoot_pivot },
    [PS_PROFILE_PANASONIC_JU475 - 1] = { "panasonic-ju475", { PS_FLOPPY_525,300,.0075,.009,
      {163,327,493,648,821,1091,1310,2205,450,735,976,2930},
      {1.12,-.48,.76,.50,-.77,.5,.61,-.58,.44,.61,.43,.55},
      {18,12,9,7,6,6,4,3,7,6,4,2},
      {33,65,80,100,130,165},{.0038,.001,.002,.003,.0026,.0013},
      .41,.43,.74,.72,0,0 }, .step_path = .17 },
    [PS_PROFILE_SEAGATE_ST314220A - 1] = { "seagate-st314220a", { PS_HDD,7200,.147,.006,
      {478,503,1209,1392,1475,3490,3940,8642,934,1310,2850,5070},
      {.84,-.51,1.1,.7,.52,.7,.52,.8,.44,.44,.52,.41},
      {17,14,9,8,7,6,5,3,14,7,6,4},
      {1,4,12,29,33,72},{.008,.0018,.003,.004,.0015,.0029},
      .48,.7,1,.77,0,0 }, .pivot = &st314220a_pivot },
    /* ST-225 recording. The 20th order sweeps through the cover modes
     * on run-up. The non-integer orders come from the rolling contacts. */
    [PS_PROFILE_SEAGATE_ST225 - 1] = { "seagate-st225", { PS_ST506,3600,.019,.021,
      {585,1129,795,1060,2625,3500,2375,1425,638,858,2400,2973},
      {1.6,-.75,.6,.51,-.72,.68,.71,.44,.33,.34,-.35,.24},
      {16,13,9,7,6,6,5,4,9,7,4,4},
      {1,4,8,16,20,28},{0,.005,.0025,.0012,.0038,.0011},
      .19,.58,.55,.72,0,0, .single_hall = 1, .self_bias = 1, .mfm_controller = PS_MFM_ST225 }, .fitted_seat = 1 },
    /* Documented ST-506 timing. Housing and motor acoustics estimated
     * from the full-height family, not a transfer measurement. */
    [PS_PROFILE_SEAGATE_ST506_EARLY - 1] = { "seagate-st506-early", { PS_ST506,3600,.010,.009,
      {117,263,586,812,1110,1748,2560,3470,472,1450,2090,4330},
      {1.2,-.68,1.3,.74,-.88,.84,.83,-.69,.55,.58,-.52,.49},
      {26,19,12,10,9,8,7,5,12,7,6,4},
      {1,4,13,18,40,58},{.017,.003,.004,.004,.003,.002},
      .39,.80,.36,.63,0,1, .single_hall = 1 } },
    /* Playback-derived peaks. 60 Hz ambient components are ambiguous. */
    [PS_PROFILE_SEAGATE_ST506 - 1] = { "seagate-st506", { PS_ST506,3582,.012,.003,
      {126,510,635,886,1080,1650,2420,3300,460,1520,1910,4180},
      {.31,.74,-1.05,.65,.59,-.84,.49,.5,.53,-.42,.51,.45},
      {15,6,9,7,8,7,6,4,9,5,7,4},
      {1,2,4,8,12,16},{.002,.0008,.0018,.0006,.0007,.0015},
      .10,.82,.036,.13,0,1, .single_hall = 1 } },
    [PS_PROFILE_MINISCRIBE_35_1988 - 1] = { "miniscribe-35-1988", { PS_ST506,3600,.022,.011,
      {228,293,391,456,717,1043,2084,2318,316,481,643,2037},
      {1.32,-1.34,1.48,-.80,.52,.39,.66,.54,.42,-.45,.42,.49},
      {27,33,26,17,12,10,11,7,12,11,9,8},
      {1,4,8,13,35,39},{.0021,.0046,.0019,.001,.001,.0008},
      .071,.24,.135,.26,0,0 } },
    /* 8425SA, private recording. Use the quiet 14-21 s plateau for
     * shaft orders. Exclude the much louder 4-14 s activity. */
    [PS_PROFILE_MINISCRIBE_8425SA - 1] = { "miniscribe-8425sa", { PS_ST506,3600,.032,.019,
      {121,294,617,721,1112,1200,1260,1440,1680,1870,2190,3080},
      {1.1,-.38,.67,-.53,.61,.48,-.41,.57,.67,-.32,.37,.31},
      {18,12,9,10,9,7,6,6,7,5,4,3},
      {2,12,20,21,24,28},{.0036,.0039,.0047,.0041,.0036,.0056},
      .14,.33,.68,.59,0,0 } },
    /* MFM family estimates. Frequencies are package modes and spindle
     * orders, independent of the drive-side instruction stream. */
    [PS_PROFILE_SEAGATE_ST412 - 1] = { "seagate-st412", { PS_ST506,3600,.013,.004,
      {128,508,645,906,1100,1640,2460,3280,481,1490,1980,4170},
      {.48,.78,-.91,.73,.60,-.81,.55,.49,.5,-.4,.51,.46},
      {19,8,11,8,8,7,6,5,11,6,8,4},
      {1,2,4,8,12,16},{.003,.001,.002,.001,.001,.0014},
      .16,.76,.14,.27,0,0, .mfm_controller = PS_MFM_ST412 } },
    [PS_PROFILE_SEAGATE_ST251 - 1] = { "seagate-st251", { PS_ST506,3600,.018,.014,
      {505,950,840,1150,2400,3330,2210,1560,680,952,2260,2820},
      {1.12,-.71,.75,.66,-.74,.61,.72,.44,.33,.42,-.45,.31},
      {17,12,8,9,6,6,5,4,10,7,6,4},
      {1,18,13,56,40,44},{.012,.003,.004,.002,.003,.002},
      .18,.46,.39,.57,0,0, .mfm_controller = PS_MFM_ST251 } },
    [PS_PROFILE_MINISCRIBE_4020 - 1] = { "miniscribe-4020", { PS_ST506,3600,.016,.009,
      {158,418,696,891,1193,1667,2120,3125,536,1324,1912,3960},
      {.53,.81,-.86,.63,.54,-.74,.56,.52,.33,-.46,.57,.48},
      {18,10,9,8,7,6,5,6,8,6,7,4},
      {1,4,8,12,18,36},{.008,.003,.0022,.0035,.0029,.002},
      .21,.61,.32,.49,0,0, .mfm_controller = PS_MFM_M4020 } },
    /* Optical mechanisms retain their medium's acoustic body. These
     * IDs select the loader or spindle controller independently. */
    [PS_PROFILE_CD_QUICKTRAY - 1] = { "cd-quicktray", { .kind=PS_CD, .rpm=480 } },
    [PS_PROFILE_DVD_QUICKTRAY - 1] = { "dvd-quicktray", { .kind=PS_DVD, .rpm=1389 } },
    [PS_PROFILE_CD_SLIM - 1] = { "cd-slim", { .kind=PS_CD, .rpm=480 } },
    [PS_PROFILE_DVD_SLIM - 1] = { "dvd-slim", { .kind=PS_DVD, .rpm=1389 } }
};
/* One Hall channel switches the two windings at both signal edges.
 * The ST-225 changes the connection, not the angular spacing (OEM
 * manual rev F, 8.2). This is independent of the homing algorithm. */
int ps_single_hall(const ps_voice *v)
{
    return v && v->spec.single_hall;
}
const ps_voice *ps_voice_get(uint32_t id)
{
    return id && id <= sizeof(voices)/sizeof(*voices) ? &voices[id-1] : NULL;
}
const char *ps_profile_name(uint32_t id)
{
    const ps_voice *v=ps_voice_get(id);
    return v ? v->id : NULL;
}
int ps_profile_config(ps_config *c, const char *name, uint32_t rate)
{
    if (!name || !c) return 0;
    for (unsigned i=1; ps_voice_get(i); ++i) {
        const ps_voice *v=ps_voice_get(i);
        if (strcmp(v->id,name)) continue;
        if (!ps_defaults(c,v->spec.kind,rate)) return 0;
        c->profile=i;
        c->nominal_rpm=v->spec.rpm;
        if (v->spec.index_recal) {
            c->track_pitch_mm=25.4/255;
            c->inner_mm=c->outer_mm-152*c->track_pitch_mm;
            c->motor_exposure=1; c->max_velocity=94;
            if (i == PS_PROFILE_SEAGATE_ST506) {
                /* Inferred equivalent geometry. See motor-reference.md. */
                c->wind_gain=.24;
                c->balls=6; c->ball_ratio=.27944; c->contact_angle=.191;
                c->inertia=6.1e-4;
            } else c->inertia=2.75e-4;
        } else if (i == PS_PROFILE_EPSON_SD700) {
            c->track_pitch_mm=25.4/96;
            c->inner_mm=c->outer_mm-79*c->track_pitch_mm;
        } else if (i == PS_PROFILE_SEAGATE_ST225) {
            c->outer_mm=57; c->track_pitch_mm=25.4/588;
            c->inner_mm=c->outer_mm-614*c->track_pitch_mm;
            c->max_current=2.2;
            /* Equivalent two-disk pack, hub and spindle windings fitted
             * to the measured shaft ramp and the OEM START/RUN crossover. */
            c->motor_exposure=.54; c->max_velocity=420; c->inertia=5.0e-4;
            c->torque_constant=.011; c->winding_r=3.15; c->winding_l=.0016;
            c->pole_pairs=2; c->wind_gain=.40;
            /* Effective inner-race passage order ~3.515 per revolution.
             * The actual bearing dimensions are unknown. */
            c->balls=6; c->ball_ratio=.174; c->contact_angle=.16;
        } else if (i == PS_PROFILE_SEAGATE_ST412) {
            c->track_pitch_mm=25.4/345;
            c->inner_mm=c->outer_mm-305*c->track_pitch_mm;
            c->motor_exposure=.88; c->wind_gain=.32;
            c->max_velocity=260; c->inertia=5.8e-4;
        } else if (i == PS_PROFILE_SEAGATE_ST251) {
            c->track_pitch_mm=25.4/777;
            c->max_current=2;
            c->inner_mm=c->outer_mm-819*c->track_pitch_mm;
            c->motor_exposure=.37; c->max_velocity=665; c->inertia=2.1e-4;
        } else if (i == PS_PROFILE_MINISCRIBE_4020) {
            c->track_pitch_mm=25.4/588;
            c->inner_mm=c->outer_mm-479*c->track_pitch_mm;
            c->motor_exposure=.66; c->max_velocity=240; c->inertia=4.2e-4;
            c->max_current=3.5;
        } else if (i == PS_PROFILE_SEAGATE_ST314220A) {
            c->inertia=1.19e-4; c->max_velocity=1490;
        } else if (i == PS_PROFILE_MINISCRIBE_35_1988) {
            /* Geometry proxy. The recording identifies a form factor. */
            c->inner_mm=20; c->outer_mm=46; c->track_pitch_mm=26./614;
            c->motor_exposure=.23; c->max_velocity=230; c->inertia=7.6e-5;
        } else if (i == PS_PROFILE_MINISCRIBE_8425SA) {
            /* Equivalent winding, inertia and load. Back EMF limits
             * the available acceleration long before speed capture. */
            c->inner_mm=20; c->outer_mm=46; c->track_pitch_mm=26./614;
            c->motor_exposure=.20; c->max_velocity=370; c->inertia=9.3e-5;
            c->max_current=.68; c->torque_constant=.020; c->winding_r=16;
            c->wind_gain=.53;
        } else if (i == PS_PROFILE_MINISCRIBE_8425) {
            c->outer_mm=44; c->track_pitch_mm=25.4/804;
            c->inner_mm=c->outer_mm-614*c->track_pitch_mm;
            c->motor_exposure=.35; c->max_velocity=370; c->inertia=6.9e-5;
            c->max_current=2;
        } else if (i == PS_PROFILE_SEAGATE_ST3120A) {
            c->inertia=8.9e-5; c->max_velocity=1100; c->imbalance=.08;
        } else if (i == PS_PROFILE_QUANTUM_BIGFOOT) {
            c->inertia=1.38e-4; c->outer_mm=64; c->inner_mm=26; c->max_velocity=1200;
        }
        return 1;
    }
    return 0;
}

int ps_profile_voice(const char *name, ps_voice_spec *out)
{
    static const struct { const char *name; uint32_t kind; } generics[] = {
        {"generic-floppy-35", PS_FLOPPY_35}, {"generic-floppy-525", PS_FLOPPY_525},
        {"generic-hdd", PS_HDD}, {"generic-st506", PS_ST506},
        {"generic-zip", PS_ZIP}, {"generic-mo", PS_MO},
        {"generic-cd", PS_CD}, {"generic-dvd", PS_DVD}
    };
    if (!name || !out) return 0;
    for (size_t i = 0; i < sizeof(generics)/sizeof(*generics); i++) {
        if (!strcmp(name, generics[i].name))
            return ps_audio_default_voice(generics[i].kind, out);
    }
    for (unsigned i = 1; ps_voice_get(i); ++i) {
        const ps_voice *v = ps_voice_get(i);
        if (strcmp(v->id, name)) continue;
        if (v->spec.hz[0] > 0) {
            *out = v->spec;
        } else {
            /* Optical loader profiles inherit the medium's voice. */
            if (!ps_audio_default_voice(v->spec.kind, out))
                return 0;
            out->rpm = v->spec.rpm;
            out->quick_tray = ps_profile_is_quicktray(i);
            out->slim_start = ps_profile_is_slim(i);
        }
        return 1;
    }
    return 0;
}
