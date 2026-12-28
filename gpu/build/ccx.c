// SPDX-License-Identifier: AGPL-3.0-or-later
/* ccx.c: starts the compiler of the same name from the folder CCX_BIN and adds -marm64x, but not to a call with -E (clang refuses both together). The rest of the command line goes on as it is. */
#include <windows.h>
#include <stdio.h>
#include <wchar.h>
int wmain(int c, wchar_t **v) {
   wchar_t me[MAX_PATH], bin[MAX_PATH]; static wchar_t cmd[32768]; GetModuleFileNameW(NULL, me, MAX_PATH); const wchar_t *n = wcsrchr(me, L'\\') + 1, *r = GetCommandLineW(); int e = 0;
   if (!GetEnvironmentVariableW(L"CCX_BIN", bin, MAX_PATH)) { fputs("ccx: no CCX_BIN\n", stderr); return 97; }
   for (int i = 1; i < c; i++) e |= !wcscmp(v[i], L"-E");
   if (*r == L'"') { r = wcschr(r + 1, L'"') + 1; } else while (*r && *r != L' ' && *r != L'\t') r++;      /* past argv[0] */
   if (_snwprintf(cmd, 32767, L"\"%ls/%ls\"%ls%ls", bin, n, e ? L"" : L" -marm64x", r) < 0) { fputs("ccx: too long\n", stderr); return 98; }
   STARTUPINFOW s = {sizeof s}; PROCESS_INFORMATION p; DWORD x = 99; if (!CreateProcessW(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &s, &p)) { fprintf(stderr, "ccx: error %lu\n", GetLastError()); return 99; }
   WaitForSingleObject(p.hProcess, INFINITE); GetExitCodeProcess(p.hProcess, &x); return (int)x;
}
