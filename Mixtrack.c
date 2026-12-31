#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <shlobj.h>
#include <strsafe.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <dbt.h>
#include "faders.h"
#include "ports.h"
static const unsigned char preset[] = {
#embed "Mixtrack Fader Fix.xml"
};
static const unsigned char tempoPreset[] = {
#embed "Mixtrack Tempo Only.xml"
};
#include "loopback.h"
#include "settings.h"
static int installedBefore, mapped, awaitDevice, restartAfterExit, undoAtExit;
static HANDLE portWorker;
static WCHAR program[MAX_PATH + 96];

static HWND win, status, reading, hint, feedback;
static HMIDIIN input, monitor;
static HMIDIOUT output;
static HFONT regular, big;
static HANDLE serato;
static int last = -1, sent = -1, dirty, returned = -1, session, waiting;
static ULONGLONG startAt;
enum {
    REFRESH = 101,
    UNDO,
    CLOSE_APP,
    INFO,
    CALIBRATE,
    PICKER,
    CLEAR_CURVE,
    PAINT_TIMER = 10,
    SESSION_TIMER,
    DEVICE_TIMER
};
static int unit(int n) { return MulDiv(n, GetDpiForWindow(win), 96); }
static HWND control(LPCWSTR cl, LPCWSTR txt, int x, int y, int w, int h, int id, HFONT font) {
    HWND c = CreateWindowW(
        cl, txt, WS_VISIBLE | WS_CHILD | (id ? WS_TABSTOP | BS_PUSHBUTTON : SS_LEFT), unit(x),
        unit(y), unit(w), unit(h), win, (HMENU)(INT_PTR)id, GetModuleHandle(NULL), NULL);
    SendMessage(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}
static void explain(LPCWSTR msg, LPCWSTR instructions) {
    SetWindowText(status, msg);
    SetWindowText(hint, instructions);
}
static Curve curves[FADER_COUNT];
static int selected, calibrated[FADER_COUNT];
static Calibration calibration;
static HWND calibrationButton, profile, picker;
static int anySaved(void) {
    for (int id = 0; id < FADER_COUNT; ++id)
        if (calibrated[id])
            return 1;
    return 0;
}
static void showProfile(void) {
    WCHAR text[128];
    Curve c = curves[selected];
    if (!calibrated[selected]) {
        SetWindowText(profile, L"Original range    ·    Select Calibrate to measure this fader.");
    } else {
        const int reverse = routes[selected].inverted;
        int a = normalized(selected, reverse ? c.maxValue : c.minValue);
        int b = normalized(selected, reverse ? c.minValue : c.maxValue);
        if (c.low)
            StringCchPrintfW(text, ARRAYSIZE(text),
                             L"Saved    ·    Raw range   %d – %d    ·    Center   %d – %d", a, b,
                             normalized(selected, c.high), normalized(selected, c.low));
        else
            StringCchPrintfW(text, ARRAYSIZE(text),
                             L"Saved    ·    Raw range   %d – %d    ·    Linear volume", a, b);
        SetWindowText(profile, text);
    }
    EnableWindow(GetDlgItem(win, CLEAR_CURVE), calibrated[selected] && calibration.step == IDLE);
}
static void loadProfiles(void) {
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, APP_SETTINGS, 0, KEY_QUERY_VALUE, &key))
        key = NULL;
    for (int id = 0; id < FADER_COUNT; ++id) {
        unsigned value;
        curves[id] = LINEAR;
        calibrated[id] = key && readValue(key, routes[id].key, REG_DWORD, &value, sizeof value) &&
                         unpackCurve(id, value, &curves[id]);
        SendMessageW(picker, CB_ADDSTRING, 0, (LPARAM)routes[id].label);
    }
    if (key)
        RegCloseKey(key);
    SendMessageW(picker, CB_SETCURSEL, selected, 0);
    showProfile();
}
static int storeCurve(int id, const Curve *next) {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, APP_SETTINGS, 0, NULL, 0, KEY_SET_VALUE, NULL, &key,
                        NULL))
        return 0;
    int ok;
    if (next)
        ok = putNum(key, routes[id].key, packCurve(*next));
    else {
        LONG rc = RegDeleteValueW(key, routes[id].key);
        ok = rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND;
    }
    RegCloseKey(key);
    if (!ok)
        return 0;
    curves[id] = next ? *next : LINEAR;
    calibrated[id] = next != NULL;
    showProfile();
    return 1;
}
static void calibrationControls(int active) {
    SetWindowText(calibrationButton, active ? L"Cancel" : L"Calibrate");
    EnableWindow(calibrationButton, input != NULL && !undoAtExit);
    EnableWindow(picker, !active);
    EnableWindow(GetDlgItem(win, CLEAR_CURVE), !active && calibrated[selected]);
    EnableWindow(GetDlgItem(win, REFRESH), !active);
    EnableWindow(GetDlgItem(win, UNDO), !active);
}
static void connectedPrompt(void) {
    if (!mapped)
        explain(
            L"Check your Serato mapping",
            L"In Setup → MIDI, allow hardware remapping for the Mixtrack, enable “Fader Return” "
            L"and load “Mixtrack Fader Fix”. Pause both decks before calibrating.");
    else
        explain(L"Connected",
                L"Pause both decks, switch off Sync and lower the master level. Select a fader and "
                L"click Calibrate. All five faders work at the same time.");
}
static void clearReading(void) {
    last = sent = returned = -1;
    dirty = 0;
    SetWindowText(reading, input ? L"Move the selected fader …" : L"");
    SetWindowText(feedback, !input    ? L""
                            : monitor ? L"Waiting for a fader movement."
                                      : L"Return port busy. Check Serato.");
}
static void calibrationPrompt(int mismatch) {
    int cross = selected == CROSS, centered = routes[selected].centered;
    switch (calibration.step) {
    case FIRST_END:
        explain(cross      ? L"1 of 4    Move fully left"
                : centered ? L"1 of 4    Move to the top"
                           : L"1 of 2    Move to the top",
                mismatch ? L"The readings did not agree. Your previous setting is unchanged. Start "
                           L"again and hold each position until the prompt changes."
                         : L"Keep both decks paused. Hold for two seconds until the prompt "
                           L"changes. If already there, move away slightly and return.");
        break;
    case FIRST_CENTER:
        explain(L"2 of 4    Move to the center",
                L"Move to the physical center mark. Hold for two seconds until the next prompt.");
        break;
    case SECOND_END:
        explain(cross      ? L"3 of 4    Move fully right"
                : centered ? L"3 of 4    Move to the bottom"
                           : L"2 of 2    Move to the bottom",
                centered ? L"Hold at the opposite end for two seconds until the next prompt."
                         : L"Move all the way down and hold for two seconds. The volume range will "
                           L"be saved automatically.");
        break;
    case SECOND_CENTER:
        explain(L"4 of 4    Return to the center",
                L"Move back to the physical center mark. Hold for two seconds. Matching readings "
                L"are saved automatically.");
        break;
    case IDLE:
        break;
    }
}
static void toggleCalibration(void) {
    if (!input || undoAtExit)
        return;
    if (calibration.step != IDLE) {
        calibration = (Calibration){0};
        calibrationControls(0);
        connectedPrompt();
        clearReading();
        SetWindowText(reading, L"Calibration canceled. Previous settings kept.");
        SetWindowText(feedback, L"Move the fader to resume control.");
        return;
    }
    startCalibration(&calibration, selected);
    calibrationControls(1);
    clearReading();
    SetWindowText(feedback, L"Output paused for this fader only. Other faders remain active.");
    calibrationPrompt(0);
}
static void closeIn(HMIDIIN *port) {
    HMIDIIN old = *port;
    *port = NULL;
    if (old) {
        midiInStop(old);
        midiInReset(old);
        midiInClose(old);
    }
}
static void disconnect(void) {
    closeIn(&input);
    closeIn(&monitor);
    calibration = (Calibration){0};
    calibrationControls(0);
    if (output) {
        midiOutClose(output);
        output = NULL;
    }
    dirty = 0;
    last = sent = returned = -1;
    SetWindowText(reading, L"");
    SetWindowText(feedback, L"");
}
static Ports ports(void) {
    Ports p = {0};
    MIDIINCAPSW a = {0};
    MIDIOUTCAPSW b = {0};
    for (UINT i = 0; i < midiInGetNumDevs(); ++i) {
        if (midiInGetDevCapsW(i, &a, sizeof a) != MMSYSERR_NOERROR)
            continue;
        if (isMixtrack(a.szPname)) {
            p.mix = i;
            p.numMix++;
        }
        if (!lstrcmpiW(a.szPname, L"Fader Send"))
            p.inputSend++;
        if (!lstrcmpiW(a.szPname, L"Fader Return")) {
            p.receive = i;
            p.numReceive++;
        }
    }
    for (UINT i = 0; i < midiOutGetNumDevs(); ++i) {
        if (midiOutGetDevCapsW(i, &b, sizeof b) != MMSYSERR_NOERROR)
            continue;
        if (!lstrcmpiW(b.szPname, L"Fader Send")) {
            p.send = i;
            p.numSend++;
        }
        if (!lstrcmpiW(b.szPname, L"Fader Return")) {
            p.loop = i;
            p.numLoop++;
        }
    }
    return p;
}
static int check(Ports p) {
    switch (statusFor(p)) {
    case NONE:
        explain(L"Waiting for Mixtrack Pro II",
                L"Connect your controller via USB before starting Serato.");
        return 0;
    case AMBIGUOUS:
        explain(L"More than one matching MIDI port",
                L"Connect one Mixtrack Pro II and check for duplicate MIDI port names.");
        return 0;
    case MISSING_LINK:
        explain(L"Virtual MIDI port missing", L"Check Windows MIDI Services and try again.");
        return 0;
    case READY:
        return 1;
    }
    return 0;
}
static HANDLE findSerato(void) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE)
        return NULL;
    HANDLE h = NULL;
    PROCESSENTRY32W e = {0};
    e.dwSize = sizeof e;
    if (Process32FirstW(s, &e))
        do {
            if (!lstrcmpiW(e.szExeFile, L"Serato DJ Pro.exe")) {
                h = OpenProcess(SYNCHRONIZE, FALSE, e.th32ProcessID);
                if (h)
                    break;
            }
        } while (Process32NextW(s, &e));
    CloseHandle(s);
    return h;
}
static void connectPorts(void) {
    disconnect();
    Ports p = ports();
    if (!check(p))
        return;
    if (!serato)
        serato = findSerato();
    if (!serato) {
        explain(L"Ready for Serato", L"Select Retry to start Serato.");
        return;
    }
    MMRESULT e = midiOutOpen(&output, p.numSend ? p.send : p.loop, 0, 0, CALLBACK_NULL);
    if (e) {
        output = NULL;
        explain(L"MIDI output busy", L"Check the virtual port and select Retry.");
        return;
    }
    e = midiInOpen(&input, p.mix, (DWORD_PTR)win, 0, CALLBACK_WINDOW);
    if (e) {
        input = NULL;
        disconnect();
        explain(L"Cannot open the Mixtrack",
                L"Windows MIDI Services must allow shared access. Check the connection before "
                L"playing. See Help for details.");
        return;
    }
    if (midiInStart(input)) {
        disconnect();
        explain(L"Cannot start MIDI input", L"Check the USB connection and select Retry.");
        return;
    }
    // Listen only to our return port. Never feed its packets back to the output.
    if (midiInOpen(&monitor, p.receive, (DWORD_PTR)win, 0, CALLBACK_WINDOW))
        monitor = NULL;
    if (monitor && midiInStart(monitor))
        closeIn(&monitor);
    calibrationControls(0);
    connectedPrompt();
    clearReading();
    if (session && anySaved() && mapped && installedBefore)
        ShowWindow(win, SW_SHOWMINNOACTIVE);
    else
        ShowWindow(win, SW_SHOWNOACTIVATE);
}
static int validProgram(void) {
    WCHAR *tail = wcsrchr(program, L'\\');
    DWORD attrs = GetFileAttributesW(program);
    return program[0] && program[1] == L':' && program[2] == L'\\' && tail &&
           !lstrcmpiW(tail + 1, L"Serato DJ Pro.exe") && attrs != INVALID_FILE_ATTRIBUTES &&
           !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}
static int resolveSerato(void) {
    program[0] = 0;
    HKEY appPaths;
    if (!RegOpenKeyExW(
            HKEY_LOCAL_MACHINE,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\Serato DJ Pro.exe", 0,
            KEY_READ, &appPaths)) {
        int found = readValue(appPaths, NULL, REG_SZ, program, sizeof program);
        RegCloseKey(appPaths);
        if (found && validProgram())
            return 1;
    }
    program[0] = 0;
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAM_FILES, NULL, SHGFP_TYPE_CURRENT, program))) {
        StringCchCatW(program, ARRAYSIZE(program), L"\\Serato\\Serato DJ Pro\\Serato DJ Pro.exe");
    }
    if (!validProgram()) {
        if (!RegOpenKeyExW(HKEY_CURRENT_USER, APP_SETTINGS, 0, KEY_QUERY_VALUE, &appPaths) ||
            !RegOpenKeyExW(HKEY_CURRENT_USER, LEGACY_SETTINGS, 0, KEY_QUERY_VALUE, &appPaths)) {
            int found = readValue(appPaths, L"SeratoPath", REG_SZ, program, sizeof program);
            RegCloseKey(appPaths);
            if (found && validProgram())
                return 1;
        }
        program[0] = 0;
        OPENFILENAMEW of = {0};
        of.lStructSize = sizeof of;
        of.hwndOwner = win;
        of.lpstrFile = program;
        of.nMaxFile = ARRAYSIZE(program);
        of.lpstrFilter = L"Serato DJ Pro\0Serato DJ Pro.exe\0\0";
        of.lpstrTitle = L"Select the installed Serato DJ Pro.exe";
        of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&of))
            return 0;
        if (!validProgram())
            return 0;
        if (!RegCreateKeyExW(HKEY_CURRENT_USER, APP_SETTINGS, 0, NULL, 0, KEY_SET_VALUE, NULL,
                             &appPaths, NULL)) {
            putText(appPaths, L"SeratoPath", program);
            RegCloseKey(appPaths);
        }
    }
    return 1;
}
static int launchSerato(void) {
    STARTUPINFOW si = {0};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {0};
    WCHAR cwd[MAX_PATH + 96];
    StringCchCopyW(cwd, ARRAYSIZE(cwd), program);
    WCHAR *end = wcsrchr(cwd, L'\\');
    if (!end)
        return 0;
    *end = 0;
    if (!CreateProcessW(program, NULL, NULL, NULL, FALSE, 0, NULL, cwd, &si, &pi)) {
        explain(L"Cannot start Serato", L"Open Serato manually and select Retry.");
        return 0;
    }
    CloseHandle(pi.hThread);
    serato = pi.hProcess;
    return 1;
}
// An unnamed MIDI mapping may live only in AUTO_SAVE.xml.
static int emptyAutoSave(const WCHAR *folder) {
    WCHAR path[MAX_PATH + 96];
    if (FAILED(StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\AUTO_SAVE.xml", folder)))
        return 0;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    char data[4097];
    DWORD n = 0;
    int ok = ReadFile(f, data, sizeof data - 1, &n, NULL);
    CloseHandle(f);
    if (!ok || n == sizeof data - 1 || memchr(data, 0, n))
        return 0;
    if (!n)
        return 1;
    data[n] = 0;
    char *start = strstr(data, "<midi");
    char *end = start ? strchr(start, '>') : NULL;
    if (!end)
        return 0;
    char *next = end + 1;
    if (end[-1] != '/') {
        next += strspn(next, " \r\n\t");
        if (strncmp(next, "</midi>", 7))
            return 0;
        next += 7;
    }
    return next[strspn(next, " \r\n\t")] == 0;
}
static int installXml(const WCHAR *folder, const WCHAR *filename, const BYTE *bytes, DWORD length) {
    WCHAR dir[MAX_PATH + 96];
    if (FAILED(StringCchPrintfW(dir, ARRAYSIZE(dir), L"%s\\%s", folder, filename)))
        return 0;
    HANDLE f = CreateFileW(dir, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        f = CreateFileW(dir, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE)
            return 0;
        BYTE b[sizeof preset + sizeof tempoPreset + 1];
        DWORD n = 0;
        int ok = ReadFile(f, b, sizeof b, &n, NULL) && n == length && !memcmp(b, bytes, n);
        CloseHandle(f);
        return ok ? 1 : -1;
    }
    DWORD n = 0;
    BOOL ok = WriteFile(f, bytes, length, &n, NULL);
    if (!CloseHandle(f) || !ok || n != length) {
        DeleteFileW(dir);
        return 0;
    }
    return 2;
}
static int ensurePreset(int *safe) {
    WCHAR dir[MAX_PATH + 96];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_MYMUSIC, NULL, SHGFP_TYPE_CURRENT, dir)))
        return 0;
    if (FAILED(StringCchCatW(dir, ARRAYSIZE(dir), L"\\_Serato_\\MIDI\\xml")))
        return 0;
    int r = SHCreateDirectoryExW(win, dir, NULL);
    if (r != ERROR_SUCCESS && r != ERROR_ALREADY_EXISTS && r != ERROR_FILE_EXISTS)
        return 0;
    *safe = emptyAutoSave(dir);
    int result = installXml(dir, L"Mixtrack Fader Fix.xml", preset, sizeof preset);
    if (result > 0)
        installXml(dir, L"Mixtrack Tempo Only.xml", tempoPreset, sizeof tempoPreset);
    return result;
}
static void help(void) {
    MessageBoxW(
        win,
        L"Close Serato and connect the Mixtrack before launching this app. It checks the "
        L"ports and installs the “Mixtrack Fader Fix” preset. Windows MIDI Services keeps the "
        L"ports until the service stops. The app recreates them when needed.\n\n"
        L"If you need to set up Serato manually, save any custom mapping first. In Setup → "
        L"MIDI, select the Mixtrack, turn on “Allow Serato Hardware Remapping”, enable "
        L"“Fader Return”, select “Mixtrack Fader Fix” and click Load.\n\n"
        L"Pause both decks, turn down the master and disable Sync. Select a fader and click "
        L"Calibrate. Hold each position until the prompt changes. Tempo and crossfader calibration "
        L"measures both ends and the center twice. Channel volume uses both ends. Each fader has "
        L"its own saved range.\n\n"
        L"Reset fader clears the selected calibration. Check both ends, volume cutoffs, crossfade "
        L"direction and 0.0% tempo before playing.\n\n"
        L"If your Serato version rejects the mixer controls, load “Mixtrack Tempo Only” for the "
        L"two tempo faders.\n\n"
        L"Use Undo mapping to restore settings applied by this app. For manual setup, restore your "
        L"previous hardware remapping setting and load your previous preset in Serato.",
        L"Mixtrack Fader Fix · Help", MB_OK | MB_ICONINFORMATION);
}
static int canShare(Ports p) {
    HMIDIIN a = NULL, b = NULL;
    if (midiInOpen(&a, p.mix, 0, 0, CALLBACK_NULL))
        return 0;
    int ok = !midiInOpen(&b, p.mix, 0, 0, CALLBACK_NULL);
    if (ok)
        midiInClose(b);
    midiInClose(a);
    return ok;
}
static void restoreOptions(void) {
    if (configure(1, 1)) {
        MessageBoxW(win, L"Previous MIDI settings restored. The preset file remains on disk.",
                    L"Mixtrack Fader Fix", MB_OK);
    } else {
        MessageBoxW(win,
                    L"No matching backup found. In Serato, load your previous preset and restore "
                    L"the original hardware remapping setting.",
                    L"Mixtrack Fader Fix", MB_OK);
    }
}
static void runSerato(Ports p) {
    if (!check(p))
        return;
    if (!serato)
        serato = findSerato();
    if (!serato && !canShare(p)) {
        explain(L"Cannot share MIDI input",
                L"The Mixtrack could not be opened twice. Check Windows MIDI Services and other "
                L"MIDI apps. Your mapping is unchanged.");
        return;
    }
    int safe = 0;
    int installed = ensurePreset(&safe);
    if (installed <= 0) {
        explain(L"Cannot install preset",
                installed < 0
                    ? L"A different “Mixtrack Fader Fix.xml” already exists. Back it up and "
                      L"rename it before trying again."
                    : L"Check write access to Music\\_Serato_\\MIDI\\xml.");
        return;
    }
    if (!serato)
        serato = findSerato();
    if (!serato && !resolveSerato()) {
        explain(L"Serato not found",
                L"Locate Serato DJ Pro.exe or launch it manually and select Retry.");
        return;
    }
    if (!serato)
        serato = findSerato();
    int wasConfigured = configure(0, 0);
    installedBefore = wasConfigured && installed == 1;
    mapped = wasConfigured || (safe && !serato && configure(0, 1));
    session = 1;
    if (serato) {
        connectPorts();
        return;
    }
    if (!launchSerato()) {
        if (!wasConfigured && mapped)
            configure(1, 1);
        return;
    }
    waiting = 1;
    startAt = GetTickCount64() + 9000;
    explain(L"Launching Serato …", mapped
                                       ? L"MIDI ports are ready. Connecting in a few seconds."
                                       : L"Your settings are unchanged. Load “Mixtrack Fader Fix” "
                                         L"under Setup → MIDI in Serato. Select Help for details.");
}
static void beginSetup(void) {
    if (portWorker || waiting)
        return;
    restartAfterExit = 0;
    if (input)
        disconnect();
    Ports p = ports();
    if (statusFor(p) == NONE) {
        awaitDevice = 1;
        check(p);
        return;
    }
    awaitDevice = 0;
    if (statusFor(p) == AMBIGUOUS) {
        check(p);
        return;
    }
    if (statusFor(p) == READY) {
        runSerato(p);
        return;
    }
    if (p.numSend || p.numLoop || p.numReceive || p.inputSend) {
        explain(L"Incomplete port pair",
                L"“Fader Return” or “Fader Send” already exists. Check for "
                L"a name conflict before trying again.");
        return;
    }
    if (!serato)
        serato = findSerato();
    if (serato) {
        explain(L"Close Serato to continue",
                L"After Serato exits, this app will set up the MIDI ports and restart Serato.");
        restartAfterExit = 1;
        return;
    }
    explain(L"Setting up MIDI ports …",
            L"Windows MIDI Services is connecting “Fader Send” to “Fader Return”.");
    portWorker = CreateThread(NULL, 0, provisionLoop, NULL, 0, NULL);
    if (!portWorker) {
        explain(L"Setup failed", L"Select Retry to try again.");
        return;
    }
    startAt = GetTickCount64() + 14000;
}
static void checkWorker(void) {
    if (!portWorker)
        return;
    DWORD hr = 0;
    if (WaitForSingleObject(portWorker, 0) != WAIT_OBJECT_0) {
        if (GetTickCount64() > startAt)
            explain(L"Waiting for Windows MIDI Services",
                    L"Setup is still running. Check Windows Update and Windows MIDI Services.");
        return;
    }
    GetExitCodeThread(portWorker, &hr);
    Ports p = ports();
    if (statusFor(p) == NONE) {
        CloseHandle(portWorker);
        portWorker = NULL;
        awaitDevice = 1;
        check(p);
        return;
    }
    if (statusFor(p) == READY || statusFor(p) == AMBIGUOUS) {
        CloseHandle(portWorker);
        portWorker = NULL;
        runSerato(p);
        return;
    }
    if (GetTickCount64() < startAt && hr != (DWORD)REGDB_E_CLASSNOTREG)
        return;
    CloseHandle(portWorker);
    portWorker = NULL;
    WCHAR buf[340];
    StringCchPrintfW(
        buf, ARRAYSIZE(buf),
        L"Check Windows MIDI Services and install Windows updates. If shared access works, you can "
        L"also create a loopMIDI port named “Fader Return” and select Retry. Status 0x%08lX.",
        hr);
    explain(L"Virtual MIDI ports missing", buf);
}
static void sendFader(int id, int raw) {
    unsigned y = corrected(id, raw, curves[id]);
    if (midiOutShortMsg(output, (DWORD)y)) {
        disconnect();
        ShowWindow(win, SW_SHOWNOACTIVATE);
        explain(L"Lost MIDI connection", L"Check the port and select Retry.");
        return;
    }
    if (id != selected)
        return;
    last = raw;
    sent = y >> 16;
    returned = -1;
    dirty = 1;
}
static void onPacket(HMIDIIN from, unsigned msg) {
    if (!input || !output)
        return;
    if (monitor && from == monitor) {
        if (calibration.step == IDLE &&
            (msg & 65535u) == (0xb0u | (routes[selected].outputCC << 8))) {
            returned = (msg >> 16) & 127;
            dirty = 1;
        }
        return;
    }
    if (from != input)
        return;
    int id = identify(msg);
    if (id < 0)
        return;
    int v = (msg >> 16) & 127;
    if (calibration.step != IDLE && id == calibration.id) {
        sample(&calibration, id, v, GetTickCount64());
        return;
    }
    sendFader(id, v);
}
static void updateCalibration(void) {
    Curve next;
    uint64_t now = GetTickCount64();
    enum Step before = calibration.step;
    enum Result result = pollCalibration(&calibration, now, &next);
    if (result == COMPLETE) {
        calibrationControls(0);
        if (!storeCurve(selected, &next)) {
            explain(L"Could not save calibration",
                    L"Your previous range is still active. Check your Windows account permissions, "
                    L"then try again.");
            SetWindowText(reading, L"Calibration was not saved.");
            SetWindowText(feedback, L"Move the fader to resume tempo control.");
            return;
        }
        explain(L"Calibration saved", mapped
                                          ? L"Check the full travel in Serato before playing. You "
                                            L"can now select another fader."
                                          : L"If needed, enable “Fader Return” and load “Mixtrack "
                                            L"Fader Fix” under Setup → MIDI. See Help.");
        SetWindowText(feedback,
                      monitor ? L"Waiting for the return signal." : L"Check the tempo in Serato.");
        sendFader(selected, calibration.latest);
        return;
    }
    if (before != calibration.step) {
        calibrationPrompt(result == MISMATCH);
        SetWindowText(feedback, L"Output paused for this fader only. Other faders remain active.");
    }
    if (calibration.latest < 0) {
        SetWindowText(reading, L"Waiting for the selected fader …");
        return;
    }
    WCHAR line[128];
    if (calibration.anchor >= 0)
        StringCchPrintfW(line, ARRAYSIZE(line), L"Fader    %d    ·    Hold still    %u%%",
                         calibration.latest, (unsigned)((now - calibration.since) * 100 / HOLD_MS));
    else
        StringCchPrintfW(line, ARRAYSIZE(line),
                         L"Fader    %d    ·    Move to the indicated position", calibration.latest);
    SetWindowText(reading, line);
}
static void updateUI(void) {
    if (calibration.step != IDLE) {
        updateCalibration();
        return;
    }
    if (!dirty || sent < 0)
        return;
    WCHAR line[150];
    dirty = 0;
    StringCchPrintfW(line, ARRAYSIZE(line), L"Fader    %d     →     MIDI    %d      %s", last, sent,
                     sent == 64 && routes[selected].centered ? L"·   Center" : L"");
    SetWindowText(reading, line);
    if (monitor)
        SetWindowText(feedback, returned == sent
                                    ? L"Signal received on “Fader Return”."
                                    : L"Waiting for a matching signal on “Fader Return”.");
}
static void checkSession(void) {
    if (portWorker) {
        checkWorker();
        return;
    }

    if (serato && WaitForSingleObject(serato, 0) == WAIT_OBJECT_0) {
        CloseHandle(serato);
        serato = findSerato();
        if (!serato) {
            disconnect();
            waiting = 0;
            if (undoAtExit) {
                restoreOptions();
                DestroyWindow(win);
                return;
            }
            if (restartAfterExit) {
                restartAfterExit = 0;
                beginSetup();
                return;
            }
            if (session) {
                DestroyWindow(win);
                return;
            }
            explain(L"Serato closed", L"Select Retry to start a new session.");
            return;
        }
    }
    if (awaitDevice) {
        if (statusFor(ports()) != NONE)
            beginSetup();
        return;
    }
    if (waiting && GetTickCount64() >= startAt) {
        waiting = 0;
        connectPorts();
    }
}
static LRESULT CALLBACK handle(HWND hwnd, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CREATE:
        win = hwnd;
        regular = CreateFontW(-unit(16), 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                              CLEARTYPE_QUALITY, 0, L"Segoe UI");
        big = CreateFontW(-unit(25), 0, 0, 0, 600, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                          CLEARTYPE_QUALITY, 0, L"Segoe UI");
        control(L"STATIC", L"Numark Mixtrack Pro II", 24, 21, 225, 26, 0, regular);
        picker = CreateWindowW(L"COMBOBOX", NULL,
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                               unit(275), unit(16), unit(325), unit(230), win,
                               (HMENU)(INT_PTR)PICKER, GetModuleHandle(NULL), NULL);
        SendMessage(picker, WM_SETFONT, (WPARAM)regular, TRUE);
        status = control(L"STATIC", L"", 24, 64, 575, 38, 0, big);
        reading = control(L"STATIC", L"", 24, 111, 575, 25, 0, regular);
        feedback = control(L"STATIC", L"", 24, 140, 575, 25, 0, regular);
        hint = control(L"STATIC", L"", 24, 178, 575, 70, 0, regular);
        profile = control(L"STATIC", L"", 24, 250, 575, 26, 0, regular);
        calibrationButton = control(L"BUTTON", L"Calibrate", 24, 288, 118, 42, CALIBRATE, regular);
        EnableWindow(calibrationButton, FALSE);
        control(L"BUTTON", L"Reset fader", 150, 288, 112, 42, CLEAR_CURVE, regular);
        control(L"BUTTON", L"Retry", 270, 288, 70, 42, REFRESH, regular);
        control(L"BUTTON", L"Undo mapping", 348, 288, 122, 42, UNDO, regular);
        control(L"BUTTON", L"Help", 478, 288, 57, 42, INFO, regular);
        control(L"BUTTON", L"Quit", 543, 288, 57, 42, CLOSE_APP, regular);
        loadProfiles();
        SetTimer(win, PAINT_TIMER, 60, NULL);
        SetTimer(win, SESSION_TIMER, 750, NULL);
        PostMessage(win, WM_COMMAND, REFRESH, 0);
        return 0;
    case MM_MIM_DATA:
        onPacket((HMIDIIN)wp, (unsigned)lp);
        return 0;
    case WM_DEVICECHANGE:
        if (wp == DBT_DEVNODES_CHANGED && input)
            SetTimer(win, DEVICE_TIMER, 900, NULL);
        break;
    case WM_TIMER:
        if (wp == PAINT_TIMER)
            updateUI();
        if (wp == SESSION_TIMER)
            checkSession();
        if (wp == DEVICE_TIMER) {
            KillTimer(win, DEVICE_TIMER);
            if (input && statusFor(ports()) != READY) {
                disconnect();
                ShowWindow(win, SW_SHOWNOACTIVATE);
                explain(L"MIDI device disconnected",
                        L"Close Serato, reconnect the controller and relaunch this app.");
            }
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == PICKER && HIWORD(wp) == CBN_SELCHANGE && calibration.step == IDLE) {
            int id = (int)SendMessageW(picker, CB_GETCURSEL, 0, 0);
            if (id >= 0 && id < FADER_COUNT) {
                selected = id;
                showProfile();
                clearReading();
                if (input && !undoAtExit)
                    connectedPrompt();
            }
        }
        if (LOWORD(wp) == CLEAR_CURVE && calibration.step == IDLE && calibrated[selected]) {
            if (MessageBoxW(win,
                            L"Remove only this fader’s saved calibration? The original range will "
                            L"apply on the next movement.",
                            routes[selected].label, MB_YESNO | MB_DEFBUTTON2) == IDYES) {
                if (storeCurve(selected, NULL)) {
                    clearReading();
                    if (input && !undoAtExit)
                        connectedPrompt();
                } else
                    MessageBoxW(win, L"Unable to reset the saved calibration.",
                                routes[selected].label, MB_OK);
            }
        }
        if (LOWORD(wp) == CALIBRATE)
            toggleCalibration();
        if (LOWORD(wp) == REFRESH && !undoAtExit && calibration.step == IDLE)
            beginSetup();
        if (LOWORD(wp) == UNDO && !portWorker && calibration.step == IDLE) {
            if (!serato)
                serato = findSerato();
            if (serato) {
                restartAfterExit = 0;
                undoAtExit = 1;
                EnableWindow(calibrationButton, FALSE);
                awaitDevice = 0;
                waiting = 0;
                explain(L"Restore previous mapping",
                        L"Close Serato to continue. This app will restore your backup if the MIDI "
                        L"settings still match.");
            } else {
                restoreOptions();
                DestroyWindow(win);
            }
        }
        if (LOWORD(wp) == CLOSE_APP)
            PostMessage(win, WM_CLOSE, 0, 0);
        if (LOWORD(wp) == INFO)
            help();
        return 0;
    case WM_CLOSE:
        if (input && serato && WaitForSingleObject(serato, 0) == WAIT_TIMEOUT &&
            MessageBoxW(
                win, L"Serato is running. Quitting will stop all fader corrections. Quit anyway?",
                L"Mixtrack Fader Fix", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
            return 0;
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, DEVICE_TIMER);
        KillTimer(hwnd, PAINT_TIMER);
        KillTimer(hwnd, SESSION_TIMER);
        disconnect();
        if (serato)
            CloseHandle(serato);
        if (portWorker)
            CloseHandle(portWorker);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hwnd, m, wp, lp);
}
int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR args, int show) {
    (void)previous;
    (void)args;
    // Share the original lock to prevent duplicate MIDI events during upgrades.
    HANDLE lock = CreateMutexW(NULL, FALSE, L"Local\\MixtrackMitteWin11");
    if (!lock || GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBox(NULL, L"Mixtrack Fader Fix is already running.", L"Mixtrack Fader Fix", MB_OK);
        return 1;
    }
    SetProcessDPIAware();
    WNDCLASSW c = {0};
    c.lpfnWndProc = handle;
    c.hInstance = instance;
    c.lpszClassName = L"MixtrackFaderFix";
    c.hCursor = LoadCursor(NULL, IDC_ARROW);
    c.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    c.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    if (!RegisterClass(&c))
        return 1;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    UINT dpi = GetDpiForSystem();
    RECT r = {0, 0, MulDiv(624, dpi, 96), MulDiv(354, dpi, 96)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    HWND h =
        CreateWindowW(c.lpszClassName, L"Mixtrack Fader Fix", style, CW_USEDEFAULT, CW_USEDEFAULT,
                      r.right - r.left, r.bottom - r.top, NULL, NULL, instance, NULL);
    if (!h)
        return 1;
    if (!lstrcmpiA(args, "--restore")) {
        HANDLE current = findSerato();
        if (current) {
            CloseHandle(current);
            MessageBoxW(h, L"Close Serato before restoring your settings.", L"Mixtrack Fader Fix",
                        MB_OK);
        } else
            restoreOptions();
        DestroyWindow(h);
        return 0;
    }
    ShowWindow(h, show);
    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessage(h, &msg)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }
    DeleteObject(regular);
    DeleteObject(big);
    CloseHandle(lock);
    return 0;
}
