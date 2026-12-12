#include <windows.h>
#include <cstdio>
int wmain() { FILE* f = _wfopen(L"fakesetup_ran.txt", L"w"); if (f) { fwprintf(f, L"%s\n", GetCommandLineW()); fclose(f); } return 0; }
