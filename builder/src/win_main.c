/* UTDC Wizard - minimal Win32 front end for the ROM builder.
 * Pick the UNDERTALE folder, pick where to save, press Build.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "build.h"
#include "win_crash.h"

#define IDC_GAMEDIR   101
#define IDC_BROWSE1   102
#define IDC_OUTFILE   103
#define IDC_BROWSE2   104
#define IDC_BUILD     105
#define IDC_PROGRESS  106
#define IDC_LOG       107
#define IDC_STATUS    108
#define IDC_FMT_GDI   109
#define IDC_FMT_CDI   110
#define IDC_BURNKIT   111
#define IDC_FMT_CDIDD 112
#define IDC_PAD       113
#define IDC_PADSIZE   114

#define WM_APP_LOG      (WM_APP + 1)
#define WM_APP_PROGRESS (WM_APP + 2)
#define WM_APP_DONE     (WM_APP + 3)

static HWND g_wnd, g_gameDir, g_outFile, g_build, g_progress, g_log, g_status, g_fmtGdi, g_fmtCdi, g_fmtCdiDD, g_burnKit, g_pad, g_padSize;
static int g_lastCdi = 0, g_lastKit = 0, g_lastPad = 0; /* g_lastCdi: 0 gdi, 1 audio/data cdi, 2 data/data cdi */
static HFONT g_font;
static volatile LONG g_running = 0;
static BuildContext g_ctx;

typedef struct { double frac; wchar_t text[256]; } ProgressMsg;

static void appendLog(const wchar_t* line) {
    int len = GetWindowTextLengthW(g_log);
    SendMessageW(g_log, EM_SETSEL, (WPARAM) len, (LPARAM) len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM) line);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM) L"\r\n");
}

static wchar_t* utf8ToWide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t* w = (wchar_t*) malloc(sizeof(wchar_t) * (size_t) (n > 0 ? n : 1));
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n); else w[0] = 0;
    return w;
}

/* Paths are handed to the C runtime as ANSI; use 8.3 short names when a path
   contains characters outside the ANSI code page. */
static char* pathForCrt(const wchar_t* w, int mustExist) {
    wchar_t shortBuf[MAX_PATH * 2];
    const wchar_t* use = w;
    if (mustExist && GetShortPathNameW(w, shortBuf, MAX_PATH * 2)) use = shortBuf;
    int n = WideCharToMultiByte(CP_ACP, 0, use, -1, NULL, 0, NULL, NULL);
    char* s = (char*) malloc((size_t) (n > 0 ? n : 1));
    if (n > 0) WideCharToMultiByte(CP_ACP, 0, use, -1, s, n, NULL, NULL); else s[0] = 0;
    return s;
}

static void onLog(void* user, const char* line) {
    (void) user;
    PostMessageW(g_wnd, WM_APP_LOG, 0, (LPARAM) utf8ToWide(line));
}

static void onProgress(void* user, double frac, const char* status) {
    (void) user;
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (now - last < 50 && frac < 1.0) return;
    last = now;
    ProgressMsg* m = (ProgressMsg*) malloc(sizeof(ProgressMsg));
    m->frac = frac;
    MultiByteToWideChar(CP_UTF8, 0, status, -1, m->text, 255);
    m->text[255] = 0;
    PostMessageW(g_wnd, WM_APP_PROGRESS, 0, (LPARAM) m);
}

typedef struct { char* gameDir; char* outPath; int cdi; int burnKit; int padMb; } Job;

static DWORD WINAPI worker(LPVOID p) {
    Job* job = (Job*) p;
    BuildOptions o;
    memset(&o, 0, sizeof o);
    o.gameDir = job->gameDir;
    o.outPath = job->outPath;
    o.format = job->cdi == 2 ? DISC_FORMAT_CDI_DATA_DATA : job->cdi ? DISC_FORMAT_CDI : DISC_FORMAT_GDI;
    o.burnKit = job->burnKit;
    o.padMb = job->padMb;
    memset(&g_ctx, 0, sizeof g_ctx);
    g_ctx.log = onLog;
    g_ctx.progress = onProgress;
    int rc = utdc_build(&g_ctx, &o);
    free(job->gameDir); free(job->outPath); free(job);
    PostMessageW(g_wnd, WM_APP_DONE, (WPARAM) rc, 0);
    return 0;
}

static int fileExistsW(const wchar_t* path) {
    DWORD a = GetFileAttributesW(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void startBuild(void) {
    wchar_t dir[MAX_PATH * 2], out[MAX_PATH * 2], probe[MAX_PATH * 2 + 16];
    GetWindowTextW(g_gameDir, dir, MAX_PATH * 2);
    GetWindowTextW(g_outFile, out, MAX_PATH * 2);
    size_t dl = wcslen(dir);
    while (dl > 0 && (dir[dl - 1] == L'\\' || dir[dl - 1] == L'/')) dir[--dl] = 0;
    swprintf(probe, MAX_PATH * 2 + 16, L"%ls\\data.win", dir);
    if (!fileExistsW(probe)) {
        MessageBoxW(g_wnd, L"That folder doesn't contain data.win.\n\nChoose the folder where UNDERTALE is installed (it contains UNDERTALE.exe and data.win).\nIn Steam: right-click UNDERTALE > Manage > Browse local files.", L"UTDC Wizard", MB_ICONWARNING);
        return;
    }
    if (!out[0]) { MessageBoxW(g_wnd, L"Choose where to save the Dreamcast image.", L"UTDC Wizard", MB_ICONWARNING); return; }
    int cdi = SendMessageW(g_fmtCdiDD, BM_GETCHECK, 0, 0) == BST_CHECKED ? 2 : SendMessageW(g_fmtCdi, BM_GETCHECK, 0, 0) == BST_CHECKED ? 1 : 0;
    int kit = cdi && SendMessageW(g_burnKit, BM_GETCHECK, 0, 0) == BST_CHECKED;
    int padMb = cdi && SendMessageW(g_pad, BM_GETCHECK, 0, 0) == BST_CHECKED
              ? (SendMessageW(g_padSize, CB_GETCURSEL, 0, 0) == 1 ? 650 : 700) : 0;
    const wchar_t* ext = cdi ? L".cdi" : L".gdi";
    size_t ol = wcslen(out);
    if (ol >= 4 && (_wcsicmp(out + ol - 4, L".gdi") == 0 || _wcsicmp(out + ol - 4, L".cdi") == 0)) out[ol - 4] = 0;
    wcscat(out, ext); SetWindowTextW(g_outFile, out);

    /* the output folder must exist for short-name conversion */
    wchar_t outDir[MAX_PATH * 2];
    wcscpy(outDir, out);
    wchar_t* slash = wcsrchr(outDir, L'\\');
    if (slash) *slash = 0;
    CreateDirectoryW(outDir, NULL);
    char* outDirA = pathForCrt(outDir, 1);
    char* outA = (char*) malloc(strlen(outDirA) + MAX_PATH * 2);
    char* nameA = pathForCrt(slash ? slash + 1 : out, 0);
    sprintf(outA, "%s\\%s", outDirA, nameA);
    free(outDirA); free(nameA);

    Job* job = (Job*) malloc(sizeof(Job));
    job->gameDir = pathForCrt(dir, 1);
    job->outPath = outA;
    job->cdi = cdi; job->burnKit = kit; job->padMb = padMb;
    g_lastCdi = cdi; g_lastKit = kit; g_lastPad = padMb;
    SetWindowTextW(g_log, L"");
    SendMessageW(g_progress, PBM_SETPOS, 0, 0);
    InterlockedExchange(&g_running, 1);
    SetWindowTextW(g_build, L"Cancel");
    EnableWindow(g_gameDir, FALSE); EnableWindow(g_outFile, FALSE);
    HANDLE t = CreateThread(NULL, 16 * 1024 * 1024, worker, job, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (t) CloseHandle(t);
}

static void browseFolder(void) {
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof bi);
    bi.hwndOwner = g_wnd;
    bi.lpszTitle = L"Select the UNDERTALE install folder (contains data.win)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t path[MAX_PATH];
        if (SHGetPathFromIDListW(pidl, path)) SetWindowTextW(g_gameDir, path);
        CoTaskMemFree(pidl);
    }
}

static void browseSave(void) {
    wchar_t file[MAX_PATH * 2];
    GetWindowTextW(g_outFile, file, MAX_PATH * 2);
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g_wnd;
    int cdi = SendMessageW(g_fmtCdi, BM_GETCHECK, 0, 0) == BST_CHECKED || SendMessageW(g_fmtCdiDD, BM_GETCHECK, 0, 0) == BST_CHECKED;
    ofn.lpstrFilter = cdi ? L"CD-R image for burning (*.cdi)\0*.cdi\0" : L"Dreamcast GD-ROM image (*.gdi)\0*.gdi\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrDefExt = cdi ? L"cdi" : L"gdi";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = cdi ? L"Save the CD-R image" : L"Save the Dreamcast image (a few extra track files go next to it)";
    if (GetSaveFileNameW(&ofn)) SetWindowTextW(g_outFile, file);
}

static HWND mk(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(cls == WC_EDITW ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, g_wnd, (HMENU) (INT_PTR) id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM) g_font, TRUE);
    return c;
}

static void guessDefaults(void) {
    static const wchar_t* candidates[] = {
        L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Undertale",
        L"C:\\Program Files\\Steam\\steamapps\\common\\Undertale",
        L"C:\\GOG Games\\Undertale",
        L"C:\\Program Files (x86)\\GOG Galaxy\\Games\\Undertale",
    };
    wchar_t exeDir[MAX_PATH], probe[MAX_PATH + 16];
    GetModuleFileNameW(NULL, exeDir, MAX_PATH);
    wchar_t* s = wcsrchr(exeDir, L'\\');
    if (s) *s = 0;
    swprintf(probe, MAX_PATH + 16, L"%ls\\data.win", exeDir);
    if (fileExistsW(probe)) SetWindowTextW(g_gameDir, exeDir);
    else {
        swprintf(probe, MAX_PATH + 16, L"%ls\\Undertale\\data.win", exeDir);
        if (fileExistsW(probe)) { wcscat(exeDir, L"\\Undertale"); SetWindowTextW(g_gameDir, exeDir); }
        else for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
            swprintf(probe, MAX_PATH + 16, L"%ls\\data.win", candidates[i]);
            if (fileExistsW(probe)) { SetWindowTextW(g_gameDir, candidates[i]); break; }
        }
    }
    wchar_t out[MAX_PATH * 2];
    GetModuleFileNameW(NULL, out, MAX_PATH);
    s = wcsrchr(out, L'\\');
    if (s) *s = 0;
    wcscat(out, L"\\UNDERTALE-DC\\UNDERTALE.gdi");
    SetWindowTextW(g_outFile, out);
}

static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_wnd = h;
        NONCLIENTMETRICSW ncm; ncm.cbSize = sizeof ncm;
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
        g_font = CreateFontIndirectW(&ncm.lfMessageFont);
        mk(L"STATIC", L"UNDERTALE \x2192 Sega Dreamcast image builder. Uses your own copy of the game; nothing is downloaded.", 0, 14, 12, 560, 20, 0);
        mk(L"STATIC", L"1. Your UNDERTALE folder (contains data.win):", 0, 14, 44, 400, 18, 0);
        g_gameDir = mk(WC_EDITW, L"", ES_AUTOHSCROLL, 14, 64, 470, 24, IDC_GAMEDIR);
        mk(L"BUTTON", L"Browse...", BS_PUSHBUTTON, 492, 63, 84, 26, IDC_BROWSE1);
        mk(L"STATIC", L"2. Save the Dreamcast image as:", 0, 14, 98, 400, 18, 0);
        g_outFile = mk(WC_EDITW, L"", ES_AUTOHSCROLL, 14, 118, 470, 24, IDC_OUTFILE);
        mk(L"BUTTON", L"Browse...", BS_PUSHBUTTON, 492, 117, 84, 26, IDC_BROWSE2);
        mk(L"STATIC", L"3. Play it on:", 0, 14, 152, 120, 18, 0);
        g_fmtGdi = mk(L"BUTTON", L"Emulator or GDEMU/ODE (.gdi)", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 130, 150, 220, 20, IDC_FMT_GDI);
        g_fmtCdi = mk(L"BUTTON", L"Burned CD-R on a real Dreamcast, Audio/Data (.cdi)", BS_AUTORADIOBUTTON, 130, 172, 400, 20, IDC_FMT_CDI);
        g_fmtCdiDD = mk(L"BUTTON", L"Burned CD-R, Data/Data (.cdi) - try this if Audio/Data won't boot", BS_AUTORADIOBUTTON, 130, 194, 440, 20, IDC_FMT_CDIDD);
        g_burnKit = mk(L"BUTTON", L"Also make files for burning on a Mac or Linux PC", BS_AUTOCHECKBOX | WS_GROUP | WS_TABSTOP, 148, 216, 400, 20, IDC_BURNKIT);
        g_pad = mk(L"BUTTON", L"Faster loading: put the game on the outer edge of a", BS_AUTOCHECKBOX | WS_TABSTOP, 148, 239, 330, 20, IDC_PAD);
        g_padSize = mk(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 480, 237, 96, 120, IDC_PADSIZE);
        SendMessageW(g_padSize, CB_ADDSTRING, 0, (LPARAM) L"700 MB CD-R");
        SendMessageW(g_padSize, CB_ADDSTRING, 0, (LPARAM) L"650 MB CD-R");
        SendMessageW(g_padSize, CB_SETCURSEL, 0, 0);
        SendMessageW(g_pad, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(g_fmtGdi, BM_SETCHECK, BST_CHECKED, 0);
        EnableWindow(g_burnKit, FALSE);
        EnableWindow(g_pad, FALSE);
        EnableWindow(g_padSize, FALSE);
        g_build = mk(L"BUTTON", L"4. Build", BS_DEFPUSHBUTTON, 14, 270, 120, 32, IDC_BUILD);
        g_status = mk(L"STATIC", L"Ready.", SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS, 146, 278, 430, 18, IDC_STATUS);
        g_progress = mk(PROGRESS_CLASSW, L"", 0, 14, 312, 562, 18, IDC_PROGRESS);
        SendMessageW(g_progress, PBM_SETRANGE, 0, MAKELPARAM(0, 1000));
        g_log = mk(WC_EDITW, L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, 14, 340, 562, 146, IDC_LOG);
        guessDefaults();
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_BROWSE1: browseFolder(); break;
        case IDC_BROWSE2: browseSave(); break;
        case IDC_FMT_GDI:
        case IDC_FMT_CDI:
        case IDC_FMT_CDIDD: {
            int cdi = LOWORD(wp) != IDC_FMT_GDI;
            EnableWindow(g_burnKit, cdi);
            EnableWindow(g_pad, cdi);
            EnableWindow(g_padSize, cdi);
            wchar_t out[MAX_PATH * 2];
            GetWindowTextW(g_outFile, out, MAX_PATH * 2);
            size_t ol = wcslen(out);
            if (ol >= 4 && (_wcsicmp(out + ol - 4, L".gdi") == 0 || _wcsicmp(out + ol - 4, L".cdi") == 0)) {
                wcscpy(out + ol - 4, cdi ? L".cdi" : L".gdi");
                SetWindowTextW(g_outFile, out);
            }
            break;
        }
        case IDC_BUILD:
            if (g_running) { g_ctx.cancel = 1; SetWindowTextW(g_status, L"Cancelling..."); }
            else startBuild();
            break;
        }
        return 0;
    case WM_APP_LOG: {
        wchar_t* w = (wchar_t*) lp;
        appendLog(w);
        free(w);
        return 0;
    }
    case WM_APP_PROGRESS: {
        ProgressMsg* m = (ProgressMsg*) lp;
        SendMessageW(g_progress, PBM_SETPOS, (WPARAM) (m->frac * 1000), 0);
        SetWindowTextW(g_status, m->text);
        free(m);
        return 0;
    }
    case WM_APP_DONE:
        InterlockedExchange(&g_running, 0);
        SetWindowTextW(g_build, L"4. Build");
        EnableWindow(g_gameDir, TRUE); EnableWindow(g_outFile, TRUE);
        if (wp == 0 && g_lastCdi) {
            SendMessageW(g_progress, PBM_SETPOS, 1000, 0);
            SetWindowTextW(g_status, L"Done! Burn the .cdi to a CD-R (see the message).");
            wchar_t msgText[1200];
            swprintf(msgText, 1200,
                L"The CD-R image (%ls) is ready.\n\n"
                L"On Windows: burn UNDERTALE.cdi to a good-quality %ls CD-R at 4x-8x with DiscJuggler, or with ImgBurn after installing its Padus CDI plugin (\"Write image file to disc\"). Burn it as it is: don't convert it to another layout.%ls\n\n"
                L"The Dreamcast must support CD-R discs (MIL-CD); most consoles do, some made from late 2000 on don't.%ls",
                g_lastCdi == 2 ? L"Data/Data" : L"Audio/Data",
                g_lastPad == 650 ? L"650 MB (74 min) or larger" : L"700 MB",
                g_lastKit ? L"\n\nOn a Mac or Linux PC: copy the burn-kit folder there and follow burn-kit\\README.txt." : L"",
                g_lastCdi == 2 ? L"" : L"\n\nIf this disc doesn't boot on your console, build the Data/Data version and try that.");
            MessageBoxW(h, msgText, L"UTDC Wizard", MB_ICONINFORMATION);
        } else if (wp == 0) {
            SendMessageW(g_progress, PBM_SETPOS, 1000, 0);
            SetWindowTextW(g_status, L"Done! Open the .gdi in your emulator, or copy the folder to a GDEMU SD card.");
            MessageBoxW(h, L"The Dreamcast image is ready.\n\nOpen UNDERTALE.gdi in Redream or Flycast, or copy the whole output folder to your GDEMU/MODE SD card.\nKeep the .gdi together with the track files.", L"UTDC Wizard", MB_ICONINFORMATION);
        } else {
            SetWindowTextW(g_status, g_ctx.cancel ? L"Cancelled." : L"Build failed - see the log above.");
        }
        return 0;
    case WM_CLOSE:
        if (g_running) { g_ctx.cancel = 1; return 0; }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
    (void) prev; (void) cmd;
    win_crash_install();
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH) (COLOR_BTNFACE + 1);
    wc.lpszClassName = L"UtdcWizard";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);
    RECT r = { 0, 0, 590, 500 };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX), FALSE);
    HWND w = CreateWindowExW(0, L"UtdcWizard", L"UTDC Wizard - UNDERTALE for Dreamcast", WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX),
                             CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    ShowWindow(w, show);
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(w, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    CoUninitialize();
    return 0;
}
