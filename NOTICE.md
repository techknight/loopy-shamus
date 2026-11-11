# Notices and attribution

This port is licensed **GPL-2.0-or-later**; the full text is in `COPYING`.

Nothing from *Shamus* -- code, graphics, text, tables, music or sound -- is
in this repository, apart from two screenshots of the port running
(`docs/title.png`, `docs/gameplay.png`), shown to illustrate it. Every such
thing is extracted at build time from a cartridge image the user supplies
(see README.md).

*Shamus* was written by Tom Griner and published by HES under licence from
Synapse Software, 1983. VIC-20 is a trademark of Commodore; Loopy is a
trademark of Casio Computer Co., Ltd. This port is not affiliated with or
endorsed by any of them.

## Third-party code

| Path | Origin | Licence |
|---|---|---|
| `boot/`, `include/`, `tools/*.ld`, `tools/fixrom.py`, `platform/serial.c`, the SCI1 setup in `platform/lps/lps_port.h` | [Kasami's loopy-homebrew-template](https://github.com/kasamikona/loopy-homebrew-template), altered for this port | zlib (notice in `LICENSE-loopy-template.txt`); alterations GPL-2.0-or-later |
| the event-stream sequencer and sounding-note bitmaps in `platform/lps/lps_seq.*` and `platform/lps/lps_midi.*` | adapted from [LoopyDOOM](https://github.com/ThroatyMumbo/LoopyDOOM)'s `platform/i_music_loopy.c` | GPL-2.0-or-later |
| the splash's lettering in `platform/lp_splash_art.h` | [Home Video](https://ggbot.itch.io/home-video-font) and [Public Pixel](https://ggbot.itch.io/public-pixel-font) by GGBotNet, from the author's loopy-photo-cart's tables of them | CC0 1.0 |
| the Sticker Shock mark (`platform/lp_splash_art.h`) and badge (`docs/badge-event.svg`) | the author's Sticker Shock event (loopystickershock.com) | the author's own |

The Loopy backend (`platform/lp_*`), the build and capture scripts, the
splash (`platform/lp_splash.c`, `tools/lp_splash_gen.py`, `tools/version.py`)
and the sound library (`platform/lps/`) come from the author's other Loopy
ports and sound library, all GPL-2.0-or-later. Everything else is this
port's own work, GPL-2.0-or-later.

The cartridge image, the VIC-20 character ROM and the Casio Loopy BIOS are
proprietary and are never vendored or redistributed; the tools read your own
copies and verify them by hash. The emulators used for verification
(LoopyMSE, VICE) are separate projects with their own licences and are not
part of this repository. LoopyMSE was a source of facts about the Loopy's
hardware; none of its code is used here.
