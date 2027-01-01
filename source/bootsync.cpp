#include "bootsync.h"

#include <cstdio>
#include <vector>

#include "fsx.h"

namespace bootsync {
namespace {
constexpr int kRetryMs = 3000;          // between rounds while the network comes up
constexpr long long kJustBootedS = 600;  // a boot run is started within minutes of power-on
}  // namespace

Wanted wanted(const std::string& flagPath, long long uptimeSeconds, bool* force) {
    std::string text;
    if (!fsx::readFile(flagPath, text)) return Wanted::No;
    fsx::removeFile(flagPath);  // taken: the next start is a normal one whatever happens below
    const bool forced = text.compare(0, 5, "force") == 0;
    if (force) *force = forced;
    return forced || uptimeSeconds <= kJustBootedS ? Wanted::Yes : Wanted::Stale;
}

Result run(ntp::Transport& net, const std::function<long long()>& rawUnixMs, const std::function<std::uint64_t()>& random,
           const std::function<long long()>& tickMs, const std::function<bool(long long)>& setClock, const std::function<void(int)>& sleepMs,
           const std::function<void(const std::string&)>& log, bool force) {
    const auto say = [&](const std::string& line) {
        if (log) log(line);
    };
    Result r;
    const long long start = tickMs();
    while (true) {
        ++r.rounds;
        // Ask each server on its own; stop at the first two that agree.
        struct Answer {
            std::size_t server;
            long long offsetMs;
        };
        std::vector<Answer> answers;
        const auto& hosts = ntp::servers();
        for (std::size_t i = 0; i < hosts.size(); ++i) {
            ntp::Clock scratch;
            const ntp::SyncResult s = ntp::syncOnce(net, rawUnixMs, random, scratch, {hosts[i]});
            if (!s.ok) continue;
            r.synced = true;
            char b[160];
            std::snprintf(b, sizeof b, "boot: %s answered, the console clock is %+lld ms off (round %d)", hosts[i].c_str(), -s.offsetMs, r.rounds);
            say(b);
            for (const Answer& other : answers) {
                const long long gap = other.offsetMs > s.offsetMs ? other.offsetMs - s.offsetMs : s.offsetMs - other.offsetMs;
                if (gap > kAgreeMs) continue;
                // two servers agree
                r.unconfirmed = false;
                r.offsetMs = (other.offsetMs + s.offsetMs) / 2;
                const long long utc = rawUnixMs() + r.offsetMs;
                const long long off = r.offsetMs < 0 ? -r.offsetMs : r.offsetMs;
                if (utc < kEarliestMs || utc >= kLatestMs) {
                    r.implausible = true;
                    say("boot: the servers agree on a time outside the plausible window, the console clock is left alone");
                } else if (force || off >= kMinOffsetMs) {
                    if (setClock(utc)) r.set = true;
                    else r.setFailed = true;
                    say(r.set ? "boot: console clock set" : "boot: the system refused to set the console clock");
                } else {
                    say("boot: close enough, the console clock is left alone");
                }
                return r;
            }
            answers.push_back({i, s.offsetMs});
        }
        r.unconfirmed = !answers.empty();
        say(answers.empty() ? "boot: no server answered yet" : "boot: no two servers agree yet");
        if (tickMs() - start >= kDeadlineMs) {
            say(r.unconfirmed ? "boot: gave up, the answer was not confirmed by a second server (the clock is left alone)"
                              : "boot: gave up, no network or no answer in time");
            return r;
        }
        sleepMs(kRetryMs);
    }
}

}  // namespace bootsync
