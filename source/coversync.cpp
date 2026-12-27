#include "coversync.h"

#include <algorithm>
#include <sstream>

#include "badge.h"
#include "frame.h"
#include "fsx.h"
#include "isoinfo.h"
#include "sha1.h"
#include "tasks.h"

namespace coversync {
namespace {

constexpr std::size_t kMaxIndexBytes = 16u * 1024 * 1024;  // the PS1 and PS2 folder lists are about 2.5 MB
constexpr std::size_t kMaxImageBytes = 8u * 1024 * 1024;
constexpr std::size_t kMaxLinkBytes = 4096;
constexpr std::size_t kMaxPageBytes = 1024u * 1024;  // a TheGamesDB search page is about 20 KB
constexpr std::size_t kMaxListBytes = 4u * 1024 * 1024;  // GameTDB's PS3 title list is about 400 KB
constexpr int kMaxHops = 3;

}  // namespace

Sync::Sync(http::Client& client, std::vector<library::Game> games, std::string dbPath, std::string backupDir)
    : client_(client), games_(std::move(games)), dbPath_(std::move(dbPath)), backupDir_(std::move(backupDir)) {
    for (const library::Platform p : {library::Platform::Ps3, library::Platform::Ps2, library::Platform::Psx}) {
        if (std::any_of(games_.begin(), games_.end(), [&](const library::Game& g) { return g.platform == p; })) platforms_.push_back(p);
    }
    progress_.total = static_cast<int>(games_.size());
    loadDb();
}

void Sync::loadDb() {
    std::string text;
    if (dbPath_.empty() || !fsx::readFile(dbPath_, text)) return;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const auto a = line.find('\t');
        const auto b = a == std::string::npos ? a : line.find('\t', a + 1);
        if (b == std::string::npos) continue;
        if (line[0] == '@') {  // "@<link id>\t<target>\t"
            links_[line.substr(1, a - 1)] = line.substr(a + 1, b - a - 1);
            continue;
        }
        db_[line.substr(0, a)] = {line.substr(a + 1, b - a - 1), line.substr(b + 1)};
    }
}

void Sync::saveDb() const {
    if (dbPath_.empty()) return;
    std::string text;
    for (const auto& [path, w] : db_) text += path + "\t" + w.remote + "\t" + w.local + "\n";
    for (const auto& [id, target] : links_) text += "@" + id + "\t" + target + "\t\n";
    const std::string tmp = dbPath_ + ".new";
    if (fsx::writeBytes(tmp, std::vector<std::uint8_t>(text.begin(), text.end()))) fsx::renameFile(tmp, dbPath_);
}

void Sync::step() {
    switch (stage_) {
        case Stage::Next: nextPlatform(); break;
        case Stage::RootTree: pollIndex(false); break;
        case Stage::FolderTree: pollIndex(true); break;
        case Stage::Game: nextGame(); break;
        case Stage::Link: pollLink(); break;
        case Stage::Download: pollDownload(); break;
        case Stage::Search: pollSearch(); break;
        case Stage::TitleList: pollTitleList(); break;
        case Stage::FallbackHead: pollFallbackHead(); break;
        case Stage::Fallback: pollFallback(); break;
        case Stage::End: finish(); break;
    }
}

void Sync::finish() {
    if (progress_.phase == Phase::Finished) return;
    saveDb();
    stage_ = Stage::End;
    progress_.phase = Phase::Finished;
}

void Sync::cancel() {
    if (done()) return;
    client_.cancel();
    progress_.cancelled = true;
    finish();
}

void Sync::nextPlatform() {
    if (platformPos_ >= platforms_.size()) return finish();
    const covers::Source& src = covers::sourceFor(platforms_[platformPos_]);
    progress_.platform = platforms_[platformPos_];
    progress_.phase = Phase::ReadingIndex;
    progress_.file.clear();
    progress_.bytes = 0;
    progress_.bytesTotal = -1;
    index_ = {};
    client_.start(covers::treeUrl(src, src.branch), kMaxIndexBytes);
    stage_ = Stage::RootTree;
}

void Sync::buildQueue() {
    queue_.clear();
    for (std::size_t i = 0; i < games_.size(); ++i) {
        if (games_[i].platform == platforms_[platformPos_]) queue_.push_back(i);
    }
    queuePos_ = 0;
    stage_ = Stage::Game;
}

void Sync::indexFailed(const std::string& why) {
    ++progress_.indexErrors;
    progress_.lastError = why;
    index_ = {};
    if (platforms_[platformPos_] == library::Platform::Ps3) {  // the fallback server still serves PS3 covers
        buildQueue();
        return;
    }
    const int games = static_cast<int>(std::count_if(games_.begin(), games_.end(), [&](const library::Game& g) {
        return g.platform == platforms_[platformPos_];
    }));
    progress_.counts.failed += games;
    progress_.index += games;
    ++platformPos_;
    stage_ = Stage::Next;
}

void Sync::pollIndex(bool folder) {
    const http::State st = client_.step();
    const http::Progress pr = client_.progress();
    progress_.bytes = pr.done;
    progress_.bytesTotal = pr.total;
    if (st == http::State::Running || st == http::State::Idle) return;
    if (st == http::State::Failed) return indexFailed(client_.error());
    if (client_.status() != 200) return indexFailed("HTTP " + std::to_string(client_.status()));

    const std::vector<std::uint8_t> body = client_.take();
    std::vector<covers::TreeItem> items;
    if (!covers::parseTree(std::string(body.begin(), body.end()), items)) return indexFailed("unreadable cover list");
    const covers::Source& src = covers::sourceFor(platforms_[platformPos_]);

    if (!folder) {
        const std::string sha = covers::findSha(items, src.folder, "tree");
        if (sha.empty()) return indexFailed("cover folder not found");
        progress_.bytes = 0;
        progress_.bytesTotal = -1;
        client_.start(covers::treeUrl(src, sha), kMaxIndexBytes);
        stage_ = Stage::FolderTree;
        return;
    }
    index_ = covers::indexImages(items);
    buildQueue();
}

std::string Sync::readLocal() const {
    std::vector<std::uint8_t> local;
    if (game_->image.empty() || !fsx::readBytes(game_->image, local)) return "";
    return sha1::gitBlob(local);
}

void Sync::finishGame() {
    ++progress_.index;
    progress_.phase = Phase::Checking;
    stage_ = Stage::Game;
}

void Sync::failGame(const std::string& why) {
    ++progress_.counts.failed;
    progress_.lastError = progress_.file + ": " + why;
    finishGame();
}

void Sync::nextGame() {
    if (queuePos_ >= queue_.size()) {
        ++platformPos_;
        stage_ = Stage::Next;
        return;
    }
    game_ = &games_[queue_[queuePos_++]];
    target_ = game_->cover.empty() ? game_->dir + "/" + game_->name + ".png" : game_->cover;
    progress_.file = game_->name + ".png";
    progress_.phase = Phase::Checking;
    progress_.bytes = 0;
    progress_.bytesTotal = -1;
    hops_ = 0;
    titleId_.clear();
    regions_.clear();
    regionPos_ = 0;
    searchedUrl_.clear();
    searched_ = false;
    named_ = false;
    nameIds_.clear();
    namePos_ = 0;
    localSha_ = readLocal();

    if (const covers::Remote* r = covers::find(index_, game_->name)) return tryRemote(*r);
    if (game_->platform == library::Platform::Ps3) {  // the repository has few PS3 covers: ask the fallback server
        titleId_ = game_->ntfs ? isoinfo::sfoTitleId(game_->sfo) : isoinfo::ps3TitleId(game_->dir + "/" + game_->file);
        if (!titleId_.empty()) {
            regions_ = covers::gametdbRegions(titleId_);
            return startFallback();
        }
    }
    if (game_->ntfs && !localSha_.empty() && !tasks::isDiscIcon(game_->image)) {  // no id: keep what is there
        ++progress_.counts.same;
        return finishGame();
    }
    afterFallbackMiss();
}

void Sync::afterFallbackMiss() {
    if (const covers::Remote* r = covers::findLoose(index_, game_->name)) return tryRemote(*r);
    if (searched_) return searchMiss();
    searched_ = true;  // TheGamesDB by name
    progress_.phase = Phase::Checking;
    client_.start(covers::tgdbSearchUrl(game_->platform, game_->name), kMaxPageBytes);
    stage_ = Stage::Search;
}

void Sync::noCover() {
    ++progress_.counts.missing;
    progress_.missing.push_back(game_->name);
    finishGame();
}

void Sync::pollSearch() {
    const http::State st = client_.step();
    if (st == http::State::Running || st == http::State::Idle) return;
    if (st == http::State::Failed || client_.status() != 200) return searchMiss();  // nothing found, not an error of the game
    const std::vector<std::uint8_t> body = client_.take();
    searchedUrl_ = covers::tgdbCoverUrl(std::string(body.begin(), body.end()), game_->name);
    if (searchedUrl_.empty()) return searchMiss();
    startFallback();
}

// TheGamesDB has nothing for the game. Last resort for a PS3 game: GameTDB's list of titles, read once, gives the
// title ids of the name (one list for every game that needs it).
void Sync::searchMiss() {
    searchedUrl_.clear();
    if (named_ || titlesFailed_ || game_->platform != library::Platform::Ps3) return noCover();
    named_ = true;
    if (titlesLoaded_) return startNames();
    progress_.file = "ps3tdb.txt";
    progress_.phase = Phase::Downloading;
    progress_.bytes = 0;
    progress_.bytesTotal = -1;
    client_.start(covers::titleListUrl(), kMaxListBytes);
    stage_ = Stage::TitleList;
}

void Sync::pollTitleList() {
    const http::State st = client_.step();
    const http::Progress pr = client_.progress();
    progress_.bytes = pr.done;
    progress_.bytesTotal = pr.total;
    if (st == http::State::Running || st == http::State::Idle) return;
    if (st == http::State::Failed || client_.status() != 200) {  // no list: the games that need it stay without a cover
        titlesFailed_ = true;
        progress_.lastError = "GameTDB title list: " + (st == http::State::Failed ? client_.error() : "HTTP " + std::to_string(client_.status()));
        return noCover();
    }
    const std::vector<std::uint8_t> body = client_.take();
    titles_ = covers::parseTitleList(std::string(body.begin(), body.end()));
    titlesLoaded_ = true;
    startNames();
}

void Sync::startNames() {
    nameIds_ = covers::titleIdsByName(titles_, game_->name);
    namePos_ = 0;
    if (nameIds_.empty()) return noCover();
    useNameId();
}

void Sync::useNameId() {
    titleId_ = nameIds_[namePos_];
    regions_ = covers::gametdbRegions(titleId_);
    regionPos_ = 0;
    startFallback();
}

void Sync::nextNameId() {
    if (++namePos_ < nameIds_.size()) return useNameId();
    noCover();
}

// The address just tried has no image: the next region folder, then the next title id of the name, then the
// repository's other names and TheGamesDB.
void Sync::fallbackMiss() {
    if (!searchedUrl_.empty()) return searchMiss();  // TheGamesDB's image is gone
    if (++regionPos_ < regions_.size()) return startFallback();
    if (named_) return nextNameId();
    afterFallbackMiss();
}

std::string Sync::fallbackUrl() const {
    return searchedUrl_.empty() ? covers::gametdbUrl(titleId_, regions_[regionPos_]) : searchedUrl_;
}

void Sync::tryRemote(const covers::Remote& remote) {
    remote_ = remote;
    if (remote_.symlink) {
        if (++hops_ > kMaxHops) return failGame("too many links");
        const auto known = links_.find(remote_.sha);  // a blob id fixes the content: no need to read the link again
        if (known != links_.end()) {
            if (const covers::Remote* next = covers::findTarget(index_, known->second)) return tryRemote(*next);
        }
        const covers::Source& src = covers::sourceFor(game_->platform);
        progress_.file = remote_.name + ".png";
        progress_.phase = Phase::Downloading;
        client_.start(covers::imageUrl(src, remote_.name), kMaxLinkBytes);
        stage_ = Stage::Link;
        return;
    }
    const auto it = db_.find(target_);
    if (!localSha_.empty() && it != db_.end() && it->second.remote == remote_.sha && it->second.local == localSha_) {
        ++progress_.counts.same;
        return finishGame();
    }
    if (!localSha_.empty() && localSha_ == remote_.sha) return useLocalAsSource();  // the repository image is already here
    startDownload(remote_);
}

// The local file is byte for byte the repository image (an unshrunk copy): shrink it in place without a download.
void Sync::useLocalAsSource() {
    std::vector<std::uint8_t> local, framedBytes;
    if (!fsx::readBytes(game_->image, local) || !frame::fit(local, frame::kSize, framedBytes)) return startDownload(remote_);
    store(framedBytes, remote_.sha, false);
}

void Sync::startDownload(const covers::Remote& remote) {
    const covers::Source& src = covers::sourceFor(game_->platform);
    progress_.file = remote.name + ".png";
    progress_.phase = Phase::Downloading;
    progress_.bytes = 0;
    progress_.bytesTotal = -1;
    client_.start(covers::imageUrl(src, remote.name), kMaxImageBytes);
    stage_ = Stage::Download;
}

void Sync::pollLink() {
    const http::State st = client_.step();
    if (st == http::State::Running || st == http::State::Idle) return;
    if (st == http::State::Failed) return failGame(client_.error());
    if (client_.status() != 200) return failGame("HTTP " + std::to_string(client_.status()));
    const std::vector<std::uint8_t> body = client_.take();
    if (sha1::gitBlob(body) != remote_.sha) return failGame("checksum differs from the repository");
    const std::string target = covers::linkTarget(std::string(body.begin(), body.end()));
    const covers::Remote* next = target.empty() ? nullptr : covers::findTarget(index_, target);
    if (!next) return failGame("link to a missing image");
    links_[remote_.sha] = target;
    tryRemote(*next);
}

// The cover here is the new one plus the completed mark: the mark is the user's, so it stays.
bool Sync::isMarkedCopyOf(const std::vector<std::uint8_t>& framed) const {
    std::vector<std::uint8_t> local;
    badge::Image have, want;
    if (localSha_.empty() || !fsx::readBytes(game_->image, local)) return false;
    if (!badge::decode(local, have) || !badge::decode(framed, want)) return false;
    return badge::isMarked(have) && badge::sameOutsideBadge(have, want);
}

void Sync::store(const std::vector<std::uint8_t>& framed, const std::string& remoteSha, bool fromFallback) {
    if (isMarkedCopyOf(framed)) {  // recorded as current, so the next round skips the download
        if (!remoteSha.empty()) db_[target_] = {remoteSha, localSha_};
        ++progress_.counts.same;
        return finishGame();
    }
    std::vector<std::uint8_t> out = framed;
    // The mark is the user's: it follows the picture from the cover that held it, here or left in wmtmp by the drive.
    const std::string& markedBy = game_->ntfs ? game_->image : game_->stale;
    const bool hadCover = game_->ntfs ? !localSha_.empty() : localSha_.empty() && !game_->stale.empty();
    if (hadCover && tasks::coverState(markedBy) == tasks::CoverState::Marked) {
        badge::Image img;
        if (!badge::decode(framed, img)) return failGame("not a usable image");
        badge::apply(img);
        if (!badge::encode(img, badge::Format::Png, out)) return failGame("could not keep the completed mark");
        if (!backupDir_.empty()) {
            fsx::makeDirs(backupDir_ + "/covers");
            if (!fsx::writeBytes(tasks::coverBackupPath(target_, backupDir_), framed)) return failGame("could not save the unmarked cover");
        }
    }
    const std::string written = sha1::gitBlob(out);
    if (!localSha_.empty() && localSha_ == written) {  // the cover on the console is already this one
        if (!remoteSha.empty()) db_[target_] = {remoteSha, written};
        ++progress_.counts.same;
        return finishGame();
    }
    const std::string part = target_ + ".part";
    if (!fsx::writeBytes(part, out) || !fsx::renameFile(part, target_)) {
        fsx::removeFile(part);
        return failGame("could not write the file");
    }
    if (!remoteSha.empty()) db_[target_] = {remoteSha, written};
    if (localSha_.empty()) ++progress_.counts.added;
    else ++progress_.counts.replaced;
    if (fromFallback) ++progress_.counts.fallback;
    finishGame();
}

void Sync::pollDownload() {
    const http::State st = client_.step();
    const http::Progress pr = client_.progress();
    progress_.bytes = pr.done;
    progress_.bytesTotal = pr.total;
    if (st == http::State::Running || st == http::State::Idle) return;
    if (st == http::State::Failed) return failGame(client_.error());
    if (client_.status() != 200) return failGame("HTTP " + std::to_string(client_.status()));

    const std::vector<std::uint8_t> body = client_.take();
    if (sha1::gitBlob(body) != remote_.sha) return failGame("checksum differs from the repository");
    std::vector<std::uint8_t> framed;
    if (!frame::fit(body, frame::kSize, framed)) return failGame("not a usable image");
    store(framed, remote_.sha, false);
}

// A HEAD first: the server's ETag and size say whether the image changed, without fetching it.
void Sync::startFallback() {
    progress_.file = game_->name + ".png";
    progress_.phase = Phase::Checking;
    progress_.bytes = 0;
    progress_.bytesTotal = -1;
    validator_.clear();
    client_.startHead(fallbackUrl());
    stage_ = Stage::FallbackHead;
}

void Sync::pollFallbackHead() {
    const http::State st = client_.step();
    if (st == http::State::Running || st == http::State::Idle) return;
    if (st == http::State::Failed) return failGame(client_.error());
    const int status = client_.status();
    if (status == 404) return fallbackMiss();  // not in this region folder
    if (status == 200) {
        const std::string etag = client_.header("etag"), size = client_.header("content-length");
        if (!etag.empty() && !size.empty()) validator_ = "gametdb:" + etag + "|" + size;
    }
    const auto it = db_.find(target_);
    if (!validator_.empty() && !localSha_.empty() && it != db_.end() && it->second.remote == validator_ && it->second.local == localSha_) {
        ++progress_.counts.same;  // same image on the server, same file here
        return finishGame();
    }
    progress_.phase = Phase::Downloading;
    client_.start(fallbackUrl(), kMaxImageBytes);
    stage_ = Stage::Fallback;
}

void Sync::pollFallback() {
    const http::State st = client_.step();
    const http::Progress pr = client_.progress();
    progress_.bytes = pr.done;
    progress_.bytesTotal = pr.total;
    if (st == http::State::Running || st == http::State::Idle) return;
    if (st == http::State::Failed) return failGame(client_.error());
    if (client_.status() == 404) return fallbackMiss();
    if (client_.status() != 200) return failGame("HTTP " + std::to_string(client_.status()));
    const std::vector<std::uint8_t> body = client_.take();
    std::vector<std::uint8_t> framed;
    if (!frame::fit(body, frame::kSize, framed)) {
        // Some TheGamesDB thumbnails are progressive JPEGs stb cannot read; the "medium" rendition of the same art is.
        // ponytail: such a game fetches its small thumbnail again on every run; record the size that worked if it grows.
        const auto thumb = searchedUrl_.find("/images/thumb/");
        if (thumb == std::string::npos) return failGame("not a usable image");
        searchedUrl_.replace(thumb, 14, "/images/medium/");
        return startFallback();
    }
    store(framed, validator_, true);
}

}  // namespace coversync
