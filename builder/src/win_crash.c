/* Crash reporter for the Windows builders: if the program crashes, the exception and where it
 * happened are written to utdc-crash.txt next to the exe (and to stderr), so a report can be
 * traced back to the source.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "win_crash.h"

static volatile const char* g_stage = "starting";
void win_crash_stage(const char* stage) { g_stage = stage; }

static LONG WINAPI on_crash(EXCEPTION_POINTERS* ep) {
    char path[MAX_PATH + 32];
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);
    char* s = strrchr(path, '\\');
    if (s) s[1] = 0; else path[0] = 0;
    (void)n;
    strcat(path, "utdc-crash.txt");

    const EXCEPTION_RECORD* er = ep->ExceptionRecord;
    uintptr_t addr = (uintptr_t)er->ExceptionAddress;
    HMODULE mod = NULL;
    char modName[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)addr, &mod) && mod)
        GetModuleFileNameA(mod, modName, MAX_PATH);
    char msg[1024];
    snprintf(msg, sizeof msg,
             "UTDC builder %s crashed.\r\n"
             "exception 0x%08lX at %p (%s + 0x%llX)\r\n"
             "access: %s %p\r\n"
             "stage: %s\r\n"
             "Please send this file with your bug report.\r\n",
             UTDC_VERSION, (unsigned long)er->ExceptionCode, (void*)addr, modName,
             (unsigned long long)(addr - (uintptr_t)mod),
             er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2 ? (er->ExceptionInformation[0] ? "write" : "read") : "-",
             er->NumberParameters >= 2 ? (void*)er->ExceptionInformation[1] : NULL,
             (const char*)g_stage);
    FILE* f = fopen(path, "wb");
    if (f) { fputs(msg, f); fclose(f); }
    fputs(msg, stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

void win_crash_install(void) {
    SetUnhandledExceptionFilter(on_crash);
    ULONG guarantee = 64 * 1024;   /* room for the handler on stack overflow */
    SetThreadStackGuarantee(&guarantee);
}
#endif
