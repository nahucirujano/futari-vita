# Mushihimesama Futari for PlayStation Vita

<img width="3072" height="3842" alt="IMG\_20261206\_145857 - copia" src="https://github.com/user-attachments/assets/23d1907e-4cd3-4cfb-9daa-4c9400d22307" />

An unofficial PlayStation Vita port of iOS **Mushihimesama Futari** (Bug Princess 2, CAVE, version 1.0.4).

The port runs the original iOS game code on the Vita through a custom loader that recreates the parts of iOS the game needs. You can play in landscape (YOKO) with physical buttons and side wallpapers, or in portrait (TATE) with the touch screen, just like on the iPhone, or with buttons. It adds a XBox 360-style options menu with FRAME DELAY, separate highscores for every difficulty, mode, character and shot type, and an optional Unlock All.

> This project contains \*\*no game files\*\*. You need your own copy of the iOS game.

## Features

<p align="center">
  <img width="255" alt="shot\_026" src="https://github.com/user-attachments/assets/56f57400-3f8a-4b8a-ae91-17748adcaadd" />
  <img width="255" alt="shot\_014" src="https://github.com/user-attachments/assets/7ee62aca-cc48-4a46-aef9-900c9bad112f" />
  <img width="255" alt="shot\_001" src="https://github.com/user-attachments/assets/a796616c-3a1f-4bde-945b-abf2c0f0ea77" />
</p>

* **Full game:** Original, Maniac and Ultra, in All Stages and Score Attack, with the four iOS difficulties (Novice, Normal, Hard and Hell, the arcade difficulty), every stage and boss, and the Ultra True Last Boss.
* **60 FPS.** During gameplay the CPU runs at **444 MHz**, an official Vita clock speed (no overclocking plugin needed). Menus run at 333 MHz.
* **YOKO (landscape):**

  * Physical controls that move Reco and Palm at the arcade game's own speed for each ship type, with exact arcade values, including the slower focused movement.
  * Arcade Focused Shot timing: holding Shot switches to the focused shot / laser after 16 frames, as on the arcade board; a tap fires a normal burst.
  * The playfield is zoomed to fill the screen height during play.
  * **16 side wallpapers** (SELECT + R), plus a menu bezel.
* **TATE (portrait):** turn the Vita either way (SELECT + L) and play with the touch screen, as on the iPhone, or with buttons: the Vita's stick and d-pad turn with the screen, and a Bluetooth controller works held upright. With buttons, the arcade Focused Shot timing applies too. A portrait bezel is shown above and below the game.
* **Options menu** (press SELECT), styled after the Xbox 360 version's controller screen:

  * Assign Shot, Bomb, Rapid Shot, Auto Shot and Shot Change to any of × ○ □ △ L R.
  * **FRAME DELAY** (see below).
  * **UNLOCK ALL** (see below).
  * **HIGHSCORES** screen (see below).
* **The game's own slowdown is kept** (the iOS *Wait Control* option), as on the original.
* **Touch screen always works.** In YOKO and TATE, the on-screen touch icons hide while you use the buttons or a controller and come back when you touch the screen.
* **LiveArea manual:** 58 pages covering story, controls, ship types, items, modes and scoring.
* **Screenshots:** **L + R + SELECT** saves a PNG to `ux0:data/futari/shots/`.

### FRAME DELAY

How many frames pass between pressing a button and seeing the result, named like the Xbox 360 version's option:

|Setting|Delay|Notes|
|-|-|-|
|**3V (SLOW)**|3 frames|Default. Always smooth.|
|**2V (PCB)**|about 2 frames|The delay of the arcade board.|
|**1V (FAST)**|1 frame when possible|Each frame is shown as soon as it is ready. This only works when the frame is finished within one screen refresh; in heavy moments the port falls back to 2 frames until the game is light again, so 1V is "1 frame when possible, 2 when not".|

The change takes effect the next time the game starts.

### Highscores

<p align="center">
<img width="255" alt="shot\_009" src="https://github.com/user-attachments/assets/87af78ac-654e-4ab6-b295-c89ae4c11047" />
<img width="255" alt="shot\_000" src="https://github.com/user-attachments/assets/e4da031a-c378-4f57-b88e-e9d2ed05003d" />
<img width="255" alt="shot\_010" src="https://github.com/user-attachments/assets/831b7243-0965-4064-9448-bcff67055567" />
</p>

* Records are kept **separately for every difficulty, mode, character and shot type** (the iOS game keeps only one per mode): 48 for All Stages and 240 for Score Attack (one per stage). They are saved in `ux0:data/futari/records.dat`; deleting that file deletes only these records, not your unlocks or settings.
* **In game, HIGH shows the record of the combination you are playing**: the difficulty, mode, character and shot type of All Stages, or the stage too in Score Attack.
* The **HIGHSCORES** screen in the options menu shows the best All Stages score of each combination, Reco and Palm, Normal and Abnormal: **L / R** change the difficulty, **Left / Right** the mode. Each row shows the score, where the game ended and the date.
* **Only the first credit counts.** Since 1.03, continuing starts the score again from 0. A record keeps the score of your first credit and where that credit ended, so **ALL always means a one-credit clear (1CC)**. What you score after continuing is not recorded. When you update to 1.03, records made after a continue in earlier versions are removed once.
* Where the game ended uses the arcade ranking's notation: *Stage 1–5*, *S1 Boss … S5 Boss*, *S5 Boss2* and *S5 Boss3* (the first and last forms of the Ultra True Last Boss), and *ALL*.
* **△** resets the highscores of one difficulty or of all of them, after a confirmation.
* A score appears once the game saves it (at Game Over or after the ending), only when it beats the previous record.

### Unlock All

* **ON:** every mode and stage is open and you get 10 credits (FREE PLAY), from a new save too. No "unlocked" notices are shown.
* Your save data is **never changed** by this option: turn it **OFF** and your real progress comes back. A mode you really unlock while the option is ON is still saved.
* The change takes effect the next time the game starts.

## Controls

<p align="center">
  <img width="255" alt="shot\_002" src="https://github.com/user-attachments/assets/c506a275-7f0b-4d39-9d93-1a7693f470b9" />
  <img width="255" alt="shot\_003" src="https://github.com/user-attachments/assets/af44c791-c62c-4999-8bed-24132960de45" />
  <img width="255" alt="shot\_005" src="https://github.com/user-attachments/assets/41b4a5ae-b019-44d1-a2a9-849381a112b4" />
</p>

Default buttons. All of them except START and SELECT can be changed in the options menu.

|Button|In play|
|-|-|
|Left stick / D-pad|Move|
|×|Shot (hold: focused shot / laser)|
|○|Bomb|
|□|Rapid Shot (the arcade C button: tap for one shot, hold for automatic fire)|
|△|Auto Shot on / off (the iOS automatic fire)|
|R|Shot Change (the iOS shot / laser switch; with Auto Shot on)|
|START|Pause|
|SELECT|Options Menu|
|SELECT + R|Next wallpaper (1–16, OFF), YOKO only|
|SELECT + L|Screen: YOKO → TATE 1 → TATE 2|
|SELECT + △|TATE: turn the Vita's stick and d-pad with the screen, or not (see below)|
|L + R + SELECT|Screenshot|

|Screen|Buttons|
|-|-|
|Menus|Stick or d-pad: move the pointer; × touches where it points.|
|Pause|START or ○: Resume. ×: pointer on Quit.|
|"Quit Game?"|×: Yes. ○: No.|
|"Continue?"|START or ×: Yes. ○: No.|
|Stage results|×: next.|

* **TATE 1:** the Vita is turned right, with the d-pad on top. **TATE 2:** the Vita is turned left. Move the ship by dragging anywhere on the screen, or with buttons:

  * The Vita's own **left stick and d-pad are turned with the screen**: up moves your ship up on the screen. × ○ □ △ are not turned; assign them as you like in the options menu.
  * A **Bluetooth controller** added by a plugin as an extra controller (ds34vita, VitaControl, X1Vita...) is never turned, so it works as expected when held upright.
  * If your plugin merges the controller into the Vita's own buttons and your ship moves sideways when you push up, press **SELECT + △** once to stop turning the stick and d-pad (and again to turn them back). The choice is saved.
  * With buttons, holding Shot switches to the focused shot / laser after 16 frames, as in YOKO; with the touch screen it works as on the iPhone.

* **Auto Shot** starts **ON in TATE** (as on the iPhone) and **OFF in YOKO**.
* Settings are saved in `ux0:data/futari/` (`options.txt`, `orient.txt`, `bezel.txt`).

## Requirements

<img width="3072" height="2711" alt="IMG\_20261206\_150410" src="https://github.com/user-attachments/assets/8e048c1f-cb60-4bc5-866a-ff6e6c4a87ca" />

* A PlayStation Vita with HENkaku / h-encore / Ensō. Tested on PCH-2000 and PCH-1000, both on firmware 3.60 with Ensō.
* **kubridge v0.3.1 Hotfix** installed (`ur0:tai/kubridge.skprx` listed under `\*KERNEL` in `ur0:tai/config.txt`).
* **libshacccg.suprx** extracted to `ur0:data/` (required by vitaGL).
* Your own copy of **Mushihimesama Futari (Bug Princess 2) 1.0.4 for iOS** (`.ipa`). The game executable inside it must be decrypted.

  * Apps downloaded from the App Store are locked to the Apple account that bought them (FairPlay encryption), and that locked code cannot run on the Vita.
  * The port checks this on first launch and tells you if your copy is encrypted or a different version.

## Installation

<p align="center">
<img width="255" alt="IMG\_20261206\_150225" src="https://github.com/user-attachments/assets/3114f29e-6eb1-4db8-a47f-d789da6a5a8d" />
<img width="255" alt="IMG\_20261206\_145942" src="https://github.com/user-attachments/assets/207a416b-2f1c-472f-a1d9-9a75b370f227" />
<img width="255" alt="IMG\_20261206\_150248" src="https://github.com/user-attachments/assets/6b84c616-0641-42ad-b702-ffbd919aeecb" />
</p>

No PC tools are needed: the port prepares the game files by itself on the first launch.

1. **Extract the IPA.** It is a ZIP file: rename it to `.zip` if needed and extract it. Inside, open `Payload/mushi2AC.app/`.
2. **Copy the game data.** Copy the whole contents of `mushi2AC.app/` to `ux0:data/futari/app/` on your Vita (for example with VitaShell over USB or FTP).
3. **Install the VPK.** Install `MushihimesamaFutari.vpk` with VitaShell.
4. **Launch** Mushihimesama Futari from the LiveArea. On the first launch the port converts the game executable into `game.bin`. This takes a few seconds and only happens once.

The final layout on your memory card should be:

```
ux0:data/futari/
├── app/              (contents of mushi2AC.app, copied by you)
├── game.bin          (created on the first launch)
├── Documents/        (save data, created automatically)
├── records.dat       (highscores, created automatically)
├── options.txt       (created automatically)
└── log.txt           (created automatically)
```

If something goes wrong, the error is shown on screen and saved in `ux0:data/futari/log.txt`.

## Custom bezels (optional)

The bezels are included in the VPK. To use your own artwork, place a PNG with the same name in `ux0:data/futari/`; it takes priority over the built-in one.

* `bezel1.png` … `bezel16.png`: YOKO gameplay wallpapers. 960×544; the game covers x 276–683, leaving 276 px of artwork on each side.
* `bezel\_menu.png`: YOKO menus. 960×544, with 299 px of artwork on each side.
* `bezel\_vertical.png`: TATE. 544×960 (portrait). Only the top and bottom 72 px are shown.

## How the port works

<p align="center">
  <a href="https://www.youtube.com/watch?v=rMy\_lYMrJZc">
    <img width="640" alt="Watch Gameplay Video on YouTube" src="https://github.com/user-attachments/assets/ff0fe4c1-f09c-433c-b510-37332e9026a9" />
  </a>
  <br>
  <em>Click the image above to watch 60 FPS gameplay on YouTube</em>
</p>

Mushihimesama Futari for iOS is an ARMv7 program written in Objective-C, using OpenGL ES 1.1, OpenAL, AudioUnit and UIKit. The Vita has the same CPU architecture (32-bit ARMv7), so the original machine code runs natively. The port rebuilds the environment around it.

* **Loader.** On the first launch the port extracts the ARMv7 part of the iOS executable and converts it into a simple image (`game.bin`), with its relocations and the list of system functions it imports. The loader maps the image into executable memory through kubridge, applies the relocations and connects every import to a Vita implementation.
* **Objective-C runtime.** A small, thread-safe Objective-C runtime reads the game's own classes, methods and selectors and handles message sending, retain/release and autorelease pools.
* **iOS frameworks.** The parts of Foundation, UIKit, CoreGraphics, QuartzCore, AudioToolbox and StoreKit that the game uses are reimplemented in C.
* **Graphics.** The game's OpenGL ES 1.1 calls go through **vitaGL**. The game draws its 320×480 screen at native resolution into an offscreen buffer, which the port scales once to the Vita screen: zoomed in YOKO, rotated in TATE. The bezels, the pointer and the options menu are composed around and over it.
* **Physical controls.** The game was made for touch only. The port feeds the buttons into the game's own input functions, as the arcade A / B / C buttons, and moves the ship with the arcade speed of the current ship type.
* **Audio.** The music streams through a reimplemented AudioUnit and the sound effects go through OpenAL; both are mixed at 48 kHz in software on their own CPU core, costing well under 1 ms per frame.
* **Save data.** Saves are written atomically, with a backup copy, to `ux0:data/futari/Documents/`.

## Known limitations

* Online features (OpenFeint rankings and news) do not work: their servers no longer exist.
* The slowdowns of the original game are kept, as on iOS (Wait Control option).
* FRAME DELAY 1V cannot always hold 1 frame (see above).
* Taking a screenshot pauses the game for a second or two while the PNG is saved.

## Changelog

### 1.03

* **Highscores: only the first credit counts.** A record keeps the score and the end point of your first credit, so ALL means a one-credit clear. Records made after a continue in earlier versions are removed once.
* Removed a diagnostic button combination (L + R + △) that could freeze the game for several seconds if pressed by accident.
* README: kubridge v0.3.1 Hotfix by bythos14.

### 1.02

* **New: TATE with buttons.** In TATE, the Vita's own left stick and d-pad are now turned with the screen, so up moves your ship up. × ○ □ △ are not turned. With buttons, the arcade Focused Shot timing (16 frames) applies in TATE too.
* **New:** the touch icons also hide in TATE while you use buttons or a controller, and come back when you touch the screen.
* Bluetooth controllers that a plugin adds as an extra controller are never turned: hold them upright. If your plugin merges the controller into the Vita's own buttons and your ship moves sideways in TATE, press **SELECT + △** (the choice is saved in `options.txt`).

### 1.01

* The controls menu is now called Options (settings file `options.txt`; the `controls.txt` of 1.0 is converted automatically).
* Fixed: the game not resuming after sleep on some memory card setups (files the game had open are reopened when the Vita wakes up).

## Credits

* **Mushihimesama Futari / Bug Princess 2** © 2006, 2012 CAVE Interactive CO., LTD. All rights reserved. This is an unofficial, non-commercial fan project, not affiliated with or endorsed by CAVE.
* Game facts used in this port (Highscores notation, arcade speeds and timings) were checked against the arcade/Xbox 360 version 1.5, the *Mushihimesama Futari Official Guidebook* and [shmups.wiki](https://shmups.wiki/library/Mushihimesama_Futari).
* **VitaSDK** and the Vita homebrew community.
* **vitaGL** by Rinnegatamante.
* **kubridge v0.3.1 Hotfix** by bythos14.
* **stb\_image, stb\_truetype and stb\_image\_write** by Sean Barrett (public domain / MIT).
* **Fonts:** Liberation Sans Bold (SIL Open Font License) and IPAGothic (IPA Font License); license files are included in the VPK.
* **touchHLE**, used as a reference to compare the port's behaviour with the original game.
* Port by nahucirujano.

