#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

// Where the game's long frames come from. While « Afficher les FPS et la
// mémoire » is ticked (settings.perfOverlay: only what is shown is measured),
// each frame of the main compositor is timed with what the main thread and the
// process did during it; a frame much longer than the recent ones is written
// to module.log with its likely cause, and a count per cause every five
// minutes. Measurement only: nothing of the game is changed.
namespace frameSpikes {
// One frame of the main thread.
struct Frame {
    double ms = 0;
    // The share of the frame the main thread was running; -1 when unknown. A
    // low share is a thread that waited: for the disk, for a lock, for the
    // graphics driver, or for a core another program held.
    double running = -1;
    int64_t heap = 0;        // managed heap in use at its end less at its start, in bytes
    uint64_t faults = 0;     // page faults of the process
    uint64_t read = 0;       // bytes the process read from disk
    bool map = false;        // during a map change, or within MapSettleMs after it
    bool combat = false;
};
inline constexpr double SpikeMs = 40, SpikeFactor = 2.5;
inline constexpr uint64_t MapSettleMs = 3000;
// A frame at least SpikeMs long and SpikeFactor times the recent ones.
inline bool Spike(double ms, double usual) { return ms >= SpikeMs && ms >= usual * SpikeFactor; }
// The usual length of the recent frames: a spike does not count as usual.
inline double Usual(double usual, double ms) {
    if (usual <= 0) return ms;
    return Spike(ms, usual) ? usual : usual + (ms - usual) * 0.05;
}
enum class Cause { Collector, MapChange, Loading, Waiting, Game, Count };
inline constexpr std::array<const char*, static_cast<size_t>(Cause::Count)> Names{"collector", "map", "loading", "waiting", "game"};
// The first that applies:
// - collector: the managed heap in use dropped by 4 MB or more (a collection ran);
// - map: a map change;
// - loading: the process read 1 MB or more from disk, or took 5000 page faults or more;
// - waiting: the main thread ran less than half of the frame;
// - game: the main thread computed all along (the game's own work, or the mod's).
inline Cause Classify(const Frame& frame) {
    if (frame.heap <= -(4ll << 20)) return Cause::Collector;
    if (frame.map) return Cause::MapChange;
    if (frame.read >= (1ull << 20) || frame.faults >= 5000) return Cause::Loading;
    if (frame.running >= 0 && frame.running < 0.5) return Cause::Waiting;
    return Cause::Game;
}
inline std::string Number(double value, int decimals) {
    char text[32];
    snprintf(text, sizeof(text), "%.*f", decimals, value);
    return text;
}
inline std::string Line(const Frame& frame, double usual) {
    return std::string("FRAME_SPIKE cause=") + Names[static_cast<size_t>(Classify(frame))] + " ms=" + Number(frame.ms, 1) +
        " usual=" + Number(usual, 1) + " running=" + (frame.running < 0 ? std::string("?") : Number(frame.running * 100, 0) + "%") +
        " heapMb=" + Number(static_cast<double>(frame.heap) / (1 << 20), 1) + " faults=" + std::to_string(frame.faults) +
        " readMb=" + Number(static_cast<double>(frame.read) / (1 << 20), 1) + " map=" + (frame.map ? "1" : "0") +
        " combat=" + (frame.combat ? "1" : "0");
}
// The spikes of a period, per cause, and the managed memory it took: what the
// heap grew by (a collection's drop left out), of which during the glow's own
// work. The more is taken, the more often the collector stops the game.
struct Tally {
    uint64_t frames = 0;
    int64_t allocated = 0, glow = 0;
    double usual = 0;
    std::array<unsigned, static_cast<size_t>(Cause::Count)> count{};
    std::array<double, static_cast<size_t>(Cause::Count)> ms{}, worst{};
    void Add(const Frame& frame) {
        const auto cause = static_cast<size_t>(Classify(frame));
        ++count[cause]; ms[cause] += frame.ms; worst[cause] = std::max(worst[cause], frame.ms);
    }
    unsigned Spikes() const { unsigned total = 0; for (auto n : count) total += n; return total; }
    std::string Summary(double minutes) const {
        std::string text = "FRAME_SPIKES minutes=" + Number(minutes, 1) + " frames=" + std::to_string(frames) + " usualMs=" + Number(usual, 1) +
            " allocMb=" + Number(static_cast<double>(allocated) / (1 << 20), 1) +
            " glowMb=" + Number(static_cast<double>(glow) / (1 << 20), 1) + " spikes=" + std::to_string(Spikes());
        for (size_t i = 0; i < count.size(); ++i)
            if (count[i]) text += std::string(" ") + Names[i] + "=" + std::to_string(count[i]) + "(" + Number(ms[i], 0) + "ms,max" + Number(worst[i], 0) + ")";
        return text;
    }
};
}
void InstallFrameSpikes();                       // worker thread, before the hooks
void FrameSpikesFrame(unsigned long long now);   // every frame of the main compositor, main thread
int64_t FrameSpikesHeap();                       // managed heap in use while frames are measured, else 0
void FrameSpikesGlow(int64_t heapBefore);        // after a glow tick, with FrameSpikesHeap() read before it
