# Mercury plugin for Solo

**This fork builds a plugin for [Solo](https://github.com/finitor/solo), the HF modem runtime. It is not a standalone
Mercury.** For Mercury itself (the modem, its apps and its installers), go to
[Rhizomatica/mercury](https://github.com/Rhizomatica/mercury).

[Mercury](https://github.com/Rhizomatica/mercury), by [Rhizomatica](https://www.rhizomatica.org/), is a software modem
that carries email, files and messages over HF radio. This plugin puts it into Solo, beside SoloEngine, ARDOP and
AX.25, where it shows as **MercuryV2**:

- **Sessions with one station**, for chat, files and any program that uses Solo's command and data ports. Mercury
  resends what is lost and changes speed to follow the path.
- **500, 2300 or 2750 Hz** of bandwidth.
- **CQ and group broadcasts** in Solo's Chat tab, and over Solo's KISS and REST interfaces.
- **Calls while idle.** Solo listens for Mercury beside its other protocols, and when a station calls you it hands
  Mercury the radio.

On the air it is Mercury: the plugin runs Mercury's own engine, built from the same code.

## Which Mercury it talks to

The plugin is built from upstream's 1.9.29 release (`43e752c6`).

| The other station runs | Does it connect? |
|---|---|
| This plugin, or Mercury 1.9.28 or 1.9.29 | Yes |
| Mercury 1.9.20 | Don't: the two connect, but the transfer fails |
| Any other version before 1.9.28 | No. Mercury 1.9.28 changed how stations connect |

Upstream's [1.9.28 release notes](../docs/RELEASE-1.9.28.md) explain why, and the
[1.9.29 ones](../docs/RELEASE-1.9.29.md) list what each version connects to. The plugin has been tested against
unmodified Mercury 1.9.28 and 1.9.29, each calling the other, over simulated audio. It hasn't been tested against one on
the air.

## About Mercury

Upstream's own README is still in this fork, unchanged, as [`README.md`](../README.md) at the top of the tree; GitHub
just shows this page in its place. It and upstream's [`docs/`](../docs/README.md) explain the modem itself:

- [`README.md`](../README.md): what Mercury is, who makes it and what it is for.
- [`docs/README.md`](../docs/README.md): the map of all its documentation.
- [`docs/MODES.md`](../docs/MODES.md): every mode, with its bandwidth, payload and measured sensitivity.
- [`docs/CAROUSEL-ARQ.md`](../docs/CAROUSEL-ARQ.md): how a session connects, resends and changes speed.
- [`docs/BROADCAST-WIRE-FORMAT.md`](../docs/BROADCAST-WIRE-FORMAT.md): broadcasts on the air.

Where those pages talk about `mercury.ini`, command-line options, sound cards, TCP ports, apps and installers, they
mean standalone Mercury, not this plugin: here Solo has the radio, the sound card and the ports.

## Install

1. Download the zip for your computer from [Releases](https://github.com/finitor/mercury/releases): `macos-arm64`
   (Apple Silicon), `macos-x86_64` (Intel Mac), `linux-x86_64` or `windows-x86_64`. Check it against the release's
   `SHA256SUMS`. The Mac zips are for macOS 15 or later. If there is no release yet,
   [build it](#build-it-yourself) instead.
2. Unzip it. You get a folder called `mercury`.
3. **macOS only:** a downloaded plugin is quarantined, and macOS won't let Solo load it until you clear that:

       xattr -dr com.apple.quarantine mercury

4. Move the `mercury` folder into Solo's plugin folder (make the folder if it isn't there). On Windows, stop Solo
   first.

   | System | Plugin folder |
   |---|---|
   | macOS | `~/Library/Application Support/solo/plugins/` |
   | Linux | `~/.local/share/solo/plugins/` (or `$XDG_DATA_HOME/solo/plugins/`) |
   | Windows | `%LOCALAPPDATA%\solo\plugins\` |

5. Restart Solo. MercuryV2 shows under **Settings → Plugins** and as a waveform in the **Chat** tab.

It needs Solo 0.5.0 or later (plugin ABI v1).

## Use

- **Talk to one station:** in the Chat tab, pick **MercuryV2** as the TX waveform and call the station.
- **Call CQ or chat in a group:** pick **MercuryV2** and send to the group.
- **Be called:** turn on **Auto-Accept**. Mercury listens whether or not it is your TX waveform.
- **From the command line:** Solo's `--protocol`, `--plugins` and `--disable-plugins` options know it as `mercury`.

It has one setting, in Solo's plugin options: `bandwidth_hz`, which is `500`, `2300` (the default) or `2750`.

## Limits

- **When you are called, Solo can't hold Mercury to a narrower bandwidth.** Set `bandwidth_hz` to `500` if you must
  stay within 500 Hz. Calls you place do follow Solo's bandwidth limit, and any limit under 2300 Hz gives a 500 Hz
  session.
- **A broadcast is one short frame**, about 120 bytes, sent in the DATAC3 mode.
- **No ping.**
- **No constellation for the MFSK modes.** Solo plots the points of every other frame it receives in a session, the call
  and the short replies included.
- **Mercury's optional extras are off**, and Solo has no settings for them: encryption, the gateway beacon, receive
  diversity, the noise blanker and 64-QAM.
- **One Mercury per running Solo.**

## Build it yourself

You need a C compiler and GNU make:

    make -C solo_plugin

That builds the plugin and copies it into your Solo plugin folder. To build and test it without installing:

    make -C solo_plugin check

Windows, packing a zip and what the tests cover are in [`solo_plugin/README.md`](../solo_plugin/README.md).

## This fork and upstream

What this fork adds lives in `solo_plugin/`, `.github/README.md` and `.github/workflows/solo-plugin.yml`. It also makes
small changes to some of upstream's files, so that Mercury can run inside another program without opening its TCP ports,
and so that the plugin can read a received frame's constellation. None changes what Mercury sends. They are [listed here](../solo_plugin/README.md#changes-to-upstreams-files). Everything else is upstream's, and the fork
follows [Rhizomatica/mercury](https://github.com/Rhizomatica/mercury) by merging its `mercuryv2` branch.

Report problems with the plugin, or with Mercury in Solo, here. Problems with Mercury itself belong upstream.

## Licence

GPL-3.0-or-later, the same as Mercury ([`LICENSE`](../LICENSE)), because the plugin contains Mercury's engine. If you
give someone a build, the GPL requires you to offer them its source too. Parts of Mercury carry their own licences: the
FreeDV modem (`modem/freedv`) is LGPL-2.1 ([`LICENSE-freedv`](../LICENSE-freedv)) and `common/iniparser` is MIT. Solo is
a separate program under its own licence, and loads the plugin at run time through its C plugin interface.
