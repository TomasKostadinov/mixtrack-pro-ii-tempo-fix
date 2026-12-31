#include "tempo.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    int previous = 127;
    for (unsigned v = 0; v <= 127; ++v) {
        int msg = corrected(0x0db0 | (v << 16));
        int value = msg >> 16;
        assert((msg & 0xffff) == 0x75b0);
        assert(value >= 0 && value <= previous);
        assert((value == 64) == (v >= CENTER_LOW && v <= CENTER_HIGH));
        previous = value;
        for (unsigned id = 0; id <= 0xffff; ++id)
            if (id != 0x0db0)
                assert(corrected(id | (v << 16)) == -1);
    }
    assert(corrected(0x7f0db0) == 0x0075b0);
    assert(corrected(0x000db0) == 0x7f75b0);
    assert(corrected(0x800db0) == -1);
    puts("All 128 fader values and MIDI filtering passed.");
}
