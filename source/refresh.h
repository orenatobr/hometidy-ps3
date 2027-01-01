// "Update games": rebuilds the game list and leaves it sorted, in one go.
//
// webMAN MOD owns the scan (it is the only thing that can read an NTFS drive, and it writes the entries the XMB
// mounts), and its own "Refresh XML" puts the games back in its order. This asks webMAN to refresh through its local
// web server (`/refresh.ps3`, the same command as its Refresh button), waits until `mygames.xml` has been rewritten
// and stops changing, then sorts it and links the covers, so the list the user opens in the XMB is already in order.
//
// The refresh is a state machine: call step() once per frame and draw phase().
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "http.h"
#include "sorter.h"
#include "tasks.h"

namespace refresh {

enum class Phase {
    Asking,      ///< The request to webMAN is running.
    Settling,    ///< webMAN answered; waiting for the game list to be rewritten and to stop changing.
    Rechecking,  ///< Sorted and written; looking once more in case webMAN rewrites it again.
    Done,
    Failed,      ///< See failure().
};

enum class Failure {
    None,
    NoList,         ///< The game list is missing or not one this app understands (at the start or after the refresh).
    BackupFailed,   ///< The copy taken before the refresh could not be written; nothing was asked of webMAN.
    Unreachable,    ///< webMAN's web server did not answer (not running, or its server is off).
    Rejected,       ///< webMAN answered with an error status.
    Timeout,        ///< The game list did not settle in time.
    WriteFailed,    ///< Sorting the new list failed; see detail().
};

/// What the end screen shows.
struct Summary {
    int added = 0;    ///< Games in the new list that the old one did not have.
    int removed = 0;  ///< Games the old list had that are gone.
    std::vector<std::string> addedTitles;    ///< The first few, to show.
    std::vector<std::string> removedTitles;
    int moved = 0;          ///< Entries whose position changed by the sort.
    int iconsLinked = 0;    ///< Covers linked in place of webMAN's placeholder.
    bool iconsFailed = false;
    bool recheckOk = false; ///< The list was still as written 2 s later.
    std::string beforePath; ///< Copy of the list as it was before the refresh.
    std::string backupPath; ///< Copy taken by the sort (the list as webMAN wrote it); empty when nothing was sorted.
};

struct Config {
    std::string xmlPath;
    std::string backupDir;
    std::string stamp;  ///< Text used in the backup names, e.g. "20270101_153000".
    std::string url = "http://127.0.0.1/refresh.ps3";
    std::vector<sorter::Rule> rules;
    std::function<std::string(const std::string&)> idOf;     ///< See tasks::planSort.
    std::function<std::string(const std::string&)> coverOf;  ///< See tasks::planIcons.
    std::function<long long()> nowMs;                        ///< Monotonic milliseconds; the steady clock when empty.
};

class Refresher {
public:
    /// Reads the list, saves a copy of it and starts the request.
    ///
    /// Args:
    ///     client: HTTP client; must outlive the refresher.
    ///     config: See Config.
    Refresher(http::Client& client, Config config);

    /// Advances the work a little. Cheap to call every frame.
    void step();

    bool done() const { return phase_ == Phase::Done || phase_ == Phase::Failed; }
    Phase phase() const { return phase_; }
    Failure failure() const { return failure_; }
    const std::string& detail() const { return detail_; }  ///< Why it failed, for the log.
    const Summary& summary() const { return summary_; }
    long long elapsedMs() const { return now() - startedAt_; }

private:
    long long now() const;
    void fail(Failure why, std::string detail);
    void sortAndFinish();

    http::Client& client_;
    Config cfg_;
    Phase phase_ = Phase::Asking;
    Failure failure_ = Failure::None;
    std::string detail_;
    Summary summary_;

    std::string before_;        ///< The list before the request.
    std::string seen_;          ///< The list at the last look.
    bool changed_ = false;      ///< The list differed from `before_` at some look.
    long long startedAt_ = 0;
    long long answeredAt_ = 0;  ///< When webMAN answered the request.
    long long stableSince_ = 0; ///< Since when `seen_` has not changed.
    long long nextLookAt_ = 0;
    std::string expected_;      ///< What the list should be after the sort, for the recheck.
    long long recheckAt_ = 0;
};

}  // namespace refresh
