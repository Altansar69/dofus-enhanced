#include "ui/frame-spikes.hpp"
#include "core/module.hpp"
#include "maps/map-transitions.hpp"
#include <intrin.h>
#include <psapi.h>

using namespace managed;
namespace {
using namespace frameSpikes;
constexpr uint64_t SummaryMs = 300000;
// At most this many lines a second: a stutter of many frames is one event.
constexpr uint64_t LineMs = 500;
bool installed = false, timing = false;
int64_t frequency = 0;
// The managed heap in use: an export of the runtime, found by its name.
int64_t (*heapUsed)() = nullptr;
struct Reading { int64_t counter = 0; uint64_t cycles = 0, clock = 0, faults = 0, read = 0; int64_t heap = 0; };
Reading last;
double usual = 0;
Tally tally;
uint64_t tallySince = 0, nextLine = 0, mapUntil = 0;
unsigned suppressed = 0;

Reading Read() {
    Reading reading;
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    reading.counter = counter.QuadPart;
    ULONG64 cycles = 0;
    if (QueryThreadCycleTime(GetCurrentThread(), &cycles)) reading.cycles = cycles;
    reading.clock = __rdtsc();
    PROCESS_MEMORY_COUNTERS memory{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory))) reading.faults = memory.PageFaultCount;
    IO_COUNTERS io{};
    if (GetProcessIoCounters(GetCurrentProcess(), &io)) reading.read = io.ReadTransferCount;
    if (heapUsed) reading.heap = heapUsed();
    return reading;
}
}
void InstallFrameSpikes() {
    LARGE_INTEGER rate{};
    if (!QueryPerformanceFrequency(&rate) || rate.QuadPart <= 0) throw std::runtime_error("No performance counter");
    frequency = rate.QuadPart;
    const auto game = reinterpret_cast<HMODULE>(gameBase);
    heapUsed = reinterpret_cast<int64_t (*)()>(GetProcAddress(game, "il2cpp_gc_get_used_size"));
    // How the game's collector runs, once: in slices of a few milliseconds, or in one block.
    const auto incremental = reinterpret_cast<bool (*)()>(GetProcAddress(game, "il2cpp_gc_is_incremental"));
    const auto slice = reinterpret_cast<int64_t (*)()>(GetProcAddress(game, "il2cpp_gc_get_max_time_slice_ns"));
    Log(std::string("FRAME_SPIKES_READY collector=") + (!incremental ? "?" : incremental() ? "incremental" : "blocking") +
        " sliceMs=" + (slice ? Number(static_cast<double>(slice()) / 1e6, 1) : std::string("?")) + " heap=" + (heapUsed ? "1" : "0"));
    installed = true;
}
int64_t FrameSpikesHeap() { return installed && timing && heapUsed ? heapUsed() : 0; }
void FrameSpikesGlow(int64_t heapBefore) {
    if (!heapBefore) return;
    if (const auto grown = FrameSpikesHeap() - heapBefore; grown > 0) tally.glow += grown;
}
void FrameSpikesFrame(unsigned long long now) {
    if (!installed || !module) return;
    // Only what is shown is measured: with the frame rate unticked, nothing is read.
    if (!module->settings.perfOverlay || module->stopped.load()) { timing = false; return; }
    const auto reading = Read();
    const bool loading = MapTransitionLoading();
    if (loading) mapUntil = now + MapSettleMs;
    if (!timing) { timing = true; last = reading; usual = 0; tally = {}; tallySince = now; suppressed = 0; return; }
    Frame frame;
    frame.ms = static_cast<double>(reading.counter - last.counter) * 1000.0 / static_cast<double>(frequency);
    if (reading.clock > last.clock && reading.cycles >= last.cycles)
        frame.running = std::min(1.0, static_cast<double>(reading.cycles - last.cycles) / static_cast<double>(reading.clock - last.clock));
    frame.heap = reading.heap - last.heap;
    frame.faults = reading.faults - last.faults;
    frame.read = reading.read - last.read;
    frame.map = loading || now < mapUntil;
    last = reading;
    ++tally.frames;
    if (frame.heap > 0) tally.allocated += frame.heap;
    const bool spike = frame.ms > 0 && Spike(frame.ms, usual);
    if (spike) {
        try { frame.combat = module->InCombat(); } catch (const std::exception&) {}
        tally.Add(frame);
        if (now >= nextLine) {
            Log(Line(frame, usual) + (suppressed ? " more=" + std::to_string(suppressed) : std::string()));
            nextLine = now + LineMs; suppressed = 0;
        } else ++suppressed;
    }
    if (frame.ms > 0) usual = Usual(usual, frame.ms);
    if (now - tallySince >= SummaryMs) {
        tally.usual = usual;
        Log(tally.Summary(static_cast<double>(now - tallySince) / 60000.0));
        tally = {}; tallySince = now;
    }
}
