# Changelog

Every release lists what changed here, newest first. The section of a version is its release notes: `tools/release_notes.sh` prints it and `tools/dist.sh` refuses to package a version that has none. The version lives in `VERSION`; the app, `PARAM.SFO`, the package art and the file names (`hometidy_ps3_v<version>.pkg`) all read it, and the tag is `v<version>`.

## v1.4.1
- Covers: 8 PS3 games on the NTFS drive were left without a cover (*Batman: Arkham Asylum* and *Arkham City* Game of the Year, *Dante's Inferno*, *The Elder Scrolls IV: Oblivion* and *V: Skyrim*, *The Evil Within*, *Final Fantasy X/X-2 HD Remaster*, *The Legend of Heroes: Trails of Cold Steel*), read from the console log: `covers: ... missing=8`. None is obscure. Cause: an NTFS game has a title id only when webMAN extracted its SFO (11 of the 83 had one), the libretro repository has 67 PS3 covers, and the TheGamesDB search needs the exact title, which fails on Redump names (`Evil Within, The`, `Elder Scrolls V, The - Skyrim`, `Game of the Year Edition`) and on *Dante's Inferno* (only "[Death Edition]" style entries). A third fallback now reads GameTDB's own list of PS3 titles (`www.gametdb.com/ps3tdb.txt`, about 400 KB, fetched once per run and only when a game gets that far), finds the game's title ids by name and downloads the GameTDB cover. A compilation disc is also looked up by its first game (*Final Fantasy X + X-2 - HD Remaster* is listed as *Final Fantasy X*). The disc of the game's region is tried first. A game that already has a cover and no id is still left alone, so the 75 covers that were there do not change. The log of the covers step now says which games are missing.
- Order: games of a franchise now sit together and follow the release date, with the name as the last tie-break. Found on the console list: *Grand Theft Auto* III, Vice City and San Andreas came out backwards on the PS2; *Onimusha: Blade Warriors* (2004) sat before *Warlords* (2001); *Ys V* came after *The Ark of Napishtim*; *CTR: Crash Team Racing* sat apart from Crash Bandicoot and *Blood Omen* apart from *Soul Reaver*. A title the table did not list sorts first in its series (no date), and a catch-all rule gave a spin-off the date of the first game. The table has the missing lines, and the Mega Man X games are one series now.
- Redump writes the article last (`Elder Scrolls IV, The - Oblivion`): it is read as *The Elder Scrolls IV: Oblivion*, so the rules find it and the same game under its name on the disc (`THE LEGEND OF HEROES: ...`) is one series. The number of a sequel is a tie-break for every title, not only the unlisted ones.
- Judgement calls, change them in `source/default_rules.cpp` or `series.txt`: remasters and ports keep the date of the game itself (*God of War Collection*, *DMC HD Collection*, *Final Fantasy X/X-2 HD Remaster* keep their own PS3 date; *GTA San Andreas* is 2004 on the PS3 and the PS2 list alike); *Final Fantasy Tactics* and *Dirge of Cerberus* stay their own series; Mega Man, Mega Man Legends and Mega Man X are three neighbouring series.
- Checked with the real servers over a copy of the console's 83 NTFS stubs: the 8 games get the right cover (looked at each one), 0 missing, 0 failed. Not run on the console itself yet.

## v1.4.0
- New: games on an **NTFS external drive** can be sorted, marked as completed and given covers. Before this version the app never saw them: it looked in `/dev_usb00x`, where only FAT32 drives appear, and webMAN's `/dev_ntfs0:` cannot be opened by another app. The app now reads the stubs webMAN keeps in `/dev_hdd0/tmp/wmtmp` and writes covers next to them. Nothing is written to the drive.
- Before using it, tick `/dev_ntfs` in webMAN setup and refresh the game list (SELECT+L3), so games added to the drive get a stub.
- NTFS games are sorted by file name, because webMAN shows some of them with the title from the disc.
- A game moved from the internal disk gets back its old cover and completed mark when the app starts. The app keeps a copy of every NTFS cover and puts it back if a webMAN refresh writes the disc icon over it.
- A mark on an NTFS game's cover is drawn on the new picture when Update covers replaces it.
- Update covers: some TheGamesDB thumbnails failed with "not a usable image" (progressive JPEGs the image library rejects). The larger rendition of the same art is used then.
- The first screen shows how many NTFS games were found.
- Checked against a copy of the owner's console (game list, stubs and covers of 33 PS3 games on NTFS) with the real cover servers, on a case-sensitive volume: the 33 games appear, get covers and keep the 2 completed marks; starting from no cover at all, all 33 download. Not run on the console itself yet.

## v1.3.2
- LittleBigPlanet Karting now comes after LittleBigPlanet 3. It is a spin-off, and its real 2012 release date put it between 2 and 3. The rule keeps a later date on purpose, so the series reads LittleBigPlanet, 2, 3, Karting. A test covers both the series and the full library order.

## v1.3.1
- Sorcery failed on the console with "SSL peer certificate or SSH remote key was not OK" (found in `/dev_hdd0/hometidy/hometidy.log`). The TheGamesDB search page is served with a Let's Encrypt certificate (ISRG Root X1, already trusted), but its images come from `cdn.thegamesdb.net`, signed by Google Trust Services (chain to GTS Root R4, cross-signed by GlobalSign Root CA), and those roots were not in `data/cacert.bin`. The bundle now also has GlobalSign Root CA and GTS Root R1 to R4. Checked with `openssl s_client -CAfile data/cacert.bin -verify_return_error` against `cdn.thegamesdb.net`, `thegamesdb.net`, `art.gametdb.com`, `raw.githubusercontent.com` and `api.github.com`: all verify, and the old bundle fails on the CDN with "unable to get local issuer certificate". A test counts the roots in the bundle.
- The v1.3.0 notes said the TheGamesDB download was checked on the real site; that check covered the search page and the parser, not the image host's certificate on the console. The next console run is the real test.

## v1.3.0
- Update covers no longer wipes the completed mark. A cover that is the repository picture with only the mark added used to differ from what the app had written, so it was downloaded and overwritten and the green check disappeared on every run. Now, when the local cover is marked, the app compares it with the new framed picture everywhere except under the badge square (fully transparent pixels count as equal, each channel may differ by 2). Same picture: the cover is kept, counted as "same", and recorded in `covers.db`, so the next run does not even download it. A marked cover of a different picture is still replaced, as in v1.2.0.
- Second fallback for covers that nobody else has (the case was *Sorcery*, `BCUS98203`: not in the libretro repository, not on GameTDB). When the repository, its other regions and GameTDB all miss, the app searches [TheGamesDB](https://thegamesdb.net) by game name on the platform's list (PS3, PS2 or PS1), takes the card whose title is exactly the game's (NTSC-U first, then PAL, then any), and downloads its 300 px box art from `cdn.thegamesdb.net` (the image host is checked; HEAD with ETag and size avoids a second download). Checked on the real site: the search for Sorcery returns the NTSC-U cover 12670.
- Not run on the console yet.

## v1.2.2
- Crash Bandicoot order: *Crash Bandicoot: Warped* came before *Crash Bandicoot 2*. The name has no number, so it was treated as an unlisted title and went ahead of the numbered ones (the same defect as Spyro and Tomb Raider). The series now has dated rules: Crash Bandicoot (1996), 2 (1997), Warped / 3 (1998) and Crash Bash (2000). Crash Team Racing keeps its place after them.
- The cover of Warped was downloaded but webMAN showed its default icon. Cause found by reading the game list on the console: webMAN writes a placeholder icon (`/dev_hdd0/tmp/wm_icons/icon_wm_psx.png`) for a game that has no cover when it builds `mygames.xml`, and keeps it until the next rebuild. Warped was added to the console, webMAN built its entry, and only then the app downloaded the cover. After Update covers the app now checks the game list and links the cover (`<game name>.png`, `.jpg` or `.jpeg` next to the game image) into every entry that still has a placeholder icon. Only placeholder icons of games are changed; a backup of the list is saved first, the write is read back, and the order list is not touched. The summary screen says how many icons were linked. Close the app and open the game column again to see them.
- Checked on the real game list of the console: exactly one icon (Warped) is relinked, and the Crash order comes out right. Not run on the console yet.

## v1.2.1
Update covers no longer downloads what is already here.
- PS3 covers from the fallback server (GameTDB) were fetched again on every run, only to compare them. The server lists no ids, so the app now sends a HEAD request (headers only, no image) and compares the ETag and size with the ones recorded when it wrote the cover. Same image on the server and same file here: nothing is downloaded. A changed ETag fetches the image again.
- A symbolic link of the PS1 and PS2 repositories was read on every run to learn which image it points to. A blob id fixes the content of a link, so the answer is recorded and the link is not read again.
- A cover that is byte for byte the repository image (what v1.1.0 saved, unshrunk) is shrunk in place instead of being downloaded again.
- Measured from a computer on the owner's 177 games with the real repositories: a run where everything is current takes about 3 seconds and downloads no image (before, about 50 seconds). The first run after this version also records the new data, with no image fetched.
- `covers.db` has two more kinds of lines: `gametdb:<etag>|<size>` as the remote id of a fallback cover, and `@<link id>` lines for resolved links. An older `covers.db` keeps working.

## v1.2.0
Found by running v1.1.0 on a console and reading the files it wrote over FTP.
- Covers that did not show in the XMB: the PS1 and PS2 repositories store a repeated image as a symbolic link, and a link is a 26-byte text file holding the name of the real image. v1.1.0 saved that text as the `.png`. Links are now followed to the real image. The 26-byte files v1.1.0 left are replaced by the next update.
- Downloaded covers were far larger than the ones on the console (up to about 800 KB against 160 x 160 and about 50 KB). Each download is now shrunk to a 160 x 160 transparent frame, aspect kept, the same frame as the covers already in the library, and written over the old file.
- No PS3 cover was downloaded: the PS3 repository has few images and names them without the language list, so `Puppeteer (USA) (En,Fr,Es,Pt)` never matched. Names are now also tried without the language list, version, `(Rev N)` and with `(USA, Canada)` cut to `(USA)`, and a title found only in another region is used as a last try.
- New fallback server for PS3: when the repository has no cover, GameTDB is asked by the title id read from `PS3_GAME/PARAM.SFO` inside the `.iso` (several regions are tried). Run on the owner's list of 177 games from a computer: 175 got a cover (29 from GameTDB); the 2 without one are Sorcery (GameTDB has none) and one game whose title id could not be read over FTP.
- A cover with the completed mark is now overwritten when it differs, like any other. What is compared: the repository image id against the one recorded when the app last wrote that cover (`/dev_hdd0/hometidy/covers.db`), and the local file against what was written. A cover edited afterwards, a mark included, differs and is replaced; run Mark as completed again after updating. The old behavior (keep marked covers) is gone.
- The app is in US English only; the Portuguese texts and the language switch (Square) are removed.
- The update screen shows "Checking <game>" while it compares and counts the covers that came from the fallback server.
- Fixed the log lines that printed a literal `zu` (the console's printf has no `%zu`).
- Checked against the real GitHub repositories and GameTDB from a computer with the owner's game names; not run on a console yet after these changes (v1.1.0 did run: its log showed 129 replaced and 43 not found, with no network errors).

## v1.1.0
- New: **Update covers**, a third card on the first screen, for PS3, PS2 and PS1 games. It connects to the cover repositories (libretro-thumbnails on GitHub, one per platform) and, for each game, checks whether a cover exists next to the game image. If it does, its git id (SHA-1 of the file) is compared with the id the repository lists; when they differ the repository image overwrites the local one. A missing cover is downloaded.
- A progress screen shows the image being downloaded with its own bar (bytes), a bar for all games, and counters (new, replaced, already up to date, kept, not in the repository, failed). The stop button cancels.
- Safe by construction: HTTPS only with the certificate verified against roots built into the app, every download is checked against the id announced by the repository before it is written (a `.part` file is renamed over the cover), covers marked as completed are kept, and a list the repository cut short is refused.
- The first screen is now three cards stacked, to fit the third one.
- Checked against the live repositories from a computer (the same download code, a game of each platform: added, replaced, matched a name with a `[SERIAL]` tag, second run all up to date). Not run on a console yet: the PS3 network stack (libcurl and mbedTLS from the ps3dev portlibs) was only built, not run. If the app says a list could not be read, check the console date and time and the network.

## v1.0.3
- Tomb Raider is ordered by release date: Tomb Raider, II, III, The Last Revelation, Chronicles, then The Angel of Darkness, Legend, Anniversary, Underworld and Trilogy. Before, The Last Revelation (1999) came before II (1997) and III (1998): a title with no number in its name was treated as an unlisted title and went ahead of the numbered ones.
- The same defect in two more series of the PS1 list is fixed: Spyro (Spyro the Dragon, Spyro 2, Year of the Dragon, which came last-to-first) and Mortal Kombat (Trilogy, 1996, before Mythologies: Sub-Zero, 1997).
- Not run on a console in the release checks: the host tests, the package build and a run of the sorter on the real game list of the owner pass.

## v1.0.2
- Final Fantasy Tactics (the PS1 game) is no longer ordered with the numbered Final Fantasy games by release date. It is a title of its own and follows the alphabetical order of the series names: it now sits right after Final Fantasy XIV instead of between VII and VIII.
- The release files are named `hometidy_ps3_v<version>.pkg` and `.self` (for example `hometidy_ps3_v1.0.2.pkg`) instead of `HomeTidy.pkg`.
- The version is read from one place, the `VERSION` file. The app shows it at the bottom right of the screen, `PARAM.SFO` carries it (`01.02` for 1.0.2, the second number is minor * 10 + patch), and the XMB icon and background of the package now show it too; they used to show no version at all.
- This changelog is the source of each release's notes.

## v1.0.1
- Faster selection on the Mark as completed screen. Covers decode one per frame (the selected one first), the rows just off screen are prepared ahead, and covers are scaled once to the tile size and copied 1:1 instead of being resampled on every redraw. A new row can show blank tiles for a few frames while its covers load.
- Nothing changed in how files are written: the game list backup and the first original of each marked cover are kept as before.

## v1.0.0
- First release: **Sort game list** (A to Z, games of one series by release date, with `series.txt` to override the table) and **Mark as completed** (a green check on the cover, removable), run from the console with the controller. Backups before every write and a read-back after it.
