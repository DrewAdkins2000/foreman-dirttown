// A small JSON value: parse, read with defaults, build and write. Enough for the Nexus Mods API and our own files.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace dtmm {

class Json {
public:
    enum Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool b) : t_(Bool), b_(b) {}
    Json(int v) : t_(Number), n_(v) {}
    Json(int64_t v) : t_(Number), n_((double)v) {}
    Json(double v) : t_(Number), n_(v) {}
    Json(const char* s) : t_(String), s_(s) {}
    Json(std::string s) : t_(String), s_(std::move(s)) {}
    static Json array() { Json j; j.t_ = Array; return j; }
    static Json object() { Json j; j.t_ = Object; return j; }

    static Json parse(const std::string& text, std::string* err = nullptr);
    std::string dump(bool pretty = false) const;

    Type type() const { return t_; }
    bool isNull() const { return t_ == Null; }
    bool isObject() const { return t_ == Object; }
    bool isArray() const { return t_ == Array; }
    bool isString() const { return t_ == String; }
    bool isNumber() const { return t_ == Number; }

    // reading: a missing key or a wrong type gives the default
    const Json& operator[](const char* key) const;
    const Json& operator[](size_t i) const;
    const Json& operator[](int i) const { return (*this)[(size_t)(i < 0 ? 0x7fffffff : i)]; }
    bool has(const char* key) const;
    size_t size() const { return t_ == Array ? a_.size() : t_ == Object ? o_.size() : 0; }
    std::string str(const std::string& def = "") const;        // numbers and bools as text too
    double num(double def = 0) const;                           // numeric strings too ("788480")
    int64_t i64(int64_t def = 0) const { return (int64_t)num((double)def); }
    int i32(int def = 0) const { return (int)num(def); }
    bool boolean(bool def = false) const;
    const std::vector<Json>& items() const { return a_; }
    const std::vector<std::pair<std::string, Json>>& members() const { return o_; }

    // building
    Json& set(const std::string& key, Json v);
    Json& push(Json v);
    void erase(const std::string& key);
    Json& at(const std::string& key);                           // made when missing (turns a null into an object)

private:
    Type t_ = Null;
    bool b_ = false;
    double n_ = 0;
    std::string s_;
    std::vector<Json> a_;
    std::vector<std::pair<std::string, Json>> o_;
    friend struct JsonParser;
    void dumpTo(std::string& out, bool pretty, int depth) const;
};

std::string JsonEscape(const std::string& s);

}  // namespace dtmm
