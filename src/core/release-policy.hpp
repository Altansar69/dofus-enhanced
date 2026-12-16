#pragma once
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Pure local-release policy. No registry, process access or filesystem actions.
namespace LocalRelease {
inline constexpr std::string_view ClientVersion = "3.8.4.9";
// Historical installation family: retain shared preferences and owned startup identity.
inline constexpr std::string_view FolderPrefix = "DofusMiniatures-3.7.11.11-r";
inline constexpr std::array<std::string_view, 3> BinaryNames{
    "DofusMiniatures.dll", "ModuleLoader.exe", "ModuleAutoLoader.exe"};
inline constexpr size_t ManifestLimit = 4096;
// From this revision a module reads a client other than the one its manifest
// names by declaration, and installs only what it finds there. An earlier one
// has pinned addresses alone: it is never loaded into another client.
inline constexpr int AdaptiveRevision = 133;
struct Manifest {
    int revision = 0;
    std::string gameHash, metadataHash;
    std::array<std::string, 3> binaryHashes;
    std::string clientVersion;
};
inline bool Version(std::string_view value) {
    if (value.empty() || value.size() > 31) return false;
    unsigned parts = 1, digits = 0;
    for (char c : value) {
        if (c == '.') { if (!digits || ++parts > 4) return false; digits = 0; }
        else if (c >= '0' && c <= '9') { if (++digits > 6) return false; }
        else return false;
    }
    return parts == 4 && digits != 0;
}
inline bool Hash(std::string_view value) {
    return value.size() == 64 && std::all_of(value.begin(), value.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
inline std::optional<int> Revision(std::string_view value) {
    if (value.empty() || value.front() == '0') return {};
    int revision = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), revision);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || revision < 1 || revision > 1000000)
        return {};
    return revision;
}
inline std::optional<int> FolderRevision(std::string_view name) {
    if (!name.starts_with(FolderPrefix)) return {};
    return Revision(name.substr(FolderPrefix.size()));
}
inline std::optional<int> FolderRevision(std::wstring_view name) {
    std::string ascii;
    for (const auto character : name) {
        if (static_cast<uint32_t>(character) > 127) return {};
        ascii.push_back(static_cast<char>(character));
    }
    return FolderRevision(std::string_view(ascii));
}
inline std::optional<Manifest> Parse(std::string_view text) {
    if (text.empty() || text.size() > ManifestLimit || text.find('\0') != std::string_view::npos) return {};
    std::map<std::string, std::string> fields;
    while (!text.empty()) {
        const auto newline = text.find('\n');
        auto line = text.substr(0, newline);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!line.empty()) {
            const auto split = line.find('=');
            if (split == std::string_view::npos || !split || split + 1 == line.size()) return {};
            if (!fields.emplace(std::string(line.substr(0, split)), std::string(line.substr(split + 1))).second) return {};
        }
        if (newline == std::string_view::npos) break;
        text.remove_prefix(newline + 1);
    }
    // A stable bootstrap must be able to discover a later client's package.
    // Compatibility still requires both exact installed binary fingerprints.
    if (fields.size() != 8 || fields["format"] != "1" || !Version(fields["clientVersion"])) return {};
    const auto revision = Revision(fields["revision"]);
    if (!revision || !Hash(fields["gameHash"]) || !Hash(fields["metadataHash"])) return {};
    Manifest result{*revision, fields["gameHash"], fields["metadataHash"], {}, fields["clientVersion"]};
    for (size_t i = 0; i != BinaryNames.size(); ++i) {
        result.binaryHashes[i] = fields[std::string(BinaryNames[i])];
        if (!Hash(result.binaryHashes[i])) return {};
    }
    return result;
}
struct Candidate {
    std::string name;
    Manifest manifest;
    std::array<std::string, 3> actualHashes;
    bool regularFiles = true; // runtime rejects reparse points and non-files
};
inline bool Compatible(const Candidate& candidate, std::string_view gameHash, std::string_view metadataHash) {
    const auto revision = FolderRevision(candidate.name);
    return candidate.regularFiles && revision && *revision == candidate.manifest.revision &&
        candidate.manifest.gameHash == gameHash && candidate.manifest.metadataHash == metadataHash &&
        candidate.manifest.binaryHashes == candidate.actualHashes &&
        std::all_of(candidate.actualHashes.begin(), candidate.actualHashes.end(), [](const auto& hash) { return Hash(hash); });
}
// The startup entry of an installation names the watcher of one release, which
// chooses what is loaded. One registered by a release with pinned addresses
// alone only ever chooses a release made for the exact game: a release that
// adapts takes over the entry, once. So does, once more, the first release
// whose watcher prepares the load while the game starts (r139) and looks for its
// window rather than list every process each second.
constexpr int QuickWatcherRevision = 140;
inline bool AdoptsWatcher(int registeredRevision, int ownRevision) {
    if (registeredRevision < 1) return false;
    return (registeredRevision < AdaptiveRevision && ownRevision >= AdaptiveRevision) ||
        (registeredRevision < QuickWatcherRevision && ownRevision >= QuickWatcherRevision);
}
// A complete release for a client its manifest does not name: its own files
// verified, and recent enough to read that client by declaration.
inline bool Adaptable(const Candidate& candidate) {
    return candidate.manifest.revision >= AdaptiveRevision &&
        Compatible(candidate, candidate.manifest.gameHash, candidate.manifest.metadataHash);
}
// The newest release made for this very client; without any, the newest that
// adapts to it.
inline std::optional<size_t> LatestFor(const std::vector<Candidate>& candidates,
    std::string_view gameHash, std::string_view metadataHash) {
    std::optional<size_t> exact, adaptable;
    for (size_t i = 0; i != candidates.size(); ++i) {
        const auto newer = [&](const std::optional<size_t>& best) {
            return !best || candidates[i].manifest.revision > candidates[*best].manifest.revision;
        };
        if (Compatible(candidates[i], gameHash, metadataHash)) { if (newer(exact)) exact = i; }
        else if (Adaptable(candidates[i]) && newer(adaptable)) adaptable = i;
    }
    return exact ? exact : adaptable;
}
inline std::optional<size_t> Latest(const std::vector<Candidate>& candidates,
    std::string_view gameHash, std::string_view metadataHash) {
    std::optional<size_t> selected;
    for (size_t i = 0; i != candidates.size(); ++i)
        if (Compatible(candidates[i], gameHash, metadataHash) &&
            (!selected || candidates[i].manifest.revision > candidates[*selected].manifest.revision)) selected = i;
    return selected;
}
struct Preferences {
    int revision = 0;
    int64_t modified = 0;
    bool verified = false;
};
inline std::optional<size_t> MigrationSource(bool sharedExists, const std::vector<Preferences>& candidates) {
    if (sharedExists) return {};
    std::optional<size_t> selected;
    for (size_t i = 0; i != candidates.size(); ++i) {
        const auto& value = candidates[i];
        if (!value.verified || value.revision < 1) continue;
        if (!selected || value.modified > candidates[*selected].modified ||
            (value.modified == candidates[*selected].modified && value.revision > candidates[*selected].revision)) selected = i;
    }
    return selected;
}
}
