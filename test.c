#include "faders.h"
#include <assert.h>
#include <stdio.h>

static uint64_t clockMs;
static enum Result hold(Calibration *cal, int raw, Curve *out) {
    sample(cal, cal->id, raw, clockMs);
    assert(pollCalibration(cal, clockMs + HOLD_MS - 1, out) == PENDING);
    clockMs += HOLD_MS;
    return pollCalibration(cal, clockMs, out);
}

static void checkCurve(int id, Curve curve) {
    Curve loaded;
    assert(unpackCurve(id, packCurve(curve), &loaded));
    assert(packCurve(loaded) == packCurve(curve));
    int previous = -1;
    for (int v = 0; v <= 127; v++) {
        int raw = normalized(id, v);
        unsigned msg = corrected(id, raw, loaded);
        assert((msg & 65535) == (0xb0u | (routes[id].outputCC << 8)));
        assert(identify(msg) == -1);
        int value = msg >> 16;
        assert(value >= previous && value <= 127);
        if (v <= curve.minValue)
            assert(value == 0);
        if (v >= curve.maxValue)
            assert(value == 127);
        if (curve.low)
            assert((value == 64) == (v >= curve.low && v <= curve.high));
        previous = value;
    }
}

int main(void) {
    const unsigned input[] = {13, 14, 22, 7, 10}, output[] = {117, 118, 114, 115, 116};
    Calibration cal;
    Curve out = LINEAR;
    for (int id = 0; id < FADER_COUNT; ++id) {
        assert(routes[id].inputCC == input[id] && routes[id].outputCC == output[id]);
        for (int raw = 0; raw < 128; ++raw) {
            unsigned msg = 0xb0u | (input[id] << 8) | ((unsigned)raw << 16);
            assert(identify(msg) == id && identify(msg | 1) == -1 &&
                   identify(msg | 0x800000) == -1);
            assert((int)(corrected(id, raw, LINEAR) >> 16) == normalized(id, raw));
        }
        assert(!unpackCurve(id, 0xffffffffu, &out) && !unpackCurve(id, 0, &out));
        startCalibration(&cal, id);
        sample(&cal, (id + 1) % FADER_COUNT, 127, clockMs);
        assert(cal.latest == -1 && pollCalibration(&cal, clockMs + 5000, &out) == PENDING);
        assert(hold(&cal, 63, &out) == PENDING && cal.step == FIRST_END);
        assert(hold(&cal, 124, &out) == PENDING);
        if (routes[id].centered) {
            int mid = id == LEFT_TEMPO ? 78 : id == RIGHT_TEMPO ? 48 : 65;
            assert(hold(&cal, mid, &out) == PENDING);
            assert(hold(&cal, 4, &out) == PENDING);
            assert(hold(&cal, mid + 1, &out) == COMPLETE);
            assert((corrected(id, mid, out) >> 16) == 64);
        } else {
            assert(hold(&cal, 4, &out) == COMPLETE);
            assert((corrected(id, 64, out) >> 16) == 64);
        }
        assert(cal.step == IDLE);
        checkCurve(id, out);
    }
    startCalibration(&cal, LEFT_TEMPO);
    assert(hold(&cal, 127, &out) == PENDING);
    sample(&cal, LEFT_TEMPO, 72, clockMs);
    clockMs += 1400;
    sample(&cal, LEFT_TEMPO, 78, clockMs);
    assert(pollCalibration(&cal, clockMs + 200, &out) == PENDING);
    assert(hold(&cal, 79, &out) == PENDING && cal.step == SECOND_END);
    assert(hold(&cal, 0, &out) == PENDING);
    assert(hold(&cal, 78, &out) == COMPLETE);
    checkCurve(LEFT_TEMPO, out);
    // Exact match with the original 76–81 correction across all 128 values.
    for (int v = 0; v < 128; v++) {
        int original = v < 76 ? 127 - (v * 62 + 37) / 75 : v > 81 ? ((127 - v) * 63 + 22) / 45 : 64;
        assert((int)(corrected(LEFT_TEMPO, v, out) >> 16) == original);
    }
    unsigned saved = packCurve(out);
    startCalibration(&cal, CROSS);
    assert(hold(&cal, 127, &out) == PENDING && hold(&cal, 77, &out) == PENDING);
    assert(hold(&cal, 0, &out) == PENDING && hold(&cal, 50, &out) == MISMATCH);
    assert(cal.step == FIRST_END && packCurve(out) == saved);
    puts("Five faders passed calibration, routing, range, jitter and mismatch checks.");
}
