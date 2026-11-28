#include "core/compat.hpp"
#include <cstring>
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
        " sitesMoved=" + std::to_string(shadow.sitesMoved) + " init=" + Text(shadow.init) + " heap=" + Text(shadow.heap) + shadow.samples;
}
}
