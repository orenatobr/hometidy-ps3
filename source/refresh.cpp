#include "refresh.h"

#include <chrono>
#include <set>

#include "fsx.h"
#include "mygames.h"

namespace refresh {
namespace {

constexpr long long kLookEveryMs = 500;
constexpr long long kSettleMs = 3000;           // the list must stay the same this long
constexpr long long kQuietWaitMs = 15000;       // when webMAN never seems to write: wait this long after its answer
constexpr long long kGiveUpMs = 180000;
constexpr long long kRecheckMs = 2000;
constexpr std::size_t kMaxAnswer = 256 * 1024;  // webMAN answers with a small page
constexpr std::size_t kTitlesShown = 6;

using Entries = std::set<std::string>;

// "ps3|/mount_ps3/dev_hdd0/PS3ISO/A.iso": what a game is, whatever key webMAN gave it this time.
Entries identities(const mygames::List& list) {
    Entries out;
    for (const auto& seg : list.segments()) {
        for (const auto& g : seg.games) out.insert(seg.platform + "|" + g.action);
    }
    return out;
}

// Titles of the games of `list` whose identity is not in `other`.
std::vector<std::string> titlesMissingFrom(const mygames::List& list, const Entries& other, int& count) {
    std::vector<std::string> titles;
    count = 0;
    for (const auto& seg : list.segments()) {
        for (const auto& g : seg.games) {
            if (other.count(seg.platform + "|" + g.action)) continue;
            ++count;
            if (titles.size() < kTitlesShown) titles.push_back(sorter::prettyTitle(g.title));
        }
    }
    return titles;
}

}  // namespace

Refresher::Refresher(http::Client& client, Config config) : client_(client), cfg_(std::move(config)) {
    startedAt_ = now();
    stableSince_ = startedAt_;
    if (!fsx::readFile(cfg_.xmlPath, before_) || !mygames::List::parse(before_)) {
        fail(Failure::NoList, "the game list is missing or unreadable");
        return;
    }

    // A copy of the list as it is, before webMAN rewrites it.
    fsx::makeDirs(cfg_.backupDir);
    summary_.beforePath = cfg_.backupDir + "/mygames_" + cfg_.stamp + "_before_refresh.xml";
    if (!fsx::writeBytes(summary_.beforePath, {before_.begin(), before_.end()}) || !tasks::fileEquals(summary_.beforePath, before_)) {
        fail(Failure::BackupFailed, "could not write " + summary_.beforePath);
        return;
    }
    seen_ = before_;
    client_.start(cfg_.url, kMaxAnswer);
}

long long Refresher::now() const {
    if (cfg_.nowMs) return cfg_.nowMs();
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Refresher::fail(Failure why, std::string detail) {
    phase_ = Phase::Failed;
    failure_ = why;
    detail_ = std::move(detail);
}

void Refresher::step() {
    if (done()) return;
    if (phase_ != Phase::Rechecking && now() - startedAt_ > kGiveUpMs) {
        // webMAN left a list this app cannot read, or kept rewriting it: say which
        return fail(mygames::List::parse(seen_) ? Failure::Timeout : Failure::NoList, "the game list did not settle");
    }
    switch (phase_) {
        case Phase::Asking: {
            const http::State s = client_.step();
            if (s == http::State::Running) return;
            if (s != http::State::Done) return fail(Failure::Unreachable, client_.error());
            if (client_.status() >= 400) return fail(Failure::Rejected, "webMAN answered " + std::to_string(client_.status()));
            phase_ = Phase::Settling;
            answeredAt_ = nextLookAt_ = now();
            return;
        }
        case Phase::Settling: {
            if (now() < nextLookAt_) return;
            nextLookAt_ = now() + kLookEveryMs;
            std::string text;
            if (!fsx::readFile(cfg_.xmlPath, text)) text.clear();  // webMAN is in the middle of replacing it
            if (text != seen_) {
                seen_ = text;
                stableSince_ = now();
                changed_ = changed_ || text != before_;
            }
            const bool quiet = now() - stableSince_ >= kSettleMs;
            const bool rewritten = changed_ || now() - answeredAt_ >= kQuietWaitMs;
            if (quiet && rewritten && mygames::List::parse(seen_)) sortAndFinish();
            return;
        }
        case Phase::Rechecking:
            if (now() < recheckAt_) return;
            summary_.recheckOk = tasks::fileEquals(cfg_.xmlPath, expected_);
            phase_ = Phase::Done;
            return;
        case Phase::Done:
        case Phase::Failed: return;
    }
}

void Refresher::sortAndFinish() {
    const auto oldList = mygames::List::parse(before_);
    const auto newList = mygames::List::parse(seen_);
    if (!oldList || !newList) return fail(Failure::NoList, "the game list could not be read");
    summary_.addedTitles = titlesMissingFrom(*newList, identities(*oldList), summary_.added);
    summary_.removedTitles = titlesMissingFrom(*oldList, identities(*newList), summary_.removed);

    // Sort what webMAN wrote (a copy of it is kept by the sort), then link the covers.
    const auto plan = tasks::planSort(seen_, cfg_.rules, cfg_.idOf);
    if (!plan) return fail(Failure::NoList, "the new game list could not be planned");
    std::string text = seen_;
    if (plan->changedSegments > 0) {
        for (const auto& s : plan->segments) summary_.moved += s.moves();
        const tasks::Result r = tasks::applySort(cfg_.xmlPath, *plan, cfg_.backupDir, cfg_.stamp);
        if (r.status != tasks::Status::Ok) return fail(Failure::WriteFailed, "sort status " + std::to_string(int(r.status)));
        summary_.backupPath = r.backupPath;
        text = plan->sorted;
    }
    if (cfg_.coverOf) {
        if (const auto icons = tasks::planIcons(text, cfg_.coverOf)) {
            const tasks::Result r = tasks::applyIcons(cfg_.xmlPath, *icons, cfg_.backupDir, cfg_.stamp + "_icons");
            summary_.iconsFailed = r.status != tasks::Status::Ok;
            if (!summary_.iconsFailed) {
                summary_.iconsLinked = icons->changed;
                text = icons->fixed;
            }
        }
    }
    expected_ = text;
    recheckAt_ = now() + kRecheckMs;
    phase_ = Phase::Rechecking;
}

}  // namespace refresh
