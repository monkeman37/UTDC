/* Crash reporter for the Windows builders (no-ops elsewhere).
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef UTDC_WIN_CRASH_H
#define UTDC_WIN_CRASH_H
#ifdef _WIN32
void win_crash_install(void);
void win_crash_stage(const char* stage);   /* stage name shown in the report (static string) */
#else
static inline void win_crash_install(void) {}
static inline void win_crash_stage(const char* stage) { (void)stage; }
#endif
#endif
