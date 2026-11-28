#include "core/compat.hpp"
#include <cstring>
#include <iostream>
#include <iterator>
#include <vector>

// Resolution by declaration against a stand-in runtime: classes, methods and
// types are plain test structures. No game file or process is read.
namespace {
struct TestMethod;
struct TestClass {
    const char* name;
    std::vector<TestMethod*> methods;
    std::vector<TestClass*> nested;
};
struct TestMethod {
    void* address; // first, as the runtime's method pointer
    const char* name;
    TestClass* returned;
    std::vector<TestClass*> params;
};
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
    std::cout << "SAVED_IMAGE sites=" << found << " init=ok heap=ok\n";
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
}

int main() {
    try {
        Install();
        TestResolution();
        TestImage();
        TestSavedImage();
        TestShadow();
        std::cout << "PASS: methods resolve by declaration; interior addresses and the initialization probe are found in the image; the shadow check is bounded and contained.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n'; return 1;
    }
}
