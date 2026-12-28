# Working on the Solo plugin

This fork of Rhizomatica/mercury exists only to build Mercury as a plugin for Solo (finitor/solo). Upstream's README and
`docs/` describe standalone Mercury; they apply here only where the plugin runs the same code.

- Keep every change in `solo_plugin/` and `.github/`. The fork's front page is `.github/README.md`, which GitHub shows in
  place of upstream's README, and its workflow is `.github/workflows/solo-plugin.yml`. The rest of `.github/` is
  upstream's: don't edit it.
- The fork already changes some upstream files: see README.md, "Changes to upstream's files". Don't add to them, and
  don't move or undo them without asking the maintainer. A fix the plugin needs in upstream code belongs in a PR to
  Rhizomatica/mercury. If one must be carried here meanwhile, keep it small and add it to that list.
- Upstream's branch is `mercuryv2`, and the fork's is `feat/solo-plugin`. To follow upstream, see README.md, "Follow
  upstream". The commit the plugin is built from is in `Makefile` (`UPSTREAM_COMMIT`), on the front page and in
  CHANGELOG.md: change all three together.
- The protocol ID `mercury` and the mode IDs in `mercury_ids.h` are fixed: Solo's settings and its plugin registry
  (`docs/plugin-registry.md` in Solo) depend on them. The display name can change.
- Solo unloads the plugin with `dlclose()`, so every thread Mercury starts must be gone when `destroy` returns.
  `mercury_shutdown()` doesn't stop the session threads, so the plugin also calls `arq_shutdown()`.
- `make -C solo_plugin` installs into the user's Solo plugin folder. Use `bundle` or `check` to build without
  installing, and `clean` first after a merge, since changed headers aren't noticed.
- `solo_abi/solo/*.h` are copies of Solo's ABI headers (`engine/solo/` in finitor/solo). Refresh them when Solo's ABI
  changes, and say in CHANGELOG.md which Solo the plugin needs.
- `make check` sends no audio. For anything that touches sessions or the air, also do the session tests in README.md,
  "Test", and write in CHANGELOG.md only what was actually tested.
- Releases: see README.md, "Release". Tags are `solo-plugin-v<version>`.
- Write docs for someone who has only this repository: no paths, hostnames or notes about one person's machine.
