#pragma once
#include <algorithm>
#include <charconv>
#include <string>
#include <string_view>
#include <vector>

// A client other than the pinned one is read by declaration (core/compat.hpp).
// Its checks cannot prove what no declaration states, so the module also keeps
// a record of its starts there: each one stays in it until the game has run a
// minute with the hooks. A start whose game is gone without that minute did
// not finish. Three unfinished starts in a row on the same client and the
// module no longer installs anything on it. Games still running are not
// counted (several accounts started together). Pure policy: no file, process
// or game access; the caller tells which recorded games still run.
namespace AdaptiveGuard {
inline constexpr int Limit = 3;
inline constexpr unsigned long long SurvivalMs = 60000;
inline constexpr size_t Kept = 32;
// One game process: its identifier and its creation time (an identifier is reused).
struct Start {
    unsigned long pid = 0;
    unsigned long long created = 0;
    bool operator==(const Start&) const = default;
};
struct Record {
    std::string client; // the fingerprint of the game's binary
    std::vector<Start> starts; // not yet confirmed by a minute of the game
};
// "client=<64 hexadecimal digits>" then one "start=<pid>:<creation time>" per
// line; anything else is no record.
inline Record Parse(std::string_view text) {
    Record record;
    bool first = true;
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        if (first) {
            first = false;
            if (!line.starts_with("client=")) return {};
            line.remove_prefix(7);
            if (line.size() != 64 || line.find_first_not_of("0123456789abcdef") != std::string_view::npos) return {};
            record.client = std::string(line);
            continue;
        }
        if (!line.starts_with("start=") || record.starts.size() >= Kept) return {};
        line.remove_prefix(6);
        const auto split = line.find(':');
        if (split == std::string_view::npos) return {};
        Start start;
        const auto pid = std::from_chars(line.data(), line.data() + split, start.pid);
        const auto created = std::from_chars(line.data() + split + 1, line.data() + line.size(), start.created);
        if (pid.ec != std::errc{} || pid.ptr != line.data() + split || created.ec != std::errc{} ||
            created.ptr != line.data() + line.size() || !start.pid || !start.created) return {};
        record.starts.push_back(start);
    }
    return record;
}
inline std::string Format(const Record& record) {
    std::string text = "client=" + record.client + "\n";
    for (const auto& start : record.starts) text += "start=" + std::to_string(start.pid) + ":" + std::to_string(start.created) + "\n";
    return text;
}
// The recorded starts on this client whose game is gone.
template <typename Running> int Unfinished(const Record& record, std::string_view client, Running running) {
    if (record.client != client) return 0;
    return static_cast<int>(std::count_if(record.starts.begin(), record.starts.end(), [&](const Start& start) { return !running(start); }));
}
template <typename Running> bool Refused(const Record& record, std::string_view client, Running running) {
    return Unfinished(record, client, running) >= Limit;
}
// Another client starts its own record.
inline Record Started(Record record, std::string_view client, const Start& self) {
    if (record.client != client) record = {std::string(client), {}};
    std::erase(record.starts, self);
    if (record.starts.size() >= Kept) record.starts.erase(record.starts.begin());
    record.starts.push_back(self);
    return record;
}
// This start is confirmed: it leaves the record, and with it the unfinished
// ones before it (they are no longer in a row). Games still running stay.
template <typename Running> Record Survived(Record record, const Start& self, Running running) {
    std::erase_if(record.starts, [&](const Start& start) { return start == self || !running(start); });
    return record;
}
}
