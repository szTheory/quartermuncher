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
package_dir=$(pwd)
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
cd "$package_dir"
retroarch -L ./quartermuncher_libretro.so ./quartermuncher-diagnostic.qmd
```

Use RetroPad Select for coin, Start to begin, and Right to move the sprite.
The authored program makes a short cue on Start.

## Final Fight (World, set 1)

Only this exact set is accepted, as media you own, prepared on your machine.
You need the twelve loose runtime files, a C compiler and the source
revision named in `BUILD.txt`.

1. Set the two paths you edit: the directory with your twelve files, and a
   private directory outside the package.

   ```sh
   rom_dir=/path/to/your/ffight
   private_dir=/path/to/private/storage
   ```

2. Get [the source](https://github.com/szTheory/quartermuncher) at the revision
   named in `BUILD.txt`, in a new directory beside the package.

   ```sh
   cd "$package_dir"
   git clone https://github.com/szTheory/quartermuncher ../quartermuncher-source
   cd ../quartermuncher-source
   git checkout "$(sed -n 's/^Source revision //p' "$package_dir/BUILD.txt")"
   ```

3. From the checkout, prepare the set into private storage. The destination
   file must be new.

   ```sh
   mkdir -p "$private_dir"
   tools/verify-ffight.sh --prepare "$private_dir/ffight.qmff" \
       "$rom_dir/ff_36.11f" "$rom_dir/ff_42.11h" "$rom_dir/ff_37.12f" \
       "$rom_dir/ffe_43.12h" "$rom_dir/ff-32m.8h" "$rom_dir/ff-5m.7a" \
       "$rom_dir/ff-7m.9a" "$rom_dir/ff-1m.3a" "$rom_dir/ff-3m.5a" \
       "$rom_dir/ff_09.12b" "$rom_dir/ff_18.11c" "$rom_dir/ff_19.12c"
   ```

4. Launch RetroArch with the prepared file, using the core from this package:

   ```sh
   cd "$package_dir"
   retroarch -L ./quartermuncher_libretro.so "$private_dir/ffight.qmff"
   ```

5. To start again after quitting, run the same launch:

   ```sh
   cd "$package_dir"
   retroarch -L ./quartermuncher_libretro.so "$private_dir/ffight.qmff"
   ```

6. If your RetroArch settings or key bindings are changed, launch with a new
   empty configuration file, which uses the default settings:

   ```sh
   cd "$package_dir"
   config=$(mktemp "$private_dir/retroarch.XXXXXX")
   retroarch --config "$config" -L ./quartermuncher_libretro.so \
       "$private_dir/ffight.qmff"
   ```

RetroArch logs can contain host paths, so keep verbose logs private.

### What you should see

With cabinet controls released, expect the board's self-test screens, then
the warning notice from about 2 seconds and the story introduction from about
12 seconds. Its first complete page appears at about 16 seconds. The title
screen was not observed within the tested window.

A scripted harness that drives the core through the libretro interface
checked coin, Start, fighter selection, then movement and attack in the first
section against reference pixels at declared checkpoints, with no guest stop
within 30 emulated seconds. Releasing the attack press lost the attack
checkpoint, and releasing the walk lost the walked one. One fighter and one
highlight move were tried.

The keys are RetroArch's default keyboard bindings: Right Shift (RetroPad
Select, coin), Enter (Start), the arrows, and Z (RetroPad B, button 1). In
RetroArch 1.18.0 in an emulated Linux container, synthetic key events sent a
coin, Start, a direction and button 1, then held Right and pressed button 1
again. Leaving out the coin or Start gave a different screen, and no guest
stop was logged. Key timing there is not frame exact, so that run does not
show that the direction or button 1 took effect. With the Phase 21 build, a
direction and button 1 were observed to move the highlight and confirm the
fighter. No physical keyboard or gamepad was used.

The checked route counts time from loading: coin at about 12.5 seconds,
Start at 13.7, Right once at 15 and confirm with Z at 16.7. The first section
appears at about 24 seconds. Hold Right from 25 to 26.7 seconds and press Z at
about 27.5 seconds. Stop there.

The core runs until you quit. Play past 30 emulated seconds is unmeasured
and may stop the guest. A guest fault stops the guest, the screen goes blank
and the fault is reported in the RetroArch log.

## What is not qualified

- Final Fight has no game sound. No sound hardware is emulated for it. The
  core delivers silent samples so that the frontend can pace itself. Pacing
  was measured in an emulated Linux container, not on a desktop.
- Play past 30 emulated seconds is unmeasured.
- Save states are unsupported.
- ES-DE integration, physical Steam Deck play and other operating systems
  are unqualified.
- Sprites are drawn. They have been compared with reference pixels from the
  game only at the eight declared checkpoints: four up to the fighter
  confirm, one in the introduction and three in the first section.
- Sprite priority has tests with authored data only, and no case on the
  checked route shows it. Block sprites and vertical flip also have authored
  tests.
- Rowscroll, flip screen and stars are not drawn.
- Scroll3 is drawn and has authored tests. It has not been compared
  separately with reference pixels from the game.
- MULU, MULS, DIVU, DIVS, NBCD and LINK are unimplemented and stop the
  guest. STOP works only in its supervisor form. Other forms not seen in the
  tested window also stop it.

## Known differences from the reference

The acceptance check compares one declared story page, not every frame. The
counts below were measured before sprite drawing was added and have not been
measured again. In a native build compared with pinned MAME over 1789 frames,
pixels differed on 350 frames, graphics RAM on 53 and work RAM on 1077. 68
frames showed a picture that no reference frame showed, and 65 reference
frames showed a picture the core never showed.

The frame difference is since explained: pinned MAME's picture at frame N is
drawn from the state at the previous vblank through the palette at frame N. A
private probe imitating this matched reference pictures on frames 2 to 1789 of
the play route. Work RAM differences remain untraced, as do early graphics RAM
differences. Neither changes a pixel on this route.

## How the package is tested

The Linux package gate runs RetroArch and a separate callback harness on the
extracted core to check input, pixels, audio, reset, reload and refusal with
the authored content. From the matching checkout,
`tools/qualify-preview.sh --authored ARCHIVE` repeats the frame comparison
and refusal controls on an existing archive without rebuilding the core.
[Retail admission](https://github.com/szTheory/quartermuncher/blob/main/docs/retail-admission.md)
describes the maintainer checks for the exact set.
