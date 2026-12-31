#ifndef MT_SETTINGS
#define MT_SETTINGS
#include "options.h"
#define APP_SETTINGS L"Software\\MixtrackFaderFix"
#define BACKUP APP_SETTINGS L"\\SeratoBackup"
// Recognize an existing installation without renaming or deleting its preset.
#define LEGACY_SETTINGS L"Software\\MixtrackMitte"
#define LEGACY_NAME L"Mixtrack Mitte"
#define ROOTKEY L"Software\\Serato"
#define KEYLEN 512
static int readValue(HKEY k, const WCHAR *n, DWORD what, void *buf, DWORD maxBytes) {
    DWORD size = maxBytes, type = 0;
    if (RegQueryValueExW(k, n, NULL, &type, buf, &size) != ERROR_SUCCESS || type != what)
        return 0;
    if (what == REG_DWORD)
        return size == 4;
    return size >= sizeof(WCHAR) && size % sizeof(WCHAR) == 0 &&
           ((WCHAR *)buf)[size / sizeof(WCHAR) - 1] == 0 &&
           (wcslen((WCHAR *)buf) + 1) * sizeof(WCHAR) == size;
}
#define READ(k, o, f, s, t) readValue(k, L##s, t, &(o)->f, sizeof(o)->f)
static int readOptions(HKEY k, Options *o) {
    memset(o, 0, sizeof *o);
    return READ(k, o, enabled, "midi_device_enabled", REG_SZ) &&
           READ(k, o, disabled, "midi_device_disabled", REG_SZ) &&
           READ(k, o, name, "midi_preset_loaded_id", REG_SZ) &&
           READ(k, o, kind, "midi_preset_loaded_type", REG_DWORD) &&
           (READ(k, o, dirty, "midi_preset_loaded_dirty", REG_DWORD) ||
            RegQueryValueExW(k, L"midi_preset_loaded_dirty", NULL, NULL, NULL, NULL) ==
                ERROR_FILE_NOT_FOUND);
}
static int putText(HKEY k, LPCWSTR n, LPCWSTR s) {
    return RegSetValueExW(k, n, 0, REG_SZ, (const BYTE *)s,
                          (DWORD)((wcslen(s) + 1) * sizeof(WCHAR))) == ERROR_SUCCESS;
}
static int putNum(HKEY k, LPCWSTR n, unsigned v) {
    return RegSetValueExW(k, n, 0, REG_DWORD, (const BYTE *)&v, sizeof v) == ERROR_SUCCESS;
}
static int writeFields(HKEY k, const Options *o) {
    return putText(k, L"midi_device_enabled", o->enabled) &&
           putText(k, L"midi_device_disabled", o->disabled) &&
           putText(k, L"midi_preset_loaded_id", o->name) &&
           putNum(k, L"midi_preset_loaded_type", o->kind);
}
static int same(const Options *a, const Options *b) {
    return a->kind == b->kind && a->dirty == b->dirty && !wcscmp(a->enabled, b->enabled) &&
           !wcscmp(a->disabled, b->disabled) && !wcscmp(a->name, b->name);
}
// Locate one and only one known DJ preferences layout. No creation of Serato keys.
static void locate(const WCHAR *path, int depth, WCHAR *result, int *count) {
    HKEY k;
    if (*count > 1 || RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_READ, &k))
        return;
    Options o;
    if (readOptions(k, &o)) {
        StringCchCopyW(result, KEYLEN, path);
        ++*count;
    }
    if (depth > 0) {
        WCHAR sub[256], child[KEYLEN];
        for (DWORD i = 0; i < 128; i++) {
            DWORD n = ARRAYSIZE(sub);
            if (RegEnumKeyExW(k, i, sub, &n, NULL, NULL, NULL, NULL))
                break;
            if (depth == 3 && lstrcmpiW(sub, L"Serato DJ") && lstrcmpiW(sub, L"Serato DJ Pro") &&
                lstrcmpiW(sub, L"SeratoDJ") && lstrcmpiW(sub, L"SeratoDJPro"))
                continue;
            if (SUCCEEDED(StringCchPrintfW(child, KEYLEN, L"%s\\%s", path, sub)))
                locate(child, depth - 1, result, count);
        }
    }
    RegCloseKey(k);
}
static int backup(const WCHAR *path, const Options *o) {
    HKEY k;
    DWORD disposition;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, BACKUP, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
                        NULL, &k, &disposition))
        return 0;
    if (disposition == REG_CREATED_NEW_KEY) {
        if (!putText(k, L"Path", path) || !writeFields(k, o) ||
            !putNum(k, L"midi_preset_loaded_dirty", o->dirty)) {
            RegCloseKey(k);
            RegDeleteKeyW(HKEY_CURRENT_USER, BACKUP);
            return 0;
        }
    }
    Options check;
    WCHAR original[KEYLEN];
    int ok = readValue(k, L"Path", REG_SZ, original, sizeof original) && !wcscmp(path, original) &&
             readOptions(k, &check) && same(&check, o);
    RegCloseKey(k);
    return ok;
}
static int configure(int restore, int mayWrite) {
    WCHAR path[KEYLEN] = {0};
    int matches = 0;
    locate(ROOTKEY, 3, path, &matches);
    if (matches != 1)
        return 0;
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_QUERY_VALUE | (mayWrite ? KEY_SET_VALUE : 0),
                      &k))
        return 0;
    Options before, after, check;
    int ok = 0;
    if (!readOptions(k, &before))
        goto done;
    int legacy = !wcscmp(before.name, LEGACY_NAME);
    LPCWSTR backupKey = legacy ? LEGACY_SETTINGS L"\\SeratoBackup" : BACKUP;
    if (restore) {
        HKEY b;
        WCHAR original[KEYLEN];
        if (!mayWrite || RegOpenKeyExW(HKEY_CURRENT_USER, backupKey, 0, KEY_READ, &b))
            goto done;
        int valid = readOptions(b, &after) &&
                    readValue(b, L"Path", REG_SZ, original, sizeof original) &&
                    !wcscmp(path, original) && plan(&after, &check) == APPLY;
        if (valid && legacy)
            memcpy(check.name, LEGACY_NAME, sizeof LEGACY_NAME);
        valid = valid && same(&before, &check);
        RegCloseKey(b);
        if (!valid)
            goto done;
    } else {
        enum Plan action = plan(&before, &after);
        if (action == CURRENT) {
            ok = 1;
            goto done;
        }
        if (!mayWrite || action != APPLY || !backup(path, &before))
            goto done;
    }
    if (!readOptions(k, &check) || !same(&before, &check))
        goto done;
    if (!writeFields(k, &after) || !readOptions(k, &check) || !same(&check, &after)) {
        writeFields(k, &before);
        goto done;
    }
    if (restore)
        RegDeleteKeyW(HKEY_CURRENT_USER, backupKey);
    ok = 1;
done:
    RegCloseKey(k);
    return ok;
}
#endif
