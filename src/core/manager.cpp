#include "manager.h"
#include "http.h"
#include "json.h"
#include "util.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <chrono>

namespace dtmm {

Manager& Manager::Get() {
    static Manager m;
    return m;
}

// ================================================================================================ start / stop
void Manager::Start(Host host, const fs::path& gameDirHint) {
    if (started_) return;
    started_ = true;
    startedAt_ = NowUnix();
    host_ = host;
    nexus::SetApplication("DirtTownModManager", kVersion);
    loadSettings();
    bool hadKey = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        // Foreman downloads through the Nexus website, never with an API key: a key saved by an older version is erased
        hadKey = !settings_.apiKeyProtected.empty();
        settings_.apiKeyProtected.clear();
        apiKey_.clear();
        if (settings_.autoUpdate == AutoUpdate::Install) settings_.autoUpdate = AutoUpdate::Notify;
        browse_.query.sort = (nexus::Sort)std::clamp(settings_.browseSort, 0, 5);
        browse_.query.includeAdult = settings_.showAdult;
    }
    if (hadKey) { saveSettings(); Log("removed the saved Nexus API key (Foreman no longer uses one)"); }
    if (settings_.installId.size() != 32) { settings_.installId = RandomId(); saveSettings(); }
    if (host == Host::Game) RecordEvent("game_started", "");
    fs::path game = gameDirHint;
    if (game.empty() && !settings_.gameDirOverride.empty()) game = P(settings_.gameDirOverride);
    if (game.empty() || !IsGameDir(game)) game = FindGame().dir;
    if (game.empty() || !lib_.SetGameDir(game)) {
        std::lock_guard<std::mutex> lk(mu_);
        gameDirError_ = "Dirt Town was not found. Set its folder in Settings.";
    }
    for (int i = 0; i < kLanes; i++) threads_.emplace_back([this, i] { worker(i); });
    if (host == Host::Applier) return;

    // the pipe: nxm links from the website's "Mod Manager Download" button and "show" requests
    primary_ = pipe_.Start([this](const std::string& line) {
        if (StartsWith(line, "nxm ")) HandleNxm(Trim(line.substr(4)));
        else if (StartsWith(line, "install ")) InstallLocalFile(P(Trim(line.substr(8))));
    });
    gameRunning_ = host == Host::Game || FindGameProcess() != 0;
    Search(browse_.query);
    post(0, [this] { refreshIndex(); computeSuggestions(); checkUpdatesNow(); });
    ticker_ = std::thread([this] { periodic(); });
    Log("manager %s started (%s), game folder %s", kVersion, host == Host::Game ? "in game" : "desktop", U(lib_.GameDir()).c_str());
}

void Manager::Stop() {
    if (!started_) return;
    // the desktop app closing with a downloaded Foreman update: start the installer, which waits for this window
    // (and the game) to close and then installs silently
    if (primary_ && host_ == Host::Desktop && !quitRequested_ && ForemanUpdate().state == "ready") InstallForemanUpdate(false);
    stop_ = true;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& j : jobs_) j.cancel->store(true);
    }
    qcv_.notify_all();
    pipe_.Stop();
    for (auto& t : threads_) if (t.joinable()) t.join();
    if (ticker_.joinable()) ticker_.join();
    threads_.clear();
    started_ = false;
}

void Manager::post(int lane, std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lk(qmu_);
        queues_[lane].push_back(std::move(fn));
    }
    qcv_.notify_all();
}
void Manager::Post(std::function<void()> fn) { post(0, std::move(fn)); }

void Manager::worker(int lane) {
    for (;;) {
        std::function<void()> fn;
        {
            std::unique_lock<std::mutex> lk(qmu_);
            qcv_.wait(lk, [&] { return stop_ || !queues_[lane].empty(); });
            if (stop_) return;
            fn = std::move(queues_[lane].front());
            queues_[lane].pop_front();
        }
        try { fn(); } catch (const std::exception& e) { Log("worker %d: %s", lane, e.what()); } catch (...) { Log("worker %d: unknown error", lane); }
        bump();
    }
}

void Manager::periodic() {
    int64_t lastScan = 0;
    while (!stop_) {
        for (int i = 0; i < 20 && !stop_; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (stop_) break;
        if (host_ == Host::Desktop) {
            bool run = FindGameProcess() != 0;
            if (run != gameRunning_.load()) {
                gameRunning_ = run;
                bump();
                if (!run) lib_.ReloadPending();   // the game's Foreman may have queued changes
                if (!run && lib_.HasPending()) {
                    // the game closed: finish what waited for it
                    std::vector<std::string> log;
                    int left = lib_.ApplyPending(&log);
                    Notify(left ? 2 : 1, left ? "Some changes still could not be applied." : "Applied the changes that waited for the game to close.");
                }
            }
        }
        watchDownloads();
        if (primary_ && NowUnix() - lastCheckIn_ >= 60) { lastCheckIn_ = NowUnix(); post(2, [this] { checkIn(); }); }
        // the update guard: 20 s after start, then every 5 minutes (a Steam update can land while Foreman runs)
        if (primary_ && host_ != Host::Applier &&
            (lastGuardCheck_ == 0 ? NowUnix() - startedAt_ >= 20 : NowUnix() - lastGuardCheck_ >= 300)) {
            lastGuardCheck_ = NowUnix();
            post(0, [this] { checkGuard(); });
        }
        // Foreman's own update: 10 seconds after start, then every 6 hours
        if (primary_ && host_ != Host::Applier && GetSettings().updateForeman &&
            (lastSelfCheck_ == 0 ? NowUnix() - startedAt_ >= 10 : NowUnix() - lastSelfCheck_ >= 6 * 3600)) {
            lastSelfCheck_ = NowUnix();
            post(2, [this] { checkForemanUpdate(); });
        }
        // the mods folder changes under us (the player, the game, the other app): rescan now and then
        int64_t now = NowUnix();
        if (now - lastScan >= 5) { lastScan = now; post(0, [this] { lib_.Scan(); }); }
        Settings s = GetSettings();
        if (primary_ && s.autoUpdate != AutoUpdate::Off && now - lastCheck_.load() >= (int64_t)std::max(10, s.checkIntervalMin) * 60 && !checking_) {
            post(0, [this] { refreshIndex(); checkUpdatesNow(); });
            lastCheck_ = now;   // not again until this one is done
        }
    }
}

// ================================================================================================ settings
void Manager::loadSettings() {
    std::string text;
    Settings s;
    if (ReadFileText(AppDataDir() / L"settings.json", text)) {
        Json j = Json::parse(text);
        s.apiKeyProtected = j["apiKey"].str();
        s.autoUpdate = (AutoUpdate)std::clamp(j["autoUpdate"].i32(2), 0, 2);
        s.checkIntervalMin = std::max(10, j["checkIntervalMin"].i32(60));
        s.showAdult = j["showAdult"].boolean(false);
        s.confirmUninstall = j["confirmUninstall"].boolean(true);
        s.notifyInGame = j["notifyInGame"].boolean(true);
        s.autoRequirements = j["autoRequirements"].boolean(true);
        s.gameDirOverride = j["gameDir"].str();
        s.ssoAppSlug = j["ssoAppSlug"].str();
        s.browseSort = j["browseSort"].i32(0);
        s.compactList = j["compactList"].boolean(false);
        s.uiScale = (float)std::clamp(j["uiScale"].num(1.0), 0.6, 2.0);
        s.shareUsage = j["shareUsage"].boolean(true);
        s.installId = j["installId"].str();
        s.updateForeman = j["updateForeman"].boolean(true);
        s.foremanUpdateLaunched = j["foremanUpdateLaunched"].str();
        s.knownGameBuild = j["knownGameBuild"].str();
        s.guardEnabled = j["guardEnabled"].boolean(true);
        for (auto& x : j["dismissedMessages"].items()) s.dismissedMessages.push_back(x.i32());
        for (auto& x : j["shownMessages"].items()) s.shownMessages.push_back(x.i32());
    }
    std::lock_guard<std::mutex> lk(mu_);
    settings_ = s;
}
void Manager::saveSettings() {
    Settings s = GetSettings();
    Json j = Json::object();
    j.set("apiKey", s.apiKeyProtected);
    j.set("autoUpdate", (int)s.autoUpdate);
    j.set("checkIntervalMin", s.checkIntervalMin);
    j.set("showAdult", s.showAdult);
    j.set("confirmUninstall", s.confirmUninstall);
    j.set("notifyInGame", s.notifyInGame);
    j.set("autoRequirements", s.autoRequirements);
    j.set("gameDir", s.gameDirOverride);
    j.set("ssoAppSlug", s.ssoAppSlug);
    j.set("browseSort", s.browseSort);
    j.set("compactList", s.compactList);
    j.set("uiScale", (double)s.uiScale);
    j.set("shareUsage", s.shareUsage);
    j.set("installId", s.installId);
    j.set("updateForeman", s.updateForeman);
    j.set("foremanUpdateLaunched", s.foremanUpdateLaunched);
    j.set("knownGameBuild", s.knownGameBuild);
    j.set("guardEnabled", s.guardEnabled);
    Json dm = Json::array(), sm = Json::array();
    for (int id : s.dismissedMessages) dm.push(id);
    for (int id : s.shownMessages) sm.push(id);
    j.set("dismissedMessages", dm);
    j.set("shownMessages", sm);
    WriteFileAtomic(AppDataDir() / L"settings.json", j.dump(true));
}
Settings Manager::GetSettings() const { std::lock_guard<std::mutex> lk(mu_); return settings_; }
void Manager::UpdateSettings(const std::function<void(Settings&)>& fn) {
    std::string oldDir;
    {
        std::lock_guard<std::mutex> lk(mu_);
        oldDir = settings_.gameDirOverride;
        fn(settings_);
    }
    saveSettings();
    Settings s = GetSettings();
    if (s.gameDirOverride != oldDir && !s.gameDirOverride.empty()) {
        post(0, [this, s] {
            bool ok = lib_.SetGameDir(P(s.gameDirOverride));
            std::lock_guard<std::mutex> lk(mu_);
            gameDirError_ = ok ? "" : "That folder has no dirttown.exe.";
        });
    }
    bump();
}

// ================================================================================================ account
nexus::Account Manager::GetAccount() const { std::lock_guard<std::mutex> lk(mu_); return account_; }
std::string Manager::ApiKey() const { std::lock_guard<std::mutex> lk(mu_); return apiKey_; }
bool Manager::HasApiKey() const { std::lock_guard<std::mutex> lk(mu_); return !apiKey_.empty(); }
bool Manager::GameRunning() const { return gameRunning_.load(); }
std::string Manager::GameDirError() const { std::lock_guard<std::mutex> lk(mu_); return gameDirError_; }

void Manager::validateKey() {
    std::string key = ApiKey();
    if (key.empty()) return;
    nexus::Account a = nexus::Validate(key);
    {
        std::lock_guard<std::mutex> lk(mu_);
        account_ = a;
    }
    if (a.valid) Log("signed in to Nexus Mods as %s (%s)", a.name.c_str(), a.premium ? "premium" : "free account");
    else Log("API key check failed: %s", a.error.c_str());
    bump();
}
void Manager::SetApiKey(const std::string& keyIn) {
    std::string key = Trim(keyIn);
    {
        std::lock_guard<std::mutex> lk(mu_);
        apiKey_ = key;
        settings_.apiKeyProtected = ProtectString(key);
        account_ = nexus::Account();
        account_.error = key.empty() ? "" : "Checking...";
    }
    saveSettings();
    post(0, [this] {
        validateKey();
        nexus::Account a = GetAccount();
        Notify(a.valid ? 1 : 3, a.valid ? "Signed in to Nexus Mods as " + a.name + (a.premium ? " (Premium: one-click installs)" : "")
                                        : "Nexus Mods did not accept the API key: " + a.error);
        if (a.valid) checkUpdatesNow();
    });
}
void Manager::SignOut() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        apiKey_.clear();
        settings_.apiKeyProtected.clear();
        account_ = nexus::Account();
    }
    saveSettings();
    bump();
}
void Manager::SignInWithNexus() {
    std::string slug = GetSettings().ssoAppSlug;
    if (slug.empty()) { Notify(2, "Sign-in with Nexus needs a registered application. Paste your API key instead."); return; }
    post(0, [this, slug] {
        std::string err;
        std::string key = nexus::SignIn(slug, 300, &err);
        if (key.empty()) { Notify(3, "Nexus sign-in failed: " + err); return; }
        SetApiKey(key);
    });
}

// ================================================================================================ browsing
BrowseState Manager::Browse() const { std::lock_guard<std::mutex> lk(mu_); return browse_; }

void Manager::Search(const nexus::SearchQuery& qIn) {
    nexus::SearchQuery q = qIn;
    q.offset = 0;
    if (q.count <= 0) q.count = 24;
    int64_t gen;
    {
        std::lock_guard<std::mutex> lk(mu_);
        browse_.query = q;
        browse_.loading = true;
        browse_.error.clear();
        gen = ++browse_.generation;
        settings_.browseSort = (int)q.sort;
    }
    bump();
    post(0, [this, q, gen] {
        nexus::SearchResult r = nexus::Search(q);
        std::lock_guard<std::mutex> lk(mu_);
        if (gen != browse_.generation) return;   // a newer search replaced it
        browse_.mods = r.mods;
        browse_.total = r.total;
        browse_.error = r.error;
        browse_.loading = false;
    });
}
void Manager::LoadMore() {
    nexus::SearchQuery q;
    int64_t gen;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (browse_.loading || (int)browse_.mods.size() >= browse_.total) return;
        q = browse_.query;
        q.offset = (int)browse_.mods.size();
        browse_.loading = true;
        gen = browse_.generation;
    }
    bump();
    post(0, [this, q, gen] {
        nexus::SearchResult r = nexus::Search(q);
        std::lock_guard<std::mutex> lk(mu_);
        if (gen != browse_.generation) return;
        for (auto& m : r.mods) {
            bool dup = false;
            for (auto& x : browse_.mods) if (x.modId == m.modId) { dup = true; break; }
            if (!dup) browse_.mods.push_back(m);
        }
        if (!r.error.empty()) browse_.error = r.error;
        browse_.total = r.total ? r.total : browse_.total;
        browse_.loading = false;
    });
}

DetailState Manager::Detail(int modId) {
    bool start = false;
    DetailState d;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = details_.find(modId);
        if (it == details_.end()) {
            DetailState& n = details_[modId];
            n.loading = n.filesLoading = true;
            start = true;
            d = n;
        } else d = it->second;
    }
    if (start) RefreshDetail(modId);
    return d;
}
void Manager::RefreshDetail(int modId) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        details_[modId].loading = details_[modId].filesLoading = true;
    }
    bump();
    post(0, [this, modId] {
        nexus::ModDetails m;
        std::string err;
        bool ok = nexus::GetMod(modId, m, &err);
        std::lock_guard<std::mutex> lk(mu_);
        DetailState& d = details_[modId];
        d.loading = false;
        d.loaded = ok;
        if (ok) d.mod = m; else d.error = err;
    });
    post(0, [this, modId] {
        std::vector<nexus::ModFile> files;
        std::string err;
        bool ok = nexus::GetFiles(modId, files, &err);
        std::lock_guard<std::mutex> lk(mu_);
        DetailState& d = details_[modId];
        d.filesLoading = false;
        d.filesLoaded = ok;
        if (ok) d.files = files; else if (d.error.empty()) d.error = err;
    });
}

std::vector<nexus::ModSummary> Manager::NexusIndex() const { std::lock_guard<std::mutex> lk(mu_); return index_; }
bool Manager::FindNexusMod(int modId, nexus::ModSummary& out) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& m : index_) if (m.modId == modId) { out = m; return true; }
    for (auto& m : browse_.mods) if (m.modId == modId) { out = m; return true; }
    auto it = details_.find(modId);
    if (it != details_.end() && it->second.loaded) { out = it->second.mod; return true; }
    return false;
}
std::string Manager::LoaderLatestVersion() const { std::lock_guard<std::mutex> lk(mu_); return loaderLatest_; }

void Manager::refreshIndex() {
    std::vector<nexus::ModSummary> all;
    std::string err;
    if (!nexus::AllMods(all, &err)) { Log("could not read the Nexus mod list: %s", err.c_str()); return; }
    std::lock_guard<std::mutex> lk(mu_);
    index_ = all;
    indexTime_ = NowUnix();
    for (auto& m : all) if (m.modId == kLoaderNexusId) loaderLatest_ = m.version;
}

// letters and digits only, lower case: "Heavy Haul" == "heavy_haul"
static std::string NormName(const std::string& s) {
    std::string o;
    for (unsigned char c : s) if (isalnum(c)) o += (char)tolower(c);
    return o;
}

void Manager::computeSuggestions() {
    auto index = NexusIndex();
    if (index.empty()) return;
    std::map<std::string, int> sugg;
    for (auto& m : lib_.Mods()) {
        if (m.linked) continue;
        if (m.system) continue;
        std::string a = NormName(m.displayName()), b = NormName(m.folder);
        int best = 0, bestScore = 0;
        for (auto& n : index) {
            std::string nn = NormName(n.name);
            int score = 0;
            if (nn == a || nn == b) score = 100;
            else if (a.size() >= 5 && (nn.find(a) != std::string::npos || a.find(nn) != std::string::npos) && nn.size() >= 5) score = 60;
            else if (b.size() >= 5 && (nn.find(b) != std::string::npos || b.find(nn) != std::string::npos) && nn.size() >= 5) score = 50;
            if (score > bestScore) { bestScore = score; best = n.modId; }
        }
        if (best) sugg[m.folder] = best;
    }
    lib_.SetSuggestions(sugg);
    // the community loader's notes folder is not a mod to update: Foreman replaces that loader, unless it runs
    // alongside Foreman (then it is updated like a mod)
    ModEntry ml;
    if (lib_.Find(kLoaderFolder, ml) && ml.linked && lib_.Loader().chainedMlVersion.empty()) lib_.Unlink(kLoaderFolder);
}

// ================================================================================================ updates
int Manager::UpdatesAvailable() const {
    int n = 0;
    for (auto& m : const_cast<ModLibrary&>(lib_).Mods()) if (m.update == UpdateState::Available) n++;
    return n;
}

void Manager::CheckForUpdates(bool force) {
    if (checking_ || checkQueued_) return;
    // shown as "Checking..." at once (the mod list may load first), and a pressed button always gets an answer
    checkQueued_ = true;
    if (force) manualCheck_ = true;
    bump();
    post(0, [this, force] {
        if (force || NowUnix() - indexTime_ > 300) refreshIndex();
        computeSuggestions();
        checkUpdatesNow();
    });
}

void Manager::checkUpdatesNow() {
    if (checking_.exchange(true)) { checkQueued_ = false; return; }
    checkQueued_ = false;
    lastCheck_ = NowUnix();
    bump();
    auto index = NexusIndex();
    std::string key = ApiKey();
    int available = 0, autoQueued = 0, checked = 0, failed = 0, unlinked = 0;
    std::vector<std::string> names;
    Settings s = GetSettings();
    for (auto& m : lib_.Mods()) {
        if (!m.linked) { if (Lower(m.folder) != kLoaderFolder) unlinked++; continue; }
        checked++;
        const NexusLink& l = m.nexus;
        const nexus::ModSummary* nm = nullptr;
        for (auto& n : index) if (n.modId == l.modId) { nm = &n; break; }
        bool isLoader = Lower(m.folder) == kLoaderFolder;
        std::string chainedMl = lib_.Loader().chainedMlVersion;
        std::string installedVersion = isLoader ? (chainedMl.empty() ? lib_.Loader().version : chainedMl) : l.version;
        if (isLoader && !lib_.Loader().installed) {
            lib_.SetUpdateState(m.folder, UpdateState::Failed, nm ? nm->version : "", 0, "version.dll is missing: repair it on the Mod Loader tab");
            continue;
        }
        // quick answer from the mod list: nothing changed on Nexus since the file we have
        if (nm && l.fileId && nm->updatedAt && l.fileDate && nm->updatedAt <= l.fileDate + 60 && CompareVersions(nm->version, installedVersion) <= 0) {
            lib_.SetUpdateState(m.folder, UpdateState::UpToDate, nm->version, 0, "");
            continue;
        }
        lib_.SetUpdateState(m.folder, UpdateState::Checking, "", 0, "");
        bump();
        std::vector<nexus::ModFile> files;
        std::string err;
        int newest = 0;
        std::string newestVersion;
        if (!key.empty() && l.fileId) {
            // the update chain Nexus keeps (old file -> new file) is the most exact answer
            std::vector<nexus::FileUpdate> ups;
            if (nexus::FileUpdates(key, l.modId, ups, &files, &err)) {
                int cur = l.fileId;
                for (int guard = 0; guard < 50; guard++) {
                    int next = 0;
                    for (auto& u : ups) if (u.oldFileId == cur) { next = u.newFileId; }
                    if (!next) break;
                    cur = next;
                }
                if (cur != l.fileId) newest = cur;
            }
        }
        if (files.empty() && !nexus::GetFiles(l.modId, files, &err)) {
            failed++;
            lib_.SetUpdateState(m.folder, UpdateState::Failed, "", 0, err);
            continue;
        }
        const nexus::ModFile* best = nullptr;
        if (newest) for (auto& f : files) if (f.fileId == newest) best = &f;
        if (!best) {
            // same file name (a mod with a "public" and a "staging" file keeps to its own), newest current one
            for (auto& f : files) {
                if (!f.isCurrent()) continue;
                bool sameName = !l.fileName.empty() && Lower(Trim(f.name)) == Lower(Trim(l.fileName));
                if (!l.fileName.empty() && !sameName) continue;
                if (!best || f.date > best->date) best = &f;
            }
        }
        if (!best && !l.fileId) {
            for (auto& f : files) if (f.isCurrent() && (f.primary || f.categoryId == 1) && (!best || f.date > best->date)) best = &f;
        }
        if (isLoader && !best) {
            for (auto& f : files) if (f.isCurrent() && (!best || f.date > best->date)) best = &f;
        }
        bool newer = false;
        if (best) {
            newestVersion = best->version;
            if (isLoader) newer = CompareVersions(best->version, installedVersion) > 0;
            else if (best->fileId != l.fileId) newer = !l.fileDate || best->date > l.fileDate || CompareVersions(best->version, installedVersion) > 0;
        }
        if (newer) {
            available++;
            names.push_back(m.displayName() + " " + newestVersion);
            lib_.SetUpdateState(m.folder, UpdateState::Available, newestVersion, best->fileId, "");
            bool canAuto = primary_ && s.autoUpdate == AutoUpdate::Install && l.autoUpdate && GetAccount().premium;
            if (canAuto) {
                bool already = false;
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    for (auto& j : jobs_) if (j.active() && j.modId == l.modId) already = true;
                }
                if (!already) { Install(l.modId, best->fileId, true, true); autoQueued++; }
            }
        } else {
            lib_.SetUpdateState(m.folder, UpdateState::UpToDate, best ? best->version : installedVersion, 0, "");
        }
    }
    // the answer, also when there is nothing new
    std::string result;
    if (!checked) result = unlinked ? Fmt("None of your %d mod(s) came from Nexus, so there is nothing to check.", unlinked) : "You have no mods to check yet.";
    else if (available) result = Fmt("%d update(s) available.", available);
    else if (failed == checked) result = "Could not reach Nexus to check your mods. Try again in a minute.";
    else if (failed) result = Fmt("No updates found, but %d mod(s) could not be checked.", failed);
    else result = checked == 1 ? "Your mod is up to date." : Fmt("All %d mods are up to date.", checked);
    if (checked && unlinked) result += Fmt(" (%d not from Nexus, not checked.)", unlinked);
    { std::lock_guard<std::mutex> lk(mu_); lastCheckResult_ = result; }
    checking_ = false;
    lastCheck_ = NowUnix();
    if (manualCheck_.exchange(false) && !available) Notify(failed && failed == checked ? 2 : 0, result);
    if (available) {
        std::string list;
        for (size_t i = 0; i < names.size() && i < 4; i++) list += (i ? ", " : "") + names[i];
        if (names.size() > 4) list += Fmt(" and %zu more", names.size() - 4);
        if (autoQueued) Notify(1, Fmt("Updating %d mod(s): %s", autoQueued, list.c_str()));
        else Notify(2, Fmt("%d mod update(s) available: %s", available, list.c_str()));
    }
    Log("update check: %d update(s) available, %d started automatically", available, autoQueued);
    bump();
}

void Manager::UpdateMod(const std::string& folder) {
    ModEntry m;
    if (!lib_.Find(folder, m) || !m.linked) return;
    Install(m.nexus.modId, m.latestFileId, true, false);
}
void Manager::UpdateAll() {
    for (auto& m : lib_.Mods())
        if (m.update == UpdateState::Available && m.linked) Install(m.nexus.modId, m.latestFileId, true, false);
}

// ================================================================================================ jobs
std::vector<Job> Manager::Jobs() const { std::lock_guard<std::mutex> lk(mu_); return jobs_; }
void Manager::setJob(int id, const std::function<void(Job&)>& fn) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& j : jobs_) if (j.id == id) { fn(j); break; }
    }
    bump();
}
bool Manager::findJob(int id, Job& out) const {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& j : jobs_) if (j.id == id) { out = j; return true; }
    return false;
}

std::vector<std::pair<int, std::string>> Manager::Requirements(int modId) {
    std::vector<std::pair<int, std::string>> out;
    nexus::ModDetails d;
    std::string err;
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = details_.find(modId);
        if (it != details_.end() && it->second.loaded) d = it->second.mod;
    }
    if (!d.modId && !nexus::GetMod(modId, d, &err)) return out;
    auto add = [&](int id, const std::string& name) {
        if (id <= 0 || id == modId || id == kLoaderNexusId) return;     // the loader: ours is built in
        for (auto& o : out) if (o.first == id) return;
        out.push_back({id, name});
    };
    for (auto& r : d.requirements) if (!r.external) add(r.modId, r.name);
    for (int id : RequiredModsFromDescription(d.descriptionBBCode, modId)) {
        nexus::ModSummary s;
        add(id, FindNexusMod(id, s) ? s.name : Fmt("Nexus mod %d", id));
    }
    return out;
}

// A mod made for Dirt Town Mod Loader 2.4 or newer uses what Foreman's own loader does not have (that loader's Luau
// libraries, site edits, its settings): the Dirt Town Mod Loader comes in to run alongside Foreman.
void Manager::needsNewerLoader(const std::vector<std::string>& folders, const std::string& modName) {
    if (!GetSettings().autoRequirements || !lib_.Loader().chainedMlVersion.empty()) return;
    for (auto& f : folders) {
        ModEntry m;
        if (!lib_.Find(f, m) || m.loaderVersion.empty() || CompareVersions(m.loaderVersion, "2.4") < 0) continue;
        Log("%s is made for Dirt Town Mod Loader %s: installing that loader alongside Foreman", modName.c_str(), m.loaderVersion.c_str());
        Notify(0, modName + " is made for Dirt Town Mod Loader " + m.loaderVersion + ": installing it to run alongside Foreman.");
        Install(kLoaderNexusId, 0, false, true, modName);
        return;
    }
}

void Manager::installRequirements(int modId, const std::string& modName) {
    if (!GetSettings().autoRequirements) return;
    for (auto& r : Requirements(modId)) {
        bool have = false;
        for (auto& m : lib_.Mods()) if ((m.linked && m.nexus.modId == r.first) || (!m.linked && m.suggestedNexusId == r.first)) have = true;
        if (have) continue;
        Log("%s needs %s (%d): installing it", modName.c_str(), r.second.c_str(), r.first);
        Notify(0, modName + " needs " + r.second + ": installing it too.");
        Install(r.first, 0, false, true, modName);
    }
}

int Manager::Install(int modId, int fileId, bool isUpdate, bool automatic, const std::string& requiredBy) {
    Job j;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& x : jobs_) if (x.active() && x.modId == modId && (fileId == 0 || x.fileId == fileId || x.fileId == 0)) return x.id;
        j.id = nextJobId_++;
        j.modId = modId;
        j.fileId = fileId;
        j.isUpdate = isUpdate;
        j.automatic = automatic;
        j.isLoader = modId == kLoaderNexusId;
        j.requiredBy = requiredBy;
        j.startedAt = NowUnix();
        for (auto& m : index_) if (m.modId == modId) { j.modName = m.name; j.thumbnailUrl = m.thumbnailUrl; }
        if (j.modName.empty()) for (auto& m : browse_.mods) if (m.modId == modId) { j.modName = m.name; j.thumbnailUrl = m.thumbnailUrl; }
        if (j.modName.empty()) j.modName = Fmt("Nexus mod %d", modId);
        jobs_.push_back(j);
    }
    bump();
    int id = j.id;
    Log("install requested: %s (mod %d, file %d)%s", j.modName.c_str(), modId, fileId, requiredBy.empty() ? "" : (" for " + requiredBy).c_str());
    post(1, [this, id] { runJob(id); });
    return id;
}

int Manager::InstallLocalFile(const fs::path& archive) {
    Job j;
    {
        std::lock_guard<std::mutex> lk(mu_);
        j.id = nextJobId_++;
        j.localArchive = U(archive);
        j.modName = U(archive.stem());
        j.fileName = U(archive.filename());
        j.startedAt = NowUnix();
        jobs_.push_back(j);
    }
    bump();
    int id = j.id;
    post(1, [this, id] { runJob(id); });
    return id;
}

void Manager::HandleNxm(const std::string& url) {
    nexus::NxmLink l = nexus::ParseNxm(url);
    if (!l.valid) { Notify(3, "That download link is not a Nexus Mods link."); return; }
    if (Lower(l.domain) != kGameDomain) { Notify(3, "That download is for another game (" + l.domain + "), not Dirt Town."); return; }
    Log("nxm link: mod %d file %d (opening its manual download)", l.modId, l.fileId);
    int waiting = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& j : jobs_) {
            if (j.modId == l.modId && (j.state == JobState::WaitingForBrowser || j.state == JobState::Failed) && (j.fileId == l.fileId || j.fileId == 0)) {
                waiting = j.id;
                j.fileId = l.fileId;
                j.nxmKey = l.key;
                j.nxmExpires = l.expires;
                j.state = JobState::Queued;
                j.error.clear();
                break;
            }
        }
        if (!waiting) {
            Job j;
            j.id = nextJobId_++;
            j.modId = l.modId;
            j.fileId = l.fileId;
            j.nxmKey = l.key;
            j.nxmExpires = l.expires;
            j.isLoader = l.modId == kLoaderNexusId;
            j.startedAt = NowUnix();
            for (auto& m : index_) if (m.modId == l.modId) { j.modName = m.name; j.thumbnailUrl = m.thumbnailUrl; }
            if (j.modName.empty()) j.modName = Fmt("Nexus mod %d", l.modId);
            for (auto& m : lib_.Mods()) if (m.linked && m.nexus.modId == l.modId) j.isUpdate = true;
            jobs_.push_back(j);
            waiting = j.id;
        }
    }
    bump();
    post(1, [this, waiting] { runJob(waiting); });
}

void Manager::CancelJob(int id) {
    setJob(id, [](Job& j) {
        j.cancel->store(true);
        if (j.state == JobState::Queued || j.state == JobState::WaitingForBrowser) { j.state = JobState::Cancelled; j.finishedAt = NowUnix(); }
    });
}
// A browser download that turned out unfinished or broken: forget our copy and that file, and wait for the next one
// (the finished file, or a new download). Twice at most; then the job fails with the error.
bool Manager::rewaitForBrowser(int id, const fs::path& copy, const std::string& why) {
    Job j;
    if (!findJob(id, j) || j.rewaits >= 2) return false;
    std::error_code ec;
    fs::remove(copy, ec);
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = sourceOf_.find(id);
        if (it != sourceOf_.end()) { rejectedDownloads_.insert(it->second); sourceOf_.erase(it); }
    }
    setJob(id, [](Job& x) { x.state = JobState::WaitingForBrowser; x.localArchive.clear(); x.error.clear(); x.rewaits++; x.done = x.total = 0; });
    Log("browser download for %s set aside (%s): waiting for the finished file", j.modName.c_str(), why.c_str());
    Notify(0, j.modName + ": the download was not finished yet. Foreman installs it as soon as your browser has saved all of it.");
    return true;
}

void Manager::RetryJob(int id) {
    Job j;
    if (!findJob(id, j)) return;
    if (j.manualDownload) {
        // take the file from Downloads again (not our copy of it), also the same file if the player kept it
        std::error_code ec;
        if (!j.localArchive.empty()) fs::remove(P(j.localArchive), ec);
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = sourceOf_.find(id);
            if (it != sourceOf_.end()) { rejectedDownloads_.erase(it->second); sourceOf_.erase(it); }
        }
        setJob(id, [](Job& x) { x.state = JobState::WaitingForBrowser; x.localArchive.clear(); x.error.clear(); x.rewaits = 0; x.done = x.total = 0;
                                x.cancel = std::make_shared<std::atomic<bool>>(false); });
        return;
    }
    setJob(id, [](Job& x) { x.state = JobState::Queued; x.error.clear(); x.cancel = std::make_shared<std::atomic<bool>>(false); x.done = x.total = 0; });
    post(1, [this, id] { runJob(id); });
}
void Manager::ClearFinishedJobs() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [](const Job& j) { return !j.active() && j.state != JobState::WaitingForBrowser; }), jobs_.end());
    }
    bump();
}
void Manager::OpenDownloadPage(int id) {
    Job j;
    if (!findJob(id, j)) return;
    OpenUrl(j.fileId ? nexus::FileDownloadPage(j.modId, j.fileId) : nexus::ModPage(j.modId) + "?tab=files");
}

void Manager::finishJob(int id, JobState s, const std::string& err) {
    Job j;
    setJob(id, [&](Job& x) { x.state = s; x.error = err; x.finishedAt = NowUnix(); j = x; });
    if (s == JobState::Failed) Notify(3, j.modName + ": " + err);
}

bool Manager::chooseFile(int modId, int wantFileId, nexus::ModFile& out, std::string& err, std::string& modName) {
    std::vector<nexus::ModFile> files;
    if (!nexus::GetFiles(modId, files, &err)) return false;
    if (wantFileId) {
        for (auto& f : files) if (f.fileId == wantFileId) { out = f; return true; }
        err = "That file is no longer on Nexus Mods.";
        return false;
    }
    // the file the mod is installed from keeps its name across versions; else the primary or newest main file
    std::string installedName;
    for (auto& m : lib_.Mods()) if (m.linked && m.nexus.modId == modId) installedName = m.nexus.fileName;
    const nexus::ModFile* best = nullptr;
    for (auto& f : files) {
        if (!f.isCurrent()) continue;
        if (!installedName.empty() && Lower(f.name) != Lower(installedName)) continue;
        if (!best || f.date > best->date) best = &f;
    }
    if (!best) for (auto& f : files) if (f.isCurrent() && f.primary) best = &f;
    if (!best) for (auto& f : files) if (f.categoryId == 1 && (!best || f.date > best->date)) best = &f;
    if (!best) for (auto& f : files) if (f.isCurrent() && (!best || f.date > best->date)) best = &f;
    if (!best) { err = "This mod has no files to download."; return false; }
    out = *best;
    (void)modName;
    return true;
}

void Manager::runJob(int id) {
    Job j;
    if (!findJob(id, j) || j.state == JobState::Cancelled) return;
    if (j.cancel->load()) { finishJob(id, JobState::Cancelled, ""); return; }
    if (!lib_.Valid()) { finishJob(id, JobState::Failed, "Dirt Town was not found. Set its folder in Settings."); return; }

    fs::path archive;
    nexus::ModFile file;
    if (!j.localArchive.empty() && j.manualDownload) {
        // the website download the watcher found: still a Nexus install (linked, update checks)
        archive = P(j.localArchive);
        std::string err, modName;
        if (!chooseFile(j.modId, j.fileId, file, err, modName)) { file = nexus::ModFile(); file.fileId = j.fileId; }
    } else if (!j.localArchive.empty()) {
        archive = P(j.localArchive);
    } else {
        setJob(id, [](Job& x) { x.state = JobState::Resolving; });
        std::string err, modName;
        if (!chooseFile(j.modId, j.fileId, file, err, modName)) { finishJob(id, JobState::Failed, err); return; }
        setJob(id, [&](Job& x) { x.fileId = file.fileId; x.fileName = file.name; x.version = file.version; x.total = file.sizeBytes; });
        j.fileId = file.fileId;

        // already downloaded?
        fs::path dl = DownloadsDir();
        std::string stem = Fmt("%d-%d-", j.modId, j.fileId);
        std::error_code ec;
        for (auto& e : fs::directory_iterator(dl, ec)) {
            std::string n = U(e.path().filename());
            if (StartsWith(n, stem) && !EndsWith(n, ".part") && e.is_regular_file(ec) &&
                (!file.sizeBytes || e.file_size(ec) == file.sizeBytes)) { archive = e.path(); break; }
        }
        if (archive.empty()) {
            // already downloaded by the browser? (Nexus names it "<name> <modId> <version> ..." or "<name>-<modId>-<version>-...")
            static fs::path browserDl = [] {
                wchar_t* p = nullptr;
                fs::path d;
                if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &p))) d = p;
                if (p) CoTaskMemFree(p);
                return d;
            }();
            fs::path best;
            fs::file_time_type bestTime{};
            for (auto& e : fs::directory_iterator(browserDl, ec)) {
                if (!e.is_regular_file(ec) || !IsArchiveName(U(e.path().filename()))) continue;
                if (!ArchiveLooksComplete(e.path())) continue;   // still downloading, or cut short
                std::vector<std::string> words;
                std::string w;
                for (char c : U(e.path().stem())) {
                    if (c == ' ' || c == '-' || c == '_') { if (!w.empty()) words.push_back(w); w.clear(); } else w += c;
                }
                if (!w.empty()) words.push_back(w);
                auto idAt = std::find(words.begin(), words.end(), std::to_string(j.modId));
                if (idAt == words.end()) continue;
                // the same version as the file we want (the word after the id), so an old download is not used for an update
                if (!file.version.empty() && idAt + 1 != words.end() && Lower(*(idAt + 1)) != Lower(Replace(file.version, "-", ".")) &&
                    Lower(*(idAt + 1)) != Lower(file.version))
                    continue;
                auto t = e.last_write_time(ec);
                if (best.empty() || t > bestTime) { best = e.path(); bestTime = t; }
            }
            if (!best.empty()) {
                fs::path dst = dl / P(stem + U(best.filename()));
                if (CopyTree(best, dst)) {
                    archive = dst;
                    Log("using the browser download already in Downloads: %s", U(best.filename()).c_str());
                }
            }
        }
        if (archive.empty()) {
            std::string key = ApiKey();
            if (key.empty()) {
                // no API key: the website download. The browser saves the file to Downloads; watchDownloads() takes it.
                setJob(id, [](Job& x) { x.state = JobState::WaitingForBrowser; x.manualDownload = true; x.error.clear(); x.startedAt = NowUnix(); });
                OpenUrl(nexus::ModPage(j.modId) + Fmt("?tab=files&file_id=%d", j.fileId));
                Notify(0, j.modName + ": on the Nexus page, click \"Manual download\" (then \"Slow download\"). The manager installs the file as soon as your browser saves it.");
                return;
            }
            std::vector<std::string> urls;
            bool needsWebsite = false;
            if (!j.nxmKey.empty() && j.nxmExpires && j.nxmExpires < NowUnix()) { j.nxmKey.clear(); }
            if (!nexus::DownloadLinks(key, j.modId, j.fileId, j.nxmKey, j.nxmExpires, urls, &needsWebsite, &err) || urls.empty()) {
                if (needsWebsite) {
                    // free accounts: the website's "Slow download" button sends the link back to us (nxm://)
                    setJob(id, [](Job& x) { x.state = JobState::WaitingForBrowser; x.error.clear(); });
                    OpenUrl(nexus::FileDownloadPage(j.modId, j.fileId));
                    Notify(0, j.modName + ": click \"Slow download\" on the Nexus page that opened; the install continues by itself.");
                    return;
                }
                finishJob(id, JobState::Failed, err.empty() ? "Nexus Mods gave no download link." : err);
                return;
            }
            // file name from the link ("/<...>/AutoDump-104-0-5-0-1796868478.zip?...")
            std::string ext = ".zip";
            {
                std::string u = urls[0];
                u = u.substr(0, u.find('?'));
                std::string last = u.substr(u.find_last_of('/') + 1);
                size_t dot = last.find_last_of('.');
                if (dot != std::string::npos && last.size() - dot <= 8) ext = Lower(last.substr(dot));
                if (EndsWith(Lower(last), ".tar.gz")) ext = ".tar.gz";
            }
            archive = dl / P(stem + SanitizeFolderName(file.name.empty() ? j.modName : file.name) + "-" + SanitizeFolderName(file.version) + ext);
            setJob(id, [](Job& x) { x.state = JobState::Downloading; x.done = 0; });
            auto t0 = std::chrono::steady_clock::now();
            uint64_t lastBytes = 0; auto lastT = t0;
            bool ok = false;
            for (size_t u = 0; u < urls.size() && !ok; u++) {
                ok = HttpDownload(urls[u], archive, {}, [&](uint64_t done, uint64_t total) {
                    auto now = std::chrono::steady_clock::now();
                    double dt = std::chrono::duration<double>(now - lastT).count();
                    if (dt >= 0.25 || done == total) {
                        double bps = dt > 0 ? (done - lastBytes) / dt : 0;
                        lastBytes = done; lastT = now;
                        setJob(id, [&](Job& x) { x.done = done; if (total) x.total = total; x.bytesPerSec = x.bytesPerSec * 0.6 + bps * 0.4; });
                    }
                }, j.cancel.get(), &err);
                if (j.cancel->load()) { finishJob(id, JobState::Cancelled, ""); return; }
            }
            if (!ok) { finishJob(id, JobState::Failed, err); return; }
        }
    }

    // a browser download taken before it was finished: wait for the finished one instead of failing
    if (j.manualDownload && !ArchiveLooksComplete(archive) && rewaitForBrowser(id, archive, "it was not finished")) return;

    // extract
    setJob(id, [](Job& x) { x.state = JobState::Extracting; });
    fs::path staged = AppDataDir() / L"staging" / std::to_wstring(GetCurrentProcessId()) / std::to_wstring(id);
    RemoveTree(staged);
    std::string err;
    if (!ExtractArchive(archive, staged, &err)) {
        RemoveTree(staged);
        if (j.manualDownload && rewaitForBrowser(id, archive, "it could not be unpacked")) return;
        // a bad cached download: throw it away so a retry downloads it again
        if (j.localArchive.empty() || j.manualDownload) { std::error_code ec; fs::remove(archive, ec); }
        RemoveTree(staged);
        finishJob(id, JobState::Failed, "Could not unpack the download: " + err);
        return;
    }
    if (j.cancel->load()) { RemoveTree(staged); finishJob(id, JobState::Cancelled, ""); return; }

    // install
    setJob(id, [](Job& x) { x.state = JobState::Installing; });
    NexusLink link;
    std::string suggested = file.name.empty() ? j.modName : file.name;
    if (j.localArchive.empty() || j.manualDownload) {
        link.modId = j.modId;
        link.fileId = j.fileId;
        link.version = file.version;
        link.fileName = file.name;
        link.modName = j.modName;
        link.installedAt = NowUnix();
        link.fileDate = file.date;
        link.archive = U(archive.filename());
        // keep the player's "pinned" choice across updates
        for (auto& m : lib_.Mods()) if (m.linked && m.nexus.modId == j.modId) link.autoUpdate = m.nexus.autoUpdate;
    } else {
        // a local archive: name the folder after the file, without Nexus' "-104-0-5-0-1796868478" tail
        std::string s = suggested;
        auto parts = Split(s, '-');
        if (parts.size() >= 3) {
            size_t keep = parts.size();
            while (keep > 1 && !parts[keep - 1].empty() && std::all_of(parts[keep - 1].begin(), parts[keep - 1].end(), ::isdigit)) keep--;
            if (keep < parts.size() - 1) { s.clear(); for (size_t i = 0; i < keep; i++) s += (i ? "-" : "") + parts[i]; }
        }
        suggested = s;
    }
    InstallResult r = lib_.InstallStaged(staged, suggested, link, GameRunning());
    RemoveTree(staged);
    if (!r.ok && j.manualDownload && StartsWith(r.error, "This download does not contain") && rewaitForBrowser(id, archive, "it had no mod in it")) return;
    if (!r.ok) {
        if (j.manualDownload) r.error += " If the download was cut short, delete it from your Downloads folder and download it again; Foreman takes the new one.";
        finishJob(id, JobState::Failed, r.error);
        return;
    }
    setJob(id, [&](Job& x) {
        x.messages = r.messages;
        x.needsRestart = r.needsRestart;
        x.pending = r.pending;
        x.state = JobState::Done;
        x.finishedAt = NowUnix();
    });
    for (auto& f : r.folders) lib_.SetUpdateState(f, UpdateState::UpToDate, file.version, 0, "");
    if (j.modId && !j.isLoader) installRequirements(j.modId, j.modName);
    if (j.modId && !j.isLoader) needsNewerLoader(r.folders, j.modName);
    RecordEvent(j.isUpdate ? "mod_updated" : "mod_installed", j.modName + (file.version.empty() ? "" : " " + file.version));
    std::string what = j.isUpdate ? "Updated " : "Installed ";
    Notify(1, what + j.modName + (file.version.empty() ? "" : " " + file.version) +
                  (r.needsRestart ? (InGame() ? " - restart the game to load it." : " - it loads at the next game start.") : "."));
    if (r.loaderUpdated) post(0, [this] { lib_.Scan(); });
}

// A job without an API key waits for the browser: Nexus names its files "<name>-<modId>-<version>-<time>.<ext>".
// A new archive in Downloads with "-<modId>-" in its name and a 10-digit time at its end belongs to that job.
void Manager::watchDownloads() {
    std::vector<Job> waiting;
    {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto& j : jobs_) if (j.state == JobState::WaitingForBrowser && j.manualDownload) waiting.push_back(j);
    }
    if (waiting.empty()) return;
    static fs::path downloads = [] {
        wchar_t* p = nullptr;
        fs::path d;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &p))) d = p;
        if (p) CoTaskMemFree(p);
        return d;
    }();
    if (downloads.empty()) return;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(downloads, ec)) {
        if (!e.is_regular_file(ec)) continue;
        std::string name = U(e.path().filename());
        if (!IsArchiveName(name)) continue;                       // .crdownload / .part are still coming
        auto ft = fs::last_write_time(e.path(), ec);
        int64_t mtime = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::clock_cast<std::chrono::system_clock>(ft).time_since_epoch()).count();
        uint64_t size = e.file_size(ec);
        // still being written? Firefox makes the file empty at once and fills "<name>.part"; any browser may pause
        if (size == 0 || NowUnix() - mtime < 3) continue;
        {
            std::wstring w = e.path().wstring();
            bool partner = false;
            for (const wchar_t* ext : {L".part", L".crdownload", L".download", L".partial", L".opdownload"})
                if (fs::exists(fs::path(w + ext), ec)) partner = true;
            if (partner) continue;
        }
        std::wstring rejectKey = e.path().wstring() + L"|" + std::to_wstring(size) + L"|" + std::to_wstring(mtime);
        if (rejectedDownloads_.count(rejectKey)) continue;
        // Nexus names its files "<name>-<modId>-<version>-<time>.zip" or, since December 2026,
        // "<name> <modId> <version> <time> <code>.zip": the mod id is one of the name's words
        std::vector<std::string> words;
        {
            std::string w;
            for (char c : U(e.path().stem())) {
                if (c == ' ' || c == '-' || c == '_') { if (!w.empty()) words.push_back(w); w.clear(); }
                else w += c;
            }
            if (!w.empty()) words.push_back(w);
        }
        for (auto& j : waiting) {
            auto idAt = std::find(words.begin(), words.end(), std::to_string(j.modId));
            bool idWord = idAt != words.end();
            // the word after the id is the file's version: an older download of the same mod is not this update
            if (idWord && !j.version.empty() && idAt + 1 != words.end()) {
                std::string v = Lower(*(idAt + 1)), want = Lower(j.version);
                if (v != want && v != Lower(Replace(j.version, "-", ".")) && CompareVersions(v, want) != 0) continue;
            }
            // a file with the mod's id in its name is that mod's, however old (a download from before also counts);
            // without the id, only a file that arrived after the click
            if (!idWord && mtime + 5 < j.startedAt) continue;
            // one install waiting and a new archive arrived after the click: that is the one
            if (!idWord && !(waiting.size() == 1 && mtime >= j.startedAt)) continue;
            // finished? the size must hold still for a moment
            auto key = e.path().wstring();
            auto it = seenDownloads_.find(key);
            if (it == seenDownloads_.end() || it->second != (int64_t)size) { seenDownloads_[key] = (int64_t)size; continue; }
            // the browser has let go of it (no one writing), and the archive's end is there
            HANDLE h = CreateFileW(key.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;
            CloseHandle(h);
            if (!ArchiveLooksComplete(e.path())) continue;
            // take it into our downloads folder (the original stays where the browser put it)
            fs::path dst = DownloadsDir() / P(Fmt("%d-%d-", j.modId, j.fileId) + name);
            if (!CopyTree(e.path(), dst)) continue;
            Log("browser download for %s: %s", j.modName.c_str(), name.c_str());
            setJob(j.id, [&](Job& x) { x.localArchive = U(dst); x.state = JobState::Queued; x.fileName = name; });
            {
                std::lock_guard<std::mutex> lk(mu_);
                sourceOf_[j.id] = rejectKey;
            }
            int id = j.id;
            post(1, [this, id] { runJob(id); });
            seenDownloads_.erase(key);
            break;
        }
    }
}

// ================================================================================================ installed mods
void Manager::SetEnabled(const std::string& folder, bool on) {
    post(0, [this, folder, on] {
        std::string msg;
        bool ok = lib_.SetEnabled(folder, on, GameRunning(), &msg);
        if (!ok) Notify(3, msg);
        else if (GameRunning()) Notify(0, msg);
        // on in Foreman is on in the game too: its official copies leave the game's [[mod_off]] list
        ModEntry m;
        if (ok && on && lib_.Find(folder, m) && m.gameOff)
            for (auto& id : m.gameIds) { std::string x; lib_.SetGameModOn(id, true, GameRunning(), &x); }
    });
}
void Manager::SetGameModOn(const std::string& key, bool on) {
    post(0, [this, key, on] {
        GameMod g;
        std::string id = lib_.FindGameMod(key, g) ? g.id : key;
        std::string msg;
        bool ok = lib_.SetGameModOn(id, on, GameRunning(), &msg);
        Notify(ok ? (GameRunning() ? 0 : 1) : 3, msg);
    });
}
void Manager::Uninstall(const std::string& folder) {
    post(0, [this, folder] {
        std::string msg;
        ModEntry m;
        lib_.Find(folder, m);
        bool ok = lib_.Uninstall(folder, GameRunning(), &msg);
        if (ok) RecordEvent("mod_removed", m.displayName());
        Notify(ok ? 1 : 3, msg);
    });
}
void Manager::LinkMod(const std::string& folder, int modId) {
    post(0, [this, folder, modId] {
        NexusLink l;
        l.modId = modId;
        ModEntry m;
        if (lib_.Find(folder, m)) l.version = m.version;
        nexus::ModSummary s;
        if (FindNexusMod(modId, s)) l.modName = s.name;
        // which file is it? the one whose version matches what is installed, if any
        std::vector<nexus::ModFile> files;
        std::string err;
        if (nexus::GetFiles(modId, files, &err)) {
            for (auto& f : files) if (!l.version.empty() && CompareVersions(f.version, l.version) == 0) { l.fileId = f.fileId; l.fileName = f.name; l.fileDate = f.date; break; }
        }
        l.installedAt = m.modified;
        if (modId <= 0) lib_.Unlink(folder); else lib_.LinkToNexus(folder, l);
        checkUpdatesNow();
    });
}
void Manager::Rescan() { post(0, [this] { lib_.Scan(); }); }
void Manager::ApplyProfile(const std::string& name) {
    post(0, [this, name] {
        std::string msg;
        bool ok = lib_.ApplyProfile(name, GameRunning(), &msg);
        Notify(ok ? 1 : 2, msg);
    });
}

// ================================================================================================ the game
void Manager::RestartGame() {
    uint32_t pid = FindGameProcess();
    if (!pid) {
        if (lib_.HasPending()) lib_.ApplyPending(nullptr);
        dtmm::LaunchGame();
        return;
    }
    if (!StartApplier(pid, true)) {
        Notify(3, "The desktop app is not installed, so the game cannot restart by itself. Quit and start it again.");
        return;
    }
    Notify(0, "Restarting Dirt Town...");
    AskGameToClose(pid);
}
void Manager::RepairLoader() {
    post(0, [this] {
        std::string msg;
        bool ok = lib_.RepairLoader(FindGameProcess() != 0, &msg);
        Notify(ok ? 1 : 3, msg);
        if (ok) checkUpdatesNow();
    });
}
void Manager::LaunchGame() {
    if (lib_.HasPending() && FindGameProcess() == 0) lib_.ApplyPending(nullptr);
    dtmm::LaunchGame();
}

// ================================================================================================ Finepoint check-ins
// Every 60 s the manager that owns the pipe (the game's, or the desktop app's while the game is closed) reports in to
// finepointinteractive.com: a random install id, versions, the game's state, the mods that are on (when they changed,
// and hourly), and what happened (mods installed / updated / removed). Nothing identifying. The answer carries the
// messages Finepoint wrote for players; they show as notes and stay listed in Settings. Off: Settings > Privacy.
static std::string CheckInUrl(const char* path) {
    wchar_t buf[512];
    DWORD n = GetEnvironmentVariableW(L"DTMM_TELEMETRY_URL", buf, 512);   // a test server ("http://127.0.0.1:8787")
    std::string base = n && n < 512 ? U(std::wstring(buf, n)) : "https://finepointinteractive.com";
    return base + path;
}

void Manager::SetGameState(const char* state) {
    std::lock_guard<std::mutex> lk(mu_);
    gameState_ = state;
}
void Manager::RecordEvent(const char* kind, const std::string& detail) {
    std::lock_guard<std::mutex> lk(mu_);
    if (eventQueue_.size() >= 50) return;
    eventQueue_.push_back({kind, detail});
    eventTimes_.push_back(NowUnix());
}
std::vector<Manager::Message> Manager::Messages() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<Message> out;
    for (auto& m : messages_) {
        bool gone = m.dismissible && std::find(settings_.dismissedMessages.begin(), settings_.dismissedMessages.end(), m.id) != settings_.dismissedMessages.end();
        if (!gone) out.push_back(m);
    }
    return out;
}
void Manager::DismissMessage(int id) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        bool ok = false;
        for (auto& m : messages_) if (m.id == id && m.dismissible) ok = true;
        if (!ok) return;
        auto& d = settings_.dismissedMessages;
        if (std::find(d.begin(), d.end(), id) == d.end()) d.push_back(id);
        if (d.size() > 200) d.erase(d.begin(), d.begin() + (d.size() - 200));
    }
    saveSettings();
    bump();
}

void Manager::SetShareUsage(bool on) {
    std::string id;
    {
        std::lock_guard<std::mutex> lk(mu_);
        settings_.shareUsage = on;
        id = settings_.installId;
    }
    saveSettings();
    bump();
    if (!on) {
        // forget everything stored for this install on Finepoint's side
        post(2, [id] {
            Json b = Json::object();
            b.set("id", id);
            HttpResponse r = HttpRequest("POST", CheckInUrl("/api/foreman/forget"), {{"Content-Type", "application/json"}}, b.dump(), 15000);
            Log("usage statistics off; %s", r.ok() ? "Finepoint removed this install's data" : ("could not reach Finepoint: " + r.error).c_str());
        });
    } else {
        lastCheckIn_ = 0;
    }
}

// ================================================================================================ Foreman's own update
// latest.json on finepointinteractive.com: {"version": "1.2.0", "url": "https://finepointinteractive.com/...zip",
// "sha256": "...", "notes": "..."}. The zip is taken only from finepointinteractive.com and only with that SHA-256;
// it is the same download players get from the site (ForemanSetup.exe beside its "Foreman files"). The installer runs
// with --update: it waits for the game and Foreman's app to close and keeps every choice the player made.
static std::string ForemanUpdateManifestUrl() {
    // FOREMAN_UPDATE_URL: a test manifest (also lets the zip come from a local test server)
    wchar_t buf[1024];
    DWORD n = GetEnvironmentVariableW(L"FOREMAN_UPDATE_URL", buf, 1024);
    if (n && n < 1024) return U(std::wstring(buf, n));
    return "https://finepointinteractive.com/projects/dirttown/foreman/latest.json";
}
static bool AllowedUpdateUrl(const std::string& url) {
    if (StartsWith(url, "https://finepointinteractive.com/")) return true;
    // a test manifest may point at a local test server
    return GetEnvironmentVariableW(L"FOREMAN_UPDATE_URL", nullptr, 0) > 0 && (StartsWith(url, "http://127.0.0.1:") || StartsWith(url, "http://localhost:"));
}

SelfUpdate Manager::ForemanUpdate() const { std::lock_guard<std::mutex> lk(mu_); return self_; }
void Manager::CheckForemanUpdate() {
    lastSelfCheck_ = NowUnix();
    manualSelfCheck_ = true;
    { std::lock_guard<std::mutex> lk(mu_); if (self_.state != "downloading" && self_.state != "waiting") { self_.state = "checking"; self_.error.clear(); } }
    bump();
    post(2, [this] { checkForemanUpdate(); });
}

void Manager::checkForemanUpdate() {
    auto set = [&](const std::function<void(SelfUpdate&)>& fn) { { std::lock_guard<std::mutex> lk(mu_); fn(self_); } bump(); };
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (self_.state == "downloading" || self_.state == "waiting") return;
    }
    set([](SelfUpdate& u) { u.state = "checking"; u.error.clear(); });
    HttpResponse r = HttpRequest("GET", ForemanUpdateManifestUrl(), {{"Cache-Control", "no-cache"}}, "", 15000);
    Json m = r.ok() ? Json::parse(r.body) : Json();
    std::string version = m["version"].str(), url = m["url"].str(), sha = Lower(m["sha256"].str()), notes = m["notes"].str();
    if (!m.isObject() || version.empty()) {
        set([&](SelfUpdate& u) { u.state = "failed"; u.error = r.ok() ? "the update information could not be read" : "finepointinteractive.com could not be reached"; u.checkedAt = NowUnix(); });
        Log("self-update: check failed (HTTP %d)", r.status);
        if (manualSelfCheck_.exchange(false)) Notify(2, std::string("Could not check for a new Foreman: ") + (r.ok() ? "the update information could not be read." : "finepointinteractive.com could not be reached."));
        return;
    }
    if (CompareVersions(version, kVersion) <= 0) {
        set([&](SelfUpdate& u) { u.state = "current"; u.version = version; u.checkedAt = NowUnix(); });
        if (manualSelfCheck_.exchange(false)) Notify(0, std::string("You have the latest Foreman (") + kVersion + ").");
        return;
    }
    if (!AllowedUpdateUrl(url) || sha.size() != 64) {
        set([&](SelfUpdate& u) { u.state = "failed"; u.version = version; u.error = "the update is not from finepointinteractive.com"; u.checkedAt = NowUnix(); });
        Log("self-update: %s refused: url %s", version.c_str(), url.c_str());
        return;
    }
    Log("self-update: Foreman %s is out (this is %s)", version.c_str(), kVersion);
    if (manualSelfCheck_.exchange(false)) Notify(1, "Foreman " + version + " is out: downloading it now.");
    set([&](SelfUpdate& u) { u.state = "downloading"; u.version = version; u.notes = notes; u.checkedAt = NowUnix(); });
    fs::path dir = AppDataDir() / L"update";
    fs::path zip = dir / P("Foreman-" + SanitizeFolderName(version) + ".zip");
    fs::path unpacked = dir / P(SanitizeFolderName(version));
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::string err;
    bool have = fs::exists(zip, ec) && Lower(Sha256FileHex(zip)) == sha;
    if (!have && !HttpDownload(url, zip, {}, nullptr, nullptr, &err)) {
        set([&](SelfUpdate& u) { u.state = "failed"; u.error = "download failed: " + err; });
        return;
    }
    if (Lower(Sha256FileHex(zip)) != sha) {
        fs::remove(zip, ec);
        set([&](SelfUpdate& u) { u.state = "failed"; u.error = "the download did not match its checksum and was deleted"; });
        Log("self-update: %s checksum mismatch: deleted", version.c_str());
        return;
    }
    RemoveTree(unpacked);
    if (!ExtractArchive(zip, unpacked, &err)) {
        set([&](SelfUpdate& u) { u.state = "failed"; u.error = "could not unpack the update: " + err; });
        return;
    }
    fs::path setup;
    for (auto it = fs::recursive_directory_iterator(unpacked, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (Lower(U(it->path().filename())) == "foremansetup.exe" && fs::is_directory(it->path().parent_path() / L"Foreman files", ec)) { setup = it->path(); break; }
    if (setup.empty()) {
        set([&](SelfUpdate& u) { u.state = "failed"; u.error = "the update has no ForemanSetup.exe"; });
        return;
    }
    set([&](SelfUpdate& u) { u.state = "ready"; u.setup = setup; });
    Log("self-update: Foreman %s downloaded and checked", version.c_str());
    // in the game: hand it over now, it installs when the game closes. In the desktop app: INSTALL NOW (Settings) installs
    // at once; otherwise Stop() hands it over when the window closes, and it installs in the background (no click needed).
    Settings s = GetSettings();
    if (s.foremanUpdateLaunched == version) { set([](SelfUpdate& u) { u.state = "waiting"; }); return; }
    if (host_ == Host::Game || GameRunning()) InstallForemanUpdate(false);
    else Notify(1, "Foreman " + version + " is ready: it installs by itself when you close this window (or INSTALL NOW in Settings > Foreman itself).");
}

int Manager::BackgroundForemanUpdate() {
    host_ = Host::Desktop;
    loadSettings();
    if (!GetSettings().updateForeman) { Log("background update: off in Settings"); return 0; }
    checkForemanUpdate();
    SelfUpdate u = ForemanUpdate();
    Log("background update: %s%s%s", u.state.c_str(), u.version.empty() ? "" : (" " + u.version).c_str(), u.error.empty() ? "" : (": " + u.error).c_str());
    if (u.state == "ready") return InstallForemanUpdate(false) ? 0 : 1;
    return u.state == "failed" ? 1 : 0;
}

bool Manager::InstallForemanUpdate(bool quitApp) {
    SelfUpdate u = ForemanUpdate();
    if (u.setup.empty() || (u.state != "ready" && u.state != "waiting")) return false;
    std::wstring cmd = L"\"" + u.setup.wstring() + L"\" --update --log \"" + (AppDataDir() / L"update" / L"setup.log").wstring() + L"\"";
    if (uint32_t game = FindGameProcess()) cmd += L" --wait-pid " + std::to_wstring(game);
    if (quitApp) cmd += L" --wait-pid " + std::to_wstring(GetCurrentProcessId()) + L" --relaunch";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(u.setup.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr,
                        u.setup.parent_path().c_str(), &si, &pi)) {
        { std::lock_guard<std::mutex> lk(mu_); self_.state = "failed"; self_.error = Fmt("the installer could not start (Windows error %lu)", GetLastError()); }
        bump();
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    {
        std::lock_guard<std::mutex> lk(mu_);
        self_.state = "waiting";
        settings_.foremanUpdateLaunched = u.version;
    }
    saveSettings();
    Log("self-update: installer started for %s%s", u.version.c_str(), quitApp ? " (the app closes for it)" : "");
    if (quitApp) quitRequested_ = true;
    else Notify(1, "Foreman " + u.version + (host_ == Host::Game ? " installs when you close the game." : " installs when you close Foreman and the game."));
    bump();
    return true;
}

void Manager::checkIn() {
    Settings s = GetSettings();
    if (!s.shareUsage || s.installId.size() != 32) return;
    Json b = Json::object();
    b.set("id", s.installId);
    b.set("foremanVersion", kVersion);
    LoaderInfo li = lib_.Loader();
    if (!li.gameVersion.empty()) b.set("gameVersion", li.gameVersion);
    if (!li.gameBuild.empty()) b.set("gameBuild", li.gameBuild);
    if (!li.steamBranch.empty()) b.set("branch", li.steamBranch);
    // what the loader found in the game at its last start (mods\.foreman\health.json), so a game update that breaks
    // something shows on the panel
    {
        std::string text;
        if (ReadFileText(lib_.GameDir() / L"mods" / L".foreman" / L"health.json", text)) {
            Json hj = Json::parse(text);
            if (hj.isObject()) b.set("health", hj);
        }
    }
    std::vector<std::pair<std::string, std::string>> events;
    std::vector<int64_t> times;
    std::vector<int> acks;
    {
        std::lock_guard<std::mutex> lk(mu_);
        b.set("state", host_ == Host::Game ? gameState_ : (gameRunning_ ? std::string("closed") : std::string("desktop")));
        events.swap(eventQueue_);
        times.swap(eventTimes_);
        acks = seenToAck_;
    }
    // the mods that are on: when the list changed, and once an hour
    Json mods = Json::array();
    std::string sig;
    for (auto& m : lib_.Mods()) {
        if (m.system || !m.enabled()) continue;
        Json o = Json::object();
        o.set("folder", m.folder);
        o.set("name", m.displayName());
        if (!m.version.empty()) o.set("version", m.version);
        if (m.linked && m.nexus.modId) o.set("nexusId", m.nexus.modId);
        // whether it loaded at the last game start, and on which build (for "how mods do on each game version")
        std::string status = m.logLevel == 1 ? "ok" : m.logLevel == 3 ? "fail" : "";
        if (!status.empty() && li.gameBuild.size() == 12) {
            o.set("status", status);
            o.set("build", li.gameBuild);
            if (status == "fail") o.set("reason", m.logStatus.substr(0, 120));
        }
        mods.push(o);
        sig += m.folder + "@" + m.version + ":" + status + ";";
    }
    // Steam Workshop mods that are on, as "workshop:<item>" (the site keeps any folder name)
    for (auto& g : lib_.GameMods()) {
        if (g.source != GameMod::Workshop || !g.on || !g.workshopItem) continue;
        Json o = Json::object();
        o.set("folder", g.key());
        o.set("name", g.displayName());
        if (!g.version.empty()) o.set("version", g.version);
        std::string status = g.level == 1 ? "ok" : g.level == 3 ? "fail" : "";
        if (!status.empty() && li.gameBuild.size() == 12) {
            o.set("status", status);
            o.set("build", li.gameBuild);
            if (status == "fail") o.set("reason", g.status.substr(0, 120));
        }
        mods.push(o);
        sig += g.key() + "@" + g.version + ":" + status + ";";
    }
    if (sig != lastModsSig_ || NowUnix() - lastModsSent_ >= 3600) b.set("mods", mods);
    Json ev = Json::array();
    for (size_t i = 0; i < events.size(); i++) {
        Json e = Json::object();
        e.set("kind", events[i].first);
        if (!events[i].second.empty()) e.set("detail", events[i].second);
        e.set("ts", times[i]);
        ev.push(e);
    }
    if (ev.size()) b.set("events", ev);
    Json seen = Json::array();
    for (int id : acks) seen.push(id);
    if (seen.size()) b.set("seen", seen);

    HttpResponse r = HttpRequest("POST", CheckInUrl("/api/foreman/checkin"), {{"Content-Type", "application/json"}}, b.dump(), 15000);
    if (!r.ok()) {
        // offline or the site is down: keep the events for the next try
        std::lock_guard<std::mutex> lk(mu_);
        for (size_t i = 0; i < events.size() && eventQueue_.size() < 50; i++) { eventQueue_.push_back(events[i]); eventTimes_.push_back(times[i]); }
        return;
    }
    if (b.has("mods")) { lastModsSig_ = sig; lastModsSent_ = NowUnix(); }
    Json j = Json::parse(r.body);
    std::vector<Message> list, fresh;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        seenToAck_.erase(std::remove_if(seenToAck_.begin(), seenToAck_.end(),
                                        [&](int id) { return std::find(acks.begin(), acks.end(), id) != acks.end(); }), seenToAck_.end());
        for (auto& m : j["messages"].items()) {
            Message msg;
            msg.id = m["id"].i32();
            if (msg.id <= 0) continue;
            msg.title = FixMojibake(m["title"].str());
            msg.body = FixMojibake(m["body"].str());
            msg.level = m["level"].str("info");
            msg.link = m["link"].str();
            if (!StartsWith(msg.link, "https://")) msg.link.clear();
            msg.dismissible = m["dismissible"].boolean(true);
            msg.time = NowUnix();
            for (auto& old : messages_) if (old.id == msg.id) msg.time = old.time;
            auto& shown = settings_.shownMessages;
            if (std::find(shown.begin(), shown.end(), msg.id) == shown.end()) {
                shown.push_back(msg.id);
                if (shown.size() > 200) shown.erase(shown.begin(), shown.begin() + (shown.size() - 200));
                seenToAck_.push_back(msg.id);
                fresh.push_back(msg);
            }
            list.push_back(msg);
        }
        changed = list.size() != messages_.size() || !fresh.empty();
        for (size_t i = 0; !changed && i < list.size(); i++) changed = list[i].id != messages_[i].id;
        messages_ = list;      // switched off or expired on the server: gone here too
    }
    if (!fresh.empty()) saveSettings();
    for (auto& m : fresh) {
        int level = m.level == "good" ? 1 : m.level == "warn" ? 2 : m.level == "alert" ? 3 : 0;
        Notify(level, m.title + " - " + m.body);
    }
    if (changed) bump();
}

// ================================================================================================ notes
void Manager::Notify(int level, const std::string& text) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        toasts_.push_back({nextToastId_++, text, level, NowUnix()});
        while (toasts_.size() > 50) toasts_.pop_front();
    }
    Log("note: %s", text.c_str());
    bump();
}
std::vector<Toast> Manager::Toasts(int64_t sinceId) const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<Toast> out;
    for (auto& t : toasts_) if (t.id > sinceId) out.push_back(t);
    return out;
}

// ================================================================================================ images
const ImageEntry* Manager::Image(const std::string& url, int maxW, int maxH) {
    if (url.empty()) return nullptr;
    // caller holds LockImages()
    auto it = images_.find(url);
    if (it != images_.end()) { it->second.lastUsed = NowUnix(); return &it->second; }
    ImageEntry& e = images_[url];
    e.state = ImageEntry::Loading;
    e.lastUsed = NowUnix();
    post(2, [this, url, maxW, maxH] {
        fs::path cache = AppDataDir() / L"cache" / L"img" / P(Sha1Hex(url));
        std::vector<uint8_t> bytes;
        if (StartsWith(url, "file:")) ReadFileBytes(P(url.substr(5)), bytes);       // a picture that ships with Foreman
        else if (!ReadFileBytes(cache, bytes) || bytes.empty()) {
            HttpResponse r = HttpRequest("GET", url, {}, "", 20000);
            if (r.ok()) {
                bytes.assign(r.body.begin(), r.body.end());
                std::error_code ec;
                fs::create_directories(cache.parent_path(), ec);
                WriteFileAtomic(cache, r.body);
            }
        }
        ImageRGBA img;
        bool ok = !bytes.empty() && DecodeImage(bytes, maxW, maxH, img);
        std::lock_guard<std::mutex> lk(imgMu_);
        ImageEntry& e2 = images_[url];
        e2.state = ok ? ImageEntry::Ready : ImageEntry::Failed;
        e2.img = std::move(img);
        e2.generation++;
    });
    return &e;
}
void Manager::ForgetImages(const std::function<bool(const std::string&)>& pred) {
    for (auto it = images_.begin(); it != images_.end();) {
        if (it->second.state != ImageEntry::Loading && pred(it->first)) it = images_.erase(it);
        else ++it;
    }
}

// ================================================================================================ misc
fs::path Manager::DownloadsDir() const {
    fs::path d = AppDataDir() / L"downloads";
    std::error_code ec;
    fs::create_directories(d, ec);
    return d;
}
void Manager::ClearDownloadCache() {
    post(0, [this] {
        RemoveTree(DownloadsDir());
        RemoveTree(AppDataDir() / L"cache");
        Notify(1, "Cleared the downloads cache.");
    });
}
uint64_t Manager::DownloadCacheSize() const { return DirectorySize(DownloadsDir()); }

}  // namespace dtmm
