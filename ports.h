#ifndef PORTS_H
#define PORTS_H
#include <wchar.h>
static int isMixtrack(const wchar_t *s) {
    wchar_t model[64] = {0};
    int n = 0;
    for (; *s && n < 63; ++s) {
        wchar_t c = *s;
        if (c >= L'A' && c <= L'Z')
            c += L'a' - L'A';
        if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9'))
            model[n++] = c;
    }
    const wchar_t *p = wcsstr(model, L"mixtrackpro");
    if (!p)
        return 0;
    p += 11;
    if (*p == L'2')
        p++;
    else if (*p == L'i' && p[1] == L'i')
        p += 2;
    else
        return 0;
    return !*p || !wcscmp(p, L"midi") || !wcscmp(p, L"midiin") || !wcscmp(p, L"1") ||
           !wcscmp(p, L"port1");
}
enum PortStatus { NONE, AMBIGUOUS, MISSING_LINK, READY };
typedef struct {
    int numMix, numSend, numLoop, numReceive, inputSend;
    unsigned mix, send, loop, receive;
} Ports;
static enum PortStatus statusFor(Ports ports) {
    if (!ports.numMix)
        return NONE;
    if (ports.numMix > 1 || ports.numSend > 1 || ports.numLoop > 1 || ports.numReceive > 1 ||
        ports.inputSend > 1)
        return AMBIGUOUS;
    return ports.numReceive && (ports.numSend || (!ports.inputSend && ports.numLoop))
               ? READY
               : MISSING_LINK;
}
#endif
