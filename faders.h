#ifndef FADERS_H
#define FADERS_H
#include <stdint.h>
#include <wchar.h>

enum Fader { LEFT_TEMPO, RIGHT_TEMPO, LEFT_VOLUME, RIGHT_VOLUME, CROSS, FADER_COUNT };
typedef struct {
    const wchar_t *label, *key;
    unsigned inputCC, outputCC;
    int inverted, centered;
} Route;

static const Route routes[FADER_COUNT] = {{L"Left tempo", L"LeftTempo", 13, 117, 1, 1},
                                          {L"Right tempo", L"RightTempo", 14, 118, 1, 1},
                                          {L"Left volume / gain", L"LeftVolume", 22, 114, 0, 0},
                                          {L"Right volume / gain", L"RightVolume", 7, 115, 0, 0},
                                          {L"Crossfader", L"Crossfader", 10, 116, 1, 1}};

// Normalize the physical direction once. Smaller values mean slower tempo,
// lower volume or further left. Uncalibrated controls retain the full range.
static int normalized(int id, int raw) { return routes[id].inverted ? 127 - raw : raw; }
static int identify(unsigned msg) {
    if ((msg & 255) != 0xb0 || ((msg >> 16) & 255) > 127)
        return -1;
    for (int i = 0; i < FADER_COUNT; ++i)
        if (((msg >> 8) & 255) == routes[i].inputCC)
            return i;
    return -1;
}

typedef struct {
    int minValue, low, high, maxValue;
} Curve;
#define LINEAR ((Curve){0, 0, 0, 127})
static unsigned packCurve(Curve c) {
    return (unsigned)c.minValue | ((unsigned)c.low << 8) | ((unsigned)c.high << 16) |
           ((unsigned)c.maxValue << 24);
}
static int unpackCurve(int id, unsigned word, Curve *result) {
    Curve c = {(int)(word & 255), (int)((word >> 8) & 255), (int)((word >> 16) & 255),
               (int)(word >> 24)};
    if (c.minValue > 31 || c.maxValue < 96 || c.maxValue > 127)
        return 0;
    if (routes[id].centered) {
        if (c.low < c.minValue + 6 || c.high > c.maxValue - 6 || c.high - c.low < 4 ||
            c.high - c.low > 7)
            return 0;
    } else if (c.low || c.high)
        return 0;
    *result = c;
    return 1;
}
static int scale(int v, int span, int range) { return (v * range + span / 2) / span; }
static unsigned corrected(int id, int raw, Curve c) {
    int v = normalized(id, raw), out;
    if (v <= c.minValue)
        out = 0;
    else if (v >= c.maxValue)
        out = 127;
    else if (!c.low)
        out = scale(v - c.minValue, c.maxValue - c.minValue, 127);
    else if (v < c.low)
        out = scale(v - c.minValue, c.low - 1 - c.minValue, 63);
    else if (v > c.high)
        out = 127 - scale(c.maxValue - v, c.maxValue - c.high - 1, 62);
    else
        out = 64;
    return 0xb0u | (routes[id].outputCC << 8) | ((unsigned)out << 16);
}

enum Step { IDLE, FIRST_END, FIRST_CENTER, SECOND_END, SECOND_CENTER };
enum { HOLD_MS = 1500 };
typedef struct {
    enum Step step;
    int id, first, anchor, latest;
    uint64_t since;
    Curve pending;
} Calibration;

static void startCalibration(Calibration *c, int id) {
    *c = (Calibration){.step = FIRST_END, .id = id, .anchor = -1, .latest = -1, .pending = LINEAR};
}

// A stationary MIDI control may send no packets at all. Time the hold after
// movement, allowing one count of jitter around a fixed anchor.
static void sample(Calibration *c, int id, int raw, uint64_t now) {
    if (c->step == IDLE || id != c->id || raw < 0 || raw > 127)
        return;
    c->latest = raw;
    int v = normalized(id, raw);
    int valid;
    switch (c->step) {
    case FIRST_END:
        valid = routes[id].centered ? v <= 31 : v >= 96;
        break;
    case SECOND_END:
        valid = routes[id].centered ? v >= 96 : v <= 31;
        break;
    default:
        valid = v >= c->pending.minValue + 8 && v <= c->pending.maxValue - 8;
        break;
    }
    if (!valid)
        c->anchor = -1;
    else if (c->anchor < 0 || v < c->anchor - 1 || v > c->anchor + 1) {
        c->anchor = v;
        c->since = now;
    }
}

enum Result { PENDING, MISMATCH, COMPLETE };
static enum Result pollCalibration(Calibration *c, uint64_t now, Curve *result) {
    if (c->step == IDLE || c->anchor < 0 || now - c->since < HOLD_MS)
        return PENDING;
    int id = c->id, v = normalized(id, c->latest);
    c->anchor = -1;
    switch (c->step) {
    case FIRST_END:
        if (routes[id].centered) {
            c->pending.minValue = v;
            c->step = FIRST_CENTER;
        } else {
            c->pending.maxValue = v;
            c->step = SECOND_END;
        }
        return PENDING;
    case FIRST_CENTER:
        c->first = v;
        c->step = SECOND_END;
        return PENDING;
    case SECOND_END:
        if (routes[id].centered) {
            c->pending.maxValue = v;
            c->step = SECOND_CENTER;
            return PENDING;
        }
        c->pending.minValue = v;
        break;
    case SECOND_CENTER:
        c->pending.low = (c->first < v ? c->first : v) - 2;
        c->pending.high = (c->first > v ? c->first : v) + 2;
        break;
    default:
        return PENDING;
    }
    if (!unpackCurve(id, packCurve(c->pending), result)) {
        startCalibration(c, id);
        return MISMATCH;
    }
    c->step = IDLE;
    return COMPLETE;
}
#endif
