#pragma once
#include "core/contracts.hpp"
#include "core/runtime.hpp"
#include <span>
#include <string>
struct NativeSignature;

// Resolution of the game's methods by their managed declaration (class, name,
// arity, signature) instead of their pinned address. On the pinned client it
// runs as a shadow check: nothing the module hooks or calls depends on it, it
// measures whether a declaration alone finds the address the guards pin. On any
// other client it is how the module reads the game (Enter, Build).
namespace compat {
enum class Outcome { ByName, BySignature, Missing, Ambiguous };
struct Resolution {
    managed::Method method = nullptr;
    Outcome outcome = Outcome::Missing;
};
// Return(Parameters) in run-time class names, as contracts.hpp writes it.
std::string Signature(managed::Method method);
// The one method of the declared class with this name and arity; several
// overloads are told apart by their signature. Never throws.
Resolution Resolve(const MethodContract& contract);
// A loaded image read as bytes, with the function table of its exception directory.
struct FunctionPart { uint32_t begin, end, unwind; };
struct Image {
    const unsigned char* base = nullptr;
    size_t size = 0;
    const FunctionPart* parts = nullptr;
    size_t count = 0;
};
// The image mapped at `base`; empty when its headers are not a 64-bit image's.
Image LoadedImage(uintptr_t base);
// In the function that starts at `start` (every part chained to it), the
// `opcode rel32` instructions that reach `target`: their number, and the
// address of the first. Addresses are relative to the image.
uintptr_t FindBranch(const Image& image, uintptr_t start, unsigned char opcode, uintptr_t target, unsigned& hits);
// The runtime's initialization function, its counter and its lock, from the
// il2cpp_init export alone; 0 for what is not found exactly once.
struct InitProbe { uintptr_t init = 0, count = 0, lock = 0; };
InitProbe ProbeInit(const Image& image, uintptr_t il2cppInit);
enum class Probe { Missing, Differs, Ok };
struct Shadow {
    unsigned total = 0, generic = 0, byName = 0, bySignature = 0, missing = 0, ambiguous = 0;
    unsigned wrongAddress = 0, signatureDiffers = 0;
    // What another client's resolution also compares: static or not, the type of each field.
    unsigned staticDiffers = 0, fieldTypeDiffers = 0;
    // Named field offsets: declared in their class at the offset the sources read.
    unsigned fields = 0, fieldsMissing = 0, fieldsMoved = 0;
    // Addresses inside a method: found again as the only branch of the method
    // that contains them to the method they reach. A generic one has no
    // declaration to resolve.
    unsigned sites = 0, sitesGeneric = 0, sitesMissing = 0, sitesMoved = 0;
    // What the wait for the runtime's initialization reads, and the heap counters' exports.
    Probe init = Probe::Missing, heap = Probe::Missing;
    std::string samples; // the first differences, for module.log
};
// The only function at or above `floor` that each of the `count` functions
// starting at `callers` calls directly exactly once; 0 unless there is one.
uintptr_t CommonCallee(const Image& image, const uintptr_t* callers, size_t count, uintptr_t floor);
Shadow ShadowCheck();
// ShadowCheck behind a structured-exception guard: false when it faulted.
bool TryShadowCheck(Shadow& result);
std::string Describe(const Shadow& shadow);

// A client other than the pinned one. The pinned addresses and offsets of the
// sources stay their names for the game's code and fields; what they are now
// comes from the declarations (contracts.hpp) resolved in the running game.
// What a declaration no longer resolves, or resolves with another signature,
// has no address: the feature that asks for it does not install.
struct Adaptive {
    unsigned methods = 0, resolved = 0, gone = 0, changed = 0, ambiguous = 0, generic = 0, split = 0;
    // Two pinned bodies that are one now: neither address names it any more.
    unsigned merged = 0;
    // The declarations with generated names ("fxc", "bfva"), and those of them found.
    unsigned generated = 0, generatedResolved = 0;
    unsigned fields = 0, fieldsMoved = 0, fieldsGone = 0;
    unsigned sites = 0, sitesFound = 0, callees = 0, calleesFound = 0;
    std::string samples; // the first that did not resolve, for module.log
};
// Before the runtime is initialized: switches the module to the translation
// (managed::translation) and derives what the wait for initialization reads.
// Throws when the loaded image does not give them exactly.
void Enter();
// What Enter reads in the game, for the offline tests to stand in for: the
// declarations (contracts.hpp, and the guards' bytes of signatures.hpp), two
// exports the pinned client's guards never needed, the image.
struct Tables {
    std::span<const MethodContract> methods;
    std::span<const FieldContract> fields; // an entry without a name ends them
    std::span<const SiteContract> sites;
    std::span<const CalleeContract> callees;
    const NativeSignature* guards = nullptr;
    size_t guardCount = 0;
};
struct Exports {
    uint32_t (*methodFlags)(managed::Method, uint32_t*) = nullptr;
    const void* (*fieldType)(void*) = nullptr;
    managed::Klass (*methodClass)(managed::Method) = nullptr;
    int (*fieldFlags)(void*) = nullptr;
};
void EnterWith(const Image& image, const Exports& exports, const Tables& tables, const InitProbe& probe);
// Back to the pinned client's reading (the tests).
void Leave();
// Once attached to the runtime: resolves every declaration. Throws when fewer
// than nine in ten resolve, of all or of those with generated names alone, for
// the names to be trusted (a client whose names were changed).
Adaptive Build();
// Build behind a structured-exception guard: false when it faulted or threw,
// `error` then says why.
bool TryBuild(Adaptive& result, std::string& error);
std::string Describe(const Adaptive& adaptive);
// "type.field" of the first field a source under `prefix` ("maps/",
// "ui/perf-overlay") reads and the game no longer declares; null when none.
const char* GoneField(const char* prefix);
// Throws unless `target`, the address now of the pinned `rva`, can be hooked as
// on the pinned client: a body with its own frame of a comparable size (one
// emptied by an update is shared with every other empty method), or the very
// bytes of the pinned leaf.
void CheckHook(uintptr_t rva, const void* target);
}
