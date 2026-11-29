// One feature's installation (feature-install.hpp), offline: a feature that
// throws loses the hooks it prepared and nothing else, and the features around
// it keep theirs.
#include "core/feature-install.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int a, b, c, d, trampoline;
void* originalA = nullptr; void* originalB = nullptr; void* originalC = nullptr;

void FailureUndoesOnlyItsOwnHooks() {
    PreparedHooks prepared;
    std::vector<void*> removed;
    std::string reason;
    const auto remove = [&](void* target) { removed.push_back(target); };
    const auto failed = [&](const char* what) { reason = what; };
    Check(prepared.InstallAlone([&] { prepared.Add(&a, &originalA); originalA = &trampoline; }, remove, failed),
        "A feature that installs reports success");
    Check(!prepared.InstallAlone([&] {
        prepared.Add(&b, &originalB); originalB = &trampoline;
        prepared.Add(&c, nullptr);
        prepared.Add(&d, &originalC); originalC = &trampoline;
        throw std::runtime_error("Missing method: Type.name");
    }, remove, failed), "A feature that throws reports failure");
    Check(reason == "Missing method: Type.name", "The reason reaches the log");
    Check(removed == std::vector<void*>{&d, &c, &b}, "Its hooks are removed, last first");
    Check(!originalB && !originalC, "No pointer keeps the address of a removed trampoline");
    Check(prepared.hooks.size() == 1 && prepared.hooks[0].target == &a && originalA == &trampoline,
        "The feature installed before keeps its hook");
    removed.clear(); reason.clear();
    Check(prepared.InstallAlone([&] { prepared.Add(&b, &originalB); originalB = &trampoline; }, remove, failed),
        "The feature after it installs");
    Check(removed.empty() && reason.empty() && prepared.hooks.size() == 2 && prepared.hooks[1].target == &b,
        "Nothing is undone for it, and a target freed by the failure can be hooked again");
}
void FailureBeforeAnyHook() {
    PreparedHooks prepared;
    int removals = 0, failures = 0;
    Check(!prepared.InstallAlone([] { throw std::runtime_error("Missing class"); },
        [&](void*) { ++removals; }, [&](const char*) { ++failures; }), "A failure before any hook is still a failure");
    Check(removals == 0 && failures == 1 && prepared.hooks.empty(), "With nothing to undo");
}
}

int main() {
    try {
        FailureUndoesOnlyItsOwnHooks();
        FailureBeforeAnyHook();
        std::cout << "FEATURE_INSTALL_TESTS_OK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FEATURE_INSTALL_TESTS_FAILED " << error.what() << "\n";
        return 1;
    }
}
