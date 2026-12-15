#pragma once
#include <cstdint>

// The module may be loaded while the game still starts (the watcher's short
// grace, loader/autoload-policy.hpp). Its features then install once the
// character stands on a loaded map, the state every earlier release met, or at
// the age of the game at which those releases installed, whatever the screen.
// Pure policy: no Windows API, no game code.
namespace EarlyStart {
// From this revision the module waits by itself; an earlier one must not be
// loaded before AutoLoadPolicy::GraceMs.
constexpr int SinceRevision = 139;
constexpr uint64_t SettledMs = 25000;  // age of the game's process
constexpr uint64_t CheckMs = 250;      // between two looks at the game
constexpr int SettledLooks = 8;        // in a row on a loaded map: its interface is there too
constexpr bool MustWait(uint64_t gameAgeMs, bool worldReached) { return !worldReached && gameAgeMs < SettledMs; }
// Failed pumps in a row that stop the module. An early start meets screens still
// being built: it may fail for ten seconds (a pump every 200 ms) before its
// first complete update, and is then held to the usual three.
constexpr int PumpErrorLimit(bool early, bool confirmed) { return early && !confirmed ? 50 : 3; }
}
