# QuarterMuncher

A new emulator project for Capcom’s CPS-1 arcade hardware.

See the [maintainer workflow](docs/maintainer-workflow.md) for the source gate.

The [board reset diagnostic](docs/phase-1-diagnostic.md) runs with
`tools/check.sh` from a source checkout. It uses project-authored content.

Project-authored source, the diagnostic generator and its generated fixtures
are available under the [Apache License 2.0](LICENSE).

The only published prerelease is 0.1.0-preview.1, and it covers the
[authored interactive diagnostic](docs/interactive-diagnostic.md) only. The
source is at 0.1.0-preview.3, which is not released. The
[preview install guide](docs/preview-install.md) describes a package built
from this source.

With locally prepared owner media, the source also runs Final Fight (World,
set 1), the only commercial set. The supported route is coin, Start, fighter
selection, then movement and attack in the first section. The game's own music
and effects play. The level was measured against pinned MAME at matched frontend
gain and corrected by a retail-only gain. A scripted libretro harness checked
the route against reference pixels at declared checkpoints, and a long-play
probe holds the route for at least three emulated minutes with no fault. The
source at 0.1.0-preview.3 is not released, and this candidate is not published.
The automated RetroArch checks use synthetic key events in an emulated Linux
container; see [retail admission](docs/retail-admission.md).
