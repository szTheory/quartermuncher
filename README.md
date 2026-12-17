# QuarterMuncher

A new emulator project for Capcom’s CPS-1 arcade hardware.

See the [maintainer workflow](docs/maintainer-workflow.md) for the source gate.

The [board reset diagnostic](docs/phase-1-diagnostic.md) runs with
`tools/check.sh` from a source checkout. It uses project-authored content.

Project-authored source, the diagnostic generator and its generated fixtures
are available under the [Apache License 2.0](LICENSE).

For the Linux x86-64 libretro prerelease, see the
[preview install guide](docs/preview-install.md). Its scope is the
[authored interactive diagnostic](docs/interactive-diagnostic.md).

With locally prepared owner media, the source also runs Final Fight (World,
set 1). Coin and Start reach character selection, where a fighter can be
highlighted and confirmed. About one second after the confirm the guest stops
and the screen goes blank, so there is no play past selection. There is no game
sound, and behavior is untested past 30 emulated seconds. The controls were
observed in an emulated Linux container with synthetic key events; see
[retail admission](docs/retail-admission.md).
