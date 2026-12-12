// MoveReplace with a file in the folder held open (as an antivirus scan does): must still install the folder.
#include "../../src/core/util.h"
#include <windows.h>
#include <cstdio>
#include <thread>
namespace fs = std::filesystem;
int main() {
    fs::path root = fs::temp_directory_path() / L"fm_move_test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / L"staged" / L"cat335f" / L"official", ec);
    FILE* f = _wfopen((root / L"staged" / L"cat335f" / L"official" / L"cat335f.toml").c_str(), L"wb");
    fputs("name = \"CAT 335F\"\n", f);
    fclose(f);
    // a reader holds the file open (shares read, not delete), released after 1.5 s
    HANDLE h = CreateFileW((root / L"staged" / L"cat335f" / L"official" / L"cat335f.toml").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    std::thread t([h] { Sleep(1500); CloseHandle(h); });
    std::string err;
    DWORD t0 = GetTickCount();
    bool ok = dtmm::MoveReplace(root / L"staged" / L"cat335f", root / L"mods" / L"cat335f", &err);
    DWORD ms = GetTickCount() - t0;
    t.join();
    bool there = fs::exists(root / L"mods" / L"cat335f" / L"official" / L"cat335f.toml", ec);
    printf("held open: ok=%d in %lu ms, installed=%d, err=%s\n", ok, ms, there, err.c_str());
    // held open the whole time: must fall back to copying
    fs::create_directories(root / L"staged2" / L"m", ec);
    f = _wfopen((root / L"staged2" / L"m" / L"a.txt").c_str(), L"wb"); fputs("x", f); fclose(f);
    HANDLE h2 = CreateFileW((root / L"staged2" / L"m" / L"a.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    t0 = GetTickCount();
    ok = dtmm::MoveReplace(root / L"staged2" / L"m", root / L"mods" / L"m", &err);
    ms = GetTickCount() - t0;
    there = fs::exists(root / L"mods" / L"m" / L"a.txt", ec);
    CloseHandle(h2);
    printf("held all along: ok=%d in %lu ms, installed=%d, err=%s\n", ok, ms, there, err.c_str());
    fs::remove_all(root, ec);
    return 0;
}
