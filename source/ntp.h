// The app clock: SNTP (RFC 4330) over UDP, kept in the background, plus the console's time zone.
//
// The console clock is often wrong or in the wrong zone, and the app stamps its backups with it. The app keeps its
// own clock instead: the offset between the console clock and an NTP server, measured by a background worker. The
// local time is that UTC plus the console's time zone, with daylight saving time worked out from the date.
//
// Everything here is plain logic over an injected transport and clock, so the host tests run it without a network.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace ntp {

constexpr std::size_t kPacketSize = 48;
using Packet = std::array<std::uint8_t, kPacketSize>;

/// One request/reply exchange with a server. Times are milliseconds since 1970-01-01 UTC (unix time).
struct Sample {
    long long offsetMs = 0;  ///< Server time minus the local clock: add it to the local clock to get the true time.
    long long delayMs = 0;   ///< Round trip, without the time the server took.
    int stratum = 0;
};

/// Builds a client request. Its transmit timestamp field carries `nonce`, not the time: the server copies it into its
/// reply, and only someone who saw the request (or guessed 64 random bits) can echo it. The true send time stays with
/// the caller (`t1` of readReply()).
Packet makeRequest(std::uint64_t nonce);

/// Checks a server reply and computes the clock offset.
///
/// A reply is refused when it is short, not a server-mode packet (mode 4) of version 3 or 4, says the server is
/// unsynchronized (leap indicator 3) or a kiss-o'-death (stratum 0), has no transmit time, or does not echo the
/// transmit field of `request` (an answer meant for someone else, or a forged one).
///
/// Args:
///     reply: The datagram received.
///     request: The packet that was sent.
///     t1UnixMs: Local time when the request was sent.
///     t4UnixMs: Local time when the reply arrived.
///
/// Returns:
///     The sample, or nothing when the reply is not acceptable.
std::optional<Sample> readReply(const std::vector<std::uint8_t>& reply, const Packet& request, long long t1UnixMs, long long t4UnixMs);

/// The app clock: the unix time of the console clock plus the offset measured against NTP.
class Clock {
public:
    /// Records a measured offset; `server` indexes the list the sync used.
    void set(long long offsetMs, int server, long long atUnixMs);

    /// True once an offset was measured.
    bool synced() const { return synced_.load(); }
    long long offsetMs() const { return offsetMs_.load(); }
    int server() const { return server_.load(); }
    long long syncedAtUnixMs() const { return at_.load(); }

    /// True unix time (ms) given the console clock reading `rawUnixMs`; the console clock as it is while not synced.
    long long utcMs(long long rawUnixMs) const { return rawUnixMs + offsetMs_.load(); }

private:
    std::atomic<bool> synced_{false};
    std::atomic<long long> offsetMs_{0};
    std::atomic<int> server_{-1};
    std::atomic<long long> at_{0};
};

/// Daylight saving rule of a region. Only the rules that cover most of the people who use the zone are known.
enum class Region { None, Us, Eu, Au, Nz };

/// The daylight saving rule that goes with a console time zone (minutes east of UTC, standard time), or None.
///
/// The console only stores the offset, so the rule is the common one for that offset: -540, -480, -420, -360, -300,
/// -240 and -210 follow the US and Canada, 0, +60 and +120 the European Union, +570 and +600 south-east Australia,
/// +720 New Zealand. Any other zone (Brasilia, UTC-3, for one) has no rule and follows the console's switch.
Region regionFor(int zoneMinutes);

/// Short name of a rule ("US", "EU", "AU", "NZ"; empty for None).
const char* regionName(Region r);

/// Local time of a UTC instant.
struct Local {
    long long seconds = 0;  ///< Seconds since 1970 of the wall clock (UTC plus offsetMinutes): read with gmtime-style maths.
    int offsetMinutes = 0;  ///< Total offset from UTC, daylight saving time included.
    bool dst = false;
    Region region = Region::None;
};

/// Converts UTC to local time.
///
/// Args:
///     utcSeconds: Seconds since 1970 (UTC).
///     zoneMinutes: The console's time zone, minutes east of UTC, standard time (SYSUTIL_SYSTEMPARAM_ID_TIMEZONE).
///     consoleSummer: The console's own "summer time" switch. Used only where the zone has no known rule; where it has
///         one the date decides, so the time stays right when the user forgets to flip the switch.
Local toLocal(long long utcSeconds, int zoneMinutes, bool consoleSummer);

/// "YYYYMMDD_HHMMSS" of the wall clock in `local`.
std::string stamp(const Local& local);

/// "YYYY-MM-DD HH:MM" of the wall clock in `local`.
std::string display(const Local& local);

/// "UTC-03:00" / "UTC+05:30".
std::string offsetText(int offsetMinutes);

/// A network path to an NTP server.
class Transport {
public:
    virtual ~Transport() = default;

    /// Sends `request` to `host` (UDP port 123) and waits for one datagram.
    ///
    /// Returns:
    ///     The datagram, or an empty vector when the name does not resolve, nothing came back in `timeoutMs`, or the
    ///     network is down.
    virtual std::vector<std::uint8_t> exchange(const std::string& host, const Packet& request, int timeoutMs) = 0;
};

/// Servers tried in order. Index = Clock::server().
const std::vector<std::string>& servers();

/// Outcome of one round of queries.
struct SyncResult {
    bool ok = false;
    int server = -1;
    long long offsetMs = 0;
    long long delayMs = 0;
    int queries = 0;
};

/// Measures the offset against the first server that answers and stores it in `clock`.
///
/// Each server is asked up to three times and the answer with the shortest round trip wins (the shorter the trip,
/// the smaller the error). An answer with a round trip over 5 s is ignored.
///
/// Args:
///     net: The transport.
///     rawUnixMs: The console clock in unix milliseconds.
///     random: 64 random bits (for the request nonce; it must not be guessable).
///     clock: Receives the offset.
///     hosts: Servers to try (servers() by default).
SyncResult syncOnce(Transport& net, const std::function<long long()>& rawUnixMs, const std::function<std::uint64_t()>& random, Clock& clock,
                    const std::vector<std::string>& hosts = servers());

/// Seconds to wait before the next round: an hour after a success, and 30 s doubling up to 10 min after failures.
int nextDelaySeconds(bool ok, int failuresInARow);

/// The background worker's loop: sync, wait, repeat until `stop()` is true. `sleepMs` must return quickly enough
/// (a few hundred ms) for a stop request to be honoured.
///
/// Args:
///     net: The transport.
///     rawUnixMs: The console clock in unix milliseconds.
///     random: 64 random bits, see syncOnce().
///     clock: Receives the offsets.
///     stop: True when the worker should end.
///     sleepMs: Sleeps the given milliseconds.
///     log: Gets one line per round (may be empty).
///     hosts: Servers to try (servers() by default).
void run(Transport& net, const std::function<long long()>& rawUnixMs, const std::function<std::uint64_t()>& random, Clock& clock, const std::function<bool()>& stop,
         const std::function<void(int)>& sleepMs, const std::function<void(const std::string&)>& log,
         const std::vector<std::string>& hosts = servers());

}  // namespace ntp
