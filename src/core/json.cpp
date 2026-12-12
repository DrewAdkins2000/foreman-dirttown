#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dtmm {

static const Json kNull;

struct JsonParser {
    const char* p;
    const char* end;
    std::string err;

    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; }
    bool fail(const char* m) { if (err.empty()) err = m; return false; }

    static void putUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) out += (char)cp;
        else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
        else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
    }
    bool hex4(unsigned& v) {
        if (end - p < 4) return false;
        v = 0;
        for (int i = 0; i < 4; i++) {
            char c = *p++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return false;
        }
        return true;
    }
    bool string(std::string& out) {
        if (p >= end || *p != '"') return fail("expected a string");
        p++;
        while (p < end && *p != '"') {
            char c = *p++;
            if (c != '\\') { out += c; continue; }
            if (p >= end) return fail("bad escape");
            char e = *p++;
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp;
                    if (!hex4(cp)) return fail("bad \\u escape");
                    if (cp >= 0xD800 && cp < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                        const char* save = p;
                        p += 2;
                        unsigned lo;
                        if (hex4(lo) && lo >= 0xDC00 && lo < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else p = save;
                    }
                    if (cp >= 0xD800 && cp < 0xE000) cp = 0xFFFD;
                    putUtf8(out, cp);
                    break;
                }
                default: return fail("bad escape");
            }
        }
        if (p >= end) return fail("unterminated string");
        p++;
        return true;
    }
    bool value(Json& v, int depth) {
        if (depth > 200) return fail("too deep");
        ws();
        if (p >= end) return fail("unexpected end");
        char c = *p;
        if (c == '{') {
            p++; v.t_ = Json::Object;
            ws();
            if (p < end && *p == '}') { p++; return true; }
            for (;;) {
                ws();
                std::string k;
                if (!string(k)) return false;
                ws();
                if (p >= end || *p != ':') return fail("expected ':'");
                p++;
                Json child;
                if (!value(child, depth + 1)) return false;
                v.o_.emplace_back(std::move(k), std::move(child));
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            p++; v.t_ = Json::Array;
            ws();
            if (p < end && *p == ']') { p++; return true; }
            for (;;) {
                Json child;
                if (!value(child, depth + 1)) return false;
                v.a_.push_back(std::move(child));
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == ']') { p++; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') { v.t_ = Json::String; return string(v.s_); }
        if (end - p >= 4 && !strncmp(p, "true", 4)) { p += 4; v.t_ = Json::Bool; v.b_ = true; return true; }
        if (end - p >= 5 && !strncmp(p, "false", 5)) { p += 5; v.t_ = Json::Bool; v.b_ = false; return true; }
        if (end - p >= 4 && !strncmp(p, "null", 4)) { p += 4; v.t_ = Json::Null; return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            char* e = nullptr;
            std::string tmp(p, (size_t)std::min<ptrdiff_t>(end - p, 64));
            double d = strtod(tmp.c_str(), &e);
            if (e == tmp.c_str()) return fail("bad number");
            p += (e - tmp.c_str());
            v.t_ = Json::Number; v.n_ = d;
            return true;
        }
        return fail("unexpected character");
    }
};

Json Json::parse(const std::string& text, std::string* err) {
    JsonParser ps{text.data(), text.data() + text.size(), {}};
    Json v;
    if (!ps.value(v, 0)) {
        if (err) *err = ps.err + " at offset " + std::to_string(ps.p - text.data());
        return Json();
    }
    if (err) err->clear();
    return v;
}

const Json& Json::operator[](const char* key) const {
    if (t_ != Object) return kNull;
    for (auto& kv : o_) if (kv.first == key) return kv.second;
    return kNull;
}
const Json& Json::operator[](size_t i) const {
    if (t_ != Array || i >= a_.size()) return kNull;
    return a_[i];
}
bool Json::has(const char* key) const {
    if (t_ != Object) return false;
    for (auto& kv : o_) if (kv.first == key) return true;
    return false;
}
std::string Json::str(const std::string& def) const {
    if (t_ == String) return s_;
    if (t_ == Number) {
        if (std::floor(n_) == n_ && std::fabs(n_) < 1e15) return std::to_string((long long)n_);
        char b[64]; snprintf(b, sizeof b, "%g", n_); return b;
    }
    if (t_ == Bool) return b_ ? "true" : "false";
    return def;
}
double Json::num(double def) const {
    if (t_ == Number) return n_;
    if (t_ == String && !s_.empty()) {
        char* e = nullptr;
        double d = strtod(s_.c_str(), &e);
        if (e && *e == 0) return d;
    }
    if (t_ == Bool) return b_ ? 1 : 0;
    return def;
}
bool Json::boolean(bool def) const {
    if (t_ == Bool) return b_;
    if (t_ == Number) return n_ != 0;
    if (t_ == String) return s_ == "true" || s_ == "1";
    return def;
}
Json& Json::set(const std::string& key, Json v) {
    if (t_ != Object) { *this = object(); }
    for (auto& kv : o_) if (kv.first == key) { kv.second = std::move(v); return kv.second; }
    o_.emplace_back(key, std::move(v));
    return o_.back().second;
}
Json& Json::push(Json v) {
    if (t_ != Array) { *this = array(); }
    a_.push_back(std::move(v));
    return a_.back();
}
void Json::erase(const std::string& key) {
    for (size_t i = 0; i < o_.size(); i++) if (o_[i].first == key) { o_.erase(o_.begin() + i); return; }
}
Json& Json::at(const std::string& key) {
    if (t_ != Object) *this = object();
    for (auto& kv : o_) if (kv.first == key) return kv.second;
    o_.emplace_back(key, Json());
    return o_.back().second;
}

std::string JsonEscape(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); out += b; }
                else out += (char)c;
        }
    }
    return out + "\"";
}

void Json::dumpTo(std::string& out, bool pretty, int depth) const {
    auto nl = [&](int d) { if (pretty) { out += '\n'; out.append(d * 2, ' '); } };
    switch (t_) {
        case Null: out += "null"; break;
        case Bool: out += b_ ? "true" : "false"; break;
        case Number: out += str(); break;
        case String: out += JsonEscape(s_); break;
        case Array:
            out += '[';
            for (size_t i = 0; i < a_.size(); i++) {
                if (i) out += ',';
                nl(depth + 1);
                a_[i].dumpTo(out, pretty, depth + 1);
            }
            if (!a_.empty()) nl(depth);
            out += ']';
            break;
        case Object:
            out += '{';
            for (size_t i = 0; i < o_.size(); i++) {
                if (i) out += ',';
                nl(depth + 1);
                out += JsonEscape(o_[i].first);
                out += pretty ? ": " : ":";
                o_[i].second.dumpTo(out, pretty, depth + 1);
            }
            if (!o_.empty()) nl(depth);
            out += '}';
            break;
    }
}
std::string Json::dump(bool pretty) const {
    std::string out;
    dumpTo(out, pretty, 0);
    return out;
}

}  // namespace dtmm
