// The Nexus Mods API for Dirt Town (game domain "dirttown", id 11121).
//   * Browsing needs no account: the public GraphQL API v2 (https://api.nexusmods.com/v2/graphql).
//   * Downloads need the player's API key (REST v1, header "apikey"). Premium members get a link straight away;
//     other members get one from an nxm:// link made by the website's "Mod Manager Download" button
//     (it carries key + expires), which the manager handles.
// Every call blocks: run them on a worker thread. All text is UTF-8 with Nexus' mojibake already fixed.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dtmm::nexus {

struct ModSummary {
    int modId = 0;
    std::string name, summary, version, author, uploader, category;
    int64_t downloads = 0, endorsements = 0;
    int64_t createdAt = 0, updatedAt = 0;      // unix seconds
    std::string thumbnailUrl, pictureUrl;
    bool adult = false;
    std::string status;                        // "published", "hidden", ...
};

struct ModDetails : ModSummary {
    std::string descriptionBBCode;             // raw BBCode/HTML from Nexus (render with bbcode.h)
    struct Requirement { int modId = 0; std::string name, notes, url; bool external = false; };
    std::vector<Requirement> requirements;     // from Nexus' requirements list
    std::vector<int> mentionedModIds;          // other dirttown mods linked in the description (possible requirements)
};

struct ModFile {
    int fileId = 0;
    std::string name, version, category;       // category: MAIN, UPDATE, OPTIONAL, OLD_VERSION, MISCELLANEOUS, ARCHIVED, DELETED
    int categoryId = 0;                        // 1 main, 2 update, 3 optional, 4 old, 5 misc, 6 deleted, 7 archived
    bool primary = false;
    int64_t date = 0;
    uint64_t sizeBytes = 0;
    std::string description;                   // BBCode/HTML
    std::string fileName;                      // archive file name when known ("" otherwise)
    bool isCurrent() const { return categoryId == 1 || categoryId == 2 || categoryId == 3 || categoryId == 5; }
};

enum class Sort { Endorsements, Downloads, Updated, Newest, Name, Relevance };

struct SearchQuery {
    std::string text;                          // "" = all mods
    Sort sort = Sort::Endorsements;
    int offset = 0, count = 20;
    bool includeAdult = false;
    std::string category;                      // "" = any
};

struct SearchResult {
    std::vector<ModSummary> mods;
    int total = 0;
    std::string error;
};

struct Account {
    bool valid = false;
    std::string name, error;
    int userId = 0;
    bool premium = false, supporter = false;
    std::string profileUrl;
};

struct NxmLink {
    bool valid = false;
    std::string domain;                        // "dirttown"
    int modId = 0, fileId = 0;
    std::string key;
    int64_t expires = 0;
    int userId = 0;
};

struct FileUpdate { int oldFileId = 0, newFileId = 0; std::string oldName, newName; int64_t time = 0; };

// ---- v2 (no account needed)
SearchResult Search(const SearchQuery& q);
// Every Dirt Town mod (paged internally, up to ~1000) with version and updatedAt: used for update checks.
bool AllMods(std::vector<ModSummary>& out, std::string* error);
bool GetMod(int modId, ModDetails& out, std::string* error);
bool GetFiles(int modId, std::vector<ModFile>& out, std::string* error);
std::vector<std::string> Categories(std::string* error);   // category names used by Dirt Town mods

// ---- v1 (API key)
Account Validate(const std::string& apiKey);
// The download URLs for a file (best first). Premium: key/expires empty. Others: from an nxm link.
// On a 403 for a non-premium account, *needsWebsite = true: send the player to FileDownloadPage().
bool DownloadLinks(const std::string& apiKey, int modId, int fileId, const std::string& nxmKey, int64_t nxmExpires,
                   std::vector<std::string>& urls, bool* needsWebsite, std::string* error);
// The file update chain (old file -> new file), and the files' archive names. Needs a key.
bool FileUpdates(const std::string& apiKey, int modId, std::vector<FileUpdate>& out, std::vector<ModFile>* files, std::string* error);
bool Endorse(const std::string& apiKey, int modId, const std::string& version, bool endorse, std::string* error);
// Nexus' remaining request budget from the last v1 answer (-1 unknown).
int DailyRequestsLeft();

// ---- links
NxmLink ParseNxm(const std::string& url);
std::string ModPage(int modId);                                  // https://www.nexusmods.com/dirttown/mods/<id>
std::string FileDownloadPage(int modId, int fileId);             // the page whose "Slow download" makes an nxm link
std::string ApiKeyPage();                                        // where players find their personal API key

// ---- Nexus single sign-on (only for an application registered with Nexus Mods; appSlug "" = not available).
// Opens the browser and waits (up to timeoutSec) for the player to approve; returns the API key or "".
std::string SignIn(const std::string& appSlug, int timeoutSec, std::string* error);

// The headers every request carries (Application-Name / -Version, as Nexus asks of tools).
void SetApplication(const std::string& name, const std::string& version);

}  // namespace dtmm::nexus
