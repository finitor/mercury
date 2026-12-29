# Mercury for Solo

A plugin that puts [Mercury](https://github.com/Rhizomatica/mercury) into [Solo](https://github.com/finitor/solo), the
HF modem runtime. It implements Solo's plugin ABI v1 (`solo_abi/solo/protocol_plugin.h` and `phy_plugin.h`).
Solo loads it at run time like its AX.25 and ARDOP plugins. To install and use it, see the [front page](../.github/README.md).

## What is in it

The bundle is a folder called `mercury` with three files:

| File | Source | What it does |
|---|---|---|
| `libmercury_protocol.so` | `mercury_protocol.c` | Mercury's whole engine (sessions, broadcasts, every mode) behind Solo's protocol interface |
| `libmercury_phy.so` | `mercury_phy.c` | Three of Mercury's modes (DATAC16, DATAC3, DATAC1) as plain waveforms |

On Windows the libraries are `mercury_protocol.dll` and `mercury_phy.dll`. On macOS they end in `.so` too, as Solo's own
plugins do.

| Solo | Mercury |
|---|---|
| A connected session | An ARQ session, as with `CONNECT` on standalone Mercury's control port |
| Called while watching | A call addressed to us. Mercury has already decoded it when Solo hands over the radio |
| CQ and group broadcasts | Mercury broadcast frames |
| Bandwidth limit on a call we place | `BW500` for a limit under 2300 Hz, else the `bandwidth_hz` option |
| Monitor and burst table | An entry when a session starts, and one for each frame decoded in it, with its mode, signal-to-noise ratio and constellation (none for the MFSK modes) |
| Why a session ended | Worked out by the plugin, since Mercury says only `DISCONNECTED`. Where it can't tell, it gives no reason |
| A signal coming in | A control frame or a call that Mercury's receivers have locked onto. Not data frames: Mercury doesn't show that lock |

Solo shows the plugin as MercuryV2, with Mercury's version number. The plugin's own version, `PLUGIN_VERSION` in
`Makefile`, names its releases. Its ID is `mercury`, which Solo's settings and
`--protocol` use, so don't change it.

The engine runs inside Solo with its TCP ports, sound card, PTT and user interface switched off: Solo does those jobs.
It keeps its state in globals, so a process can hold only one; a second is refused.

## Build

It needs a C compiler and GNU make. Solo's ABI headers are in `solo_abi/`, copied from `engine/solo/` in Solo (`main`,
after 0.17.0). To build against another Solo, give its checkout as `SOLO_DIR`, an absolute path or one relative to
`solo_plugin/`.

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

## Build for Solo on an iPhone

An iPhone app can't load a library it didn't come with, so there Solo takes Mercury as a file, `mercury.solomodem`: Mercury
and the plugin compiled to WebAssembly, which Solo runs in a hidden web page. Mercury's source is the same as in the other builds.
This is experimental, and only a Solo app built with `tools/build_ios.sh --web-modems` takes the file. Solo's
`docs/web-modem-packages.md` describes such files, and `docs/web-modems.md` how Solo runs them.

You need:

- [Emscripten](https://emscripten.org/docs/getting_started/downloads.html) on the `PATH` (`source emsdk_env.sh` does that).
  Tried with 7.0.5. It brings Node, which the build uses too.
- Python 3 and GNU make.
- A Solo checkout that has `tools/web-modem/`. The file is made with its `build.py`.

Then:

    make -C solo_plugin web SOLO_DIR=/path/to/solo -j4

This compiles into `solo_plugin/build-web`, apart from the other builds, joins the two licences into one file, and has
`build.py` link and pack it all. `build.py` also starts the result once in Node, to ask it for its name, version and modes, so a
Mercury that doesn't start fails here and not on the phone. The file is `solo_plugin/build-web/mercury.solomodem`, about 2.7 MB.
As with the other builds, run `make -C solo_plugin clean` first after a merge or a change to a `.h` file.

These are set in `Makefile`:

| Variable | Value | Why |
|---|---|---|
| `WEB_MEMORY_MB` | 384 | All the memory Mercury ever gets, since a build with threads can't ask for more later. 256 was too little for a session |
| `WEB_THREADS` | 16 | The most threads it can have at once. If Mercury comes to need more, raise it |
| `WEB_MUTEX` | One definition | Emscripten's C library lacks `PTHREAD_RECURSIVE_MUTEX_INITIALIZER`, which Mercury uses |
| `WEB_AUTHOR` | Who gives the file out | Solo shows it before it adds the modem. Give your own if you do: `make ... WEB_AUTHOR="Your name"` |

To use it, send the file to the iPhone, by AirDrop or a message, tap it in the Files app, and tap **Add**. Then switch MercuryV2
on under **Settings → Plugins**, save, and start the modem again.

Solo also shows where the source is: this fork, at the commit you built from. That is how people get the source, as the GPL
requires, so before you give the file to anyone, build it from a commit that is pushed, with nothing uncommitted.

## Test

    make -C solo_plugin check

builds the bundle and runs two tests:

- `test_events.c`: what the plugin tells Solo. A session's start names the other station first, whichever side called; its
  end has the right reason; each frame, the call and the short replies included, has its constellation.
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

## Bundle

    make -C solo_plugin bundle
    solo_plugin/make-bundle.sh macos-arm64

writes `mercury-solo-plugin-<version>-<platform>.zip` and its `.sha256` in `solo_plugin/build/dist`. The zip holds the
`mercury/` folder Solo expects: the libraries (stripped, and on macOS signed ad hoc), `README.txt`,
`NOTICE.txt` and the licences. The platform names are `linux-x86_64`, `macos-arm64`, `macos-x86_64` and
`windows-x86_64`; the last packs `build-w64`. `NOTICE.txt` names the commit the plugin was built from, which is how
people get its source as the GPL requires, so pack only what is committed and pushed.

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
5. Disable any new workflow of upstream's (see "Release").
6. Check that the changes below are still there and still needed. Then update the commit in `Makefile`
   (`UPSTREAM_COMMIT`, which Solo shows), and the commit and the compatibility table on the front page and in
   `CHANGELOG.md`. Clean, and run all the tests above.

## Changes to upstream's files

| File | Change | Why |
|---|---|---|
| `common/mercury_engine.c` | A TCP port of -1 is kept, where any invalid port used to become the default | The plugin asks for no TCP ports |
| `data_interfaces/tcp_interfaces.c` | `interfaces_init()` opens no listener for a negative port | Solo has its own ports, and Mercury's would clash with them or with a standalone Mercury |
| `data_interfaces/tcp_interfaces.c`, `.h` | `tnc_set_host_event_cb()` passes each control-port line (`CONNECTED`, `DISCONNECTED` and so on) to the program Mercury runs in | Upstream's `host/mercury_host.h` takes commands, but the lines a TCP client would read go nowhere |
| `modem/modem_backend.h`, `modem/modem.c`, `.h` | An optional `rx_symbols` for each codec, and `modem_get_rx_symbols()`: the constellation of the frame just decoded | Solo plots it, and nothing outside the modem code can reach it |
| `modem/modem_freedv.c`, `modem_psk.c`, `modem_ctl.c`, `modem/freedv/freedv_api.c`, `.h`, `modem/psk/mpsk.c`, `.h` | The same, for the FreeDV, PSK and control codecs | They only copy out what was received |
| `Makefile` | `solo-plugin` and `solo-plugin-clean` targets | Short for `make -C solo_plugin` |
| `.gitignore` | The plugin's build folders | Keeps them out of commits |

With ports of 0 or more and no callback set, Mercury behaves as it does upstream. To see the changes in full, with
Rhizomatica/mercury as the remote `upstream`:

    git diff upstream/mercuryv2...HEAD -- . ':!solo_plugin' ':!.github'

## Release

1. Raise `PLUGIN_VERSION` in `Makefile`, and head the changes in `CHANGELOG.md` with it, saying which Mercury versions
   it talks to. Check the same table on the front page.
2. Tag the commit `solo-plugin-v<version>` and push the tag. The `Solo plugin` workflow
   (`.github/workflows/solo-plugin.yml`) checks the tag against the version, builds and tests each platform, and makes
   a draft release with the four zips and `SHA256SUMS-<version>`.
3. Check the draft and publish it.

Tags carry the `solo-plugin-v` prefix so they never collide with upstream's `v1.9.28` style. The workflow also runs on
pull requests into `feat/solo-plugin`, and by hand from the Actions page, and keeps the zips with the run. It tests the
Windows DLL on Windows, and the others where they are built.

Upstream's own workflows are disabled in this fork, on its Actions page. They test, build and sign Mercury itself, and
one of them, `Signer image`, runs on any tag. A merge from upstream can bring in a new one, which starts out enabled: list
them with `gh workflow list --all` and disable all but `Solo plugin`.

## Licence

GPL-3.0-or-later, as Mercury (`../LICENSE`). The plugin contains the FreeDV modem (`../modem/freedv`, LGPL-2.1,
`../LICENSE-freedv`) and iniparser (`../common/iniparser`, MIT).
