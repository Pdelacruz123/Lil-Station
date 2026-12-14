<p align="center">
  <img src="docs/logo.png" width="128" height="128" alt="Lil Station logo">
</p>

<h1 align="center">Lil Station</h1>

<p align="center">
  <b>Listen to long lectures and talks in the background, with a live transcript, using almost no memory.</b>
</p>

<p align="center">
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/license-MIT-3DA639?logo=opensourceinitiative&logoColor=white"></a>
  <img alt="Platform: Windows 10 and 11" src="https://img.shields.io/badge/platform-Windows%2010%20%7C%2011-0078D4">
  <img alt="Status: early development" src="https://img.shields.io/badge/status-early%20development-orange">
  <img alt="100% local, no telemetry" src="https://img.shields.io/badge/100%25%20local-no%20telemetry-2ea44f">
  <img alt="RAM: about 2 MB idle" src="https://img.shields.io/badge/RAM-~2%20MB%20idle-6f42c1">
</p>

<p align="center">
  <img alt="C++17" src="https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white">
  <img alt="Win32 API" src="https://img.shields.io/badge/Win32-API-0078D4">
  <img alt="MSVC" src="https://img.shields.io/badge/MSVC-Visual%20Studio%202026-5C2D91">
  <a href="https://cmake.org"><img alt="CMake 3.28+" src="https://img.shields.io/badge/CMake-3.28%2B-064F8C?logo=cmake&logoColor=white"></a>
  <img alt="Media Foundation and WASAPI" src="https://img.shields.io/badge/audio-Media%20Foundation%20%2B%20WASAPI-0078D4">
</p>

<p align="center">
  <a href="https://github.com/ggml-org/whisper.cpp"><img alt="whisper.cpp v1.9.6" src="https://img.shields.io/badge/whisper.cpp-v1.9.6-333333"></a>
  <a href="https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3"><img alt="NVIDIA Parakeet TDT 0.6B v3" src="https://img.shields.io/badge/NVIDIA-Parakeet%20TDT%200.6B%20v3-76B900?logo=nvidia&logoColor=white"></a>
  <a href="https://huggingface.co/ggml-org/parakeet-GGUF"><img alt="Model on Hugging Face" src="https://img.shields.io/badge/model-Hugging%20Face-FFD21E?logo=huggingface&logoColor=black"></a>
  <a href="https://github.com/yt-dlp/yt-dlp"><img alt="yt-dlp" src="https://img.shields.io/badge/downloads-yt--dlp-red"></a>
  <a href="https://deno.com"><img alt="Deno" src="https://img.shields.io/badge/Deno-runtime-000000?logo=deno&logoColor=white"></a>
</p>

<p align="center">
  <a href="#features">Features</a> ·
  <a href="#requirements">Requirements</a> ·
  <a href="#privacy">Privacy</a> ·
  <a href="#default-hotkeys">Hotkeys</a> ·
  <a href="#building-from-source">Build</a> ·
  <a href="#contributing">Contributing</a>
</p>

---

Lil Station is a tiny, open-source Windows app that runs 100% on your PC. Paste a link (YouTube or any other site [yt-dlp](https://github.com/yt-dlp/yt-dlp) supports) and it downloads **only the audio**. Then it plays it in the background with global hotkeys and builds a **timestamped transcript** you can follow along with or click to jump around. It also works offline with audio files you already have.

It was made for one situation: you want to listen to a 2-hour class, but your PC is busy with something heavy (a game, a render, a compile, a VM) and a browser tab with a video is too much. Lil Station uses about **2 MB of RAM** while idle and **~6 MB while playing**.

> **Status: early development.** There is no release yet; you can build it from source (see below). The interface is in Spanish for now. An English UI is one of the contributions we'd love to have (see [Contributing](#contributing)).
---

## Features

- **Audio only, in the original language.** Downloads the smallest audio track of the video's original language. It never picks an auto-dubbed track. A one-hour lecture is ~22 MB in *Voice* quality.
- **Its own lightweight player.** Media Foundation decodes the audio and WASAPI plays it, both built into Windows. No ffmpeg, no VLC, no browser engine.
- **Speed without chipmunks.** 0.5×, 1×, 1.5× and 2× with the pitch preserved (WSOLA time-stretching).
- **Global hotkeys** that work while another app has focus.
- **Local transcription** with NVIDIA's [Parakeet TDT 0.6B v3](https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3) through [whisper.cpp](https://github.com/ggml-org/whisper.cpp):
  - It runs in a separate process at low priority with EcoQoS, so it never stutters the audio or fights your other programs.
  - It processes in ~30 s chunks, and the transcript fills in live while you listen.
  - It can be paused and resumed later, even after closing the app.
  - All its memory is released as soon as it finishes.
- **A transcript that follows the audio.** The current line is highlighted, and clicking any line jumps there. If you scroll away, it returns to the current line after 10 s.
- **Library** in a folder you choose. Each item is plain files: the audio, its `.srt` subtitles, a thumbnail and a small `.ini`.
- **Six visual styles with editable colors**, with a live preview. A style's factory colors are never overwritten: editing them creates a separate custom version.
- **Nothing to install.**
  - The C++ runtime is linked statically.
  - yt-dlp, Deno and the speech model are only downloaded the first time they're needed, after asking you.
  - They come from their official sources, and their SHA-256 is verified.

## Requirements

### To play audio

- **Windows 10 version 1803 or newer, or Windows 11, 64-bit.**
  - Lil Station uses `curl.exe` and `tar.exe`, which Windows includes since 1803, to download its tools.
  - It decodes audio with Media Foundation and plays it with WASAPI, both part of Windows. Nothing else needs to be installed, not even the Visual C++ Redistributable.
- **"N" editions of Windows** (sold in Europe and Korea) don't include Media Foundation. You have to install the **Media Feature Pack** from *Settings > Apps > Optional features*. If it's missing, Lil Station tells you when it starts.
- **Formats:** `.m4a`, `.mp4`, `.mp3` and `.wav`.

### To download from links

The first time you paste a link, Lil Station asks before downloading two free tools from their official releases on github.com:

- **yt-dlp** (~23 MB) downloads the audio.
- **Deno** (~42 MB download, ~97 MB on disk) is what yt-dlp needs to read YouTube. If you already have Deno 2.3 or newer in your `PATH`, that one is used instead.

What else to know:

- **Disk space** for the audio: ~22 MB per hour in *Voice* quality (the default) or ~58 MB per hour in *Normal*.
- **Proxies:** downloads use `curl`, which doesn't follow the Windows proxy settings. Behind a corporate or school proxy, set the `HTTPS_PROXY` environment variable. If github.com is blocked, the tools can't be installed.
- **RAM:** while yt-dlp looks up a link (a few seconds), it and Deno use around 350 MB together. Then they close.

### To transcribe

- **A CPU with AVX2:** Intel since 2013 (Haswell) or AMD since 2015. On older CPUs everything else works, but transcription isn't available. The app checks this before trying.
- **The speech model:** ~638 MB, downloaded once from huggingface.co after asking you, and stored on disk.
- **RAM:** about 850 MB while it transcribes. It runs in its own process, which ends when it finishes, and all that memory is released.
- **CPU:**
  - By default it uses 2 threads at low priority, so other programs come first. On an 8-core PC that's about a quarter of the CPU, and it transcribes about 3 times faster than real time.
  - On 2–4 core PCs you can lower it to 1 thread with `[Transcripcion] Hilos=1` in `config.ini`.

### Good to know

- **SmartScreen and antivirus:**
  - `LilStation.exe` isn't digitally signed yet, so Windows may show a warning the first time you run it.
  - Some antivirus programs also flag `yt-dlp.exe`, because it is packaged with PyInstaller.
- **Hotkeys:** some Intel graphics drivers use `Ctrl` + `Alt` + arrows to rotate the screen. If a combination is taken, Lil Station tells you and leaves it alone.

## Privacy

Lil Station has **no accounts, no telemetry, no analytics, no crash reports and no server of its own**. Your audio, transcripts and settings never leave your PC, and transcription runs entirely on your CPU.

It only connects to the internet in these cases, and never in the background while you just listen:

| Connects to | When | Why |
|---|---|---|
| The site of each link you paste (YouTube, etc.) | When you add the link | yt-dlp downloads the audio. The site sees a normal visit from your IP, as it would in a browser. |
| github.com | The first time you paste a link, after you accept | Downloads yt-dlp and Deno. |
| github.com | At most once a day, when you add a link, and again if a download fails | yt-dlp checks for a new version (sites change often and old versions stop working). |
| huggingface.co | The first time you transcribe, after you accept | Downloads the speech model. |

If you only play files you already have, Lil Station never connects to anything.

**Everything downloaded is checked:**

- Downloads are HTTPS only, and redirects to plain HTTP are refused.
- yt-dlp and Deno are checked against the SHA-256 published in their own release.
- The model comes from a fixed revision of the Hugging Face repository, and its SHA-256 is written in Lil Station's code.

**Where your data lives:**

| Folder | What's inside |
|---|---|
| `Music\Lil Station` (you can choose another) | Your library: the audio, `.srt` transcripts, thumbnails and a small `.ini` per item |
| `%APPDATA%\Lil Station` | `config.ini` with your settings |
| `%LOCALAPPDATA%\Lil Station\bin` | yt-dlp and Deno |
| `%LOCALAPPDATA%\Lil Station\models` | The speech model |

To remove Lil Station completely, delete those folders and the app's own folder. It has no installer and creates no registry entries of its own.

## Default hotkeys

| Action | Keys |
|---|---|
| Play / Pause | `Ctrl` + `Alt` + `Space` |
| Back / forward 10 s | `Ctrl` + `Alt` + `←` / `→` |
| Back / forward 60 s | `Ctrl` + `Alt` + `Shift` + `←` / `→` |
| Slower / faster | `Ctrl` + `Alt` + `↓` / `↑` |
| Previous / next in the list | `Ctrl` + `Alt` + `PgUp` / `PgDn` |

They can be changed in `%APPDATA%\Lil Station\config.ini`. If another app already uses a combination, Lil Station tells you instead of taking it over.

## Building from source

You need:

- **Visual Studio 2026** (Community is fine), with the *Desktop development with C++* workload.
- **CMake 3.28+**. The copy bundled with Visual Studio works.

```powershell
git clone https://github.com/Pdelacruz123/Lil-Station.git
cd Lil-Station
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
```

The first configure downloads whisper.cpp v1.9.6, pinned by its SHA-256. The result is two executables in `build\Release\`:

- `LilStation.exe`: the app (~600 KB).
- `lilstation-parakeet.exe`: the transcriber, which the app launches when needed (~2 MB).

Keep the two side by side.

## Contributing

Lil Station is a small project, and every bit of help counts.

**You don't need to write C++ to help:**

- **Try it on your PC and tell us what breaks.** We especially want reports from:
  - different Windows versions, including "N" editions and older Windows 10 builds;
  - other CPUs, and high-DPI or multi-monitor setups;
  - Bluetooth headphones and switching audio devices while something plays;
  - long playlists.
- **Report bugs or ideas** in [Issues](https://github.com/Pdelacruz123/Lil-Station/issues). Include your Windows version and what you were doing.
- **Translate the interface to English** (or help us prepare it for more languages).
- **Design:** icons, the logo at large sizes, new color styles.

**If you do write code, these are good places to start:**

- YouTube subtitles in json3 format plus a small parser.
- The local translation engine (Bergamot / Marian or CTranslate2 + Opus-MT; it must build with MSVC).
- The "Reading" transcript renderer.
- Keyboard accessibility for the hand-drawn buttons.

### Ground rules for code

These keep the app true to its purpose, so please read them before opening a pull request:

- **Low resource use is a feature, not a bonus.**
  - Idle and playing must stay around a few MB of RAM and ~0% CPU.
  - Audio is always processed in chunks, never loaded whole.
  - Heavy models are loaded only while they work.
- **Pure Win32 + C++17.**
  - No Qt, Electron, .NET, Python or UI frameworks.
  - No ffmpeg or mpv.
  - Use what Windows already ships (Media Foundation, WASAPI, WIC, GDI).
- **Everything local.** No cloud APIs, accounts or telemetry.
- **Safe by default.**
  - DLLs that aren't KnownDLLs are delay-loaded, and DLLs are only searched for in System32.
  - External programs get their arguments quoted properly.
  - Anything downloaded is verified by hash.
- **No new warnings** at `/W4`.
- **Verify APIs against the official documentation** (learn.microsoft.com, cmake.org) instead of guessing. If the docs don't cover it, test it with a small program and say so in the PR.

For a big change, open an issue first so we can agree on the approach.

## Credits and licenses

Lil Station is released under the [MIT License](LICENSE). It builds on:

- [whisper.cpp / ggml](https://github.com/ggml-org/whisper.cpp) (MIT). It is compiled into the transcriber.
- [NVIDIA Parakeet TDT 0.6B v3](https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3) (CC BY 4.0), in the [ggml-org GGUF conversion](https://huggingface.co/ggml-org/parakeet-GGUF). It is downloaded on first use, not bundled.
- [yt-dlp](https://github.com/yt-dlp/yt-dlp) (Unlicense; its Windows build is GPLv3+ as a whole) and [Deno](https://deno.com) (MIT). They are downloaded from their official releases, not bundled, and run as separate programs.

Full notices are in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

Please only download content you have the right to download, and respect each site's terms of service.
