#include "loader/autoload-policy.hpp"
#include "core/early-start.hpp"
#include <iostream>
#include <stdexcept>

int main() {
    try {
        using D = AutoLoadPolicy::Decision;
        auto check = [](bool value, const char* message) { if (!value) throw std::runtime_error(message); };
        AutoLoadPolicy policy(100);
        check(policy.Observe(5, 99, 0, true, true, true) == D::Ignore, "Existing client must be ignored");
        check(policy.Observe(5, 100, 60000, true, true, true) == D::Ignore, "Cutoff identity must remain ignored");
        check(policy.Observe(5, 101, 60000, true, true, true) == D::Wait, "Reused PID/new identity needs grace");
        check(policy.Observe(5, 101, 84999, true, true, true) == D::Wait, "Grace must not end early");
        check(policy.Observe(5, 101, 85000, true, false, true) == D::Wait, "Missing modules must prevent load");
        check(policy.Observe(5, 101, 85000, true, true, false) == D::Disabled, "Disabled watcher must not load");
        check(policy.Observe(5, 101, 85000, false, true, true) == D::Ignore, "Exited process must not load");
        check(policy.Observe(5, 101, 85000, true, true, true) == D::Attempt, "Ready new identity should load once");
        check(policy.Observe(5, 101, 86000, true, true, true) == D::Ignore, "Attempt must never repeat after failure");
        check(policy.Observe(5, 102, 90000, true, true, true) == D::Wait, "Second PID reuse must have separate state");
        check(policy.Observe(5, 102, 115000, true, true, true) == D::Attempt, "New process may load once");
        check(policy.Observe(6, 103, 0, true, false, true) == D::Wait, "Pending process should wait");
        check(policy.Observe(6, 103, 180000, true, true, true) == D::Expired, "Deadline must prevent late load");
        check(policy.Observe(6, 103, 181000, true, true, true) == D::Ignore, "Expired process must not retry");
        constexpr auto Short = AutoLoadPolicy::ShortGraceMs;
        check(policy.Observe(7, 105, 200000, true, false, true) == D::Wait, "A new process is first prepared");
        check(policy.Observe(7, 105, 204999, true, true, true, Short) == D::Wait, "The short grace is a grace");
        check(policy.Observe(7, 105, 205000, true, false, true, Short) == D::Wait, "It needs the game's modules too");
        check(policy.Observe(7, 105, 205000, true, true, true, Short) == D::Attempt, "Then loads, early");
        check(policy.Observe(7, 105, 225000, true, true, true) == D::Ignore, "And never again at the long grace");
        check(!EarlyStart::MustWait(25000, false) && EarlyStart::MustWait(24999, false), "A game as old as before never waits");
        check(!EarlyStart::MustWait(6000, true) && EarlyStart::MustWait(0, false), "A young one waits for its world");
        check(EarlyStart::PumpErrorLimit(true, false) == 50 && EarlyStart::PumpErrorLimit(true, true) == 3 &&
            EarlyStart::PumpErrorLimit(false, false) == 3, "Only an early start not yet confirmed is given time");
        check(EarlyStart::SettledMs == AutoLoadPolicy::GraceMs, "Never later than the releases before it");
        ClientSight sight;
        using Pids = std::vector<uint32_t>;
        check(sight.ListDue(0) && sight.Clients({}).empty(), "The first look lists the processes");
        sight.Listed(1000, {7, 8});
        check(!sight.ListDue(10999) && sight.ListDue(11000), "Then one list every ten seconds");
        check(sight.Clients({9, 8, 9}) == Pids{9, 8, 7}, "Windows are seen at once, each process once, listed ones kept");
        sight.Listed(11000, {});
        check(sight.Clients({}).empty() && sight.Clients({9}) == Pids{9}, "A new list replaces the former");
        check(policy.Observe(0, 104, 0, true, true, true) == D::Ignore, "Invalid identity must not load");
        std::cout << "PASS: baseline, grace, readiness, disable, exit, PID reuse, deadline, one attempt\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
