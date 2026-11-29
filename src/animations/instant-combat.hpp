#pragma once
#include "core/runtime.hpp"
#include "appearance/mode-policy.hpp"
#include <functional>

// Shared eligibility checks. These inspect only the active fight's own managed
// registries; an ID match without object identity is insufficient.
// « Déplacements instantanés » (walk, push, throw, jump) and « Sans attentes
// visuelles » (skipped-animation waiters, visual stagger, script pauses, the
// waits before a movement or an appearance change): each its own toggle, in
// combat only, while the module runs.
bool InstantMovementEnabled();
bool InstantWaitsEnabled();
bool IsCurrentFightEntity(managed::Obj entity);

// Each part below installs alone. IsCurrentFightEntity is false until the fight
// entity check is installed: the parts that only act on a current fight entity
// (the animation skip, the push, throw and jump movements, the movement waits)
// refuse to install without it. The animation skip also needs the combat
// cleanup's provenance records, and every instant movement the dispatch.
void InstallFightEntityCheck();
bool FightEntityCheckAvailable();
// « Sans effets des sorts », « Lancers de sorts raccourcis ».
void InstallSpellEffectsRead();
// « Sans animations d'attaque et de sort », « Sans animations de mort ».
void InstallAnimationSkip();
void InstallInstantMovement();
void InstallInstantPushMovement();
void InstallInstantThrowMovement();
void InstallInstantJumpMovement();
void InstallInstantMovementWaits();
void InstallMovementDispatch();
// Queue only within the known native rfw wrapper. Unknown callers keep their
// ordinary movement; no timer or frame delay is introduced.
bool DeferInstantMovement(std::function<void()> finish);
bool CanDeferInstantMovement();
void InstallInstantWaits();
void RememberSkippedAnimation(managed::Obj step);
void PumpInstantWaits(bool inCombat);
void ClearInstantWaits();
void InstallScriptWaits();
void PumpScriptWaits(bool inCombat);
void ClearScriptWaits();
void InstallCombatCleanup();
bool CombatCleanupAvailable();
// The recorded provenance of a gpy step: Death for the dwp.uia call site,
// Ordinary for any other recorded constructor, Unknown when none was recorded.
AnimationStepKind ClassifyAnimationStep(managed::Obj step);
void PumpCombatCleanup(bool inCombat);
void ClearCombatCleanup();
