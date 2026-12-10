/* SPDX-License-Identifier: BSD-2-Clause
 * Galaxy S10e (MAX77705) thermistors and charge permission, the same arithmetic and limits as the iOS port's
 * B2LBatteryTemp.h (KYordan/ios-s10e, tested by its tests/test_battery_temp.py), with kernel-C types.
 *
 * Tables: the S10e DTB node /battery: battery,temp_table_adc (battery, ADC channel 4), battery,chg_temp_table_adc
 * (charger, channel 3), battery,usb_temp_table_adc (USB port, channel 1); temp_table_data 90.0 C down to -20.0 C in
 * 5 C steps (the ADC value rises as the NTC cools).
 *
 * Charge permission (0.1 C, with hysteresis): charging is allowed only while every reading is known and inside
 *   battery   stop >= 45.0, again <= 42.0      battery   stop <= 5.0, again >= 7.0
 *   charger   stop >= 55.0, again <= 50.0      (from 46.0 until 44.0 the raised input is 1000 mA, as Samsung)
 *   USB port  stop >= 50.0, again <= 45.0
 * Readings of 85 C or more, or below -20 C (a short, an open thermistor, a failed conversion) are unknown: no charge.
 */
#ifndef MAX77705_TEMP_H
#define MAX77705_TEMP_H

#define B2L_TEMP_UNKNOWN   (-32768)
#define B2L_TEMP_TOP       900
#define B2L_TEMP_STEPS     23

static const unsigned short b2l_temp_bat_adc[B2L_TEMP_STEPS] = { 0x130, 0x165, 0x19e, 0x1d4, 0x231, 0x289, 0x2ed, 0x368,
    0x3ff, 0x49f, 0x554, 0x618, 0x6eb, 0x7cf, 0x8af, 0x998, 0xa7d, 0xb5a, 0xc1f, 0xcd2, 0xd64, 0xde3, 0xe4e };
static const unsigned short b2l_temp_chg_adc[B2L_TEMP_STEPS] = { 0xff, 0x138, 0x171, 0x19a, 0x206, 0x260, 0x2c6, 0x342,
    0x3d9, 0x47c, 0x532, 0x5f8, 0x6ca, 0x7b3, 0x898, 0x97d, 0xa64, 0xb3f, 0xc0f, 0xcb8, 0xd50, 0xdcd, 0xe37 };
/* (the DTB's first USB entry, 0x171, is above its second; entry 0 is never used) */
static const unsigned short b2l_temp_usb_adc[B2L_TEMP_STEPS] = { 0x171, 0x144, 0x180, 0x1bf, 0x219, 0x276, 0x2e2, 0x35e,
    0x3fa, 0x49d, 0x552, 0x615, 0x6e7, 0x7c3, 0x89c, 0x976, 0xa4d, 0xb1c, 0xbd0, 0xc72, 0xcf8, 0xd67, 0xdc9 };

/* 12-bit ADC value -> 0.1 C, linear between the 5 C entries from 85 C (entry 1) to -20 C; else B2L_TEMP_UNKNOWN. */
static __inline int
b2l_temp_from_adc(int raw, const unsigned short *t)
{
    int i;
    if (raw < 0 || raw > 0xfff || raw < t[1]) {
        return B2L_TEMP_UNKNOWN;
    }
    for (i = 2; i < B2L_TEMP_STEPS; i++) {
        if (raw <= t[i]) {
            int lo = t[i - 1], hi = t[i];
            return B2L_TEMP_TOP - 50 * (i - 1) - 50 * (raw - lo) / (hi - lo);
        }
    }
    return B2L_TEMP_UNKNOWN;
}

struct b2l_charge_gate {
    int allowed;                        /* 1: the last decision allowed charging */
    const char *why;                    /* why not, while not allowed */
    int chg_hot;                        /* charger >= 46 C (until <= 44 C): raised input lowered, as Samsung */
};

/* One decision from three readings (0.1 C). Once stopped, every limit must be back on its "again" side. */
static __inline int
b2l_charge_allowed(struct b2l_charge_gate *g, int bat, int chg, int usb)
{
    if (bat == B2L_TEMP_UNKNOWN || chg == B2L_TEMP_UNKNOWN || usb == B2L_TEMP_UNKNOWN) {
        g->allowed = 0;
        g->why = "a thermistor reads nothing usable";
        return 0;
    }
    g->chg_hot = g->chg_hot ? chg > 440 : chg >= 460;
    if (g->allowed) {
        g->why = bat >= 450 ? "battery at 45 C" : bat <= 50 ? "battery at 5 C" : chg >= 550 ? "charger at 55 C" :
            usb >= 500 ? "USB port at 50 C" : "";
    } else {
        g->why = bat > 420 ? "battery above 42 C" : bat < 70 ? "battery below 7 C" : chg > 500 ? "charger above 50 C" :
            usb > 450 ? "USB port above 45 C" : "";
    }
    g->allowed = !g->why[0];
    return g->allowed;
}

/* Input and charge current (mA) for a cable, 0 = S-Boot's own values (CNFG_09 0x0f, CNFG_02 CC 9 = 450 mA).
 * bc = the MAX77705 USB-C firmware's BC_STATUS (I2C 0x25, reg 0x08): bit 7 VBUS, bits 1:0 BC1.2 type 0 none,
 * 1 USB host (SDP), 2 charging host (CDP), 3 wall charger (DCP). 1500 in / 1000 charge from a CDP or DCP with the
 * battery at 15..41 C (Samsung's S10e DTB: 1800 / 2100). */
#define B2L_CHG_IN_MA      1500
#define B2L_CHG_IN_HOT_MA  1000
#define B2L_CHG_CC_MA      1000
static __inline void
b2l_charge_limits(unsigned bc, int bat, int allowed, int chg_hot, unsigned *in_ma, unsigned *cc_ma)
{
    unsigned type = bc & 3u;
    *in_ma = *cc_ma = 0;
    if (!allowed || !(bc & 0x80u) || (type != 2 && type != 3) || bat == B2L_TEMP_UNKNOWN || bat < 150 || bat > 410) {
        return;
    }
    *in_ma = chg_hot ? B2L_CHG_IN_HOT_MA : B2L_CHG_IN_MA;
    *cc_ma = B2L_CHG_CC_MA;
}

/* Samsung's max77705_set_input_current / _set_charge_current encodings, other bits kept */
static __inline unsigned char
b2l_chg_cnfg09(unsigned char old, unsigned in_ma)
{
    return (unsigned char)((old & 0x80u) | ((in_ma / 25u - 1u) & 0x7fu));
}
static __inline unsigned char
b2l_chg_cnfg02(unsigned char old, unsigned cc_ma)
{
    return (unsigned char)((old & 0xc0u) | ((cc_ma / 50u) & 0x3fu));
}
#endif
