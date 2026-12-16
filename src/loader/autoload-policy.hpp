#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

// Pure policy: no registry, process enumeration, Windows API, or game code.
// Where the watcher looks for the game. Listing every process of the PC costs
// what the other programs make it cost (each of their threads is listed): the
// game's window is asked for every second, the list only now and then, for a
// client whose window is not found. What a list found is looked at until the next.
class ClientSight {
public:
    static constexpr uint64_t ListMs = 10000;
    bool ListDue(uint64_t now) const { return !listedOnce || now - listedAt >= ListMs; }
    void Listed(uint64_t now, std::vector<uint32_t> pids) { listedOnce = true; listedAt = now; listed = std::move(pids); }
    // Each process once, those with a window first.
    std::vector<uint32_t> Clients(std::vector<uint32_t> windows) const {
        windows.insert(windows.end(), listed.begin(), listed.end());
        std::vector<uint32_t> result;
        for (const auto pid : windows)
            if (std::find(result.begin(), result.end(), pid) == result.end()) result.push_back(pid);
        return result;
    }
private:
    bool listedOnce = false;
    uint64_t listedAt = 0;
    std::vector<uint32_t> listed;
};
class AutoLoadPolicy {
public:
    enum class Decision { Ignore, Wait, Attempt, Expired, Disabled };
    static constexpr uint64_t GraceMs = 25000;
    // For a release that waits for the game by itself (core/early-start.hpp).
    static constexpr uint64_t ShortGraceMs = 5000;
    static constexpr uint64_t DeadlineMs = 180000;
    explicit AutoLoadPolicy(uint64_t watcherCreationTime) : cutoff(watcherCreationTime) {}
    Decision Observe(uint32_t pid, uint64_t creationTime, uint64_t nowMs, bool alive, bool ready, bool enabled,
        uint64_t graceMs = GraceMs) {
        if (!enabled) return Decision::Disabled;
        // The time cutoff also ignores pre-existing clients that could not be
        // inspected in the first snapshot. PID reuse is a distinct identity.
        if (!alive || !pid || !creationTime || creationTime <= cutoff) return Decision::Ignore;
        auto [position, inserted] = states.try_emplace({pid, creationTime}, State{nowMs, false});
        auto& state = position->second;
        if (state.finished) return Decision::Ignore;
        const auto elapsed = nowMs - state.firstSeen;
        if (elapsed >= DeadlineMs) { state.finished = true; return Decision::Expired; }
        if (elapsed < graceMs || !ready) return Decision::Wait;
        state.finished = true; // Reserve the only attempt before any load operation.
        return Decision::Attempt;
    }
private:
    struct State { uint64_t firstSeen; bool finished; };
    uint64_t cutoff;
    std::map<std::pair<uint32_t, uint64_t>, State> states;
};
