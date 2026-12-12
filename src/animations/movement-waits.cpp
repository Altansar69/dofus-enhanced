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
    return MovementAnimationWait(entity, originalMonsterAnimation(entity, method), caller, 0x26EB737);
}
bool PendingAnimationHook(Obj entity, Method method) {
    const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
    return MovementAnimationWait(entity, originalPendingAnimation(entity, method), caller, 0x26EB74F);
}

bool AppearanceReady(Obj entity, bool nativeResult, uintptr_t caller) {
    if (nativeResult || PinnedRva(caller) != 0x20FF593) return nativeResult;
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
    auto monster = api.Class("Core.dll", "", "tt");
    auto animated = api.Class("Ankama.Dofus.Core.Characters.dll", "CoreAnimated", "Animated");
    api.Native(api.Find(monster, "qou", 1), 0x1CF7C20);
    api.Native(api.Find(animated, "dceq", 0), 0x735550);
    api.Native(api.Find(animated, "dcof", 0), 0x743F10);
    // dwr.utl waits for three animation events only. Returning false here
    // chooses native ujb before listeners are installed; no timer is skipped.
    api.NativeAt(0x26EB732);
    api.NativeAt(0x26EB74A);
    // gpj has already applied dasv/dasw. Its native ready branch selects idle
    // and completes without subscribing an animation-end listener. Keep all
    // appearance changes and completion bookkeeping in the original method.
    api.NativeAt(0x20FF58E);
    AddNativeHook(0x1CF7C20, reinterpret_cast<void*>(MonsterAnimationHook), reinterpret_cast<void**>(&originalMonsterAnimation));
    AddNativeHook(0x735550, reinterpret_cast<void*>(PendingAnimationHook), reinterpret_cast<void**>(&originalPendingAnimation));
    AddNativeHook(0x743F10, reinterpret_cast<void*>(AppearanceReadyHook), reinterpret_cast<void**>(&originalAppearanceReady));
}
