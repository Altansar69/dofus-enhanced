#include "core/compat.hpp"
#include "core/signatures.hpp"
#include <cstring>
#include <iostream>
#include <iterator>
#include <vector>

// Resolution by declaration against a stand-in runtime: classes, methods and
// types are plain test structures. No game file or process is read.
namespace {
struct TestMethod;
struct TestField;
struct TestClass {
    const char* name;
    std::vector<TestMethod*> methods;
    std::vector<TestClass*> nested;
    TestClass* parent = nullptr;
    std::vector<TestField*> fields;
};
struct TestMethod {
    void* address; // first, as the runtime's method pointer
    const char* name;
    TestClass* returned;
    std::vector<TestClass*> params;
    bool isStatic = false;
};
struct TestField { const char* name; TestClass* type; size_t offset; bool isStatic = false; };
void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
TestClass voidType{"Void"}, int32Type{"Int32"}, int64Type{"Int64"}, listType{"List`1"}, readOnlyType{"IReadOnlyList`1"}, fmn{"fmn"};
unsigned char code[8]{};
TestMethod setKamas{code + 0, "SetKamas", &voidType, {&int64Type}};
TestMethod initList{code + 1, "Initialize", &voidType, {&listType, &fmn}};
TestMethod initReadOnly{code + 2, "Initialize", &voidType, {&readOnlyType, &fmn}};
TestMethod twinA{code + 3, "Twin", &int32Type, {&int32Type}}, twinB{code + 4, "Twin", &int32Type, {&int32Type}};
TestMethod run{code + 5, "Run", &voidType, {}};
TestClass state{"State", {&run}};
TestClass inventory{"Inventory", {&setKamas, &initList, &initReadOnly, &twinA, &twinB}, {&state}};
const void* assemblies[] = {&inventory};
MethodContract Contract(const char* type, const char* name, int argc, const char* signature) {
    return {0, "Core.dll", "Game", type, name, argc, signature, false};
}
void Install() {
    using namespace managed;
    api.domain_get = []() -> void* { return &inventory; };
    api.domain_get_assemblies = [](void*, size_t* count) -> const void** { *count = 1; return assemblies; };
    api.assembly_get_image = [](const void*) -> void* { return &inventory; };
    api.image_get_name = [](void*) -> const char* { return "Core.dll"; };
    api.class_from_name = [](void*, const char* space, const char* name) -> Klass {
        return !std::strcmp(space, "Game") && !std::strcmp(name, "Inventory") ? &inventory : nullptr;
    };
    api.class_get_name = [](Klass klass) { return static_cast<TestClass*>(klass)->name; };
    api.class_get_nested_types = [](Klass klass, void** iterator) -> Klass {
        auto& nested = static_cast<TestClass*>(klass)->nested;
        const auto index = reinterpret_cast<uintptr_t>(*iterator);
        if (index >= nested.size()) return nullptr;
        *iterator = reinterpret_cast<void*>(index + 1);
        return nested[index];
    };
    api.class_get_methods = [](Klass klass, void** iterator) -> Method {
        auto& methods = static_cast<TestClass*>(klass)->methods;
        const auto index = reinterpret_cast<uintptr_t>(*iterator);
        if (index >= methods.size()) return nullptr;
        *iterator = reinterpret_cast<void*>(index + 1);
        return methods[index];
    };
    api.method_get_name = [](Method method) { return static_cast<const TestMethod*>(method)->name; };
    api.method_get_param_count = [](Method method) { return static_cast<uint32_t>(static_cast<const TestMethod*>(method)->params.size()); };
    api.method_get_param = [](Method method, uint32_t index) -> const void* { return static_cast<const TestMethod*>(method)->params[index]; };
    api.method_get_return_type = [](Method method) -> const void* { return static_cast<const TestMethod*>(method)->returned; };
    api.class_from_type = [](const void* type) -> Klass { return const_cast<void*>(type); };
    api.class_get_parent = [](Klass klass) -> Klass { return static_cast<TestClass*>(klass)->parent; };
    api.class_get_field_from_name = [](Klass klass, const char* name) -> void* {
        for (auto field : static_cast<TestClass*>(klass)->fields) if (!std::strcmp(field->name, name)) return field;
        return nullptr;
    };
    api.field_get_offset = [](void* field) { return static_cast<TestField*>(field)->offset; };
}
void TestResolution() {
    using compat::Outcome;
    Require(compat::Signature(&initList) == "Void(List`1,fmn)" && compat::Signature(&run) == "Void()",
            "A signature is Return(Parameters) in run-time class names");
    auto found = compat::Resolve(Contract("Inventory", "SetKamas", 1, "Void(Int64)"));
    Require(found.method == &setKamas && found.outcome == Outcome::ByName, "A single name and arity resolves by name");
    // By name alone the signature is not a condition: the caller compares it.
    found = compat::Resolve(Contract("Inventory", "SetKamas", 1, "Void(Int32)"));
    Require(found.method == &setKamas && found.outcome == Outcome::ByName, "A lone candidate is returned whatever its signature");
    found = compat::Resolve(Contract("Inventory", "Initialize", 2, "Void(IReadOnlyList`1,fmn)"));
    Require(found.method == &initReadOnly && found.outcome == Outcome::BySignature, "Overloads are told apart by signature");
    found = compat::Resolve(Contract("Inventory", "Initialize", 2, "Void(Dictionary`2,fmn)"));
    Require(!found.method && found.outcome == Outcome::Ambiguous, "Overloads without the declared signature stay unresolved");
    found = compat::Resolve(Contract("Inventory", "Twin", 1, "Int32(Int32)"));
    Require(!found.method && found.outcome == Outcome::Ambiguous, "Two methods of one signature stay unresolved");
    found = compat::Resolve(Contract("Inventory", "SetKamas", 2, "Void(Int64)"));
    Require(!found.method && found.outcome == Outcome::Missing, "Another arity is another method");
    found = compat::Resolve(Contract("Bank", "SetKamas", 1, "Void(Int64)"));
    Require(!found.method && found.outcome == Outcome::Missing, "An absent class resolves nothing");
    found = compat::Resolve(Contract("Inventory+State", "Run", 0, "Void()"));
    Require(found.method == &run && found.outcome == Outcome::ByName, "A nested type resolves under its declaring type");
    found = compat::Resolve(Contract("Inventory+Other", "Run", 0, "Void()"));
    Require(!found.method && found.outcome == Outcome::Missing, "An absent nested type resolves nothing");
}
// A stand-in image: bytes and a function table, as the loaded game's are read.
std::vector<unsigned char> bytes(0x1000);
void Put(size_t at, std::initializer_list<unsigned char> values) { std::copy(values.begin(), values.end(), bytes.begin() + at); }
void PutWord(size_t at, uint32_t value) { std::memcpy(bytes.data() + at, &value, 4); }
// `opcode rel32` at `at`, or any instruction whose last four bytes address `target`.
void Reach(size_t at, std::initializer_list<unsigned char> opcode, size_t target) {
    Put(at, opcode);
    PutWord(at + opcode.size(), static_cast<uint32_t>(target - (at + opcode.size() + 4)));
}
void TestImage() {
    // One function in two parts (the second chained to the first), then another function.
    const compat::FunctionPart parts[] = {{0x100, 0x140, 0x800}, {0x140, 0x180, 0x810}, {0x180, 0x1C0, 0x820}};
    Put(0x800, {0x01, 0, 0, 0});
    Put(0x810, {0x01 | (4 << 3), 0, 0, 0}); PutWord(0x814, 0x100); PutWord(0x818, 0x140); PutWord(0x81C, 0x800);
    Put(0x820, {0x01, 0, 0, 0});
    const compat::Image image{bytes.data(), bytes.size(), parts, std::size(parts)};
    Reach(0x150, {0xE8}, 0x300); // the call looked for, in the chained part
    Reach(0x120, {0xE9}, 0x300); // a jump to the same method is another instruction
    Reach(0x190, {0xE8}, 0x300); // the next function's call is not this one's
    unsigned hits = 0;
    Require(compat::FindBranch(image, 0x100, 0xE8, 0x300, hits) == 0x150 && hits == 1, "The only call of a function is found in its chained part");
    Require(compat::FindBranch(image, 0x100, 0xE9, 0x300, hits) == 0x120 && hits == 1, "A jump is told from a call");
    Require(compat::FindBranch(image, 0x180, 0xE8, 0x300, hits) == 0x190 && hits == 1, "The next function has its own call");
    Require(!compat::FindBranch(image, 0x100, 0xE8, 0x400, hits) && !hits, "No call to another method is found");
    Require(!compat::FindBranch(image, 0x140, 0xE8, 0x300, hits) && !hits, "A later part is not a function start");
    Require(!compat::FindBranch(image, 0x900, 0xE8, 0x300, hits) && !hits, "An address outside every function finds nothing");
    Reach(0x110, {0xE8}, 0x300);
    Require(compat::FindBranch(image, 0x100, 0xE8, 0x300, hits) == 0x110 && hits == 2, "Two calls to one method are counted, not chosen");
    Require(!compat::FindBranch(compat::Image{}, 0x100, 0xE8, 0x300, hits) && !hits, "An empty image finds nothing");

    // il2cpp_init: a first call, then the call of the initialization function, then the return.
    Reach(0x400, {0xE8}, 0x480); Put(0x405, {0x48, 0x8B, 0xCB}); Reach(0x408, {0xE8}, 0x500); Put(0x40D, {0x0F, 0xB6, 0xC0, 0xC3});
    Reach(0x510, {0xF0, 0x0F, 0xB1, 0x0D}, 0x900);                                   // lock cmpxchg [lock], ecx
    Reach(0x520, {0x8B, 0x05}, 0x904); Put(0x526, {0x8B, 0xC8, 0xFF, 0xC0}); Reach(0x52A, {0x89, 0x05}, 0x904);
    auto probe = compat::ProbeInit(image, 0x400);
    Require(probe.init == 0x500 && probe.lock == 0x900 && probe.count == 0x904, "The initialization function, its lock and its counter are derived from the export");
    Reach(0x540, {0xF0, 0x0F, 0xB1, 0x0D}, 0x908);
    probe = compat::ProbeInit(image, 0x400);
    Require(probe.init == 0x500 && !probe.lock && probe.count == 0x904, "Two candidate locks are no lock");
    Put(0x600, {0xE9}); PutWord(0x601, static_cast<uint32_t>(0x500 - 0x605));
    Require(compat::ProbeInit(image, 0x600).init == 0x500, "An export that only jumps leads to the function");
    Require(!compat::ProbeInit(image, 0xA00).init && !compat::ProbeInit(image, 0).init && !compat::ProbeInit(image, 0xFF0).init,
            "An export without a call, absent or at the image's end derives nothing");
    Require(!compat::LoadedImage(0).base && !compat::LoadedImage(reinterpret_cast<uintptr_t>(bytes.data())).base,
            "Bytes that are not an image's headers are no image");
}
// Optional, for the maintainer: DOFUS_COMPAT_IMAGE names a saved copy of the pinned
// client's GameAssembly.dll. It is mapped as data (no code of it runs) and every
// generated interior address and the initialization probe must be found in it.
void TestSavedImage() {
    wchar_t path[1024]{};
    const auto length = GetEnvironmentVariableW(L"DOFUS_COMPAT_IMAGE", path, static_cast<DWORD>(std::size(path)));
    if (!length || length >= std::size(path)) return;
    const auto loaded = LoadLibraryExW(path, nullptr, DONT_RESOLVE_DLL_REFERENCES);
    Require(loaded, "The saved image cannot be mapped");
    const auto base = reinterpret_cast<uintptr_t>(loaded);
    const auto image = compat::LoadedImage(base);
    Require(image.base && image.count > 1000, "The saved image has no function table");
    unsigned found = 0;
    for (const auto& site : SiteContracts) {
        unsigned hits = 0;
        const auto at = compat::FindBranch(image, site.inside.rva, site.opcode, site.reached.rva, hits);
        Require(hits == 1 && at == site.rva, "An interior address is not found again in the saved image");
        ++found;
    }
    const auto exported = [&](const char* name) { return reinterpret_cast<uintptr_t>(GetProcAddress(loaded, name)) - base; };
    const auto probe = compat::ProbeInit(image, exported("il2cpp_init"));
    Require(probe.init == InitRva && probe.count == InitCountRva && probe.lock == InitLockRva,
            "The initialization probe does not find what the module waits on");
    Require(exported("il2cpp_gc_get_used_size") == GcUsedRva && exported("il2cpp_gc_get_heap_size") == GcHeapRva,
            "The heap counters' exports are elsewhere");
    // What no declaration names: the only callee its declared callers share.
    uintptr_t floor = ~uintptr_t{};
    for (const auto& contract : MethodContracts) if (!contract.generic) floor = std::min(floor, contract.rva);
    for (const auto& callee : CalleeContracts) {
        uintptr_t callers[std::size(callee.callers)]{};
        for (unsigned i = 0; i < callee.count; ++i) callers[i] = callee.callers[i].rva;
        Require(compat::CommonCallee(image, callers, callee.count, floor) == callee.rva,
                "An undeclared address is not found again through its callers in the saved image");
    }
    std::cout << "SAVED_IMAGE sites=" << found << " callees=" << std::size(CalleeContracts) << " init=ok heap=ok\n";
    FreeLibrary(loaded);
}
void TestShadow() {
    // The generated table names the game's classes: none exists in this runtime.
    compat::Shadow shadow;
    Require(compat::TryShadowCheck(shadow), "The shadow check must complete on a runtime without the game's classes");
    Require(shadow.total == std::size(MethodContracts) && shadow.total > 500, "Every generated declaration is visited");
    Require(shadow.missing + shadow.generic == shadow.total && !shadow.byName && !shadow.bySignature && !shadow.wrongAddress,
            "Absent classes are counted as missing, never as resolved");
    Require(shadow.fields + 1 == std::size(FieldContracts) && shadow.fieldsMissing == shadow.fields && !shadow.fieldsMoved,
            "Every named field is visited; a field of an absent class is missing, never moved");
    Require(shadow.sites == std::size(SiteContracts) && shadow.sites > 10 && !shadow.sitesMoved &&
            shadow.sitesMissing + shadow.sitesGeneric == shadow.sites,
            "Every interior address is visited; one whose methods are absent is missing, never moved");
    Require(shadow.init == compat::Probe::Missing && shadow.heap == compat::Probe::Missing &&
            compat::Describe(shadow).find(" init=missing heap=missing") != std::string::npos,
            "Without a loaded game image the probes find nothing");
    Require(compat::Describe(shadow).find("total=" + std::to_string(shadow.total)) == 0 &&
            compat::Describe(shadow).size() < 1400, "The log line is bounded");
    // A fault inside the runtime is reported, not propagated to the game.
    const auto classes = managed::api.class_from_name;
    managed::api.class_from_name = nullptr;
    compat::Shadow faulted;
    Require(!compat::TryShadowCheck(faulted), "A fault in the runtime must be contained");
    managed::api.class_from_name = classes;
}

// ---- A client other than the pinned one: the same declarations, elsewhere ----
template <typename Action> bool Throws(Action action) {
    try { action(); return false; } catch (const std::exception&) { return true; }
}
std::vector<unsigned char> game(0x1000);
void Call(size_t at, size_t target) {
    game[at] = 0xE8;
    const auto operand = static_cast<uint32_t>(target - (at + 5));
    std::memcpy(game.data() + at + 1, &operand, 4);
}
// Seven functions with a frame, and a leaf at 0x800 the function table does not list.
const compat::FunctionPart gameParts[] = {
    {0x100, 0x180, 0xF00}, {0x200, 0x240, 0xF00}, {0x300, 0x340, 0xF00}, {0x400, 0x408, 0xF00},
    {0x500, 0x560, 0xF00}, {0x600, 0x680, 0xF00}, {0x700, 0x780, 0xF00},
};
TestMethod liveKamas{game.data() + 0x100, "SetKamas", &voidType, {&int64Type}};
TestMethod liveList{game.data() + 0x200, "Initialize", &voidType, {&listType, &fmn}};
TestMethod liveReadOnly{game.data() + 0x300, "Initialize", &voidType, {&readOnlyType, &fmn}};
TestMethod liveRun{game.data() + 0x400, "Run", &voidType, {}};
TestMethod liveDown{game.data() + 0x600, "Down", &voidType, {}}, liveUp{game.data() + 0x700, "Up", &voidType, {}};
TestMethod liveLeaf{game.data() + 0x800, "Leaf", &int32Type, {}};
TestMethod liveTwinA{game.data() + 0x100, "Twin", &int32Type, {&int32Type}}, liveTwinB{game.data() + 0x200, "Twin", &int32Type, {&int32Type}};
TestMethod liveOverride{game.data() + 0x300, "Run", &voidType, {}};
TestMethod liveValue{game.data() + 0x500, "get_value", &int32Type, {}};
TestField kamas{"kamas", &int64Type, 0x28}, label{"label", &int32Type, 0x30}, boxed{"boxed", &int32Type, 0x1C}, common{"common", &int32Type, 0x40, true};
TestClass liveState{"State", {&liveRun}};
TestClass bank{"Inventory", {&liveKamas, &liveList, &liveReadOnly, &liveDown, &liveUp, &liveLeaf, &liveTwinA, &liveTwinB},
               {&liveState}, nullptr, {&kamas, &label, &boxed, &common}};
TestClass derived{"Derived", {&liveOverride}, {}, &liveState};
TestClass heir{"Heir", {}, {}, &bank};
TestClass option{"Option`1", {&liveValue}};
TestClass* const liveClasses[] = {&bank, &liveState, &derived, &heir, &option};
MethodContract Pinned(uintptr_t rva, const char* type, const char* name, int argc, const char* signature, uint32_t size = 0x40,
                      bool isStatic = false, bool generic = false) {
    return {rva, "Core.dll", "Live", type, name, argc, signature, generic, isStatic, size};
}
const MethodContract kamasContract = Pinned(0x9100, "Inventory", "SetKamas", 1, "Void(Int64)", 0x80);
const MethodContract downContract = Pinned(0x9600, "Inventory", "Down", 0, "Void()"), upContract = Pinned(0x9700, "Inventory", "Up", 0, "Void()");
const MethodContract bodyContract = Pinned(0x9500, "Option`1", "get_value", 0, "!0()", 0x60, false, true);
void TestAdaptive() {
    using namespace managed;
    const auto classes = api.class_from_name;
    api.class_from_name = [](void*, const char* space, const char* name) -> Klass {
        return !std::strcmp(space, "Live") && !std::strcmp(name, "Inventory") ? &bank : nullptr;
    };
    const auto base = gameBase;
    gameBase = reinterpret_cast<uintptr_t>(game.data());
    game[0xF00] = 0x01; // unwind information without a chain
    Call(0x610, 0x500); Call(0x620, 0x100);                                       // Down: the body, SetKamas
    Call(0x710, 0x500); Call(0x720, 0x200); Call(0x730, 0x100); Call(0x740, 0x100); // Up: the body, Initialize, SetKamas twice
    const unsigned char leafBytes[16] = {0x8B, 0x41, 0x2C, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
    std::memcpy(game.data() + 0x800, leafBytes, sizeof(leafBytes));
    const compat::Image image{game.data(), game.size(), gameParts, std::size(gameParts)};
    const compat::Exports exports{
        [](Method method, uint32_t*) -> uint32_t { return static_cast<const TestMethod*>(method)->isStatic ? 0x10u : 0u; },
        [](void* field) -> const void* { return static_cast<TestField*>(field)->type; },
        [](Method method) -> Klass {
            for (auto owner : liveClasses) for (auto declared : owner->methods) if (declared == method) return owner;
            return nullptr;
        },
        [](void* field) -> int { return static_cast<TestField*>(field)->isStatic ? 0x10 : 0; }};

    std::vector<MethodContract> methods(40, kamasContract); // most declarations resolve, as on a real update
    methods.push_back(Pinned(0x9200, "Inventory", "Initialize", 2, "Void(List`1,fmn)"));
    methods.push_back(Pinned(0x9300, "Inventory", "Initialize", 2, "Void(IReadOnlyList`1,fmn)"));
    methods.push_back(Pinned(0x9400, "Inventory+State", "Run", 0, "Void()", 0x60));
    methods.push_back(downContract);
    methods.push_back(upContract);
    methods.push_back(Pinned(0x9800, "Inventory", "Leaf", 0, "Int32()", 0));
    methods.push_back(Pinned(0x9A00, "Inventory", "Vanished", 0, "Void()"));              // gone
    methods.push_back(Pinned(0x9B00, "Inventory", "SetKamas", 1, "Void(Int32)"));         // another parameter now
    methods.push_back(Pinned(0x9C00, "Inventory", "Twin", 1, "Int32(Int32)"));            // two of one signature
    methods.push_back(Pinned(0x9E00, "Inventory", "Leaf", 0, "Int32()", 0, true));        // was static
    methods.push_back(Pinned(0x9D00, "Inventory", "SetKamas", 1, "Void(Int64)"));         // one pinned body,
    methods.push_back(Pinned(0x9D00, "Inventory", "Down", 0, "Void()"));                  // two bodies now
    methods.push_back(Pinned(0x9900, "Heir", "SetKamas", 1, "Void(Int64)"));              // its override is gone
    methods.push_back(Pinned(0x9F10, "Inventory", "Up", 0, "Void()"));                    // two pinned bodies, one now
    methods.push_back(bodyContract);
    const FieldContract fields[] = {
        {"Core.dll", "Live", "Inventory", "kamas", 0x20, "Inventory", "Int64", "maps/a.cpp"},
        {"Core.dll", "Live", "Inventory", "label", 0x30, "Inventory", "String", "maps/b.cpp,ui/overlay.cpp"}, // another type now
        {"Core.dll", "Live", "Inventory", "lost", 0x38, "Game.Inventory", "Int32", "souls/c.cpp"},
        {"Core.dll", "Live", "Inventory", "boxed", 0x18, "Inventory", "Int32", "maps/a.cpp"},
        {"Core.dll", "Live", "Inventory", "common", 0x40, "Inventory", "Int32", "jobs/d.cpp"}, // static now
        {nullptr, nullptr, nullptr, nullptr, 0, nullptr, nullptr, nullptr},
    };
    const SiteContract sites[] = {
        {0x9610, 0xE8, downContract, bodyContract}, // reaches a body no declaration resolves
        {0x9620, 0xE8, downContract, kamasContract},
        {0x9730, 0xE8, upContract, kamasContract},  // two such calls now: not found
    };
    const CalleeContract callees[] = {{0x9500, 0x60, 2, {downContract, upContract}}};
    const NativeSignature guards[] = {{0x9800, {0x8B, 0x41, 0x2C, 0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC}}};
    const compat::Tables tables{methods, fields, sites, callees, guards, std::size(guards)};
    compat::EnterWith(image, exports, tables, {0x100, 0x904, 0x900});
    translationChosen = true;
    Require(translation && translation->initCount == 0x904 && translation->initLock == 0x900, "The wait reads what the probe derived");
    Require(Throws([] { api.NativeAt(0x9100); }) && FieldAt("Inventory", "kamas", 0x20) == 0x20,
            "Before the declarations are read nothing resolves, and an offset read then is not kept");

    compat::Adaptive adaptive;
    std::string error;
    Require(compat::TryBuild(adaptive, error) && error.empty(), "The declarations of a stand-in client are read");
    Require(adaptive.methods == methods.size() && adaptive.generic == 1 && adaptive.resolved == 49 && adaptive.gone == 2 &&
            adaptive.changed == 2 && adaptive.ambiguous == 1 && adaptive.split == 1 && adaptive.merged == 2 && !adaptive.generated,
            "Each declaration is resolved, gone, changed, ambiguous, split or merged");
    Require(adaptive.fields == 5 && adaptive.fieldsMoved == 2 && adaptive.fieldsGone == 3, "A field is where it was, moved or gone");
    Require(adaptive.sites == 3 && adaptive.sitesFound == 2 && adaptive.callees == 1 && adaptive.calleesFound == 1,
            "Interior addresses and undeclared bodies are found through declared methods");
    const auto line = compat::Describe(adaptive);
    Require(line.find("methods=55 resolved=49") == 0 && line.find("Inventory.Vanished/0") != std::string::npos && line.size() < 1900,
            "The log line names what did not resolve and is bounded");

    const auto at = [&](size_t rva) { return static_cast<void*>(game.data() + rva); };
    Require(api.NativeAt(0x9100) == at(0x100) && api.NativeAt(0x9300) == at(0x300), "A pinned address is the declared method's code now");
    Require(Throws([] { api.NativeAt(0x9A00); }) && Throws([] { api.NativeAt(0x9B00); }) && Throws([] { api.NativeAt(0x9C00); }) &&
            Throws([] { api.NativeAt(0x9D00); }) && Throws([] { api.NativeAt(0x9E00); }) && Throws([] { api.NativeAt(0x1234); }) &&
            Throws([] { api.NativeAt(0x9700); }) && Throws([] { api.NativeAt(0x9F10); }) && Throws([] { api.NativeAt(0x9900); }),
            "A gone, changed, ambiguous, split, merged or unknown address has no code");
    Require(api.FindVerified(&heir, "SetKamas", 1, 0x9100) == &liveKamas && Throws([] { api.FindVerified(&heir, "SetKamas", 1, 0x9900); }) &&
            Throws([] { api.Native(&liveKamas, 0x9900); }) && Throws([] { api.NativeAt(0x9900); }),
            "A method inherited from the class its declaration names is that method; one whose override is gone is not the override");
    Require(api.NativeAt(0x9500) == at(0x500), "A body without a declaration is the only callee its callers share");
    Require(CodeAt(0x9620) == gameBase + 0x620 && CodeAt(0x9625) == gameBase + 0x625 && CodeAt(0x9610) == gameBase + 0x610 &&
            !CodeAt(0x9730) && !CodeAt(0x9735), "A named call and its return address follow their method; an ambiguous one has none");
    Require(PinnedRva(gameBase + 0x625) == 0x9625 && PinnedRva(gameBase + 0x610) == 0x9610 && !PinnedRva(gameBase + 0x745) &&
            !PinnedRva(gameBase + 0x100), "A caller is named by its pinned address, or by none");

    Require(api.FindVerified(&bank, "Initialize", 2, 0x9300) == &liveReadOnly && api.FindVerified(&bank, "Initialize", 2, 0x9200) == &liveList,
            "Overloads are chosen by the signature the pinned address had");
    Require(Throws([] { api.FindVerified(&bank, "SetKamas", 1, 0x9B00); }) && Throws([] { api.FindVerified(&bank, "Vanished", 0, 0x9A00); }) &&
            Throws([] { api.FindVerified(&bank, "Twin", 1, 0x9C00); }) && Throws([] { api.FindVerified(&bank, "Leaf", 0, 0x9E00); }),
            "A changed, gone or ambiguous method is not found by its name");
    Require(api.FindVerified(&derived, "Run", 0, 0x9400) == &liveRun, "An override and the method it overrides: the class the declaration names");
    Require(api.FindVerified(&derived, "Run", 0, 0x7700) == &liveOverride && Throws([] { api.FindVerified(&heir, "SetKamas", 1, 0x7701); }) &&
            Throws([] { api.FindVerified(&bank, "Twin", 1, 0x7702); }),
            "Without a declaration: the one method of that name the class itself declares, never an inherited or ambiguous one");
    Require(api.Native(&liveKamas, 0x9100) == at(0x100) && Throws([] { api.Native(&liveRun, 0x9100); }) &&
            Throws([] { api.Native(&liveLeaf, 0x9E00); }), "A method is the code of a pinned address only under its declaration");
    Require(api.Native(&liveOverride, 0x7700) == at(0x300) && api.NativeAt(0x7700) == at(0x300),
            "A body met through a method of its class is known by its address afterwards");
    Require(api.Native(&liveValue, 0x9500) == at(0x500) && Throws([] { api.Native(&liveRun, 0x9500); }),
            "A generic body is found through a method of that name, whatever its instance");

    Require(FieldAt("Inventory", "kamas", 0x20) == 0x28 && UnboxedFieldAt("Inventory", "boxed", 0x8) == 0xC,
            "A named field is read where the game declares it now");
    Require(Throws([] { (void)FieldAt("Inventory", "label", 0x30); }) && Throws([] { (void)FieldAt("Game.Inventory", "lost", 0x38); }),
            "A field of another type, or gone, is not read");
    Require(Throws([] { (void)FieldAt("List`1", "_size", 0x18); }) && Throws([] { (void)FieldAt("Inventory", "common", 0x40); }) &&
            compat::GoneField("jobs/"), "A field without a declaration, or static now, is not read");
    Require(compat::GoneField("ui/") && std::string(compat::GoneField("ui/")) == "Inventory.label" && compat::GoneField("maps/b") &&
            compat::GoneField("souls/") && !compat::GoneField("maps/a") && !compat::GoneField("travel/"),
            "A gone field is reported to the sources that read it, and to them alone");

    compat::CheckHook(0x9100, at(0x100)); // a body with its frame, of a comparable size
    compat::CheckHook(0x9800, at(0x800)); // a leaf with the very bytes of the pinned one
    compat::CheckHook(0x9500, at(0x500));
    Require(Throws([&] { compat::CheckHook(0x9700, at(0x700)); }), "A body two pinned methods share now is not hooked");
    Require(!CodeAt(0x9105) && !CodeAt(0x9A05), "Five bytes after a declared address is no return address");
    Require(Throws([&] { compat::CheckHook(0x9400, at(0x400)); }), "A body an update emptied is not hooked");
    Require(Throws([&] { compat::CheckHook(0x9100, at(0x800)); }) && Throws([&] { compat::CheckHook(0x9100, at(0x110)); }),
            "A body without its own frame is not hooked in place of one that had it");
    game[0x801] = 0x42;
    Require(Throws([&] { compat::CheckHook(0x9800, at(0x800)); }) && Throws([&] { compat::CheckHook(0x9800, at(0x100)); }),
            "A leaf with other bytes is not hooked");
    Require(Throws([&] { compat::CheckHook(0x9100, nullptr); }) && Throws([&] { compat::CheckHook(0x9100, &voidType); }),
            "A target outside the game is not hooked");

    // Names changed wholesale leave a few found by chance: nothing is trusted.
    methods.erase(methods.begin(), methods.begin() + 40);
    compat::EnterWith(image, exports, {methods, fields, sites, callees, guards, std::size(guards)}, {0x100, 0x904, 0x900});
    Require(!compat::TryBuild(adaptive, error) && error.find("needs a port") != std::string::npos && Throws([] { api.NativeAt(0x9300); }),
            "Too few declarations found refuse the whole client");
    // The engine's names never change: those the game's build generated are also counted alone.
    methods.assign(300, kamasContract);
    for (int i = 0; i < 25; ++i) methods.push_back(Pinned(0xA000 + i * 0x10, "Inventory", "abcd", 0, "Void()"));
    compat::EnterWith(image, exports, {methods, fields, sites, callees, guards, std::size(guards)}, {0x100, 0x904, 0x900});
    Require(!compat::TryBuild(adaptive, error) && error.find("generated names") != std::string::npos,
            "Generated names that are gone refuse the client whatever the engine's names say");
    // A fault inside the runtime is reported, not propagated to the game.
    api.class_get_methods = nullptr;
    Require(!compat::TryBuild(adaptive, error) && error.find("fault") != std::string::npos, "A fault while reading the declarations is contained");
    compat::Leave();
    translationChosen = false;
    Require(!translation && CodeAt(0x9620) == gameBase + 0x9620 && PinnedRva(gameBase + 0x625) == 0x625,
            "Without a translation every address is the pinned one");
    gameBase = base;
    api.class_from_name = classes;
}
}

int main() {
    try {
        Install();
        TestResolution();
        TestImage();
        TestSavedImage();
        TestShadow();
        Install();
        TestAdaptive();
        std::cout << "PASS: methods resolve by declaration; interior addresses and the initialization probe are found in the image; the shadow check is bounded and contained; another client is read by declaration, and what changed has no address.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n'; return 1;
    }
}
