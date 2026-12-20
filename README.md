# exword-win-transfer

Transfer apps to a CASIO EX-word (DATAPLUS 5/6/7) directly from Windows —
no Linux or WSL required.

This is a Windows port of [libexword](https://github.com/brijohn/libexword)
(branch `2.0-dev`) with minimal changes, statically linked with libusb,
plus a GUI (`exword-gui.exe`) with a built-in driver-setup button
(libwdi, the core of Zadig) and drag-and-drop app installation.

Verified on an XD-A4800 (DATAPLUS 5), 2026-12-18 to 20: WinUSB
driver assignment from an unassigned state via the GUI button,
connect, authentication, app listing, transferring the included
HELLO app, and launching it on the device, all from Windows.

Unofficial fan tool. Not affiliated with CASIO. Use at your own risk.

日本語の手順は [README.txt](README.txt) を見てください。

## Quick start

1. **Driver (once):** Open `exword-gui.exe`, put the EX-word into
   Library → Communication waiting mode, connect USB, and click the
   **ドライバ設定 (driver setup)** button. Approve the admin prompt
   (はい / Yes) and click OK in the window that reopens elevated.
   "ドライバ設定が完了しました" means success; if WinUSB is already
   bound it says no setup is needed. No Zadig download required
   (Zadig remains a fallback: select CESG502, USB ID 07CF:6101,
   WinUSB, **Install Driver** — not "Install WCID Driver", which the
   EX-word does not support).
2. **First-time auth (once):** In the GUI, the setup dialog opens
   automatically when no auth data exists (or use the
   認証セットアップ button; `setup-auth.bat` does the same).
   ⚠️ This resets authentication and **deletes all installed add-on
   content** (built-in dictionaries are unaffected). It asks you to
   type `ERASE` before doing anything.
   Check the Library list on the device first: official CD-ROM
   add-on content is for one device per disc, and reinstalling
   may require the original CD-ROM and the same user name as
   before, so changing the user name may make it impossible to
   restore. Content a previous owner installed on a used device
   may likewise be unrestorable without the original CD-ROM or
   data card (data-card content is used by inserting the card).
   If you already use libexword on Linux, skip this and copy your
   existing `users.dat` into `data\` instead, and enter the user
   name you registered with (see the username note below).
3. **Check:** Click 接続確認 (connection check, read-only) in the GUI.
   Your installed app list should appear.
4. **Transfer:** Drag an app folder (folder name = 5-letter app ID,
   containing `diction.htm`) or an app ZIP onto the GUI window and
   click 転送 (transfer). Try the included `HELLO` folder first.
   The `.bat` launchers do the same from the console.

Each connection ends the EX-word's waiting mode, so re-enter
Library → Communication before every run.

**About the authentication user name:** it is the name you chose
when registering the device, and authentication uses it together
with `data\users.dat`. It is saved in `data\username.txt` (open it
in Notepad to check) and the GUI loads it at startup into the
認証ユーザー名 field. There is no way to look the registered name
up on the device afterwards, so do not lose `username.txt` and
`users.dat` — keeping a backup copy is recommended. If the name
does not match, authentication fails and transfers/deletions do
not happen (the app list may still display without authentication,
so a visible list does not guarantee transfers will work).
A name that authenticates successfully is saved to
`data\username.txt` automatically and loaded on the next launch
(a name that fails authentication is not saved).

Note: binding WinUSB may stop CASIO's official TextLoader from working
on that PC. To restore, use Device Manager → CESG502 → Update driver →
Browse → pick from list → the original CASIO driver.

## Files

- `exword-gui.exe` — GUI (recommended): driver setup, auth setup,
  connection check, drag-and-drop transfer of folders/ZIPs
- `exword.exe` — the tool (libexword, Windows build, static libusb)
- `setup-auth.bat` — first-time authentication setup
- `check-connection.bat` — read-only connection check
- `transfer-app.bat` — drag-and-drop app installer
- `exword-console.bat` — interactive console
- `HELLO/` — test app
- `data/` — your `users.dat` key and transfer staging area (keep safe)
- `source/` — patched libexword source and build script

## Building

`source/build-win.sh` cross-compiles with llvm-mingw and a static
libusb Windows build. See the script for details.

## License

GPL-2.0 (see [LICENSE](LICENSE)), following libexword.
libusb is LGPL-2.1 (`source/LGPL-2.1.txt`).
Driver setup embeds libwdi (LGPL-3.0, `source/libwdi/`), the core
library of Zadig. Zadig itself is not bundled.

EX-word and DATAPLUS are trademarks of CASIO COMPUTER CO., LTD.
This project is not affiliated with CASIO.
