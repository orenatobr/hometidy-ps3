// The boot run: one NTP sync that sets the console clock, with no screen.
//
// A system plugin would be the way to keep a clock right from boot, but it needs the Sony SDK. What this app can do is
// be started at boot by webMAN MOD (`/dev_hdd0/boot_init.txt`, see the README): the script drops a flag file and opens
// the app, which sees the flag, syncs once, sets the console clock and quits back to the XMB in a few seconds.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "ntp.h"

namespace bootsync {

enum class Wanted {
    No,     ///< No flag: a normal start.
    Yes,    ///< The flag was there (it is removed) and the console booted a short while ago.
    Stale,  ///< The flag was there (it is removed) but the console has been up for long: a leftover, start normally.
};

/// Looks for the flag file and removes it.
///
/// A flag whose text starts with "force" is a test run: it is honoured whatever the uptime, and the clock is set even
/// when it is already right (to the NTP time, so nothing gets worse), which shows that the system accepts the call.
///
/// Args:
///     flagPath: The flag the boot script creates.
///     uptimeSeconds: Seconds since the console booted.
///     force: Receives whether the flag asked for a forced run.
Wanted wanted(const std::string& flagPath, long long uptimeSeconds, bool* force = nullptr);

/// The most a boot run takes before it gives up, and the smallest clock error it corrects.
constexpr int kDeadlineMs = 30000;
constexpr long long kMinOffsetMs = 1000;

/// NTP is not authenticated, so the console clock is only written when two different servers agree within this.
constexpr long long kAgreeMs = 2000;

/// The clock is never set outside this window (unix ms): 2027-01-01, the first release that writes the clock, up to
/// 2070-01-01. An answer outside it is refused even when two servers agree.
constexpr long long kEarliestMs = 1798761600000LL;
constexpr long long kLatestMs = 3155760000000LL;

struct Result {
    bool synced = false;      ///< A server answered.
    bool set = false;         ///< The console clock was changed.
    bool unconfirmed = false; ///< Servers answered but no two agreed: nothing was written.
    bool implausible = false; ///< Two servers agreed on a time outside the window: nothing was written.
    bool setFailed = false;   ///< It needed changing and the system refused.
    long long offsetMs = 0;
    int rounds = 0;
};

/// Asks the servers one by one until two of them agree within kAgreeMs (the network may still be coming up) or the
/// deadline passes, then sets the console clock, to the mean of the two, when it is off by at least kMinOffsetMs and the
/// result is inside the window. Sets it at most once.
///
/// Args:
///     net: The transport.
///     rawUnixMs: The console clock in unix milliseconds.
///     random: 64 random bits for the request nonce.
///     tickMs: A monotonic clock in milliseconds, for the deadline.
///     setClock: Sets the console clock to the given unix milliseconds; false when the system refuses.
///     sleepMs: Sleeps the given milliseconds.
///     log: Gets one line per step (may be empty).
///     force: Set the clock even when it is right (see wanted()).
Result run(ntp::Transport& net, const std::function<long long()>& rawUnixMs, const std::function<std::uint64_t()>& random,
           const std::function<long long()>& tickMs, const std::function<bool(long long)>& setClock, const std::function<void(int)>& sleepMs,
           const std::function<void(const std::string&)>& log, bool force = false);

}  // namespace bootsync
