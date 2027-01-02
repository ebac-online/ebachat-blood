# EBAChat in Blood

A native Mattermost client for Windows, Linux, macOS and Android, written in [Blood](https://github.com/anomalyco/blood) 0.0.27. It is a port of `ebac-messenger` (Rust + GPUI): the same server, the same data, the same look. It draws its own interface with Direct3D 12, Vulkan, Metal or OpenGL ES (`vendor/ui`).

The port matches the original's `main` as of `f5154e8` (24 December 2026), plus four merge requests that were still open then: !184, !201, !218 and !228.

## Download

| System | File |
|---|---|
| Windows 10 and 11 | [ebachat-blood-windows.exe](https://github.com/ebac-online/ebachat-blood/releases/latest/download/ebachat-blood-windows.exe) |
| macOS 13 and later, Apple Silicon and Intel | [ebachat-blood-mac.zip](https://github.com/ebac-online/ebachat-blood/releases/latest/download/ebachat-blood-mac.zip) |
| Linux, x86-64 | [ebachat-blood-linux](https://github.com/ebac-online/ebachat-blood/releases/latest/download/ebachat-blood-linux) |
| Android 8 and later, ARM64 | [ebachat-blood-android.apk](https://github.com/ebac-online/ebachat-blood/releases/latest/download/ebachat-blood-android.apk) |

What changed in each version is in [CHANGELOG.md](CHANGELOG.md) and on the [releases page](https://github.com/ebac-online/ebachat-blood/releases).

## Install

The client is a single file: the program itself on Windows and Linux, `EBAChat.app` on a Mac, an APK on a phone. Fonts, icons, translations, sounds, decoders and dictionaries are all inside, and nothing else is downloaded. `ebachat-blood --licenses` lists the third-party work in it and its licences.

It lives apart from the Rust client, with its own session, cache and shortcut ("EBAChat Blood"), so you sign in once more.

### Windows

The program has no Microsoft signature, so on the first start SmartScreen says "Windows protected your PC": click "More info", then "Run anyway". Keep it in a folder of your own rather than in `Program Files`, otherwise it can't update itself.

The cache is in `%LOCALAPPDATA%\ebachat-blood`.

A second copy with its own session, which leaves the shortcut and autostart alone and doesn't look for updates:

```powershell
$env:EBACHAT_SESSION = "$PWD\test-session.json"; .\ebachat-blood-windows.exe
```

### Linux

Put `ebachat-blood-linux` in a folder of your own, make it executable (`chmod +x ebachat-blood-linux`) and run it. It adds itself to the applications menu. It works on Wayland and X11, on x86-64 with glibc 2.35 or later (Ubuntu 22.04, Debian 12, Fedora 36). The session is in `~/.ebachat-blood.json`, the cache in `~/.cache/ebachat-blood`.

The system has to provide a Vulkan driver and the libraries that any GNOME or KDE has: GLib, GdkPixbuf, librsvg, Cairo, HarfBuzz, FreeType, Fontconfig, libcurl, xkbcommon, Wayland and XCB, and for sound libpulse-simple (PipeWire speaks it too) or ALSA. The tray icon on GNOME needs the AppIndicator extension.

### macOS

One `EBAChat.app` runs on both Apple Silicon and Intel, macOS 13 or later. Move it to Applications: it runs from Downloads too, but can't update itself there.

The app has no Apple signature, so the system stops the first start. Open System Settings → Privacy & Security and click "Open Anyway"; before macOS 15 a right click and "Open" is enough.

The session is in `~/.ebachat-blood.json`, the cache in `~/Library/Caches/ebachat-blood`. The red button hides the window, a click in the Dock brings it back, Cmd+Q quits.

Tried on an Intel Mac with macOS 13.7. Every build is also started and checked on Apple Silicon by GitHub (macOS 15).

### Android

`ebachat-blood-android.apk` (5.5 MB) installs from the file once you allow installs from that source; Play Protect may offer to scan an app it hasn't seen. It needs Android 8 or later and a 64-bit ARM processor. All its data is inside the app and goes away with it.

Messages arrive over the app's own connection, without Google's servers. While you are signed in, a silent "Connected to …" line stays in the notification shade. The connection survives swiping the app away and comes back after a reboot. Some phones (Xiaomi, Huawei) close background apps on their own: set EBAChat's battery use to "Unrestricted" there.

Touch replaces the mouse:

- a long press opens the menu of a message, channel or thread, or selects text;
- a swipe goes to the next file in the viewer, two fingers zoom pictures and PDFs;
- Back closes whatever is on top;
- in landscape the channel list stands beside the chat.

A phone has no separate windows, tray, autostart, shortcut hints or spell checker of ours (the keyboard does that).

Tried in an Android 16 emulator, not yet on a real phone.

## Updates

The client looks for a new release 15 seconds after it starts and then every six hours.

- **On a computer** it downloads the new version, puts it in place of its own file and shows a bar with "Restart". If it can't write to its folder, the bar offers a manual download.
- **On a phone** the bar says "Update". After the first time, on Android 12 or later, a new version installs by itself once the app has been off the screen for five minutes. Play Protect may ask about a file it doesn't know; if you refuse, the update waits for the button.

To check at once: Settings → Advanced → "Check for updates". To turn updates off, set `EBACHAT_UPDATE=off`.

Only files signed with the release key are installed. Each release has a `latest.txt` with the size and SHA-256 of every file and an Ed25519 signature; the public half of the key is built into the client (`app/chat/updates.blood`). The APK is also signed with its own key, which Android checks.

## What does what

| | Windows | Linux | macOS | Android |
|---|---|---|---|---|
| Frame on a video's card | FFmpeg, built in | FFmpeg, built in | FFmpeg, built in | MediaMetadataRetriever |
| Video and sound in the window | WebView2, part of Windows 11 | own player on the same FFmpeg | WebKit | VideoView, full screen |
| PDF | Windows.Data.Pdf | PDFium, built in | PDFKit | PdfRenderer |
| Spelling | Windows dictionaries | Hunspell with Russian, English, Portuguese and Spanish, built in | macOS dictionaries | on-screen keyboard |
| Token | Credential Manager | Secret Service, or the session file closed to other users | the session file closed to other users, as in the original | the session file inside the app, left out of backups |
| HTML files | WebView2 | shown as code, as in the original | WebKit | shown as code |
| System Console and Integrations | in the window, WebView2 | in the browser | in the window, WebKit | in the browser |

On Linux and macOS a video is read ahead (`app/native/unix/ahead.c`): the player asks for it in small pieces, and a trip to the server for each would stop the picture. The frames on cards and the Linux player understand H.264, HEVC, VP8 and VP9 in MP4, MOV, MKV and WebM. On Linux anything else opens in the system's player.

## Build

Everything is built on Windows (the Mac's client on a Mac too), with Blood 0.0.27, clang 16 or later, the Windows SDK and Python 3. In Git Bash:

```sh
. tools/env.sh                                  # puts Blood and clang on PATH
blood pkg fetch                                 # once: the package pinned in package.lock
blood check                                     # type check
blood test app/chat/composer.blood              # the tests of one file
blood build --dev eb.main -o .blood/app.exe     # a quick build
bash tools/release.sh windows                   # one file with everything: dist/ebachat-blood.exe
python tools/news-check.py                      # its badge and notifications against a server that drops the connection
```

A build made without `tools/release.sh` takes its files from `assets` in the current folder, so run it from the project's root. A release has them packed and appended to the program (`tools/pack.py`; `app/native/pack.c` reads them).

Build one system at a time: a new Blood build displaces the one that is running.

### Linux

It is built on Windows too. The headers and libraries come from a Docker image (Debian 12), which the first build makes.

```sh
bash tools/build-linux.sh --dev eb.main -o .blood/linux/ebachat-blood   # a quick build
bash tools/release.sh linux                                             # dist/ebachat-blood
bash tools/linux-check/run.sh                                           # checks the system layer in a container
```

To build on Linux itself, replace `tools/clang-linux.c` with a wrapper around `clang` that adds `pkg-config --cflags gio-unix-2.0 gdk-pixbuf-2.0 librsvg-2.0 cairo harfbuzz freetype2`, and name it in `BLOOD_CC`: a Blood package may not refer to folders outside itself.

### macOS

On a Mac with Blood, Xcode's command line tools, Python 3 and Docker (it makes the files for the checks, once) one command does everything, checks included:

```sh
blood pkg fetch                # once
bash tools/build-mac.sh        # .blood/mac/ebachat-mac/EBAChat.app
```

From Windows this takes two steps. There, all the Blood code is compiled for both processors and packed with the sources of the system layer:

```sh
bash tools/mac/check.sh        # type check of the system layer, without a Mac
bash tools/build-mac.sh        # dist/ebachat-mac.zip
```

On a Mac, unpack the archive and run `bash build.sh`. It needs only Xcode's command line tools, not Blood. The script builds `EBAChat.app`, checks it without showing a window or making a sound, and puts a report into `ebachat-report.zip`; see `README.txt` in the archive.

### Android

It takes about twenty seconds, without Gradle or third-party libraries. It needs the Android SDK (`ANDROID_HOME`: platform, build-tools, NDK) and the Java of Android Studio.

```sh
bash tools/release.sh android   # dist/ebachat-blood.apk
```

A local build is signed with this computer's debug key, so it can't be installed over a release. To use another key, set `EBACHAT_KEYSTORE` to its path and `EBACHAT_KEYSTORE_PASS` to its password.

### Third-party libraries

They are already built and kept in the repository: `app/native/film.lib`, `assets/linux`, `assets/spell`. `bash tools/libs.sh` downloads the sources of FFmpeg, Hunspell and PDFium and the dictionaries, checks their sums and builds them again. That is only needed for a newer version or after a change in `app/native/film.c`.

## Release

Describe what is new in `CHANGELOG.md` under a heading with the version, commit, and run

```sh
bash tools/publish.sh 0.3.0
```

It writes the version into the program, tags `v0.3.0` and pushes. On GitHub, `.github/workflows/build.yml` then

1. builds and checks the clients of all systems;
2. signs them (`tools/sign.sh`);
3. lets an older client update to the new one on Windows, Linux and macOS (`tools/update-check.sh`);
4. publishes the release, if all of that went well. Only a machine GitHub doesn't have free for the third step is not waited for; the run then carries a warning.

This takes about half an hour. Pushes to `main` and pull requests get the same build and checks without signing and publishing; what they built is among the run's artifacts.

The keys are secrets of the `release` environment, which only `v*` tags can use: `UPDATE_KEY` signs the list of updates, `ANDROID_KEYSTORE` with `ANDROID_KEYSTORE_PASS` signs the APK. Don't lose them: installed clients won't accept an update signed with other keys.

## Layout

| Folder | What is there |
|---|---|
| `app/gx` | the interface layer: GPUI-like styles, layout, text, input fields, drawing |
| `app/core` | the model, JSON, Markdown, caches, server events |
| `app/chat` | the screens, one file per module of the original (`src/chat/*.rs`) |
| `app/native` | window, network, video, WebView2, tray and notifications in C and C++; `linux`, `mac` and `android` are the same for the other systems, `unix` is what those share |
| `vendor/ui` | Blood's window and text engine, with changes marked `ebachat patch` |
| `assets` | fonts, icons, emoji, translations and dictionaries, from the original |

Deliberate shortcuts are marked `ponytail:` in the code, with their limits. The original's bugs found during the port are in [BUGS-ORIGINAL.md](BUGS-ORIGINAL.md).
