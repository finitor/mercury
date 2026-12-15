# Mercury for Solo

A plugin that puts [Mercury](https://github.com/Rhizomatica/mercury) into [Solo](https://github.com/finitor/solo), the
HF modem runtime. It implements Solo's plugin ABI v1 (`core/solo/protocol_plugin.h` and `core/solo/phy_plugin.h` in
Solo). Solo loads it at run time like its AX.25 and ARDOP plugins. To install and use it, see the
[front page](../.github/README.md).

## What is in it

The bundle is a folder called `mercury` with three files:

| File | Source | What it does |
|---|---|---|
| `libmercury_protocol.so` | `mercury_protocol.c` | Mercury's whole engine (sessions, broadcasts, every mode) behind Solo's protocol interface |
| `libmercury_phy.so` | `mercury_phy.c` | Three of Mercury's modes (DATAC16, DATAC3, DATAC1) as plain waveforms |
| `mercury_mdl.json` | `mercury_mdl.json` | The description of those three modes |

On Windows the libraries are `mercury_protocol.dll` and `mercury_phy.dll`. On macOS they end in `.so` too, as Solo's own
plugins do.

| Solo | Mercury |
|---|---|
| A connected session | An ARQ session, as with `CONNECT` on standalone Mercury's control port |
| Called while watching | A call addressed to us. Mercury has already decoded it when Solo hands over the radio |
| CQ and group broadcasts | Mercury broadcast frames |
| Bandwidth limit on a call we place | `BW500` for a limit under 2300 Hz, else the `bandwidth_hz` option |
| Monitor and burst table | An entry when a session starts. The plugin reports no single frames |

Solo shows the plugin as MercuryV2, with Mercury's version number. Its ID is `mercury`, which Solo's settings and
`--protocol` use, so don't change it.

The engine runs inside Solo with its TCP ports, sound card, PTT and user interface switched off: Solo does those jobs.
It keeps its state in globals, so a process can hold only one; a second is refused.

## Build

It needs a C compiler, GNU make and a Solo checkout (0.5.0 or later) for the two ABI headers. The Makefile looks for
Solo beside this repository; `SOLO_DIR` says where else it is, as an absolute path or one relative to `solo_plugin/`.

    make -C solo_plugin                               # build, and install for this user
    make -C solo_plugin bundle                        # build only
    make -C solo_plugin bundle SOLO_DIR=/path/to/solo

Plain `make` copies the bundle into the plugin folder Solo searches, replacing the one there; `PLUGIN_DIR` picks another
folder. The bundle itself is `solo_plugin/build/mercury`.

The Makefile doesn't notice changed headers. After a merge or a change to a `.h` file, run `make -C solo_plugin clean`
first.

For 64-bit Windows, use MinGW-w64. On Windows, the commands above work from a shell that has make and gcc. From another
system:

    make -C solo_plugin bundle OS=Windows_NT CC=x86_64-w64-mingw32-gcc

The bundle is then `solo_plugin/build-w64/mercury`. It needs only Windows' own DLLs.

## Test

    make -C solo_plugin check

builds the bundle and runs two tests:

- `test_events.c`: the event that tells Solo a session has started names the other station first, whichever side called.
- `test_unload.c`: loads the plugin as Solo does, starts and stops it twice and unloads it. No Mercury thread may
  outlive the stop, or Solo crashes when it unloads the plugin.

Neither sends any audio. Before relying on a change, also run:

- Solo's `solo-plugin-check` on `libmercury_phy.so`, which loops each of its modes back 20 times.
- Two `solo-host` processes joined by named pipes (`--audio-io pipe:IN,OUT`, `--plugin-dir`, `--plugins mercury`): a
  session with data both ways.
- One `solo-host` against a standalone Mercury of the version the plugin claims to talk to, each calling the other.
  Mercury's `-x fifo` reads and writes 32-bit integer samples at 8 kHz, and Solo's pipes carry 32-bit floats, so a small
  converter goes between them. Plugin to plugin proves only that the plugin agrees with itself.

What has been tested is in [`CHANGELOG.md`](CHANGELOG.md).

## Follow upstream

The plugin is pinned to the upstream commit named in [`CHANGELOG.md`](CHANGELOG.md) and on the front page. To move it:

1. Merge upstream's `mercuryv2` branch.
2. Bring the source lists in `Makefile` up to date. They repeat what upstream's own makefiles build, so a file upstream
   added shows up here as an undefined symbol when linking. Compiler flags for single files, such as those for
   `ldpc_simd_*.c`, must match `modem/freedv/Makefile`.
3. Compare the mode names in `mercury_protocol.c` (`mode_name_short`, `mercury_proto_list_modes`) with
   `docs/MODES.md`.
4. Look at `ARQ_CONNECT_MINOR` in `datalink_arq/arq_protocol.h` and at upstream's release notes: they decide which
   Mercury versions the plugin can connect to.
5. Check that the changes below are still there and still needed. Then clean, run all the tests above, and update the
   commit and the compatibility table on the front page and in `CHANGELOG.md`.

## Changes to upstream's files

| File | Change | Why |
|---|---|---|
| `common/mercury_engine.c` | A TCP port of -1 is kept, where any invalid port used to become the default | The plugin asks for no TCP ports |
| `data_interfaces/tcp_interfaces.c` | `interfaces_init()` opens no listener for a negative port | Solo has its own ports, and Mercury's would clash with them or with a standalone Mercury |
| `data_interfaces/tcp_interfaces.c`, `.h` | `tnc_set_host_event_cb()` passes each control-port line (`CONNECTED`, `DISCONNECTED` and so on) to the program Mercury runs in | Upstream's `host/mercury_host.h` takes commands, but the lines a TCP client would read go nowhere |
| `Makefile` | `solo-plugin` and `solo-plugin-clean` targets | Short for `make -C solo_plugin` |
| `.gitignore` | The plugin's build folders | Keeps them out of commits |

With ports of 0 or more and no callback set, Mercury behaves as it does upstream. To see the changes in full, with
Rhizomatica/mercury as the remote `upstream`:

    git diff upstream/mercuryv2...HEAD -- . ':!solo_plugin' ':!.github'

## Release

There are no releases yet, and nothing packs or publishes them. Until there is, a build is the `mercury` folder that
`make -C solo_plugin bundle` writes. If you give it to someone, add `LICENSE`, `LICENSE-freedv` and
`common/iniparser/LICENSE`, and say which commit of this fork it was built from, so that they can get the source.

## Licence

GPL-3.0-or-later, as Mercury (`../LICENSE`). The plugin contains the FreeDV modem (`../modem/freedv`, LGPL-2.1,
`../LICENSE-freedv`) and iniparser (`../common/iniparser`, MIT).
