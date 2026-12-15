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
    if (!installed || !cached || !Is(fight, "fxe")) return CaptureState::Unknown;
    if (!api.Value<bool>(api.Invoke(methods.inCombat, fight))) return CaptureState::Unknown;
    Ref information(api.Invoke(methods.information, fight));
    if (!Is(information.get(), "fxl") ||
        api.Value<int>(api.Invoke(methods.phase, information.get())) != 2 ||
        (api.Value<uint32_t>(api.Invoke(methods.flags, information.get())) & 8) != 0)
        return CaptureState::Unknown;

    Ref context(Read<Obj>(fight, FieldAt("fxe", "cdqc", 0x18)));
    if (!Is(context.get(), "fyd")) return CaptureState::Unknown;
    Ref character(Read<Obj>(context.get(), FieldAt("fyd", "<cdzz>k__BackingField", 0xF0))), entities(Read<Obj>(context.get(), FieldAt("fyd", "<cdzg>k__BackingField", 0x58)));
    Ref stateService(Read<Obj>(context.get(), FieldAt("fyd", "<cdzh>k__BackingField", 0x60)));
    if (!Is(character.get(), "esj") || !Is(entities.get(), "evy") ||
        !Is(stateService.get(), "ebu") || !Read<Obj>(character.get(), FieldAt("esj", "bxps", 0x130)) ||
        Read<Obj>(stateService.get(), FieldAt("ebu", "btcp", 0x20)) != context.get())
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
    methods.inCombat = Verified("", "fxe", "bass", 0, 0x719EA0);
    methods.information = Verified("", "fxe", "basv", 0, 0x11F7790);
    methods.phase = Verified("", "fxl", "bcqs", 0, 0x93ECD0);
    methods.flags = Verified("", "fxl", "bcqq", 0, 0x93ECB0);
    methods.localId = Verified("", "esj", "twj", 0, 0x192F940);
    methods.findEntity = Verified("", "evy", "vgd", 2, 0x19C25E0);
    constexpr const char* entityNs = "Core.Services.Entities.EntityInformationServices";
    methods.flagsTest = Verified(entityNs, "EntityInfo", "vdj", 1, 0x19B3250);
    methods.boolGet = Verified(entityNs, "EntityInfo", "vdv", 1, 0x19B1970);
    methods.teamTryGet = Verified(entityNs, "EntityInfo", "vdp", 2, 0x19B33E0);
    methods.currentState = Verified("", "ebu", "qin", 0, 0x2806BF0);
    methods.hasState = Verified("Core.Features.Fight.FightStates.State", "FightState", "qnm", 2, 0x27F5660);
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
