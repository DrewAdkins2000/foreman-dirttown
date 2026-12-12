// The manager: everything the UI shows and does, run on worker threads. One instance per process (the game's
// code mod or the desktop app). The UI reads state through the accessors (copies, taken under the lock).
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "modlib.h"
#include "nexus.h"
#include "platform.h"

namespace dtmm {

enum class Host { Game, Desktop, Applier };

enum class AutoUpdate { Off = 0, Notify = 1, Install = 2 };

struct Settings {
    std::string apiKeyProtected;      // DPAPI, base64
    AutoUpdate autoUpdate = AutoUpdate::Install;
    int checkIntervalMin = 60;
    bool showAdult = false;
    bool confirmUninstall = true;
    bool notifyInGame = true;         // toasts in the game for updates and finished installs
    bool autoRequirements = true;     // installing a mod installs the mods it needs
    std::string gameDirOverride;
    std::string ssoAppSlug;           // only when registered with Nexus Mods
    int browseSort = 0;
    bool compactList = false;
    float uiScale = 1.0f;
    bool shareUsage = true;           // anonymous usage statistics to finepointinteractive.com (opt-out)
    std::string installId;            // random, made on first run; not linked to the player
    std::vector<int> dismissedMessages; // messages the player closed
    std::vector<int> shownMessages;     // messages already announced with a note
    bool updateForeman = true;          // download Foreman's own updates from finepointinteractive.com and install them
    std::string foremanUpdateLaunched;  // the version whose update was handed to the installer (not twice)
};

// Foreman's own update (from finepointinteractive.com/projects/dirttown/foreman/latest.json)
struct SelfUpdate {
    std::string state = "idle";       // idle, checking, current, downloading, ready, waiting (for the game to close), failed
    std::string version, notes, error;
    int64_t checkedAt = 0;
    std::filesystem::path setup;      // the new ForemanSetup.exe, unpacked next to its "Foreman files"
};

enum class JobState { Queued, Resolving, WaitingForBrowser, Downloading, Extracting, Installing, Done, Failed, Cancelled };

struct Job {
    int id = 0;
    int modId = 0, fileId = 0;
    std::string modName, fileName, version;
    bool isUpdate = false, isLoader = false, automatic = false;
    std::string localArchive;         // installing a file from disk
    JobState state = JobState::Queued;
    uint64_t done = 0, total = 0;
    double bytesPerSec = 0;
    std::string error;
    std::vector<std::string> messages;
    bool needsRestart = false, pending = false;
    int64_t startedAt = 0, finishedAt = 0;
    std::string nxmKey;               // from an nxm link (non-premium)
    int64_t nxmExpires = 0;
    std::string thumbnailUrl;
    std::string requiredBy;           // installed because another mod needs it
    bool manualDownload = false;      // no API key: waiting for the file the browser saves to Downloads
    int rewaits = 0;                  // times a browser download turned out unfinished and was waited for again
    std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
    bool active() const { return state != JobState::Done && state != JobState::Failed && state != JobState::Cancelled; }
};

struct Toast { int64_t id; std::string text; int level; int64_t time; };   // level 0 info 1 good 2 warn 3 error

struct BrowseState {
    nexus::SearchQuery query;
    std::vector<nexus::ModSummary> mods;
    int total = 0;
    bool loading = false;
    std::string error;
    int64_t generation = 0;
};

struct DetailState {
    bool loading = false, filesLoading = false;
    bool loaded = false, filesLoaded = false;
    nexus::ModDetails mod;
    std::vector<nexus::ModFile> files;
    std::string error;
};

// Images for the UI: the manager downloads and decodes; the UI makes textures from the pixels.
struct ImageEntry {
    enum State { Loading, Ready, Failed } state = Loading;
    ImageRGBA img;
    int64_t lastUsed = 0;
    int64_t generation = 0;
};

class Manager {
public:
    static Manager& Get();
    void Start(Host host, const fs::path& gameDirHint);   // starts the workers, scans, checks updates
    void Stop();
    Host GetHost() const { return host_; }
    bool InGame() const { return host_ == Host::Game; }
    bool IsPrimary() const { return primary_; }

    // ---- state
    ModLibrary& Library() { return lib_; }
    Settings GetSettings() const;
    void UpdateSettings(const std::function<void(Settings&)>& fn);
    nexus::Account GetAccount() const;
    std::string ApiKey() const;
    bool HasApiKey() const;
    bool GameRunning() const;
    std::string GameDirError() const;
    BrowseState Browse() const;
    DetailState Detail(int modId);                   // starts loading when unknown
    std::vector<Job> Jobs() const;
    std::vector<Toast> Toasts(int64_t sinceId) const;
    std::vector<nexus::ModSummary> NexusIndex() const;
    bool FindNexusMod(int modId, nexus::ModSummary& out) const;
    int64_t LastUpdateCheck() const { return lastCheck_; }
    bool CheckingUpdates() const { return checking_; }
    std::string LoaderLatestVersion() const;
    int UpdatesAvailable() const;                    // mods with an update (plus the loader)
    int64_t StateGeneration() const { return gen_.load(); }   // changes whenever something the UI shows changes

    // ---- account
    void SetApiKey(const std::string& key);          // validates on a worker
    void SignOut();
    void SignInWithNexus();                          // SSO (needs a registered app slug)

    // ---- browsing
    void Search(const nexus::SearchQuery& q);
    void LoadMore();
    void RefreshDetail(int modId);

    // ---- installing
    // Installs the mod's best file (fileId 0: the primary / newest main file, asks when unclear).
    int Install(int modId, int fileId, bool isUpdate = false, bool automatic = false, const std::string& requiredBy = "");
    // what a mod needs on Nexus (its list, and what its description says it needs); loader requirements excluded
    std::vector<std::pair<int, std::string>> Requirements(int modId);
    int InstallLocalFile(const fs::path& archive);
    void HandleNxm(const std::string& url);
    void CancelJob(int id);
    void RetryJob(int id);
    void ClearFinishedJobs();
    void OpenDownloadPage(int id);                   // the website step for non-premium members

    // ---- the installed mods
    void SetEnabled(const std::string& folder, bool on);
    void Uninstall(const std::string& folder);
    void UpdateMod(const std::string& folder);
    void UpdateAll();
    void CheckForUpdates(bool force);
    void LinkMod(const std::string& folder, int modId);
    void Rescan();
    void ApplyProfile(const std::string& name);

    // ---- the game
    void RepairLoader();
    void RestartGame();                              // applies pending changes and starts the game again
    SelfUpdate ForemanUpdate() const;
    void CheckForemanUpdate();                       // now (also every 6 hours on its own)
    bool InstallForemanUpdate(bool quitApp);         // hand the ready update to the installer; quitApp: the desktop app closes for it
    bool QuitRequested() const { return quitRequested_.load(); }
    void LaunchGame();

    // ---- notes for the player
    void Notify(int level, const std::string& text);

    // ---- Finepoint: anonymous check-ins (every 60 s) and its messages to players
    struct Message { int id = 0; std::string title, body, level, link; bool dismissible = true; int64_t time = 0; };
    std::vector<Message> Messages() const;          // the active ones the player has not dismissed, newest first
    void DismissMessage(int id);
    void SetGameState(const char* state);           // "menu" / "site" (the game's code mod tells)
    void RecordEvent(const char* kind, const std::string& detail);   // mod_installed / mod_updated / mod_removed / game_started
    void SetShareUsage(bool on);

    // ---- images
    // Returns the decoded image when ready (and marks it used); starts a download when unknown.
    const ImageEntry* Image(const std::string& url, int maxW, int maxH);
    void LockImages() { imgMu_.lock(); }
    void UnlockImages() { imgMu_.unlock(); }
    void ForgetImages(const std::function<bool(const std::string& url)>& pred);

    // ---- misc
    fs::path DownloadsDir() const;
    void ClearDownloadCache();
    uint64_t DownloadCacheSize() const;
    void Post(std::function<void()> fn);             // run on a worker

private:
    Manager() = default;
    void worker(int lane);
    void post(int lane, std::function<void()> fn);
    void loadSettings();
    void saveSettings();
    void validateKey();
    void runJob(int id);
    void finishJob(int id, JobState s, const std::string& err);
    void setJob(int id, const std::function<void(Job&)>& fn);
    bool findJob(int id, Job& out) const;
    void refreshIndex();
    void computeSuggestions();
    void checkUpdatesNow();
    void bump() { gen_++; }
    void periodic();
    void checkIn();
    std::string gameState_ = "desktop";
    std::vector<Message> messages_;
    std::vector<int> seenToAck_;
    std::vector<std::pair<std::string, std::string>> eventQueue_;   // kind, detail (+ time below)
    std::vector<int64_t> eventTimes_;
    std::string lastModsSig_;
    int64_t lastModsSent_ = 0, lastCheckIn_ = 0;
    void installRequirements(int modId, const std::string& modName);
    void watchDownloads();            // picks up files the browser saved for jobs that wait for them
    std::map<std::wstring, int64_t> seenDownloads_;
    std::set<std::wstring> rejectedDownloads_;   // "path|size|time" of downloads that turned out unfinished or not a mod
    std::map<int, std::wstring> sourceOf_;      // job -> the Downloads file it took ("path|size|time")
    bool rewaitForBrowser(int id, const std::filesystem::path& copy, const std::string& why);
    bool chooseFile(int modId, int wantFileId, nexus::ModFile& out, std::string& err, std::string& modName);

    Host host_ = Host::Desktop;
    ModLibrary lib_;
    mutable std::mutex mu_;
    Settings settings_;
    nexus::Account account_;
    std::string apiKey_;
    std::string gameDirError_;
    BrowseState browse_;
    std::map<int, DetailState> details_;
    std::vector<Job> jobs_;
    int nextJobId_ = 1;
    std::deque<Toast> toasts_;
    int64_t nextToastId_ = 1;
    std::vector<nexus::ModSummary> index_;
    int64_t indexTime_ = 0;
    std::string loaderLatest_;
    std::atomic<int64_t> lastCheck_{0};
    std::atomic<bool> checking_{false};
    std::atomic<bool> gameRunning_{false};
    std::atomic<int64_t> gen_{1};

    std::mutex imgMu_;
    std::map<std::string, ImageEntry> images_;

    // workers: lane 0 = API, 1 = downloads/installs (one at a time), 2 = images
    static constexpr int kLanes = 3;
    std::mutex qmu_;
    std::condition_variable qcv_;
    std::deque<std::function<void()>> queues_[kLanes];
    std::vector<std::thread> threads_;
    std::thread ticker_;
    std::atomic<bool> stop_{false};
    PipeServer pipe_;
    bool started_ = false;
    bool primary_ = false;
    SelfUpdate self_;
    int64_t lastSelfCheck_ = 0, startedAt_ = 0;
    std::atomic<bool> quitRequested_{false};
    void checkForemanUpdate();
};

// Rich text from Nexus' BBCode/HTML descriptions, for the UI.
struct RichSpan { std::string text; bool bold = false, italic = false; std::string link; };
struct RichLine { enum Kind { Text, Heading, Bullet, Rule, Blank } kind = Text; std::vector<RichSpan> spans; int indent = 0; };
std::vector<RichLine> ParseBBCode(const std::string& bbcode);
std::string BBCodeToPlain(const std::string& bbcode);
// Dirt Town mods a description says are required ("requires ... nexusmods.com/dirttown/mods/139").
std::vector<int> RequiredModsFromDescription(const std::string& bbcode, int selfId);

}  // namespace dtmm
