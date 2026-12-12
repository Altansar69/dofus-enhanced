#include "souls/soul-capture.hpp"

namespace soul {
namespace {
using namespace managed;
struct Methods {
    Method inCombat{}, information{}, phase{}, flags{}, localId{}, findEntity{};
    Method flagsTest{}, boolGet{}, teamTryGet{}, currentState{}, hasState{};
} methods;
bool installed = false;
bool readFailureLogged = false;

bool Is(Obj object, const char* name) {
    return object && std::string(api.class_get_name(api.object_get_class(object))) == name;
}
Method Verified(const char* space, const char* type, const char* name, int argc, uintptr_t rva) {
    auto method = api.Find(api.Class("Core.dll", space, type), name, argc);
    api.Native(method, rva);
    return method;
}
bool Flag(Obj entity, int flag) {
    return api.Value<bool>(api.Invoke(methods.flagsTest, entity, {&flag}));
}
CaptureState ReadCurrent(Obj fight, Obj cached, int64_t* participant = nullptr) {
    if (!installed || !cached || !Is(fight, "fzl")) return CaptureState::Unknown;
    if (!api.Value<bool>(api.Invoke(methods.inCombat, fight))) return CaptureState::Unknown;
    Ref information(api.Invoke(methods.information, fight));
    if (!Is(information.get(), "fzs") ||
        api.Value<int>(api.Invoke(methods.phase, information.get())) != 2 ||
        (api.Value<uint32_t>(api.Invoke(methods.flags, information.get())) & 8) != 0)
        return CaptureState::Unknown;

    Ref context(Read<Obj>(fight, FieldAt("fzl", "dxwp", 0x18)));
    if (!Is(context.get(), "gal")) return CaptureState::Unknown;
    Ref character(Read<Obj>(context.get(), FieldAt("gal", "<dygn>k__BackingField", 0xF0))), entities(Read<Obj>(context.get(), FieldAt("gal", "<dyfu>k__BackingField", 0x58)));
    Ref stateService(Read<Obj>(context.get(), FieldAt("gal", "<dyfv>k__BackingField", 0x60)));
    if (!Is(character.get(), "eue") || !Is(entities.get(), "exu") ||
        !Is(stateService.get(), "edo") || !Read<Obj>(character.get(), FieldAt("eue", "drvh", 0x130)) ||
        Read<Obj>(stateService.get(), FieldAt("edo", "dnhv", 0x20)) != context.get())
        return CaptureState::Unknown;

    int64_t localId = api.Value<int64_t>(api.Invoke(methods.localId, character.get()));
    if (localId == 0) return CaptureState::Unknown;
    Obj found = nullptr;
    if (!api.Value<bool>(api.Invoke(methods.findEntity, entities.get(), {&localId, &found})) || !found)
        return CaptureState::Unknown;
    Ref local(found);
    int summonKey = 1, teamKey = 6;
    int8_t team = -1;
    if (!Is(local.get(), "EntityInfo") || !Flag(local.get(), 1) || !Flag(local.get(), 0x80) ||
        api.Value<bool>(api.Invoke(methods.boolGet, local.get(), {&summonKey})) ||
        !api.Value<bool>(api.Invoke(methods.teamTryGet, local.get(), {&teamKey, &team})) ||
        team < 0 || team > 3)
        return CaptureState::Unknown;

    Ref current(api.Invoke(methods.currentState, stateService.get()));
    if (!Is(current.get(), "FightState")) return CaptureState::Unknown;
    if (participant) *participant = localId;
    // State 2 belongs to the caster / eligible allied player, not the monsters.
    // vuk queries the current buffs and the native active-state evaluator, which
    // accounts for state removal, disabling, delays and remaining duration.
    // Never retain its result or use the separate dispelled-buffs dictionary.
    int stateId = 2;
    return api.Value<bool>(api.Invoke(methods.hasState, current.get(), {&localId, &stateId}))
        ? CaptureState::Active : CaptureState::Missing;
}
}

void InstallCapture() {
    if (installed) return;
    methods.inCombat = Verified("", "fzl", "bgqu", 0, 0x719C80);
    methods.information = Verified("", "fzl", "bgqx", 0, 0x11F0890);
    methods.phase = Verified("", "fzs", "bipx", 0, 0x937720);
    methods.flags = Verified("", "fzs", "bipv", 0, 0x937700);
    methods.localId = Verified("", "eue", "zta", 0, 0x1929C10);
    methods.findEntity = Verified("", "exu", "bbcq", 2, 0x19D0680);
    constexpr const char* entityNs = "Core.Services.Entities.EntityInformationServices";
    methods.flagsTest = Verified(entityNs, "EntityInfo", "bazw", 1, 0x19CBB00);
    methods.boolGet = Verified(entityNs, "EntityInfo", "bbai", 1, 0x19CBFC0);
    methods.teamTryGet = Verified(entityNs, "EntityInfo", "bbac", 2, 0x19CBD70);
    methods.currentState = Verified("", "edo", "wcj", 0, 0x27B6680);
    methods.hasState = Verified("Core.Features.Fight.FightStates.State", "FightState", "wib", 2, 0x27BC4C0);
    installed = true;
}

void ResetCapture() {
    // No retained managed objects or last-cast/capture state exists to restore.
    readFailureLogged = false;
}

CaptureState ReadCapture(Obj fight, Obj cached) {
    try {
        const auto result = ReadCurrent(fight, cached);
        if (result != CaptureState::Unknown) readFailureLogged = false;
        return result;
    } catch (const std::exception& error) {
        if (!readFailureLogged) {
            readFailureLogged = true;
            Log(std::string("Soul capture read unavailable: ") + error.what());
        }
        return CaptureState::Unknown;
    }
}
int64_t CaptureParticipant(Obj fight, Obj cached) {
    int64_t participant = 0;
    try { ReadCurrent(fight, cached, &participant); }
    catch (const std::exception& error) { Log(std::string("SOUL_PARTICIPANT_ERROR ") + error.what()); }
    return participant;
}

}
