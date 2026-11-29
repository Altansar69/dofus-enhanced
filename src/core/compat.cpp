#include "core/compat.hpp"
#include "core/signatures.hpp"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

namespace compat {
using namespace managed;
namespace {
const char* TypeName(const void* type) {
    const auto klass = type ? api.class_from_type(type) : nullptr;
    const auto name = klass ? api.class_get_name(klass) : nullptr;
    return name ? name : "?";
}
// "Outer+Inner" under its namespace; null when any part is absent.
Klass DeclaredClass(const char* image, const char* space, const char* type) {
    try {
        std::string chain = type;
        auto cut = chain.find('+');
        auto klass = api.Class(image, space, chain.substr(0, cut).c_str());
        while (cut != std::string::npos) {
            const auto next = chain.find('+', cut + 1);
            klass = api.NestedClass(klass, chain.substr(cut + 1, next == std::string::npos ? next : next - cut - 1).c_str());
            cut = next;
        }
        return klass;
    } catch (const std::exception&) { return nullptr; }
}
void Sample(Shadow& shadow, const std::string& what) {
    if (shadow.samples.size() <= 900) shadow.samples += " [" + what + "]";
}
void Sample(Shadow& shadow, const MethodContract& contract, const std::string& what) {
    Sample(shadow, std::string(contract.type) + "." + contract.name + "/" + std::to_string(contract.argc) + " " + what);
}
uint32_t Word(const Image& image, uintptr_t rva) {
    uint32_t value = 0;
    if (rva + 4 <= image.size) std::memcpy(&value, image.base + rva, 4);
    return value;
}
uintptr_t Operand(const Image& image, uintptr_t instruction, unsigned size) {
    return instruction + size + static_cast<int32_t>(Word(image, instruction + size - 4));
}
bool Bytes(const Image& image, uintptr_t rva, std::initializer_list<unsigned char> bytes) {
    return rva + bytes.size() <= image.size && !std::memcmp(image.base + rva, bytes.begin(), bytes.size());
}
constexpr size_t NoPart = ~size_t{};
size_t PartOf(const Image& image, uintptr_t rva) {
    size_t low = 0, high = image.count;
    while (low < high) {
        const auto middle = (low + high) / 2;
        if (image.parts[middle].begin <= rva) low = middle + 1; else high = middle;
    }
    return low && rva < image.parts[low - 1].end ? low - 1 : NoPart;
}
// The first part of the function a part belongs to: chained unwind information leads to it.
size_t RootOf(const Image& image, size_t part) {
    for (unsigned hop = 0; hop < 8 && part != NoPart; ++hop) {
        const uintptr_t unwind = image.parts[part].unwind;
        if (unwind + 4 > image.size) return NoPart;
        if (!((image.base[unwind] >> 3) & 4)) return part;
        const auto parent = unwind + 4 + ((image.base[unwind + 2] + 1u) & ~1u) * 2;
        if (parent + 4 > image.size) return NoPart;
        part = PartOf(image, Word(image, parent));
    }
    return NoPart;
}
// Null for an export the game lacks.
Exports LoadExports() {
    const auto loaded = reinterpret_cast<HMODULE>(gameBase);
    if (!loaded) return {};
    return {reinterpret_cast<uint32_t (*)(Method, uint32_t*)>(GetProcAddress(loaded, "il2cpp_method_get_flags")),
            reinterpret_cast<const void* (*)(void*)>(GetProcAddress(loaded, "il2cpp_field_get_type")),
            reinterpret_cast<Klass (*)(Method)>(GetProcAddress(loaded, "il2cpp_method_get_class")),
            reinterpret_cast<int (*)(void*)>(GetProcAddress(loaded, "il2cpp_field_get_flags"))};
}
bool StaticMethod(const Exports& exports, Method method) {
    uint32_t implementation = 0;
    return (exports.methodFlags(method, &implementation) & 0x10) != 0;
}
const char* Text(Probe probe) { return probe == Probe::Ok ? "ok" : probe == Probe::Differs ? "differs" : "missing"; }
}
Image LoadedImage(uintptr_t base) {
    if (!base) return {};
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x1000) return {};
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return {};
    Image image{reinterpret_cast<const unsigned char*>(base), nt->OptionalHeader.SizeOfImage};
    const auto& table = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (table.VirtualAddress && static_cast<size_t>(table.VirtualAddress) + table.Size <= image.size) {
        image.parts = reinterpret_cast<const FunctionPart*>(image.base + table.VirtualAddress);
        image.count = table.Size / sizeof(FunctionPart);
    }
    return image;
}
uintptr_t FindBranch(const Image& image, uintptr_t start, unsigned char opcode, uintptr_t target, unsigned& hits) {
    hits = 0;
    uintptr_t found = 0;
    const auto first = PartOf(image, start);
    if (first == NoPart || image.parts[first].begin != start || RootOf(image, first) != first) return 0;
    for (auto part = first; part < image.count && part < first + 64; ++part) {
        if (part != first && RootOf(image, part) != first) break;
        const uintptr_t begin = image.parts[part].begin, end = image.parts[part].end;
        if (end > image.size || end < begin + 5) continue;
        for (auto at = begin; at + 5 <= end; ++at) {
            if (image.base[at] != opcode || Operand(image, at, 5) != target) continue;
            if (!hits++) found = at;
        }
    }
    return found;
}
uintptr_t CommonCallee(const Image& image, const uintptr_t* callers, size_t count, uintptr_t floor) {
    struct Call { uintptr_t target; unsigned times; };
    std::vector<Call> shared;
    for (size_t caller = 0; caller < count; ++caller) {
        std::vector<Call> calls;
        const auto first = PartOf(image, callers[caller]);
        if (first == NoPart || image.parts[first].begin != callers[caller] || RootOf(image, first) != first) return 0;
        for (auto part = first; part < image.count && part < first + 64; ++part) {
            if (part != first && RootOf(image, part) != first) break;
            const uintptr_t begin = image.parts[part].begin, end = image.parts[part].end;
            if (end > image.size || end < begin + 5) continue;
            for (auto at = begin; at + 5 <= end; ++at) {
                if (image.base[at] != 0xE8) continue;
                const auto target = Operand(image, at, 5);
                const auto entry = target >= floor ? PartOf(image, target) : NoPart;
                if (entry == NoPart || image.parts[entry].begin != target || RootOf(image, entry) != entry) continue;
                const auto known = std::find_if(calls.begin(), calls.end(), [&](const Call& call) { return call.target == target; });
                if (known == calls.end()) calls.push_back({target, 1}); else ++known->times;
            }
        }
        std::erase_if(calls, [](const Call& call) { return call.times != 1; });
        if (!caller) shared = std::move(calls);
        else std::erase_if(shared, [&](const Call& call) {
            return std::none_of(calls.begin(), calls.end(), [&](const Call& other) { return other.target == call.target; });
        });
    }
    return shared.size() == 1 ? shared.front().target : 0;
}
InitProbe ProbeInit(const Image& image, uintptr_t il2cppInit) {
    InitProbe probe;
    if (!il2cppInit || il2cppInit + 64 > image.size) return probe;
    if (image.base[il2cppInit] == 0xE9) probe.init = Operand(image, il2cppInit, 5);
    else {
        // The export's last call before it returns.
        size_t end = 0;
        while (end < 64 && image.base[il2cppInit + end] != 0xC3) ++end;
        if (end == 64) return probe;
        for (size_t at = 0; at + 4 < end; ++at)
            if (image.base[il2cppInit + at] == 0xE8) probe.init = Operand(image, il2cppInit + at, 5);
    }
    if (!probe.init || probe.init + 0x200 > image.size) return {};
    unsigned locks = 0, counters = 0;
    for (auto at = probe.init; at + 16 < probe.init + 0x200; ++at) {
        // lock cmpxchg [lock], ecx
        if (Bytes(image, at, {0xF0, 0x0F, 0xB1, 0x0D}) && !locks++) probe.lock = Operand(image, at, 8);
        // mov eax, [count]; mov ecx, eax; inc eax; mov [count], eax
        if (Bytes(image, at, {0x8B, 0x05}) && Bytes(image, at + 6, {0x8B, 0xC8, 0xFF, 0xC0, 0x89, 0x05}) &&
            Operand(image, at, 6) == Operand(image, at + 10, 6) && !counters++) probe.count = Operand(image, at, 6);
    }
    if (locks != 1) probe.lock = 0;
    if (counters != 1) probe.count = 0;
    return probe;
}
std::string Signature(Method method) {
    std::string text = TypeName(api.method_get_return_type(method));
    text += '(';
    const auto count = api.method_get_param_count(method);
    for (uint32_t i = 0; i < count && i < 64; ++i) {
        if (i) text += ',';
        text += TypeName(api.method_get_param(method, i));
    }
    return text + ')';
}
Resolution Resolve(const MethodContract& contract) {
    const auto klass = DeclaredClass(contract.image, contract.space, contract.type);
    if (!klass) return {};
    std::vector<Method> named;
    void* iterator = nullptr;
    for (unsigned count = 0; count < 16384; ++count) {
        const auto method = api.class_get_methods(klass, &iterator);
        if (!method) break;
        const auto name = api.method_get_name(method);
        if (name && !std::strcmp(name, contract.name) &&
            api.method_get_param_count(method) == static_cast<uint32_t>(contract.argc)) named.push_back(method);
    }
    if (named.empty()) return {};
    if (named.size() == 1) return {named.front(), Outcome::ByName};
    Method match = nullptr;
    for (auto method : named) {
        if (Signature(method) != contract.signature) continue;
        if (match) return {nullptr, Outcome::Ambiguous};
        match = method;
    }
    return match ? Resolution{match, Outcome::BySignature} : Resolution{nullptr, Outcome::Ambiguous};
}
Shadow ShadowCheck() {
    Shadow shadow;
    const auto exports = LoadExports();
    for (const auto& contract : MethodContracts) {
        ++shadow.total;
        // A generic definition has no code of its own: its instances do.
        if (contract.generic) { ++shadow.generic; continue; }
        const auto resolution = Resolve(contract);
        if (resolution.outcome == Outcome::Missing) { ++shadow.missing; Sample(shadow, contract, "missing"); continue; }
        if (resolution.outcome == Outcome::Ambiguous) { ++shadow.ambiguous; Sample(shadow, contract, "ambiguous"); continue; }
        ++(resolution.outcome == Outcome::ByName ? shadow.byName : shadow.bySignature);
        if (reinterpret_cast<uintptr_t>(*static_cast<void* const*>(resolution.method)) != gameBase + contract.rva) {
            ++shadow.wrongAddress; Sample(shadow, contract, "address"); continue;
        }
        const auto signature = Signature(resolution.method);
        if (signature != contract.signature) { ++shadow.signatureDiffers; Sample(shadow, contract, "signature " + signature); }
        if (exports.methodFlags && StaticMethod(exports, resolution.method) != contract.isStatic) { ++shadow.staticDiffers; Sample(shadow, contract, "static"); }
    }
    for (const auto& contract : FieldContracts) {
        if (!contract.name) break;
        ++shadow.fields;
        const auto klass = DeclaredClass(contract.image, contract.space, contract.type);
        const auto field = klass ? api.class_get_field_from_name(klass, contract.name) : nullptr;
        if (!field) { ++shadow.fieldsMissing; Sample(shadow, std::string(contract.type) + "." + contract.name + " missing"); continue; }
        const auto offset = api.field_get_offset(field);
        if (offset != contract.offset) {
            ++shadow.fieldsMoved;
            Sample(shadow, std::string(contract.type) + "." + contract.name + " at " + std::to_string(offset));
        }
        if (exports.fieldType && std::strcmp(TypeName(exports.fieldType(field)), contract.fieldType)) {
            ++shadow.fieldTypeDiffers;
            Sample(shadow, std::string(contract.type) + "." + contract.name + " is " + TypeName(exports.fieldType(field)));
        }
    }
    const auto image = LoadedImage(gameBase);
    const auto address = [](Method method) { return reinterpret_cast<uintptr_t>(*static_cast<void* const*>(method)) - gameBase; };
    for (const auto& site : SiteContracts) {
        ++shadow.sites;
        const auto name = std::string(site.inside.type) + "." + site.inside.name + ">" + site.reached.type + "." + site.reached.name;
        if (site.inside.generic || site.reached.generic) { ++shadow.sitesGeneric; continue; }
        const auto inside = Resolve(site.inside), reached = Resolve(site.reached);
        if (!inside.method || !reached.method) { ++shadow.sitesMissing; Sample(shadow, name + " undeclared"); continue; }
        unsigned hits = 0;
        const auto found = FindBranch(image, address(inside.method), site.opcode, address(reached.method), hits);
        if (hits != 1) { ++shadow.sitesMissing; Sample(shadow, name + " branches " + std::to_string(hits)); }
        else if (found != site.rva) { ++shadow.sitesMoved; Sample(shadow, name + " moved"); }
    }
    if (image.base) {
        const auto loaded = reinterpret_cast<HMODULE>(gameBase);
        const auto exported = [&](const char* name) {
            const auto found = reinterpret_cast<uintptr_t>(GetProcAddress(loaded, name));
            return found ? found - gameBase : 0;
        };
        const auto probe = ProbeInit(image, exported("il2cpp_init"));
        shadow.init = !probe.init || !probe.count || !probe.lock ? Probe::Missing :
            probe.init == InitRva && probe.count == InitCountRva && probe.lock == InitLockRva ? Probe::Ok : Probe::Differs;
        const auto used = exported("il2cpp_gc_get_used_size"), heap = exported("il2cpp_gc_get_heap_size");
        shadow.heap = !used || !heap ? Probe::Missing : used == GcUsedRva && heap == GcHeapRva ? Probe::Ok : Probe::Differs;
    }
    return shadow;
}
namespace {
// No C++ exception can leave this, so the structured guard below never unwinds one.
void Run(Shadow* result) noexcept {
    try { *result = ShadowCheck(); }
    catch (...) { result->samples += " [exception]"; }
}
}
bool TryShadowCheck(Shadow& result) {
    auto target = &result;
    __try { Run(target); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
std::string Describe(const Shadow& shadow) {
    return "total=" + std::to_string(shadow.total) + " byName=" + std::to_string(shadow.byName) +
        " bySignature=" + std::to_string(shadow.bySignature) + " generic=" + std::to_string(shadow.generic) +
        " missing=" + std::to_string(shadow.missing) + " ambiguous=" + std::to_string(shadow.ambiguous) +
        " wrongAddress=" + std::to_string(shadow.wrongAddress) + " signatureDiffers=" + std::to_string(shadow.signatureDiffers) +
        " fields=" + std::to_string(shadow.fields) + " fieldsMissing=" + std::to_string(shadow.fieldsMissing) +
        " fieldsMoved=" + std::to_string(shadow.fieldsMoved) + " sites=" + std::to_string(shadow.sites) +
        " sitesGeneric=" + std::to_string(shadow.sitesGeneric) + " sitesMissing=" + std::to_string(shadow.sitesMissing) +
        " sitesMoved=" + std::to_string(shadow.sitesMoved) + " init=" + Text(shadow.init) + " heap=" + Text(shadow.heap) +
        " statics=" + std::to_string(shadow.staticDiffers) + " fieldTypes=" + std::to_string(shadow.fieldTypeDiffers) + shadow.samples;
}
// ---- A client other than the pinned one ----
namespace {
struct Pair { uintptr_t pinned, live; };
constexpr size_t Gone = ~size_t{};
struct State {
    Translation translation;
    Image image;
    Exports exports;
    Tables tables;
    // Sorted by pinned address. Methods: those all of whose declarations resolve
    // to one place, and the callees found through their callers. Calls: the
    // sites that are calls, whose return address is five bytes further.
    std::vector<Pair> methods, sites, calls;
    // Sorted. Declared: every pinned address a declaration or a callee names;
    // plain: those with a declaration that is not generic. Shared: the bodies
    // now behind several pinned addresses.
    std::vector<uintptr_t> declared, plain, shared;
    std::vector<size_t> fields; // per FieldContracts line: the offset now, or Gone
    bool built = false;
    std::mutex mutex;
    // Generic bodies met through a method of an instantiated class (Native).
    std::vector<Pair> learned;
} state;
const Pair* Find(const std::vector<Pair>& table, uintptr_t pinned) {
    const auto found = std::lower_bound(table.begin(), table.end(), pinned, [](const Pair& pair, uintptr_t value) { return pair.pinned < value; });
    return found != table.end() && found->pinned == pinned ? &*found : nullptr;
}
uintptr_t Address(Method method) {
    const auto pointer = reinterpret_cast<uintptr_t>(*static_cast<void* const*>(method));
    return pointer > gameBase && pointer - gameBase < state.image.size ? pointer - gameBase : 0;
}
bool Static(Method method) { return StaticMethod(state.exports, method); }
// The declaration as it was: same parameters, same return, static or not, with code.
bool Unchanged(Method method, const MethodContract& contract) {
    return Address(method) && Static(method) == contract.isStatic && Signature(method) == contract.signature;
}
// The method a plain declaration names now; null when gone, changed or ambiguous.
Method Resolved(const MethodContract& contract, Adaptive* counts = nullptr) {
    const auto resolution = Resolve(contract);
    if (!resolution.method) {
        if (counts) ++(resolution.outcome == Outcome::Ambiguous ? counts->ambiguous : counts->gone);
        return nullptr;
    }
    if (!Unchanged(resolution.method, contract)) { if (counts) ++counts->changed; return nullptr; }
    return resolution.method;
}
std::string Hex(uintptr_t value) {
    char text[24];
    snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
    return text;
}
const char* LastName(const char* chain) {
    const auto cut = std::strrchr(chain, '+');
    return cut ? cut + 1 : chain;
}
// The class is the one the declaration names (its own name; the namespace and
// the declaring types led there on the pinned client).
bool Owned(Klass owner, const MethodContract& contract) {
    const auto name = owner ? api.class_get_name(owner) : nullptr;
    return name && !std::strcmp(name, LastName(contract.type));
}
// A name the game's build generated ("fxc", "bfva"): the kind another build may deal out again.
bool GeneratedName(const char* name) {
    const auto length = std::strlen(name);
    return length >= 2 && length <= 5 && std::all_of(name, name + length, [](char c) { return c >= 'a' && c <= 'z'; });
}
bool Generated(const MethodContract& contract) { return GeneratedName(contract.name) || GeneratedName(LastName(contract.type)); }
bool Listed(const std::vector<uintptr_t>& sorted, uintptr_t value) { return std::binary_search(sorted.begin(), sorted.end(), value); }
uintptr_t Live(uintptr_t pinned) {
    if (const auto site = Find(state.sites, pinned)) return site->live;
    if (const auto method = Find(state.methods, pinned)) return method->live;
    // A declared address that did not resolve is nothing else: neither the
    // address a call returns to, nor a body met through another class.
    if (Listed(state.plain, pinned)) return 0;
    if (!Listed(state.declared, pinned) && pinned >= 5) if (const auto call = Find(state.calls, pinned - 5)) return call->live + 5;
    std::lock_guard<std::mutex> guard(state.mutex);
    for (const auto& pair : state.learned) if (pair.pinned == pinned) return pair.live;
    return 0;
}
uintptr_t PinnedOf(uintptr_t live) {
    for (const auto& call : state.calls) if (call.live + 5 == live) return call.pinned + 5;
    for (const auto& site : state.sites) if (site.live == live) return site.pinned;
    return 0;
}
// A body met through a method of its class, for an address no plain
// declaration names (a generic body, an address too many share).
void Learn(uintptr_t pinned, uintptr_t live) {
    if (Listed(state.plain, pinned) || Find(state.methods, pinned)) return;
    std::lock_guard<std::mutex> guard(state.mutex);
    for (auto& pair : state.learned) {
        // Two instances of one pinned body now have their own: the address alone names neither.
        if (pair.pinned == pinned) { if (pair.live != live) pair.live = 0; return; }
    }
    if (state.learned.size() < 4096) state.learned.push_back({pinned, live});
}
void RequireBuilt() {
    if (!state.built) throw std::runtime_error("The game's declarations are not read yet");
}
Method FindByDeclaration(Klass klass, const char* name, int argc, uintptr_t rva) {
    RequireBuilt();
    struct Candidate { Method method; Klass owner; };
    std::vector<Candidate> candidates;
    unsigned parents = 0;
    for (auto current = klass; current; current = api.class_get_parent(current)) {
        if (++parents > 64) throw std::runtime_error("Invalid method inheritance depth");
        void* iterator = nullptr;
        for (unsigned count = 0; count < 16384; ++count) {
            const auto method = api.class_get_methods(current, &iterator);
            if (!method) break;
            const auto candidate = api.method_get_name(method);
            if (candidate && !std::strcmp(candidate, name) && api.method_get_param_count(method) == static_cast<uint32_t>(argc))
                candidates.push_back({method, current});
        }
    }
    const std::string where = std::string(api.class_get_name(klass)) + "." + name;
    if (candidates.empty()) throw std::runtime_error("Method gone from this version of the game: " + where);
    // The declarations the pinned address had under this name.
    std::vector<const MethodContract*> declared;
    bool plain = false;
    for (const auto& contract : state.tables.methods) {
        if (contract.rva != rva || contract.argc != argc || std::strcmp(contract.name, name)) continue;
        declared.push_back(&contract);
        plain |= !contract.generic;
    }
    // The method of the class its declaration names: an override that is gone
    // does not leave the method it overrode in its place. A generic one by its
    // class and name (its instance has its own parameters).
    if (!declared.empty()) std::erase_if(candidates, [&](const Candidate& candidate) {
        return std::none_of(declared.begin(), declared.end(), [&](const MethodContract* contract) {
            return Owned(candidate.owner, *contract) && (contract->generic ? !plain && Address(candidate.method) != 0 : Unchanged(candidate.method, *contract));
        });
    });
    // Without any declaration (an address too many share): the one method of
    // that name the class itself declares.
    else std::erase_if(candidates, [&](const Candidate& candidate) { return candidate.owner != klass || !Address(candidate.method); });
    if (candidates.empty()) throw std::runtime_error("Method changed in this version of the game: " + where);
    if (candidates.size() != 1) throw std::runtime_error("Method ambiguous in this version of the game: " + where);
    Learn(rva, Address(candidates.front().method));
    return candidates.front().method;
}
void* NativeByDeclaration(Method method, uintptr_t rva) {
    RequireBuilt();
    const auto live = Address(method);
    const auto name = api.method_get_name(method);
    if (!live || !name) throw std::runtime_error("Method without code in this version of the game");
    const auto argc = api.method_get_param_count(method);
    const auto owner = state.exports.methodClass(method);
    bool declared = false, matches = false;
    for (const auto& contract : state.tables.methods) {
        if (contract.rva != rva) continue;
        declared = true;
        if (static_cast<uint32_t>(contract.argc) != argc || std::strcmp(contract.name, name) || !Owned(owner, contract)) continue;
        if (contract.generic || Unchanged(method, contract)) { matches = true; break; }
    }
    // An address shared by too many declarations to list has none: the name alone found it.
    if (declared && !matches) throw std::runtime_error(std::string("Method changed in this version of the game: ") + name);
    Learn(rva, live);
    return reinterpret_cast<void*>(gameBase + live);
}
void* NativeAtByDeclaration(uintptr_t rva) {
    RequireBuilt();
    const auto live = Live(rva);
    if (!live) throw std::runtime_error("No declaration finds " + Hex(rva) + " in this version of the game");
    return reinterpret_cast<void*>(gameBase + live);
}
size_t FieldByDeclaration(const char* type, const char* field, size_t pinned, bool unboxed) {
    if (!state.built) return FieldSite::NotRead;
    const size_t header = unboxed ? 0x10 : 0;
    for (size_t i = 0; i < state.fields.size(); ++i) {
        const auto& contract = state.tables.fields[i];
        if (contract.offset != pinned + header || std::strcmp(contract.name, field) || std::strcmp(contract.owner, type)) continue;
        if (state.fields[i] == Gone || state.fields[i] < header)
            throw std::runtime_error(std::string("Field gone from this version of the game: ") + type + "." + field);
        return state.fields[i] - header;
    }
    // Every named offset has its line (the generator refuses any other): none is assumed.
    throw std::runtime_error(std::string("Field without a declaration: ") + type + "." + field);
}
void Sample(Adaptive& adaptive, const std::string& what) {
    if (adaptive.samples.size() <= 1400) adaptive.samples += " [" + what + "]";
}
std::string Name(const MethodContract& contract) {
    return std::string(contract.type) + "." + contract.name + "/" + std::to_string(contract.argc);
}
}
void EnterWith(const Image& image, const Exports& exports, const Tables& tables, const InitProbe& probe) {
    state.image = image;
    state.exports = exports;
    state.tables = tables;
    state.built = false;
    state.methods.clear(); state.sites.clear(); state.calls.clear(); state.fields.clear(); state.learned.clear();
    state.declared.clear(); state.plain.clear(); state.shared.clear();
    state.translation.initCount = probe.count;
    state.translation.initLock = probe.lock;
    state.translation.live = Live;
    state.translation.pinned = PinnedOf;
    state.translation.field = FieldByDeclaration;
    state.translation.findVerified = FindByDeclaration;
    state.translation.native = NativeByDeclaration;
    state.translation.nativeAt = NativeAtByDeclaration;
    translation = &state.translation;
}
void Leave() {
    translation = nullptr;
    state.built = false;
}
void Enter() {
    const auto image = LoadedImage(gameBase);
    if (!image.base) throw std::runtime_error("Game image unreadable");
    const auto loaded = reinterpret_cast<HMODULE>(gameBase);
    const auto exported = [&](const char* name) { return reinterpret_cast<uintptr_t>(GetProcAddress(loaded, name)); };
    const auto exports = LoadExports();
    const auto init = exported("il2cpp_init");
    if (!exports.methodFlags || !exports.fieldType || !exports.methodClass || !exports.fieldFlags || !init) throw std::runtime_error("Missing IL2CPP export for an unknown client");
    const auto probe = ProbeInit(image, init - gameBase);
    if (!probe.init || !probe.count || !probe.lock || probe.count + 4 > image.size || probe.lock + 4 > image.size)
        throw std::runtime_error("Runtime initialization not found in this version of the game");
    EnterWith(image, exports, {MethodContracts, FieldContracts, SiteContracts, CalleeContracts, Signatures, std::size(Signatures)}, probe);
}
Adaptive Build() {
    Adaptive adaptive;
    state.built = false;
    state.methods.clear(); state.sites.clear(); state.calls.clear(); state.fields.clear();
    state.declared.clear(); state.plain.clear(); state.shared.clear();
    struct Place { uintptr_t pinned, live; bool complete, split; };
    std::vector<Place> places;
    uintptr_t floor = ~uintptr_t{};
    for (const auto& contract : state.tables.methods) {
        ++adaptive.methods;
        state.declared.push_back(contract.rva);
        if (contract.generic) { ++adaptive.generic; continue; }
        state.plain.push_back(contract.rva);
        const bool generated = Generated(contract);
        if (generated) ++adaptive.generated;
        auto place = std::find_if(places.begin(), places.end(), [&](const Place& known) { return known.pinned == contract.rva; });
        if (place == places.end()) { places.push_back({contract.rva, 0, true, false}); place = places.end() - 1; }
        const auto method = Resolved(contract, &adaptive);
        if (!method) { place->complete = false; Sample(adaptive, Name(contract)); continue; }
        ++adaptive.resolved;
        if (generated) ++adaptive.generatedResolved;
        const auto live = Address(method);
        floor = std::min(floor, live);
        if (place->live && place->live != live) place->split = true;
        place->live = live;
    }
    const auto plain = adaptive.methods - adaptive.generic;
    // Names changed would leave a few found by chance: none is trusted then. The
    // engine's own names never change: the generated ones are also counted alone.
    if (!plain || adaptive.resolved * 10ull < plain * 9ull)
        throw std::runtime_error("Only " + std::to_string(adaptive.resolved) + " of " + std::to_string(plain) +
                                 " declarations found: this version of the game needs a port of the mod");
    if (adaptive.generated >= 20 && adaptive.generatedResolved * 10ull < adaptive.generated * 9ull)
        throw std::runtime_error("Only " + std::to_string(adaptive.generatedResolved) + " of " + std::to_string(adaptive.generated) +
                                 " generated names found: this version of the game needs a port of the mod");
    for (const auto& callee : state.tables.callees) state.declared.push_back(callee.rva);
    for (auto list : {&state.declared, &state.plain}) {
        std::sort(list->begin(), list->end());
        list->erase(std::unique(list->begin(), list->end()), list->end());
    }
    for (const auto& place : places) {
        if (place.split) { ++adaptive.split; continue; }
        if (!place.complete) continue;
        // Two bodies of the pinned client behind one now: a hook there would also
        // answer for the other method. Neither pinned address names it any more.
        const bool merged = std::any_of(places.begin(), places.end(), [&](const Place& other) {
            return other.pinned != place.pinned && !other.split && other.live == place.live;
        });
        if (merged) { ++adaptive.merged; state.shared.push_back(place.live); Sample(adaptive, "merged " + Hex(place.pinned)); continue; }
        state.methods.push_back({place.pinned, place.live});
    }
    std::sort(state.shared.begin(), state.shared.end());
    for (const auto& callee : state.tables.callees) {
        ++adaptive.callees;
        uintptr_t callers[std::size(callee.callers)]{};
        bool known = callee.count >= 2 && callee.count <= std::size(callee.callers);
        for (unsigned i = 0; known && i < callee.count; ++i) {
            const auto method = Resolved(callee.callers[i]);
            known = method != nullptr;
            if (known) callers[i] = Address(method);
        }
        const auto found = known ? CommonCallee(state.image, callers, callee.count, floor) : 0;
        if (!found) { Sample(adaptive, "callee " + Hex(callee.rva)); continue; }
        // The body of a declared method is not an undeclared one's.
        if (Listed(state.shared, found) || std::any_of(state.methods.begin(), state.methods.end(), [&](const Pair& pair) {
                return pair.live == found && pair.pinned != callee.rva; })) { Sample(adaptive, "callee " + Hex(callee.rva)); continue; }
        ++adaptive.calleesFound;
        std::erase_if(state.methods, [&](const Pair& pair) { return pair.pinned == callee.rva; });
        state.methods.push_back({callee.rva, found});
    }
    std::sort(state.methods.begin(), state.methods.end(), [](const Pair& a, const Pair& b) { return a.pinned < b.pinned; });
    for (const auto& site : state.tables.sites) {
        ++adaptive.sites;
        const auto name = std::string(site.inside.type) + "." + site.inside.name + ">" + site.reached.type + "." + site.reached.name;
        const auto inside = site.inside.generic ? nullptr : Resolved(site.inside);
        uintptr_t reached = 0;
        if (!site.reached.generic) { if (const auto method = Resolved(site.reached)) reached = Address(method); }
        else if (const auto callee = Find(state.methods, site.reached.rva)) reached = callee->live;
        unsigned hits = 0;
        const auto found = inside && reached ? FindBranch(state.image, Address(inside), site.opcode, reached, hits) : 0;
        if (hits != 1) { Sample(adaptive, "site " + name); continue; }
        ++adaptive.sitesFound;
        state.sites.push_back({site.rva, found});
        if (site.opcode == 0xE8) state.calls.push_back({site.rva, found});
    }
    for (auto table : {&state.sites, &state.calls})
        std::sort(table->begin(), table->end(), [](const Pair& a, const Pair& b) { return a.pinned < b.pinned; });
    for (const auto& contract : state.tables.fields) {
        if (!contract.name) break;
        ++adaptive.fields;
        const auto klass = DeclaredClass(contract.image, contract.space, contract.type);
        const auto field = klass ? api.class_get_field_from_name(klass, contract.name) : nullptr;
        // Another type in its place may have another size, a static one is in no object: as good as gone.
        if (!field || (state.exports.fieldFlags(field) & 0x10) || std::strcmp(TypeName(state.exports.fieldType(field)), contract.fieldType)) {
            ++adaptive.fieldsGone; state.fields.push_back(Gone);
            Sample(adaptive, std::string("field ") + contract.type + "." + contract.name);
            continue;
        }
        const auto offset = api.field_get_offset(field);
        if (offset != contract.offset) ++adaptive.fieldsMoved;
        state.fields.push_back(offset);
    }
    state.built = true;
    return adaptive;
}
namespace {
void RunBuild(Adaptive* result, std::string* error) noexcept {
    try { *result = Build(); }
    catch (const std::exception& failure) { try { *error = failure.what(); } catch (...) {} }
    catch (...) { try { *error = "unknown failure"; } catch (...) {} }
}
bool GuardedBuild(Adaptive* result, std::string* error) noexcept {
    __try { RunBuild(result, error); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
}
bool TryBuild(Adaptive& result, std::string& error) {
    error.clear();
    if (!GuardedBuild(&result, &error)) error = "fault while reading the game's declarations";
    if (!error.empty()) state.built = false;
    return error.empty();
}
std::string Describe(const Adaptive& adaptive) {
    return "methods=" + std::to_string(adaptive.methods) + " resolved=" + std::to_string(adaptive.resolved) +
        " generic=" + std::to_string(adaptive.generic) + " gone=" + std::to_string(adaptive.gone) +
        " changed=" + std::to_string(adaptive.changed) + " ambiguous=" + std::to_string(adaptive.ambiguous) +
        " split=" + std::to_string(adaptive.split) + " merged=" + std::to_string(adaptive.merged) +
        " generated=" + std::to_string(adaptive.generatedResolved) + "/" + std::to_string(adaptive.generated) +
        " fields=" + std::to_string(adaptive.fields) +
        " fieldsMoved=" + std::to_string(adaptive.fieldsMoved) + " fieldsGone=" + std::to_string(adaptive.fieldsGone) +
        " sites=" + std::to_string(adaptive.sitesFound) + "/" + std::to_string(adaptive.sites) +
        " callees=" + std::to_string(adaptive.calleesFound) + "/" + std::to_string(adaptive.callees) + adaptive.samples;
}
const char* GoneField(const char* prefix) {
    static std::string text;
    const auto length = std::strlen(prefix);
    for (size_t i = 0; i < state.fields.size(); ++i) {
        if (state.fields[i] != Gone) continue;
        // `sources` is a comma-separated list of paths under src/.
        for (const char* path = state.tables.fields[i].sources; path && *path;) {
            if (!std::strncmp(path, prefix, length)) {
                text = std::string(state.tables.fields[i].type) + "." + state.tables.fields[i].name;
                return text.c_str();
            }
            const auto next = std::strchr(path, ',');
            path = next ? next + 1 : nullptr;
        }
    }
    return nullptr;
}
void CheckHook(uintptr_t rva, const void* target) {
    const auto live = reinterpret_cast<uintptr_t>(target) - gameBase;
    if (!target || live >= state.image.size) throw std::runtime_error("Hook target outside the game");
    if (Listed(state.shared, live)) throw std::runtime_error("Hooked method " + Hex(rva) + " shares its body with another in this version of the game");
    // The size of the pinned body: its declarations all state the same.
    uint32_t pinnedSize = 0;
    bool known = false;
    for (const auto& contract : state.tables.methods) if (contract.rva == rva) { pinnedSize = contract.size; known = true; break; }
    for (const auto& callee : state.tables.callees) if (callee.rva == rva) { pinnedSize = callee.size; known = true; }
    const auto part = PartOf(state.image, live);
    const bool framed = part != NoPart && state.image.parts[part].begin == live && RootOf(state.image, part) == part;
    if (known && !pinnedSize) {
        // A leaf on the pinned client too: only the very same instructions.
        for (size_t i = 0; i < state.tables.guardCount; ++i) {
            const auto& signature = state.tables.guards[i];
            if (signature.rva == rva && live + signature.bytes.size() <= state.image.size &&
                !std::memcmp(state.image.base + live, signature.bytes.data(), signature.bytes.size())) return;
        }
        throw std::runtime_error("Hooked method " + Hex(rva) + " has another body in this version of the game");
    }
    const auto size = framed ? state.image.parts[part].end - state.image.parts[part].begin : 0u;
    if (!framed || size < 16 || size * 4ull < pinnedSize)
        throw std::runtime_error("Hooked method " + Hex(rva) + " is too small in this version of the game to be its own");
}
}
