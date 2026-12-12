// HTTPS through WinHTTP (built into Windows): requests, downloads with progress, and a WebSocket for Nexus sign-in.
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace dtmm {

struct HttpResponse {
    int status = 0;                 // 0: no answer (see error)
    std::string body;
    std::string error;
    std::map<std::string, std::string> headers;   // lower-case names
    bool ok() const { return status >= 200 && status < 300; }
};

using Headers = std::vector<std::pair<std::string, std::string>>;

HttpResponse HttpRequest(const std::string& method, const std::string& url, const Headers& headers = {},
                         const std::string& body = "", int timeoutMs = 30000);

// Downloads url to file (written to file + ".part", renamed when complete). progress(done, total) may be called often;
// total is 0 when unknown. Returns false on error or when cancel became true.
bool HttpDownload(const std::string& url, const std::filesystem::path& file, const Headers& headers,
                  const std::function<void(uint64_t done, uint64_t total)>& progress, std::atomic<bool>* cancel,
                  std::string* error);

// A text WebSocket (wss://): connect, send, receive until a callback says stop.
class WebSocket {
public:
    ~WebSocket();
    bool Connect(const std::string& url, std::string* error);
    bool Send(const std::string& text);
    // Waits for the next text message; false on close/error/timeout.
    bool Receive(std::string& text, int timeoutMs);
    void Close();
private:
    void* session_ = nullptr;
    void* connect_ = nullptr;
    void* request_ = nullptr;
    void* socket_ = nullptr;
};

std::string UrlEncode(const std::string& s);

}  // namespace dtmm
