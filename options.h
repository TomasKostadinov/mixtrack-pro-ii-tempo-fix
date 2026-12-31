#ifndef MIXTRACK_OPTIONS
#define MIXTRACK_OPTIONS
#include <wchar.h>
#include <string.h>
#define MAX_DEV 1024
#define HW_ID L"v15e4p004b"
#define NAME L"Mixtrack Fader Fix"
typedef struct {
    wchar_t enabled[MAX_DEV], disabled[MAX_DEV], name[256];
    unsigned kind, dirty;
} Options;
static int validDevices(const wchar_t *s) {
    for (; *s; s += 10) {
        if (*s != L'v' || wcslen(s) < 10 || s[5] != L'p')
            return 0;
        for (int i = 1; i < 10; i++)
            if (i != 5 && (!wcschr(L"0123456789abcdef", s[i])))
                return 0;
    }
    return 1;
}
enum Plan { MANUAL, CURRENT, APPLY };
static enum Plan plan(const Options *o, Options *next) {
    if (o->dirty || o->kind > 1 || !validDevices(o->enabled) || !validDevices(o->disabled))
        return MANUAL;
    if ((o->name[0] && (wcscmp(o->name, NAME) || o->kind != 1)) || (!o->name[0] && o->kind != 0))
        return MANUAL;
    const wchar_t *existing = wcsstr(o->enabled, HW_ID);
    if (existing && (wcsstr(existing + 10, HW_ID) || wcsstr(o->disabled, HW_ID)))
        return MANUAL;
    if (wcsstr(o->disabled, L"v0000p0000"))
        return MANUAL;
    *next = *o;
    wchar_t *old = wcsstr(next->disabled, HW_ID);
    if (old) {
        memmove(old, old + 10, (wcslen(old + 10) + 1) * sizeof(*old));
        if (wcsstr(next->disabled, HW_ID))
            return MANUAL;
    }
    if (!wcsstr(next->enabled, HW_ID)) {
        size_t used = wcslen(next->enabled);
        if (used + 10 >= MAX_DEV)
            return MANUAL;
        memcpy(next->enabled + used, HW_ID, sizeof HW_ID);
    }
    memcpy(next->name, NAME, sizeof NAME);
    next->kind = 1;
    return !old && wcsstr(o->enabled, HW_ID) && !wcscmp(o->name, NAME) && o->kind == 1 ? CURRENT
                                                                                       : APPLY;
}
#endif
