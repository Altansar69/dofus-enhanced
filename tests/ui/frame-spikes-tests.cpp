#include "ui/frame-spikes.hpp"
#include <iostream>
#include <stdexcept>

// The policy of the long-frame log: what a spike is and what it is put down to. No game, no clock.
namespace {
void Require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
}
int main() {
    try {
        using namespace frameSpikes;
        Require(!Spike(39.9, 6) && Spike(40, 6) && !Spike(45, 20) && Spike(50, 20) && Spike(120, 0), "A spike is long and much longer than usual");
        double usual = 0;
        usual = Usual(usual, 8);
        Require(usual == 8, "The first frame is the usual one");
        for (int i = 0; i < 400; ++i) usual = Usual(usual, 6);
        Require(usual > 5.99 && usual < 6.01, "The usual length follows the frames");
        Require(Usual(usual, 200) == usual, "A spike is not usual");
        Require(Usual(usual, 12) > usual, "A slower frame that is no spike counts");

        Frame frame; frame.ms = 100; frame.running = 0.95;
        Require(Classify(frame) == Cause::Game, "A main thread that computed all along: the game's own work");
        frame.running = 0.2;
        Require(Classify(frame) == Cause::Waiting, "A main thread that mostly did not run was waiting");
        frame.running = -1;
        Require(Classify(frame) == Cause::Game, "An unknown share is not called waiting");
        frame.running = 0.2; frame.read = 2 << 20;
        Require(Classify(frame) == Cause::Loading, "Reading from disk comes before waiting");
        frame.read = 0; frame.faults = 6000;
        Require(Classify(frame) == Cause::Loading, "Many page faults are loading too");
        frame.map = true;
        Require(Classify(frame) == Cause::MapChange, "A map change comes before loading");
        frame.heap = -(5ll << 20);
        Require(Classify(frame) == Cause::Collector, "A heap that dropped is a collection, whatever else happened");
        frame.heap = 5ll << 20;
        Require(Classify(frame) == Cause::MapChange, "A heap that grew is no collection");

        Frame logged; logged.ms = 132.46; logged.running = 0.184; logged.heap = -(12ll << 20); logged.faults = 1200; logged.read = 3 << 19; logged.combat = true;
        Require(Line(logged, 6.94) == "FRAME_SPIKE cause=collector ms=132.5 usual=6.9 running=18% heapMb=-12.0 faults=1200 readMb=1.5 map=0 combat=1",
                "A spike is one line");
        logged.running = -1;
        Require(Line(logged, 6.94).find(" running=? ") != std::string::npos, "An unknown share is written as unknown");

        Tally tally; tally.frames = 9000; tally.usual = 6.9;
        Require(tally.Summary(5) == "FRAME_SPIKES minutes=5.0 frames=9000 usualMs=6.9 allocMb=0.0 glowMb=0.0 spikes=0", "A period without spikes");
        tally.allocated = 25ll << 20; tally.glow = 3 << 19;
        tally.Add(logged);
        Frame wait; wait.ms = 60; wait.running = 0.1; tally.Add(wait); wait.ms = 90; tally.Add(wait);
        Require(tally.Spikes() == 3 && tally.Summary(5) == "FRAME_SPIKES minutes=5.0 frames=9000 usualMs=6.9 allocMb=25.0 glowMb=1.5 spikes=3 collector=1(132ms,max132) waiting=2(150ms,max90)",
                "A period counts its spikes per cause, with their total and longest");
        std::cout << "PASS: a long frame is a spike only when much longer than usual; it is put down to the collector, a map change, loading, waiting or the game, in that order.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n'; return 1;
    }
}
