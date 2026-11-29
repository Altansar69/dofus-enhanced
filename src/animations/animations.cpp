#include "appearance/features.hpp"
#include "core/module.hpp"
#include "animations/instant-combat.hpp"
#include <intrin.h>

using namespace managed;

// This build shares OptionJson<T>.get_property between generic instances.
// Native callers pass (this, result buffer, inflated MethodInfo); a bool is not
// returned in AL. Preserve that ABI for every type using the shared function.
using OptionGetterFn = void(*)(Obj, void*, Method);
static OptionGetterFn originalOptionGetter;
using AnimationStepFn = void(*)(Obj, Method);
static AnimationStepFn originalAnimationStart, completeAnimationStep;
static Klass animatedEntityClass, fightStateClass, renderedEntitiesClass, entityRegistryClass, fighterRegistryClass;
// The fighter registry's lookup (evv.bamm) and EntityInfo's flags test (bajs):
// this file's own verified copies, so that the fight entity check does not
// depend on the appearance conversion (Features::Install) having installed.
static Method renderedEntityGet, fighterTryGet, flagsTest;
static bool fightEntityCheck = false;

// A native completion can synchronously advance another step. Block only a
// second entry for the same step, not nested steps belonging to the sequence.
struct CompletingStep {
    Obj step;
    CompletingStep* previous;
    static thread_local CompletingStep* current;
    explicit CompletingStep(Obj value) : step(value), previous(current) { current = this; }
    ~CompletingStep() { current = previous; }
    static bool Contains(Obj value) {
        for (auto frame = current; frame; frame = frame->previous)
            if (frame->step == value) return true;
        return false;
    }
};
thread_local CompletingStep* CompletingStep::current = nullptr;

// Each « Animations » toggle acts in combat only, while the module runs.
static bool CombatVisualsActive() {
    return module && module->ready.load() && !module->stopped.load() && !module->stopRequested.load();
}
bool InstantMovementEnabled() {
    return CombatVisualsActive() && module->settings.instantMovements && module->InCombat();
}
bool InstantWaitsEnabled() {
    return CombatVisualsActive() && module->settings.noVisualWaits && module->InCombat();
}

bool FightEntityCheckAvailable() { return fightEntityCheck; }
bool IsCurrentFightEntity(Obj entity) {
    if (!fightEntityCheck || !entity || !api.class_is_assignable_from(animatedEntityClass, api.object_get_class(entity))) return false;
    auto state = Read<Obj>(module->fight.get(), FieldAt("fxc", "dvzu", 0x18));
    if (!state || api.object_get_class(state) != fightStateClass) return false;
    auto fighters = Read<Obj>(state, FieldAt("fyb", "<dwiw>k__BackingField", 0x58));
    auto rendered = Read<Obj>(state, FieldAt("fyb", "<dwiy>k__BackingField", 0x68));
    if (!fighters || api.object_get_class(fighters) != fighterRegistryClass ||
        !rendered || api.object_get_class(rendered) != renderedEntitiesClass) return false;
    auto registry = Read<Obj>(rendered, FieldAt("fxw", "<dwfl>k__BackingField", 0x150));
    if (!registry || api.object_get_class(registry) != entityRegistryClass) return false;

    auto id = Read<int64_t>(entity, FieldAt("CoreAnimated.Animated", "fhtc", 0x1C8));
    Obj info = nullptr;
    if (!api.Value<bool>(api.Invoke(fighterTryGet, fighters, {&id, &info})) || !info) return false;
    Ref heldInfo(info);
    int fighterFlag = 1;
    if (!api.Value<bool>(api.Invoke(flagsTest, info, {&fighterFlag}))) return false;
    // A matching ID alone could refer to a replaced entity or a child visual.
    return api.Invoke(renderedEntityGet, registry, {&id}) == entity;
}

static void AnimationStartHook(Obj step, Method method) {
    if (CompletingStep::Contains(step)) return;
    bool skip = false, remember = false;
    try {
        // « Sans animations d'attaque et de sort » / « Sans animations de mort »:
        // the step's recorded provenance decides (see SkipFighterAnimation).
        if (step && CombatVisualsActive() && AnyFighterAnimationSkipped(module->settings) &&
            module->InCombat() && IsCurrentFightEntity(Read<Obj>(step, FieldAt("gpy", "<eagz>k__BackingField", 0x78)))) {
            skip = SkipFighterAnimation(module->settings, ClassifyAnimationStep(step));
            remember = skip && module->settings.noVisualWaits;
        }
    } catch (const std::exception& error) {
        // No native start or completion has happened yet: the original is safe.
        skip = false;
        Log(std::string("ANIMATION_MEMBERSHIP_ERROR ") + error.what());
        module->stopRequested.store(true);
    }
    if (!skip) {
        originalAnimationStart(step, method);
        return;
    }
    if (Read<bool>(step, FieldAt("gpa", "<eacr>k__BackingField", 0x1D))) return;

    // Only « Sans attentes visuelles » may release an independent waiter for
    // this exact skipped animation. Record it before synchronous callbacks run.
    if (remember) {
        try { RememberSkippedAnimation(step); }
        catch (const std::exception& error) {
            Log(std::string("ANIMATION_TRACKING_ERROR ") + error.what());
            module->stopRequested.store(true);
            originalAnimationStart(step, method);
            return;
        }
    }

    CompletingStep completing(step);
    try {
        // The constructor also subscribes a disposal callback. The normal
        // nonblocking exit sets this marker before completion (2075C45); keep
        // that callback from completing the already skipped step again later.
        *reinterpret_cast<bool*>(static_cast<char*>(step) + FieldAt("gpy", "eagy", 0x71)) = true;
        // gpy.bmat already uses this exact completion before playing an
        // invisible fighter's animation (20758C8 -> 2075C49). It runs the
        // native cleanup slot, cancels the watchdog, and advances the sequence.
        // Do not start, seek, freeze, or replace its duration with a blank wait.
        completeAnimationStep(step, nullptr);
    } catch (...) {
        module->stopRequested.store(true);
        // Completion may have dispatched callbacks. Never retry via the
        // original animation; let the native sequencer handle the exception.
        throw;
    }
}

// « Sans effets des sorts » answers the FightSequence.biwv read, « Lancers de
// sorts raccourcis » the dyq.uus and dzj.uxg reads (OverrideSpellEffectsRead).
static void OptionGetterAt(Obj option, void* result, Method method, uintptr_t caller) {
    originalOptionGetter(option, result, method);
    if (!result || !CombatVisualsActive() || !OverrideSpellEffectsRead(module->settings, PinnedRva(caller)))
        return;

    try {
        if (option != module->spellEffectsOption.get() || !module->InCombat()) return;
        // Only alter this native read. Keep the account option, notifications,
        // UI and saved preferences intact; the game runs its own shortened path.
        *static_cast<unsigned char*>(result) = 0;
    } catch (const std::exception& error) {
        Log(std::string("ANIMATION_OPTION_ERROR ") + error.what());
        module->stopRequested.store(true);
    }
}
static void OptionGetterHook(Obj option, void* result, Method method) {
    OptionGetterAt(option, result, method, reinterpret_cast<uintptr_t>(_ReturnAddress()));
}

void InstallFightEntityCheck() {
    animatedEntityClass = api.Class("Core.dll", "Core.Rendering.Entity.CoreAnimatedEntity", "AnimatedEntity");
    fightStateClass = api.Class("Core.dll", "", "fyb");
    renderedEntitiesClass = api.Class("Core.dll", "", "fxw");
    entityRegistryClass = api.Class("Core.dll", "", "ebm");
    fighterRegistryClass = api.Class("Core.dll", "", "evv");
    renderedEntityGet = api.Find(entityRegistryClass, "vkq", 1);
    api.Native(renderedEntityGet, 0x2723DF0);
    fighterTryGet = api.Find(fighterRegistryClass, "bamm", 2);
    api.Native(fighterTryGet, 0x1950980);
    flagsTest = api.Find(api.Class("Core.dll", "Core.Services.Entities.EntityInformationServices", "EntityInfo"), "bajs", 1);
    api.Native(flagsTest, 0x193E4A0);
    fightEntityCheck = true;
}

void InstallSpellEffectsRead() {
    // Install the verified shared body directly: open generic metadata need not
    // have an inflated method pointer before the account options are discovered.
    AddNativeHook(0x38C85D0, reinterpret_cast<void*>(OptionGetterHook),
                  reinterpret_cast<void**>(&originalOptionGetter));
}

void InstallAnimationSkip() {
    if (!fightEntityCheck) throw std::runtime_error("Fight entity check unavailable");
    // Without the recorded provenance every step is Unknown: a death could not
    // be told from an attack.
    if (!CombatCleanupAvailable()) throw std::runtime_error("Animation provenance unavailable");
    completeAnimationStep = reinterpret_cast<AnimationStepFn>(api.NativeAt(0x2044380));
    AddNativeHook(0x206A040, reinterpret_cast<void*>(AnimationStartHook),
                  reinterpret_cast<void**>(&originalAnimationStart));
}

void Features::Restore(bool) {
    sizes.pending.clear();
    ClearInstantWaits();
    // No animation state or persistent native option has been modified.
}
