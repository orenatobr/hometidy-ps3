#include "ntp.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ntp {
namespace {

constexpr long long kNtpToUnixSeconds = 2208988800LL;  // 1900-01-01 to 1970-01-01
constexpr long long kEraSeconds = 4294967296LL;        // the 32-bit seconds wrap every 136 years
constexpr int kMaxDelayMs = 5000;
constexpr int kQueriesPerServer = 3;
constexpr int kTimeoutMs = 2000;

void put(std::uint8_t* out, long long unixMs) {
    const std::uint64_t secs = std::uint64_t(unixMs / 1000 + kNtpToUnixSeconds) & 0xFFFFFFFFULL;
    const std::uint64_t frac = (std::uint64_t(unixMs % 1000) << 32) / 1000;
    for (int i = 0; i < 4; ++i) out[i] = std::uint8_t(secs >> (24 - 8 * i));
    for (int i = 0; i < 4; ++i) out[4 + i] = std::uint8_t(frac >> (24 - 8 * i));
}

// Unix milliseconds of an NTP timestamp. The seconds wrap in 2036: the era is the one that lands closest to `nearMs`
// (the local clock), so the reading stays right past the rollover.
long long get(const std::uint8_t* in, long long nearMs) {
    std::uint64_t secs = 0, frac = 0;
    for (int i = 0; i < 4; ++i) secs = secs << 8 | in[i];
    for (int i = 0; i < 4; ++i) frac = frac << 8 | in[4 + i];
    const long long base = static_cast<long long>(secs) - kNtpToUnixSeconds;  // era 0
    const long long gap = nearMs / 1000 - base + kEraSeconds / 2;  // era 0 is right when the local clock is within half an era of it
    const long long era = gap >= 0 ? gap / kEraSeconds : -((-gap + kEraSeconds - 1) / kEraSeconds);  // floor
    const long long ms = static_cast<long long>((frac * 1000 + (1ULL << 31)) >> 32);
    return (base + era * kEraSeconds) * 1000 + ms;
}

bool allZero(const std::uint8_t* p, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        if (p[i]) return false;
    }
    return true;
}

// ---- calendar (proleptic Gregorian, days since 1970-01-01) ----

long long daysFromCivil(long long y, int m, int d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

struct Civil {
    long long y;
    int m, d;
};

Civil civilFromDays(long long z) {
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const long long doe = z - era * 146097;
    const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long y = yoe + era * 400;
    const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long long mp = (5 * doy + 2) / 153;
    const int d = int(doy - (153 * mp + 2) / 5 + 1);
    const int m = int(mp < 10 ? mp + 3 : mp - 9);
    return {y + (m <= 2), m, d};
}

int weekday(long long days) { return int(((days % 7) + 11) % 7); }  // 0 = Sunday (1970-01-01 was a Thursday)

long long nthSunday(long long y, int m, int n) {
    const long long first = daysFromCivil(y, m, 1);
    return first + (7 - weekday(first)) % 7 + 7 * (n - 1);
}

long long lastSunday(long long y, int m) {
    const long long last = (m == 12 ? daysFromCivil(y + 1, 1, 1) : daysFromCivil(y, m + 1, 1)) - 1;
    return last - weekday(last);
}

// True when daylight saving time is in force at `utc`. The transitions are written in local standard time (or UTC for
// the EU), then moved to UTC with the zone.
bool inDst(Region r, long long utc, int zoneMinutes) {
    const long long std = zoneMinutes * 60LL;
    const long long y = civilFromDays((utc + std) / 86400 - ((utc + std) % 86400 < 0)).y;
    const auto at = [&](long long day, int secondsIntoDay) { return day * 86400 + secondsIntoDay - std; };
    switch (r) {
        case Region::Us:  // 2nd Sunday of March 02:00 standard to 1st Sunday of November 02:00 daylight (01:00 standard)
            return utc >= at(nthSunday(y, 3, 2), 2 * 3600) && utc < at(nthSunday(y, 11, 1), 1 * 3600);
        case Region::Eu:  // last Sunday of March to last Sunday of October, both 01:00 UTC
            return utc >= lastSunday(y, 3) * 86400 + 3600 && utc < lastSunday(y, 10) * 86400 + 3600;
        case Region::Au:  // 1st Sunday of October 02:00 standard to 1st Sunday of April 03:00 daylight (02:00 standard)
            return utc >= at(nthSunday(y, 10, 1), 2 * 3600) || utc < at(nthSunday(y, 4, 1), 2 * 3600);
        case Region::Nz:  // last Sunday of September 02:00 standard to 1st Sunday of April 03:00 daylight
            return utc >= at(lastSunday(y, 9), 2 * 3600) || utc < at(nthSunday(y, 4, 1), 2 * 3600);
        case Region::None: break;
    }
    return false;
}

}  // namespace

Packet makeRequest(long long t1UnixMs) {
    Packet p{};
    p[0] = 0x23;  // leap indicator 0, version 4, mode 3 (client)
    put(&p[40], t1UnixMs);
    return p;
}

std::optional<Sample> readReply(const std::vector<std::uint8_t>& reply, const Packet& request, long long t4UnixMs) {
    if (reply.size() < kPacketSize) return std::nullopt;
    const std::uint8_t b0 = reply[0];
    const int leap = b0 >> 6, version = (b0 >> 3) & 7, mode = b0 & 7, stratum = reply[1];
    if (mode != 4 || (version != 3 && version != 4) || leap == 3 || stratum == 0 || stratum > 15) return std::nullopt;
    if (std::memcmp(&reply[24], &request[40], 8) != 0) return std::nullopt;  // must echo our transmit timestamp
    if (allZero(&reply[40], 8)) return std::nullopt;

    const long long t1 = get(&request[40], t4UnixMs);
    const long long t2 = get(&reply[32], t4UnixMs);
    const long long t3 = get(&reply[40], t4UnixMs);
    Sample s;
    s.offsetMs = ((t2 - t1) + (t3 - t4UnixMs)) / 2;
    s.delayMs = (t4UnixMs - t1) - (t3 - t2);
    if (s.delayMs < -5) return std::nullopt;  // the server claims to have held the request longer than the whole trip
    s.delayMs = std::max<long long>(0, s.delayMs);
    s.stratum = stratum;
    return s;
}

void Clock::set(long long offsetMs, int server, long long atUnixMs) {
    offsetMs_.store(offsetMs);
    server_.store(server);
    at_.store(atUnixMs);
    synced_.store(true);
}

Region regionFor(int zoneMinutes) {
    switch (zoneMinutes) {
        case -540: case -480: case -420: case -360: case -300: case -240: case -210: return Region::Us;
        case 0: case 60: case 120: return Region::Eu;
        case 570: case 600: return Region::Au;
        case 720: return Region::Nz;
        default: return Region::None;
    }
}

const char* regionName(Region r) {
    switch (r) {
        case Region::Us: return "US";
        case Region::Eu: return "EU";
        case Region::Au: return "AU";
        case Region::Nz: return "NZ";
        case Region::None: break;
    }
    return "";
}

Local toLocal(long long utcSeconds, int zoneMinutes, bool consoleSummer) {
    Local l;
    l.region = regionFor(zoneMinutes);
    l.dst = l.region == Region::None ? consoleSummer : inDst(l.region, utcSeconds, zoneMinutes);
    l.offsetMinutes = zoneMinutes + (l.dst ? 60 : 0);
    l.seconds = utcSeconds + l.offsetMinutes * 60LL;
    return l;
}

namespace {

struct Wall {
    Civil date;
    int h, mi, s;
};

Wall wallOf(long long seconds) {
    long long days = seconds / 86400, rest = seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        --days;
    }
    return {civilFromDays(days), int(rest / 3600), int(rest % 3600 / 60), int(rest % 60)};
}

}  // namespace

std::string stamp(const Local& local) {
    const Wall w = wallOf(local.seconds);
    char b[32];
    std::snprintf(b, sizeof b, "%04d%02d%02d_%02d%02d%02d", int(w.date.y), w.date.m, w.date.d, w.h, w.mi, w.s);
    return b;
}

std::string display(const Local& local) {
    const Wall w = wallOf(local.seconds);
    char b[32];
    std::snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d", int(w.date.y), w.date.m, w.date.d, w.h, w.mi);
    return b;
}

std::string offsetText(int offsetMinutes) {
    const int a = offsetMinutes < 0 ? -offsetMinutes : offsetMinutes;
    char b[16];
    std::snprintf(b, sizeof b, "UTC%c%02d:%02d", offsetMinutes < 0 ? '-' : '+', a / 60, a % 60);
    return b;
}

const std::vector<std::string>& servers() {
    static const std::vector<std::string> list = {"pool.ntp.org", "time.cloudflare.com", "time.google.com"};
    return list;
}

SyncResult syncOnce(Transport& net, const std::function<long long()>& rawUnixMs, Clock& clock, const std::vector<std::string>& hosts) {
    SyncResult r;
    for (std::size_t i = 0; i < hosts.size(); ++i) {
        std::optional<Sample> best;
        for (int q = 0; q < kQueriesPerServer; ++q) {
            const long long t1 = rawUnixMs();
            const Packet req = makeRequest(t1);
            const std::vector<std::uint8_t> reply = net.exchange(hosts[i], req, kTimeoutMs);
            ++r.queries;
            const auto s = readReply(reply, req, rawUnixMs());
            if (s && s->delayMs <= kMaxDelayMs && (!best || s->delayMs < best->delayMs)) best = s;
        }
        if (best) {
            r.ok = true;
            r.server = int(i);
            r.offsetMs = best->offsetMs;
            r.delayMs = best->delayMs;
            clock.set(best->offsetMs, int(i), rawUnixMs());
            return r;
        }
    }
    return r;
}

int nextDelaySeconds(bool ok, int failuresInARow) {
    if (ok) return 3600;
    int wait = 30;
    for (int i = 1; i < failuresInARow && wait < 600; ++i) wait *= 2;
    return std::min(wait, 600);
}

void run(Transport& net, const std::function<long long()>& rawUnixMs, Clock& clock, const std::function<bool()>& stop,
         const std::function<void(int)>& sleepMs, const std::function<void(const std::string&)>& log, const std::vector<std::string>& hosts) {
    int failures = 0;
    while (!stop()) {
        const SyncResult r = syncOnce(net, rawUnixMs, clock, hosts);
        failures = r.ok ? 0 : failures + 1;
        if (log) {
            char b[160];
            if (r.ok) std::snprintf(b, sizeof b, "ntp: %s offset=%+lld ms delay=%lld ms (%d queries)", hosts[std::size_t(r.server)].c_str(), r.offsetMs, r.delayMs, r.queries);
            else std::snprintf(b, sizeof b, "ntp: no server answered (%d queries, %d in a row)", r.queries, failures);
            log(b);
        }
        for (int left = nextDelaySeconds(r.ok, failures) * 1000; left > 0 && !stop(); left -= 250) sleepMs(std::min(left, 250));
    }
}

}  // namespace ntp
