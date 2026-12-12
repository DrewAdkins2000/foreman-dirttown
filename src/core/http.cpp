#include "http.h"
#include "util.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <fstream>

#pragma comment(lib, "winhttp.lib")

namespace dtmm {

namespace {

struct Url {
    std::wstring host, path;
    INTERNET_PORT port = 443;
    bool secure = true;
};

bool CrackUrl(const std::string& url, Url& out) {
    std::wstring w = W(url);
    URL_COMPONENTS c = {};
    c.dwStructSize = sizeof c;
    wchar_t host[512], path[4096], extra[4096];
    c.lpszHostName = host; c.dwHostNameLength = 512;
    c.lpszUrlPath = path; c.dwUrlPathLength = 4096;
    c.lpszExtraInfo = extra; c.dwExtraInfoLength = 4096;
    if (!WinHttpCrackUrl(w.c_str(), 0, 0, &c)) return false;
    out.host.assign(host, c.dwHostNameLength);
    out.path.assign(path, c.dwUrlPathLength);
    out.path.append(extra, c.dwExtraInfoLength);
    if (out.path.empty()) out.path = L"/";
    out.port = c.nPort;
    out.secure = c.nScheme == INTERNET_SCHEME_HTTPS;
    return true;
}

HINTERNET Session() {
    static HINTERNET s = [] {
        std::wstring ua = W(Fmt("DirtTownModManager/%s", kVersion));
        HINTERNET h = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS, 0);
        if (!h) h = WinHttpOpen(ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (h) {
            DWORD protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | 0x00002000 /* TLS 1.3 */;
            if (!WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof protos)) {
                protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
                WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof protos);
            }
            DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
            WinHttpSetOption(h, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect);
            DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
            WinHttpSetOption(h, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof decomp);
        }
        return h;
    }();
    return s;
}

std::string LastErr(const char* what) {
    DWORD e = GetLastError();
    const char* name = "";
    switch (e) {
        case ERROR_WINHTTP_TIMEOUT: name = " (timed out)"; break;
        case ERROR_WINHTTP_NAME_NOT_RESOLVED: name = " (no internet, or the name did not resolve)"; break;
        case ERROR_WINHTTP_CANNOT_CONNECT: name = " (could not connect)"; break;
        case ERROR_WINHTTP_CONNECTION_ERROR: name = " (the connection dropped)"; break;
        case ERROR_WINHTTP_SECURE_FAILURE: name = " (a secure connection failed)"; break;
    }
    return Fmt("%s failed: error %lu%s", what, e, name);
}

struct Handles {
    HINTERNET connect = nullptr, request = nullptr;
    ~Handles() { if (request) WinHttpCloseHandle(request); if (connect) WinHttpCloseHandle(connect); }
};

bool Open(const std::string& method, const std::string& url, const Headers& headers, int timeoutMs, Handles& h, std::string& err) {
    Url u;
    if (!CrackUrl(url, u)) { err = "bad url: " + url; return false; }
    HINTERNET s = Session();
    if (!s) { err = LastErr("WinHttpOpen"); return false; }
    h.connect = WinHttpConnect(s, u.host.c_str(), u.port, 0);
    if (!h.connect) { err = LastErr("connect"); return false; }
    h.request = WinHttpOpenRequest(h.connect, W(method).c_str(), u.path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES, u.secure ? WINHTTP_FLAG_SECURE : 0);
    if (!h.request) { err = LastErr("open request"); return false; }
    WinHttpSetTimeouts(h.request, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    std::wstring hs;
    for (auto& kv : headers) hs += W(kv.first) + L": " + W(kv.second) + L"\r\n";
    if (!hs.empty()) WinHttpAddRequestHeaders(h.request, hs.c_str(), (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    return true;
}

void ReadHeaders(HINTERNET req, HttpResponse& r) {
    DWORD status = 0, sz = sizeof status;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    r.status = (int)status;
    DWORD n = 0;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &n, WINHTTP_NO_HEADER_INDEX);
    if (n) {
        std::wstring all(n / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, all.data(), &n, WINHTTP_NO_HEADER_INDEX)) {
            for (auto& line : Split(U(all), '\n')) {
                auto c = line.find(':');
                if (c == std::string::npos) continue;
                r.headers[Lower(Trim(line.substr(0, c)))] = Trim(line.substr(c + 1));
            }
        }
    }
}

}  // namespace

std::string UrlEncode(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += (char)c;
        else out += Fmt("%%%02X", c);
    }
    return out;
}

HttpResponse HttpRequest(const std::string& method, const std::string& url, const Headers& headers, const std::string& body, int timeoutMs) {
    HttpResponse r;
    Handles h;
    for (int attempt = 0; attempt < 2; attempt++) {
        r = HttpResponse();
        h.~Handles(); h.connect = h.request = nullptr;
        if (!Open(method, url, headers, timeoutMs, h, r.error)) return r;
        BOOL ok = WinHttpSendRequest(h.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(),
                                     (DWORD)body.size(), (DWORD)body.size(), 0);
        if (ok) ok = WinHttpReceiveResponse(h.request, nullptr);
        if (!ok) {
            r.error = LastErr("request");
            DWORD e = GetLastError();
            if (attempt == 0 && (e == ERROR_WINHTTP_CONNECTION_ERROR || e == ERROR_WINHTTP_TIMEOUT)) continue;   // one retry
            return r;
        }
        ReadHeaders(h.request, r);
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(h.request, &avail)) { r.error = LastErr("read"); break; }
            if (!avail) break;
            size_t at = r.body.size();
            r.body.resize(at + avail);
            DWORD got = 0;
            if (!WinHttpReadData(h.request, r.body.data() + at, avail, &got)) { r.error = LastErr("read"); r.body.resize(at); break; }
            r.body.resize(at + got);
        }
        return r;
    }
    return r;
}

bool HttpDownload(const std::string& url, const fs::path& file, const Headers& headers,
                  const std::function<void(uint64_t, uint64_t)>& progress, std::atomic<bool>* cancel, std::string* error) {
    Handles h;
    std::string err;
    if (!Open("GET", url, headers, 60000, h, err)) { if (error) *error = err; return false; }
    if (!WinHttpSendRequest(h.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(h.request, nullptr)) {
        if (error) *error = LastErr("download");
        return false;
    }
    HttpResponse r;
    ReadHeaders(h.request, r);
    if (!r.ok()) { if (error) *error = Fmt("download failed: the server answered %d", r.status); return false; }
    uint64_t total = 0;
    if (r.headers.count("content-length")) total = _strtoui64(r.headers["content-length"].c_str(), nullptr, 10);
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path part = file; part += L".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        if (!out) { if (error) *error = "cannot write " + U(part); return false; }
        std::vector<char> buf(256 * 1024);
        uint64_t done = 0;
        for (;;) {
            if (cancel && cancel->load()) { out.close(); fs::remove(part, ec); if (error) *error = "cancelled"; return false; }
            DWORD got = 0;
            if (!WinHttpReadData(h.request, buf.data(), (DWORD)buf.size(), &got)) {
                out.close(); fs::remove(part, ec);
                if (error) *error = LastErr("download");
                return false;
            }
            if (!got) break;
            out.write(buf.data(), got);
            done += got;
            if (progress) progress(done, total);
        }
        if (total && done != total) {
            out.close(); fs::remove(part, ec);
            if (error) *error = Fmt("download incomplete (%llu of %llu bytes)", (unsigned long long)done, (unsigned long long)total);
            return false;
        }
    }
    if (!MoveFileExW(part.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        if (error) *error = "cannot write " + U(file);
        return false;
    }
    return true;
}

// ------------------------------------------------------------------------------------------------ WebSocket
WebSocket::~WebSocket() { Close(); }

bool WebSocket::Connect(const std::string& url, std::string* error) {
    std::string u = url;
    if (StartsWith(u, "wss://")) u = "https://" + u.substr(6);
    else if (StartsWith(u, "ws://")) u = "http://" + u.substr(5);
    Url cu;
    if (!CrackUrl(u, cu)) { if (error) *error = "bad url"; return false; }
    HINTERNET s = WinHttpOpen(L"DirtTownModManager", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { if (error) *error = LastErr("WinHttpOpen"); return false; }
    session_ = s;
    connect_ = WinHttpConnect(s, cu.host.c_str(), cu.port, 0);
    if (!connect_) { if (error) *error = LastErr("connect"); return false; }
    request_ = WinHttpOpenRequest((HINTERNET)connect_, L"GET", cu.path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                  cu.secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request_) { if (error) *error = LastErr("open"); return false; }
    if (!WinHttpSetOption((HINTERNET)request_, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) ||
        !WinHttpSendRequest((HINTERNET)request_, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) ||
        !WinHttpReceiveResponse((HINTERNET)request_, nullptr)) {
        if (error) *error = LastErr("websocket");
        return false;
    }
    socket_ = WinHttpWebSocketCompleteUpgrade((HINTERNET)request_, 0);
    if (!socket_) { if (error) *error = LastErr("websocket upgrade"); return false; }
    WinHttpCloseHandle((HINTERNET)request_);
    request_ = nullptr;
    return true;
}
bool WebSocket::Send(const std::string& text) {
    if (!socket_) return false;
    return WinHttpWebSocketSend((HINTERNET)socket_, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, (PVOID)text.data(), (DWORD)text.size()) == NO_ERROR;
}
bool WebSocket::Receive(std::string& text, int timeoutMs) {
    if (!socket_) return false;
    DWORD to = (DWORD)timeoutMs;
    WinHttpSetOption((HINTERNET)socket_, WINHTTP_OPTION_RECEIVE_TIMEOUT, &to, sizeof to);
    text.clear();
    char buf[8192];
    for (;;) {
        DWORD got = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
        if (WinHttpWebSocketReceive((HINTERNET)socket_, buf, sizeof buf, &got, &type) != NO_ERROR) return false;
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return false;
        text.append(buf, got);
        if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) return true;
    }
}
void WebSocket::Close() {
    if (socket_) { WinHttpWebSocketClose((HINTERNET)socket_, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0); WinHttpCloseHandle((HINTERNET)socket_); socket_ = nullptr; }
    if (request_) { WinHttpCloseHandle((HINTERNET)request_); request_ = nullptr; }
    if (connect_) { WinHttpCloseHandle((HINTERNET)connect_); connect_ = nullptr; }
    if (session_) { WinHttpCloseHandle((HINTERNET)session_); session_ = nullptr; }
}

}  // namespace dtmm
