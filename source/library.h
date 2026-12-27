// The ISO library on the console: games and the cover image next to each one.
#pragma once

#include <string>
#include <vector>

namespace library {

enum class Platform { Ps3, Ps2, Psx };

/// A folder with game images ("/dev_hdd0/PS3ISO") and the platform of the games in it.
struct Root {
    std::string path;
    Platform platform = Platform::Ps3;
};

/// One game image and its cover.
struct Game {
    std::string name;    ///< File name without extension, e.g. "Alpha Protocol (USA) (En,Fr)".
    std::string file;    ///< File name of the game image, e.g. "Alpha Protocol (USA) (En,Fr).iso".
    std::string title;   ///< Name to show: tags removed, " - " turned into ": ".
    std::string image;   ///< Path of the .png/.jpg cover, empty when the game has none.
    std::string dir;     ///< Folder of the game image (and where its cover belongs).
    Platform platform = Platform::Ps3;
    std::string cover;   ///< Where a downloaded cover is written.

    // A game on an NTFS drive, known through the stub webMAN keeps in its wmtmp folder.
    bool ntfs = false;
    std::string sfo;     ///< PARAM.SFO webMAN extracted for it, empty when there is none.
    std::string kept;    ///< Cover left in an ISO folder from before the game moved to the drive.
    /// Cover left in wmtmp from before the game moved back to an ISO folder (a game with no cover of its own there);
    /// it may carry the completed mark the user set.
    std::string stale;
};

/// Short label ("PS3", "PS2", "PS1").
const char* label(Platform p);

/// Game name of a webMAN NTFS stub: "Name.ntfs[PS3ISO]", "Name.iso.ntfs[PS3ISO]" or "[folder] Name.ntfs[PSXISO]"
/// give "Name". Empty when `file` is not a PS3, PS2 or PS1 stub.
std::string stubName(const std::string& file);

/// Lists the games of each root, then the games webMAN found on NTFS drives.
///
/// webMAN reads NTFS with its own driver, so an app cannot open the drive. It leaves one stub per game in
/// `wmtmp` and takes the game's cover from the image next to the stub, which is where this app reads and writes
/// it. A stub whose game is also in a root is skipped, as webMAN does.
///
/// A game is a .iso/.bin/.img/.mdf file. Its cover is the image with the same
/// name (.png, .jpg or .jpeg, any letter case), or `<file name>.png/.jpg`.
/// Hidden macOS files ("._*") and extra "(Track NN)" files are ignored.
///
/// Args:
///     roots: Folders to read; missing folders are skipped.
///     wmtmp: webMAN's cache folder with the NTFS stubs; empty to skip them.
///
/// Returns:
///     Games in the order of the roots, then by file name; NTFS games last.
std::vector<Game> scan(const std::vector<Root>& roots, const std::string& wmtmp = "");

}  // namespace library
