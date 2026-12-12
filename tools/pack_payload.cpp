// pack_payload <folder> <out.bin> [--store]
// Packs every file under <folder> into one blob for the setup exe (RCDATA "PAYLOAD").
//
// Blob format (little endian):
//   char[8]  "DTMMPAY1"
//   uint32   flags            bit 0: body is compressed (Windows Compression API, LZMS, buffer mode)
//   uint64   bodySize         size of the body once decompressed
//   uint64   storedSize       size of the body as stored after this header
//   body:
//     uint32 fileCount
//     per file: uint32 pathLen, char[pathLen] utf-8 relative path ('/' separators),
//               uint64 size, uint8[size] bytes
#include <windows.h>
#include <compressapi.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#pragma comment(lib, "cabinet.lib")

namespace fs = std::filesystem;

static std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

template <class T> static void Put(std::vector<uint8_t>& b, T v) {
    const uint8_t* p = (const uint8_t*)&v;
    b.insert(b.end(), p, p + sizeof(T));
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        fwprintf(stderr, L"usage: pack_payload <folder> <out.bin> [--store]\n");
        return 2;
    }
    fs::path root = argv[1], out = argv[2];
    bool store = argc > 3 && std::wstring(argv[3]) == L"--store";
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        fwprintf(stderr, L"pack_payload: not a folder: %s\n", root.c_str());
        return 1;
    }

    std::vector<fs::path> files;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec))
        if (it->is_regular_file()) files.push_back(it->path());
    if (ec) {
        fwprintf(stderr, L"pack_payload: cannot list %s\n", root.c_str());
        return 1;
    }
    std::sort(files.begin(), files.end());

    std::vector<uint8_t> body;
    Put<uint32_t>(body, (uint32_t)files.size());
    for (const fs::path& f : files) {
        std::string rel = Utf8(fs::relative(f, root).wstring());
        std::replace(rel.begin(), rel.end(), '\\', '/');
        std::ifstream in(f, std::ios::binary);
        std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!in && !in.eof()) {
            fwprintf(stderr, L"pack_payload: cannot read %s\n", f.c_str());
            return 1;
        }
        Put<uint32_t>(body, (uint32_t)rel.size());
        body.insert(body.end(), rel.begin(), rel.end());
        Put<uint64_t>(body, (uint64_t)data.size());
        body.insert(body.end(), data.begin(), data.end());
        printf("  %-70s %10llu\n", rel.c_str(), (unsigned long long)data.size());
    }

    std::vector<uint8_t> stored;
    uint32_t flags = 0;
    if (!store) {
        COMPRESSOR_HANDLE c = nullptr;
        if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &c)) {
            fprintf(stderr, "pack_payload: CreateCompressor failed (%lu)\n", GetLastError());
            return 1;
        }
        SIZE_T need = 0;
        Compress(c, body.data(), body.size(), nullptr, 0, &need);
        stored.resize(need);
        SIZE_T got = 0;
        if (!Compress(c, body.data(), body.size(), stored.data(), stored.size(), &got)) {
            fprintf(stderr, "pack_payload: Compress failed (%lu)\n", GetLastError());
            CloseCompressor(c);
            return 1;
        }
        CloseCompressor(c);
        stored.resize(got);
        flags |= 1;
    } else {
        stored = body;
    }

    std::vector<uint8_t> blob;
    const char magic[8] = {'D', 'T', 'M', 'M', 'P', 'A', 'Y', '1'};
    blob.insert(blob.end(), magic, magic + 8);
    Put<uint32_t>(blob, flags);
    Put<uint64_t>(blob, (uint64_t)body.size());
    Put<uint64_t>(blob, (uint64_t)stored.size());
    blob.insert(blob.end(), stored.begin(), stored.end());

    fs::create_directories(out.parent_path(), ec);
    std::ofstream o(out, std::ios::binary | std::ios::trunc);
    o.write((const char*)blob.data(), (std::streamsize)blob.size());
    o.close();
    if (!o) {
        fwprintf(stderr, L"pack_payload: cannot write %s\n", out.c_str());
        return 1;
    }
    printf("pack_payload: %zu files, %llu bytes -> %llu bytes\n", files.size(), (unsigned long long)body.size(),
           (unsigned long long)blob.size());
    return 0;
}
