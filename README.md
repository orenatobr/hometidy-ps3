# HomeTidy for PS3

A PS3 homebrew app for consoles with custom firmware and webMAN MOD. It does four chores you would otherwise do over FTP:

1. **Sort game list**: puts the webMAN game list (`mygames.xml`) in order, A to Z. Games of one series go by release date (see [Series table](#series-table)). Homebrew and emulator ROMs go after the games (ROMs grouped by system), see [Homebrew and ROMs](#homebrew-and-roms).
2. **Update games**: asks webMAN to refresh the game list (what you would do after adding or removing a game) and sorts the result in the same step, so the list never comes back in webMAN's order. See [Update games](#update-games).
3. **Mark as completed**: draws a green check on the cover of a game you finished. You can remove it later.
4. **Update covers**: compares the cover next to each PS3, PS2 and PS1 game with the cover repository and downloads the ones that are missing or different, with a progress bar that names the image being downloaded.

All three include the games on an NTFS external drive (see [Games on an NTFS drive](#games-on-an-ntfs-drive)).

It runs on the console, with the controller. No computer needed. There is a sibling project for the Wii U: [hometidy-wiiu](https://github.com/orenatobr/hometidy-wiiu).

> **Status:** built and tested on a desktop (every screen is rendered by a host preview, the sort and the green check run against real files). **It has not been run on a real PS3 yet.** Back up your game list first; the app also saves its own backups (see below).

## Install

1. Download `hometidy_ps3_v<version>.pkg` (for example `hometidy_ps3_v1.0.2.pkg`) from the [latest release](../../releases/latest). What changed is in the release notes and in [CHANGELOG.md](CHANGELOG.md).
2. Copy it to a USB drive (or to `/dev_hdd0/packages` over FTP) and install it from the XMB: **Game > Package Manager > Install Package Files** (or **Game > Install Package Files**, depending on your firmware).
3. Start **HomeTidy** from the Game column. You can also run `hometidy_ps3_v<version>.self` from a file manager such as multiMAN.

Needs a console with custom firmware and webMAN MOD (written for the setup of the author: Evilnat 4.92.x). The app is in US English.

The icon is in the **PlayStation Network** column of the XMB, not in the Game column: its package category is `HM` (the firmware lists that category there), so it is not mixed with your PS3 and PSN games when you group the game column by category. If it does not move after an update, restart the XMB or the console.

## How it works

| Job | What it touches | Safety |
| --- | --- | --- |
| Sort game list | `/dev_hdd0/xmlhost/game_plugin/mygames.xml`, the game list webMAN shows in the XMB. Only the order of the `<I ... />` tags inside each platform segment (PS3, PS2, PS1) changes; titles, covers and mount paths stay as they are, so the file keeps exactly the same size. | Backup first to `/dev_hdd0/hometidy/backup/`, write, read back, and read again after 2 seconds (webMAN can rewrite the file). |
| Update covers | The cover image next to each game image in `PS3ISO`, `PS2ISO` or `PSXISO` (`<game name>.png`), and the Internet: [libretro-thumbnails](https://github.com/libretro-thumbnails) on GitHub, one repository per platform (`Sony_-_PlayStation_3`, `Sony_-_PlayStation_2`, `Sony_-_PlayStation`), folder `Named_Boxarts`; for PS3 games those do not have, the fallback server [GameTDB](https://www.gametdb.com) (`art.gametdb.com`); for a game none of them has, a search by name on [TheGamesDB](https://thegamesdb.net) (`cdn.thegamesdb.net`); and for a PS3 game that has no title id and is still without a cover, GameTDB's list of titles (`www.gametdb.com/ps3tdb.txt`), which turns the name into a title id. | The repository lists the git id (SHA-1) of every image. The app records, for each cover it writes, that id and the id of the file it wrote (`/dev_hdd0/hometidy/covers.db`). A cover that matches the record is left alone and nothing is downloaded for it; a missing one is downloaded and one that does not match is overwritten. A cover that is the same picture with only the completed mark added is **kept** (compared everywhere but under the badge square); a marked cover of another picture is replaced. A download is checked against the announced id, shrunk to 160 x 160 (aspect kept, transparent frame, the size the game list uses) and written through a `.part` file. An old `.jpg` is not deleted; the new `.png` is the one used. Connections are HTTPS with the certificate checked. |
| Mark as completed | The cover image next to the game image, in `PS3ISO`, `PS2ISO` or `PSXISO` (`.png` or `.jpg`, same name as the `.iso`). Only the top-left corner of the cover changes. | The first original of each cover is saved to `backup/covers/`. Press the confirm button on a marked game to restore it. A check made by another tool has no saved original: its pixels are rebuilt from the surroundings (approximate). |

**Update covers** needs the console online (and the right date and time, because the certificate check uses them). It reads two short lists per platform from the GitHub API (the PS1 and PS2 lists are about 2.5 MB each, less compressed), then one file per image from `raw.githubusercontent.com`. A game is matched by its file name: `Radiata Stories (USA).iso` finds `Radiata Stories (USA).png`. The names are tried from the full one down: without a `[BLUS30443]` tag, without the language list `(En,Fr)` and the version `(v02.00)`, with `(USA, Canada)` cut to `(USA)`, without `(Rev 1)`. The repositories write `_` for `& * / : < > ? \ |`; that is handled. Several names of the PS1 and PS2 repositories are symbolic links whose content is the name of the real image; they are followed. A PS3 game the repository does not list is looked up on GameTDB by its title id, read from `PS3_GAME/PARAM.SFO` inside the `.iso`; GameTDB lists no ids, so the app sends a HEAD request and compares the ETag and size with the ones recorded, and fetches the image only when they changed. A link of the repositories that was resolved once is remembered (its blob id fixes its content). A local cover that is exactly the repository image is shrunk in place, not fetched again. A game still without a cover is tried once more as the same title in another region (USA first, then World, Europe), then searched by name on TheGamesDB (exact title, NTSC-U first), then, for PS3, looked up by name in GameTDB's list of titles (fetched once per run, only when a game gets that far; the whole title must match, `Evil Within, The` and `The Evil Within` are the same, and the disc of the game's region is tried first), and after that it is counted as "without a cover online". A game that already has a cover and no title id is never looked up this way: its cover is kept. Press the stop button to cancel; what was written stays. When the run ends, a game whose icon in the list is still webMAN's placeholder (`/wm_icons/`) although a cover exists next to the game image gets the cover linked in `mygames.xml` (backup first, read back after the write); webMAN only picks up a new cover when it rebuilds the list.

The badge is the same one the `ps3tweaks` FTP cover marker draws (a green rounded square with a white check, about 15% of the cover), so covers marked by either tool are recognized by both.

webMAN rebuilds `mygames.xml` when you refresh its list, and that puts its own order back. Run **Sort game list** again after a refresh. Close the app and open the game column again to see the new order.

## Update games

webMAN's own Refresh (SELECT+L3, or the Refresh button of its web page) scans the game folders and the NTFS drives and writes `mygames.xml` in its own order, which undoes the sort. **Update games** does the same refresh and leaves the list sorted:

1. It saves a copy of the list (`backup/mygames_<time>_before_refresh.xml`).
2. It asks webMAN's web server on the console itself (`http://127.0.0.1/refresh.ps3`, the command behind the Refresh button).
3. It waits until the list has been rewritten and has stayed the same for 3 seconds (if webMAN seems to change nothing, it waits 15 seconds after its answer in case the rewrite is late). It gives up after 3 minutes.
4. It sorts the new list like **Sort game list** (the sort keeps its own copy of webMAN's version), links the covers of games webMAN gave its placeholder icon, and looks at the file again after 2 seconds.

The end screen lists the games added and removed and how many entries moved. If webMAN does not answer (not running, or its web server is off) nothing is written; use webMAN's Refresh and then **Sort game list**. Close the app and open the game column again to see the new list.

## The clock

A background worker keeps the app's own clock right. It asks `pool.ntp.org` (then `time.cloudflare.com`, then `time.google.com`) over UDP port 123 when the app starts and again every hour, and retries after 30 seconds, doubling up to 10 minutes, while the network is down. It runs on its own thread, so no screen waits for it, and it stops when the app ends. Each request carries a random nonce that the reply must echo, and the reply must come from the address and port asked; of 3 queries the one with the shortest round trip sets the offset.

The local time is that UTC plus the console's time zone (`Settings > Date and Time Settings`). Daylight saving time is worked out from the date for the zones whose rule is the common one: US and Canada (UTC-9 to UTC-4, and UTC-3:30), European Union (UTC+0, +1, +2), south-east Australia (UTC+9:30, +10) and New Zealand (UTC+12). Any other zone follows the console's own Summer Time switch (Brasilia, UTC-3, has no daylight saving time). The console only keeps an offset, so a zone that shares its offset with a region with another rule gets that region's rule, so the hour can be off by one in such a zone (Colombia and Arizona, for example) while that rule is in force.

The clock stamps the backup names and is shown at the bottom of the home screen. The worker only reads the time: it does not change the console's clock, so when that clock is 5 minutes or more off the home screen warns you (secure connections, like the cover update, check the console clock).

## The console clock

The clock above lives while the app is open. HomeTidy can also set the **console** clock from NTP in a run without a screen: it is started when the flag file `/dev_hdd0/hometidy/boot.flag` exists. The app removes the flag and asks the NTP servers one by one until two of them agree within 2 seconds (it keeps trying for up to 30 seconds while the network comes up). NTP is not authenticated, so one server alone, or two that disagree, change nothing, and a time outside 2027 to 2070 is refused. Then it sets the console clock when it is 1 second or more off, and quits to the XMB. The screen stays black for those few seconds and nothing is drawn. It writes `hometidy.boot.log` (the log of your last normal run is not touched). A flag found when the console has been up for more than 10 minutes is ignored, so a normal start is never swallowed.

To run it now: write `force` in `boot.flag` (a test run: it sets the clock even if it is right, to the NTP time) and open HomeTidy. With webMAN MOD you can do both over HTTP: `http://<console ip>/write.ps3/dev_hdd0/hometidy/boot.flag&t=force`, then `http://<console ip>/play.ps3?HTDY00001`. The result is in `hometidy.boot.log`. The XMB still applies the time zone and the Summer Time switch you set in `Settings > Date and Time Settings`; the run sets the true (UTC) time.

**At every boot.** A webMAN boot script writes the flag and opens the app. Create `/dev_hdd0/boot_init.txt` (webMAN runs it at start; add these lines to the file if you already have one):

```text
# HomeTidy: set the console clock from NTP once per boot
wait xmb
wait user
wait 5
/write.ps3/dev_hdd0/hometidy/boot.flag&t=boot
/play.ps3?HTDY00001
```

`wait user` holds the script until a user is logged in (the app cannot be opened from the login screen). Checked on the author's console (webMAN MOD 1.47.48) with a real restart: the app started 25 seconds after power-on, two servers answered and it quit to the XMB. Running the same script by hand through webMAN's `/play.ps3<script>` does **not** open the app; only the boot run does, so test it by restarting and reading `hometidy.boot.log`. To turn it off, delete `/dev_hdd0/boot_init.txt` (or those lines). A plugin that runs from boot on its own would need the Sony SDK, so the app is opened for a few seconds once per boot instead.

## Games on an NTFS drive

webMAN reads NTFS with a driver of its own, so no other app can open the drive: `/dev_ntfs0:` exists for webMAN and its FTP server only. What HomeTidy reads is on the internal disk. For every game on the drive webMAN keeps a stub in `/dev_hdd0/tmp/wmtmp` (`<name>.ntfs[PS3ISO]`, `<name>.iso.ntfs[PS3ISO]`, or `[PSXISO]` for PS1) and takes the game's cover from the image next to the stub.

**Before the first run:** in webMAN setup (`http://<console ip>/setup.ps3`) tick `/dev_ntfs` and save, then refresh the game list (SELECT+L3). Without it webMAN does not create stubs for games you add to the drive, and a game with no stub is invisible to webMAN and to HomeTidy. The first screen says how many NTFS games it found. webMAN's own scan does not list PS2 games from NTFS.

- **Sort game list** treats NTFS games like any other. They are ordered by file name, even when webMAN shows the title from the disc.
- **Mark as completed** and **Update covers** work on the cover in `wmtmp` (`<stub name>.PNG`). Nothing is written to the external drive. When a cover is added for a game that still shows webMAN's default icon, the game list is pointed at it (backup first).
- **A game you moved from the internal disk** gets back the cover left in `PS3ISO`, completed mark included, the first time the app starts.
- **A refresh can put the disc icon back** over a cover. The app keeps its own copy of each NTFS cover in `/dev_hdd0/hometidy/ntfs/` and restores it at the next start. The replaced icon is saved to `backup/replaced/`.
- **The title id** for the GameTDB fallback comes from the `.SFO` webMAN extracts, which many games only have after being played once. Without it the cover is looked for by name (libretro, then TheGamesDB, then GameTDB's list of titles), and a cover the game already has is kept instead of being replaced by a name match from another region.

## Homebrew and ROMs

webMAN lists homebrew and emulator ROMs together with the games. The sort keeps them apart, in this order inside each list: **games** (franchise and release date), **homebrew** (A to Z), **ROMs** (grouped by system, A to Z inside each). A mount path with a `ROMS/<system>` folder is a ROM. An entry in a game folder (`GAMES`, `GAMEZ`, `game`) is a homebrew when its title id, read from the folder's `PS3_GAME/PARAM.SFO` or from webMAN's info line, does not start with `BL`, `BC` or `NP` (the retail and store prefixes). When the id cannot be read the entry stays among the games.

## Series table

Games of a franchise sit together, and the franchises are in alphabetical order under their own name without the leading article (every *Ratchet & Clank* game goes under **Ratchet & Clank**, *The Last of Us* under **L**; Redump's `Evil Within, The` is read as *The Evil Within*). Inside a franchise the release date decides, then the number of the sequel, then the name. A game the table lists with a date must not share a series with one it does not know (it would sort first): add the missing line. `tests/library_titles.txt` is the owner's console list and a test checks that rule on it. The built-in table is in `source/default_rules.cpp` and comes from memory, so some months can be off. Titles that match no rule are grouped by the text before ":" or " - " and ordered by their trailing number, so unlisted sequels still sit together.

To change the table without rebuilding, create `/dev_hdd0/hometidy/series.txt`:

```text
# pattern | series | date    (first match wins, your lines win over the built-in ones)
resistance burning skies | resistance | 2012-05
my fan game | zzz fan games | 2020
```

Patterns are matched as whole words against the lowercase title without punctuation, tags such as `(USA) (En,Fr)` or a leading "The". The date is `YYYY` or `YYYY-MM`.

## Files on the console

```text
/dev_hdd0/hometidy/
  backup/mygames_<date>_<time>.xml      game list backups (the sort, and "Update games": ..._before_refresh and ..._icons)
  backup/covers/<hash>_<name>.png       original covers
  backup/replaced/<hash>_<name>.PNG     disc icons replaced by a restored cover
  ntfs/<platform>_<name>.png            copy of each NTFS game's cover
  covers.db                             what the cover update wrote (repository id and local id per cover)
  cacert.pem                            trusted root certificates, written at each cover update
  series.txt                            optional, your series rules
  boot.flag                             the boot script's request for a boot run (removed by the app)
  hometidy.boot.log                     what the boot run did
  hometidy.log                          what this run did (flushed line by line)
  hometidy.prev.log                     the run before, kept in case of a crash
```

To undo a sort, copy a backup over `mygames.xml` (FTP is enough).

## Build

You need the [ps3dev](https://github.com/ps3dev/ps3dev) toolchain (the prebuilt release for macOS or Linux is fine) and Python 3 with Pillow, which draws the package icon and background with the version in them. The image and font code is vendored under `third_party/`.

The version is in the `VERSION` file (`1.0.2`) and nowhere else: the app, `PARAM.SFO`, the package art and the names of the release files are made from it. To release: put the new version in `VERSION` and its notes in a `## v<version>` section at the top of `CHANGELOG.md`, build, run `tools/dist.sh`, then `gh release create v<version> dist/* --target main --latest --title v<version> --notes-file <(tools/release_notes.sh)`.

```sh
export PS3DEV=$HOME/ps3dev/ps3dev PSL1GHT=$HOME/ps3dev/ps3dev
export PATH=$PATH:$PS3DEV/bin:$PS3DEV/ppu/bin
make pkg          # HomeTidy.self, HomeTidy.pkg and HomeTidy.gnpdrm.pkg
tools/dist.sh     # dist/hometidy_ps3_v<version>.pkg (the finalized package), .self and SHA256SUMS
```

Build from a normal (APFS/ext4) folder, not from an exFAT card: macOS writes `._*` files there and breaks the build.

Host tests (no console needed, address and undefined-behaviour sanitizers on):

```sh
tests/run.sh
# optional: check a real game list (prints the new order, never writes)
HOMETIDY_REAL_XML=path/to/mygames.xml tests/run.sh
```

UI preview without a console (renders every screen into PNG files with the same canvas code the console uses):

```sh
tools/host_preview.sh /tmp/fake_console /tmp/shots   # needs Python 3 with Pillow for the fake files
```

## Layout of the code

| Path | What it is |
| --- | --- |
| `source/sorter.*`, `default_rules.*` | Title cleaning, series table, sort keys. |
| `source/mygames.*` | Reader and editor of the webMAN game list. |
| `source/library.*` | Finds the game images (and webMAN's NTFS stubs) and their covers. |
| `source/covers.*`, `coversync.*`, `frame.*`, `isoinfo.*`, `sha1.*` | The cover update: names and URLs, the state machine, the 160 x 160 frame, the PS3 title id reader, git blob ids. |
| `source/http.h`, `http_curl.*` | The HTTP client interface and its libcurl implementation (console). |
| `source/badge.*` | Draws, detects and removes the green check on a PNG or JPEG. |
| `source/tasks.*` | The two jobs, with backups and read-back checks. |
| `source/gfx.*`, `app.*`, `texts.*` | Software canvas, screens, texts (US English). |
| `source/platform_ps3.*`, `main.cpp` | Console only: RSX frame buffer, controllers, system events. |
| `host/` | Desktop preview and platform layer for the tests. |
| `VERSION`, `CHANGELOG.md`, `tools/` | The release version, the notes of each release, and the scripts that prepare the package (`prepare.sh`, `make_art.py`), pack the release files (`dist.sh`) and print the notes (`release_notes.sh`). |

## Credits

Libraries: [PSL1GHT](https://github.com/ps3dev/PSL1GHT) and the ps3dev toolchain, [stb](https://github.com/nothings/stb) (public domain: image decode/encode and TrueType text), [Inter](https://github.com/rsms/inter) (SIL OFL 1.1). Licensed under GPL-2.0. Not affiliated with Sony Interactive Entertainment.
