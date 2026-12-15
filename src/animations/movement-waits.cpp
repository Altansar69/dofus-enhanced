#include "animations/instant-combat.hpp"
#include "core/module.hpp"
#include <intrin.h>

using namespace managed;
namespace {
using PredicateFn = bool(*)(Obj, Method);
PredicateFn originalMonsterAnimation, originalPendingAnimation, originalAppearanceReady;

bool MovementAnimationWait(Obj entity, bool nativeResult, uintptr_t caller, uintptr_t expected) {
    if (!nativeResult || PinnedRva(caller) != expected) return nativeResult;
    try {
        if (InstantWaitsEnabled() && entity && IsCurrentFightEntity(entity)) return false;
    } catch (const std::exception& error) {
        Log(std::string("MOVEMENT_WAIT_ERROR ") + error.what());
        if (module) module->stopRequested.store(true);
    }
    return nativeResult;
}

bool MonsterAnimationHook(Obj entity, Method method) {
    const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
    return MovementAnimationWait(entity, originalMonsterAnimation(entity, method), caller, 0x27306D7);
}
bool PendingAnimationHook(Obj entity, Method method) {
    const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
    return MovementAnimationWait(entity, originalPendingAnimation(entity, method), caller, 0x27306EF);
}

bool AppearanceReady(Obj entity, bool nativeResult, uintptr_t caller) {
    if (nativeResult || PinnedRva(caller) != 0x20FF873) return nativeResult;
    try {
        if (InstantWaitsEnabled() && entity && IsCurrentFightEntity(entity)) return true;
    } catch (const std::exception& error) {
        Log(std::string("APPEARANCE_WAIT_ERROR ") + error.what());
        if (module) module->stopRequested.store(true);
    }
    return nativeResult;
}

bool AppearanceReadyHook(Obj entity, Method method) {
    const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
    return AppearanceReady(entity, originalAppearanceReady(entity, method), caller);
}
}

void InstallInstantMovementWaits() {
    if (!FightEntityCheckAvailable()) throw std::runtime_error("Fight entity check unavailable");
    auto monster = api.Class("Core.dll", "", "tn");
    auto animated = api.Class("Ankama.Dofus.Core.Characters.dll", "CoreAnimated", "Animated");
    api.Native(api.Find(monster, "las", 1), 0x1E120F0);
    api.Native(api.Find(animated, "bike", 0), 0x753F10);
    api.Native(api.Find(animated, "bist", 0), 0x75F7E0);
    // dvb.pbg waits for three animation events only. Returning false here
    // chooses native ujb before listeners are installed; no timer is skipped.
    api.NativeAt(0x27306D2);
    api.NativeAt(0x27306EA);
    // gpj has already applied dasv/dasw. Its native ready branch selects idle
    // and completes without subscribing an animation-end listener. Keep all
    // appearance changes and completion bookkeeping in the original method.
    api.NativeAt(0x20FF86E);
    AddNativeHook(0x1E120F0, reinterpret_cast<void*>(MonsterAnimationHook), reinterpret_cast<void**>(&originalMonsterAnimation));
    AddNativeHook(0x753F10, reinterpret_cast<void*>(PendingAnimationHook), reinterpret_cast<void**>(&originalPendingAnimation));
    AddNativeHook(0x75F7E0, reinterpret_cast<void*>(AppearanceReadyHook), reinterpret_cast<void**>(&originalAppearanceReady));
}
