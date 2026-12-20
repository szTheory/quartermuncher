# QuarterMuncher 0.1.0-preview.4 for Linux

- Final Fight (World, set 1) is the only commercial set.
- The supported route is coin, Start, fighter selection, then movement and
  attack in the first section.
- The game's own music and effects play on the documented Steam Deck route.

The package holds the core, its info file and an authored diagnostic. It
holds no game media.

## What you need

- Linux x86-64.
- RetroArch. The tested one is 1.18.0 from Ubuntu 24.04. Flatpak is tried on
  the Deck; Snap and Steam builds are not tried.
- A C compiler and git on the machine that prepares the set.
- Your own twelve loose runtime files for Final Fight (World, set 1).

Run the command blocks below in order, in one shell. The only lines to edit
are the two paths in the first Final Fight step.

## Check the download

Put the archive and its detached checksum in the same directory, then run
this from that directory:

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

### Play the route

The keys are RetroArch's default keyboard bindings. Times are approximate and
counted from launch. Play is qualified to at least three emulated minutes with
no fault; play beyond that bound may stop the guest.

1. Wait through the self-test screens. The warning notice appears at about 2
   seconds and the story introduction from about 12 seconds.
2. At about 12.5 seconds press Right Shift (RetroPad Select, coin).
3. At about 13.7 seconds press Enter (Start). Character selection appears.
4. At about 15 seconds press Right once to move the highlight.
5. At about 16.7 seconds press Z (RetroPad B, button 1) to confirm the
   fighter.
6. The first section appears at about 24 seconds.
7. From about 25 to 26.7 seconds hold Right to walk.
8. At about 27.5 seconds press Z to attack. The route ends here.

The core runs until you quit. Play beyond the three-minute bound may stop the
guest. A guest fault stops the guest, the screen goes blank and the fault is
reported in the RetroArch log.

## Quit and relaunch

Press Escape, then press Escape again straight away. RetroArch 1.18.0 asks for
the second press by default, so one press leaves it running. Then run the same
launch command again (step 5 above). The game starts from the beginning, since
save states are unsupported.

## Steam Deck (Gaming Mode)

The tested environment is Steam Deck Gaming Mode with RetroArch from the
Flatpak or Discover route, version 1.22.2.

1. Install RetroArch from Discover or with Flatpak if it is not already there.
2. Put `quartermuncher_libretro.so` in RetroArch's Cores directory and
   `quartermuncher_libretro.info` in Core Info. Both are in RetroArch's Flatpak
   data directory and are listed in RetroArch under Settings, Directory.
3. Allow RetroArch's Flatpak the file access it needs to read the private media
   directory.
4. Prepare the set without a compiler on the Deck. Prepare the `.qmff` on
   another machine with `tools/verify-ffight.sh --prepare` (steps 2 and 3
   above), then copy the prepared file to private storage on the Deck.

### Xbox controls on the Deck

The Deck route is controller-first: launch, play and quit from the pad, with no
keyboard and no manual remapping. The launcher already sets the Start + Select
quit combo and the one-user cap, so these bindings are the documented route for
TV play.

The route assumes ES-DE is installed with a CPS-1 system entry that launches
RetroArch with this core. Creating that entry is outside this guide; the entry
used for the owner hand-play is the one the launcher described below configures.

| Control | Action |
|---------|--------|
| View | Add a credit |
| Menu | Start |
| D-pad | Move |
| A | Attack |
| B | Jump |
| View + Menu | Return to ES-DE |

The quit combo maps Start + Select on the pad, which is View + Menu here. A
keyboard still works as a fallback: Escape twice, the second press straight
away, because RetroArch asks for the second press by default.

### One pad, one user

One Xbox pad drove both fighters in the first pass. The core reads player 1 and
player 2 on separate ports, so the duplicate came from the launch setup.

The one-user cap is set by the launcher: the CPS-1 launcher writes input_max_users = "1" into its isolated per-launch RetroArch configuration.

```ini
input_max_users = "1"
```

Setting `input_libretro_device_p2 = "0"` alone did not stop the duplicate input.
An explicit player 2 assignment was not tried.

### Matched-gain re-listen

This procedure judges music and effects loudness at matched frontend gain.

1. Set RetroArch's audio volume to 0 dB and confirm no per-game volume boost or
   gain is applied.
2. Launch the candidate on the documented route and listen for music and
   effects loudness, comparing it with the previous build.
3. Record the measured level as peak -0.16 dB and RMS -1.48 dB against pinned
   MAME at matched frontend gain.
4. Record that the 2000-8000 Hz band measured 2.16 dB below the reference after
   peak normalization, and that the 8000-20000 Hz share is 0.1 percent against
   the reference's 0.26 percent, as the declared model's limits.

### Owner hand-play

The owner hand-play is the final acceptance step for this candidate, and its
record is the release evidence.

1. Launch Final Fight from the ES-DE CPS-1 entry and confirm RetroArch volume is
   0 dB.
2. Press View for a credit and Menu to start. Move with the D-pad, use A to
   attack and B to jump.
3. Judge music and effects loudness, and judge how the music sounds.
4. Press View + Menu to quit, relaunch the same route and confirm no audio is
   stuck.

This combined pass records AUD-06. A defect stops the milestone rather than
being recorded as a pass.

Desktop Linux install compatibility remains unverified.

## What the automated checks cover

A scripted harness that drives the core through the libretro interface checks
coin, Start, fighter selection, then movement and attack in the first section
against reference pixels at eight declared checkpoints, and requires that the
guest does not stop within 30 emulated seconds. A separate long-play probe runs
10,800 frames, three emulated minutes, and requires no fault. Releasing the
attack press loses the attack checkpoint, and releasing the walk loses the
walked one. One fighter and one highlight move are tried.

The same harness ran the route with every press 1 second late and again 2
seconds late. The guest did not stop, but the later checkpoints did not match,
so those runs do not show that a late route works.

The automated RetroArch checks run in an emulated Linux container and send
synthetic key events. They use no physical keyboard or gamepad. They check
that coin and Start reach character selection, that two Escape presses quit
and that a relaunch reaches character selection again. They also send the rest
of the route and require no guest stop. Key timing there is not frame exact,
so that part does not show that a direction or button 1 took effect. With an
earlier build, a direction and button 1 were observed to move the highlight
and confirm the fighter.

## What is not qualified

- The game's own music and effects play.
- The level was measured against pinned MAME at matched frontend gain.
- The 2000-8000 Hz band measured 2.16 dB below the reference after peak
  normalization, and the 8000-20000 Hz share is 0.1 percent against the
  reference's 0.26 percent; both are recorded limits of the declared model.
- The owner hand-play below is the final acceptance step.
- Play is qualified to at least three emulated minutes with no fault.
- This preview is published as 0.1.0-preview.4.
- Save states are unsupported.
- ES-DE integration beyond the documented CPS-1 route and other operating
  systems are unqualified. Physical Steam Deck play is owner-observed on the
  documented route.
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
