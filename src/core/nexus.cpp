#include "nexus.h"

#include "http.h"
#include "json.h"
#include "util.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <set>

namespace dtmm::nexus {

namespace {

constexpr const char* kGraphQl = "https://api.nexusmods.com/v2/graphql";
constexpr const char* kRestBase = "https://api.nexusmods.com/v1";
constexpr int kMaxPage = 80;   // the most nodes mods() returns per call (larger counts are silently cut to 80)

std::mutex g_appMutex;
std::string g_appName = "DirtTownModManager";
std::string g_appVersion = dtmm::kVersion;
std::atomic<int> g_dailyLeft{-1};

void AppHeaders(Headers& h) {
    std::lock_guard<std::mutex> lock(g_appMutex);
    h.emplace_back("Application-Name", g_appName);
    h.emplace_back("Application-Version", g_appVersion);
}

std::string Fix(const Json& j) { return FixMojibake(j.str()); }

void SetErr(std::string* error, const std::string& msg) { if (error) *error = msg; }

// The "message" a Nexus error body carries, if any.
std::string BodyMessage(const std::string& body) {
    Json j = Json::parse(body);
    std::string m = j["message"].str();
    if (m.empty()) m = j["error"].str();
    if (m.empty() && j["errors"].isArray()) m = j["errors"][(size_t)0]["message"].str();
    return FixMojibake(Trim(m));
}

std::string HttpError(const HttpResponse& r) {
    if (r.status == 0) return "Could not reach Nexus Mods (" + (r.error.empty() ? std::string("no answer") : r.error) + ")";
    std::string msg = BodyMessage(r.body);
    std::string tail = msg.empty() ? "" : ": " + msg;
    switch (r.status) {
        case 401: return "The API key was not accepted. Copy your personal API key again from your Nexus Mods account page.";
        case 403: return "Nexus Mods refused this request" + tail;
        case 404: return "Nexus Mods could not find that" + tail;
        case 429: return "Nexus Mods' request limit has been reached. Wait a while (the limit resets every hour and every day) and try again.";
    }
    if (r.status >= 500) return Fmt("Nexus Mods is having trouble right now (error %d). Try again later.", r.status);
    return Fmt("Nexus Mods answered with error %d", r.status) + tail;
}

// POST a GraphQL query; on success `data` holds the "data" object.
bool Gql(const char* query, const Json& variables, Json& data, std::string* error) {
    Json body = Json::object();
    body.set("query", query);
    body.set("variables", variables);
    Headers h = {{"Content-Type", "application/json"}, {"Accept", "application/json"}};
    AppHeaders(h);
    HttpResponse r = HttpRequest("POST", kGraphQl, h, body.dump());
    if (r.status == 0 || (!r.ok() && r.status != 400)) { SetErr(error, HttpError(r)); return false; }
    std::string perr;
    Json j = Json::parse(r.body, &perr);
    if (!j.isObject()) { SetErr(error, r.ok() ? "Nexus Mods sent an answer that could not be read (" + perr + ")" : HttpError(r)); return false; }
    if (j["errors"].isArray() && j["errors"].size() > 0) {
        std::string m = FixMojibake(j["errors"][(size_t)0]["message"].str("unknown error"));
        if (j["data"].isNull() || !j["data"].isObject()) { SetErr(error, "Nexus Mods: " + m); return false; }
    }
    if (!r.ok()) { SetErr(error, HttpError(r)); return false; }
    data = j["data"];
    if (!data.isObject()) { SetErr(error, "Nexus Mods sent no data"); return false; }
    return true;
}

Json Cond(Json value, const char* op) {
    Json c = Json::object();
    c.set("value", std::move(value));
    c.set("op", op);
    Json list = Json::array();
    list.push(std::move(c));
    return list;
}

Json BaseFilter(bool includeAdult, const std::string& category) {
    Json f = Json::object();
    f.set("gameDomainName", Cond(kGameDomain, "EQUALS"));
    if (!includeAdult) f.set("adultContent", Cond(false, "EQUALS"));   // the API wants a Boolean here
    if (!category.empty()) f.set("categoryName", Cond(category, "EQUALS"));
    return f;
}

Json SortSpec(Sort s, bool haveText) {
    const char* key = "endorsements";
    const char* dir = "DESC";
    switch (s) {
        case Sort::Endorsements: key = "endorsements"; break;
        case Sort::Downloads: key = "downloads"; break;
        case Sort::Updated: key = "updatedAt"; break;
        case Sort::Newest: key = "createdAt"; break;
        case Sort::Name: key = "name"; dir = "ASC"; break;
        case Sort::Relevance: key = haveText ? "relevance" : "endorsements"; break;
    }
    Json d = Json::object();
    d.set("direction", dir);
    Json one = Json::object();
    one.set(key, std::move(d));
    Json list = Json::array();
    list.push(std::move(one));
    return list;
}

#define DTMM_SUMMARY_FIELDS \
    "modId name summary version author uploader { name } category modCategory { name } downloads endorsements " \
    "createdAt updatedAt thumbnailUrl pictureUrl adultContent status"

const char* kModsQuery =
    "query($f: ModsFilter, $s: [ModsSort!], $o: Int, $c: Int) { mods(filter: $f, sort: $s, offset: $o, count: $c) "
    "{ totalCount nodes { " DTMM_SUMMARY_FIELDS " } } }";

void ReadSummary(const Json& n, ModSummary& m) {
    m.modId = n["modId"].i32();
    m.name = Fix(n["name"]);
    m.summary = Fix(n["summary"]);
    m.version = Fix(n["version"]);
    m.author = Fix(n["author"]);
    m.uploader = Fix(n["uploader"]["name"]);
    m.category = Fix(n["modCategory"]["name"]);
    if (m.category.empty()) m.category = Fix(n["category"]);
    m.downloads = n["downloads"].i64();
    m.endorsements = n["endorsements"].i64();
    m.createdAt = ParseIsoTime(n["createdAt"].str());
    m.updatedAt = ParseIsoTime(n["updatedAt"].str());
    m.thumbnailUrl = n["thumbnailUrl"].str();
    m.pictureUrl = n["pictureUrl"].str();
    m.adult = n["adultContent"].boolean();
    m.status = n["status"].str();
}

bool QueryMods(const Json& filter, const Json& sort, int offset, int count, std::vector<ModSummary>& out, int& total,
               std::string* error) {
    Json v = Json::object();
    v.set("f", filter);
    v.set("s", sort);
    v.set("o", offset);
    v.set("c", count);
    Json data;
    if (!Gql(kModsQuery, v, data, error)) return false;
    const Json& mods = data["mods"];
    total = mods["totalCount"].i32();
    for (auto& n : mods["nodes"].items()) {
        ModSummary m;
        ReadSummary(n, m);
        if (m.modId > 0) out.push_back(std::move(m));
    }
    return true;
}

// Client-side search over every mod: used when the server's word search finds nothing (it only matches whole words,
// so "dum" or "excav" would otherwise find nothing).
SearchResult LocalSearch(const SearchQuery& q) {
    SearchResult res;
    std::vector<ModSummary> all;
    if (!AllMods(all, &res.error)) return res;
    std::vector<std::string> words;
    for (auto& w : Split(Lower(Trim(q.text)), ' ')) if (!w.empty()) words.push_back(w);
    std::vector<std::pair<int, ModSummary>> hits;
    for (auto& m : all) {
        if (!q.includeAdult && m.adult) continue;
        if (!q.category.empty() && Lower(m.category) != Lower(q.category)) continue;
        std::string name = Lower(m.name), rest = Lower(m.summary + " " + m.author + " " + m.uploader);
        int score = 0;
        bool all_ok = true;
        for (auto& w : words) {
            if (name.find(w) != std::string::npos) score += StartsWith(name, w) ? 3 : 2;
            else if (rest.find(w) != std::string::npos) score += 1;
            else { all_ok = false; break; }
        }
        if (all_ok) hits.emplace_back(score, m);
    }
    auto by = [&](const std::pair<int, ModSummary>& a, const std::pair<int, ModSummary>& b) {
        switch (q.sort) {
            case Sort::Downloads: return a.second.downloads > b.second.downloads;
            case Sort::Updated: return a.second.updatedAt > b.second.updatedAt;
            case Sort::Newest: return a.second.createdAt > b.second.createdAt;
            case Sort::Name: return Lower(a.second.name) < Lower(b.second.name);
            case Sort::Relevance:
                if (a.first != b.first) return a.first > b.first;
                return a.second.endorsements > b.second.endorsements;
            default: return a.second.endorsements > b.second.endorsements;
        }
    };
    std::stable_sort(hits.begin(), hits.end(), by);
    res.total = (int)hits.size();
    for (int i = std::max(0, q.offset); i < (int)hits.size() && (int)res.mods.size() < std::max(1, q.count); i++)
        res.mods.push_back(hits[i].second);
    return res;
}

// v1 REST call. Tracks the daily request budget.
HttpResponse V1(const std::string& method, const std::string& path, const std::string& apiKey, const std::string& body = "") {
    Headers h = {{"apikey", apiKey}, {"Accept", "application/json"}};
    if (!body.empty()) h.emplace_back("Content-Type", "application/x-www-form-urlencoded");
    AppHeaders(h);
    HttpResponse r = HttpRequest(method, std::string(kRestBase) + path, h, body);
    auto it = r.headers.find("x-rl-daily-remaining");
    if (it != r.headers.end() && !it->second.empty()) g_dailyLeft = atoi(it->second.c_str());
    return r;
}

std::string ModPath(int modId) { return Fmt("/games/%s/mods/%d", kGameDomain, modId); }

std::string UrlDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '+') out += ' ';
        else if (c == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            out += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else out += c;
    }
    return out;
}

bool ParseInt(const std::string& s, int64_t& v) {
    if (s.empty() || s.size() > 18) return false;
    for (char c : s) if (c < '0' || c > '9') return false;
    v = _strtoi64(s.c_str(), nullptr, 10);
    return true;
}

// "8-4-4-4-12" from 32 random hex chars.
std::string Uuid() {
    std::string h = RandomId();
    if (h.size() < 32) h.append(32 - h.size(), '0');
    return h.substr(0, 8) + "-" + h.substr(8, 4) + "-4" + h.substr(13, 3) + "-" + h.substr(16, 4) + "-" + h.substr(20, 12);
}

}  // namespace

// ------------------------------------------------------------------------------------------------ v2
void SetApplication(const std::string& name, const std::string& version) {
    std::lock_guard<std::mutex> lock(g_appMutex);
    if (!name.empty()) g_appName = name;
    if (!version.empty()) g_appVersion = version;
}

SearchResult Search(const SearchQuery& q) {
    SearchResult res;
    std::string text = Trim(q.text);
    Json filter = BaseFilter(q.includeAdult, q.category);
    if (!text.empty()) filter.set("nameStemmed", Cond(text, "MATCHES"));
    int count = std::clamp(q.count, 1, kMaxPage);
    if (!QueryMods(filter, SortSpec(q.sort, !text.empty()), std::max(0, q.offset), count, res.mods, res.total, &res.error)) {
        res.mods.clear();
        res.total = 0;
        return res;
    }
    if (!text.empty() && res.total == 0) {
        SearchQuery lq = q;
        lq.text = text;
        lq.count = count;
        return LocalSearch(lq);
    }
    return res;
}

bool AllMods(std::vector<ModSummary>& out, std::string* error) {
    out.clear();
    Json filter = Json::object();
    filter.set("gameDomainName", Cond(kGameDomain, "EQUALS"));
    Json sort = SortSpec(Sort::Updated, false);
    std::set<int> seen;
    // The API silently returns at most 80 nodes whatever count says: advance by what actually came back.
    int offset = 0;
    for (int page = 0; page < 40 && offset < 2000; page++) {
        std::vector<ModSummary> got;
        int total = 0;
        if (!QueryMods(filter, sort, offset, kMaxPage, got, total, error)) return false;
        offset += (int)got.size();
        for (auto& m : got) if (seen.insert(m.modId).second) out.push_back(std::move(m));
        if (got.empty() || offset >= total) break;
    }
    return true;
}

bool GetMod(int modId, ModDetails& out, std::string* error) {
    static const char* kQuery =
        "query($m: ID!, $g: ID!) { mod(modId: $m, gameId: $g) { " DTMM_SUMMARY_FIELDS " description "
        "modRequirements { nexusRequirements { nodes { modId modName notes url externalRequirement } } } } }";
    Json v = Json::object();
    v.set("m", modId);
    v.set("g", kGameId);
    Json data;
    if (!Gql(kQuery, v, data, error)) return false;
    const Json& n = data["mod"];
    if (!n.isObject()) { SetErr(error, Fmt("Mod %d was not found on Nexus Mods", modId)); return false; }
    out = ModDetails();
    ReadSummary(n, out);
    if (out.modId == 0) out.modId = modId;
    out.descriptionBBCode = Fix(n["description"]);
    for (auto& r : n["modRequirements"]["nexusRequirements"]["nodes"].items()) {
        ModDetails::Requirement req;
        req.modId = r["modId"].i32();
        req.name = Fix(r["modName"]);
        req.notes = Fix(r["notes"]);
        req.url = r["url"].str();
        req.external = r["externalRequirement"].boolean();
        out.requirements.push_back(std::move(req));
    }
    // links to other Dirt Town mods in the description
    std::string low = Lower(out.descriptionBBCode);
    const std::string needle = std::string("nexusmods.com/") + kGameDomain + "/mods/";
    std::set<int> seen;
    for (size_t pos = low.find(needle); pos != std::string::npos; pos = low.find(needle, pos + 1)) {
        size_t p = pos + needle.size();
        int id = 0;
        size_t digits = 0;
        while (p < low.size() && low[p] >= '0' && low[p] <= '9' && digits < 9) { id = id * 10 + (low[p] - '0'); p++; digits++; }
        if (id > 0 && id != out.modId && seen.insert(id).second) out.mentionedModIds.push_back(id);
    }
    return true;
}

bool GetFiles(int modId, std::vector<ModFile>& out, std::string* error) {
    static const char* kQuery =
        "query($m: ID!, $g: ID!) { modFiles(modId: $m, gameId: $g) { fileId name version category categoryId primary "
        "date sizeInBytes description uri } }";
    Json v = Json::object();
    v.set("m", modId);
    v.set("g", kGameId);
    Json data;
    if (!Gql(kQuery, v, data, error)) return false;
    out.clear();
    for (auto& f : data["modFiles"].items()) {
        ModFile m;
        m.fileId = f["fileId"].i32();
        m.name = Fix(f["name"]);
        m.version = Fix(f["version"]);
        m.category = f["category"].str();
        m.categoryId = f["categoryId"].i32();
        m.primary = f["primary"].boolean();
        m.date = f["date"].i64();
        m.sizeBytes = (uint64_t)f["sizeInBytes"].num();
        m.description = Fix(f["description"]);
        if (m.fileId > 0) out.push_back(std::move(m));
    }
    std::stable_sort(out.begin(), out.end(), [](const ModFile& a, const ModFile& b) {
        if (a.date != b.date) return a.date > b.date;
        return a.fileId > b.fileId;
    });
    return true;
}

std::vector<std::string> Categories(std::string* error) {
    std::vector<ModSummary> all;
    std::vector<std::string> out;
    if (!AllMods(all, error)) return out;
    std::set<std::string> seen;
    for (auto& m : all) if (!m.category.empty() && seen.insert(Lower(m.category)).second) out.push_back(m.category);
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return Lower(a) < Lower(b); });
    return out;
}

// ------------------------------------------------------------------------------------------------ v1
Account Validate(const std::string& apiKey) {
    Account a;
    if (Trim(apiKey).empty()) { a.error = "No API key was given"; return a; }
    HttpResponse r = V1("GET", "/users/validate.json", Trim(apiKey));
    if (!r.ok()) { a.error = HttpError(r); return a; }
    Json j = Json::parse(r.body);
    if (!j.isObject()) { a.error = "Nexus Mods sent an answer that could not be read"; return a; }
    a.userId = j["user_id"].i32();
    a.name = Fix(j["name"]);
    a.premium = j["is_premium"].boolean();
    a.supporter = j["is_supporter"].boolean();
    a.profileUrl = j["profile_url"].str();
    a.valid = a.userId > 0 || !a.name.empty();
    if (!a.valid) a.error = "Nexus Mods did not confirm the API key";
    return a;
}

bool DownloadLinks(const std::string& apiKey, int modId, int fileId, const std::string& nxmKey, int64_t nxmExpires,
                   std::vector<std::string>& urls, bool* needsWebsite, std::string* error) {
    urls.clear();
    if (needsWebsite) *needsWebsite = false;
    if (Trim(apiKey).empty()) { SetErr(error, "Sign in to Nexus Mods (or enter your API key) to download"); return false; }
    std::string path = ModPath(modId) + Fmt("/files/%d/download_link.json", fileId);
    if (!nxmKey.empty()) path += "?key=" + UrlEncode(nxmKey) + Fmt("&expires=%lld", (long long)nxmExpires);
    HttpResponse r = V1("GET", path, Trim(apiKey));
    if (!r.ok()) {
        if (r.status == 403 && nxmKey.empty()) {
            if (needsWebsite) *needsWebsite = true;
            SetErr(error, "Nexus Mods only gives direct downloads to Premium members. Use the \"Mod Manager Download\" "
                          "button on the mod's Files page instead.");
        } else if (r.status == 403 || r.status == 410) {
            if (needsWebsite) *needsWebsite = nxmKey.empty() || (nxmExpires > 0 && nxmExpires < NowUnix());
            std::string m = BodyMessage(r.body);
            SetErr(error, "This download link was refused (it may have expired; get a new one from the mod's Files page)" +
                              (m.empty() ? std::string() : ": " + m));
        } else SetErr(error, HttpError(r));
        return false;
    }
    Json j = Json::parse(r.body);
    for (auto& e : j.items()) {
        std::string u = e["URI"].str();
        if (u.empty()) u = e["uri"].str();
        if (!u.empty()) urls.push_back(Replace(u, " ", "%20"));
    }
    if (urls.empty()) { SetErr(error, "Nexus Mods returned no download link for this file"); return false; }
    return true;
}

bool FileUpdates(const std::string& apiKey, int modId, std::vector<FileUpdate>& out, std::vector<ModFile>* files, std::string* error) {
    out.clear();
    if (files) files->clear();
    if (Trim(apiKey).empty()) { SetErr(error, "No API key was given"); return false; }
    HttpResponse r = V1("GET", ModPath(modId) + "/files.json", Trim(apiKey));
    if (!r.ok()) { SetErr(error, HttpError(r)); return false; }
    Json j = Json::parse(r.body);
    if (!j.isObject()) { SetErr(error, "Nexus Mods sent an answer that could not be read"); return false; }
    for (auto& u : j["file_updates"].items()) {
        FileUpdate f;
        f.oldFileId = u["old_file_id"].i32();
        f.newFileId = u["new_file_id"].i32();
        f.oldName = Fix(u["old_file_name"]);
        f.newName = Fix(u["new_file_name"]);
        f.time = u["uploaded_timestamp"].i64();
        out.push_back(std::move(f));
    }
    if (files) {
        for (auto& f : j["files"].items()) {
            ModFile m;
            m.fileId = f["file_id"].i32();
            m.name = Fix(f["name"]);
            m.version = Fix(f["version"]);
            m.category = f["category_name"].str();
            m.categoryId = f["category_id"].i32();
            m.primary = f["is_primary"].boolean();
            m.date = f["uploaded_timestamp"].i64();
            m.sizeBytes = (uint64_t)f["size_in_bytes"].num();
            if (!m.sizeBytes && f["size_kb"].num() > 0) m.sizeBytes = (uint64_t)(f["size_kb"].num() * 1024);
            m.fileName = Fix(f["file_name"]);
            m.description = Fix(f["description"]);
            if (m.fileId > 0) files->push_back(std::move(m));
        }
        std::stable_sort(files->begin(), files->end(), [](const ModFile& a, const ModFile& b) {
            if (a.date != b.date) return a.date > b.date;
            return a.fileId > b.fileId;
        });
    }
    return true;
}

bool Endorse(const std::string& apiKey, int modId, const std::string& version, bool endorse, std::string* error) {
    if (Trim(apiKey).empty()) { SetErr(error, "No API key was given"); return false; }
    std::string path = ModPath(modId) + (endorse ? "/endorse.json" : "/abstain.json");
    HttpResponse r = V1("POST", path, Trim(apiKey), "version=" + UrlEncode(version));
    if (!r.ok()) {
        std::string m = BodyMessage(r.body);
        if (r.status == 403 && !m.empty()) {
            if (IContains(m, "NOT_DOWNLOADED_MOD")) m = "you need to download the mod before you can endorse it";
            else if (IContains(m, "TOO_SOON_AFTER_DOWNLOAD")) m = "you need to wait a little after downloading before you can endorse it";
            else if (IContains(m, "IS_OWN_MOD")) m = "you cannot endorse your own mod";
            SetErr(error, "Nexus Mods did not accept the endorsement: " + m);
        } else SetErr(error, HttpError(r));
        return false;
    }
    return true;
}

int DailyRequestsLeft() { return g_dailyLeft.load(); }

// ------------------------------------------------------------------------------------------------ links
NxmLink ParseNxm(const std::string& url) {
    NxmLink l;
    std::string s = Trim(url);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    if (Lower(s.substr(0, 6)) != "nxm://") return l;
    s = s.substr(6);
    std::string query;
    size_t q = s.find('?');
    if (q != std::string::npos) { query = s.substr(q + 1); s = s.substr(0, q); }
    size_t hash = query.find('#');
    if (hash != std::string::npos) query.resize(hash);
    auto parts = Split(s, '/');
    while (!parts.empty() && parts.back().empty()) parts.pop_back();
    // domain / mods / <id> / files / <id>
    if (parts.size() != 5) return l;
    l.domain = Lower(parts[0]);
    if (l.domain != kGameDomain) return l;
    if (Lower(parts[1]) != "mods" || Lower(parts[3]) != "files") return l;
    int64_t mod = 0, file = 0;
    if (!ParseInt(parts[2], mod) || !ParseInt(parts[4], file) || mod <= 0 || file <= 0 || mod > INT32_MAX || file > INT32_MAX) return l;
    l.modId = (int)mod;
    l.fileId = (int)file;
    for (auto& kv : Split(query, '&')) {
        if (kv.empty()) continue;
        size_t eq = kv.find('=');
        std::string k = Lower(UrlDecode(kv.substr(0, eq)));
        std::string v = eq == std::string::npos ? "" : UrlDecode(kv.substr(eq + 1));
        int64_t n = 0;
        if (k == "key") l.key = v;
        else if (k == "expires" && ParseInt(v, n)) l.expires = n;
        else if (k == "user_id" && ParseInt(v, n) && n <= INT32_MAX) l.userId = (int)n;
    }
    l.valid = true;
    return l;
}

std::string ModPage(int modId) { return Fmt("https://www.nexusmods.com/%s/mods/%d", kGameDomain, modId); }
std::string FileDownloadPage(int modId, int fileId) {
    return Fmt("https://www.nexusmods.com/%s/mods/%d?tab=files&file_id=%d&nmm=1", kGameDomain, modId, fileId);
}
std::string ApiKeyPage() { return "https://www.nexusmods.com/users/myaccount?tab=api%20access"; }

// ------------------------------------------------------------------------------------------------ SSO
std::string SignIn(const std::string& appSlug, int timeoutSec, std::string* error) {
    if (appSlug.empty()) { SetErr(error, "Signing in through the browser is not available in this version: enter your personal API key instead."); return ""; }
    WebSocket ws;
    std::string err;
    if (!ws.Connect("wss://sso.nexusmods.com", &err)) { SetErr(error, "Could not reach the Nexus Mods sign-in service (" + err + ")"); return ""; }
    std::string id = Uuid();
    Json hello = Json::object();
    hello.set("id", id);
    hello.set("token", nullptr);
    hello.set("protocol", 2);
    if (!ws.Send(hello.dump())) { SetErr(error, "Could not talk to the Nexus Mods sign-in service"); return ""; }
    OpenUrl("https://www.nexusmods.com/sso?id=" + UrlEncode(id) + "&application=" + UrlEncode(appSlug));
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(std::max(1, timeoutSec));
    for (;;) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0) { SetErr(error, "Sign-in timed out: approve the request in the browser and try again."); return ""; }
        std::string msg;
        if (!ws.Receive(msg, (int)left)) {
            bool timedOut = std::chrono::steady_clock::now() >= deadline - std::chrono::milliseconds(250);
            SetErr(error, timedOut ? "Sign-in timed out: approve the request in the browser and try again."
                                   : "The connection to the Nexus Mods sign-in service was lost. Try again.");
            return "";
        }
        Json j = Json::parse(msg);
        if (!j.isObject()) continue;
        if (j.has("success") && !j["success"].boolean()) {
            std::string m = Fix(j["error"]);
            SetErr(error, "Nexus Mods sign-in failed" + (m.empty() ? std::string() : ": " + m));
            return "";
        }
        const Json& d = j["data"];
        std::string key = d["api_key"].str();
        if (!key.empty()) { ws.Close(); return key; }
        // {"data":{"connection_token":...}}: the server's id for this session; nothing to do but keep waiting
    }
}

}  // namespace dtmm::nexus
