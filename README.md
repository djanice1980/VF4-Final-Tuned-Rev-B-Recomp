# VF4 Final Tuned (Ver. B): native recomp

[![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-support%20this%20project-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/P5P81EV1M0)

*Virtua Fighter 4 Final Tuned (Ver. B)* (Sega AM2, Naomi 2, 2004) as a
native program: for Windows, for Linux, and for the Steam Deck through
Steam's Proton.

The game's SH-4 program is translated to C and compiled into a Windows or
Linux program **on your PC, from your own MAME set**. The Naomi 2 hardware
is done by the program itself, and the pictures are drawn on your GPU, at
up to four times the cabinet's resolution, in 4:3 or wide, with ray traced
light and DLSS or FSR if you want them. No emulator runs at play time.

> [!IMPORTANT]
> This repository **does not contain the game, its code, its data or an
> executable**. You need your own MAME `vf4tuned` set: `gds-0036f.chd` and
> `vf4tuned.zip` (the 317-0387-COM PIC). Everything the build creates comes
> from your set and stays on your PC. Never share those files.

## Installing a release

This repository's Releases page has two downloads: `vf4ft-…-windows.zip`
(19 MB) for Windows, and for Linux or a Steam Deck through Steam's Proton,
and `vf4ft-…-linux.zip` (7 MB) for a Linux PC without Proton. Each holds
the launcher and builder only, no game. You also need your MAME `vf4tuned`
set: `vf4tuned.zip` and `vf4tuned/gds-0036f.chd`.

**On Windows:**

1. Extract the zip into a folder of its own, for example `C:\Games\VF4FT`.
2. Run `vf4ft-launcher.exe`.
3. **Game files:** Use this set (one it found), or Choose folder… and pick
   the folder that holds `vf4tuned.zip`.
4. **Build:** the game goes into `game\` beside the launcher, or elsewhere
   with Change…. Press Build. The first build downloads about 200 MB of
   compiler and takes a few minutes.
5. **Play.** Optional: to have the game in your Steam library too, press
   **Add to Steam** on the Play page. Steam takes a new shortcut only while
   it is closed (it rewrites its shortcuts when it exits), so if Steam is
   open the launcher asks you to exit it (Steam menu, Exit) and then
   choose Try again. The entry gets its pictures in Steam's library (the
   cover, the banner and the icon), made from your own build: the first
   time this takes about half a minute. Press it again any time to
   recreate the shortcut. (Steam has no description for a game added this
   way.)
   Or turn on **Start the game directly** on the Play page: from then on
   the launcher opens the game straight away, and the game's menu has
   **Open the launcher**.

**On a Linux PC, natively** (`vf4ft-…-linux.zip`, from 0.5.31):

1. The build needs a C compiler and Python 3.12 or later. To check, each
   of these prints a version line:

   ```bash
   clang --version
   ```

   ```bash
   python3 --version
   ```

   If one is missing: `sudo pacman -S --needed clang python` (Arch,
   CachyOS), `sudo apt install clang python3` (Debian, Ubuntu) or
   `sudo dnf install clang python3` (Fedora).
2. Extract the zip into a folder of its own, for example `~/Games/vf4ft`.
3. Run `vf4ft-launcher` in that folder.
4. Game files, Build and Play, as steps 3 to 5 above. The build downloads
   nothing: your own compiler builds the game, and SDL3 comes in the
   zip.

`builder/tools/install_linux_desktop.sh` in that folder adds the launcher
to your desktop's menu. The native game draws through Vulkan (DirectX 12
is the Windows game's), and its launcher has no Add to Steam: that is the
Windows release's.

**On Linux or a Steam Deck**, through Steam's Proton
(`vf4ft-…-windows.zip`):

1. Extract the zip into a folder of its own, for example `~/Games/vf4ft`.
2. In Steam: Games menu, "Add a Non-Steam Game to My Library", Browse, set
   the file type to "All Files", pick `vf4ft-launcher.exe` in that folder,
   "Add Selected Programs".
3. Right-click the new entry, Properties. Its name (the file's name at
   first) can be changed at the top, to Virtua Fighter 4 Final Tuned for
   example. Compatibility: tick "Force the use of a specific Steam Play
   compatibility tool" and choose Proton Experimental.
4. Start it from your Steam library, then do steps 3 and 4 above, and
   press **Play**: the game starts under the same Proton, with Steam
   Input. This entry is how you play from now on (it opens on Play once
   the game is built). To have the entry open the game straight away,
   turn on **Start the game directly** on the Play page; the game's menu
   then has **Open the launcher**.

If Wine is installed (opening `vf4ft-launcher.exe` from your file manager
starts it), steps 2 and 3 can be done by the launcher instead: open it with
Steam closed and press **Add to Steam** on the Play page (after Game files
and Build). It adds itself to your Linux Steam, named Virtua Fighter 4
Final Tuned, set to Proton Experimental and with its pictures; with Steam
open it asks you to exit Steam first. Pressed from the Steam entry, it asks you to exit Steam
and open `vf4ft-launcher.exe` again from its folder.

On a Steam Deck, do steps 1 to 3 in Desktop Mode and step 4 in Game Mode
([more for the Deck](#steam-deck-m6)). Plain Wine is not supported for
playing: the game runs through Steam's Proton. Under plain Wine, Play first
says what to expect (Steam Input missing, Wine's graphics and sound) and
offers Add to Steam, Play anyway or Cancel.

**Two players on two PCs** (on one network, from 0.5.6): both PCs need the
same release. On the PC that hosts, press **Two PCs** on the Play page,
then **Host as player 1** or **Host as player 2**: its game shows this
PC's address and (from 0.5.7) a six-digit join code while it waits. On the other PC
press **Two PCs**, then **Join…**, type that address, press **Next**, type
the code and press **Join**: it is the other player. Each code works once,
and three wrong ones stop it working; the host's player gets a new one in
the game's menu (**Join code**). The host's settings and saves are used;
each player's card stays on their own PC. If the joining player leaves,
the host's game goes on and its player plays alone; from 0.5.7 another PC
can then join that game the same way, with the new code the host's game
shows, and takes over the other player's side, its own card in. If
Windows asks, allow the game through its firewall (it uses UDP port
29404).

**Latency optimization** (from 0.5.11; the launcher's Settings, Game tab,
and the game's menu during a two-PC game) is for a slow connection, such
as busy Wi-Fi or a VPN. Off, each PC waits for the other player's
controls, and the game stops while they are late. On, it guesses them and
goes on, and when a guess was wrong it puts it right at once by running
the last few frames again unseen (rollback). **Auto**, the default, turns
it on while the connection needs it: on a home network it stays off. Each
PC chooses for itself. It takes processor time, and a **Steam Deck may not
be fast enough** for it: if the game slows down on the Deck, set it to Off
there (the other PC can keep it on).
([How it works](docs/design.md#57-latency-optimization-guessing-the-other-players-controls-2026-11-16).)
([How it works](docs/design.md#46-two-pcs-on-a-lan-the-link-the-start-the-checks-2026-11-14);
[choosing a side, playing on alone](docs/design.md#47-two-pcs-the-hosts-side-and-the-host-playing-on-alone-2026-11-15);
[joining a game going on](docs/design.md#49-joining-a-game-going-on-2026-11-15);
[the join code](docs/design.md#50-the-join-code-only-the-pc-told-it-joins-2026-11-15).)

## Screenshots

**The launcher** makes the game from your set in three steps. These are
release 0.5.57's Linux launcher; the Windows release is the same
program, and its Play page has Add to Steam as well.

| Game files | Build |
|---|---|
| <img src="docs/images/launcher-game-files.png" alt="The launcher's Game files page: your set, in ~/Games/naomi2, with Choose folder and Continue"> | <img src="docs/images/launcher-build.png" alt="The launcher's Build page: step 4 of 6, Compiling, 45%, with the builder's last lines and Cancel"> |
| It finds your MAME set, or you choose its folder. | About a minute. Cancel stops it and keeps the game you had. |

| Play | Settings |
|---|---|
| <img src="docs/images/launcher-play.png" alt="The launcher's Play page: Play, Settings, Build again, Game files, Start the game directly, the Two PCs row and Check for updates"> | <img src="docs/images/launcher-settings-gamepad.png" alt="The launcher's Settings, Gamepad tab: a controller and a set of buttons for each player, each column named as that player's gamepad names them"> |
| Play, change the settings, build it again, or play someone on another PC. | The game's settings and controls in six tabs: Game, Cards, Graphics, Sound, Gamepad, Keyboard. The default controls are the PlayStation 2 version's layout. |

| Cards | Card editor |
|---|---|
| <img src="docs/images/launcher-cards.png" alt="The launcher's Settings, Cards tab: three cards, Kage given to player 1 and Lau to player 2, with Kage's character, rank, ring name, versus record, games left and items"> | <img src="docs/images/launcher-card-editor.png" alt="The card editor's Costume 1 tab: four color parts, hair and eye color and the item slots, with the card's fighter standing beside the rows"> |
| Each player's card, as on a cabinet. New makes a ready card with every item. | Ring name, character, rank, and each costume's colors and worn items, shown on the fighter as you change them. |

**The game's menu**, over the paused game: Insert or Esc, or a gamepad's
View + Menu held for half a second. The keys and buttons at its foot
are the ones you last used, here the keyboard's. Settings that apply at
the next start keep a dot until then, and a row that does nothing with the
settings as they are is gray, stays as it is, and says why (Screen mode
below, which is Exclusive fullscreen's).

Each kind of gamepad has its own names for the buttons: Xbox One and
Series, Xbox 360, DualSense, DualShock 4 and 3, Switch, GameCube, the
Steam Deck and Steam Controller, and any other pad. In the menus a button
does what its label says (A or ✕ selects, B or ○ goes back, wherever a
Nintendo pad has them); the game's controls go by where the buttons sit.

<img src="docs/images/glyphs.png" alt="Every gamepad input as each kind of pad names it: Xbox, Xbox 360, PS5, PS4, PS3, Switch, GameCube, Steam and generic">

<img src="docs/images/menu-graphics.png" alt="The game's menu, Graphics tab: profile, fullscreen, aspect ratio, display, window size, scaling, renderer, the Pipeline row and internal resolution, with keyboard keys">

| Game | Graphics, Pipeline |
|---|---|
| <img src="docs/images/menu-game.png" alt="The game's menu, Game tab: Resume, Credits, Network, Region, Language, Operator test menu, Restart the game, Check for updates, Support on Ko-fi, Open the launcher, and Quit below"> | <img src="docs/images/menu-pipeline.png" alt="The game's menu, the Graphics tab's Pipeline page: which graphics card draws the game and which drives the screen, what is recommended, then Renderer, GPU, Frame limiter and Picture handed over (gray in a window)"> |

<img src="docs/images/menu-controls.png" alt="The game's menu, Gamepad tab: each player's controller and buttons, changed in the game">

## Status

Playable, with sound, built on your PC from your own set by the launcher
or from the command line. The latest
release is 0.5.66, on the Releases page: a Windows package (Windows, and
Linux or the Steam Deck through Proton) and a Linux package whose launcher
builds the native game.

What is in it today:

- **The cabinet's game**: saves, free play or coins, the operator's test
  mode, the two card units, the board's regions.
- **Cards**: a card for each player, a card editor with the fighter shown
  in the costume and items the card says, and the game's own menu to swap
  cards between games.
- **Picture**: a GPU renderer (Vulkan; DirectX 12 as a choice in the
  Windows game) at 1 to 4 times the cabinet's 640 x 480, in 4:3, 16:10,
  16:9 or 21:9 without stretching; ray traced shadows and reflections in
  three qualities; DLSS and FSR; ambient occlusion; profiles from Potato
  Mode to RT Ultra; borderless or exclusive fullscreen; frame pacing with
  interpolation for screens faster than 60 Hz, a frame limiter and VRR.
- **Controls**: any gamepad SDL knows, with each kind's own button names,
  a controller and a set of buttons for each player, and keys for both.
- **Sound**: the game's own sound driver on a model of the sound chip, and
  your own music files in place of the game's tunes if you like.
- **Two PCs**: two players on one network, with a join code, a PC joining
  a game going on, and latency optimization (rollback) for a slow link.
- **The game's menu** over the paused picture: every setting, the cards,
  test mode, restart, updates and quit, with keyboard, mouse or gamepad.
- **English** for the card and network messages and the quest and
  challenge goals (the rest of the game's text is as the game has it).
- **Updates** from the launcher or the game's menu; Add to Steam with the
  entry's pictures made from your own build.

Not there: the game's network service (VF.NET), and no run on a real Steam
Deck or a check of every setting on Windows itself has been done yet: most
of the testing is on Linux, natively and under Proton.

The plan, with its milestones: [docs/design.md](docs/design.md). The table
is each milestone as it stood on the day it was done; what came later is
the list above.

| Milestone | State |
|---|---|
| M0: cross build, window, input, Steam/Proton | Done 2026-11-12. `vf4ft.exe` runs under Proton Experimental from Steam (Direct3D 12 through vkd3d-proton by default, Vulkan too) and natively on Linux; with Steam Input on it sees exactly one controller (Steam's virtual pad) and reads stick, D-pad and buttons |
| M1: translator | Done 2026-11-12. Both programs translate to C (6,632 + 2,120 routines) that compiles with no warnings for Windows and Linux; 1.8 million checks against VF4debug's interpreter, none failed ([details](docs/design.md#12-m1-results-2026-11-12)) |
| M2: runtime with the hardware models, headless | Done 2026-11-12. The translated game boots to attract and plays CPU vs CPU matches on VF4debug's hardware models, instruction for instruction the same run as VF4debug's (36,000 attract frames and two whole matches compared hash for hash); about 4 times the real hardware's speed with no picture yet ([details](docs/design.md#13-m2-results-2026-11-12)) |
| M3: picture, input, real time | Done 2026-11-12. The game runs in a window at 60 fps natively on Linux and under Proton (Direct3D 12), with keyboard and gamepads, and gives the same run as VF4debug's; played through coin, start and a match with a DualSense. The picture is VF4debug's software renderer, 8 to 9 ms a frame with the machine while playing ([details](docs/design.md#15-m3-results-2026-11-12)) |
| M4: sound | Done 2026-11-12. The game's own sound driver runs on an ARM7 interpreter with a model of the AICA chip and its effect DSP: music, voices, effects and the game's reverb play in the window on Linux and under Proton, and every run is deterministic ([details](docs/design.md#17-m4-results-2026-11-12), [the DSP](docs/design.md#18-the-effect-dsp-2026-11-12)) |
| M5: builder and launcher | Done 2026-11-12. Your MAME set to an installed game in about a minute, with no MAME tools and nothing to install: the builder reads the CHD itself, keeps the disc's encrypted image (the game decrypts it at start), downloads a pinned compiler and SDL3, translates and compiles. The Windows launcher (with its own Python) built and played the game under Proton in a fresh prefix ([details](docs/design.md#19-m5-results-2026-11-12)) |
| M6: polish | Done 2026-11-12. Saves (the cabinet's backup RAM and settings EEPROM), free play by default the operator's way (or arcade coins), the two card units, `user/settings.txt` with the launcher's Settings page and rebinding. The GPU renderer (Vulkan, natively and under Proton) draws at 1 to 4 times 640 x 480 and matches the software picture; the machine's frame went from 7.0 to 3.1 ms, which puts the Steam Deck at an estimated 10 to 12 ms a frame. The Deck runs the Windows release under Proton (not yet tried on a real Deck). Test mode runs the game's own test program, `test.bin`, and EXIT starts the game again ([details](docs/design.md#20-m6-results-2026-11-12)) |

## How it works

1. The builder reads your MAME set (its own CHD reader: no MAME tools),
   checks it is the supported version, and takes out the DIMM image and its
   key; it decrypts the program it translates.
2. The translator turns every one of the game's 6,632 routines into C. It
   uses the routine tables of the matching decompilation
   ([VF4-Final-Tuned-Rev-B-Decomp-Source](https://github.com/djanice1980/VF4-Final-Tuned-Rev-B-Decomp-Source)).
3. clang (llvm-mingw for the Windows game, your own for the Linux one)
   compiles that C together with the runtime, which takes the place of the
   Naomi 2 hardware: inputs, the DIMM board, the ELAN and rendering chips
   (drawn with SDL_GPU), and the AICA sound chip.
4. You play the resulting `vf4ft.exe` on Windows, or through Steam with
   Proton; or the resulting `vf4ft` on Linux.

## Building the game from your set (M5)

You need your MAME `vf4tuned` set in one folder: `gds-0036f.chd` and
`vf4tuned.zip` side by side, or MAME's own layout (`roms/vf4tuned.zip` and
`roms/vf4tuned/gds-0036f.chd`; then give the `roms` folder). The builder
checks both files and stops with a message if either is not the right one.
For a Windows game it downloads the pinned compiler (llvm-mingw, 84 MB on
Linux, 191 MB on Windows) and SDL3 on its first run, into
`~/.cache/vf4ft-builder` (Linux) or `%LOCALAPPDATA%\vf4ft-builder`
(Windows), and checks their SHA-256. A native Linux game is built with
your system's clang and downloads nothing. A build takes about a minute
on a fast PC.

**From this repository on Linux** (Python 3.12 or later: `python3
--version`; Arch: `sudo pacman -S python`). Replace the two folders with
yours:

```bash
python3 -I tools/make_game.py --set ~/Games/naomi2 --out ~/Games/vf4ft
```

That makes `~/Games/vf4ft/vf4ft.exe` (with `SDL3.dll`, `data/` and `user/`).
To play it from Steam with Proton, close Steam (Steam menu, Exit), then:

```bash
python3 -I tools/steam_shortcut.py add ~/Games/vf4ft/vf4ft.exe
```

Start Steam and play "Virtua Fighter 4 Final Tuned" from the library. For
a native Linux program instead (needs clang and SDL3: `sudo pacman -S clang
sdl3 pkgconf`), add `--target linux` to the first command; that makes
`~/Games/vf4ft/vf4ft`, which you run directly (`libvf4ft-vk.so` beside it
is the game's own: with it the ray tracing works on the renderer's
graphics device,
[design.md s114](docs/design.md#114-the-traced-light-stays-on-the-graphics-card-2026-11-28);
without it the game runs as before 0.5.30).

After updating this repository (`git pull`), rebuild the install with the
new code. The set is not needed again, and `user/` is kept:

```bash
python3 -I tools/make_game.py --update ~/Games/vf4ft
```

**With the launcher.** A release is a zip with `vf4ft-launcher` and
everything it runs (the Windows one also has SDL3.dll and Python's
embeddable package, so nothing has to be installed; the Linux one has
SDL3 and uses your system's clang and Python). It walks through three steps,
shown at its top: Game files (choose the set's folder; a set it finds in
the usual places is offered with Use this set, never taken by itself),
Build (where the game goes, with Change…; then the stage, a progress bar,
the time so far and the builder's last lines; Cancel stops it cleanly),
and Play. The Play page
also has Settings (the game's settings and controls, in tabs), Add to Steam
(adds the launcher as a non-Steam game, or recreates that entry; with
Steam open it asks for Steam to be closed first; under Wine on Linux it
adds it to the Linux Steam, set to Proton; the native Linux launcher does
not have it), Build again and Game files
(Back on either of those pages leads to the Play page again), Two PCs
(above), Check for updates (below), an
Update card when the builder is newer than the game it built, and **Start
the game directly**: with it on, the launcher starts hidden, opens the
game and closes with it, so its Steam entry plays the game; it still shows
itself when it is needed (nothing built, an update, an error), and the
game's menu has **Open the launcher** ([details](docs/design.md#29-start-the-game-directly-2026-11-13)). The mouse
(its wheel moves through a list's rows),
the keyboard (arrows, Enter, Esc; Q and E switch tabs) and a gamepad
(D-pad, A, B; LB and RB switch tabs) all work it. Its window starts
maximized (and fullscreen, as a borderless window always, when the game's
Fullscreen setting says so);
take it out of maximized and it starts as a plain window from then on.
The game's window starts maximized too, unless Fullscreen is on or Window
size names a size
([design.md s70](docs/design.md#70-the-launchers-and-the-games-windows-start-maximized-2026-11-24)).
The game goes into
`game/` beside the launcher unless you choose another folder with Change…
on the Build page: an empty folder or an earlier install is used as it is,
and any other folder gets a `VF4 Final Tuned` folder of its own inside it
(the builder never writes among other files). Changing it copies your
saves and settings into the new folder at the next build; the old folder
stays as it was. The Windows release runs on Windows and, on Linux and
the Steam Deck, under Proton (Steam, or `umu-run`); plain Wine is not
supported ([why](docs/design.md#27-install-folder-set-choice-and-plain-wine-2026-11-13)). The launcher's
window draws as the game's Renderer and GPU settings say, and changes with them
([how](docs/design.md#53-renderer-and-gpu-an-order-to-fall-back-on-changed-at-once-2026-11-15));
when no GPU can draw it, SDL's own order is used, Vulkan first under Proton and Wine
([why](docs/design.md#52-the-launchers-loop-waits-for-work-vulkan-first-under-wine-2026-11-15)).
`SDL_RENDER_DRIVER` picks another of SDL's renderers. To build the launcher from this
repository: `cmake --build build/linux --target vf4ft-launcher` (it needs no
translated code), then `build/linux/vf4ft-launcher`. A release folder is put
together by `tools/package_release.py` (its usage is at its top).

**Updates.** A release checks this repository's Releases page each time
the launcher starts (one request to GitHub, no download). When a newer
release is out, the Play page says so:

- **Update now** downloads it, puts it in place, restarts the launcher and
  builds the game again.
- **Install on next launch** downloads it now; it installs the next time
  you start the launcher, which builds the game again. (Its files are put
  in place as the launcher closes.)

Saves and settings stay. **Check for updates**, at the foot of the Play
page, asks again. A development build never updates itself; only a
release folder does (it has `release.json`). The game added with Add to
Steam starts without the launcher, so its own menu has **Check for
updates** too (Game tab). When a newer release is out, turn on **Update
when I quit**: quitting the game then starts the launcher, which updates,
builds the game again and closes ([details](docs/design.md#24-updates-2026-11-13),
[from the game](docs/design.md#25-updates-from-the-games-menu-2026-11-13)).

Release 0.5.0 has no updater. To leave it, extract the new zip, copy
everything inside its folder into your 0.5.0 folder, replacing the files,
then start the launcher and press Update on its "new builder" card. Your
Steam entry, saves and settings stay.

Whatever the builder makes is made from your copy of the game: never share
the install folder.

## Steam Deck (M6)

The Deck runs the Windows release under Proton, in Game Mode. This has not
been tried on a real Deck yet; the same release was built and played under
Proton on a desktop PC.

1. **A release zip.** Download the latest `vf4ft-…-windows.zip` from this
   repository's Releases page (about 19 MB; it holds no game data). Or make
   one on a Linux PC from this repository: steps 1 to 3 of "Development
   build" below (step 3 makes `build/win64/vf4ft-launcher.exe`), then

   ```bash
   python3 -I tools/package_release.py windows build/win64/vf4ft-launcher.exe ~/vf4ft-release
   ```

   That makes `~/vf4ft-release.zip`.
2. **On the Deck, in Desktop Mode** (Steam button, Power, Switch to Desktop):
   copy the zip over (USB stick, SD card or a network share), right-click
   it in Dolphin, Extract, Extract archive here. Put the folder anywhere,
   for example `~/Games/vf4ft-release`.
3. **Your set** (`gds-0036f.chd` and `vf4tuned.zip`): the launcher looks
   for it in EmuDeck's ROM folders (`Emulation/roms/arcade`, `naomi2`,
   `naomi` or `mame`, on the Deck or the SD card), or in `~/Games`,
   `~/Games/naomi2`, `~/roms`, `~/Downloads` or `~/Desktop`, and offers
   what it finds: Use this set. Anywhere else, pick it with Choose
   folder… on the Game files page.
4. **Add it to Steam:** open Steam on the desktop, Games menu, "Add a
   Non-Steam Game to My Library", Browse, set the file type to "All Files",
   pick `vf4ft-launcher.exe` in the release folder, then "Add Selected
   Programs". Right-click the new entry, Properties: rename it at the top
   if you like (Virtua Fighter 4 Final Tuned, say); Compatibility, tick
   "Force the use of a specific Steam Play compatibility tool" and choose
   Proton Experimental.
5. **In Game Mode**, start it from the library (the Non-Steam tab). The
   D-pad and A work the buttons (B goes back, LB and RB switch tabs):
   Use this set (or Continue), Build (the first run downloads about 190
   MB of compiler, and takes several minutes on the Deck), then Play. The
   game runs fullscreen in the same Proton prefix. Quitting it closes the
   launcher too (the game's menu has Open the launcher to go back to
   it). Settings is where controls, the coin setting, the internal
   resolution and the rest are changed.

The game knows a Deck and which one (LCD or OLED) from its firmware, and
on a Deck it starts fullscreen with the 16:10 picture, which fills the
screen (Settings, Graphics changes it). The OLED's screen can run at 90
Hz, and the game's 60 pictures a second look uneven at that rate: the
first start on an OLED says how to set 60 Hz for this game (the Quick
Access button, Performance, Use per-game profile, Refresh rate 60). A PC
whose screen runs at a rate like 144 or 75 Hz gets the same note once. The
note goes by the rate the system reports for the screen. Where that report
is in doubt (under Proton, 60 Hz was reported for screens running at 120
and at 50 Hz; and under gamescope), the game checks it against how fast
its own pictures reach the screen, and where it goes by its own count, the
note says so as a guess (design.md sections
[61](docs/design.md#61-the-screens-rate-for-its-notice-held-against-the-presents-2026-11-17),
[62](docs/design.md#62-the-notices-rate-fewer-presents-count-too-section-61-put-right-2026-11-17) and
[110](docs/design.md#110-a-steady-rate-of-presents-that-is-not-the-screens-2026-11-28)).

**Frame pacing** (Settings, Graphics; the game's menu, Graphics tab) is how
the game's 60 frames a second meet the screen's refresh.

- **Game clock** (the default, from 0.5.13): the game keeps its own time
  and each frame is put on a refresh of the screen. Where the screen's
  time is a little off the game's (59.94 Hz), one frame is passed over or
  shown again each time the two have gone a whole refresh apart (about
  every 17 seconds at 59.94 Hz), and every other frame is shown evenly.
  It costs a few milliseconds of delay.
- **Game clock + interpolation**: Game clock, and on a screen faster than
  the game (90, 120, 144, 180, 240 Hz: any rate from 70 Hz up) the game
  draws a new picture at every refresh of the screen: the 3D scene where
  it stood at that moment between two of the game's frames, lit as it
  stood there. Motion then moves as often as the screen refreshes, and
  evenly, where Game clock at 144 Hz shows each frame for two refreshes
  or three by turns. It costs delay, up to one frame of the game (about
  8 ms at 120 Hz), since a picture between two frames cannot be drawn
  before the second exists, and it costs drawing: the scene is drawn at
  every refresh, four times a frame at 240 Hz. It needs the GPU
  renderer, and is not used in a two-PC game, with Frame limiter at 60
  or with Frame skip: Game clock is used then, and the
  game's menu says why. It rests on a PC that does not keep up: when
  the game's frames reach the screen at a rate under 30 a second (over
  the last 120 of them), no pictures are drawn between, until the rate
  without them shows that 30 would be kept with them. Where fewer
  pictures reach the screen than it refreshes (heavy settings, or an
  external graphics card whose pictures cross to the screen's own chip
  too slowly), each picture has the scene as far on as the time that
  went by since the one before, so the motion stays even at whatever
  rate the pictures come
  ([design.md s181](docs/design.md#181-interpolations-step-by-the-clock-2026-12-16)). With Frame limiter at 90, 120, 144, 180 or 240 it
  draws that many pictures a second and no more (below). The fighters'
  shadows and the 2D layer (bars, names, flares) are drawn between the
  two frames as well. With ray tracing the rays are sent once a frame of
  the game, and each picture between takes their light where its
  surfaces are in that frame (a traced shadow on the ground and a
  reflection still move 60 times a second). The leaves in the air and a
  waterfall's scrolling texture move between two frames too, and a pond's
  ripples (a few pictures shown in turn) are mixed from one to the next.
- **Screen refresh** (0.5.12's way): on a screen at 60 Hz or a multiple of
  it (59.94, 120, 240) the game follows the screen, so no frame is passed
  over, and runs up to a quarter of a percent fast or slow with it.
- **Off**: the newest frame at each refresh, as before 0.5.12 (uneven for
  seconds or minutes at a time on a screen near 60 Hz).

Game clock and Screen refresh go by the screen's refresh, which the game
measures from the presents the screen makes it wait for. When a frame
takes the PC so long that its presents no longer wait for the screen
(ray tracing at a high internal resolution), the refresh cannot be told
from them, and until they wait again both show the newest frame at each
present. The log says which it is.

Something other than the screen can make the presents wait just as
steadily: a frame limiter, or an external graphics card whose pictures
cannot cross to the screen's own chip as fast as the screen refreshes (a
3840 x 2160 picture 120 times a second is more than a four-lane PCIe 3.0
link carries). The pace still goes by the presents then, since those are
the moments a picture is taken. The log says that their rate is not the
screen's, and the refresh note goes by the rate the system reports.

Where the wait for the screen's next buffer and a frame's draw add up to
more than a frame of the game (ray tracing on such a PC: 40 pictures a
second were measured for the game's 60), the game tries drawing the frame
before that wait, and goes on doing so only where pictures then come a
good deal sooner. The log says what it found. On the PC it was made for
it found no gain: there the trace takes longer beside the picture's way
to the screen.

A two-PC game uses the host's choice on both PCs, and Game clock where
the host chose Screen refresh, since both PCs must keep one time. How it
works: design.md sections
[58](docs/design.md#58-the-games-pace-from-the-screens-refresh-2026-11-17),
[59](docs/design.md#59-frame-pacing-the-game-by-its-own-clock-2026-11-17),
[109](docs/design.md#109-the-screens-refresh-from-the-presents-the-screen-holds-not-from-every-present-2026-11-28),
[110](docs/design.md#110-a-steady-rate-of-presents-that-is-not-the-screens-2026-11-28) and
[111](docs/design.md#111-a-frame-drawn-before-the-wait-for-the-screens-buffer-where-the-two-add-up-2026-11-28).

**Frame limiter** and **VRR** (Settings, Graphics; the game's menu, Graphics
tab) are for a screen with a variable refresh rate (G-Sync, FreeSync, HDMI
VRR), and for a PC whose pictures reach the screen slowly.

- **Frame limiter**: how many pictures a second the game hands to the
  screen. Off: one at every refresh, the same one again where the game has
  no new frame (each frame twice at 120 Hz). 60: one for each frame of the
  game, at that frame's own time. Auto (the default): Off; 60 while
  VRR is in use, and 60 where the graphics card that draws the game is
  not the one the screen is plugged into (the Pipeline page, below; on
  Linux and under Proton). Where the PC keeps up with a screen at a fixed rate, Off
  is the evenest. 60 is less work for the graphics chip, and the evener
  way where the PC does not keep up (an external graphics card with the
  screen on another chip: at 3840 x 2160 every frame was up for the same
  time with it, a third to two thirds of them without; ray tracing at
  that size it does not help). 90, 120, 144, 180 and 240 are for Game clock +
  interpolation: that many pictures a second, each at its own time, on a
  screen faster than that. It is how to hold the drawing to 120 pictures
  on a 240 Hz screen, and how a VRR screen gets interpolation: it follows
  the rate chosen. On a screen no faster than the number a picture goes
  out at every refresh, and without interpolation they are 60. With
  interpolation chosen, Auto is Off (a picture at every refresh) and 60
  is one picture a frame, so no interpolation.
- **VRR**: for a screen using VRR (G-Sync, FreeSync, HDMI VRR): the
  screen updates at the rate the game sends pictures. Frame limiter sets
  that rate: Auto or 60 is the game's own 60 a second, each frame handed
  over once; choose 90 or more in the frame limiter setting if using
  interpolation (Auto then sends a picture at every refresh, and VRR does
  nothing). The rate is a ceiling: where the graphics card is slower,
  fewer pictures go out and the screen follows those. Only turn this on
  if your system and screen support VRR: the game cannot check.
  Fullscreen only (Borderless or Exclusive). Without this setting the
  game drives a VRR screen at its top rate, and VRR does nothing for it.
- **HDR**, **Paper white** and **HDR highlights** (not in a release yet):
  for an HDR screen with HDR on in the system. The game's window becomes
  an HDR one and the picture is shown with full white at Paper white (80
  to 500 nits, 200 by default). With HDR highlights (on by default), where
  the game itself adds more light than full white, that light is shown
  brighter than white, up to what the screen can do; the color stays the
  one the picture has without HDR.
  All the HDR settings are on one page, opened by the HDR row of the
  Graphics tab: it shows a fight on a stage of your choice with the
  settings beside it, to set them by eye. The launcher's HDR row
  starts the game on that page, and Back there returns to the
  launcher. In a two-PC game the row rests. If your screen
  uses variable refresh rate, do this in fullscreen: some screens show
  a different picture while VRR is in use, and a desktop may turn it on
  only for a fullscreen window.
  HDR boost (on that page, 2.0x at first) shows the bright parts of
  the picture brighter than white: the stage, the life bars and the
  menu, and the fighters too if you turn that on. It needs HDR
  highlights on.
  GPU renderers only. Where the system offers the window
  no HDR the game goes on as without it, and the row's note says so
  ([design.md s182](docs/design.md#182-hdr-first-step-the-picture-at-a-paper-white-2026-12-17),
  s184).

Frame limiter and VRR both stay 3 pictures a second under the screen's top rate, as limiters do
with VRR, so the game's 60 need a screen of 63 Hz or more. On a screen
under that (a 60 Hz one) neither is used: the screen paces the pictures
itself, and Frame pacing: Screen refresh follows it exactly
([design.md s112](docs/design.md#112-the-frame-limiter-and-vrr-as-a-setting-2026-11-28)).

**The Pipeline page** (Settings and the game's menu: the Graphics tab's
Pipeline row opens it, and Esc or its first row goes back; it was the
Graphics tab in 0.5.51, when today's Graphics tab was named Picture) is
for a PC with more than one graphics card. Its first three rows are to read: the card that
draws the game, the card the screen is plugged into, and what suits the
two with the settings as they are. Where the two are not one card (an
external card with the screen on the PC's own, a laptop's two chips),
every picture crosses from one to the other on its way to the screen,
and on a large, fast screen that takes much of the drawing card's time.
Under them are the rows that choose: Renderer and Frame limiter (the same
rows as the Graphics tab's), GPU and Picture handed over. That last one is the
Linux game's on Wayland: a borderless fullscreen can hand over a
picture near the internal resolution and leave the scaling to the card
that drives the screen, which is far less to send across (RT Ultra on a
3840 x 2160 screen went from 45 to 57 frames a second so); Auto does it
where the cards differ
([design.md s163](docs/design.md#163-a-smaller-picture-handed-over-where-the-cards-differ-2026-12-13)). On Linux and under Proton, Frame limiter on
Auto hands each frame over once where the cards differ, so a picture is
not sent across a second time; on Windows itself the tab says what it
found and recommends, and changes nothing. Which card a screen is on
comes from Linux's own list of screens (read under Proton too) or from
Windows; where screens are on both cards and this one cannot be told
apart, the rows say Not known and nothing changes
([design.md s162](docs/design.md#162-the-graphics-tab-which-card-draws-and-which-shows-2026-12-13)).

On the Deck's controls the game's defaults are the PlayStation 2 versions'
layout: X guard, Y and A punch, B kick, L1 throw (P+G), R1 P+K, L2 P+K+G,
R2 K+G, Menu start, View coin (not needed with free play). Holding View + Menu for half a second opens the game's menu (below,
"Playing"): settings, the operator's test mode, restart and quit. The Steam
button stays Steam's.

## Development build (CachyOS / Arch)

Steps 1 to 6 build the toolchain and the window. The game itself needs the
translated code (M1, "Translating the game") and the decompilation's files:
"Playing (development, M3 to M6)" below. Until the code is translated, only the
CPU runtime is built and there is no `vf4ft` program.

1. Tools. Each prints a version line:

   ```bash
   pacman -Q cmake ninja curl sdl3
   ```

   If any is missing:

   ```bash
   sudo pacman -S --needed cmake ninja curl sdl3
   ```

2. The Windows cross toolchain (llvm-mingw 20261104) and SDL3 3.4.20 built
   with it, into `toolchain/` (about 400 MB, SHA-256 checked):

   ```bash
   tools/fetch_toolchain.sh
   ```

3. Build the Windows program (`build/win64/vf4ft.exe` + `SDL3.dll`):

   ```bash
   cmake -S . -B build/win64 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/llvm-mingw-x86_64.cmake -DCMAKE_BUILD_TYPE=Release && cmake --build build/win64
   ```

4. Build the native Linux program (`build/linux/vf4ft`):

   ```bash
   cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build/linux
   ```

5. Run the Windows program under Proton without Steam. This needs
   `umu-launcher` (`sudo pacman -S umu-launcher`) and Steam's "Proton -
   Experimental" installed (Steam: Library, search "Proton Experimental",
   Install). The prefix is kept in `build/proton-prefix`:

   ```bash
   cd build/win64 && WINEPREFIX="$PWD/../proton-prefix" GAMEID=umu-default PROTONPATH="$HOME/.steam/steam/steamapps/common/Proton - Experimental" umu-run ./vf4ft.exe
   ```

   Then read `build/win64/vf4ft.log`. Controls and options: "Playing
   (development, M3 to M6)" below.

6. Run it from Steam (Steam Input). Close Steam first (Steam menu, Exit),
   then add the program as a non-Steam game set to Proton Experimental:

   ```bash
   python3 -I tools/steam_shortcut.py add build/win64/vf4ft.exe --name "VF4 Final Tuned (recomp test)"
   ```

   It backs up `shortcuts.vdf` and `config.vdf` beside themselves
   (`*.vf4ft-backup-<time>`) and changes nothing if it cannot read them
   exactly. `python3 -I tools/steam_shortcut.py list` shows the non-Steam
   games. Start Steam, launch the entry, and check `build/win64/vf4ft.log`:
   with Steam Input on, the pad reads "Steam virtual" (vendor 28de). Under
   Proton the real pad behind it is seen too, and a line says it is left
   out ([design.md s30](docs/design.md#30-steam-inputs-twin-pads-2026-11-13)).

## Translating the game (development, M1)

The translator reads the two decrypted programs (`main.bin`, `test.bin`).
In development they come from a
[decompilation](https://github.com/djanice1980/VF4-Final-Tuned-Rev-B-Decomp-Source)
checkout beside this one (`../vf4ft-decomp/work/`, made there from the MAME
set by its `tools/extract.sh`). Its output goes to `work/gen/`, which is
made from your copy of the game: never commit or share it.

1. Translate both programs (Python 3, no packages). Each run prints a
   summary and writes `work/gen/<program>/report.txt`:

   ```bash
   python3 -I translator/translate.py --program main --image ../vf4ft-decomp/work/main.bin --out work/gen/main
   ```

   ```bash
   python3 -I translator/translate.py --program test --image ../vf4ft-decomp/work/test.bin --out work/gen/test
   ```

2. Build as in steps 3 and 4 above: CMake picks up `work/gen/` and compiles
   it into `vf4ft_gen_main` and `vf4ft_gen_test` (warnings are errors).

3. The lockstep tests against VF4debug's interpreter. They need the
   [VF4debug](https://github.com/djanice1980/VF4debug) checkout at
   `../VF4debug` and gcc with 32-bit support; check with:

   ```bash
   pacman -Q gcc lib32-glibc lib32-gcc-libs
   ```

   If any is missing (multilib must be enabled in `/etc/pacman.conf`):

   ```bash
   sudo pacman -S --needed gcc lib32-glibc lib32-gcc-libs
   ```

   Then build and run (about 3 minutes; the last line is the verdict):

   ```bash
   make -C tests/lockstep -j16 test
   ```

## Playing (development, M3 to M6)

`build/linux/vf4ft` and `build/win64/vf4ft.exe` (steps 3 and 4, once
`work/gen/` exists) are the game in a window. Each reads `data/main.bin`
and `data/vf41_s.dec` beside itself, which the build makes as links to
`../vf4ft-decomp/work/` (or `-DVF4_DECOMP=<path>`). (An install made by the
builder has the disc's `data/VF41_S.BIN` and `data/dimm.key` instead; the
game prefers those when they are there.) Linux:

```bash
build/linux/vf4ft
```

Windows under Proton: step 5 above; from Steam: step 6. The start-up
before the warning screen (about 97 s of nothing on the real board) runs
as fast as it can, so the warning screen shows after 2 to 3 seconds. The
game runs at 60 frames a second from then on. It is Japanese settings with
free play: press Start.

The default controls (all of them can be changed, below). The gamepad's
are the PlayStation 2 versions' (VF4 and VF4 Evolution, from their manuals:
square guard, triangle and cross punch, circle kick; Evolution's TYPE A
puts P+G, P+K, P+K+G and K+G on L1, R1, L2 and R2), by position on any pad:

| | Keyboard (player 1) | Gamepad (each player's) |
|---|---|---|
| Move | arrows or WASD | left stick or D-pad |
| Guard / Punch / Kick | J / K / L | X (square) / Y (triangle) and A (cross) / B (circle) |
| Punch + Guard (throw) | U | LB (L1) |
| Punch + Kick / Punch + Kick + Guard | I / O | RB (R1) / LT (L2) |
| Kick + Guard | P | RT (R2) |
| Start | Enter | Menu |
| Coin | 5 (slot 1), 6 (slot 2) | View |
| Test / Service (the operator's) | F2 / F3 | A / X on the operator bar (the menu's Operator test menu) |
| Fullscreen | F11 or Alt+Enter | |
| The game's menu (pause, settings, test mode, restart, quit) | Insert or Esc | Hold View + Menu for half a second (Share + Options on a PlayStation pad, - and + on a Switch one). Not the Guide button (Xbox, PS, Home): Steam's overlay and the system take that one |

The launcher's Settings and the game's menu have a Gamepad tab and a
Keyboard tab, each a
table with a column for player 1 and one for player 2: every action can
have its own key or button for each player (both players' gamepad buttons
start the same; player 2 has no keys until you set some). The Gamepad
tab's first row is each player's controller: Auto gives the gamepads out
in the order they connected (the first is player 1's), or a player can be
given one of the gamepads connected, which is remembered. Each column
shows its buttons as that player's gamepad names them, so an Xbox pad and
a DualSense side by side show letters in one column and shapes in the
other ([design.md
s69](docs/design.md#69-a-controller-and-buttons-for-each-player-2026-11-24)).

Each pad is one player, also through Steam Input: under Proton the game
sees both Steam's pad and the real pad behind it, and leaves the real one
out, so one press is never player 1's and player 2's at once ([design.md
s30](docs/design.md#30-steam-inputs-twin-pads-2026-11-13)). The buttons
shown are the real pad's (a DualSense's shapes, not Xbox letters).

**The game's menu** pauses the game until it closes, over a blurred copy of
the picture. Its tabs are Game, Cards, Graphics, Sound, Gamepad and Keyboard: Q and E (or
LB and RB) switch them. Up and Down choose, Left and Right change, A or
Enter selects, B or Esc goes back (A and B by their labels, so on a Switch
pad A is the right button). The mouse works too: the row under it is
chosen, a click selects it (or changes an option onward), a right click
changes an option back (elsewhere it closes the menu), the wheel moves
through the rows, and the tabs, the Q and E caps, the Ko-fi badge and the
first start's notice buttons can be clicked. The keys or buttons for each are shown
at its foot, as the keyboard or the gamepad last used names them, and the
panel on the right says what the chosen row does. The Graphics tab begins
with Profile, which sets several of its settings in one step: Default
(the game as installed: three times the cabinet's size, no ray tracing;
twice the size to 0.5.49), Original Arcade (the cabinet's 640 x 480, 4:3),
Potato Mode (for a slow PC: that size, 4:3, Background detail Low, no
upscaler, every frame drawn), Super Spud (Potato Mode with every other
frame drawn), RT Performance, RT
Quality and RT Ultra (ray tracing: Medium at twice the cabinet's size,
Medium at three times, High at three times) and Steam Deck (16:10, twice
the size). The row's note says what graphics chip a profile suits:
Default is light work for integrated graphics, RT Performance suits
fast integrated graphics, RT Quality a discrete graphics card and RT
Ultra a fast one (measured on a Radeon 8060S and a GeForce RTX 5070 Ti
at 60 frames a second). It
says Custom once one of those settings is changed by hand, and no profile
chooses DirectX. What a profile does not set stays as you had it: the
picture's shape (but under Original Arcade, the two potato ones and
Steam Deck), the upscaler (but under the two potato ones), the ray
tracing quality (but under the RT ones), and whether ray tracing is
Vulkan's or DirectX 12's. Picture is 4:3, 16:10
(the Steam Deck), 16:9 or 21:9 without stretching (the 3D scene goes on
at the sides; the HUD and the 2D screens stay 4:3 in the middle), or
Stretch. Window size is Maximized by default: the game's window fills
the screen's free room, with the picture at its shape in the middle. Or it
is the window in pixels at the picture's
shape, in the usual screens' sizes from 640 x 480 to 5120 x 2160 (21:9 at
the ultrawide screens' own widths; Auto is the largest of the sizes that
leaves a tenth of the screen free); Internal resolution is the size the GPU renderer draws at, before
the picture is scaled to the window or the screen. Ambient occlusion: SSAO
makes corners, folds and the places where things meet (a foot on the
floor) a little darker, which the cabinet's picture does not have; it is
off by default. Upscaler (DLSS on an NVIDIA RTX graphics
chip, FSR in the Windows game on any chip; with Vulkan and, in the Windows game, DirectX 12): DLSS draws the 3D scene smaller (Quality two thirds of the size
each way, Balanced a little under, Performance half) and brings it up with
NVIDIA's DLSS Super Resolution, with the scores and bars drawn sharp over
it. It needs a file that is NVIDIA's and no part of this project; the
launcher fetches it from NVIDIA's own repository when you choose DLSS, and
tells you first what it is, where it comes from, and under which license.
Where DLSS cannot run the picture is drawn as with Off. It is off by
default. Ray tracing: Vulkan has the graphics chip trace rays for
the picture's light: the fighters' shadows get soft edges, the fighters
shade themselves and each other, and glass mirrors the scene, and so does
the water of the stages that have it (the Shrine's pond is a mirror of the
scene around it; on the other stages the mirror lies over the game's own
water, most where the eye looks along it, and only faintly in the cave,
whose water is clear:
[design.md s81](docs/design.md#81-traced-water-2026-11-25)); DirectX 12,
in the Windows game (on Windows or under Proton), traces the same picture
through DirectX instead (the water's mirror too, since 0.5.27). It needs a
graphics chip with ray tracing; it is off by default. In the Linux game
the traced light no longer leaves the graphics chip on its way into the
picture (since 0.5.30; before, it went to the processor's memory and back,
which is most of ray tracing's cost for a card in an external enclosure:
[design.md s114](docs/design.md#114-the-traced-light-stays-on-the-graphics-card-2026-11-28)).
Since 0.5.30, too, Vulkan's ray tracing (in both games) keeps what the game
does not change from frame to frame, most of a stage and the fighters'
rigid pieces, on the graphics chip, where every triangle went up every
frame before
([design.md s116](docs/design.md#116-the-scenes-unchanging-part-kept-on-the-card-2026-11-28)).
Since 0.5.57 DirectX 12's ray tracing does both of these as well; before,
it was two to three times slower than Vulkan's on such a card
([design.md s177](docs/design.md#177-the-directx-12-ray-tracing-on-the-renderers-own-device-2026-12-16)).
Ray tracing quality
says how much work that is: High traces every pixel of the picture, Medium
(the default) a quarter of them and fills the picture in, which looks
nearly the same for much less work, and Low does that with fewer rays, for
a slow chip. High needs a fast graphics chip: where one frame's rays take
longer than a refresh of the screen, the pictures come unevenly and frames
are left out, and Medium is the one to choose (measured in
[design.md s154](docs/design.md#154-why-the-pictures-come-unevenly-with-ray-tracing-2026-12-10)).
Internal resolution counts as much as the quality: ray
tracing's cost follows the size it traces, and with ray tracing on both
rows' notes say that size. Lighting says which chip works out the lights with the GPU
renderer: GPU, the default, is the graphics chip, which takes that work off
the processor; CPU is the processor, as before 0.5.24 (the picture is the
same). For a PC whose
processor cannot keep the game at full speed, the same tab has Frame skip:
Every other
frame (the game keeps its full speed and 30 pictures a second are drawn).
Frame rate display, on the same tab, puts a small panel at the window's
bottom left while the game runs: the pictures shown a second and the time
from one to the next, what the game itself and the ray tracing took for a
frame, the slowest of the last two seconds, and with Numbers and graph a
bar for each of the last 120 pictures
([design.md s88](docs/design.md#88-the-frame-rate-display-2026-11-26)).
With the GPU renderer the graphics chip also draws the reflection a stage
with water has, which the processor drew before
([design.md s78](docs/design.md#78-a-stages-reflection-drawn-by-the-graphics-chip-2026-11-25)).
Fullscreen has two kinds. Borderless window is the game's window over the
whole screen, with the screen left at its own resolution and refresh rate.
Exclusive sets the screen to the Screen mode chosen under it (a resolution
and a refresh rate from the display's own list; Auto is the desktop's)
while the game is fullscreen, and gives it back when the game leaves
fullscreen or another window takes over. The game shows 60 frames a
second, so a mode at 60 or 120 Hz shows them evenly on a screen that
otherwise runs at 144. The first time Exclusive takes a screen mode, the
game asks "Keep this screen mode?": Keep remembers it; Go back, Esc, or
no answer in 15 seconds puts Fullscreen back as it was, so a mode that
shows nothing undoes itself
([design.md s87](docs/design.md#87-keep-this-screen-mode-2026-11-26)).
The launcher's own window is never Exclusive, and Fullscreen can always
be set back there
([design.md s86](docs/design.md#86-fullscreens-two-kinds-borderless-window-and-exclusive-2026-11-26)).
Picture, window size,
scaling, fullscreen, screen mode, display, renderer, GPU, internal resolution, volume and
music volume
change at once (the launcher's window follows Renderer and GPU too). In
the Windows game, Renderer has a third value, GPU (DirectX 12): the same
renderer and the same picture through Windows' DirectX 12 in place of
Vulkan, for a PC whose graphics driver gives trouble with Vulkan. It is
never chosen for you. Between Vulkan and DirectX 12 the game chooses as it
starts, so that change is marked for the next start; with DirectX 12
a change of the GPU row waits for the next start too
([design.md s103](docs/design.md#103-the-gpu-renderer-through-directx-12-the-players-choice-2026-11-27)). A GPU
the game has drawn on stays open in the game until it quits, also after
you choose another
([why](docs/design.md#60-one-device-a-gpu-for-the-whole-run-2026-11-17)). The
card units are kept for the next start (marked with a dot until then),
and credits (free play or arcade coins), Network and Region apply at the
next restart. Network is the game's own network setting, off by default: off,
the game skips its network check as it starts (there is no network
service yet, so on only waits and reports a time-out). Region is the
board's region, which on a cabinet comes from its BIOS: Japan (the
default) shows the warning screen at power on and win streaks in
Japanese; USA, Export, Korea and Australia skip the warning and show win
streaks in English, and USA adds a rating screen to the attract loop.
Shun Di reddens as he drinks in every region (after 0.5.41; the game does
it in Japan only). The game's text is the same in every region, and it is
Japanese: Language (after 0.5.41) puts this project's English (after
0.5.42 with the wording of Sega's English release of VF4 Evolution where
that game has the same line) in place of
the card and network messages, the quest goals and the challenge mode's
goals, and leaves the rest as the game has it (pictures of text, titles).
It is off in a two-PC game. Operator
test menu presses the cabinet's Test switch and shows the operator bar,
where A is Test and X is Service until B or the test menu's EXIT. Restart
the game turns the cabinet off and on (records, settings and cards are
kept); it and Quit ask for a second A. Quit closes the game, and the
launcher too when it started the game; Open the launcher goes back to
it. Changes are saved to
`settings.txt` when the menu closes. The Gamepad and Keyboard tabs are
the launcher's: each player's controller, buttons and keys can be changed
here too, so the launcher is not needed for them
([design.md s72](docs/design.md#72-the-controls-changed-in-the-games-menu-too-2026-11-24)).

The game's icon (its window, the Windows program's file, the Linux menu
entry) is a picture the game draws of itself at the end of a build, on
your PC, from your own game: `steam-art/icon.png` in the game's folder.
None of it is in this project or in a release, so the launcher's own
program file has a plain icon.

**The cabinet's clock** is your PC's: the game starts with your date and
time, as a cabinet runs on its battery clock (in a two-PC game both PCs
have the host's). The game uses the date: in a one-player game the order
of the opponents, and so of their stages, goes by the day of the month.
The log (`vf4ft.log`) says what the clock started at, and names the stage
and the two characters of each match by the game's own numbers
([design.md s77](docs/design.md#77-the-boards-clock-is-the-pcs-and-the-log-names-each-matchs-stage-2026-11-25)).

**Cards** keep a player's character, rank, record, items and colors, as a
cabinet's card did, and a card holds its player to its character: the
select screen picks the card's character and the player cannot move off
it. So no player has a card by default, and every character is free;
giving a player a card is a choice (for tournament-style play with a
fixed character). The launcher's Settings has a **Cards** tab: the cards in
`user/cards`, with each one's character, rank, record and games left.
Player 1 and Player 2 give the chosen card to a player (pressed again:
no card), Edit opens the card editor, New makes a ready card (Akira,
10th kyu, the ring name PLAYER, every item, 500 games) and opens it in
the editor, and Copy, Rename and Delete do what they say (Delete asks
first and moves the file to `cards/Deleted`). The **card editor** has a
Card tab (ring name, character, rank from 10th kyu to 10th dan and the
eleven titles above it, the second version of the character's moves A
and B, games left, items owned) and a tab for each of the character's two costumes
(four color parts with 19 colors each, hair and eye color, and the four
items: head, face, upper body and lower body; with the fighter shown, each has its own list of
the character's items, numbered from 1, and one the game leaves off with another's item is blank and
says why, and each item says what it is, for every character;
without the fighter, the game's item numbers, 1 to 199). Saving writes the card as the game's
own changes do, with its checks; Backspace or Y undoes the changes. A
card never used (the game's new card) becomes a ready card when it is
edited. The game's menu has a Cards tab too: each player's card, chosen
from the same list (None, the default, for no card) or a new one the game
makes, with the chosen card's character, rank, ring name, versus record,
games left and items beside it, swapped in between games (choosing the
other player's card swaps the two; a card the game is using leaves once
the game has written it). Its **Edit player 1's card** and **Edit player
2's card** open the same card editor in the menu (Esc or B goes back, and
asks Save, Don't save or Keep editing when something changed); the changes go onto
the card as the menu closes, and onto a card a game is using (from Start
to the end of the match) once the game lets go of it, keeping the game's own record and games left. Since
0.5.37 the editor is a **dressing room**: the card's fighter stands
beside the rows on the game's plain stage, wearing what the card says,
and follows each change before it is saved. Drag the fighter to turn it
(or A and D, or a gamepad's right stick), come nearer with the wheel (W
and S, the triggers), look higher and lower with R and F, and reset with
X or a right click. Your game is kept while the editor is open and goes
on where it was when it closes. Only the game can draw a fighter, so the
launcher's Edit starts the game without a window, and the game sends its
pictures of the fighter into a box of the launcher's own editor; the box
says "Loading the dressing room" for the few seconds the game takes to
start, and the rows work meanwhile (where a Linux launcher plays the
Windows game through Steam, the editor has its rows without the fighter). A two-PC game
shows the rows without the fighter. On a cabinet the ring name was set
on VF.NET, and the titles above 10th dan and the choice of moves A and B
came from it; here the editor sets them, and on the Move A and Move B
rows the fighter plays the move chosen (after 0.5.41). A title set this way is shown
by the game and never changes: without its network the game does not
move a card's rank into the titles.

**Test mode,** the operator's: Test (F2) opens the game's test menu (its
own test program, `test.bin`, as the cabinet's BIOS starts it). Service
(F3) moves down the menu and Test chooses; screens such as the input test
end with Service and Test together. EXIT starts the game again, from power
on, keeping what the cabinet keeps: the game assignments and book keeping
(`backup.bin`) and the cards. Free play and coins are not in the game's
test menu (they are the BIOS's): they are the `coins` setting below.
The test menu's NETWORK row (Game Assignments) holds through EXIT, until
the game is next opened or restarted from its menu: those put the
`network` setting back in. Test
and Service can be moved to other keys or pad buttons like any control;
with only a gamepad, the menu's Operator test menu does the same.

**Your own music.** Make a folder `music` in the player's folder (`user/music`
beside the program) and put sound files in it, named after the tune each one
replaces:

- `stage1` to `stage24`: a stage's tune (`stage05` is read too);
- `playerselect`: the character select screen's;
- `nameentry`, `ending`, `attract`: the name entry's, the ending's and the
  attract sequence's (which only sounds with the game's attract sound on).

Each as `.wav`, `.ogg` (Ogg Vorbis) or `.mp3`, of any sample rate, mono or
stereo: `stage23.mp3`, `playerselect.ogg`. A tune with a file plays your file,
from its start whenever the game starts that tune, over and over while the
game's would play, and fading where the game's fades. A tune without a file
is the game's own. Voices and effects are never touched. Which number a
stage has is said in `vf4ft.log` when its tune starts: a line like
`music: stage23: the game's own (no stage23.wav, .ogg or .mp3 ...)`, written
once the folder is there. How loud your files play is Custom music volume, on the
Sound tab of the launcher's Settings and of the game's menu, where a change
applies at once (`musicvolume` in `settings.txt`: 0 to 100, 40 at first; the
game's Volume applies on top). In
a two-PC game each PC plays its own.

**The player's folder,** `user/` beside the program (or `--user DIR`):

- `settings.txt`: what the launcher's Settings page writes, and the game
  reads when it starts. One "name = value" a line: `coins` (free play |
  arcade), `fullscreen` (auto | off | borderless | exclusive; auto is borderless on the Steam Deck and in
  Big Picture; older files say on for borderless; the launcher's window follows it, as a borderless one
  always), `screenmode` (auto | WIDTHxHEIGHT@HZ, as 1920x1080@60: the display mode Exclusive sets; auto is
  the desktop's own), `screenkept` (the screenmode kept when the game last asked, which it writes itself;
  none: it asks before keeping another), `stats` (off | numbers | graph: the frame rate display), `picture` (4:3 | 16:10 | 16:9 | 21:9 | stretch; the wide
  ones keep the cabinet's screen in the middle, unstretched, and draw what
  the camera sees past its sides; default 4:3, and 16:10 on a Steam
  Deck), `window` (maximized | auto | the window's height in pixels;
  default maximized; a file from before 0.5.21 that says auto, the default
  then, is read as maximized), `filter` (smooth | sharp),
  `renderer` (gpu | software), `gpu` (auto | a GPU's name, as the menu
  lists it), `display` (auto | a display's name), `scale` (1 to 4 times
  640 x 480; default 3, and 2 to 0.5.49),
  `sound` (on | off), `volume` (0 to 100; default 100), `musicvolume` (0
  to 100: your own music files, above; default 40), `cards` (on |
  off), `network` (off | on; default off: the game's own NETWORK setting,
  written into its settings record as it starts, so it skips its network
  check), `region` (japan | usa | export | korea | australia; default
  japan: the board's region, as the cabinet's BIOS gives it), `language`
  (japanese | english: the card and network messages and the goals as the
  game has them, or in this project's English; default japanese), `latency`
  (auto | on | off: a two-PC game's latency optimization; default auto),
  `pacing` (game | screen | off | interpolate: Frame pacing, above; default game.
  0.5.12's `pace = timer` is read as off), `limiter` (auto | off | 60 | 90 | 120 | 144 | 180 | 240: the
  Frame limiter, above; default auto), `vrr` (off | on: VRR, above;
  default off) and `handover` (auto | screen | internal: Picture handed
  over, on the Pipeline page above; default auto),
  `lighting` (gpu | cpu: which chip works out the lights with the GPU
  renderer; gpu takes that work off the processor; default gpu since
  0.5.24, and a file from before that says cpu, the default then, is read
  as gpu once:
  [design.md s67](docs/design.md#67-lighting-on-the-gpu-as-an-option-2026-11-24),
  [s79](docs/design.md#79-lighting-on-the-gpu-by-default-2026-11-25)),
  `frameskip` (off | half: half draws every second picture, 30 a second,
  while the game keeps its full speed, for a PC whose processor cannot
  keep up; each PC of a two-PC game chooses for itself; default off:
  [design.md s71](docs/design.md#71-a-slow-processor-less-work-on-the-machines-thread-and-frame-skip-2026-11-24)),
  `occlusion` (off | ssao: ssao darkens corners and the places where
  things meet a little, worked out of the picture's depth by the GPU
  renderer; default off:
  [design.md s73](docs/design.md#73-ambient-occlusion-out-of-the-depth-buffer-ssao-as-an-option-2026-11-24)),
  `upscaler` (off | dlss-quality | dlss-balanced | dlss-performance |
  fsr-quality | fsr-balanced | fsr-performance: the
  GPU renderer's 3D scene drawn at two thirds, 0.58 or half the size each
  way and brought up with NVIDIA's DLSS Super Resolution (an NVIDIA RTX
  graphics chip) or AMD's FSR (the Windows game, any chip), each with its
  maker's file, which the launcher fetches when you ask; default off:
  [design.md s122](docs/design.md#122-the-upscaler-as-a-setting-and-nvidias-file-fetched-by-the-launcher-2026-12-01)),
  `detail` (full | low: low leaves out a stage's audience and its
  falling leaves, for a slow processor; default full),
  `raytracing` (off | on: traces the light of the GPU
  renderer's picture with the GPU's ray tracing, through Vulkan or
  through DirectX 12, whichever the renderer draws through; an older
  file's vulkan or directx is read as on; default off:
  [design.md s74](docs/design.md#74-ray-traced-light-step-1-vulkan-2026-11-24),
  [s75](docs/design.md#75-ray-traced-light-through-directx-12-2026-11-24)),
  `rayquality` (low | medium | high: how much work ray tracing is: high
  traces every pixel of the picture, medium a quarter of them (half the
  internal resolution each way), filled in over the picture, low that
  with a quarter of the rays; default medium:
  [design.md s76](docs/design.md#76-ray-tracing-quality-2026-11-25)),
  `graphics` (vulkan | directx: what the GPU renderer draws through;
  directx is DirectX 12, the Windows game's alone, for a PC whose
  graphics driver gives trouble with Vulkan; the picture is the same;
  the native Linux game takes it as vulkan; default vulkan, and nothing
  chooses directx by itself:
  [design.md s103](docs/design.md#103-the-gpu-renderer-through-directx-12-the-players-choice-2026-11-27)),
  `profile` (the Profile row's name for the settings above, which the
  program writes; it only names them: to take a profile, choose it in
  Settings or in the menu),
  then the controls: `key1.punch =
  K` (`key1.test`, `key1.service` the operator's switches), `key2.*` for
  keyboard player 2, `pad1.*` and `pad2.*` for each player's gamepad (a
  `pad.*` line of 0.5.20 or before is both players'), with SDL's key
  and button names, several separated by commas, `-` for none;
  `pad1.controller` and `pad2.controller` (auto, or the gamepad the
  launcher's Settings gave that player). The file
  the launcher writes lists every name with its choices. A line the game
  does not know is skipped, with a message in `vf4ft.log`.
- `backup.bin`: the cabinet's battery-backed RAM and settings EEPROM,
  everything the board keeps with the power off, written every 10 seconds
  when it has changed and when the game ends.
- `cards/`: the card profiles, one file each (`NAME.card`, 128 bytes, the
  card as the cabinet's card unit holds it). `card1` and `card2` in
  `settings.txt` say which is each player's (`none` by default; the
  game's menu also offers a new `p1` or `p2`, made the first time that
  player saves to it). Cards the launcher deletes go to `cards/Deleted/`.
- `kofi-notice` and `refresh-notice`: the first start's Ko-fi notice and
  the screen refresh notice were shown (remove one to see it again).

**The GPU renderer** (`renderer = gpu`, the default) needs Vulkan: it is
used natively, and under Proton through Proton's own Vulkan. It draws on
the GPU chosen in the Pipeline page's GPU row. A chosen GPU that is not
there (an external one unplugged) or cannot draw is passed over for the
first in the row's list that works, and Auto (the default) takes the
first that works; the list is in Vulkan's order, which usually puts the
GPU your screen is on first. When no GPU works, the game shows the
software picture at 640 x 480, as in M3. `vf4ft.log` says which renderer
and GPU it used, and why.

In the Windows game the GPU renderer can draw through DirectX 12 in place
of Vulkan (`graphics = directx`, or Renderer: GPU (DirectX 12) in the
menu or the launcher; `--gpu direct3d12` for one run). It is the same
renderer with the same shaders in DirectX's language, and its picture is
Vulkan's to the pixel where it was compared. The game takes it as it
starts and keeps it for the run: the software picture is then shown
through DirectX 12 too. The graphics card is the one the GPU row names
where DirectX can be given it: Windows offers a program its
high-performance card and its low-power one, not a card by name, so on a
PC with two cards either can be had, and with three the middle one
cannot (Vulkan takes any). Under Proton the card is had by its name.
With GPU on Auto, or a card that cannot be had, Windows chooses (its
high-performance card), and the GPU row's note says so. If
DirectX 12 cannot start, the run draws through Vulkan and the menu says
so; the setting is kept. Vulkan is the default, and nothing but your
choice turns DirectX 12 on.

Options: `--fullscreen`, `--gpu direct3d12|vulkan`, `--frames N` (quit
after N vertical blanks), `--unpaced` (no waiting, for measuring),
`--real-boot` (the start-up at its real pace too, and shown: the screen
is black through it otherwise), `--image FILE`,
`--dimm FILE` (a decrypted image, or the disc's `VF41_S.BIN` with
`dimm.key` beside it), `--log FILE`, `--silent` (no sound chip: VF4debug's
mailbox model, as in M3), `--user DIR`, `--host [PORT]` and
`--join ADDRESS[:PORT]` (a game on two PCs, UDP port 29404 unless given)
with `--code CODE` (the joining PC: the six digits the host's game shows),
`--host-player N` (the host's player, 1 by default, or 2) and
`--delay N` (its input delay in vertical blanks, 2 by default), and
for tests `--net-lag MS[,JITTER[,LOSS]]` (in a two-PC game, each datagram
this PC sends goes MS ms later, give or take JITTER, and LOSS in 100 are
dropped), `--pace-ppm N` (the game's own timer N parts in a million fast),
`--sync-log FILE` (when each frame was handed over, which frame each
present showed, and how long each step of the window's turn waited;
[design.md s58](docs/design.md#58-the-games-pace-from-the-screens-refresh-2026-11-17)
and [s109](docs/design.md#109-the-screens-refresh-from-the-presents-the-screen-holds-not-from-every-present-2026-11-28))
and `--refresh-first HZ` (the screen's refresh is taken for HZ at first:
[design.md s63](docs/design.md#63-the-refreshs-period-taken-again-when-the-phase-keeps-starting-again-2026-11-17)),
`--hash-every N` (the machine's fingerprint in the log every N
vertical blanks), `--snapshot-at N FILE` (the whole machine at the end of
vertical blank N into FILE) and `--resume FILE` (the run goes on from
FILE, made by the same build; [design.md s48](docs/design.md#48-the-whole-machine-saved-and-resumed-in-another-process-2026-11-15);
neither with `--host` or `--join`), `--press LIST`
(buttons at given vertical blanks, as `6500:p1:start,6800:p1:p+g`),
`--art DIR` (no window: Steam's pictures from the attract sequence into
DIR, as Add to Steam makes them; [design.md s36](docs/design.md#36-steams-pictures-for-the-entry-from-the-players-own-build-2026-11-13)),
`--shot N FILE` (the picture at vertical blank N to a BMP file) and
`--keys LIST` (keys and virtual gamepad buttons one after another from a
vertical blank on, as `6400:Insert,Down,shot=menu.bmp,pad:back+start=40`, with
`shot=FILE` saving the window, menu included). `--driver-test` shows no
game: it hands the graphics driver every shader and pipeline the renderer
has, writes in `vf4ft.log` which ones the driver made, refused or crashed
on, and ends
([design.md s190](docs/design.md#190-the-driver-test-and-ambient-occlusion-made-when-it-is-asked-for-2026-12-19)).
Every 600
frames `vf4ft.log` (beside the program) records how long the machine took
per frame, on average and at most, how much audio is queued, how many
frames the game drew and how many of them were never shown, how many of
the presents waited (for the screen, as a rule), and what paces the game
(the screen's refresh or its own timer, and why). When the
window's thread has not gone on for two seconds (a picture that freezes),
the log says which step it is in, and again when it goes on
([design.md s83](docs/design.md#83-a-watch-on-the-windows-thread-2026-11-26)).
Sound plays from the warning screen on.

The shaders' SPIR-V is committed (`runtime/host/gpu_shaders.h`), so
building needs no shader compiler. After changing a shader in
`runtime/host/shaders/`, install glslc (`sudo pacman -S shaderc`) and
run `python3 tools/make_shaders.py`.

The `.hlsl` shaders there are DirectX's: `rt_light.hlsl` and
`rt_filter.hlsl` the DirectX 12 ray tracing's, and each `*.vert.hlsl`
and `*.frag.hlsl` the twin of the GPU renderer's shader it is named
after, for a Direct3D 12 device (change the two together). Their
DXIL is committed too (`runtime/host/dx_shaders.h`). To make it again
after changing one, the tool needs Microsoft's own build of its shader
compiler, dxc: from
https://github.com/microsoft/DirectXShaderCompiler/releases take the
`linux_dxc_*.tar.gz` of a release (v1.9.2609's
`linux_dxc_2026_09_28.x86_x64.tar.gz` was used), unpack it into a folder
of its own (`mkdir dxc && tar -xf linux_dxc_*.tar.gz -C dxc`), and run
`DXC="$PWD/dxc/bin/dxc" python3 tools/make_shaders.py` (the tool finds
the compiler's libraries in `lib/` beside `bin/`). Without `DXC` and
without a `dxc` in PATH the tool leaves `dx_shaders.h` as it is. A
distribution's own package of dxc may not do: CachyOS's (1.10.2605) failed
on every shader, and a build that does not sign its DXIL is refused by the
tool, since Windows would refuse the shader. `rt_light.hlsl` and
`rt_light.comp` are the same shader in two languages (and so the two
filters): change both.

## Running the game headless (development, M2)

`build/linux/vf4ft_headless` (built by step 4 above once `work/gen/` exists)
is the translated game on VF4debug's hardware models, with no window. It
runs on virtual time and is driven by VF4debug's controller scripts. It
needs the [VF4debug](https://github.com/djanice1980/VF4debug) checkout at
`../VF4debug` (only its `tools/gen_tables.py` is run, at build time) and the
decompilation checkout at `../vf4ft-decomp` (the program image, the DIMM
image and the routine tables). Other places: `cmake -S . -B build/linux
-DVF4DEBUG_DIR=<path> -DVF4_DECOMP=<path>`.

1. Boot to the attract loop: 9,000 frames, then where the game is. The
   closing lines also count what ran on the interpreter instead of the
   translation:

   ```bash
   build/linux/vf4ft_headless --frames 9000
   ```

2. Draw what it shows into PNG files (`view/f<frame>.png`, every 600th
   frame):

   ```bash
   build/linux/vf4ft_headless --frames 9000 --view view --view-every 600
   ```

3. Check that a run is VF4debug's run. The script's `hash` lines fingerprint
   all of main RAM and the registers; this builds VF4debug's own binary
   from its checkout (into `build/vf4debug-ref`, needs gcc with 32-bit
   support as in "Translating the game" step 3), runs both on the script,
   and prints `same` or the first frame where they differ. A script that
   boots and hashes every 100 frames to frame 9000, then a check:

   ```bash
   python3 -c "open('build/every100.txt','w').write('run 100\nhash\n' * 90)"
   ```

   ```bash
   python3 -I tools/compare_runs.py build/every100.txt
   ```

   VF4debug's `scripts/` (a CPU vs CPU match, a two-player intrude match)
   work the same way once `hash` lines are added after their commands.

`--interp` runs the same binary on VF4debug's interpreter instead of the
translation (for comparisons; slower). `--sound chip` runs the sound chip
and the game's driver instead of VF4debug's mailbox model (the default,
which the comparisons need), and `--wav FILE` writes what it plays:

```bash
build/linux/vf4ft_headless --frames 9000 --sound chip --wav build/attract.wav
```

`--help` lists the rest: they are VF4debug's options.

`meta/` holds the routine lists, global lists and FPU modes taken from the
decompilation (addresses and names only), for both programs. After the
decompilation changes, refresh it with
`python3 -I tools/sync_meta.py ../vf4ft-decomp` and translate again; the
build makes the runtime's tables (`tables.c`, `tables_test.c`) from it.

## Native Linux (without Proton)

The game and the launcher also build and run natively on Linux. This is a
supported release target (docs/design.md section 11), not only a development
target: the same runtime, built with the system's compiler and SDL3. The
release's `vf4ft-…-linux.zip` is the easy way ("Installing a release"
above); what follows builds the same from this repository.

Dependencies (install before building):

- Arch / CachyOS: `sudo pacman -S --needed cmake ninja clang sdl3 pkgconf python`
- Debian / Ubuntu: `sudo apt install cmake ninja-build clang libsdl3-dev pkg-config python3`
- Fedora: `sudo dnf install cmake ninja-build clang SDL3-devel pkgconf python3`

Build the launcher (no game data needed):

```bash
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux --target vf4ft-launcher
build/linux/vf4ft-launcher
```

Build the game from your own set (native target):

```bash
python3 -I tools/make_game.py --set ~/Games/naomi2 --out ~/Games/vf4ft --target linux
~/Games/vf4ft/vf4ft
```

Or rebuild an existing install:

```bash
python3 -I tools/make_game.py --update ~/Games/vf4ft
```

Notes:

- Vulkan is used natively, for the picture, ray tracing and DLSS
  (DirectX 12 and FSR are the Windows game's).
- The native release is a portable folder. After extracting a release zip,
  run `tools/install_linux_desktop.sh` (packaged in `builder/tools/`) to add a
  desktop entry pointing at the launcher.
- The native launcher has no Add to Steam: that button is the Windows
  release's.
- Lockstep tests need 32-bit support: `sudo pacman -S gcc lib32-glibc lib32-gcc-libs`
  on Arch (multilib enabled).

## License

MIT, for this project's own work: see [LICENSE](LICENSE). The game and
everything made from it belong to Sega.

Others' work in it:

- The fonts of the launcher and the game's menu, Noto Sans and Noto Sans
  Mono (cut down by `tools/make_fonts.py` into `runtime/ui/fonts.c`): SIL
  Open Font License 1.1, [runtime/ui/OFL.txt](runtime/ui/OFL.txt). The
  builder puts a copy in the game's folder as `Font license.txt`.
- [stb_truetype](runtime/ui/stb_truetype.h) 1.26, which draws them: public
  domain or MIT, as its own end says.
- SDL3, which the builder downloads and the Windows release carries as
  `SDL3.dll`: zlib license.
- [Monocypher](runtime/crypto/ORIGIN.md) 4.0.3, the cryptography of the
  two-PC game's join code: used under CC0 1.0, one of the two licenses its
  [LICENCE.md](runtime/crypto/LICENCE.md) offers (the other is BSD
  2-clause, whose notices are kept).
- [stb_vorbis](runtime/audio/ORIGIN.md) 1.25 and
  [dr_mp3](runtime/audio/ORIGIN.md), which read your own music's Ogg Vorbis
  and MP3 files: each public domain or an MIT license, as its own end says.
- Ko-fi's "Support me on Ko-fi" button
  ([runtime/ui/kofi_badge.png](runtime/ui/kofi_badge.png)), which Ko-fi
  gives creators to link to their page: it links to this project's.

## Support

If the recomp is useful to you, you can support its development:

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/P5P81EV1M0)

(In the game: the menu's Game tab, **Support on Ko-fi**.)
