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
#include "tempo.h"
#include "ports.h"
static const unsigned char preset[] = {
#embed "Mixtrack Mitte.xml"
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
enum { REFRESH = 101, UNDO, CLOSE_APP, INFO, PAINT_TIMER = 10, SESSION_TIMER, DEVICE_TIMER };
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
        if (!lstrcmpiW(a.szPname, L"Tempo Send"))
            p.inputSend++;
        if (!lstrcmpiW(a.szPname, L"Tempo Links")) {
            p.receive = i;
            p.numReceive++;
        }
    }
    for (UINT i = 0; i < midiOutGetNumDevs(); ++i) {
        if (midiOutGetDevCapsW(i, &b, sizeof b) != MMSYSERR_NOERROR)
            continue;
        if (!lstrcmpiW(b.szPname, L"Tempo Send")) {
            p.send = i;
            p.numSend++;
        }
        if (!lstrcmpiW(b.szPname, L"Tempo Links")) {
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
    if (mapped)
        explain(L"Connected",
                L"Move the left fader and return it to the center. Check for 0.0% in Serato. If "
                L"needed, select Help. You can minimize this app while Serato is running.");
    else
        explain(L"Check your Serato mapping",
                L"In Setup → MIDI, allow hardware remapping for the Mixtrack, enable “Tempo Links” "
                L"and load “Mixtrack Mitte”. You can then minimize this app.");
    SetWindowText(reading, L"Move the left tempo fader …");
    SetWindowText(feedback, monitor ? L"Waiting for a fader movement."
                                    : L"Return port busy. Check the tempo in Serato.");
    if (session && mapped && installedBefore)
        ShowWindow(win, SW_SHOWMINNOACTIVE);
    else
        ShowWindow(win, SW_SHOWNOACTIVATE);
}
#define APP_SETTINGS L"Software\\MixtrackMitte"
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
        if (!RegOpenKeyExW(HKEY_CURRENT_USER, APP_SETTINGS, 0, KEY_QUERY_VALUE, &appPaths)) {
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
        of.lpstrFilter = L"Select the installed Serato DJ Pro.exe";
        of.lpstrTitle = L"Installierte Serato DJ Pro.exe auswählen";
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
    if (FAILED(StringCchCatW(dir, ARRAYSIZE(dir), L"\\Mixtrack Mitte.xml")))
        return 0;
    HANDLE f = CreateFileW(dir, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        f = CreateFileW(dir, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE)
            return 0;
        BYTE b[sizeof preset + 1];
        DWORD n = 0;
        int ok = ReadFile(f, b, sizeof b, &n, NULL) && n == sizeof preset && !memcmp(b, preset, n);
        CloseHandle(f);
        return ok ? 1 : -1;
    }
    DWORD n = 0;
    BOOL ok = WriteFile(f, preset, sizeof preset, &n, NULL);
    if (!CloseHandle(f) || !ok || n != sizeof preset) {
        DeleteFileW(dir);
        return 0;
    }
    return 2;
}
static void help(void) {
    MessageBoxW(win,
                L"Close Serato and connect the Mixtrack before launching this app. It checks the "
                L"ports and installs the “Mixtrack Mitte” preset. Windows MIDI Services keeps the "
                L"ports until the service stops. The app recreates them when needed.\n\n"
                L"If you need to set up Serato manually, save any custom mapping first. In Setup → "
                L"MIDI, select the Mixtrack, turn on “Allow Serato Hardware Remapping”, enable "
                L"“Tempo Links”, select “Mixtrack Mitte” and click Load.\n\n"
                L"Pause the track, switch Sync off and select ±8%. Move the left fader to the top, "
                L"bottom and center. Check for −8%, +8% and 0.0% in Serato.\n\n"
                L"Use Undo to restore settings applied by this app. For manual setup, restore your "
                L"previous hardware remapping setting and load your previous preset in Serato.",
                L"Mixtrack Tempo Fix · Help", MB_OK | MB_ICONINFORMATION);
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
                    L"Mixtrack Tempo Fix", MB_OK);
    } else {
        MessageBoxW(win,
                    L"No matching backup found. In Serato, load your previous preset and restore "
                    L"the original hardware remapping setting.",
                    L"Mixtrack Tempo Fix", MB_OK);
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
                installed < 0 ? L"A different “Mixtrack Mitte.xml” already exists. Back it up and "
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
                                       : L"Your settings are unchanged. Load “Mixtrack Mitte” "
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
        explain(L"Incomplete port pair", L"“Tempo Links” or “Tempo Send” already exists. Check for "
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
            L"Windows MIDI Services is connecting “Tempo Send” to “Tempo Links”.");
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
        L"also create a loopMIDI port named “Tempo Links” and select Retry. Status 0x%08lX.",
        hr);
    explain(L"Virtual MIDI ports missing", buf);
}
static void onPacket(HMIDIIN from, unsigned msg) {
    if (!input || !output)
        return;
    if (monitor && from == monitor) {
        if ((msg & 65535u) == 0x75b0u) {
            returned = (msg >> 16) & 127;
            dirty = 1;
        }
        return;
    }
    if (from != input)
        return;
    int y = corrected(msg);
    if (y < 0)
        return;
    if (midiOutShortMsg(output, (DWORD)y)) {
        disconnect();
        ShowWindow(win, SW_SHOWNOACTIVATE);
        explain(L"Lost MIDI connection", L"Check the port and select Retry.");
        return;
    }
    last = (msg >> 16) & 127;
    sent = y >> 16;
    returned = -1;
    dirty = 1;
}
static void updateUI(void) {
    if (!dirty || sent < 0)
        return;
    WCHAR line[150];
    dirty = 0;
    StringCchPrintfW(line, ARRAYSIZE(line), L"Fader    %d     →     MIDI    %d      %s", last, sent,
                     sent == 64 ? L"·   Center" : L"");
    SetWindowText(reading, line);
    if (monitor)
        SetWindowText(feedback, returned == sent
                                    ? L"Signal received on “Tempo Links”."
                                    : L"Waiting for a matching signal on “Tempo Links”.");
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
        control(L"STATIC", L"Numark Mixtrack Pro II    /    Left tempo fader", 24, 18, 555, 26, 0,
                regular);
        status = control(L"STATIC", L"", 24, 53, 555, 38, 0, big);
        reading = control(L"STATIC", L"", 24, 98, 555, 24, 0, regular);
        feedback = control(L"STATIC", L"", 24, 127, 555, 26, 0, regular);
        hint = control(L"STATIC", L"", 24, 167, 555, 72, 0, regular);
        control(L"BUTTON", L"Retry", 24, 248, 184, 42, REFRESH, regular);
        control(L"BUTTON", L"Undo", 218, 248, 134, 42, UNDO, regular);
        control(L"BUTTON", L"Help", 362, 248, 112, 42, INFO, regular);
        control(L"BUTTON", L"Quit", 484, 248, 115, 42, CLOSE_APP, regular);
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
        if (LOWORD(wp) == REFRESH && !undoAtExit)
            beginSetup();
        if (LOWORD(wp) == UNDO && !portWorker) {
            if (!serato)
                serato = findSerato();
            if (serato) {
                restartAfterExit = 0;
                undoAtExit = 1;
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
                win,
                L"Serato is running. Quitting will stop the left fader correction. Quit anyway?",
                L"Mixtrack Tempo Fix", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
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
    HANDLE lock = CreateMutexW(NULL, FALSE, L"Local\\MixtrackMitteWin11");
    if (!lock || GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBox(NULL, L"Mixtrack Tempo Fix is already running.", L"Mixtrack Tempo Fix", MB_OK);
        return 1;
    }
    SetProcessDPIAware();
    WNDCLASSW c = {0};
    c.lpfnWndProc = handle;
    c.hInstance = instance;
    c.lpszClassName = L"MixtrackMitte";
    c.hCursor = LoadCursor(NULL, IDC_ARROW);
    c.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    c.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    if (!RegisterClass(&c))
        return 1;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    UINT dpi = GetDpiForSystem();
    RECT r = {0, 0, MulDiv(624, dpi, 96), MulDiv(314, dpi, 96)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    HWND h =
        CreateWindowW(c.lpszClassName, L"Mixtrack Tempo Fix", style, CW_USEDEFAULT, CW_USEDEFAULT,
                      r.right - r.left, r.bottom - r.top, NULL, NULL, instance, NULL);
    if (!h)
        return 1;
    if (!lstrcmpiA(args, "--restore")) {
        HANDLE current = findSerato();
        if (current) {
            CloseHandle(current);
            MessageBoxW(h, L"Close Serato before restoring your settings.", L"Mixtrack Tempo Fix",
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
