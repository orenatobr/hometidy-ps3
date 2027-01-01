// HomeTidy screens and navigation.
#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "coversync.h"
#include "gfx.h"
#include "library.h"
#include "platform.h"
#include "refresh.h"
#include "sorter.h"
#include "tasks.h"

class App {
public:
    enum class Screen { Loading, Home, SortPreview, SortConfirm, SortDone, Mark, Covers, Update, Message };

    /// Args:
    ///     canvas: Drawing surface; must outlive the app.
    ///     env: Storage locations from platform::init().
    ///     http: HTTP client for the cover update and for asking webMAN to refresh; the platform's when null.
    App(gfx::Canvas& canvas, platform::Env env, std::unique_ptr<http::Client> http = nullptr);

    /// The clock line of the home screen: "Clock  2027-01-01 12:34  UTC-03:00 (summer time)  synced with pool.ntp.org".
    ///
    /// Args:
    ///     clock: The app clock.
    ///     local: Local time by that clock.
    static std::string clockText(const ntp::Clock& clock, const ntp::Local& local);

    /// Warning for a console clock that is 5 minutes or more from the true time ("... off by 2 h 03 min ..."), or empty.
    static std::string clockSkewText(const ntp::Clock& clock);

    /// Handles one frame of input.
    void update(const platform::Input& in);
    /// Draws the current screen.
    void draw();
    /// True once after something changed that needs a new frame.
    bool takeDirty();
    bool wantsQuit() const { return quit_; }
    Screen screen() const { return screen_; }

private:
    struct Cover {
        std::shared_ptr<gfx::Texture> tex;
        tasks::CoverState state = tasks::CoverState::Unreadable;
        bool loading = false;  ///< Not decoded yet (frame budget spent); drawn as a blank tile.
    };
    enum class Btn { Confirm, Back, Triangle, Square, L1, R1, L2, R2, DPad };
    struct Hint {
        Btn btn;
        std::string label;
    };

    // lifecycle
    void load();
    void scanGames();
    int ntfsGames() const;
    /// Where the app keeps its own copy of an NTFS game's cover (see tasks::rememberCover).
    std::string masterCover(const library::Game& g) const;
    // screens: update + draw
    void updateHome(const platform::Input& in);
    void drawHome();
    void enterSort();
    void updateSort(const platform::Input& in);
    void drawSort();
    void updateConfirm(const platform::Input& in);
    void drawConfirm();
    void applySort();
    void drawDone();
    void enterMark();
    void updateMark(const platform::Input& in);
    void drawMark();
    void toggleMark();
    void enterCovers();
    void updateCovers(const platform::Input& in);
    void drawCovers();
    void startCovers();
    void linkIcons();
    void enterUpdate();
    void updateUpdate(const platform::Input& in);
    void drawUpdate();
    void startUpdate();
    void finishUpdate();
    void loadListStats();                                   ///< Reads the game list and counts its games and the moves a sort would make.
    std::string coverFor(const std::string& base) const;    ///< Cover next to a game image ("/dev_hdd0/PS3ISO/A"), empty when there is none.
    std::string failureText() const;
    std::optional<tasks::SortPlan> planSort(const std::string& xml) const;  ///< tasks::planSort with the title ids read from the game folders.
    void drawBar(int x, int y, int w, double fraction, bool unknown);
    void drawMessage();
    // shared pieces
    void header(const std::string& subtitle);
    void hints(const std::vector<Hint>& items);
    int drawButton(Btn b, int x, int y);
    void toastDraw();
    void toast(const std::string& text, gfx::Color color);
    void showMessage(const std::string& title, const std::string& body, gfx::Color color, Screen back);
    /// Cached cover. A miss decodes the image unless `urgent` is false and this frame's decode budget is spent;
    /// then a blank "loading" cover comes back and the next frame is requested.
    Cover& cover(const library::Game& g, bool urgent = true);
    void dropCover(const std::string& path);
    std::string statusText(tasks::Status s) const;
    const library::Game* currentGame() const;
    std::vector<int> tabGames() const;

    gfx::Canvas& c_;
    platform::Env env_;
    Screen screen_ = Screen::Loading;
    bool quit_ = false;
    bool dirty_ = true;
    int frame_ = 0;
    Screen lastLogged_ = Screen::Message;  ///< Last screen written to the log.
    int busy_ = 0;  ///< Frames to wait so the "Working..." overlay shows before a slow job.

    // data
    std::vector<sorter::Rule> rules_;
    std::string xmlText_;
    int listGames_ = 0;
    int listMoves_ = 0;
    std::vector<library::Game> games_;  ///< Sorted like the list, covers or not.
    std::vector<library::Platform> tabs_;
    std::map<std::string, Cover> covers_;
    int decodeBudget_ = 0;  ///< Cover decodes still allowed in the frame being drawn.

    // home
    int homeFocus_ = 0;
    // sort
    std::optional<tasks::SortPlan> plan_;
    int segSel_ = 0;
    int rowSel_ = 0;
    tasks::Result sortResult_;
    bool recheckOk_ = false;
    // mark
    int tab_ = 0;
    int markSel_ = 0;
    int markScroll_ = 0;
    // covers
    std::unique_ptr<http::Client> http_;
    std::unique_ptr<coversync::Sync> sync_;
    // update games
    std::unique_ptr<refresh::Refresher> refresher_;
    bool updateFinished_ = false;  ///< finishUpdate() ran for the current refresher_.
    int iconsLinked_ = 0;          ///< Game list icons linked by the last linkIcons().
    bool iconsFailed_ = false;     ///< The game list could not be updated.
    // message / toast
    std::string msgTitle_, msgBody_;
    gfx::Color msgColor_ = gfx::theme::red;
    Screen msgBack_ = Screen::Home;
    std::string toastText_;
    gfx::Color toastColor_ = gfx::theme::green;
    int toastFrames_ = 0;
};
