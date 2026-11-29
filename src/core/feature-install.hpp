#pragma once
#include <exception>
#include <vector>

// The hooks prepared so far, in order. A feature whose installation throws gets
// its own removed before any is enabled: the game keeps its code for them, and
// the other features install as if that one had never begun.
struct PreparedHooks {
    struct Hook { void* target; void** original; };
    std::vector<Hook> hooks;
    void Add(void* target, void** original) { hooks.push_back({target, original}); }
    // Undoes what was prepared after the first `kept`, last first. The trampoline
    // behind `original` is gone with the hook: null rather than a stale address.
    template <typename Remove> void Rollback(size_t kept, Remove remove) {
        while (hooks.size() > kept) {
            remove(hooks.back().target);
            if (hooks.back().original) *hooks.back().original = nullptr;
            hooks.pop_back();
        }
    }
    // False when `install` threw: its hooks are undone and `failed` got the reason.
    template <typename Install, typename Remove, typename Failed>
    bool InstallAlone(Install install, Remove remove, Failed failed) {
        const auto kept = hooks.size();
        try { install(); return true; }
        catch (const std::exception& error) {
            Rollback(kept, remove);
            failed(error.what());
            return false;
        }
    }
};
