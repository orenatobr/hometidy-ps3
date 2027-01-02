// Host-side tests for the pure logic (no console needed). Run with tests/run.sh.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "app.h"
#include "badge.h"
#include "coversync.h"
#include "covers.h"
#include "default_rules.h"
#include "frame.h"
#include "fsx.h"
#include "gfx.h"
#include "isoinfo.h"
#include "bootsync.h"
#include "library.h"
#include "mygames.h"
#include "ntp.h"
#include "ntp_udp.h"
#include "platform.h"
#include "refresh.h"
#include "sha1.h"
#include "sorter.h"
#include "tasks.h"

static int g_failed = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            ++g_failed;                                                 \
        }                                                               \
    } while (0)

#define CHECK_EQ(a, b)                                                                                  \
    do {                                                                                                \
        const auto va_ = (a);                                                                           \
        const auto vb_ = (b);                                                                           \
        if (!(va_ == vb_)) {                                                                            \
            std::printf("FAIL %s:%d  %s == %s\n", __FILE__, __LINE__, #a, #b);                           \
            ++g_failed;                                                                                 \
        }                                                                                               \
    } while (0)

using Bytes = std::vector<std::uint8_t>;

// ---------------------------------------------------------------- sorter --

static std::vector<sorter::Rule> rules() { return sorter::parseRules(kDefaultRules); }

static std::vector<std::string> sortTitles(std::vector<std::string> titles) {
    const auto r = rules();
    std::stable_sort(titles.begin(), titles.end(), [&](const std::string& a, const std::string& b) {
        return sorter::less(sorter::makeKey(a, r), sorter::makeKey(b, r));
    });
    return titles;
}

static void testNormalize() {
    CHECK_EQ(sorter::normalize("Ratchet & Clank"), std::string("ratchet clank"));
    CHECK_EQ(sorter::normalize("The Sly Collection"), std::string("sly collection"));
    CHECK_EQ(sorter::normalize("Luigi's Mansion"), std::string("luigis mansion"));
    CHECK_EQ(sorter::normalize("Pok\xC3\xA9mon"), std::string("pokemon"));
    CHECK_EQ(sorter::normalize("PLAYSTATION\xC2\xAE" "3"), std::string("playstation 3"));
}

static void testCleanTitle() {
    CHECK_EQ(sorter::cleanTitle("Alpha Protocol (USA) (En,Fr,De,Es,It)"), std::string("Alpha Protocol"));
    CHECK_EQ(sorter::cleanTitle("Infamous (USA) (En,Fr,Es) (v02.00)"), std::string("Infamous"));
    CHECK_EQ(sorter::cleanTitle("Game [!] (Europe)"), std::string("Game"));
    CHECK_EQ(sorter::cleanTitle("Final Fantasy VII (USA) (Disc 2)"), std::string("Final Fantasy VII (Disc 2)"));
    CHECK_EQ(sorter::cleanTitle("(USA)"), std::string("(USA)"));  // never empty
    CHECK_EQ(sorter::cleanTitle("Broken (tag"), std::string("Broken (tag"));
    CHECK_EQ(sorter::prettyTitle("God of War - Ascension (USA)"), std::string("God of War: Ascension"));
    // Redump writes the article last ("Evil Within, The"): it goes back to the front, before a subtitle or a disc too
    CHECK_EQ(sorter::cleanTitle("Evil Within, The (USA) (En,Fr,Es)"), std::string("The Evil Within"));
    CHECK_EQ(sorter::cleanTitle("Elder Scrolls V, The - Skyrim (USA, Asia) (En,Fr,Es)"), std::string("The Elder Scrolls V - Skyrim"));
    CHECK_EQ(sorter::cleanTitle("Legend of Dragoon, The (USA, Canada) (Disc 1)"), std::string("The Legend of Dragoon (Disc 1)"));
    CHECK_EQ(sorter::prettyTitle("Elder Scrolls IV, The - Oblivion (USA)"), std::string("The Elder Scrolls IV: Oblivion"));
    CHECK_EQ(sorter::cleanTitle("Hello, Theodore (USA)"), std::string("Hello, Theodore"));  // only a whole word
}

static void testRules() {
    const auto r = sorter::parseRules("# c\nfoo bar | Series X | 2010-04\nbaz | y | 1999  # c\nbad line\n");
    CHECK_EQ(r.size(), size_t(2));
    CHECK_EQ(r[0].date, 201004);
    CHECK_EQ(r[1].date, 199900);
    CHECK_EQ(r[1].series, std::string("y"));
    CHECK(rules().size() > 200);
}

static void testSeriesOrder() {
    // Series sort under their own name; inside a series the release date decides.
    using V = std::vector<std::string>;
    CHECK_EQ(sortTitles({"LittleBigPlanet 3 (USA)", "LittleBigPlanet (USA)", "LittleBigPlanet Karting (USA)",
                         "LittleBigPlanet 2 (USA)"}),
             (V{"LittleBigPlanet (USA)", "LittleBigPlanet 2 (USA)", "LittleBigPlanet 3 (USA)",
                "LittleBigPlanet Karting (USA)"}));
    CHECK_EQ(sortTitles({"Ratchet & Clank - Into the Nexus (USA)", "Ratchet & Clank Future - A Crack in Time (USA)",
                         "Ratchet & Clank Future - Tools of Destruction (USA)"}),
             (V{"Ratchet & Clank Future - Tools of Destruction (USA)", "Ratchet & Clank Future - A Crack in Time (USA)",
                "Ratchet & Clank - Into the Nexus (USA)"}));
    CHECK_EQ(sortTitles({"Silent Hill - Downpour (USA)", "Silent Hill - Homecoming (USA)"}),
             (V{"Silent Hill - Homecoming (USA)", "Silent Hill - Downpour (USA)"}));
    CHECK_EQ(sortTitles({"Tales of Xillia 2 (USA)", "Tales of Xillia (USA)", "Tales of Graces f (USA)",
                         "Tales of Symphonia Chronicles (USA)"}),
             (V{"Tales of Symphonia Chronicles (USA)", "Tales of Graces f (USA)", "Tales of Xillia (USA)",
                "Tales of Xillia 2 (USA)"}));
    // whole words only: "god of war ii" must not catch "god of war iii"
    CHECK_EQ(sortTitles({"God of War III", "God of War II", "God of War"}), (V{"God of War", "God of War II", "God of War III"}));
    // unlisted sequels stay together and ordered by number, a subtitle without number goes first
    CHECK_EQ(sortTitles({"Zork 3", "Zork: Grand Inquisitor", "Zork 2", "Alpha"}),
             (V{"Alpha", "Zork: Grand Inquisitor", "Zork 2", "Zork 3"}));
    // multi disc
    CHECK_EQ(sortTitles({"Fake Game (Disc 2)", "Fake Game (Disc 1)"}), (V{"Fake Game (Disc 1)", "Fake Game (Disc 2)"}));
    // the user rules win over the built-in table
    auto user = sorter::parseRules("god of war | zzz | 2000\n");
    for (const auto& x : rules()) user.push_back(x);
    CHECK_EQ(sorter::makeKey("God of War", user).series, std::string("zzz"));
}

// Final Fantasy Tactics is not a numbered Final Fantasy: it is a title of its own, so the alphabetical order of the
// series names places it, not the release dates of Final Fantasy VII to XIV.
static void testFinalFantasyTactics() {
    using V = std::vector<std::string>;
    const auto r = rules();
    CHECK_EQ(sorter::makeKey("Final Fantasy Tactics (USA)", r).series, std::string("final fantasy tactics"));
    CHECK_EQ(sorter::makeKey("Final Fantasy VII (USA) (Disc 1)", r).series, std::string("final fantasy"));
    CHECK_EQ(sortTitles({"Final Fantasy Tactics (USA)", "Final Fantasy XIV (USA)", "Final Fantasy VIII (USA) (Disc 1)",
                         "Final Fantasy IX (USA) (Disc 1)", "Final Fantasy VII (USA) (Disc 1)", "Final Fantasy X (USA)", "Folklore (USA)"}),
             (V{"Final Fantasy VII (USA) (Disc 1)", "Final Fantasy VIII (USA) (Disc 1)", "Final Fantasy IX (USA) (Disc 1)",
                "Final Fantasy X (USA)", "Final Fantasy XIV (USA)", "Final Fantasy Tactics (USA)", "Folklore (USA)"}));
}

// The classic Tomb Raiders are ordered by release date: the title that carries no number ("The Last Revelation")
// must not jump ahead of II and III the way an unlisted subtitle without a number does.
static void testTombRaiderOrder() {
    using V = std::vector<std::string>;
    const V byDate = {"Tomb Raider (USA)", "Tomb Raider II - Starring Lara Croft (USA)",
                      "Tomb Raider III - Adventures of Lara Croft (USA)", "Tomb Raider - The Last Revelation (USA)",
                      "Tomb Raider Chronicles (USA)", "Tomb Raider - The Angel of Darkness (USA)", "Tomb Raider Legend",
                      "Tomb Raider Anniversary", "Tomb Raider Underworld", "Tomb Raider Trilogy"};
    V shuffled = byDate;
    std::reverse(shuffled.begin(), shuffled.end());
    CHECK_EQ(sortTitles(shuffled), byDate);
    // the names the console shows (the hyphen turned into a colon, the "The" kept)
    CHECK_EQ(sortTitles({"Tomb Raider: The Last Revelation", "Tomb Raider III: Adventures of Lara Croft", "Tomb Raider II: Starring Lara Croft",
                         "Tomb Raider"}),
             (V{"Tomb Raider", "Tomb Raider II: Starring Lara Croft", "Tomb Raider III: Adventures of Lara Croft",
                "Tomb Raider: The Last Revelation"}));
    // they stay together, between Tom Clancy and Tony Hawk
    CHECK_EQ(sortTitles({"Tony Hawk's Pro Skater", "Tomb Raider II", "Tekken 3", "Tomb Raider"}),
             (V{"Tekken 3", "Tomb Raider", "Tomb Raider II", "Tony Hawk's Pro Skater"}));
}

// Same defect as Tomb Raider, found in the user's PS1 list: a title without a number in its name ("Year of the Dragon",
// "Mythologies") used to jump ahead of the numbered ones, so Spyro 3 came before Spyro 2.
static void testPs1SequelsWithoutNumbers() {
    using V = std::vector<std::string>;
    CHECK_EQ(sortTitles({"Spyro: Year of the Dragon", "Spyro 2: Ripto's Rage!", "Spyro the Dragon"}),
             (V{"Spyro the Dragon", "Spyro 2: Ripto's Rage!", "Spyro: Year of the Dragon"}));
    CHECK_EQ(sortTitles({"Mortal Kombat Mythologies: Sub-Zero", "Mortal Kombat Trilogy"}),
             (V{"Mortal Kombat Trilogy", "Mortal Kombat Mythologies: Sub-Zero"}));
}

// The list shown by the user's console: the new order must be the expected one.
// Crash Bandicoot: "Warped" has no number in its name, so it jumped ahead of Crash Bandicoot 2 (the same defect as Spyro and Tomb Raider).
static void testCrashBandicootOrder() {
    using V = std::vector<std::string>;
    const V byDate = {"Crash Bandicoot (USA)", "Crash Bandicoot 2 - Cortex Strikes Back (USA)", "Crash Bandicoot - Warped (USA)", "Crash Bash (USA)"};
    V shuffled = byDate;
    std::reverse(shuffled.begin(), shuffled.end());
    CHECK_EQ(sortTitles(shuffled), byDate);
    CHECK_EQ(sortTitles({"Crash Bandicoot - Warped (USA)", "Crash Bandicoot 2 - Cortex Strikes Back (USA)", "Crash Bandicoot (USA)"}),
             (V{"Crash Bandicoot (USA)", "Crash Bandicoot 2 - Cortex Strikes Back (USA)", "Crash Bandicoot - Warped (USA)"}));
    // the name some dumps use, and the names the console shows
    CHECK_EQ(sortTitles({"Crash Bandicoot 3: Warped", "Crash Bandicoot 2: Cortex Strikes Back", "Crash Bandicoot"}),
             (V{"Crash Bandicoot", "Crash Bandicoot 2: Cortex Strikes Back", "Crash Bandicoot 3: Warped"}));
    // Crash Team Racing keeps its place after the platformers, as before
    CHECK_EQ(sortTitles({"CTR - Crash Team Racing (USA)", "Crash Bandicoot - Warped (USA)", "Crash Bandicoot (USA)"}),
             (V{"Crash Bandicoot (USA)", "Crash Bandicoot - Warped (USA)", "CTR - Crash Team Racing (USA)"}));
}

static void testUserLibrary() {
    const std::vector<std::string> shelf = {
        "Alpha Protocol (USA) (En,Fr,De,Es,It)", "Drakengard 3 (USA) (En,Fr)", "Enchanted Arms (USA)",
        "Eternal Sonata (USA) (En,Fr)", "Folklore (USA) (En,Fr,De,Es,It)", "God of War - Ascension (USA) (En,Fr,Es,Pt)",
        "Guitar Hero III: Legends of Rock", "Heavenly Sword (USA) (En,Fr,De,Es,It)", "Infamous (USA) (En,Fr,Es) (v02.00)",
        "Infamous 2 (USA) (En,Fr,Es,Pt) (v02.00)", "Killzone 2 (USA) (En,Fr,De,Es,It,Nl,Pt,Sv,No,Da,Fi,Pl,Ru)",
        "Killzone 3 (USA, Brazil) (En,Ja,Fr,De,Es,It,Nl,Pt,Sv,No,Da,Fi,Zh,Ko,Pl,Ru,Tr)",
        "LittleBigPlanet (USA) (En,Ja,Fr,De,Es,It,Nl,Pt,Sv,No,Da,Fi,Zh,Ko) (v02.00)",
        "LittleBigPlanet 2 (USA) (En,Fr,Es,Pt)", "LittleBigPlanet 3 (USA) (En,Fr)",
        "LittleBigPlanet Karting (USA, Brazil) (En,Fr,Es,Pt)", "PlayStation All-Stars Battle Royale (USA) (En,Fr,Es,Pt)",
        "Puppeteer (USA) (En,Fr,Es,Pt)", "Ratchet & Clank - Into the Nexus (USA) (En,Fr,Es)",
        "Ratchet & Clank Future - A Crack in Time (USA) (En,Fr,Es)",
        "Ratchet & Clank Future - Tools of Destruction (USA) (En,Ja,Fr,De,Es,It,Nl,Pt,Sv,No,Da,Fi,Zh,Ko) (v02.00)",
        "Resistance - Fall of Man (USA) (En,Ja,Fr,De,Es,It,Nl,Pt,Ko)", "Resistance 2 (USA) (En,Ja,Fr,De,Es,It,Nl,Pt,Sv,No,Da,Fi,Ko)",
        "Resistance 3 (USA) (En,Fr,Es)", "Silent Hill - Downpour (USA, Asia) (En,Fr,De,Es,It,Pt)",
        "Silent Hill - Homecoming (USA) (En,Fr,De,Es,It)", "Sorcery (USA) (En,Fr,Es)", "Tales of Graces f (USA)",
        "Tales of Xillia (USA) (En,Fr,Es)", "Tales of Xillia 2 (USA) (En,Fr,Es)",
        "White Knight Chronicles II (USA) (En,Fr,Es)", "Yakuza - Dead Souls (USA)",
        "Sly Cooper - Thieves in Time (USA) (En,Fr,Es,Pt)"};
    std::vector<std::string> shuffled = shelf;
    std::reverse(shuffled.begin(), shuffled.end());
    const auto sorted = sortTitles(shuffled);
    const std::vector<std::string> want = {
        "Alpha Protocol", "Drakengard 3", "Enchanted Arms", "Eternal Sonata", "Folklore", "God of War", "Guitar Hero",
        "Heavenly Sword", "Infamous", "Infamous 2", "Killzone 2", "Killzone 3", "LittleBigPlanet", "LittleBigPlanet 2",
        "LittleBigPlanet 3", "LittleBigPlanet Karting", "PlayStation All-Stars", "Puppeteer", "Tools of Destruction",
        "A Crack in Time", "Into the Nexus", "Fall of Man", "Resistance 2", "Resistance 3", "Homecoming", "Downpour",
        "Sly Cooper", "Sorcery", "Graces f", "Xillia (USA)", "Xillia 2", "White Knight Chronicles II", "Yakuza"};
    CHECK_EQ(sorted.size(), want.size());
    for (std::size_t i = 0; i < sorted.size() && i < want.size(); ++i) {
        if (sorted[i].find(want[i]) == std::string::npos) {
            std::printf("FAIL user library position %zu: got '%s', wanted '%s'\n", i, sorted[i].c_str(), want[i].c_str());
            ++g_failed;
        }
    }
}

// ------------------------------------------------------- real console list --

// tests/library_titles.txt: "list|title" for each game of the console (PS3, PS2, PS1), the title being what the sorter
// reads (the file name of an NTFS game, the title of the game list for the others).
static std::vector<std::pair<std::string, std::string>> libraryTitles() {
    std::vector<std::pair<std::string, std::string>> out;
    std::string text;
    fsx::readFile("tests/library_titles.txt", text);
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        const auto bar = line.find('|');
        if (!line.empty() && line[0] != '#' && bar != std::string::npos) out.emplace_back(line.substr(0, bar), line.substr(bar + 1));
    }
    return out;
}

static std::vector<std::string> sortedList(const std::string& list) {
    std::vector<std::string> titles;
    for (const auto& g : libraryTitles()) {
        if (g.first == list) titles.push_back(g.second);
    }
    return sortTitles(titles);
}

// The titles containing each text appear one right after the other, in the order given: one franchise, by date.
static void checkOrder(const std::string& list, const std::vector<std::string>& parts) {
    const auto sorted = sortedList(list);
    long last = -1;
    for (const std::string& part : parts) {
        long found = -1;
        for (std::size_t i = 0; i < sorted.size() && found < 0; ++i) {
            if (sorted[i].find(part) != std::string::npos) found = static_cast<long>(i);
        }
        // a game with several discs takes several lines: the next game may start later, never earlier or apart
        const bool apart = last >= 0 && found > last + 1 && sorted[static_cast<std::size_t>(last + 1)].find(sorted[static_cast<std::size_t>(last)].substr(0, 12)) == std::string::npos;
        if (found < 0 || found <= last || apart) {
            std::printf("FAIL %s list: '%s' is %s\n", list.c_str(), part.c_str(), found < 0 ? "missing" : apart ? "apart from the franchise" : "out of order");
            ++g_failed;
            return;
        }
        last = found;
    }
}

// Games of a franchise sit together and follow the release date; a tie goes to the name.
static void testFranchiseOrder() {
    CHECK(libraryTitles().size() > 300);
    checkOrder("ps2", {"Grand Theft Auto III", "Grand Theft Auto - Vice City", "Grand Theft Auto - San Andreas"});
    checkOrder("ps2", {"Onimusha - Warlords", "Onimusha 2", "Onimusha - Blade Warriors", "Onimusha 3", "Onimusha - Dawn of Dreams"});
    checkOrder("ps2", {"Ys - The Ark of Napishtim", "Ys V"});
    checkOrder("ps2", {"Suikoden III", "Suikoden IV", "Suikoden V"});
    checkOrder("ps2", {"Yakuza (USA)", "Yakuza 2"});
    checkOrder("ps2", {"Shin Megami Tensei - Nocturne", "Shin Megami Tensei - Persona 3", "Shin Megami Tensei - Persona 4"});
    checkOrder("ps2", {"Mega Man X7", "Mega Man X8"});
    // the Director's Cut is the remake of the first Tales of Destiny: it goes before the sequel
    checkOrder("ps2", {"Tales of Destiny - Directors Cut", "Tales of Destiny 2"});
    checkOrder("psx", {"Crash Bandicoot (USA)", "Crash Bandicoot 2", "Crash Bandicoot - Warped", "CTR - Crash Team Racing"});
    checkOrder("psx", {"Blood Omen - Legacy of Kain", "Legacy of Kain - Soul Reaver"});
    checkOrder("psx", {"Suikoden (USA)", "Suikoden II"});
    checkOrder("psx", {"Tales of Destiny (USA)", "Tales of Destiny II"});
    checkOrder("psx", {"Mega Man 8", "Mega Man Legends (USA)", "Mega Man Legends 2", "Mega Man X4", "Mega Man X5", "Mega Man X6"});
    checkOrder("ps3", {"Elder Scrolls IV, The - Oblivion", "Elder Scrolls V, The - Skyrim"});
    checkOrder("ps3", {"Legend of Heroes, The - Trails of Cold Steel (USA)", "Legend of Heroes, The - Trails of Cold Steel II"});
    checkOrder("ps3", {"Dragon's Dogma (USA", "Dragon's Dogma - Dark Arisen"});
    checkOrder("ps3", {"Grand Theft Auto - San Andreas", "Grand Theft Auto IV", "Grand Theft Auto V"});
    // the order asked for the console list (goal of 2026-12-27): the games of a franchise in the order of the series
    checkOrder("ps3", {"Batman - Arkham Asylum", "Batman - Arkham City", "Batman - Arkham Origins"});
    checkOrder("ps3", {"Devil May Cry 4", "Devil May Cry - HD Collection", "DmC - Devil May Cry"});
    checkOrder("ps3", {"Dragon Age - Origins", "Dragon Age II", "Dragon Age - Inquisition"});
    checkOrder("ps3", {"Final Fantasy X + X-2", "Final Fantasy XIII (", "Final Fantasy XIII-2", "Lightning Returns"});
    checkOrder("ps3", {"Metal Gear Solid - HD Collection", "Metal Gear Solid V - Ground Zeroes",
                       "Metal Gear Solid V - The Phantom Pain", "Metal Gear Rising"});
    checkOrder("ps3", {"Ninja Gaiden Sigma (", "Ninja Gaiden Sigma 2", "Ninja Gaiden 3", "Yaiba - Ninja Gaiden Z"});
    checkOrder("ps3", {"Prince of Persia Trilogy", "Prince of Persia (", "Prince of Persia - The Forgotten Sands"});
    checkOrder("ps3", {"Resident Evil 5", "Resident Evil 6", "Resident Evil - Revelations (", "Resident Evil - Revelations 2"});
    checkOrder("ps3", {"Silent Hill - HD Collection", "Silent Hill - Homecoming", "Silent Hill - Downpour"});
    checkOrder("ps3", {"Sonic & Sega All-Stars Racing", "Sonic & All-Stars Racing Transformed"});
    checkOrder("ps3", {"Tales of Symphonia Chronicles", "Tales of Graces f", "Tales of Xillia (", "Tales of Xillia 2", "Tales of Zestiria"});

    // the same title read from the disc (capitals, a colon) and from the dump name is one series
    const auto r = rules();
    CHECK_EQ(sorter::makeKey("THE LEGEND OF HEROES: TRAILS OF COLD STEEL II", r).series,
             sorter::makeKey("Legend of Heroes, The - Trails of Cold Steel (USA)", r).series);
    CHECK_EQ(sorter::makeKey("Elder Scrolls IV, The - Oblivion (USA)", r).series, std::string("elder scrolls"));
    CHECK_EQ(sorter::makeKey("Evil Within, The (USA) (En,Fr,Es)", r).series, std::string("evil within"));
}

// A game the table does not know sorts before its dated series mates (no date), so a series that mixes the two
// is a game missing from the table: every series of the console list is dated for all its games, or for none.
static void testNoHalfDatedSeries() {
    const auto r = rules();
    std::map<std::string, std::pair<int, int>> seen;  // list|series -> {dated, undated}
    for (const auto& g : libraryTitles()) {
        const sorter::Key k = sorter::makeKey(g.second, r);
        auto& n = seen[g.first + "|" + k.series];
        (k.date ? n.first : n.second)++;
    }
    for (const auto& s : seen) {
        if (s.second.first && s.second.second) {
            std::printf("FAIL half dated series: %s (%d dated, %d without a date)\n", s.first.c_str(), s.second.first, s.second.second);
            ++g_failed;
        }
    }
}

// ------------------------------------------------------------- mygames --

static std::string entry(const std::string& key, const std::string& title, const std::string& file) {
    return "<T key=\"" + key + "\" include=\"inc\"><P key=\"icon\"><>/dev_hdd0/PS3ISO/" + file +
           ".png</></P><P key=\"title\"><>" + title + "</></P><P key=\"module_action\"><>/mount_ps3/dev_hdd0/PS3ISO/" +
           file + ".iso</></P><P key=\"info\"><>hdd0/PS3ISO</></P></T>";
}

static std::string tag(const std::string& key) {
    return "<I class=\"type:x-xmb/module-action\" key=\"" + key + "\" attr=\"" + key + "\"/>";
}

static std::string sampleXml(const std::vector<std::pair<std::string, std::string>>& games,
                             const std::vector<std::string>& order) {
    std::string x = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><X version=\"1.0\"><V id=\"seg_mygames\"><A><T key=\"wm_ps3\">"
                    "<P key=\"title\"><>PLAYSTATION\xC2\xAE" "3</></P><P key=\"info\"><>3 Jogos PS3</></P></T></A><I>"
                    "<Q class=\"type:x-xmb/folder-pixmap\" key=\"wm_ps3\" attr=\"wm_ps3\" src=\"#seg_wm_ps3_items\"/></I></V>"
                    "<V id=\"seg_wm_ps3_items\"><A><T key=\"inc\"><P key=\"module_name\"><>idle_plugin</></P></T>";
    for (const auto& g : games) x += entry(g.first, g.second, g.second);
    x += "</A><I>";
    for (const auto& k : order) x += tag(k);
    x += "</I></V></X>";
    return x;
}

static void testBalanced() {
    CHECK(mygames::balanced("<A><P key=\"t\"><>x</></P></A>"));
    CHECK(!mygames::balanced("<A><P></A>"));
    CHECK(!mygames::balanced("<A>"));
    CHECK(!mygames::balanced("<A></B>"));
    CHECK(mygames::balanced("<?xml version=\"1.0\"?><X><I a=\"1\"/></X>"));
}

static void testMygames() {
    const auto xml = sampleXml({{"0001", "Zeta"}, {"0002", "Alpha &amp; Beta"}, {"0003", "Mid"}}, {"0001", "0002", "0003"});
    const auto list = mygames::List::parse(xml);
    CHECK(list.has_value());
    if (!list) return;
    CHECK_EQ(list->segments().size(), size_t(1));
    const auto& seg = list->segments()[0];
    CHECK_EQ(seg.id, std::string("seg_wm_ps3_items"));
    CHECK_EQ(seg.platform, std::string("ps3"));
    CHECK_EQ(seg.games.size(), size_t(3));
    CHECK_EQ(seg.games[1].title, std::string("Alpha & Beta"));  // entities decoded
    CHECK_EQ(seg.games[1].icon, std::string("/dev_hdd0/PS3ISO/Alpha & Beta.png"));
    CHECK_EQ(seg.games[0].action, std::string("/mount_ps3/dev_hdd0/PS3ISO/Zeta.iso"));

    const auto out = list->reordered(0, {"0002", "0003", "0001"});
    CHECK(out.has_value());
    if (out) {
        CHECK_EQ(out->size(), xml.size());  // a permutation keeps the length
        CHECK(*out == sampleXml({{"0001", "Zeta"}, {"0002", "Alpha &amp; Beta"}, {"0003", "Mid"}}, {"0002", "0003", "0001"}));
        const auto again = mygames::List::parse(*out);
        CHECK(again.has_value());
        if (again) CHECK_EQ(again->segments()[0].games[0].key, std::string("0002"));
    }
    // not a permutation
    CHECK(!list->reordered(0, {"0002", "0003"}).has_value());
    CHECK(!list->reordered(0, {"0002", "0002", "0001"}).has_value());
    CHECK(!list->reordered(0, {"0002", "0003", "9999"}).has_value());
    CHECK(!list->reordered(5, {"0002"}).has_value());
    // unchanged order gives back the same text
    const auto same = list->reordered(0, {"0001", "0002", "0003"});
    CHECK(same.has_value() && *same == xml);

    // broken input
    CHECK(!mygames::List::parse("<X></X>").has_value());
    CHECK(!mygames::List::parse(sampleXml({{"0001", "A"}}, {"0001", "0777"})).has_value());   // order tag without definition
    CHECK(!mygames::List::parse(sampleXml({{"0001", "A"}}, {"0001", "0001"})).has_value());   // repeated key
    CHECK(!mygames::List::parse(xml.substr(0, xml.size() - 6)).has_value());                  // unbalanced
    CHECK_EQ(mygames::platformLabel("psx"), std::string("PS1"));
}

static void testRealXml() {
    const char* path = std::getenv("HOMETIDY_REAL_XML");
    if (!path) return;
    std::string text;
    CHECK(fsx::readFile(path, text));
    const auto list = mygames::List::parse(text);
    CHECK(list.has_value());
    if (!list) return;
    const auto r = rules();
    for (std::size_t s = 0; s < list->segments().size(); ++s) {
        std::vector<mygames::Game> games = list->segments()[s].games;
        std::stable_sort(games.begin(), games.end(), [&](const auto& a, const auto& b) {
            return sorter::less(sorter::makeKey(a.title, r), sorter::makeKey(b.title, r));
        });
        std::vector<std::string> order;
        for (const auto& g : games) order.push_back(g.key);
        const auto out = list->reordered(s, order);
        CHECK(out.has_value());
        if (out) CHECK_EQ(out->size(), text.size());
        std::printf("real xml %s:\n", list->segments()[s].id.c_str());
        for (const auto& g : games) std::printf("  %s\n", sorter::prettyTitle(g.title).c_str());
    }
}


// ----------------------------------------------------------------- badge --

// A 160x160 test cover: smooth colours, fully opaque.
static badge::Image makeCover(int w = 160, int h = 160, int alpha = 255) {
    badge::Image im;
    im.w = w;
    im.h = h;
    im.rgba.resize(std::size_t(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            std::uint8_t* p = &im.rgba[(std::size_t(y) * w + x) * 4];
            p[0] = std::uint8_t(40 + x * 120 / w);
            p[1] = std::uint8_t(60 + y * 100 / h);
            p[2] = std::uint8_t(200 - x * 80 / w);
            p[3] = std::uint8_t(alpha);
        }
    }
    return im;
}

static int maxDiff(const badge::Image& a, const badge::Image& b) {
    int worst = 0;
    for (std::size_t i = 0; i < a.rgba.size(); ++i) worst = std::max(worst, std::abs(int(a.rgba[i]) - int(b.rgba[i])));
    return worst;
}

static void testBadge() {
    const auto box = badge::boxFor(160, 160);
    CHECK_EQ(box.side, 24);
    CHECK_EQ(box.x, 6);
    CHECK_EQ(badge::boxFor(1024, 1024).side, 153);

    badge::Image plain = makeCover();
    CHECK(!badge::isMarked(plain));
    badge::Image marked = plain;
    badge::apply(marked);
    CHECK(badge::isMarked(marked));
    CHECK(maxDiff(plain, marked) > 100);
    // pixels far from the badge are untouched
    CHECK(std::equal(plain.rgba.begin() + (100 * 160 + 100) * 4, plain.rgba.begin() + (100 * 160 + 100) * 4 + 4,
                     marked.rgba.begin() + (100 * 160 + 100) * 4));
    // fill colour and the white check
    const std::uint8_t* fill = &marked.rgba[((box.y + 3) * 160 + box.x + box.side / 2) * 4];
    CHECK(fill[0] == 27 && fill[1] == 158 && fill[2] == 50 && fill[3] == 230);

    // transparent covers (the framed icons) are marked too
    badge::Image clear = makeCover(160, 160, 0);
    badge::apply(clear);
    CHECK(badge::isMarked(clear));

    // lossless round trip, and the badge survives JPEG compression
    std::vector<std::uint8_t> png, jpg;
    CHECK(badge::encode(marked, badge::Format::Png, png));
    CHECK_EQ(badge::sniff(png), badge::Format::Png);
    badge::Image back;
    CHECK(badge::decode(png, back));
    CHECK(back.rgba == marked.rgba);
    CHECK(badge::encode(marked, badge::Format::Jpeg, jpg));
    CHECK_EQ(badge::sniff(jpg), badge::Format::Jpeg);
    badge::Image jback;
    CHECK(badge::decode(jpg, jback));
    CHECK(badge::isMarked(jback));
    CHECK(!badge::encode(marked, badge::Format::Unknown, png));

    // erase rebuilds a smooth cover closely
    badge::Image restored = marked;
    badge::erase(restored);
    CHECK(!badge::isMarked(restored));
    CHECK(maxDiff(plain, restored) < 24);

    // sizes outside 32..4096 and garbage are refused
    badge::Image small = makeCover(31, 31);
    std::vector<std::uint8_t> smallPng;
    CHECK(badge::encode(small, badge::Format::Png, smallPng));
    badge::Image none;
    CHECK(!badge::decode(smallPng, none));
    CHECK(!badge::decode(Bytes{1, 2, 3, 4, 5, 6, 7, 8, 9}, none));
    CHECK_EQ(badge::sniff(Bytes{}), badge::Format::Unknown);
    // a non-square cover (wide ICON0) is marked inside its own top-left corner
    badge::Image wide = makeCover(320, 176);
    badge::apply(wide);
    CHECK(badge::isMarked(wide));
}

// --------------------------------------------------------------- library --

static std::string tempDir(const char* name) {
    std::string base = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/hometidy_ps3_" + name + "_" +
                       std::to_string(std::rand());
    if (std::system(("rm -rf '" + base + "'").c_str()) != 0) std::printf("warning: could not clean %s\n", base.c_str());
    fsx::makeDirs(base);
    return base;
}

static void touch(const std::string& path, const std::string& text = "x") {
    fsx::writeBytes(path, Bytes(text.begin(), text.end()));
}

static void testLibrary() {
    const std::string d = tempDir("library");
    touch(d + "/Alpha (USA) (En,Fr).iso");
    touch(d + "/Alpha (USA) (En,Fr).png");
    touch(d + "/Beta - The Return (USA).ISO");
    touch(d + "/Beta - The Return (USA).JPG");
    touch(d + "/Gamma (USA).iso");              // no cover
    touch(d + "/Delta (USA).iso");
    touch(d + "/Delta (USA).iso.jpg");          // webMAN style name
    touch(d + "/._Alpha (USA) (En,Fr).iso");    // macOS sidecar
    touch(d + "/Orphan cover.png");             // cover without game
    touch(d + "/Disc Game (Track 01).bin");
    touch(d + "/Disc Game (Track 02).bin");
    touch(d + "/Disc Game (Track 01).png");
    touch(d + "/notes.txt");
    const auto games = library::scan({{d, library::Platform::Ps2}, {d + "/missing", library::Platform::Psx}});
    CHECK_EQ(games.size(), size_t(5));
    auto find = [&](const std::string& name) -> const library::Game* {
        for (const auto& g : games) {
            if (g.name == name) return &g;
        }
        return nullptr;
    };
    const auto* alpha = find("Alpha (USA) (En,Fr)");
    CHECK(alpha != nullptr);
    if (alpha) {
        CHECK_EQ(alpha->title, std::string("Alpha"));
        CHECK_EQ(alpha->image, d + "/Alpha (USA) (En,Fr).png");
        CHECK(alpha->platform == library::Platform::Ps2);
    }
    const auto* beta = find("Beta - The Return (USA)");
    CHECK(beta != nullptr);
    if (beta) {
        CHECK_EQ(beta->title, std::string("Beta: The Return"));
        CHECK_EQ(beta->image, d + "/Beta - The Return (USA).JPG");
    }
    const auto* gamma = find("Gamma (USA)");
    CHECK(gamma != nullptr && gamma->image.empty());
    const auto* delta = find("Delta (USA)");
    CHECK(delta != nullptr && delta->image == d + "/Delta (USA).iso.jpg");
    CHECK(find("Disc Game (Track 02)") == nullptr);
    CHECK(find("Disc Game (Track 01)") != nullptr);
    CHECK_EQ(std::string(library::label(library::Platform::Psx)), std::string("PS1"));
}

// Homebrew and emulator ROMs share webMAN's PS3 list with the games: they go after the games, ROMs by system.
static std::string rawEntry(const std::string& key, const std::string& title, const std::string& action, const std::string& info) {
    return "<T key=\"" + key + "\" include=\"inc\"><P key=\"icon\"><>/dev_hdd0/tmp/wmtmp/" + key + ".PNG</></P><P key=\"title\"><>" +
           title + "</></P><P key=\"module_action\"><>" + action + "</></P><P key=\"info\"><>" + info + "</></P></T>";
}

static void testCategories() {
    CHECK(mygames::retailId("BLUS30443") && mygames::retailId("NPUA80001") && mygames::retailId("BCES00510"));
    CHECK(!mygames::retailId("MMCM13537") && !mygames::retailId("") && !mygames::retailId("BLUS3044"));

    const std::map<std::string, std::string> ids = {{"/dev_hdd0/GAMES/multiMAN", "MMCM13537"}, {"/dev_hdd0/GAMES/Resistance 3", "BCUS98174"}};
    const auto idOf = [&](const std::string& path) {
        const auto it = ids.find(path);
        return it == ids.end() ? std::string() : it->second;
    };
    const auto cat = [&](const std::string& action, const std::string& info) {
        mygames::Game g;
        g.action = action;
        g.info = info;
        return mygames::categoryOf(g, idOf);
    };
    CHECK(cat("/mount_ps3/dev_hdd0/PS3ISO/Alpha.iso", "hdd0/PS3ISO").kind == mygames::Kind::Game);
    CHECK(cat("/mount_ps3/dev_hdd0/GAMES/Resistance+3", "hdd0/GAMES").kind == mygames::Kind::Game);    // retail id from its SFO
    CHECK(cat("/mount_ps3/dev_hdd0/GAMES/multiMAN", "hdd0/GAMES").kind == mygames::Kind::Homebrew);     // id from its SFO
    CHECK(cat("/mount_ps3/dev_hdd0/GAMES/Unknown", "hdd0/GAMES | SMAN00100").kind == mygames::Kind::Homebrew);  // id from the info line
    CHECK(cat("/mount_ps3/dev_hdd0/GAMES/Unknown", "hdd0/GAMES").kind == mygames::Kind::Game);          // no id: stays a game
    const auto rom = cat("/mount_ps3/dev_usb000/ROMS/snes/Super+Mario+World.sfc", "usb000/ROMS");
    CHECK(rom.kind == mygames::Kind::Rom && rom.system == "SNES");
    CHECK(cat("/mount_ps3/dev_hdd0/roms/NES/Zelda.nes", "hdd0/ROMS").system == "NES");

    // the whole sort: games (by series), homebrew, then the ROMs by system
    const std::vector<std::string> keys = {"0001", "0002", "0003", "0004", "0005", "0006"};
    std::string xml = "<?xml version=\"1.0\"?><X><V id=\"seg_wm_ps3_items\"><A><T key=\"inc\"><P key=\"module_name\"><>idle_plugin</></P></T>";
    xml += rawEntry("0001", "Zelda", "/mount_ps3/dev_hdd0/ROMS/NES/Zelda.nes", "hdd0/ROMS");
    xml += rawEntry("0002", "multiMAN", "/mount_ps3/dev_hdd0/GAMES/multiMAN", "hdd0/GAMES");
    xml += rawEntry("0003", "Resistance 3", "/mount_ps3/dev_hdd0/PS3ISO/Resistance+3.iso", "hdd0/PS3ISO");
    xml += rawEntry("0004", "Super Mario World", "/mount_ps3/dev_hdd0/ROMS/SNES/Super+Mario+World.sfc", "hdd0/ROMS");
    xml += rawEntry("0005", "Alpha Protocol", "/mount_ps3/dev_hdd0/PS3ISO/Alpha+Protocol.iso", "hdd0/PS3ISO");
    xml += rawEntry("0006", "Contra", "/mount_ps3/dev_hdd0/ROMS/NES/Contra.nes", "hdd0/ROMS");
    xml += "</A><I>";
    for (const auto& k : keys) xml += tag(k);
    xml += "</I></V></X>";
    const auto plan = tasks::planSort(xml, rules(), idOf);
    CHECK(plan.has_value());
    if (!plan) return;
    std::vector<std::string> got;
    for (const auto& r : plan->segments[0].rows) got.push_back(r.name);
    const std::vector<std::string> want = {"Alpha Protocol", "Resistance 3", "multiMAN", "Contra", "Zelda", "Super Mario World"};
    CHECK(got == want);
    CHECK_EQ(plan->sorted.size(), xml.size());
}

// ----------------------------------------------------------------- tasks --

static void testSortTasks() {
    const std::string dir = tempDir("sort");
    const std::string path = dir + "/mygames.xml";
    const std::string xml = sampleXml({{"0001", "Resistance 3 (USA)"}, {"0002", "Resistance - Fall of Man (USA)"},
                                       {"0003", "Alpha Protocol (USA)"}},
                                      {"0001", "0002", "0003"});
    touch(path, xml);
    auto plan = tasks::planSort(xml, rules());
    CHECK(plan.has_value());
    if (!plan) return;
    CHECK_EQ(plan->changedSegments, 1);
    CHECK_EQ(plan->segments.size(), size_t(1));
    CHECK_EQ(plan->segments[0].label, std::string("PS3"));
    CHECK_EQ(plan->segments[0].rows[0].name, std::string("Alpha Protocol"));
    CHECK_EQ(plan->segments[0].rows[1].name, std::string("Resistance: Fall of Man"));
    CHECK_EQ(plan->segments[0].rows[2].from, 0);
    CHECK_EQ(plan->segments[0].moves(), 2);
    CHECK_EQ(plan->sorted.size(), xml.size());

    // someone changes the file after the plan: nothing is written
    touch(path, xml + " ");
    CHECK(tasks::applySort(path, *plan, dir + "/backup", "20260101_000000").status == tasks::Status::Changed);
    touch(path, xml);

    const auto r = tasks::applySort(path, *plan, dir + "/backup", "20260101_000000");
    CHECK(r.status == tasks::Status::Ok);
    CHECK(tasks::fileEquals(path, plan->sorted));
    CHECK(tasks::fileEquals(r.backupPath, xml));
    CHECK_EQ(r.backupPath, dir + "/backup/mygames_20260101_000000.xml");

    // a sorted file has nothing left to do
    std::string sortedNow;
    CHECK(fsx::readFile(path, sortedNow));
    const auto again = tasks::planSort(sortedNow, rules());
    CHECK(again.has_value() && again->changedSegments == 0);
    if (again) CHECK(tasks::applySort(path, *again, dir + "/backup", "x").status == tasks::Status::NothingToDo);
    CHECK(!tasks::planSort("<X></X>", rules()).has_value());
}

// webMAN builds mygames.xml with the placeholder icon for a game that has no cover yet; a cover downloaded later is
// never looked at until webMAN rebuilds the list. The app links it.
static void testRelinkIcons() {
    const std::string dir = tempDir("relink");
    fsx::makeDirs(dir + "/PSXISO");
    fsx::makeDirs(dir + "/PS3ISO");
    auto entry = [&](const char* key, const std::string& icon, const std::string& action) {
        return std::string("<T key=\"") + key + "\" include=\"inc\"><P key=\"icon\"><>" + icon + "</></P><P key=\"title\"><>t</></P><P key=\"module_action\"><>" +
               action + "</></P><P key=\"info\"><>x</></P></T>";
    };
    const std::string placeholder = "/dev_hdd0/tmp/wm_icons/icon_wm_psx.png";
    const std::string xml =
        "<X><V id=\"seg_mygames\"><A><T key=\"wm_psx\"><P key=\"icon\"><>/dev_hdd0/tmp/wm_icons/icon_wm_album_psx.png</></P></T></A></V>"
        "<V id=\"seg_wm_psx_items\"><A>" +
        entry("0001", placeholder, "/mount_ps3/dev_hdd0/PSXISO/Crash+Bandicoot+-+Warped+(USA).bin") +     // cover exists: linked
        entry("0002", placeholder, "/mount_ps3/dev_hdd0/PSXISO/No+Cover+(USA).bin") +                       // no cover: stays
        entry("0003", dir + "/PSXISO/Other.png", "/mount_ps3/dev_hdd0/PSXISO/Other.bin") +                // real icon: stays
        entry("0004", placeholder, "/mount_ps3/dev_hdd0/PSXISO/Spyro+2+-+Ripto%27s+Rage!+(USA).bin") +      // %27 decoded; jpg cover
        entry("0005", "/dev_hdd0/tmp/wm_icons/icon_wm_ps3.png", "/mount_ps3/dev_hdd0/PS3ISO/Ratchet+%26+Clank+(USA).iso") +
        // webMAN's own ICON0 of the disc (the game's logo, taken before there was a cover): replaced by the cover next to the game
        entry("0006", "/dev_hdd0/tmp/wmtmp/Infamous (USA).PNG", "/mount_ps3/dev_hdd0/PS3ISO/Infamous+(USA).iso") +
        entry("0007", "/dev_hdd0/tmp/wmtmp/No+Cover.PNG", "/mount_ps3/dev_hdd0/PS3ISO/No+Cover.iso") +  // no cover next to it: the disc icon stays
        entry("0008", "/dev_hdd0/tmp/wmtmp/Stub (USA).png", "/mount_ps3/dev_hdd0/tmp/wmtmp/Stub+(USA).ntfs[PS3ISO]") +  // an NTFS game: this is its cover
        "</A><I class=\"type:x-xmb/module-action\" key=\"0001\" attr=\"0001\"/></V></X>";
    // the covers live where the paths point: the test maps /dev_hdd0 to the temp dir
    auto coverOf = [&](const std::string& base) -> std::string {
        const std::string local = dir + base.substr(std::string("/dev_hdd0").size());
        for (const char* ext : {".png", ".jpg", ".jpeg"}) {
            if (fsx::exists(local + ext)) return base + ext;
        }
        return "";
    };
    touch(dir + "/PSXISO/Crash Bandicoot - Warped (USA).png");
    touch(dir + "/PSXISO/Spyro 2 - Ripto's Rage! (USA).jpg");
    touch(dir + "/PS3ISO/Ratchet & Clank (USA).png");
    touch(dir + "/PS3ISO/Infamous (USA).png");
    fsx::makeDirs(dir + "/tmp/wmtmp");
    touch(dir + "/tmp/wmtmp/Stub (USA).png");
    int changed = 0;
    const std::string out = mygames::relinkIcons(xml, coverOf, &changed);
    CHECK_EQ(changed, 4);
    CHECK(out.find("<P key=\"icon\"><>/dev_hdd0/PS3ISO/Infamous (USA).png</>") != std::string::npos);
    CHECK(out.find("<P key=\"icon\"><>/dev_hdd0/tmp/wmtmp/No+Cover.PNG</>") != std::string::npos);
    CHECK(out.find("<P key=\"icon\"><>/dev_hdd0/tmp/wmtmp/Stub (USA).png</>") != std::string::npos);
    CHECK(out.find("<P key=\"icon\"><>/dev_hdd0/PSXISO/Crash Bandicoot - Warped (USA).png</>") != std::string::npos);
    CHECK(out.find("<P key=\"icon\"><>/dev_hdd0/PSXISO/Spyro 2 - Ripto's Rage! (USA).jpg</>") != std::string::npos);
    CHECK(out.find("<P key=\"icon\"><>/dev_hdd0/PS3ISO/Ratchet & Clank (USA).png</>") != std::string::npos);
    CHECK(out.find("icon_wm_psx.png</></P><P key=\"title\"><>t</></P><P key=\"module_action\"><>/mount_ps3/dev_hdd0/PSXISO/No+Cover") != std::string::npos);
    CHECK(out.find(dir + "/PSXISO/Other.png</>") != std::string::npos);
    // the platform header icon (not a game) is not touched, and the order list is as it was
    CHECK(out.find("icon_wm_album_psx.png") != std::string::npos);
    CHECK(out.find("<I class=\"type:x-xmb/module-action\" key=\"0001\" attr=\"0001\"/>") != std::string::npos);
    CHECK(mygames::balanced(out));
    // a list with nothing to link comes back as it was
    int none = -1;
    CHECK(mygames::relinkIcons(out, coverOf, &none) == out);
    CHECK_EQ(none, 0);

    // on the files: backup, write, read back; nothing to do when nothing changes
    const std::string path = dir + "/mygames.xml";
    touch(path, xml);
    const auto plan = tasks::planIcons(xml, coverOf);
    CHECK(plan.has_value() && plan->changed == 4);
    const auto r = tasks::applyIcons(path, *plan, dir + "/backup", "20261119_150000");
    CHECK(r.status == tasks::Status::Ok);
    std::string now;
    CHECK(fsx::readFile(path, now) && now == plan->fixed);
    std::string bak;
    CHECK(fsx::readFile(r.backupPath, bak) && bak == xml);
    CHECK(!tasks::planIcons(now, coverOf).has_value());  // already linked
    touch(path, "changed meanwhile");
    CHECK(tasks::applyIcons(path, *plan, dir + "/backup", "20261119_150001").status == tasks::Status::Changed);
}

static void testCoverTasks() {
    const std::string dir = tempDir("cover");
    const std::string backup = dir + "/backup";
    std::vector<std::uint8_t> png, jpg;
    badge::encode(makeCover(), badge::Format::Png, png);
    badge::encode(makeCover(), badge::Format::Jpeg, jpg);
    fsx::writeBytes(dir + "/a.png", png);
    fsx::writeBytes(dir + "/b.jpg", jpg);
    touch(dir + "/bad.png", "not an image");

    CHECK(tasks::coverState(dir + "/a.png") == tasks::CoverState::Plain);
    CHECK(tasks::coverState(dir + "/bad.png") == tasks::CoverState::Unreadable);
    CHECK(tasks::coverState(dir + "/none.png") == tasks::CoverState::Unreadable);
    CHECK(tasks::markCover(dir + "/bad.png", backup).status == tasks::Status::Unsupported);
    CHECK(tasks::markCover(dir + "/none.png", backup).status == tasks::Status::ReadFailed);

    for (const char* name : {"a.png", "b.jpg"}) {
        const std::string path = dir + "/" + name;
        std::vector<std::uint8_t> before;
        CHECK(fsx::readBytes(path, before));
        const auto m = tasks::markCover(path, backup);
        CHECK(m.status == tasks::Status::Ok);
        CHECK(tasks::coverState(path) == tasks::CoverState::Marked);
        CHECK(fsx::exists(m.backupPath));
        CHECK(tasks::markCover(path, backup).status == tasks::Status::NothingToDo);
        const auto u = tasks::unmarkCover(path, backup);
        CHECK(u.status == tasks::Status::Ok && !u.approximate);
        std::vector<std::uint8_t> after;
        CHECK(fsx::readBytes(path, after));
        CHECK(after == before);  // the saved original comes back byte for byte
        CHECK(tasks::coverState(path) == tasks::CoverState::Plain);
    }

    // marked by another tool: no backup, the badge is rebuilt approximately
    const std::string other = dir + "/other.png";
    badge::Image m = makeCover();
    badge::apply(m);
    std::vector<std::uint8_t> otherPng;
    badge::encode(m, badge::Format::Png, otherPng);
    fsx::writeBytes(other, otherPng);
    CHECK(tasks::coverState(other) == tasks::CoverState::Marked);
    const auto u = tasks::unmarkCover(other, backup);
    CHECK(u.status == tasks::Status::Ok && u.approximate);
    CHECK(tasks::coverState(other) == tasks::CoverState::Plain);
    // nothing to remove on a plain cover without a backup
    CHECK(tasks::unmarkCover(other, backup).status == tasks::Status::NoBackup);
    // the backup keeps the first original even after a second mark
    const std::string again = dir + "/again.png";
    fsx::writeBytes(again, png);
    tasks::markCover(again, backup);
    tasks::unmarkCover(again, backup);
    std::vector<std::uint8_t> firstBackup;
    CHECK(fsx::readBytes(tasks::coverBackupPath(again, backup), firstBackup));
    CHECK(firstBackup == png);
}


// -------------------------------------------------------------------- gfx --

static std::vector<std::uint8_t> loadFont(bool bold) { return platform::fontBytes(bold); }

static std::uint32_t pixelAt(const gfx::Canvas& c, int x, int y) { return c.pixels()[std::size_t(y) * c.width() + x]; }


// ----------------------------------------------------------------- covers --

static Bytes bytesOf(const std::string& s) { return Bytes(s.begin(), s.end()); }

static void testSha1() {
    CHECK_EQ(sha1::hex(reinterpret_cast<const std::uint8_t*>("abc"), 3), std::string("a9993e364706816aba3e25717850c26c9cd0d89d"));
    CHECK_EQ(sha1::hex(nullptr, 0), std::string("da39a3ee5e6b4b0d3255bfef95601890afd80709"));
    // 56 bytes: the padding spills into a second block
    const std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK_EQ(sha1::hex(reinterpret_cast<const std::uint8_t*>(two.data()), two.size()), std::string("84983e441c3bd26ebaae4aa1f95129e5e54670f1"));
    // git blob ids, as printed by `git hash-object`
    CHECK_EQ(sha1::gitBlob(bytesOf("hello\n")), std::string("ce013625030ba8dba906f756967f9e9ca394464a"));
    CHECK_EQ(sha1::gitBlob({}), std::string("e69de29bb2d1d6434b8b29ae775ad8c2e48c5391"));
}

static const char* kRootTree =
    R"({"sha":"r","url":"u","tree":[{"path":"Named_Boxarts","mode":"040000","type":"tree","sha":"boxtree","url":"x"},)"
    R"({"path":"README.md","mode":"100644","type":"blob","sha":"aaa","size":10,"url":"y"}],"truncated":false})";

struct File {
    std::string name;
    std::string sha;
    std::string mode = "100644";
};

static std::string folderTree(const std::vector<File>& files) {
    std::string out = R"({"sha":"boxtree","tree":[)";
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (i) out += ",";
        out += R"({"path":")" + files[i].name + R"(","mode":")" + files[i].mode + R"(","type":"blob","sha":")" + files[i].sha + R"(","size":5,"url":"z"})";
    }
    return out + R"(],"truncated":false})";
}

static covers::Index indexOf(const std::vector<File>& files) {
    std::vector<covers::TreeItem> items;
    CHECK(covers::parseTree(folderTree(files), items));
    return covers::indexImages(items);
}

static void testCoverIndex() {
    std::vector<covers::TreeItem> items;
    CHECK(covers::parseTree(kRootTree, items));
    CHECK_EQ(items.size(), std::size_t(2));
    CHECK_EQ(items[0].mode, std::string("040000"));
    CHECK_EQ(covers::findSha(items, "Named_Boxarts", "tree"), std::string("boxtree"));
    CHECK_EQ(covers::findSha(items, "Named_Boxarts", "blob"), std::string(""));
    CHECK_EQ(covers::findSha(items, "nope", "tree"), std::string(""));

    CHECK(!covers::parseTree(R"({"tree":[],"truncated":true})", items));  // cut short: not trusted
    CHECK(!covers::parseTree("not json", items));
    CHECK(!covers::parseTree(R"({"sha":"x"})", items));  // no tree array
    CHECK(!covers::parseTree(R"({"tree":[{"path":"a","sha":)", items));
    CHECK(covers::parseTree(R"({"tree":[]})", items) && items.empty());

    // escapes: quote, backslash, é, a surrogate pair
    CHECK(covers::parseTree(R"({"tree":[{"path":"a\"b\\c é 😀.png","type":"blob","sha":"s1"}]})", items));
    CHECK_EQ(items[0].path, std::string("a\"b\\c \xC3\xA9 \xF0\x9F\x98\x80.png"));

    const auto index = indexOf({{"Radiata Stories (USA).png", "s1"}, {"Notes.txt", "s2"}, {"Ico_ (Japan).PNG", "s3"},
                                {"Alias (USA).png", "s4", "120000"}, {"Sub.png", "s5", "160000"}});
    CHECK_EQ(index.exact.size(), std::size_t(3));  // .png files and links only, any letter case; not a submodule
    CHECK(covers::find(index, "radiata stories (usa)") != nullptr);
    CHECK_EQ(covers::find(index, "Radiata Stories (USA)")->sha, std::string("s1"));
    CHECK(covers::find(index, "Radiata Stories (Europe)") == nullptr);
    CHECK(covers::find(index, "Alias (USA)")->symlink);
    // the repository writes "_" for forbidden characters; tags like [BLUS30443] are dropped as another try
    CHECK(covers::find(index, "Ico: (Japan)") != nullptr);
    CHECK(covers::find(index, "Radiata Stories (USA) [SLUS-21262]") != nullptr);

    // language lists, versions, region lists and revisions are dropped step by step
    const auto tiers = covers::candidateNames("Infamous (USA, Canada) (En,Fr,Es) (v02.00) (Rev 1)");
    CHECK(std::find(tiers.begin(), tiers.end(), "Infamous (USA, Canada) (Rev 1)") != tiers.end());
    CHECK(std::find(tiers.begin(), tiers.end(), "Infamous (USA) (Rev 1)") != tiers.end());
    CHECK(std::find(tiers.begin(), tiers.end(), "Infamous (USA)") != tiers.end());
    CHECK_EQ(tiers.front(), std::string("Infamous (USA, Canada) (En,Fr,Es) (v02.00) (Rev 1)"));
    const auto idx2 = indexOf({{"Killzone 2 (USA).png", "k2"}, {"Chrono Cross (USA) (Disc 1).png", "c1"},
                               {"Legend of Dragoon, The (USA) (Disc 2).png", "l2"}, {"Final Fantasy IX (USA) (Disc 1).png", "f9"}});
    CHECK_EQ(covers::find(idx2, "Killzone 2 (USA) (En,Fr,De,Es,It,Nl,Pt,Sv,No,Da,Fi,Pl,Ru)")->sha, std::string("k2"));
    CHECK_EQ(covers::find(idx2, "Chrono Cross (USA, Canada) (Disc 1)")->sha, std::string("c1"));
    CHECK_EQ(covers::find(idx2, "Legend of Dragoon, The (USA, Canada) (Disc 2)")->sha, std::string("l2"));
    CHECK_EQ(covers::find(idx2, "Final Fantasy IX (USA, Canada) (Disc 1) (Rev 1)")->sha, std::string("f9"));
    CHECK(covers::find(idx2, "Chrono Cross (USA, Canada) (Disc 2)") == nullptr);  // a disc of its own

    // same title in another region: preferred USA, then World, then Europe; the disc must match
    const auto idx3 = indexOf({{"Tales of Xillia (Japan).png", "j"}, {"Tales of Xillia (Europe).png", "e"}, {"Tales of Xillia (World).png", "w"},
                               {"Tales & Co (Japan) (Disc 1).png", "d1"}});
    CHECK_EQ(covers::findLoose(idx3, "Tales of Xillia (USA) (En,Fr,Es)")->sha, std::string("w"));
    CHECK_EQ(covers::findLoose(idx3, "tales of xillia")->sha, std::string("w"));
    CHECK(covers::findLoose(idx3, "Tales of Xillia 2 (USA)") == nullptr);
    CHECK_EQ(covers::findLoose(idx3, "Tales & Co (USA) (Disc 1)")->sha, std::string("d1"));
    CHECK(covers::findLoose(idx3, "Tales & Co (USA) (Disc 2)") == nullptr);

    // links: the content is a file name of the same folder
    CHECK_EQ(covers::linkTarget("Some Game (USA).png"), std::string("Some Game (USA).png"));
    CHECK_EQ(covers::linkTarget("Some Game (USA).png\n"), std::string("Some Game (USA).png"));
    CHECK_EQ(covers::linkTarget("../Named_Snaps/x.png"), std::string(""));
    CHECK_EQ(covers::linkTarget("notes.txt"), std::string(""));
    CHECK_EQ(covers::findTarget(idx2, "killzone 2 (USA).png")->sha, std::string("k2"));
    CHECK(covers::findTarget(idx2, "Nope.png") == nullptr);

    const auto& ps2 = covers::sourceFor(library::Platform::Ps2);
    CHECK_EQ(std::string(ps2.repo), std::string("libretro-thumbnails/Sony_-_PlayStation_2"));
    CHECK_EQ(std::string(covers::sourceFor(library::Platform::Psx).repo), std::string("libretro-thumbnails/Sony_-_PlayStation"));
    CHECK_EQ(std::string(covers::sourceFor(library::Platform::Ps3).repo), std::string("libretro-thumbnails/Sony_-_PlayStation_3"));
    CHECK_EQ(covers::imageUrl(ps2, "Ico & Co (USA)"),
             std::string("https://raw.githubusercontent.com/libretro-thumbnails/Sony_-_PlayStation_2/master/Named_Boxarts/Ico%20%26%20Co%20%28USA%29.png"));
    CHECK_EQ(covers::treeUrl(ps2, "master"), std::string("https://api.github.com/repos/libretro-thumbnails/Sony_-_PlayStation_2/git/trees/master"));
    CHECK_EQ(covers::gametdbUrl("BLUS30341", "US"), std::string("https://art.gametdb.com/ps3/cover/US/BLUS30341.jpg"));
    CHECK_EQ(covers::gametdbRegions("BLUS30341").front(), std::string("US"));
    CHECK_EQ(covers::gametdbRegions("BLES01234").front(), std::string("EN"));
    CHECK_EQ(covers::gametdbRegions("BLJM60001").front(), std::string("JA"));
}

// ---- disc images -------------------------------------------------------

static Bytes sfoWith(const std::string& key, const std::string& value) {
    Bytes b(36, 0);
    auto put = [&](std::size_t at, std::uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) b[at + std::size_t(i)] = std::uint8_t(v >> (8 * i));
    };
    b[1] = 'P', b[2] = 'S', b[3] = 'F';
    put(4, 0x101, 4);                                                    // version 1.1
    put(8, 36, 4);                                                       // key table
    put(12, 36 + std::uint32_t(key.size()) + 1, 4);                      // data table
    put(16, 1, 4);                                                       // one entry
    put(20, 0, 2), put(22, 0x0204, 2);                                   // key offset, utf-8 string
    put(24, std::uint32_t(value.size()) + 1, 4), put(28, std::uint32_t(value.size()) + 1, 4), put(32, 0, 4);
    for (const char c : key) b.push_back(std::uint8_t(c));
    b.push_back(0);
    for (const char c : value) b.push_back(std::uint8_t(c));
    b.push_back(0);
    return b;
}

static Bytes dirRecord(const std::string& name, std::uint32_t lba, std::uint32_t size, bool dir) {
    const std::size_t len = (33 + name.size() + 1) & ~std::size_t(1);
    Bytes r(len, 0);
    r[0] = std::uint8_t(len);
    auto both = [&](std::size_t at, std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            r[at + std::size_t(i)] = std::uint8_t(v >> (8 * i));
            r[at + 4 + std::size_t(3 - i)] = std::uint8_t(v >> (8 * i));
        }
    };
    both(2, lba), both(10, size);
    r[25] = dir ? 2 : 0;
    r[32] = std::uint8_t(name.size());
    for (std::size_t i = 0; i < name.size(); ++i) r[33 + i] = std::uint8_t(name[i]);
    return r;
}

// A minimal ISO 9660 image: /PS3_GAME/PARAM.SFO holding the title id (or no PS3_GAME at all).
static Bytes makeIso(const std::string& titleId, bool withGame = true) {
    Bytes iso(24 * 2048, 0);
    auto at = [&](std::size_t sector) { return sector * 2048; };
    iso[at(16)] = 1;
    std::memcpy(&iso[at(16) + 1], "CD001", 5);
    const Bytes root = dirRecord("", 20, 2048, true);
    std::copy(root.begin(), root.end(), iso.begin() + at(16) + 156);
    auto put = [&](std::size_t sector, std::vector<Bytes> recs) {
        std::size_t off = at(sector);
        for (const Bytes& r : recs) {
            std::copy(r.begin(), r.end(), iso.begin() + off);
            off += r.size();
        }
    };
    put(20, {dirRecord(".", 20, 2048, true), dirRecord("..", 20, 2048, true), dirRecord("PS3_DISC.SFB;1", 23, 4, false),
             withGame ? dirRecord("PS3_GAME", 21, 2048, true) : dirRecord("OTHER", 21, 2048, true)});
    const Bytes sfo = sfoWith("TITLE_ID", titleId);
    put(21, {dirRecord(".", 21, 2048, true), dirRecord("..", 20, 2048, true), dirRecord("PARAM.SFO;1", 22, std::uint32_t(sfo.size()), false)});
    std::copy(sfo.begin(), sfo.end(), iso.begin() + at(22));
    return iso;
}

static void testIsoInfo() {
    const std::string dir = tempDir("iso");
    fsx::writeBytes(dir + "/a.iso", makeIso("BLUS30341"));
    CHECK_EQ(isoinfo::ps3TitleId(dir + "/a.iso"), std::string("BLUS30341"));
    fsx::writeBytes(dir + "/nogame.iso", makeIso("BLUS30341", false));
    CHECK_EQ(isoinfo::ps3TitleId(dir + "/nogame.iso"), std::string(""));
    fsx::writeBytes(dir + "/bad.iso", makeIso("../x"));                     // it goes into a URL: only letters and digits
    CHECK_EQ(isoinfo::ps3TitleId(dir + "/bad.iso"), std::string(""));
    fsx::writeBytes(dir + "/short.iso", makeIso("AB"));
    CHECK_EQ(isoinfo::ps3TitleId(dir + "/short.iso"), std::string(""));
    touch(dir + "/junk.iso", std::string(40000, 'x'));
    CHECK_EQ(isoinfo::ps3TitleId(dir + "/junk.iso"), std::string(""));
    CHECK_EQ(isoinfo::ps3TitleId(dir + "/none.iso"), std::string(""));
    fsx::writeBytes(dir + "/tiny.iso", Bytes(100, 0));
    CHECK_EQ(isoinfo::ps3TitleId(dir + "/tiny.iso"), std::string(""));
}

static void testFrame() {
    Bytes png;
    badge::encode(makeCover(400, 600), badge::Format::Png, png);
    Bytes out;
    CHECK(frame::fit(png, 160, out));
    badge::Image img;
    CHECK(badge::decode(out, img));
    CHECK_EQ(img.w, 160);
    CHECK_EQ(img.h, 160);
    auto alpha = [&](int x, int y) { return img.rgba[(std::size_t(y) * 160 + x) * 4 + 3]; };
    CHECK_EQ(alpha(2, 80), 0);    // 400x600 fits as 107x160: transparent bands left and right
    CHECK_EQ(alpha(157, 80), 0);
    CHECK(alpha(80, 80) > 200);   // the picture in the middle
    CHECK(alpha(80, 2) > 200);    // full height
    // a picture that already fits is centered, not enlarged
    Bytes small, smallOut;
    badge::encode(makeCover(64, 64), badge::Format::Png, small);
    CHECK(frame::fit(small, 160, smallOut));
    badge::Image si;
    CHECK(badge::decode(smallOut, si));
    CHECK_EQ(si.w, 160);
    CHECK_EQ(si.rgba[(std::size_t(80) * 160 + 80) * 4 + 3], 255);
    CHECK_EQ(si.rgba[(std::size_t(10) * 160 + 10) * 4 + 3], 0);
    // jpeg in, png out
    Bytes jpg;
    badge::encode(makeCover(300, 200), badge::Format::Jpeg, jpg);
    CHECK(frame::fit(jpg, 160, out));
    CHECK(badge::sniff(out) == badge::Format::Png);
    // deterministic: the same input always gives the same bytes (the comparison with the local cover relies on it)
    Bytes again;
    CHECK(frame::fit(jpg, 160, again));
    CHECK(again == out);
    CHECK(!frame::fit(Bytes{1, 2, 3}, 160, out));
    CHECK(!frame::fit({}, 160, out));
}

// Serves canned answers; every transfer takes a few steps so the progress can be seen moving.
class FakeClient : public http::Client {
public:
    struct Route {
        Route(int s = 200, Bytes b = {}, bool f = false) : status(s), body(std::move(b)), fail(f) {}
        int status;
        Bytes body;
        bool fail;
        std::map<std::string, std::string> headers;  ///< Lowercase names, for a HEAD.
    };
    std::map<std::string, Route> routes;
    std::vector<std::string> requested;
    std::vector<long long> seen;  // `done` bytes seen while stepping

    void start(const std::string& url, std::size_t maxBytes) override {
        requested.push_back(url);
        head_ = false;
        max_ = maxBytes;
        steps_ = 0;
        current_ = routes.find(url);
        // an address with no route answers 404, like a file that does not exist
        state_ = current_ != routes.end() && current_->second.fail ? http::State::Failed : http::State::Running;
    }
    void startHead(const std::string& url) override {
        requested.push_back("HEAD " + url);
        steps_ = 0;
        max_ = 1024;
        current_ = routes.find(url);
        state_ = current_ != routes.end() && current_->second.fail ? http::State::Failed : http::State::Running;
        head_ = true;
    }
    std::string header(const std::string& name) const override {
        if (current_ == routes.end()) return "";
        const auto it = current_->second.headers.find(name);
        return it == current_->second.headers.end() ? "" : it->second;
    }
    http::State step() override {
        if (state_ != http::State::Running) return state_;
        if (head_ && ++steps_ >= 1) {
            head_ = false;
            state_ = http::State::Done;
            return state_;
        }
        if (++steps_ >= 3) {
            state_ = current_ != routes.end() && current_->second.body.size() > max_ ? http::State::Failed : http::State::Done;
        }
        seen.push_back(progress().done);
        return state_;
    }
    http::Progress progress() const override {
        if (current_ == routes.end()) return {};
        const long long n = static_cast<long long>(current_->second.body.size());
        return {n * std::min(steps_, 3) / 3, n};
    }
    int status() const override { return current_ == routes.end() ? 404 : current_->second.status; }
    std::string error() const override { return "fake failure"; }
    Bytes take() override { return current_ == routes.end() ? Bytes() : current_->second.body; }
    void cancel() override { state_ = http::State::Idle; ++cancels; }
    int cancels = 0;

private:
    std::map<std::string, Route>::iterator current_ = routes.end();
    std::size_t max_ = 0;
    int steps_ = 0;
    bool head_ = false;
    http::State state_ = http::State::Idle;
};

static void runSync(coversync::Sync& sync) {
    for (int i = 0; i < 100000 && !sync.done(); ++i) sync.step();
}

static library::Game gameAt(const std::string& dir, const std::string& name, library::Platform p, const char* ext = ".iso") {
    library::Game g;
    g.name = name;
    g.file = name + ext;
    g.title = name;
    g.platform = p;
    g.dir = dir;
    for (const char* e : {".png", ".jpg"}) {
        if (fsx::exists(dir + "/" + name + e)) {
            g.image = dir + "/" + name + e;
            break;
        }
    }
    return g;
}

static Bytes imageBytes(int w, int h, badge::Format f = badge::Format::Png, bool marked = false) {
    badge::Image img = makeCover(w, h);
    if (marked) badge::apply(img);
    Bytes out;
    badge::encode(img, f, out);
    return out;
}

static bool framed(const std::string& path) {
    Bytes b;
    badge::Image img;
    return fsx::readBytes(path, b) && badge::decode(b, img) && img.w == 160 && img.h == 160;
}

static void testCoverSync() {
    const std::string root = tempDir("sync");
    const std::string ps3 = root + "/PS3ISO", ps2 = root + "/PS2ISO", db = root + "/covers.db";
    fsx::makeDirs(ps3);
    fsx::makeDirs(ps2);

    const Bytes big = imageBytes(400, 600), big2 = imageBytes(300, 300), gtdb = imageBytes(120, 170, badge::Format::Jpeg);
    const Bytes real = imageBytes(500, 700), linkText = std::vector<std::uint8_t>{'R', 'e', 'a', 'l', ' ', 'I', 'm', 'a', 'g', 'e', ' ', '(', 'U', 'S', 'A', ')', '.', 'p', 'n', 'g'};

    // PS3
    fsx::writeBytes(ps3 + "/Missing Cover (USA).iso", {});                 // no cover yet
    fsx::writeBytes(ps3 + "/Different (USA).iso", {});                       // a cover that is not the repository's
    fsx::writeBytes(ps3 + "/Different (USA).png", bytesOf("old image"));
    fsx::writeBytes(ps3 + "/Finished (USA).iso", {});                        // marked as completed: overwritten too
    fsx::writeBytes(ps3 + "/Finished (USA).png", imageBytes(160, 160, badge::Format::Png, true));
    fsx::writeBytes(ps3 + "/Unknown (USA).iso", {});                         // nowhere to be found
    fsx::writeBytes(ps3 + "/Fallback Game (USA) (En,Fr).iso", makeIso("BLUS99999"));
    fsx::writeBytes(ps3 + "/Euro Game (Europe).iso", makeIso("BLES11111"));
    fsx::writeBytes(ps3 + "/Tiered Game (USA) (En,Fr,De) (v02.00).iso", {});  // the repository names it without the lists
    // PS2
    fsx::writeBytes(ps2 + "/Jpg Game (USA).iso", {});
    fsx::writeBytes(ps2 + "/Jpg Game (USA).jpg", bytesOf("old jpg"));
    fsx::writeBytes(ps2 + "/Corrupt (USA).iso", {});
    fsx::writeBytes(ps2 + "/Linked (Europe).iso", {});                       // a name that is a link to another image
    fsx::writeBytes(ps2 + "/Loose Game (USA).iso", {});                      // only the Japan cover exists

    const covers::Source& s3 = covers::sourceFor(library::Platform::Ps3);
    const covers::Source& s2 = covers::sourceFor(library::Platform::Ps2);
    FakeClient fake;
    auto ok = [](const Bytes& body) { return FakeClient::Route{200, body, false}; };
    auto okText = [&](const std::string& body) { return ok(bytesOf(body)); };
    fake.routes[covers::treeUrl(s3, "master")] = okText(kRootTree);
    fake.routes[covers::treeUrl(s3, "boxtree")] =
        okText(folderTree({{"Missing Cover (USA).png", sha1::gitBlob(big)}, {"Different (USA).png", sha1::gitBlob(big2)},
                           {"Finished (USA).png", sha1::gitBlob(big)}, {"Tiered Game (USA).png", sha1::gitBlob(big2)}}));
    fake.routes[covers::imageUrl(s3, "Missing Cover (USA)")] = ok(big);
    fake.routes[covers::imageUrl(s3, "Different (USA)")] = ok(big2);
    fake.routes[covers::imageUrl(s3, "Finished (USA)")] = ok(big);
    fake.routes[covers::imageUrl(s3, "Tiered Game (USA)")] = ok(big2);
    auto withEtag = [&](const std::string& etag) {
        FakeClient::Route r = ok(gtdb);
        r.headers = {{"etag", etag}, {"content-length", std::to_string(gtdb.size())}};
        return r;
    };
    fake.routes[covers::gametdbUrl("BLUS99999", "US")] = withEtag("\"v1\"");
    fake.routes[covers::gametdbUrl("BLES11111", "EN")] = withEtag("\"e1\"");  // the US folder has no route: 404, then the next region
    fake.routes[covers::treeUrl(s2, "master")] = okText(kRootTree);
    fake.routes[covers::treeUrl(s2, "boxtree")] =
        okText(folderTree({{"Jpg Game (USA).png", sha1::gitBlob(big)}, {"Corrupt (USA).png", sha1::gitBlob(big)},
                           {"Linked (Europe).png", sha1::gitBlob(linkText), "120000"}, {"Real Image (USA).png", sha1::gitBlob(real)},
                           {"Loose Game (Japan).png", sha1::gitBlob(big2)}}));
    fake.routes[covers::imageUrl(s2, "Jpg Game (USA)")] = ok(big);
    fake.routes[covers::imageUrl(s2, "Corrupt (USA)")] = okText("tampered bytes!!");
    fake.routes[covers::imageUrl(s2, "Linked (Europe)")] = ok(linkText);
    fake.routes[covers::imageUrl(s2, "Real Image (USA)")] = ok(real);
    fake.routes[covers::imageUrl(s2, "Loose Game (Japan)")] = ok(big2);

    auto gamesNow = [&]() {
        std::vector<library::Game> g;
        for (const char* n : {"Missing Cover (USA)", "Different (USA)", "Finished (USA)", "Unknown (USA)", "Fallback Game (USA) (En,Fr)",
                              "Euro Game (Europe)", "Tiered Game (USA) (En,Fr,De) (v02.00)"}) {
            g.push_back(gameAt(ps3, n, library::Platform::Ps3));
        }
        for (const char* n : {"Jpg Game (USA)", "Corrupt (USA)", "Linked (Europe)", "Loose Game (USA)"}) g.push_back(gameAt(ps2, n, library::Platform::Ps2));
        return g;
    };

    coversync::Sync sync(fake, gamesNow(), db);
    CHECK(!sync.done());
    CHECK_EQ(sync.progress().total, 11);
    bool sawDownloading = false, sawName = false;
    for (int i = 0; i < 100000 && !sync.done(); ++i) {
        sync.step();
        if (sync.progress().phase == coversync::Phase::Downloading) {
            sawDownloading = true;
            sawName |= sync.progress().file == "Missing Cover (USA).png";
        }
    }
    CHECK(sync.done());
    CHECK(sawDownloading && sawName);
    const auto& c = sync.progress().counts;
    CHECK_EQ(c.added, 6);     // Missing, Fallback, Euro, Tiered, Linked, Loose
    CHECK_EQ(c.replaced, 3);  // Different, Finished (even with its mark), Jpg Game
    CHECK_EQ(c.same, 0);
    CHECK_EQ(c.missing, 1);   // Unknown
    CHECK_EQ(c.failed, 1);    // Corrupt
    CHECK_EQ(c.fallback, 2);  // the two PS3 games served by the fallback server
    CHECK_EQ(sync.progress().index, 11);
    CHECK_EQ(sync.progress().indexErrors, 0);

    // every written cover is the frame of the game list, not the big repository image
    for (const char* n : {"Missing Cover (USA)", "Different (USA)", "Finished (USA)", "Fallback Game (USA) (En,Fr)", "Euro Game (Europe)",
                          "Tiered Game (USA) (En,Fr,De) (v02.00)"}) {
        CHECK(framed(ps3 + "/" + n + ".png"));
    }
    for (const char* n : {"Jpg Game (USA)", "Linked (Europe)", "Loose Game (USA)"}) CHECK(framed(ps2 + "/" + n + ".png"));
    CHECK(fsx::exists(ps2 + "/Jpg Game (USA).jpg"));                // the old file is not deleted
    CHECK(!fsx::exists(ps2 + "/Corrupt (USA).png"));                // not written: the id did not match
    CHECK(!fsx::exists(ps2 + "/Corrupt (USA).png.part"));
    CHECK(!fsx::exists(ps3 + "/Unknown (USA).png"));
    Bytes got;
    badge::Image img;
    CHECK(fsx::readBytes(ps3 + "/Finished (USA).png", got) && badge::decode(got, img) && !badge::isMarked(img));  // the mark is gone
    CHECK(!sync.progress().lastError.empty());
    CHECK(std::any_of(fake.seen.begin(), fake.seen.end(), [](long long n) { return n > 0; }));
    CHECK(fsx::exists(db));

    // a second run: what the first run wrote is recognized, only the fallback server is asked again
    fake.requested.clear();
    coversync::Sync second(fake, gamesNow(), db);
    runSync(second);
    const auto& c2 = second.progress().counts;
    CHECK_EQ(c2.added, 0);
    CHECK_EQ(c2.replaced, 0);
    CHECK_EQ(c2.failed, 1);   // Corrupt, still
    CHECK_EQ(c2.missing, 1);
    CHECK_EQ(c2.same, 9);
    // nothing is downloaded again: only the cover lists and HEAD requests to the fallback server (Corrupt never
    // matched, so it is asked again, and it is the only image address that appears)
    for (const std::string& url : fake.requested) {
        const bool list = url.find("api.github.com") != std::string::npos;
        const bool head = url.compare(0, 5, "HEAD ") == 0;
        const bool search = url.find("thegamesdb.net/search") != std::string::npos;  // nothing else has the cover
        const bool titles = url == covers::titleListUrl();  // Unknown (USA) is looked up by name as a last resort
        CHECK(list || head || search || titles || url.find("Corrupt") != std::string::npos);
    }

    // the completed mark drawn afterwards is the user's: the same picture with the mark is kept, not overwritten
    badge::Image again;
    CHECK(fsx::readBytes(ps3 + "/Missing Cover (USA).png", got) && badge::decode(got, again));
    badge::apply(again);
    Bytes markedPng;
    badge::encode(again, badge::Format::Png, markedPng);
    fsx::writeBytes(ps3 + "/Missing Cover (USA).png", markedPng);
    coversync::Sync third(fake, gamesNow(), db);
    runSync(third);
    CHECK_EQ(third.progress().counts.replaced, 0);
    CHECK(fsx::readBytes(ps3 + "/Missing Cover (USA).png", got) && got == markedPng);

    // the repository image changed: the id differs from the recorded one and the cover is fetched again
    const Bytes newer = imageBytes(320, 320);
    fake.routes[covers::treeUrl(s3, "boxtree")] =
        okText(folderTree({{"Missing Cover (USA).png", sha1::gitBlob(newer)}, {"Different (USA).png", sha1::gitBlob(big2)},
                           {"Finished (USA).png", sha1::gitBlob(big)}, {"Tiered Game (USA).png", sha1::gitBlob(big2)}}));
    fake.routes[covers::imageUrl(s3, "Missing Cover (USA)")] = ok(newer);
    coversync::Sync fourth(fake, gamesNow(), db);
    runSync(fourth);
    CHECK_EQ(fourth.progress().counts.replaced, 1);

    // the fallback server's image changed (new ETag): fetched again; unchanged ones are not
    fake.routes[covers::gametdbUrl("BLUS99999", "US")] = withEtag("\"v2\"");
    fake.requested.clear();
    coversync::Sync fifth(fake, gamesNow(), db);
    runSync(fifth);
    CHECK_EQ(fifth.progress().counts.replaced, 0);   // the same bytes came back: the file is already this one
    CHECK(std::count(fake.requested.begin(), fake.requested.end(), covers::gametdbUrl("BLUS99999", "US")) == 1);
    CHECK(std::count(fake.requested.begin(), fake.requested.end(), covers::gametdbUrl("BLES11111", "EN")) == 0);
    CHECK_EQ(fifth.progress().counts.fallback, 0);
}

static void testCoverSyncSkipsWhatIsHere() {
    const std::string root = tempDir("syncskip");
    const std::string dir = root + "/PS2ISO";
    fsx::makeDirs(dir);
    const covers::Source& s2 = covers::sourceFor(library::Platform::Ps2);
    const Bytes real = imageBytes(500, 700);
    // v1.1.0 left the repository image as it is on disk: the same bytes as the remote
    fsx::writeBytes(dir + "/Raw Copy (USA).iso", {});
    fsx::writeBytes(dir + "/Raw Copy (USA).png", real);
    FakeClient fake;
    fake.routes[covers::treeUrl(s2, "master")] = {200, bytesOf(kRootTree), false};
    fake.routes[covers::treeUrl(s2, "boxtree")] = {200, bytesOf(folderTree({{"Raw Copy (USA).png", sha1::gitBlob(real)}})), false};
    // no route for the image itself: a download would be a 404 and a failure
    coversync::Sync sync(fake, {gameAt(dir, "Raw Copy (USA)", library::Platform::Ps2)}, root + "/covers.db");
    runSync(sync);
    CHECK_EQ(sync.progress().counts.failed, 0);
    CHECK_EQ(sync.progress().counts.replaced, 1);    // shrunk in place
    CHECK_EQ(fake.requested.size(), std::size_t(2));  // the two lists, no image
    CHECK(framed(dir + "/Raw Copy (USA).png"));
    // and the next run knows it is current
    fake.requested.clear();
    coversync::Sync again(fake, {gameAt(dir, "Raw Copy (USA)", library::Platform::Ps2)}, root + "/covers.db");
    runSync(again);
    CHECK_EQ(again.progress().counts.same, 1);
    CHECK_EQ(fake.requested.size(), std::size_t(2));
}

static void testCoverSyncKeepsTheMark() {
    const std::string root = tempDir("syncmark");
    const std::string dir = root + "/PS2ISO";
    fsx::makeDirs(dir);
    const covers::Source& s2 = covers::sourceFor(library::Platform::Ps2);
    const Bytes real = imageBytes(500, 700);
    // what the sync writes for this image, with the completed mark drawn on it afterwards
    Bytes shrunk;
    frame::fit(real, frame::kSize, shrunk);
    badge::Image marked;
    badge::decode(shrunk, marked);
    badge::apply(marked);
    Bytes markedFile;
    badge::encode(marked, badge::Format::Png, markedFile);
    fsx::writeBytes(dir + "/Done (USA).iso", {});
    fsx::writeBytes(dir + "/Done (USA).png", markedFile);

    FakeClient fake;
    fake.routes[covers::treeUrl(s2, "master")] = {200, bytesOf(kRootTree), false};
    fake.routes[covers::treeUrl(s2, "boxtree")] = {200, bytesOf(folderTree({{"Done (USA).png", sha1::gitBlob(real)}})), false};
    fake.routes[covers::imageUrl(s2, "Done (USA)")] = {200, real, false};
    coversync::Sync sync(fake, {gameAt(dir, "Done (USA)", library::Platform::Ps2)}, root + "/covers.db");
    runSync(sync);
    CHECK_EQ(sync.progress().counts.same, 1);
    CHECK_EQ(sync.progress().counts.replaced, 0);
    Bytes now;
    fsx::readBytes(dir + "/Done (USA).png", now);
    CHECK(now == markedFile);  // the mark is still there

    // the next run does not even download it
    fake.requested.clear();
    coversync::Sync again(fake, {gameAt(dir, "Done (USA)", library::Platform::Ps2)}, root + "/covers.db");
    runSync(again);
    CHECK_EQ(again.progress().counts.same, 1);
    CHECK_EQ(fake.requested.size(), std::size_t(2));

    // a marked cover of another picture is still replaced
    const Bytes other = imageBytes(500, 700);
    badge::Image otherImg = makeCover(160, 160);
    for (std::size_t i = 0; i < otherImg.rgba.size(); i += 4) otherImg.rgba[i] = 7;
    badge::apply(otherImg);
    Bytes otherFile;
    badge::encode(otherImg, badge::Format::Png, otherFile);
    fsx::writeBytes(dir + "/Done (USA).png", otherFile);
    coversync::Sync third(fake, {gameAt(dir, "Done (USA)", library::Platform::Ps2)}, root + "/covers2.db");
    runSync(third);
    CHECK_EQ(third.progress().counts.replaced, 1);
    (void)other;
}

static void testTgdbSearch() {
    const std::string page =
        "<div id=\"display\"><div><a href=\"./game.php?id=120631\"><div class=\"card\">"
        "<img class=\"card-img-top\" src=\"https://cdn.thegamesdb.net/images/thumb/boxart/front/120631-1.jpg\">"
        "<div class=\"card-footer\"><p>Sorcery: Swiat Magii</p><p>PAL</p></div></div></a></div>"
        "<div><a href=\"./game.php?id=12671\"><div class=\"card\">"
        "<img class=\"card-img-top\" src=\"https://cdn.thegamesdb.net/images/thumb/boxart/front/12671-1.jpg\">"
        "<div class=\"card-footer\"><p>Sorcery</p><p>PAL</p></div></div></a></div>"
        "<div><a href=\"./game.php?id=12670\"><div class=\"card\">"
        "<img class=\"card-img-top\" src=\"https://cdn.thegamesdb.net/images/thumb/boxart/front/12670-1.jpg\">"
        "<div class=\"card-footer\"><p>Sorcery</p><p>NTSC-U</p></div></div></a></div>"
        "<div><a href=\"./game.php?id=9\"><div class=\"card\">"
        "<img class=\"card-img-top\" src=\"https://evil.example/x.jpg\">"
        "<div class=\"card-footer\"><p>Other</p><p>NTSC-U</p></div></div></a></div></div>";
    CHECK_EQ(covers::tgdbCoverUrl(page, "Sorcery [BCUS98203]"), std::string("https://cdn.thegamesdb.net/images/thumb/boxart/front/12670-1.jpg"));
    CHECK_EQ(covers::tgdbCoverUrl(page, "Other (USA)"), std::string());  // not on the site's own image host
    CHECK_EQ(covers::tgdbCoverUrl(page, "Sorcer"), std::string());       // the whole title must match
    CHECK_EQ(covers::tgdbSearchUrl(library::Platform::Ps3, "Sorcery [BCUS98203]"),
             std::string("https://thegamesdb.net/search.php?name=Sorcery&platform_id%5B%5D=12"));

    // the sync asks it when nothing else has the cover, and keeps the answer
    const std::string root = tempDir("synctgdb");
    const std::string dir = root + "/PS3ISO";
    fsx::makeDirs(dir);
    fsx::writeBytes(dir + "/Sorcery (USA).iso", makeIso("BCUS98203"));
    const covers::Source& s3 = covers::sourceFor(library::Platform::Ps3);
    const Bytes thumb = imageBytes(300, 348, badge::Format::Jpeg);
    FakeClient fake;
    fake.routes[covers::treeUrl(s3, "master")] = {200, bytesOf(kRootTree), false};
    fake.routes[covers::treeUrl(s3, "boxtree")] = {200, bytesOf(folderTree({})), false};
    fake.routes[covers::tgdbSearchUrl(library::Platform::Ps3, "Sorcery (USA)")] = {200, bytesOf(page), false};
    FakeClient::Route img{200, thumb, false};
    img.headers = {{"etag", "\"t1\""}, {"content-length", std::to_string(thumb.size())}};
    fake.routes["https://cdn.thegamesdb.net/images/thumb/boxart/front/12670-1.jpg"] = img;
    const std::string db = root + "/covers.db";
    coversync::Sync sync(fake, {gameAt(dir, "Sorcery (USA)", library::Platform::Ps3)}, db);
    runSync(sync);
    CHECK_EQ(sync.progress().counts.added, 1);
    CHECK_EQ(sync.progress().counts.fallback, 1);
    CHECK_EQ(sync.progress().counts.missing, 0);
    CHECK(framed(dir + "/Sorcery (USA).png"));

    fake.requested.clear();
    coversync::Sync again(fake, {gameAt(dir, "Sorcery (USA)", library::Platform::Ps3)}, db);
    runSync(again);
    CHECK_EQ(again.progress().counts.same, 1);
    for (const std::string& r : fake.requested) CHECK(r.rfind("HEAD ", 0) == 0 || r.find("thegamesdb.net/search") != std::string::npos || r.find("api.github.com") != std::string::npos);

    // some thumbnails of the site are progressive JPEGs the decoder rejects: the larger rendition is used then
    fake.routes["https://cdn.thegamesdb.net/images/thumb/boxart/front/12670-1.jpg"] = {200, bytesOf("\xFF\xD8\xFF broken"), false};
    fake.routes["https://cdn.thegamesdb.net/images/medium/boxart/front/12670-1.jpg"] = {200, imageBytes(720, 827, badge::Format::Jpeg), false};
    CHECK(fsx::removeFile(dir + "/Sorcery (USA).png"));
    coversync::Sync bigger(fake, {gameAt(dir, "Sorcery (USA)", library::Platform::Ps3)}, db);
    runSync(bigger);
    CHECK_EQ(bigger.progress().counts.added, 1);
    CHECK_EQ(bigger.progress().counts.failed, 0);
    CHECK(framed(dir + "/Sorcery (USA).png"));

    // and when that one is broken too, the game is reported as failed, once
    fake.routes["https://cdn.thegamesdb.net/images/medium/boxart/front/12670-1.jpg"] = {200, bytesOf("\xFF\xD8\xFF broken"), false};
    CHECK(fsx::removeFile(dir + "/Sorcery (USA).png"));
    coversync::Sync neither(fake, {gameAt(dir, "Sorcery (USA)", library::Platform::Ps3)}, root + "/none.db");
    runSync(neither);
    CHECK(neither.done());
    CHECK_EQ(neither.progress().counts.failed, 1);
}

// The console checks every server certificate against data/cacert.bin. cdn.thegamesdb.net is signed through
// Google Trust Services (GTS Root R4, cross-signed by GlobalSign Root CA): without those roots the Sorcery
// download failed on the console with "SSL peer certificate was not OK".
static void testCaBundleHasTheRoots() {
    std::string pem;
    CHECK(fsx::readFile("data/cacert.bin", pem));
    int certs = 0;
    for (auto at = pem.find("-----BEGIN CERTIFICATE-----"); at != std::string::npos; at = pem.find("-----BEGIN CERTIFICATE-----", at + 1)) ++certs;
    CHECK(certs >= 14);  // 9 before, plus GlobalSign Root CA and GTS Root R1 to R4
}

static void testCoverSyncFailures() {
    const std::string root = tempDir("syncfail");
    fsx::makeDirs(root + "/PS2ISO");
    fsx::makeDirs(root + "/PSXISO");
    fsx::writeBytes(root + "/PS2ISO/A (USA).iso", {});
    fsx::writeBytes(root + "/PSXISO/B (USA).bin", {});
    std::vector<library::Game> games = {gameAt(root + "/PS2ISO", "A (USA)", library::Platform::Ps2),
                                        gameAt(root + "/PSXISO", "B (USA)", library::Platform::Psx, ".bin")};
    auto text = [](const std::string& s) { return FakeClient::Route{200, bytesOf(s), false}; };

    {  // offline: every list fails, the run still ends and says so
        FakeClient fake;
        fake.routes[covers::treeUrl(covers::sourceFor(library::Platform::Ps2), "master")].fail = true;
        fake.routes[covers::treeUrl(covers::sourceFor(library::Platform::Psx), "master")].fail = true;
        coversync::Sync sync(fake, games);
        runSync(sync);
        CHECK(sync.done());
        CHECK_EQ(sync.progress().indexErrors, 2);
        CHECK_EQ(sync.progress().counts.failed, 2);
        CHECK_EQ(sync.progress().index, 2);
    }
    {  // rate limited (403) on the first repository, fine on the second
        FakeClient fake;
        const covers::Source& s2 = covers::sourceFor(library::Platform::Ps2);
        const covers::Source& s1 = covers::sourceFor(library::Platform::Psx);
        fake.routes[covers::treeUrl(s2, "master")] = {403, bytesOf("{\"message\":\"rate limit\"}"), false};
        fake.routes[covers::treeUrl(s1, "master")] = text(kRootTree);
        fake.routes[covers::treeUrl(s1, "boxtree")] = text(folderTree({}));
        coversync::Sync sync(fake, games);
        runSync(sync);
        CHECK_EQ(sync.progress().indexErrors, 1);
        CHECK_EQ(sync.progress().counts.failed, 1);
        CHECK_EQ(sync.progress().counts.missing, 1);
        CHECK(sync.progress().lastError.find("403") != std::string::npos);
    }
    {  // a list the repository cut short is refused
        FakeClient fake;
        const covers::Source& s2 = covers::sourceFor(library::Platform::Ps2);
        fake.routes[covers::treeUrl(s2, "master")] = text(kRootTree);
        fake.routes[covers::treeUrl(s2, "boxtree")] = text(R"({"tree":[],"truncated":true})");
        coversync::Sync sync(fake, {games[0]});
        runSync(sync);
        CHECK_EQ(sync.progress().indexErrors, 1);
    }
    {  // PS3 with the repository down: the fallback server still serves the cover
        const std::string ps3 = root + "/PS3ISO";
        fsx::makeDirs(ps3);
        fsx::writeBytes(ps3 + "/G (USA).iso", makeIso("BLUS12345"));
        FakeClient fake;
        fake.routes[covers::treeUrl(covers::sourceFor(library::Platform::Ps3), "master")] = {500, {}, false};
        fake.routes[covers::gametdbUrl("BLUS12345", "US")] = {200, imageBytes(100, 140, badge::Format::Jpeg), false};
        coversync::Sync sync(fake, {gameAt(ps3, "G (USA)", library::Platform::Ps3)});
        runSync(sync);
        CHECK_EQ(sync.progress().indexErrors, 1);
        CHECK_EQ(sync.progress().counts.added, 1);
        CHECK_EQ(sync.progress().counts.fallback, 1);
        CHECK(framed(ps3 + "/G (USA).png"));
    }
    {  // a link that points nowhere, and a link loop
        const std::string dir = root + "/PS2ISO";
        const Bytes loopText = bytesOf("Loop B (USA).png"), loopBack = bytesOf("Loop A (USA).png");
        fsx::writeBytes(dir + "/Loop A (USA).iso", {});
        fsx::writeBytes(dir + "/Dead (USA).iso", {});
        FakeClient fake;
        const covers::Source& s2 = covers::sourceFor(library::Platform::Ps2);
        fake.routes[covers::treeUrl(s2, "master")] = text(kRootTree);
        fake.routes[covers::treeUrl(s2, "boxtree")] =
            text(folderTree({{"Loop A (USA).png", sha1::gitBlob(loopText), "120000"}, {"Loop B (USA).png", sha1::gitBlob(loopBack), "120000"},
                             {"Dead (USA).png", sha1::gitBlob(bytesOf("Gone (USA).png")), "120000"}}));
        fake.routes[covers::imageUrl(s2, "Loop A (USA)")] = {200, loopText, false};
        fake.routes[covers::imageUrl(s2, "Loop B (USA)")] = {200, loopBack, false};
        fake.routes[covers::imageUrl(s2, "Dead (USA)")] = {200, bytesOf("Gone (USA).png"), false};
        coversync::Sync sync(fake, {gameAt(dir, "Loop A (USA)", library::Platform::Ps2), gameAt(dir, "Dead (USA)", library::Platform::Ps2)});
        runSync(sync);
        CHECK(sync.done());
        CHECK_EQ(sync.progress().counts.failed, 2);
        CHECK_EQ(sync.progress().counts.added, 0);
    }
    {  // cancel: stops at once, tells the client and keeps what was done
        FakeClient fake;
        coversync::Sync sync(fake, games);
        sync.step();
        sync.cancel();
        CHECK(sync.done() && sync.progress().cancelled);
        CHECK_EQ(fake.cancels, 1);
    }
}

static void testGfx() {
    gfx::Canvas c(1280, 720, loadFont(false), loadFont(true));
    CHECK(c.hasFont());
    c.clear({10, 20, 30});
    CHECK_EQ(pixelAt(c, 5, 5), 0xFF0A141Eu);
    c.fill(100, 100, 200, 100, 20, {255, 0, 0});
    CHECK_EQ(pixelAt(c, 200, 150), 0xFFFF0000u);   // solid inside
    CHECK_EQ(pixelAt(c, 100, 100), 0xFF0A141Eu);   // rounded corner leaves the background
    c.fill(400, 100, 100, 100, 0, {0, 255, 0, 128});
    const std::uint32_t half = pixelAt(c, 450, 150);
    CHECK(((half >> 8) & 0xFF) > 120 && ((half >> 8) & 0xFF) < 150);  // 50% alpha over the background
    c.circle(640, 400, 50, {0, 0, 255});
    CHECK_EQ(pixelAt(c, 640, 400), 0xFF0000FFu);
    CHECK_EQ(pixelAt(c, 640, 330), 0xFF0A141Eu);
    c.clear({0, 0, 0});
    c.stroke(100, 100, 100, 100, 10, 6, {255, 255, 255});
    CHECK_EQ(pixelAt(c, 150, 150), 0xFF000000u);   // the inside stays empty
    CHECK(pixelAt(c, 150, 102) != 0xFF000000u);    // the border is painted

    // thumbnails: box filter keeps colour and alpha, and a 1:1 blit matches the size
    {
        const badge::Image im = makeCover(300, 200);
        const auto th = gfx::Canvas::thumbnail(im.rgba, im.w, im.h, 124, 124);
        CHECK(th && th->w == 124 && th->h == 124);
        if (th) {
            const std::uint32_t mid = th->px[62 * 124 + 62];
            CHECK_EQ(mid >> 24, 255u);
            CHECK(std::abs(int((mid >> 16) & 0xFF) - (40 + 150 * 120 / 300)) < 6);
            c.clear({0, 0, 0});
            c.blit(*th, 20, 20, 124, 124, 8);
            CHECK_EQ(pixelAt(c, 20 + 62, 20 + 62), mid);  // copied, not resampled
            CHECK_EQ(pixelAt(c, 20, 20), 0xFF000000u);     // rounded corner masked
        }
        CHECK(!gfx::Canvas::thumbnail(im.rgba, 0, 0, 124, 124));
    }

    // text
    CHECK(c.textWidth("HomeTidy", gfx::Size::Body) > 80);
    CHECK(c.textWidth("HomeTidy", gfx::Size::Large) > c.textWidth("HomeTidy", gfx::Size::Body));
    CHECK_EQ(c.textWidth("", gfx::Size::Body), 0);
    CHECK(c.textWidth("a\xC3\xA7\xC3\xA3o \xE2\x80\xA6", gfx::Size::Body) > 0);   // accents and the ellipsis exist in the font
    c.clear({0, 0, 0});
    const int drawn = c.text("Hello", gfx::Size::Body, {255, 255, 255}, 100, 100);
    CHECK(drawn > 40);
    bool lit = false;
    for (int y = 100; y < 135 && !lit; ++y) {
        for (int x = 100; x < 100 + drawn && !lit; ++x) lit = pixelAt(c, x, y) != 0xFF000000u;
    }
    CHECK(lit);
    // a limit shortens the text with an ellipsis, right alignment ends at x
    const int limited = c.text("A very long title that cannot fit", gfx::Size::Body, {255, 255, 255}, 100, 200, gfx::Align::Left, 150);
    CHECK(limited <= 150);
    const auto lines = c.wrap("one two three four five six seven eight", gfx::Size::Body, 200);
    CHECK(lines.size() > 1);
    for (const auto& l : lines) CHECK(c.textWidth(l, gfx::Size::Body) <= 200);
    CHECK(c.lineHeight(gfx::Size::Body) > 26);

    // textures: opaque and transparent pixels
    std::vector<std::uint8_t> rgba(4 * 4 * 4, 0);
    for (int i = 0; i < 8; ++i) {  // left half opaque red
        rgba[std::size_t(i / 2) * 16 + (i % 2) * 4] = 255;
        rgba[std::size_t(i / 2) * 16 + (i % 2) * 4 + 3] = 255;
    }
    const auto tex = gfx::Canvas::texture(rgba, 4, 4);
    CHECK(tex != nullptr);
    c.clear({0, 0, 255});
    c.blit(*tex, 0, 0, 40, 40);
    CHECK_EQ(pixelAt(c, 5, 20), 0xFFFF0000u);
    CHECK_EQ(pixelAt(c, 35, 20), 0xFF0000FFu);
    CHECK(gfx::Canvas::texture({}, 0, 0) == nullptr);

    // other output sizes keep the 16:9 layout centred
    gfx::Canvas hd(1920, 1080, loadFont(false), loadFont(true));
    hd.fill(0, 0, 1280, 720, 0, {255, 0, 0});
    CHECK_EQ(pixelAt(hd, 1919, 1079), 0xFFFF0000u);
    gfx::Canvas sd(720, 480, loadFont(false), loadFont(true));
    sd.clear({0, 0, 255});
    sd.fill(0, 0, 1280, 720, 0, {255, 0, 0});
    CHECK_EQ(pixelAt(sd, 360, 240), 0xFFFF0000u);
    CHECK_EQ(pixelAt(sd, 360, 5), 0xFF0000FFu);  // letterbox bar
}

// -------------------------------------------------------------------- app --

static platform::Input press(char k) {
    platform::Input i;
    switch (k) {
        case 'A': i.a = true; break;
        case 'B': i.b = true; break;
        case 'R': i.r = true; break;
        case 'r': i.right = true; break;
        case 'l': i.left = true; break;
        default: break;
    }
    return i;
}

static void testApp() {
    const std::string root = tempDir("app");
    const std::string hdd = root + "/dev_hdd0";
    fsx::makeDirs(hdd + "/xmlhost/game_plugin");
    fsx::makeDirs(hdd + "/PS3ISO");
    const std::vector<std::pair<std::string, std::string>> games = {
        {"0001", "Resistance 3 (USA)"}, {"0002", "Resistance - Fall of Man (USA)"}, {"0003", "Alpha Protocol (USA)"}};
    const std::string xml = sampleXml(games, {"0001", "0002", "0003"});
    touch(hdd + "/xmlhost/game_plugin/mygames.xml", xml);
    Bytes cover;
    badge::encode(makeCover(), badge::Format::Png, cover);
    for (const auto& g : games) {
        touch(hdd + "/PS3ISO/" + g.second + ".iso");
        if (g.first != "0002") fsx::writeBytes(hdd + "/PS3ISO/" + g.second + ".png", cover);  // one game has no cover
    }

    platform::Env env;
    env.appDir = hdd + "/hometidy";
    env.xmlPath = hdd + "/xmlhost/game_plugin/mygames.xml";
    env.roots = {{hdd + "/PS3ISO", library::Platform::Ps3}};
    env.storageOk = true;
    gfx::Canvas canvas(1280, 720, loadFont(false), loadFont(true));
    App app(canvas, env);
    for (int i = 0; i < 6; ++i) {
        app.update({});
        app.draw();
    }
    CHECK(app.screen() == App::Screen::Home);
    CHECK(app.takeDirty());

    // sort: preview, confirm, apply
    app.update(press('A'));
    CHECK(app.screen() == App::Screen::SortPreview);
    app.draw();
    app.update(press('A'));
    CHECK(app.screen() == App::Screen::SortConfirm);
    app.draw();
    app.update(press('B'));
    CHECK(app.screen() == App::Screen::SortPreview);
    app.update(press('A'));
    app.update(press('A'));          // confirm: the job runs after a few frames
    for (int i = 0; i < 4; ++i) {
        app.update({});
        app.draw();
    }
    CHECK(app.screen() == App::Screen::SortDone);
    app.draw();
    std::string now;
    CHECK(fsx::readFile(env.xmlPath, now));
    const auto sorted = mygames::List::parse(now);
    CHECK(sorted.has_value());
    if (sorted) {
        CHECK_EQ(sorted->segments()[0].games[0].key, std::string("0003"));  // Alpha Protocol
        CHECK_EQ(sorted->segments()[0].games[1].key, std::string("0002"));  // Resistance: Fall of Man
        CHECK_EQ(sorted->segments()[0].games[2].key, std::string("0001"));  // Resistance 3
    }
    CHECK_EQ(fsx::listDir(env.appDir + "/backup").size(), size_t(1));

    // mark: the second game has no cover, the first one does
    app.update(press('B'));
    CHECK(app.screen() == App::Screen::Home);
    app.update(press('r'));  // Update games
    app.update(press('r'));  // Mark as completed
    app.update(press('A'));
    CHECK(app.screen() == App::Screen::Mark);
    app.takeDirty();
    app.draw();
    CHECK(app.takeDirty());   // covers load one per frame: the first draw leaves one pending
    app.draw();
    app.draw();
    CHECK(!app.takeDirty());  // all loaded, no more redraws requested
    const std::string coverPath = hdd + "/PS3ISO/Alpha Protocol (USA).png";  // first in order
    app.update(press('A'));
    CHECK(tasks::coverState(coverPath) == tasks::CoverState::Marked);
    app.draw();
    app.update(press('A'));
    CHECK(tasks::coverState(coverPath) == tasks::CoverState::Plain);
    Bytes after;
    CHECK(fsx::readBytes(coverPath, after));
    CHECK(after == cover);
    platform::Input right;
    right.right = true;
    app.update(right);  // game without cover: a toast, nothing written
    app.update(press('A'));
    app.draw();
    CHECK(!fsx::exists(hdd + "/PS3ISO/Resistance - Fall of Man (USA).png"));
    app.update(press('B'));
    CHECK(app.screen() == App::Screen::Home);

    // a missing game list gives a message instead of a crash
    fsx::removeFile(env.xmlPath);
    app.update(press('l'));
    app.update(press('l'));   // focus back on "Sort game list"
    app.update(press('A'));
    CHECK(app.screen() == App::Screen::Message);
    app.draw();
}

static void testCoversScreen() {
    const std::string root = tempDir("covscreen");
    const std::string hdd = root + "/dev_hdd0";
    fsx::makeDirs(hdd + "/PS3ISO");
    touch(hdd + "/PS3ISO/Resistance 3 (USA).iso");
    platform::Env env;
    env.appDir = hdd + "/hometidy";
    env.xmlPath = hdd + "/none.xml";
    env.roots = {{hdd + "/PS3ISO", library::Platform::Ps3}};
    env.storageOk = true;
    gfx::Canvas canvas(1280, 720, loadFont(false), loadFont(true));
    App app(canvas, env);
    for (int i = 0; i < 6; ++i) {
        app.update({});
        app.draw();
    }
    app.update(press('r'));  // to the second card
    app.update(press('r'));  // to the third
    app.update(press('r'));  // to the fourth: Update covers
    app.update(press('A'));
    CHECK(app.screen() == App::Screen::Covers);
    app.draw();
    app.update(press('A'));  // start: the host client is offline, so the run ends with a failure
    for (int i = 0; i < 20; ++i) {
        app.update({});
        app.draw();
    }
    CHECK(app.screen() == App::Screen::Covers);
    app.update(press('A'));  // back from the summary
    CHECK(app.screen() == App::Screen::Home);
}

// ------------------------------------------------------ NTFS external drive --
// webMAN mounts an NTFS drive with its own driver, so the app cannot open it. What it can read is on the internal
// disk: one stub per game in wmtmp ("<name>.ntfs[PS3ISO]", or "<name>.iso.ntfs[PS3ISO]"), and the cover webMAN shows
// is the image next to the stub. The names below are shaped like the ones read from the owner's console.

static library::Game gameNamed(const std::vector<library::Game>& games, const std::string& name) {
    for (const auto& g : games) {
        if (g.name == name) return g;
    }
    return {};
}

static void testNtfsLibrary() {
    const std::string root = tempDir("ntfslib");
    const std::string iso = root + "/PS3ISO", wm = root + "/wmtmp";
    fsx::makeDirs(iso);
    fsx::makeDirs(wm);
    touch(iso + "/Internal (USA).iso");
    touch(iso + "/Moved (USA).png");  // the cover left behind when the game moved to the external drive
    touch(wm + "/Moved (USA).ntfs[PS3ISO]");
    touch(wm + "/Ascension (USA).iso.ntfs[PS3ISO]");
    touch(wm + "/Ascension (USA).iso.PNG");
    touch(wm + "/Ascension (USA).PNG");
    touch(wm + "/Ascension (USA).SFO");
    touch(wm + "/[Sub] Boxed (USA).ntfs[PSXISO]");
    touch(wm + "/Internal (USA).ntfs[PS3ISO]");  // also on the internal disk: webMAN hides the external one
    touch(wm + "/Movie.ntfs[DVDISO]");
    touch(wm + "/Disc (Track 02).ntfs[PSXISO]");
    touch(wm + "/slist.bin");

    CHECK_EQ(library::stubName("Moved (USA).ntfs[PS3ISO]"), std::string("Moved (USA)"));
    CHECK_EQ(library::stubName("Ascension (USA).iso.ntfs[PS3ISO]"), std::string("Ascension (USA)"));
    CHECK_EQ(library::stubName("[Sub] Boxed (USA).ntfs[PSXISO]"), std::string("Boxed (USA)"));
    CHECK_EQ(library::stubName("Moved (USA).iso"), std::string(""));

    const auto games = library::scan({{iso, library::Platform::Ps3}}, wm);
    CHECK_EQ(games.size(), size_t(4));  // Internal, Moved, Ascension, Boxed

    const library::Game internal = gameNamed(games, "Internal (USA)");
    CHECK(!internal.ntfs);
    CHECK_EQ(internal.cover, iso + "/Internal (USA).png");

    const library::Game moved = gameNamed(games, "Moved (USA)");
    CHECK(moved.ntfs && moved.platform == library::Platform::Ps3);
    CHECK_EQ(moved.image, std::string(""));
    // upper case: on mounting a game webMAN writes the disc icon to "<name>.PNG" only when there is none
    CHECK_EQ(moved.cover, wm + "/Moved (USA).PNG");
    CHECK_EQ(moved.kept, iso + "/Moved (USA).png");
    CHECK_EQ(moved.sfo, std::string(""));

    const library::Game asc = gameNamed(games, "Ascension (USA)");
    CHECK_EQ(asc.title, std::string("Ascension"));
    CHECK_EQ(asc.image, wm + "/Ascension (USA).iso.PNG");  // the file webMAN looks at for this stub
    CHECK_EQ(asc.cover, asc.image);                          // written over, so nothing hides the new cover
    CHECK_EQ(asc.sfo, wm + "/Ascension (USA).SFO");

    CHECK(gameNamed(games, "Boxed (USA)").platform == library::Platform::Psx);
    CHECK_EQ(library::scan({{iso, library::Platform::Ps3}}).size(), size_t(1));  // no wmtmp: folders only
}

static void testNtfsAdopt() {
    const std::string root = tempDir("adopt");
    const std::string backup = root + "/backup", old = root + "/old.png", target = root + "/new.png";
    const Bytes plain = imageBytes(160, 160), icon0 = imageBytes(320, 176);

    // the old cover was marked by the app, so its original is saved
    fsx::writeBytes(old, plain);
    CHECK(tasks::markCover(old, backup).status == tasks::Status::Ok);
    Bytes marked;
    CHECK(fsx::readBytes(old, marked));

    CHECK(tasks::adoptCover(old, target, backup).status == tasks::Status::Ok);  // nothing there yet
    Bytes now;
    CHECK(fsx::readBytes(target, now) && now == marked);
    CHECK(tasks::adoptCover(old, target, backup).status == tasks::Status::NothingToDo);
    CHECK(tasks::unmarkCover(target, backup).status == tasks::Status::Ok);
    CHECK(fsx::readBytes(target, now) && now == plain);  // exact original, carried over with the mark
    CHECK(tasks::adoptCover(old, target, backup).status == tasks::Status::NothingToDo);  // an unmark stays

    fsx::writeBytes(target, icon0);  // webMAN's disc icon is not a cover anybody chose
    CHECK(tasks::isDiscIcon(target));
    CHECK(tasks::adoptCover(old, target, backup).status == tasks::Status::Ok);
    CHECK(tasks::coverState(target) == tasks::CoverState::Marked);

    const Bytes markedIcon = imageBytes(320, 176, badge::Format::Png, true);
    fsx::writeBytes(target, markedIcon);  // marked by the user: keep it
    CHECK(tasks::adoptCover(old, target, backup).status == tasks::Status::NothingToDo);
    CHECK(fsx::readBytes(target, now) && now == markedIcon);

    touch(root + "/junk.png", "not an image");
    CHECK(tasks::adoptCover(root + "/junk.png", root + "/other.png", backup).status == tasks::Status::Unsupported);
    CHECK(!fsx::exists(root + "/other.png"));

    // the copy the app keeps of an NTFS cover, to put back when webMAN writes the disc icon over it
    const std::string cover = root + "/cover.PNG", master = root + "/ntfs/PS3_Game.png";
    fsx::writeBytes(cover, icon0);
    CHECK(tasks::rememberCover(cover, master, backup).status == tasks::Status::NothingToDo);  // nothing worth keeping
    CHECK(!fsx::exists(master));
    fsx::writeBytes(cover, plain);
    CHECK(tasks::markCover(cover, backup).status == tasks::Status::Ok);
    CHECK(tasks::rememberCover(cover, master, backup).status == tasks::Status::Ok);
    CHECK(tasks::rememberCover(cover, master, backup).status == tasks::Status::NothingToDo);
    CHECK(fsx::removeFile(tasks::coverBackupPath(cover, backup)));  // as if the stub changed its name
    const std::string renamed = root + "/cover.iso.PNG";
    CHECK(tasks::adoptCover(master, renamed, backup).status == tasks::Status::Ok);
    CHECK(tasks::coverState(renamed) == tasks::CoverState::Marked);
    CHECK(tasks::unmarkCover(renamed, backup).status == tasks::Status::Ok);
    CHECK(fsx::readBytes(renamed, now) && now == plain);
}

static std::string ntfsEntry(const std::string& key, const std::string& title, const std::string& encodedStub) {
    return "<T key=\"" + key + "\" include=\"inc\"><P key=\"icon\"><>/dev_hdd0/tmp/wm_icons/icon_wm_ps3.png</></P><P key=\"title\"><>" +
           title + "</></P><P key=\"module_action\"><>/mount_ps3/dev_hdd0/tmp/wmtmp/" + encodedStub +
           "</></P><P key=\"info\"><>ntfs0/PS3ISO</></P></T>";
}

static std::string ntfsXml(const std::string& defs, const std::vector<std::string>& order) {
    std::string x = "<X><V id=\"seg_wm_ps3_items\"><A>" + defs + "</A><I>";
    for (const auto& k : order) x += tag(k);
    return x + "</I></V></X>";
}

// With "PARAM.SFO" on in webMAN, an NTFS game can carry the title from the disc; the file name is what the series
// table knows, and what the internal games are sorted by.
static void testNtfsSort() {
    const std::string xml = ntfsXml(
        ntfsEntry("0001", "Zeta Title From Disc\xE2\x84\xA2", "Alpha+Protocol+(USA).ntfs[PS3ISO]") +
            entry("0002", "Folklore (USA)", "Folklore (USA)") +
            ntfsEntry("0003", "AAA Disc Title", "Resistance+3+(USA).iso.ntfs%5BPS3ISO%5D"),
        {"0003", "0002", "0001"});
    const auto plan = tasks::planSort(xml, rules());
    CHECK(plan.has_value());
    if (!plan) return;
    const auto sorted = mygames::List::parse(plan->sorted);
    CHECK(sorted.has_value());
    if (!sorted) return;
    CHECK_EQ(sorted->segments()[0].games[0].key, std::string("0001"));  // Alpha Protocol
    CHECK_EQ(sorted->segments()[0].games[1].key, std::string("0002"));  // Folklore
    CHECK_EQ(sorted->segments()[0].games[2].key, std::string("0003"));  // Resistance 3
    CHECK_EQ(plan->segments[0].rows[0].name, std::string("Zeta Title From Disc\xE2\x84\xA2"));  // shown as the XMB shows it
}

static void testNtfsSync() {
    const std::string root = tempDir("ntfssync");
    const std::string wm = root + "/wmtmp", db = root + "/covers.db", backup = root + "/backup";
    fsx::makeDirs(wm);
    const Bytes box = imageBytes(400, 600), disc = imageBytes(320, 176), own = imageBytes(160, 160);

    touch(wm + "/With Id (USA).ntfs[PS3ISO]");  // title id from the SFO webMAN extracted, not from the disc
    fsx::writeBytes(wm + "/With Id (USA).SFO", sfoWith("TITLE_ID", "BLUS55555"));
    touch(wm + "/Own Cover (USA).ntfs[PS3ISO]");  // no id and not in the repository: nothing better to offer
    fsx::writeBytes(wm + "/Own Cover (USA).png", own);
    touch(wm + "/Done (USA).iso.ntfs[PS3ISO]");  // marked on the disc icon, then covers updated
    fsx::writeBytes(wm + "/Done (USA).iso.PNG", imageBytes(320, 176, badge::Format::Png, true));
    touch(wm + "/Fresh (USA).ntfs[PS3ISO]");
    touch(wm + "/Icon Only (USA).ntfs[PS3ISO]");  // the disc icon is not a cover: still searched for
    fsx::writeBytes(wm + "/Icon Only (USA).PNG", disc);

    const covers::Source& s3 = covers::sourceFor(library::Platform::Ps3);
    FakeClient fake;
    fake.routes[covers::treeUrl(s3, "master")] = FakeClient::Route{200, bytesOf(kRootTree)};
    fake.routes[covers::treeUrl(s3, "boxtree")] = FakeClient::Route{
        200, bytesOf(folderTree({{"Done (USA).png", sha1::gitBlob(box)}, {"Fresh (USA).png", sha1::gitBlob(box)}}))};
    fake.routes[covers::imageUrl(s3, "Done (USA)")] = FakeClient::Route{200, box};
    fake.routes[covers::imageUrl(s3, "Fresh (USA)")] = FakeClient::Route{200, box};
    fake.routes[covers::gametdbUrl("BLUS55555", "US")] = FakeClient::Route{200, box};

    const auto games = library::scan({}, wm);
    coversync::Sync sync(fake, games, db, backup);
    runSync(sync);
    const coversync::Counts c = sync.progress().counts;
    CHECK_EQ(c.added, 2);     // With Id, Fresh
    CHECK_EQ(c.replaced, 1);  // Done
    CHECK_EQ(c.same, 1);      // Own Cover
    CHECK_EQ(c.missing, 1);   // Icon Only: nothing online, searched by name
    CHECK_EQ(c.failed, 0);
    CHECK(framed(wm + "/With Id (USA).PNG"));
    CHECK(framed(wm + "/Fresh (USA).PNG"));
    Bytes now;
    CHECK(fsx::readBytes(wm + "/Own Cover (USA).png", now) && now == own);
    for (const std::string& url : fake.requested) CHECK(url.find("Own%20Cover") == std::string::npos);

    // the mark follows the new picture, and removing it leaves the new picture
    const std::string done = wm + "/Done (USA).iso.PNG";
    CHECK(framed(done));
    CHECK(tasks::coverState(done) == tasks::CoverState::Marked);
    CHECK(tasks::unmarkCover(done, backup).status == tasks::Status::Ok);
    CHECK(framed(done));
    CHECK(tasks::coverState(done) == tasks::CoverState::Plain);
    CHECK(tasks::markCover(done, backup).status == tasks::Status::Ok);

    coversync::Sync again(fake, library::scan({}, wm), db, backup);
    runSync(again);
    CHECK_EQ(again.progress().counts.replaced, 0);
    CHECK(tasks::coverState(done) == tasks::CoverState::Marked);
}

// GameTDB's list of PS3 titles ("ID = Title"): a dump name finds the ids of the same title, best first.
static const char* const kTitleList =
    "TITLES = https://www.gametdb.com (type: PS3 language: EN version: 20261227185021)\r\n"
    "BCAS20309 = Final Fantasy X / X-2 HD Remaster\r\n"
    "BLES01880 = Final Fantasy X \r\n"
    "BLUS31211 = Final Fantasy X \r\n"
    "BLUS31998 = Final Fantasy XIII-2\r\n"
    "BLES00713 = Dante's Inferno\r\n"
    "NPUB30478 = Dante's Inferno\r\n"
    "BLUS30405 = Dante's Inferno\r\n"
    "BLES01916 = The Evil Within\r\n"
    "BLUS31374 = The Evil Within\r\n"
    "BLES01329 = The Elder Scrolls V: Skyrim\r\n"
    "BLUS30866 = The Elder Scrolls V Skyrim\r\n"
    "BLUS12345 = Ratchet & Clank: Into the Nexus\r\n"
    "BCUS98259 = The Ico &amp; Shadow of the Colossus Collection\r\n"
    "BCUS90190 = The Ico &amp; Shadow of the Colossus Collection\r\n"
    "not a title line\r\n";

static void testTitleListNames() {
    using V = std::vector<std::string>;
    const covers::TitleList list = covers::parseTitleList(kTitleList);
    CHECK_EQ(covers::titleIdsByName(list, "Dante's Inferno (USA) (En,Fr,Es)"), (V{"BLUS30405", "BLES00713", "NPUB30478"}));
    CHECK_EQ(covers::titleIdsByName(list, "Dante's Inferno (Europe) (En,Fr)").front(), std::string("BLES00713"));
    CHECK_EQ(covers::titleIdsByName(list, "Evil Within, The (USA) (En,Fr,Es)"), (V{"BLUS31374", "BLES01916"}));
    CHECK_EQ(covers::titleIdsByName(list, "Elder Scrolls V, The - Skyrim (USA, Asia) (En,Fr,Es)"), (V{"BLUS30866", "BLES01329"}));
    CHECK_EQ(covers::titleIdsByName(list, "Ratchet & Clank - Into the Nexus (USA)"), (V{"BLUS12345"}));
    // The list writes "&" as "&amp;"; the dump name has a plain "&", a trailing ", The" and a beta date.
    CHECK_EQ(covers::titleIdsByName(list, "Ico & Shadow of the Colossus Collection, The (USA) (En,Fr,Es) (Beta) (2011-01-13)"),
             (V{"BCUS98259", "BCUS90190"}));
    // a compilation disc is listed under its first game: tried after the title as written
    CHECK_EQ(covers::titleIdsByName(list, "Final Fantasy X + X-2 - HD Remaster (USA, Canada) (En,Fr,De,Es,It)"),
             (V{"BCAS20309", "BLUS31211", "BLES01880"}));
    // never a title that only starts the same way
    CHECK_EQ(covers::titleIdsByName(list, "Final Fantasy XIII-2 (USA, Canada) (En,Fr,Es)"), (V{"BLUS31998"}));
    CHECK(covers::titleIdsByName(list, "Final Fantasy (USA)").empty());
    CHECK(covers::titleIdsByName(list, "Nothing Like It (USA)").empty());
    CHECK(covers::titleIdsByName(covers::parseTitleList(""), "Dante's Inferno (USA)").empty());
    CHECK(covers::titleListUrl().find("https://www.gametdb.com/") == 0);
}

// An NTFS game that has no title id (no SFO) and no cover is found by name on GameTDB, after the repository and
// TheGamesDB came up empty. The list is fetched once, and only when a game needs it.
static void testNtfsSyncByName() {
    const std::string root = tempDir("ntfsname");
    const std::string wm = root + "/wmtmp", db = root + "/covers.db", backup = root + "/backup";
    fsx::makeDirs(wm);
    const Bytes box = imageBytes(400, 600), disc = imageBytes(320, 176), own = imageBytes(160, 160);

    touch(wm + "/Dante's Inferno (USA) (En,Fr,Es).ntfs[PS3ISO]");
    touch(wm + "/Evil Within, The (USA) (En,Fr,Es).ntfs[PS3ISO]");
    touch(wm + "/Nothing Like It (USA).ntfs[PS3ISO]");
    touch(wm + "/Ratchet & Clank - Into the Nexus (USA).ntfs[PS3ISO]");  // the disc icon is not a cover: still looked for
    fsx::writeBytes(wm + "/Ratchet & Clank - Into the Nexus (USA).PNG", disc);
    touch(wm + "/Kept (USA).ntfs[PS3ISO]");  // has a cover and no id: left alone, never swapped for a guess
    fsx::writeBytes(wm + "/Kept (USA).png", own);

    const covers::Source& s3 = covers::sourceFor(library::Platform::Ps3);
    FakeClient fake;
    fake.routes[covers::treeUrl(s3, "master")] = FakeClient::Route{200, bytesOf(kRootTree)};
    fake.routes[covers::treeUrl(s3, "boxtree")] = FakeClient::Route{200, bytesOf(folderTree({}))};
    fake.routes[covers::titleListUrl()] = FakeClient::Route{200, bytesOf(kTitleList)};
    fake.routes[covers::gametdbUrl("BLUS30405", "US")] = FakeClient::Route{200, box};
    fake.routes[covers::gametdbUrl("BLUS31374", "US")] = FakeClient::Route{200, box};
    fake.routes[covers::gametdbUrl("BLUS12345", "US")] = FakeClient::Route{200, box};

    coversync::Sync sync(fake, library::scan({}, wm), db, backup);
    runSync(sync);
    const coversync::Counts c = sync.progress().counts;
    CHECK_EQ(c.added, 2);      // Dante's Inferno, The Evil Within
    CHECK_EQ(c.replaced, 1);   // Ratchet & Clank: its disc icon
    CHECK_EQ(c.same, 1);       // Kept
    CHECK_EQ(c.missing, 1);    // Nothing Like It
    CHECK_EQ(c.failed, 0);
    CHECK_EQ(c.fallback, 3);
    CHECK(sync.progress().missing == std::vector<std::string>{"Nothing Like It (USA)"});
    CHECK(framed(wm + "/Dante's Inferno (USA) (En,Fr,Es).PNG"));
    CHECK(framed(wm + "/Evil Within, The (USA) (En,Fr,Es).PNG"));
    CHECK(framed(wm + "/Ratchet & Clank - Into the Nexus (USA).PNG"));
    Bytes now;
    CHECK(fsx::readBytes(wm + "/Kept (USA).png", now) && now == own);
    CHECK_EQ(std::count(fake.requested.begin(), fake.requested.end(), covers::titleListUrl()), 1);

    // the next round: covers are there and stay; only the game with no cover looks again
    fake.requested.clear();
    coversync::Sync again(fake, library::scan({}, wm), db, backup);
    runSync(again);
    CHECK_EQ(again.progress().counts.added + again.progress().counts.replaced, 0);
    CHECK_EQ(again.progress().counts.same, 4);
    CHECK_EQ(again.progress().counts.missing, 1);

    // nothing to look for: the list is not fetched
    fsx::removeFile(wm + "/Nothing Like It (USA).ntfs[PS3ISO]");
    fake.requested.clear();
    coversync::Sync quiet(fake, library::scan({}, wm), db, backup);
    runSync(quiet);
    CHECK_EQ(quiet.progress().counts.missing, 0);
    CHECK_EQ(std::count(fake.requested.begin(), fake.requested.end(), covers::titleListUrl()), 0);

    // a list that cannot be read is not an error of the game: it stays without a cover
    FakeClient offline;
    offline.routes[covers::treeUrl(s3, "master")] = FakeClient::Route{200, bytesOf(kRootTree)};
    offline.routes[covers::treeUrl(s3, "boxtree")] = FakeClient::Route{200, bytesOf(folderTree({}))};
    offline.routes[covers::titleListUrl()] = FakeClient::Route{503, {}};
    fsx::makeDirs(root + "/wm2");
    touch(root + "/wm2/Dante's Inferno (USA) (En,Fr,Es).ntfs[PS3ISO]");
    coversync::Sync cut(offline, library::scan({}, root + "/wm2"), "", "");
    runSync(cut);
    CHECK_EQ(cut.progress().counts.missing, 1);
    CHECK_EQ(cut.progress().counts.failed, 0);
}

// A game that came back from the NTFS drive to the internal disk has no cover there, but the completed mark the user
// set is still on the cover left in wmtmp: the new cover gets it. An unmarked leftover (the disc icon) changes nothing.
static void testMarkFollowsGameBackToInternal() {
    const std::string root = tempDir("markback");
    const std::string ps3 = root + "/PS3ISO", wm = root + "/wmtmp", db = root + "/covers.db", backup = root + "/backup";
    fsx::makeDirs(ps3);
    fsx::makeDirs(wm);
    const Bytes box = imageBytes(400, 600);
    touch(ps3 + "/Done Back (USA).iso");
    touch(ps3 + "/Plain Back (USA).iso");
    fsx::writeBytes(wm + "/Done Back (USA).iso.PNG", imageBytes(160, 160, badge::Format::Png, true));
    fsx::writeBytes(wm + "/Plain Back (USA).PNG", imageBytes(320, 176));

    const covers::Source& s3 = covers::sourceFor(library::Platform::Ps3);
    FakeClient fake;
    fake.routes[covers::treeUrl(s3, "master")] = FakeClient::Route{200, bytesOf(kRootTree)};
    fake.routes[covers::treeUrl(s3, "boxtree")] = FakeClient::Route{
        200, bytesOf(folderTree({{"Done Back (USA).png", sha1::gitBlob(box)}, {"Plain Back (USA).png", sha1::gitBlob(box)}}))};
    fake.routes[covers::imageUrl(s3, "Done Back (USA)")] = FakeClient::Route{200, box};
    fake.routes[covers::imageUrl(s3, "Plain Back (USA)")] = FakeClient::Route{200, box};

    coversync::Sync sync(fake, library::scan({{ps3, library::Platform::Ps3}}, wm), db, backup);
    runSync(sync);
    CHECK_EQ(sync.progress().counts.added, 2);
    CHECK(framed(ps3 + "/Done Back (USA).png"));
    CHECK(tasks::coverState(ps3 + "/Done Back (USA).png") == tasks::CoverState::Marked);
    CHECK(tasks::coverState(ps3 + "/Plain Back (USA).png") == tasks::CoverState::Plain);
}

static void testNtfsApp() {
    const std::string root = tempDir("ntfsapp");
    const std::string hdd = root + "/dev_hdd0", wm = hdd + "/tmp/wmtmp";
    fsx::makeDirs(hdd + "/xmlhost/game_plugin");
    fsx::makeDirs(hdd + "/PS3ISO");
    fsx::makeDirs(wm);
    touch(wm + "/Moved (USA).ntfs[PS3ISO]");
    const Bytes old = imageBytes(160, 160, badge::Format::Png, true);
    fsx::writeBytes(hdd + "/PS3ISO/Moved (USA).png", old);
    const std::string xml = ntfsXml(ntfsEntry("0001", "Moved (USA)", "Moved+(USA).ntfs[PS3ISO]"), {"0001"});
    touch(hdd + "/xmlhost/game_plugin/mygames.xml", xml);

    platform::Env env;
    env.appDir = hdd + "/hometidy";
    env.xmlPath = hdd + "/xmlhost/game_plugin/mygames.xml";
    env.roots = {{hdd + "/PS3ISO", library::Platform::Ps3}};
    env.wmtmpDir = wm;
    env.deviceRoot = root;
    env.storageOk = true;
    gfx::Canvas canvas(1280, 720, loadFont(false), loadFont(true));
    App app(canvas, env);
    for (int i = 0; i < 6; ++i) {
        app.update({});
        app.draw();
    }
    Bytes now;
    CHECK(fsx::readBytes(wm + "/Moved (USA).PNG", now) && now == old);  // the cover and its mark came along
    std::string text;
    CHECK(fsx::readFile(env.xmlPath, text) && text == xml);  // opening the app does not write the game list

    app.update(press('r'));
    app.update(press('r'));
    app.update(press('A'));
    CHECK(app.screen() == App::Screen::Mark);
    app.draw();
    app.draw();
    app.update(press('A'));  // unmark: the list now points at the cover instead of the placeholder
    app.draw();
    CHECK(tasks::coverState(wm + "/Moved (USA).PNG") == tasks::CoverState::Plain);
    CHECK(fsx::readFile(env.xmlPath, text));
    CHECK(text.find("<P key=\"icon\"><>/dev_hdd0/tmp/wmtmp/Moved (USA).PNG</>") != std::string::npos);

    // marked again, then webMAN rescans the drive and writes the disc icon over the cover: the next start repairs it
    app.update(press('A'));
    CHECK(tasks::coverState(wm + "/Moved (USA).PNG") == tasks::CoverState::Marked);
    fsx::writeBytes(wm + "/Moved (USA).PNG", imageBytes(320, 176));
    CHECK(fsx::removeFile(hdd + "/PS3ISO/Moved (USA).png"));  // not even the old cover is left
    App restarted(canvas, env);
    for (int i = 0; i < 6; ++i) restarted.update({});
    CHECK(tasks::coverState(wm + "/Moved (USA).PNG") == tasks::CoverState::Marked);
    CHECK(!tasks::isDiscIcon(wm + "/Moved (USA).PNG"));

    // an unmark is remembered too
    restarted.update(press('r'));
    restarted.update(press('r'));
    restarted.update(press('A'));
    restarted.draw();
    restarted.draw();
    restarted.update(press('A'));
    CHECK(tasks::coverState(wm + "/Moved (USA).PNG") == tasks::CoverState::Plain);
    fsx::writeBytes(wm + "/Moved (USA).PNG", imageBytes(320, 176));
    App third(canvas, env);
    for (int i = 0; i < 6; ++i) third.update({});
    CHECK(tasks::coverState(wm + "/Moved (USA).PNG") == tasks::CoverState::Plain);
    CHECK(!tasks::isDiscIcon(wm + "/Moved (USA).PNG"));
}

// ------------------------------------------------------------------- ntp --

// NTP timestamp (seconds since 1900 in the high word, binary fraction in the low word) of a unix time in ms.
static void putNtp(std::uint8_t* out, long long unixMs) {
    const std::uint64_t secs = std::uint64_t(unixMs / 1000) + 2208988800ULL;
    const std::uint64_t frac = (std::uint64_t(unixMs % 1000) << 32) / 1000;
    for (int i = 0; i < 4; ++i) out[i] = std::uint8_t(secs >> (24 - 8 * i));
    for (int i = 0; i < 4; ++i) out[4 + i] = std::uint8_t(frac >> (24 - 8 * i));
}

// What an honest server sends back: it received the request at t2 and answered at t3.
static Bytes ntpReply(const ntp::Packet& req, long long t2, long long t3, int li = 0, int version = 4, int mode = 4, int stratum = 2) {
    Bytes r(ntp::kPacketSize, 0);
    r[0] = std::uint8_t(li << 6 | version << 3 | mode);
    r[1] = std::uint8_t(stratum);
    std::memcpy(&r[24], &req[40], 8);  // originate = the client's transmit timestamp
    putNtp(&r[32], t2);
    putNtp(&r[40], t3);
    return r;
}

constexpr std::uint64_t kNonce = 0x1122334455667788ULL;
static std::uint64_t testRandom() {
    static std::uint64_t n = 0x9E3779B97F4A7C15ULL;
    return n += 0x9E3779B97F4A7C15ULL;
}

static void testNtpPacket() {
    const long long t1 = 1798804800123LL;  // 2027-01-01 12:00:00.123 UTC on the console clock
    const ntp::Packet req = ntp::makeRequest(kNonce);
    CHECK_EQ(int(req[0]), 0x23);  // LI 0, version 4, mode 3 (client)
    // the transmit field holds the random nonce, not the time (so it cannot be guessed from the clock)
    std::uint64_t field = 0;
    for (int i = 0; i < 8; ++i) field = field << 8 | req[40 + i];
    CHECK_EQ(field, kNonce);
    CHECK(ntp::makeRequest(0)[47] == 1);  // never all zero

    // the server is 2 s ahead, the trip takes 40 ms each way and the server needs 10 ms
    const long long offset = 2000, oneWay = 40;
    const long long t2 = t1 + offset + oneWay, t3 = t2 + 10, t4 = t1 + 2 * oneWay + 10;
    const auto s = ntp::readReply(ntpReply(req, t2, t3), req, t1, t4);
    CHECK(s.has_value());
    if (s) {
        CHECK(std::llabs(s->offsetMs - offset) <= 1);
        CHECK(std::llabs(s->delayMs - 2 * oneWay) <= 1);
        CHECK_EQ(s->stratum, 2);
    }
    // a clock that is behind
    const auto b = ntp::readReply(ntpReply(req, t1 - 5000 + 20, t1 - 5000 + 25), req, t1, t1 + 45);
    CHECK(b.has_value() && std::llabs(b->offsetMs + 5000) <= 1);
}

static void testNtpRefusesBadReplies() {
    const long long t1 = 1798804800000LL;
    const ntp::Packet req = ntp::makeRequest(kNonce);
    const long long t4 = t1 + 50;
    const auto good = [&]() { return ntpReply(req, t1 + 20, t1 + 25); };
    CHECK(ntp::readReply(good(), req, t1, t4).has_value());

    Bytes shortReply = good();
    shortReply.resize(47);
    CHECK(!ntp::readReply(shortReply, req, t1, t4));
    CHECK(!ntp::readReply({}, req, t1, t4));
    CHECK(!ntp::readReply(ntpReply(req, t1 + 20, t1 + 25, 0, 4, 3), req, t1, t4));   // mode 3: a client, not a server
    CHECK(!ntp::readReply(ntpReply(req, t1 + 20, t1 + 25, 0, 4, 5), req, t1, t4));   // broadcast
    CHECK(!ntp::readReply(ntpReply(req, t1 + 20, t1 + 25, 3), req, t1, t4));         // server not synchronized
    CHECK(!ntp::readReply(ntpReply(req, t1 + 20, t1 + 25, 0, 2), req, t1, t4));      // version 2
    CHECK(!ntp::readReply(ntpReply(req, t1 + 20, t1 + 25, 0, 4, 4, 0), req, t1, t4));   // kiss-o'-death
    CHECK(!ntp::readReply(ntpReply(req, t1 + 20, t1 + 25, 0, 4, 4, 16), req, t1, t4));  // stratum 16: unsynchronized
    CHECK(ntp::readReply(ntpReply(req, t1 + 20, t1 + 25, 0, 3), req, t1, t4).has_value());  // version 3 servers exist

    Bytes noTime = good();
    std::memset(&noTime[40], 0, 8);  // no transmit timestamp
    CHECK(!ntp::readReply(noTime, req, t1, t4));

    // an answer to another request (or forged without seeing ours)
    const ntp::Packet other = ntp::makeRequest(kNonce + 1);
    CHECK(!ntp::readReply(ntpReply(other, t1 + 20, t1 + 25), req, t1, t4));

    // the server says it held the request longer than the whole trip took: the clocks are inconsistent, refused
    CHECK(!ntp::readReply(ntpReply(req, t1 + 20, t1 + 500), req, t1, t4));
}

static void testNtpEra() {
    // 2040 is past the 2036 rollover of the 32-bit seconds: the reading must not jump back to 1904
    const long long t1 = 2208988800000LL + 4294967296000LL / 2 + 1000000LL;  // well into era 1 on the local clock (year 2037+)
    const ntp::Packet req = ntp::makeRequest(kNonce);
    const auto s = ntp::readReply(ntpReply(req, t1 + 1020, t1 + 1025), req, t1, t1 + 50);
    CHECK(s.has_value() && std::llabs(s->offsetMs - 997) <= 2);  // (1020 + 975) / 2
}

static long long at(const char* iso) {  // the tests below name the instants in UTC: "2027-03-14T07:00:00"
    int y, mo, d, h, mi, s;
    std::sscanf(iso, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s);
    // days from civil (proleptic Gregorian), the same maths as the code under test but written independently
    y -= mo <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return ((era * 146097 + doe - 719468) * 24 + h) * 3600 + mi * 60 + s;
}

static void testZoneDaylightSaving() {
    CHECK_EQ(at("2027-01-01T12:00:00"), 1798804800LL);  // the helper agrees with known values

    // US Eastern, UTC-5: second Sunday of March 02:00 (07:00 UTC), first Sunday of November 02:00 daylight (06:00 UTC)
    const int est = -300;
    CHECK(!ntp::toLocal(at("2027-01-01T12:00:00"), est, false).dst);
    CHECK(ntp::toLocal(at("2027-07-01T12:00:00"), est, false).dst);
    CHECK(!ntp::toLocal(at("2027-03-14T06:59:59"), est, false).dst);
    CHECK(ntp::toLocal(at("2027-03-14T07:00:00"), est, false).dst);
    CHECK(ntp::toLocal(at("2027-11-07T05:59:59"), est, false).dst);
    CHECK(!ntp::toLocal(at("2027-11-07T06:00:00"), est, false).dst);
    CHECK_EQ(ntp::toLocal(at("2027-07-01T12:00:00"), est, false).offsetMinutes, -240);
    CHECK_EQ(ntp::toLocal(at("2027-01-01T12:00:00"), est, true).offsetMinutes, -300);  // the date wins over the console switch
    CHECK(ntp::toLocal(at("2027-07-01T12:00:00"), est, false).region == ntp::Region::Us);

    // European Union: last Sunday of March and October at 01:00 UTC, in every zone
    for (const int zone : {0, 60, 120}) {
        CHECK(!ntp::toLocal(at("2027-03-28T00:59:59"), zone, false).dst);
        CHECK(ntp::toLocal(at("2027-03-28T01:00:00"), zone, false).dst);
        CHECK(ntp::toLocal(at("2027-10-31T00:59:59"), zone, false).dst);
        CHECK(!ntp::toLocal(at("2027-10-31T01:00:00"), zone, false).dst);
    }
    CHECK_EQ(ntp::toLocal(at("2027-07-01T12:00:00"), 60, false).offsetMinutes, 120);

    // South-east Australia (UTC+10): first Sunday of October 02:00 to first Sunday of April 03:00, across the new year
    CHECK(!ntp::toLocal(at("2027-10-02T15:59:59"), 600, false).dst);
    CHECK(ntp::toLocal(at("2027-10-02T16:00:00"), 600, false).dst);
    CHECK(ntp::toLocal(at("2027-12-31T23:59:59"), 600, false).dst);
    CHECK(ntp::toLocal(at("2027-01-01T12:00:00"), 600, false).dst);
    CHECK(ntp::toLocal(at("2027-04-03T15:59:59"), 600, false).dst);
    CHECK(!ntp::toLocal(at("2027-04-03T16:00:00"), 600, false).dst);
    CHECK(!ntp::toLocal(at("2027-07-01T12:00:00"), 600, false).dst);

    // New Zealand (UTC+12): last Sunday of September to first Sunday of April
    CHECK(!ntp::toLocal(at("2027-09-25T13:59:59"), 720, false).dst);
    CHECK(ntp::toLocal(at("2027-09-25T14:00:00"), 720, false).dst);
    CHECK(ntp::toLocal(at("2027-04-03T13:59:59"), 720, false).dst);
    CHECK(!ntp::toLocal(at("2027-04-03T14:00:00"), 720, false).dst);

    // a zone with no known rule (Brasilia, UTC-3) follows the console switch
    CHECK(ntp::regionFor(-180) == ntp::Region::None);
    CHECK(!ntp::toLocal(at("2027-01-01T12:00:00"), -180, false).dst);
    CHECK_EQ(ntp::toLocal(at("2027-01-01T12:00:00"), -180, false).offsetMinutes, -180);
    CHECK_EQ(ntp::toLocal(at("2027-01-01T12:00:00"), -180, true).offsetMinutes, -120);
    CHECK(ntp::toLocal(at("2027-07-01T12:00:00"), -180, true).region == ntp::Region::None);

    // half-hour zone: India, UTC+5:30
    CHECK_EQ(ntp::toLocal(at("2027-06-15T03:04:05"), 330, false).offsetMinutes, 330);
    CHECK_EQ(ntp::stamp(ntp::toLocal(at("2027-06-15T03:04:05"), 330, false)), std::string("20270615_083405"));
    CHECK_EQ(ntp::display(ntp::toLocal(at("2027-06-15T03:04:05"), 330, false)), std::string("2027-06-15 08:34"));
    CHECK_EQ(ntp::offsetText(330), std::string("UTC+05:30"));
    CHECK_EQ(ntp::offsetText(-180), std::string("UTC-03:00"));
    CHECK_EQ(ntp::offsetText(0), std::string("UTC+00:00"));
    // the local clock crosses midnight and the year with the offset
    CHECK_EQ(ntp::stamp(ntp::toLocal(at("2027-12-31T23:59:59"), 60, false)), std::string("20280101_005959"));
    CHECK_EQ(ntp::stamp(ntp::toLocal(at("2027-01-01T01:00:00"), -300, false)), std::string("20261231_200000"));
    CHECK_EQ(std::string(ntp::regionName(ntp::Region::Eu)), std::string("EU"));
    CHECK_EQ(std::string(ntp::regionName(ntp::Region::None)), std::string(""));
}

// A transport that answers from a script; it keeps the requests to check the flow.
class FakeNtp : public ntp::Transport {
public:
    std::map<std::string, long long> offsetOf;   // host -> how far ahead its clock is (absent: no answer)
    std::map<std::string, int> tripMs;           // host -> round trip (default 30)
    std::vector<std::string> asked;
    long long* now = nullptr;                    // the console clock, advanced by the trip
    bool forge = false;                          // answer with a reply to another request
    Bytes exchange(const std::string& host, const ntp::Packet& req, int) override {
        asked.push_back(host);
        const auto it = offsetOf.find(host);
        if (it == offsetOf.end()) return {};
        const int trip = tripMs.count(host) ? tripMs[host] : 30;
        const long long t1 = *now;
        *now += trip;
        const long long t2 = t1 + it->second + trip / 2;
        ntp::Packet used = req;
        if (forge) used = ntp::makeRequest(req[47] + 1000ULL);
        return ntpReply(used, t2, t2);
    }
};

static void testNtpSync() {
    long long now = 1798804800000LL;
    FakeNtp net;
    net.now = &now;
    const auto raw = [&]() { return now; };
    ntp::Clock clock;
    CHECK(!clock.synced());
    CHECK_EQ(clock.utcMs(123), 123LL);  // not synced: the console clock as it is

    // the first server is down, the second answers: 3 queries to the first, then the second
    net.offsetOf["b.test"] = 90000;
    const ntp::SyncResult r = ntp::syncOnce(net, raw, testRandom, clock, {"a.test", "b.test", "c.test"});
    CHECK(r.ok);
    CHECK_EQ(r.server, 1);
    CHECK(std::llabs(r.offsetMs - 90000) <= 2);
    CHECK(clock.synced());
    CHECK_EQ(clock.server(), 1);
    CHECK(std::llabs(clock.utcMs(1000) - 91000) <= 2);
    CHECK_EQ(int(std::count(net.asked.begin(), net.asked.end(), std::string("a.test"))), 3);
    CHECK_EQ(int(std::count(net.asked.begin(), net.asked.end(), std::string("c.test"))), 0);  // never needed

    // a server that answers is asked up to three times and the shortest trip wins
    FakeNtp two;
    two.now = &now;
    two.offsetOf["x.test"] = -4000;
    ntp::Clock c2;
    const auto r2 = ntp::syncOnce(two, raw, testRandom, c2, {"x.test"});
    CHECK(r2.ok && r2.queries == 3 && r2.delayMs <= 30);

    // an answer that took over 5 s is ignored, and so is a forged one
    FakeNtp slow;
    slow.now = &now;
    slow.offsetOf["s.test"] = 1000;
    slow.tripMs["s.test"] = 6000;
    ntp::Clock c3;
    CHECK(!ntp::syncOnce(slow, raw, testRandom, c3, {"s.test"}).ok);
    CHECK(!c3.synced());
    FakeNtp forged;
    forged.now = &now;
    forged.offsetOf["f.test"] = 1000;
    forged.forge = true;
    CHECK(!ntp::syncOnce(forged, raw, testRandom, c3, {"f.test"}).ok);

    // nobody answers: the clock keeps what it had
    FakeNtp none;
    none.now = &now;
    CHECK(!ntp::syncOnce(none, raw, testRandom, clock, {"a.test", "b.test"}).ok);
    CHECK(clock.synced());
    CHECK(std::llabs(clock.offsetMs() - 90000) <= 2);
    CHECK(!ntp::servers().empty());
}

static void testNtpSchedule() {
    CHECK_EQ(ntp::nextDelaySeconds(true, 0), 3600);
    CHECK_EQ(ntp::nextDelaySeconds(true, 5), 3600);
    CHECK_EQ(ntp::nextDelaySeconds(false, 1), 30);
    CHECK_EQ(ntp::nextDelaySeconds(false, 2), 60);
    CHECK_EQ(ntp::nextDelaySeconds(false, 3), 120);
    CHECK_EQ(ntp::nextDelaySeconds(false, 5), 480);
    CHECK_EQ(ntp::nextDelaySeconds(false, 6), 600);
    CHECK_EQ(ntp::nextDelaySeconds(false, 60), 600);

    // the worker: no network for the first two rounds, then it syncs, then it waits an hour and syncs again
    long long now = 1798804800000LL;
    FakeNtp net;
    net.now = &now;
    ntp::Clock clock;
    long long slept = 0;
    int rounds = 0;
    std::vector<std::string> log;
    const auto sleeper = [&](int ms) {
        slept += ms;
        now += ms;
    };
    const auto stop = [&]() { return rounds >= 4; };
    // count a round each time the worker is about to query: a round asks at least one host
    struct Counting : ntp::Transport {
        FakeNtp& inner;
        int& rounds;
        int calls = 0;
        Counting(FakeNtp& n, int& r) : inner(n), rounds(r) {}
        Bytes exchange(const std::string& h, const ntp::Packet& p, int t) override {
            if (calls++ % 3 == 0) {  // first query of a round (3 per server when nobody answers)
                ++rounds;
                if (rounds == 3) inner.offsetOf["pool"] = 7000;  // the network comes back at the third round
            }
            return inner.exchange(h, p, t);
        }
    } counting(net, rounds);
    ntp::run(counting, [&]() { return now; }, testRandom, clock, stop, sleeper, [&](const std::string& l) { log.push_back(l); }, {"pool"});
    CHECK(clock.synced());
    CHECK(std::llabs(clock.offsetMs() - 7000) <= 2);
    CHECK(slept >= (30 + 60) * 1000LL + 3600 * 1000LL);  // two failures backed off, then an hour after the success
    CHECK(!log.empty());
    // an already-true stop ends the loop without a query
    FakeNtp idle;
    idle.now = &now;
    ntp::Clock c2;
    ntp::run(idle, [&]() { return now; }, testRandom, c2, []() { return true; }, sleeper, {}, {"pool"});
    CHECK(idle.asked.empty());
}

// A UDP "server" on the loopback: answers one request like an honest NTP server whose clock is `ahead` ms ahead,
// from its own port or (spoof) from another socket.
static int udpServer(int& port, int& spare) {
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    socklen_t len = sizeof a;
    getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
    port = ntohs(a.sin_port);
    spare = socket(AF_INET, SOCK_DGRAM, 0);  // another port on the same address, for the forged answer
    return fd;
}

static void testNtpUdp() {
    int port = 0, spare = -1;
    const int server = udpServer(port, spare);
    long long ahead = 0;
    bool spoof = false;
    const auto serve = [&](int times) {
      for (int i = 0; i < times; ++i) {
        std::uint8_t buf[512];
        sockaddr_in from{};
        socklen_t len = sizeof from;
        const ssize_t n = recvfrom(server, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &len);
        if (n != ssize_t(ntp::kPacketSize)) continue;
        ntp::Packet req;
        std::memcpy(req.data(), buf, req.size());
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        const long long now = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000 + ahead;
        const Bytes reply = ntpReply(req, now, now);
        sendto(spoof ? spare : server, reply.data(), reply.size(), 0, reinterpret_cast<sockaddr*>(&from), len);
      }
    };
    const auto rawNow = []() {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
    };

    auto net = ntp::makeUdpTransport(port);
    ahead = 3600000;  // the "server" is one hour ahead
    std::thread t1(serve, 3);
    ntp::Clock clock;
    const auto r = ntp::syncOnce(*net, rawNow, testRandom, clock, {"127.0.0.1"});  // three queries, the shortest trip wins
    t1.join();
    CHECK(r.ok && r.queries >= 1);
    CHECK(std::llabs(clock.offsetMs() - 3600000) < 200);

    // an answer from another port is not ours: ignored, and the wait ends without a clock
    spoof = true;
    std::thread t2(serve, 1);
    const ntp::Packet req = ntp::makeRequest(kNonce);
    CHECK(net->exchange("127.0.0.1", req, 300).empty());
    t2.join();

    // nothing listens on the address: no answer, no crash
    auto dead = ntp::makeUdpTransport(port + 1 > 65535 ? 9 : port + 1);
    CHECK(dead->exchange("127.0.0.1", req, 200).empty());
    CHECK(net->exchange("999.999.999.999.invalid", req, 100).empty());
    close(server);
    close(spare);
}

// ---------------------------------------------------------------- refresh --

// webMAN's web server, as far as the refresh sees it: answers after a few steps, or not at all.
class FakeWebman : public http::Client {
public:
    int httpStatus = 200;
    bool unreachable = false;
    int answerAfter = 3;
    std::function<void()> onStart;  ///< What webMAN does to the game list when the request arrives.
    std::vector<std::string> requested;
    void start(const std::string& url, std::size_t) override {
        requested.push_back(url);
        if (onStart) onStart();
        steps_ = 0;
        state_ = unreachable ? http::State::Failed : http::State::Running;
    }
    void startHead(const std::string&) override {}
    http::State step() override {
        if (state_ == http::State::Running && ++steps_ >= answerAfter) state_ = http::State::Done;
        return state_;
    }
    http::Progress progress() const override { return {}; }
    int status() const override { return httpStatus; }
    std::string header(const std::string&) const override { return ""; }
    std::string error() const override { return "connection refused"; }
    Bytes take() override { return {}; }
    void cancel() override { state_ = http::State::Idle; }

private:
    http::State state_ = http::State::Idle;
    int steps_ = 0;
};

struct RefreshWorld {
    std::string dir, xmlPath;
    long long clock = 0;
    RefreshWorld(const char* name, const std::string& xml) {
        dir = tempDir(name);
        xmlPath = dir + "/mygames.xml";
        touch(xmlPath, xml);
    }
    refresh::Config config() {
        refresh::Config c;
        c.xmlPath = xmlPath;
        c.backupDir = dir + "/backup";
        c.stamp = "20270101_120000";
        c.rules = rules();
        c.nowMs = [this]() { return clock; };
        c.coverOf = [this](const std::string& base) -> std::string {
            for (const char* ext : {".png"}) {
                if (fsx::exists(dir + base + ext)) return base + ext;
            }
            return "";
        };
        return c;
    }
    // Runs the refresher in 100 ms frames; `events` maps a time (ms) to what webMAN does to the file then.
    void run(refresh::Refresher& r, const std::map<long long, std::function<void()>>& events, long long limitMs = 300000) {
        auto next = events.begin();
        while (!r.done() && clock < limitMs) {
            clock += 100;
            while (next != events.end() && next->first <= clock) (next++)->second();
            r.step();
        }
    }
    std::string text() const {
        std::string t;
        fsx::readFile(xmlPath, t);
        return t;
    }
};

// A list like webMAN writes after a refresh: new keys, its own order.
static std::string webmanList(const std::vector<std::pair<std::string, std::string>>& games) {
    std::string defs, order;
    int i = 0;
    for (const auto& g : games) {
        char key[8];
        std::snprintf(key, sizeof key, "%04d", i++);
        defs += entry(key, g.first, g.second);
        order += tag(key);
    }
    return "<X><V id=\"seg_wm_ps3_items\"><A>" + defs + "</A><I>" + order + "</I></V></X>";
}

static void testRefreshAddsRemovesAndSorts() {
    // before: sorted. The user adds Infamous 2 and Alpha Protocol and deletes Zeta; webMAN lists them its own way
    const std::string sortedBefore = webmanList({{"Alpha Protocol (USA)", "Alpha Protocol (USA)"}, {"Infamous (USA)", "Infamous (USA)"}, {"Zeta (USA)", "Zeta (USA)"}});
    const std::string fresh = webmanList({{"Infamous 2 (USA)", "Infamous 2 (USA)"}, {"Zeta Two (USA)", "Zeta Two (USA)"}, {"Infamous (USA)", "Infamous (USA)"}, {"Alpha Protocol (USA)", "Alpha Protocol (USA)"}});
    RefreshWorld w("refresh1", sortedBefore);
    FakeWebman web;
    refresh::Refresher r(web, w.config());
    CHECK(r.phase() == refresh::Phase::Asking);
    CHECK_EQ(int(web.requested.size()), 1);
    CHECK_EQ(web.requested[0], std::string("http://127.0.0.1/refresh.ps3"));
    CHECK(fsx::exists(w.dir + "/backup/mygames_20270101_120000_before_refresh.xml"));
    w.run(r, {{1000, [&]() { touch(w.xmlPath, fresh); }}});
    CHECK(r.phase() == refresh::Phase::Done);
    CHECK(r.failure() == refresh::Failure::None);
    const auto list = mygames::List::parse(w.text());
    CHECK(list.has_value());
    std::vector<std::string> titles;
    if (list) {
        for (const auto& g : list->segments()[0].games) titles.push_back(g.title);
    }
    CHECK_EQ(titles, (std::vector<std::string>{"Alpha Protocol (USA)", "Infamous (USA)", "Infamous 2 (USA)", "Zeta Two (USA)"}));
    const refresh::Summary& s = r.summary();
    CHECK_EQ(s.added, 2);  // Infamous 2 and Zeta Two: new files
    CHECK_EQ(s.removed, 1);
    CHECK_EQ(s.addedTitles, (std::vector<std::string>{"Infamous 2", "Zeta Two"}));  // as the sort preview names them
    CHECK_EQ(s.removedTitles, (std::vector<std::string>{"Zeta"}));
    CHECK(s.moved > 0);
    CHECK(s.recheckOk);
    CHECK(fsx::exists(s.beforePath));
    CHECK(fsx::exists(s.backupPath));
    std::string kept;
    CHECK(fsx::readFile(s.beforePath, kept) && kept == sortedBefore);  // the list as it was before webMAN touched it
    CHECK(fsx::readFile(s.backupPath, kept) && kept == fresh);         // and as webMAN wrote it, before the sort
}

static void testRefreshWaitsForTheRewrite() {
    const std::string before = webmanList({{"Alpha (USA)", "Alpha (USA)"}, {"Gamma (USA)", "Gamma (USA)"}});
    const std::string fresh = webmanList({{"Gamma (USA)", "Gamma (USA)"}, {"Beta (USA)", "Beta (USA)"}, {"Alpha (USA)", "Alpha (USA)"}});
    RefreshWorld w("refresh2", before);
    FakeWebman web;
    refresh::Refresher r(web, w.config());
    // webMAN answers at once and rewrites the file 6 s later, first as a half-written file, then complete
    w.run(r, {{6000, [&]() { touch(w.xmlPath, fresh.substr(0, fresh.size() / 2)); }}, {7500, [&]() { touch(w.xmlPath, fresh); }}});
    CHECK(r.phase() == refresh::Phase::Done);
    CHECK(r.elapsedMs() >= 10000);  // it did not settle for the unchanged list, nor for the half-written one
    const auto list = mygames::List::parse(w.text());
    CHECK(list.has_value() && list->segments()[0].games.size() == 3);
    if (list) CHECK_EQ(list->segments()[0].games[1].title, std::string("Beta (USA)"));
    CHECK_EQ(r.summary().added, 1);
    CHECK_EQ(r.summary().removed, 0);
}

static void testRefreshNothingNew() {
    const std::string sorted = webmanList({{"Alpha (USA)", "Alpha (USA)"}, {"Beta (USA)", "Beta (USA)"}});
    RefreshWorld w("refresh3", sorted);
    FakeWebman web;
    refresh::Refresher r(web, w.config());
    w.run(r, {});  // webMAN never changes the file
    CHECK(r.phase() == refresh::Phase::Done);
    CHECK(r.elapsedMs() >= 15000);  // waited in case the rewrite was late
    CHECK_EQ(r.summary().added + r.summary().removed + r.summary().moved, 0);
    CHECK(r.summary().backupPath.empty());  // already sorted: nothing written
    CHECK_EQ(w.text(), sorted);
}

static void testRefreshIcons() {
    RefreshWorld w("refresh4", webmanList({{"Alpha (USA)", "Alpha (USA)"}}));
    fsx::makeDirs(w.dir + "/dev_hdd0/PS3ISO");
    touch(w.dir + "/dev_hdd0/PS3ISO/Beta (USA).png");  // the cover exists; webMAN lists the game with its placeholder
    std::string fresh = webmanList({{"Beta (USA)", "Beta (USA)"}, {"Alpha (USA)", "Alpha (USA)"}});
    const std::string icon = "/dev_hdd0/PS3ISO/Beta (USA).png";
    fresh.replace(fresh.find(icon), icon.size(), "/dev_hdd0/tmp/wm_icons/icon_wm_ps3.png");
    FakeWebman web;
    refresh::Refresher r(web, w.config());
    w.run(r, {{1000, [&]() { touch(w.xmlPath, fresh); }}});
    CHECK(r.phase() == refresh::Phase::Done);
    CHECK_EQ(r.summary().iconsLinked, 1);
    CHECK(!r.summary().iconsFailed);
    CHECK(w.text().find("<P key=\"icon\"><>/dev_hdd0/PS3ISO/Beta (USA).png</>") != std::string::npos);
    CHECK(r.summary().recheckOk);
    CHECK(fsx::exists(w.dir + "/backup/mygames_20270101_120000_icons.xml"));  // the sort and the icons each keep their own copy
}

static void testRefreshFailures() {
    const std::string ok = webmanList({{"Alpha (USA)", "Alpha (USA)"}, {"Beta (USA)", "Beta (USA)"}});
    {  // webMAN's server is off
        RefreshWorld w("refresh5a", ok);
        FakeWebman web;
        web.unreachable = true;
        refresh::Refresher r(web, w.config());
        w.run(r, {});
        CHECK(r.phase() == refresh::Phase::Failed && r.failure() == refresh::Failure::Unreachable);
        CHECK(r.detail().find("connection refused") != std::string::npos);
        CHECK_EQ(w.text(), ok);
    }
    {  // webMAN answers with an error
        RefreshWorld w("refresh5b", ok);
        FakeWebman web;
        web.httpStatus = 500;
        refresh::Refresher r(web, w.config());
        w.run(r, {});
        CHECK(r.failure() == refresh::Failure::Rejected);
        CHECK_EQ(w.text(), ok);
    }
    {  // no game list, or one that does not parse: nothing is asked of webMAN
        RefreshWorld w("refresh5c", "not a game list");
        FakeWebman web;
        refresh::Refresher r(web, w.config());
        CHECK(r.done() && r.failure() == refresh::Failure::NoList);
        CHECK(web.requested.empty());
        RefreshWorld gone("refresh5d", ok);
        fsx::removeFile(gone.xmlPath);
        refresh::Refresher r2(web, gone.config());
        CHECK(r2.failure() == refresh::Failure::NoList && web.requested.empty());
    }
    {  // the copy cannot be written: nothing is asked of webMAN
        RefreshWorld w("refresh5e", ok);
        touch(w.dir + "/backup", "a file where the folder should be");
        FakeWebman web;
        refresh::Refresher r(web, w.config());
        CHECK(r.failure() == refresh::Failure::BackupFailed && web.requested.empty());
    }
    {  // the list is left broken by webMAN and never recovers: gives up, leaves it alone
        RefreshWorld w("refresh5f", ok);
        FakeWebman web;
        refresh::Refresher r(web, w.config());
        w.run(r, {{1000, [&]() { touch(w.xmlPath, "<X><V id="); }}});
        CHECK(r.failure() == refresh::Failure::NoList || r.failure() == refresh::Failure::Timeout);
        CHECK_EQ(w.text(), std::string("<X><V id="));
    }
    {  // the list is rewritten all the time (webMAN busy): it does not settle
        RefreshWorld w("refresh5g", ok);
        FakeWebman web;
        refresh::Refresher r(web, w.config());
        std::map<long long, std::function<void()>> events;
        for (long long t = 1000; t < 400000; t += 1000) events[t] = [&w, t]() { touch(w.xmlPath, webmanList({{"G" + std::to_string(t) + " (USA)", "G" + std::to_string(t)}})); };
        w.run(r, events);
        CHECK(r.failure() == refresh::Failure::Timeout);
    }
}

static void testUpdateGamesScreen() {
    const std::string root = tempDir("updscreen");
    const std::string hdd = root + "/dev_hdd0";
    fsx::makeDirs(hdd + "/xmlhost/game_plugin");
    const std::string sortedBefore = webmanList({{"Alpha Protocol (USA)", "Alpha Protocol (USA)"}, {"Resistance 3 (USA)", "Resistance 3 (USA)"}});
    touch(hdd + "/xmlhost/game_plugin/mygames.xml", sortedBefore);
    platform::Env env;
    env.appDir = hdd + "/hometidy";
    env.xmlPath = hdd + "/xmlhost/game_plugin/mygames.xml";
    env.deviceRoot = root;
    env.storageOk = true;
    gfx::Canvas canvas(1280, 720, loadFont(false), loadFont(true));

    // webMAN is not running: the screen says so and the list stays as it was
    {
        App app(canvas, env);
        for (int i = 0; i < 6; ++i) {
            app.update({});
            app.draw();
        }
        app.update(press('r'));  // second card: Update games
        app.update(press('A'));
        CHECK(app.screen() == App::Screen::Update);
        app.draw();  // the intro
        app.update(press('B'));
        CHECK(app.screen() == App::Screen::Home);
        app.update(press('A'));
        app.update(press('A'));  // start: the host has no network, so the request fails at once
        app.update({});
        app.draw();
        CHECK(app.screen() == App::Screen::Update);
        std::string text;
        CHECK(fsx::readFile(env.xmlPath, text) && text == sortedBefore);
        app.update(press('A'));  // back
        CHECK(app.screen() == App::Screen::Home);
    }

    // webMAN rewrites the list in its own order with a new game: the app leaves it sorted
    {
        auto web = std::make_unique<FakeWebman>();
        FakeWebman* fake = web.get();
        fake->onStart = [&]() {
            touch(env.xmlPath, webmanList({{"Resistance 3 (USA)", "Resistance 3 (USA)"}, {"Resistance 2 (USA)", "Resistance 2 (USA)"}, {"Alpha Protocol (USA)", "Alpha Protocol (USA)"}}));
        };
        App app(canvas, env, std::move(web));
        for (int i = 0; i < 6; ++i) {
            app.update({});
            app.draw();
        }
        app.update(press('r'));
        app.update(press('A'));
        app.update(press('A'));  // start
        CHECK(app.screen() == App::Screen::Update);
        CHECK_EQ(fake->requested, (std::vector<std::string>{"http://127.0.0.1/refresh.ps3"}));
        // real time: the list must stay the same for 3 s before the app trusts it, then 2 s of re-checking
        for (int i = 0; i < 300; ++i) {
            app.update({});
            app.draw();
            platform::sleepMs(20);
        }
        CHECK(app.screen() == App::Screen::Update);
        std::string now;
        CHECK(fsx::readFile(env.xmlPath, now));
        const auto list = mygames::List::parse(now);
        CHECK(list.has_value() && list->segments()[0].games.size() == 3);
        if (list) {
            CHECK_EQ(list->segments()[0].games[0].title, std::string("Alpha Protocol (USA)"));
            CHECK_EQ(list->segments()[0].games[1].title, std::string("Resistance 2 (USA)"));
            CHECK_EQ(list->segments()[0].games[2].title, std::string("Resistance 3 (USA)"));
        }
        app.update(press('A'));
        CHECK(app.screen() == App::Screen::Home);
        app.draw();
        CHECK(fsx::listDir(env.appDir + "/backup").size() >= 2);  // before the refresh, and as webMAN wrote it
    }
}

static void testClockText() {
    ntp::Clock clock;
    const long long utc = at("2027-07-01T12:00:00");
    const ntp::Local winter = ntp::toLocal(at("2027-01-01T12:00:00"), -180, false);
    const std::string waiting = App::clockText(clock, winter);
    CHECK(waiting.find("2027-01-01 09:00") != std::string::npos);
    CHECK(waiting.find("UTC-03:00") != std::string::npos);
    CHECK(waiting.find("waiting for the network") != std::string::npos);
    CHECK(App::clockSkewText(clock).empty());  // nothing to say before a measurement

    clock.set(1500, 0, 0);  // synced with the first server, a second and a half ahead
    const std::string synced = App::clockText(clock, ntp::toLocal(utc, -300, false));
    CHECK(synced.find("2027-07-01 08:00") != std::string::npos);
    CHECK(synced.find("UTC-04:00 (summer time)") != std::string::npos);  // the date, not the console switch
    CHECK(synced.find("synced with pool.ntp.org") != std::string::npos);
    CHECK(App::clockSkewText(clock).empty());  // a second is fine

    clock.set(2 * 3600 * 1000LL + 3 * 60 * 1000LL, 1, 0);
    CHECK(App::clockSkewText(clock).find("2 h 03 min") != std::string::npos);
    clock.set(-7 * 60 * 1000LL, 1, 0);  // the console is ahead: same size of warning
    CHECK(App::clockSkewText(clock).find("7 min") != std::string::npos);
    CHECK(App::clockText(clock, winter).find("time.cloudflare.com") != std::string::npos);
}

// ---------------------------------------------------------------- bootsync --

static void testBootFlag() {
    const std::string d = tempDir("bootflag");
    const std::string flag = d + "/boot.flag";
    CHECK(bootsync::wanted(flag, 30) == bootsync::Wanted::No);  // no flag: a normal start
    touch(flag);
    CHECK(bootsync::wanted(flag, 30) == bootsync::Wanted::Yes);
    CHECK(!fsx::exists(flag));  // taken
    CHECK(bootsync::wanted(flag, 30) == bootsync::Wanted::No);
    touch(flag);
    CHECK(bootsync::wanted(flag, 600) == bootsync::Wanted::Yes);  // the edge of "just booted"
    touch(flag);
    CHECK(bootsync::wanted(flag, 601) == bootsync::Wanted::Stale);  // a leftover from a launch that never came
    CHECK(!fsx::exists(flag));

    // a test run ("force") is honoured at any uptime
    bool force = false;
    touch(flag, "force");
    CHECK(bootsync::wanted(flag, 99999, &force) == bootsync::Wanted::Yes && force);
    touch(flag, "");
    CHECK(bootsync::wanted(flag, 20, &force) == bootsync::Wanted::Yes && !force);
}

struct BootWorld {
    long long now = 1798804800000LL;  // the console clock
    long long tick = 0;               // monotonic
    FakeNtp net;
    std::vector<long long> setTo;
    bool allowSet = true;
    std::vector<std::string> log;
    BootWorld() { net.now = &now; }
    void allServers(long long offset) {
        for (const auto& h : ntp::servers()) net.offsetOf[h] = offset;
    }
    bootsync::Result go(bool force = false) {
        return bootsync::run(net, [this]() { return now; }, testRandom, [this]() { return tick; },
                             [this](long long utc) {
                                 if (!allowSet) return false;
                                 setTo.push_back(utc);
                                 now = utc;
                                 return true;
                             },
                             [this](int ms) {
                                 tick += ms;
                                 now += ms;
                             },
                             [this](const std::string& l) { log.push_back(l); }, force);
    }
};

static void testBootSync() {
    const long long kThreeHours = 3 * 3600 * 1000LL + 5 * 60 * 1000;
    {  // the console clock is 3 h 5 min behind and three servers agree: it is set once, to the time NTP says
        BootWorld w;
        w.allServers(kThreeHours);
        const long long before = w.now;
        const auto r = w.go();
        CHECK(r.synced && r.set && !r.setFailed && r.rounds == 1);
        CHECK_EQ(int(w.setTo.size()), 1);
        if (!w.setTo.empty()) CHECK(std::llabs(w.setTo[0] - (before + kThreeHours)) < 300);
        CHECK(!w.log.empty());
    }
    {  // a clock that is right within a second is left alone
        BootWorld w;
        w.allServers(400);
        const auto r = w.go();
        CHECK(r.synced && !r.set && !r.setFailed && w.setTo.empty());
    }
    {  // a forced test run sets the clock even when it is right, to the NTP time
        BootWorld w;
        w.allServers(40);
        const auto r = w.go(true);
        CHECK(r.synced && r.set && w.setTo.size() == 1);
    }
    {  // one server is not enough: a forged answer alone cannot move the clock
        BootWorld w;
        w.net.offsetOf["pool.ntp.org"] = kThreeHours;
        const auto r = w.go();
        CHECK(r.synced && !r.set && r.unconfirmed && w.setTo.empty());
        CHECK(w.tick >= bootsync::kDeadlineMs);  // it kept looking for a second opinion until the deadline
    }
    {  // one server lies, two agree: the two win
        BootWorld w;
        w.net.offsetOf["pool.ntp.org"] = 3600 * 1000LL * 24 * 400;  // more than a year off
        w.net.offsetOf["time.cloudflare.com"] = kThreeHours;
        w.net.offsetOf["time.google.com"] = kThreeHours + 300;
        const long long before = w.now;
        const auto r = w.go();
        CHECK(r.set && w.setTo.size() == 1);
        if (!w.setTo.empty()) CHECK(std::llabs(w.setTo[0] - (before + kThreeHours + 150)) < 400);
    }
    {  // nobody agrees with anybody
        BootWorld w;
        w.net.offsetOf["pool.ntp.org"] = 60000;
        w.net.offsetOf["time.cloudflare.com"] = 120000;
        w.net.offsetOf["time.google.com"] = 180000;
        const auto r = w.go();
        CHECK(!r.set && r.unconfirmed && w.setTo.empty());
    }
    {  // all agree but the time is not a plausible one (far in the future, or before this release): refused
        BootWorld w;
        w.allServers(3600 * 1000LL * 24 * 365 * 80);
        auto r = w.go();
        CHECK(r.synced && !r.set && r.implausible && w.setTo.empty());
        BootWorld past;
        past.allServers(-3600 * 1000LL * 24 * 365);  // a year back: before 2027
        r = past.go();
        CHECK(!r.set && r.implausible && past.setTo.empty());
    }
    {  // the network comes up late: the first rounds fail, a later one answers
        BootWorld w;
        int calls = 0;
        struct Late : ntp::Transport {
            FakeNtp& inner;
            int& calls;
            Late(FakeNtp& i, int& c) : inner(i), calls(c) {}
            Bytes exchange(const std::string& h, const ntp::Packet& p, int t) override {
                if (++calls == 10) {  // the second round starts here (3 servers x 3 queries failed before)
                    for (const auto& host : ntp::servers()) inner.offsetOf[host] = 120000;
                }
                return inner.exchange(h, p, t);
            }
        } late(w.net, calls);
        const auto r = bootsync::run(late, [&]() { return w.now; }, testRandom, [&]() { return w.tick; },
                                     [&](long long utc) { w.setTo.push_back(utc); return true; },
                                     [&](int ms) { w.tick += ms; w.now += ms; }, {}, false);
        CHECK(r.synced && r.set && r.rounds == 2);
        CHECK_EQ(int(w.setTo.size()), 1);
    }
    {  // no network at all: it gives up at the deadline and touches nothing
        BootWorld w;
        const auto r = w.go();
        CHECK(!r.synced && !r.set && !r.unconfirmed && w.setTo.empty());
        CHECK(w.tick >= bootsync::kDeadlineMs);
        CHECK(w.tick < bootsync::kDeadlineMs + 10000);
    }
    {  // the system refuses to set the clock: reported, not retried
        BootWorld w;
        w.allServers(60000);
        w.allowSet = false;
        const auto r = w.go();
        CHECK(r.synced && !r.set && r.setFailed);
    }
}

// ------------------------------------------------------------------- pkg --

// PARAM.SFO CATEGORY of the package, checked on the console (the XMB rules are in category_game.xml and category_psn.xml):
// HG puts the app in the PS3 games group with the PSN games; SF hides it from the XMB (1.7.2); a made-up code shows it as
// "Unknown" with "Incompatible data" and it does not open (1.7.5); HM lists it in the PlayStation Network column and it opens.
static void testPackageCategory() {
    std::string sfo;
    CHECK(fsx::readFile("pkg/sfo.xml", sfo));
    const auto at = sfo.find("name=\"CATEGORY\"");
    CHECK(at != std::string::npos);
    const auto open = sfo.find('>', at);
    const auto close = sfo.find("</value>", open);
    std::string cat = sfo.substr(open + 1, close - open - 1);
    cat.erase(std::remove_if(cat.begin(), cat.end(), [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }), cat.end());
    static const char* const valid[] = {"GD", "DG", "HG", "AM", "AP", "AS", "AT", "AV", "BV", "WT", "HM", "CB", "SF", "2P", "2G", "1P", "PP", "MN", "PE", "2D", "SD", "MS"};
    CHECK(std::find(std::begin(valid), std::end(valid), cat) != std::end(valid));
    CHECK_EQ(cat, std::string("AV"));  // the Video column: not HG (mixed with PSN games), not HM (PSN column), not SF (vanishes), not a made-up code (does not open)
}

int main() {
    testNormalize();
    testCleanTitle();
    testRules();
    testSeriesOrder();
    testFinalFantasyTactics();
    testTombRaiderOrder();
    testPs1SequelsWithoutNumbers();
    testCrashBandicootOrder();
    testUserLibrary();
    testFranchiseOrder();
    testNoHalfDatedSeries();
    testBalanced();
    testMygames();
    testRealXml();
    testBadge();
    testLibrary();
    testCategories();
    testSortTasks();
    testCoverTasks();
    testRelinkIcons();
    testSha1();
    testCoverIndex();
    testIsoInfo();
    testFrame();
    testCoverSync();
    testCoverSyncSkipsWhatIsHere();
    testCoverSyncKeepsTheMark();
    testTgdbSearch();
    testCaBundleHasTheRoots();
    testCoverSyncFailures();
    testGfx();
    testApp();
    testCoversScreen();
    testNtfsLibrary();
    testNtfsAdopt();
    testNtfsSort();
    testNtfsSync();
    testTitleListNames();
    testNtfsSyncByName();
    testMarkFollowsGameBackToInternal();
    testNtfsApp();
    testNtpPacket();
    testNtpRefusesBadReplies();
    testNtpEra();
    testZoneDaylightSaving();
    testNtpSync();
    testNtpSchedule();
    testNtpUdp();
    testRefreshAddsRemovesAndSorts();
    testRefreshWaitsForTheRewrite();
    testRefreshNothingNew();
    testRefreshIcons();
    testRefreshFailures();
    testUpdateGamesScreen();
    testClockText();
    testBootFlag();
    testBootSync();
    testPackageCategory();
    if (g_failed) {
        std::printf("%d check(s) failed\n", g_failed);
        return 1;
    }
    std::printf("all tests passed\n");
    return 0;
}
