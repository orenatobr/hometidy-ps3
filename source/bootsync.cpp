#include "bootsync.h"

#include <cstdio>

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
        ntp::Clock clock;
        const ntp::SyncResult s = ntp::syncOnce(net, rawUnixMs, random, clock);
        if (s.ok) {
            r.synced = true;
            r.offsetMs = s.offsetMs;
            char b[160];
            std::snprintf(b, sizeof b, "boot: %s answered, the console clock is %+lld ms off (round %d)", ntp::servers()[std::size_t(s.server)].c_str(), -s.offsetMs,
                          r.rounds);
            say(b);
            const long long off = s.offsetMs < 0 ? -s.offsetMs : s.offsetMs;
            if (force || off >= kMinOffsetMs) {
                if (setClock(clock.utcMs(rawUnixMs()))) r.set = true;
                else r.setFailed = true;
                say(r.set ? "boot: console clock set" : "boot: the system refused to set the console clock");
            } else {
                say("boot: close enough, the console clock is left alone");
            }
            return r;
        }
        say("boot: no server answered yet");
        if (tickMs() - start >= kDeadlineMs) {
            say("boot: gave up, no network or no answer in time");
            return r;
        }
        sleepMs(kRetryMs);
    }
}

}  // namespace bootsync
