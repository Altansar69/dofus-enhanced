#pragma once
#include "core/common.hpp"
#include <atomic>
#include <initializer_list>
#include <stdexcept>
#include <cstdint>

namespace managed {
using Obj = void*;
using Klass = void*;
using Method = const void*;
// Unity 6000.3 uses pointer-sized GC handles, not the uint32_t IDs of older APIs.
using GCHandle = uintptr_t;
static_assert(sizeof(GCHandle) == 8, "This module targets Windows x64 only");
struct Api {
    void* (*domain_get)();
    void* (*thread_attach)(void*);
    void (*thread_detach)(void*);
    const void** (*domain_get_assemblies)(void*, size_t*);
    void* (*assembly_get_image)(const void*);
    const char* (*image_get_name)(void*);
    Klass (*class_from_name)(void*, const char*, const char*);
    Klass (*class_get_parent)(Klass);
    const char* (*class_get_name)(Klass);
    Klass (*class_get_nested_types)(Klass, void**);
    Method (*class_get_method_from_name)(Klass, const char*, int);
    Method (*class_get_methods)(Klass, void**);
    const void* (*class_get_type)(Klass);
    Klass (*class_from_type)(const void*);
    bool (*class_is_assignable_from)(Klass, Klass);
    bool (*class_is_valuetype)(Klass);
    const void* (*method_get_param)(Method, uint32_t);
    const char* (*method_get_name)(Method);
    uint32_t (*method_get_param_count)(Method);
    const void* (*method_get_return_type)(Method);
    Obj (*type_get_object)(const void*);
    Klass (*object_get_class)(Obj);
    Obj (*object_new)(Klass);
    void* (*object_unbox)(Obj);
    Obj (*runtime_invoke)(Method, Obj, void**, Obj*);
    Obj (*string_new)(const char*);
    int32_t (*string_length)(Obj);
    const wchar_t* (*string_chars)(Obj);
    GCHandle (*gchandle_new)(Obj, bool);
    Obj (*gchandle_get_target)(GCHandle);
    void (*gchandle_free)(GCHandle);
    void (*format_exception)(Obj, char*, int);
    void* (*class_get_field_from_name)(Klass, const char*);
    size_t (*field_get_offset)(void*);
    void (*field_get_value)(Obj, void*, void*);
    Obj (*field_get_value_object)(void*, Obj);
    void (*field_static_get_value)(void*, void*);
    void (*gc_wbarrier_set_field)(Obj, void**, Obj);
    void Load(HMODULE game);
    void WaitForInitialization() const;
    Klass Class(const char* image, const char* space, const char* name) const;
    Klass NestedClass(Klass declaringClass, const char* name) const;
    Method Find(Klass klass, const char* name, int argc) const;
    Method FindVerified(Klass klass, const char* name, int argc, uintptr_t expectedRva) const;
    Obj Invoke(Method method, Obj self, std::initializer_list<void*> args = {}) const;
    Obj Call(Obj self, const char* name, std::initializer_list<void*> args = {}) const;
    Obj New(Klass klass, std::initializer_list<void*> args = {}) const;
    Obj Field(Obj self, const char* name) const;
    // Field metadata of a class or one of its parents, resolved once.
    void* FieldInfo(Klass klass, const char* name) const;
    Obj StaticField(Klass klass, const char* name) const;
    void* FieldAddress(Obj self, const char* name) const;
    std::string String(Obj self) const;
    template<class T> T Value(Obj box) const {
        if (!box) throw std::runtime_error("Expected a boxed value");
        return *static_cast<T*>(object_unbox(box));
    }
    void* Native(Method method, uintptr_t expectedRva) const;
    void* NativeAt(uintptr_t expectedRva) const;
    void SelfTest() const;
};
extern Api api;
extern uintptr_t gameBase;
// Null on the pinned client (and in the offline tests): every address and offset
// is the one the sources write, checked by its guard. On any other client the
// module reads the game through this (core/compat.cpp): the same declarations,
// found by name in the running game.
struct Translation {
    // What the wait for the runtime's initialization reads.
    uintptr_t initCount = 0, initLock = 0;
    // A pinned address of the game's code (a method, an instruction the sources
    // name inside one, the address it returns to) as it is now, and back; 0 when
    // nothing resolves it.
    uintptr_t (*live)(uintptr_t pinnedRva) = nullptr;
    uintptr_t (*pinned)(uintptr_t liveRva) = nullptr;
    // A named field's offset now; FieldSite::NotRead before the declarations are
    // read; throws when the game no longer declares the field.
    size_t (*field)(const char* type, const char* field, size_t pinned, bool unboxed) = nullptr;
    Method (*findVerified)(Klass klass, const char* name, int argc, uintptr_t pinnedRva) = nullptr;
    void* (*native)(Method method, uintptr_t pinnedRva) = nullptr;
    void* (*nativeAt)(uintptr_t pinnedRva) = nullptr;
};
inline const Translation* translation = nullptr;
// False until the module has chosen how it reads this client: nothing read
// before is kept.
inline bool translationChosen = false;
// The address now of code the sources name by its pinned address; 0 when unknown
// (never a caller's address).
inline uintptr_t CodeAt(uintptr_t pinnedRva) {
    if (!translation) return gameBase + pinnedRva;
    const auto live = translation->live(pinnedRva);
    return live ? gameBase + live : 0;
}
// The pinned address of code met at run time (the caller of a hooked method);
// 0 when it is none the sources name.
inline uintptr_t PinnedRva(uintptr_t address) {
    return translation ? translation->pinned(address - gameBase) : address - gameBase;
}
struct Ref {
    GCHandle handle = 0;
    Ref() = default;
    explicit Ref(Obj obj) { reset(obj); }
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    Ref(Ref&& other) noexcept : handle(other.handle) { other.handle = 0; }
    Ref& operator=(Ref&& other) noexcept { if (this != &other) { reset(); handle = other.handle; other.handle = 0; } return *this; }
    ~Ref() { reset(); }
    Obj get() const { return handle ? api.gchandle_get_target(handle) : nullptr; }
    void reset(Obj obj = nullptr) {
        auto next = obj ? api.gchandle_new(obj, false) : 0;
        if (obj && !next) throw std::runtime_error("Cannot create managed GC reference");
        if (handle) api.gchandle_free(handle);
        handle = next;
    }
};
// A raw field offset, named after its managed declaration: the declaring type
// as the game declares it ("fxc", "Core.UILogic.Inventory.Inventory",
// "xq+xm"; "Assembly.dll:Type" when two assemblies declare the name) and the
// field. They compile to the offset alone; the release checks read them and
// compare each with the declarations of the pinned client.
// On the pinned client they give the offset alone. On another one, the offset the
// running game declares for that field, read once per place that names it.
struct FieldSite {
    static constexpr size_t NotRead = ~size_t{};
    const char* type; const char* field; size_t pinned; bool unboxed;
    std::atomic<size_t> live{NotRead};
    size_t Get() {
        auto value = live.load(std::memory_order_relaxed);
        if (value != NotRead) return value;
        if (!translationChosen) return pinned;
        if (!translation) value = pinned;
        else if ((value = translation->field(type, field, pinned, unboxed)) == NotRead) return pinned;
        live.store(value, std::memory_order_relaxed);
        return value;
    }
};
#define FieldAt(type, field, offset) \
    ([]() -> size_t { static ::managed::FieldSite site{type, field, offset, false}; return site.Get(); }())
// Inside an unboxed value (a struct read through a pointer to its first
// field): the declared offset less the 0x10 object header.
#define UnboxedFieldAt(type, field, offset) \
    ([]() -> size_t { static ::managed::FieldSite site{type, field, offset, true}; return site.Get(); }())
// A field of a generic type (List`1, Dictionary`2...): laid out per instance,
// so only its name is checked.
constexpr size_t GenericFieldAt(const char*, const char*, size_t offset) { return offset; }
// Managed arrays: element count, then the elements.
inline constexpr size_t ArrayLengthAt = 0x18, ArrayItemsAt = 0x20;
template<class T> T Read(Obj obj, size_t offset) {
    if (!obj) throw std::runtime_error("Null managed field owner");
    return *reinterpret_cast<T*>(static_cast<char*>(obj) + offset);
}
}

void Log(const std::string& text);
