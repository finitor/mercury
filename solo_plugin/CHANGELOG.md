# Changelog: Mercury plugin for Solo

These are the plugin's own versions. Solo shows the version of the Mercury it was built from instead.

## Unreleased

Built from upstream's 1.9.29 release (`43e752c6`).

It still loads in Solo 0.5.0 or later; the descriptions and the Mercury commit need a Solo newer than 0.17.0.

- Upstream's changes from 19 to 23 December: a session at 500 Hz keeps its control frames within 500 Hz, false frames are
  rejected more reliably, replies keep their slot after a partly heard round, and hang-ups and aborts have fixes.
  `docs/RELEASE-1.9.29.md` has the whole list, most of which 0.2.0 already had. Sessions still work with 1.9.28.
- Mercury describes itself and its 19 modes, for the bubble Solo shows when someone taps a mode's name or the
  protocol's: how each mode's signal is built, its code, where it sits on the ladders, and its figures. The OFDM modes'
  geometry comes from codec2's mode table; payloads, frame lengths and the measured thresholds from `docs/MODES.md`.
  A mode's description leaves out the protocol's own paragraphs, which only the protocol's description gives.
- The MDL manifest, `mercury_mdl.json`, is gone: Solo no longer reads one, and it described only three of the modes.
  `make install` deletes the copy an older bundle left in the plugin folder. `solo_abi/` is refreshed from Solo.
- Solo's About page and **Settings → Plugins** say which Mercury the plugin was built from, with its commit: "built from
  Mercury 1.9.29 43e752c6+". The `+` means this fork changes some of that code (README.md, "Changes to upstream's
  files"). `make check` fails if the commit isn't the one the fork is merged up to.
- `make web` builds a package for Solo on an iPhone: Mercury as WebAssembly, with no change to its source (README.md,
  "Build for Solo on an iPhone"). Experimental, as that part of Solo is.

Tested on macOS (Apple Silicon):

- `make check`, and a cross-build for Windows.
- Upstream's 84 unit tests, on the merged code.
- `solo-plugin-check`, with 20 of 20 frames in each of its three modes.
- Over simulated audio, sessions at 500, 2300 and 2750 Hz with 600 bytes each way and a hang-up, each side calling the
  other: between two Solo stations, with plugin 0.2.0 at the other end, and with unmodified standalone Mercury 1.9.28 and
  1.9.29. The 2300 Hz ones with 1.9.29 had a little noise, the others none.
- The descriptions, before the move to 1.9.29: in Solo's demo mode, all 19 modes and the protocol answer with every
  paragraph and figure, and an unknown mode is refused.
- `make web` from clean, and two sessions with its file in Solo on the iPhone simulator, with a Mac that has the plugin as a
  library: one called from each end, 1000 bytes one way and 600 back, all exact. An earlier build of the same Mercury had six
  such sessions on an iPhone 16 Pro (iOS 27.3.1), four with the phone locked, also all exact. Both over Solo's internet link,
  not a radio.

Not tested: sessions on Linux, Windows or an Intel Mac, broadcasts, the bubble itself on a page with a Mercury session,
and anything on the air.

## 0.2.0 (2026-12-22)

Built from upstream `mercuryv2` at `3a1b4471`, 236 commits after Mercury 1.9.28. Its sessions still work with 1.9.28,
and with nothing older. It loads in Solo 0.5.0 or later; what is new for Solo below needs 0.16.0.

- Upstream's changes from 14 to 19 December: payload compression, negotiated with the other station; a slower mode after
  a round that loses more than half; fixes around aborts, hang-ups and calls.
- Solo plots the constellation of each frame received in a session, the call and the short replies included. The MFSK
  modes have none. This reads out more of Mercury's modem code, and changes nothing it sends.
- Solo is told why a session ended, where the plugin can tell; each frame decoded in a session; each change of the mode
  data goes out in; and when a control frame or a call is coming in.
- Fixed: for an instant Solo saw a call come in that wasn't there, and dropped the one it was about to place.
- Fixed: a session could end in Solo without its reason, or show the wrong state while hanging up.
- Fixed: bytes counted as sent before the other station had acknowledged them.

Tested on macOS (Apple Silicon):

- `make check`, and a cross-build for Windows.
- `solo-plugin-check`, with 20 of 20 frames in each of its three modes.
- Over simulated audio without noise, 600 bytes each way and a hang-up: a session between two Solo stations, and
  sessions with an unmodified standalone Mercury 1.9.28, each calling the other.
- Upstream's tests of the FreeDV, PSK and control codecs.

Not tested: sessions on Linux, Windows or an Intel Mac, and anything on the air.

## 0.1.0 (2026-12-14)

Built from upstream `mercuryv2` at `2e808f03`, 111 commits after Mercury 1.9.28. Its sessions work with 1.9.28, and
with nothing older. Before this it was built from `910a1c4e`, just before 1.9.26, and connected to 1.9.25 and 1.9.26.

- Sessions at 500, 2300 and 2750 Hz, broadcasts, and calls while idle.
- Upstream's new modes: PSK3, the short control frame PSKC, and 64-QAM, which stays off as it does in Mercury.
- Solo shows it as MercuryV2, in the mode names too. Its ID is still `mercury`, so settings carry over.
- Windows, as DLLs built with MinGW-w64.
- `make` installs the plugin in the folder Solo searches.
- Builds without a Solo checkout: Solo's ABI headers are included.
- Fixed: a station that called was told it had connected to itself.
- Fixed: Solo crashed when it unloaded the plugin, because Mercury's session threads were still running.

Tested:

- `make check` on Linux (x86-64), macOS (Apple Silicon and Intel) and Windows Server 2022. It loads, starts, stops and
  unloads the plugin, but sends no audio.

And on macOS (Apple Silicon) only, over simulated audio without noise:

- `solo-plugin-check`, with 20 of 20 frames in each of its three modes.
- A session between two Solo hosts, with data both ways.
- Sessions with an unmodified standalone Mercury 1.9.28, each calling the other, with data both ways.
- The same with the plugin from the packed zip, with Solo calling.

Not tested: sessions on Linux, Windows or an Intel Mac, and anything on the air.
