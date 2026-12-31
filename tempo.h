#ifndef TEMPO_H
#define TEMPO_H

// At the center detent the tested fader reported 78 or 79.
// Adjust these inclusive bounds to cover the readings from your controller.
enum { CENTER_LOW = 76, CENTER_HIGH = 81 };
_Static_assert(CENTER_LOW >= 2 && CENTER_LOW <= CENTER_HIGH && CENTER_HIGH <= 125,
               "Leave room on both sides of the center band");

static int corrected(unsigned int message) {
    // WinMM packs status, controller and value into consecutive bytes.
    if ((message & 0xffffu) != 0x0db0u)
        return -1; // Channel 1, CC 13
    const int v = (message >> 16) & 255;
    if (v > 127)
        return -1;

    // The top sends 127 and Serato expects 0. Scale each side separately
    // with integer rounding, reserving 64 exclusively for the center.
    int out = 64;
    if (v < CENTER_LOW) {
        const int span = CENTER_LOW - 1;
        out = 127 - (v * 62 + span / 2) / span;
    } else if (v > CENTER_HIGH) {
        const int span = 126 - CENTER_HIGH;
        out = ((127 - v) * 63 + span / 2) / span;
    }
    return 0x75b0 | (out << 16); // Channel 1, CC 117
}
#endif
