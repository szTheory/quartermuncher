# QuarterMuncher

A new emulator project for Capcom’s CPS-1 arcade hardware.

See the [maintainer workflow](docs/maintainer-workflow.md) for the source gate.

The [board reset diagnostic](docs/phase-1-diagnostic.md) runs with
`tools/check.sh` from a source checkout. It uses project-authored content.

Project-authored source, the diagnostic generator and its generated fixtures
are available under the [Apache License 2.0](LICENSE).

The published prereleases are listed on the
[releases page](https://github.com/szTheory/quartermuncher/releases). The
[preview install guide](docs/preview-install.md) covers direct RetroArch use and
the Steam Deck route. The
[authored interactive diagnostic](docs/interactive-diagnostic.md) needs no game
files.

Source version: 0.1.0-preview.5 <!-- x-release-please-version -->

With locally prepared owner media, the source also runs Final Fight (World,
set 1), the only commercial set. The supported route is coin, Start, fighter
selection, then movement and attack in the first section. The game's own music
and effects play. The level was measured against pinned MAME at matched frontend
gain. A scripted libretro harness checked
the route against reference pixels at declared checkpoints, and a long-play
probe holds the route for at least three emulated minutes with no fault.
The automated RetroArch checks use synthetic key events in an emulated Linux
container; see [retail admission](docs/retail-admission.md).

The QuarterMuncher ES-DE entry is verified only by an owner session on the exact
release archive. The release notes record that session with the archive
SHA-256. If they record none for your archive, treat the entry as unverified.
Earlier Deck play used the separate CPS-1 route.
