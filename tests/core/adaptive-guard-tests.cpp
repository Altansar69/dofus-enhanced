#include "core/adaptive-guard.hpp"
#include <iostream>
#include <set>
#include <stdexcept>

// The record of the starts on a client read by declaration. Pure policy: no file.
namespace {
void Require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
}
int main() {
    try {
        using namespace AdaptiveGuard;
        const std::string client(64, 'a'), other(64, 'b');
        std::set<unsigned long> alive;
        const auto running = [&](const Start& start) { return alive.contains(start.pid); };
        const Start first{10, 1000}, second{11, 2000}, third{12, 3000}, fourth{13, 4000};
        Record record;
        Require(!Refused(record, client, running), "No record refuses nothing");

        // Several accounts started together: none is gone, none is counted.
        alive = {10, 11, 12, 13};
        for (const auto& start : {first, second, third}) record = Started(record, client, start);
        Require(record.client == client && record.starts.size() == 3 && Unfinished(record, client, running) == 0 &&
                !Refused(record, client, running), "Games still running are not unfinished starts");
        record = Started(record, client, fourth);
        Require(record.starts.size() == 4 && !Refused(record, client, running), "A fourth account starts with the others");

        // Three games gone before their minute: the next start is refused.
        alive = {13};
        Require(Unfinished(record, client, running) == 3 && Refused(record, client, running), "Three starts in a row that did not last refuse the next");
        Require(!Refused(record, other, running) && Unfinished(record, other, running) == 0, "Another client is not refused for this one's starts");
        Require(Started(record, other, first).starts == std::vector<Start>{first} && Started(record, other, first).client == other,
                "Another client starts its own record");

        // The one still running confirms: it leaves the record with the unfinished ones before it.
        alive = {13, 20};
        auto confirmed = Survived(Started(record, client, Start{20, 5000}), fourth, running);
        Require(confirmed.starts == std::vector<Start>{Start{20, 5000}} && !Refused(confirmed, client, running),
                "A start the game survived ends the row; a game still running stays recorded");
        alive = {};
        Require(Unfinished(confirmed, client, running) == 1, "That game closing early counts once");

        // An identifier reused by another process is another start; the same start is recorded once.
        record = Started(Started(Record{}, client, first), client, first);
        Require(record.starts.size() == 1, "A start is recorded once");
        record = Started(record, client, Start{10, 9999});
        Require(record.starts.size() == 2, "A reused process identifier is another start");
        for (unsigned long pid = 100; pid < 100 + Kept + 5; ++pid) record = Started(record, client, Start{pid, pid});
        Require(record.starts.size() == Kept && record.starts.back().pid == 100 + Kept + 4, "The record is bounded and keeps the newest");

        record = Started(Started(Record{}, client, first), client, second);
        const auto text = Format(record);
        Require(text == "client=" + client + "\nstart=10:1000\nstart=11:2000\n", "The record is one line per start");
        const auto read = Parse(text);
        Require(read.client == client && read.starts == record.starts, "A written record reads back");
        Require(Parse("client=" + client + "\r\nstart=10:1000\r\n").starts == std::vector<Start>{first}, "Line endings of either kind");
        Require(Parse("client=" + client + "\n").starts.empty() && Parse("client=" + client + "\n").client == client, "A record without starts");
        for (const std::string broken : {std::string(), std::string("start=10:1000\n"), "client=" + client.substr(1) + "\nstart=10:1000\n",
                 "client=" + std::string(64, 'G') + "\n", "client=" + client + "\nstart=10\n", "client=" + client + "\nstart=0:1000\n",
                 "client=" + client + "\nstart=10:1000x\n", "client=" + client + "\nstart=-1:1000\n", "client=" + client + "\nunfinished=3\n",
                 "xclient=" + client + "\nstart=10:1000\n"}) {
            const auto parsed = Parse(broken);
            Require(parsed.client.empty() && parsed.starts.empty() && !Refused(parsed, client, running), "A damaged record is no record");
        }
        std::cout << "PASS: three starts in a row whose game is gone before its minute refuse the next on that client only; games still running "
                     "are not counted; a confirmed start ends the row; a damaged record refuses nothing.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n'; return 1;
    }
}
