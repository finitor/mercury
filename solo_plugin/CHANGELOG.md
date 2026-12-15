# Changelog: Mercury plugin for Solo

These are the plugin's own versions. Solo shows the version of the Mercury it was built from instead.

## 0.1.0 (unreleased)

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
