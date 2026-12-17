# QuarterMuncher Linux preview

Use this package with Linux x86-64 RetroArch. It holds the core, its info
file and an authored diagnostic. It holds no game media.

## Check the download

Put the archive and its detached checksum in the same directory, then run:

```sh
sha256sum -c quartermuncher-linux-x86_64-preview.tar.gz.sha256
mkdir quartermuncher-preview
tar -xzf quartermuncher-linux-x86_64-preview.tar.gz -C quartermuncher-preview
cd quartermuncher-preview
sha256sum -c PAYLOAD.SHA256
```

`BUILD.txt` records the source revision, whether the source tree was clean,
and the compiler and RetroArch versions used to build and test the package.

## Install

Copy `quartermuncher_libretro.so` to RetroArch's Cores directory and
`quartermuncher_libretro.info` to Core Info. Both directories are listed in
RetroArch under Settings, Directory. See
[RetroArch's core installation guide](https://docs.libretro.com/guides/download-cores/)
for manual directory setup.

## Authored diagnostic

Load `quartermuncher-diagnostic.qmd` with the core, or launch it directly:

```sh
retroarch -L ./quartermuncher_libretro.so ./quartermuncher-diagnostic.qmd
```

Use RetroPad Select for coin, Start to begin, and Right to move the sprite.
The authored program makes a short cue on Start.

## Final Fight (World, set 1)

Only this exact set is accepted, as media you own, prepared on your machine.
You need the twelve loose runtime files, a C compiler and the source
revision named in `BUILD.txt`.

1. Check out [the source](https://github.com/szTheory/quartermuncher) at that
   revision: `git checkout REVISION`, using the value after `Source revision`
   in `BUILD.txt`.
2. From the checkout, prepare the set into private storage. Choose a new
   destination outside the checkout.

   ```sh
   rom_dir=/path/to/your/ffight
   private_dir=/path/to/private/storage
   tools/verify-ffight.sh --prepare "$private_dir/ffight.qmff" \
       "$rom_dir/ff_36.11f" "$rom_dir/ff_42.11h" "$rom_dir/ff_37.12f" \
       "$rom_dir/ffe_43.12h" "$rom_dir/ff-32m.8h" "$rom_dir/ff-5m.7a" \
       "$rom_dir/ff-7m.9a" "$rom_dir/ff-1m.3a" "$rom_dir/ff-3m.5a" \
       "$rom_dir/ff_09.12b" "$rom_dir/ff_18.11c" "$rom_dir/ff_19.12c"
   ```

3. Launch RetroArch with the prepared file, using the core from this package:

   ```sh
   retroarch -L ./quartermuncher_libretro.so "$private_dir/ffight.qmff"
   ```

RetroArch logs can contain host paths, so keep verbose logs private.

### What you should see

With cabinet controls released, expect the board's self-test screens, then
the warning notice from about 2 seconds and the story introduction from about
12 seconds. Its first complete page appears at about 16 seconds. The title
screen was not observed within the tested window.

The controls were observed in RetroArch 1.18.0 with its default keyboard
bindings, using synthetic key events in an emulated Linux container. No
physical keyboard or gamepad was used. Right Shift (RetroPad Select, coin)
and then Enter (Start) reached character selection, the Right arrow moved the
highlight and Z (RetroPad B, button 1) confirmed the fighter. With the coin
alone, selection was not reached. A scripted harness that drives the core
through the libretro interface also found that selection is not reached
without a coin or without Start. One highlight move and one fighter were
tried.

About one second after the confirm, the guest stops and the screen goes
blank. Character selection left alone times out into the same stop.

The core runs until you quit. Behavior is untested past 30 emulated seconds.
A guest fault stops the guest and is reported in the RetroArch log.

## What is not qualified

- Final Fight has no game sound. No sound hardware is emulated for it. The
  core delivers silent samples so that the frontend can pace itself. Pacing
  was measured in an emulated Linux container, not on a desktop.
- Play past character selection is unqualified.
- Save states are unsupported.
- ES-DE integration, physical Steam Deck play and other operating systems
  are unqualified.
- Sprites are drawn. They have been compared with reference pixels from the
  game only at the declared checkpoints up to character selection. Sprite
  priority, block sprites and vertical flip have tests with authored data
  only.
- Rowscroll, flip screen and stars are not drawn.
- Scroll3 is drawn and has authored tests. It has not been compared
  separately with reference pixels from the game.
- MULU, MULS, DIVU, DIVS, ABCD and NBCD are unimplemented and stop the
  guest. STOP works only in its supervisor form. Arithmetic shifts, EORI,
  NEG, LINK and other forms not seen in the tested window also stop it.

## Known differences from the reference

The acceptance check compares one declared story page, not every frame. The
counts below were measured on 0.1.0-preview.2, which did not draw sprites,
and have not been measured again. In a
native build compared with pinned MAME over 1789 frames, pixels differed on
350 frames, graphics RAM on 53 and work RAM on 1077. 68 frames showed a
picture that no reference frame showed, and 65 reference frames showed a
picture the core never showed. The causes are not known.

## How the package is tested

The Linux package gate runs RetroArch and a separate callback harness on the
extracted core to check input, pixels, audio, reset, reload and refusal with
the authored content. From the matching checkout,
`tools/qualify-preview.sh --authored ARCHIVE` repeats the frame comparison
and refusal controls on an existing archive without rebuilding the core.
[Retail admission](https://github.com/szTheory/quartermuncher/blob/main/docs/retail-admission.md)
describes the maintainer checks for the exact set.
