# QuarterMuncher 0.1.0-preview.4 for Linux <!-- x-release-please-version -->

- Final Fight (World, set 1) is the only commercial set.
- The supported route is coin, Start, fighter selection, then movement and
  attack in the first section.
- The game's own music and effects play.

The package holds the core, its info file, an authored diagnostic and the two
ES-DE entry files. It holds no game media.

## What you need

- Linux x86-64.
- RetroArch. The tested one is 1.18.0 from Ubuntu 24.04. Flatpak is tried on
  the Deck; Snap and Steam builds are not tried.
- On the Deck, ES-DE 3.x (its AppImage or your distribution's package) and a
  controller. ES-DE keeps its data in `$HOME/ES-DE`, and the route below writes
  `$HOME/ES-DE/custom_systems/es_systems.xml`.
- `xmllint`, from the `libxml2-utils` package on Debian and Ubuntu, for the
  entry step: `sudo apt-get install -y libxml2-utils`. If the ES-DE AppImage
  will not start on your host, install ES-DE from your distribution and record
  which route you used.
- A C compiler and git on the machine that prepares the set.
- Your own twelve loose runtime files for Final Fight (World, set 1).

Run the command blocks below in order, in one shell. The only values you set
are `rom_dir` and `private_dir` in the Final Fight step. The Deck route writes
`$HOME/ES-DE/custom_systems/es_systems.xml` and reads the set from
`$HOME/ROMs/quartermuncher`; both paths are named in the steps.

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

`BUILD.txt` records the version, the source revision, whether the source tree
was clean, and the compiler and RetroArch versions used to build and test the
package.

For the Deck launch check, run this from the extracted directory before
installing anything. Stop if it fails.

```sh
grep -Fx 'Source tree clean' BUILD.txt &&
test -s es_systems.xml && test -s quartermuncher.cfg &&
grep -F '  es_systems.xml' PAYLOAD.SHA256 &&
grep -F '  quartermuncher.cfg' PAYLOAD.SHA256 &&
grep '^Source revision ' BUILD.txt
```

Compare the `Source revision` line it prints with the "Built from" line in the
release notes. Stop if they differ.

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

This route is for Steam Deck Gaming Mode with RetroArch from the Flatpak or
Discover route, version 1.22.2, and ES-DE 3.x. Every path below is under
`$HOME`, so no step needs a root-owned directory.

The QuarterMuncher ES-DE entry is verified only by an owner session on the
exact release archive. The release notes record that session with the archive
SHA-256. If they record none for your archive, treat the entry as unverified.

1. Install ES-DE 3.x from its AppImage or your distribution's package, start it
   once, and record the version it reports. ES-DE keeps its data in
   `$HOME/ES-DE`. If the AppImage will not start on your host, use the package
   route and record that instead.

2. Put the core and its info file where ES-DE's `%CORE_RETROARCH%` and RetroArch
   look. On the Flatpak route, copy them into the Flatpak data directory and
   confirm the same paths under Settings, Directory:

   ```sh
   flatpak_dir=$HOME/.var/app/org.libretro.RetroArch/config/retroarch
   mkdir -p "$flatpak_dir/cores" "$flatpak_dir/info"
   cp "$package_dir/quartermuncher_libretro.so" "$flatpak_dir/cores/"
   cp "$package_dir/quartermuncher_libretro.info" "$flatpak_dir/info/"
   ```

   On a system RetroArch, either copy with `sudo` into the distro
   `config/retroarch/cores` and info directories, or copy into
   `$HOME/.config/retroarch/cores` and `$HOME/.config/retroarch/info` and point
   Settings, Directory at them. This guide uses the Flatpak path.

3. Create the ROM directory the shipped fragment scans and copy the prepared
   set into it before the first ES-DE launch:

   ```sh
   mkdir -p "$HOME/ROMs/quartermuncher"
   cp "$private_dir/ffight.qmff" "$HOME/ROMs/quartermuncher/"
   ```

4. Create the ES-DE entry. Run this whole block in the same shell, with
   `package_dir` still set from the download step. It refuses a package path
   that cannot be carried into the XML or the shell, then installs the shipped
   fragment when `$HOME/ES-DE/custom_systems/es_systems.xml` is absent, or
   merges the `<system>` block into an existing file after checking that the
   file is well formed.

   ```sh
   case "$package_dir" in
       *"&"* | *"|"* | *'"'* | *"<"* | *">"*)
           printf '%s\n' 'package path cannot be carried into the entry' >&2
           exit 1
           ;;
   esac

   custom_dir=$HOME/ES-DE/custom_systems
   target=$custom_dir/es_systems.xml
   mkdir -p "$custom_dir"
   sed "s|@PACKAGE_DIR@|$package_dir|g" "$package_dir/es_systems.xml" \
       > "$custom_dir/.qm-fragment"
   if [ -e "$target" ]; then
       xmllint --nonet --noout "$target" || {
           printf '%s\n' 'refusing malformed es_systems.xml' >&2
           exit 1
       }
       if grep -q '<name>quartermuncher</name>' "$target"; then
           printf '%s\n' 'the quartermuncher entry already exists' >&2
           exit 1
       fi
       awk -v block="$custom_dir/.qm-fragment" '
           /<\/systemList>/ {
               while ((getline line < block) > 0)
                   if (line !~ /^<\?xml/ && line !~ /<\/?systemList>/) print line
               close(block)
           }
           { print }
       ' "$target" > "$custom_dir/.qm-merged"
       xmllint --nonet --noout "$custom_dir/.qm-merged" || {
           printf '%s\n' 'refusing malformed merge' >&2
           exit 1
       }
       mv "$custom_dir/.qm-merged" "$target"
   else
       cp "$custom_dir/.qm-fragment" "$target"
   fi
   rm -f "$custom_dir/.qm-fragment"
   xmllint --nonet --noout "$target"
   ```

   ES-DE loads the custom file before its bundled systems. Naming the entry
   `quartermuncher` adds a system; it does not replace the bundled CPS-1
   system, which stays unchanged. A file with no literal `</systemList>` end
   tag is refused, and the existing file is left untouched on any refusal.

5. Start ES-DE, open the QuarterMuncher entry, and launch the set. The shipped
   `quartermuncher.cfg` is applied through `--appendconfig` for this launch:

   ```ini
   input_max_users = "1"
   config_save_on_exit = "false"
   input_quit_gamepad_combo = "6"
   ```

   The append-config caps the frontend at one user and does not save settings
   on exit.

### Xbox controls on the Deck

The Deck route is controller-first: launch, play and quit from the pad, with no
keyboard and no manual remapping. The shipped `quartermuncher.cfg` sets the
L1+R1 quit combo and the one-user cap for this launch, so these bindings are
the documented route for TV play.

| Control | Action |
|---------|--------|
| View | Add a credit |
| Menu | Start |
| D-pad | Move |
| A | Attack |
| B | Jump |
| L1 + R1 | Quit to ES-DE |

The quit combo is the RetroPad L1 + R1 quit. It cannot be reached during coin
and Start, so it needs no release-order check. A keyboard still works as a
fallback: press Escape once, because the append-config turns off RetroArch's
confirm prompt. The desktop route above still asks for a second press.

### One pad, one user

One Xbox pad drove both fighters in the first pass. The core reads player 1 and
player 2 on separate ports, so the duplicate came from the launch setup.

The shipped `quartermuncher.cfg` sets `input_max_users = "1"` for this launch,
and the core skips a port whose device is not JOYPAD, so the same pad cannot
fill both ports.

```ini
input_max_users = "1"
```

Setting `input_libretro_device_p2 = "0"` alone did not stop the duplicate input.
An explicit player 2 assignment was not tried.

### Matched-gain re-listen

This procedure judges music and effects loudness at matched frontend gain.

1. Set RetroArch's audio volume to 0 dB and confirm no per-game volume boost or
   gain is applied.
2. Launch this build on the documented route and listen for music and
   effects loudness, comparing it with the previous build.
3. Record the measured level as peak -0.16 dB and RMS -1.48 dB against pinned
   MAME at matched frontend gain.
4. Record that the 2000-8000 Hz band measured 2.16 dB below the reference after
   peak normalization, and that the 8000-20000 Hz share is 0.1 percent against
   the reference's 0.26 percent, as the declared model's limits.

### Owner hand-play

The owner hand-play is the final acceptance step for a release archive, and the
release notes hold its record.

1. Launch Final Fight from the QuarterMuncher entry in ES-DE and confirm
   RetroArch volume is 0 dB.
2. Press View for a credit and Menu to start. Move with the D-pad, use A to
   attack and B to jump.
3. Judge music and effects loudness, and judge how the music sounds.
4. Press L1 + R1 to quit, relaunch the same route and confirm no audio is
   stuck.

This combined pass records AUD-06. A defect stops the milestone rather than
being recorded as a pass.

Desktop Linux install compatibility remains unverified.

## Clean Deck launch check

Use the same temporary home and configuration directory for the entry
setup, ES-DE and the replay. Start with fresh user state and a controller
visible to both applications. Use the archive checked above. If starting over,
repeat the Deck steps through entry creation. Keep the existing CPS-1 route
separate.

In the shell used for setup, check the installed Flatpak core and set.
For a system install, use the configured core directory instead.

```sh
core_dir=$HOME/.var/app/org.libretro.RetroArch/config/retroarch/cores
test -s "$HOME/ROMs/quartermuncher/ffight.qmff" &&
cmp "$package_dir/quartermuncher_libretro.so" "$core_dir/quartermuncher_libretro.so" &&
sha256sum "$package_dir/quartermuncher_libretro.so" "$core_dir/quartermuncher_libretro.so"
```

Stop on failure. Start `es-de --debug` from that shell, using the installed
AppImage executable in place of `es-de` if needed. Check that QuarterMuncher
lists Final Fight. Launch it, confirm the game appears, then press L1 + R1
and confirm ES-DE returns. Exit ES-DE and preserve the log before restarting.

```sh
umask 077
log_copy=$(mktemp "$private_dir/es-de.XXXXXXXX") &&
cp "$HOME/ES-DE/logs/es_log.txt" "$log_copy" &&
grep -F -A 4 'from system "QuarterMuncher (quartermuncher)"' "$log_copy"
```

If the command is outside the excerpt, search the private copy for
`Expanded emulator launch command:`. Keep this output private. Inspect the expanded command for the expected
RetroArch executable, the package's `--appendconfig` file, the `-L` core and
the prepared set. Compare the SHA-256 of the **actual core path after
`-L`** with the package digest. Stop on a mismatch. Manually repeat the
verified command with `--verbose --max-frames=1` before the ROM argument.
For Flatpak, put these flags after the application ID. Confirm RetroArch
loads the core and identifies QuarterMuncher. Avoid evaluating log text
as shell code.

Report the archive digest, revision, versions, both XML results, discovery,
launch, quit, both core digests and the replay result. Replace private paths
with the placeholders in the shipped XML. Include any extra steps or the
first failure. Keep the raw log outside the repository and remove the
temporary user state after the check.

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

## What is and is not qualified

- The game's own music and effects play.
- The level was measured against pinned MAME at matched frontend gain.
- The 2000-8000 Hz band measured 2.16 dB below the reference after peak
  normalization, and the 8000-20000 Hz share is 0.1 percent against the
  reference's 0.26 percent; both are recorded limits of the declared model.
- The owner hand-play above is the final acceptance step.
- Play is qualified to at least three emulated minutes with no fault.
- This preview is published. The release notes name its version and revision.
- Save states are unsupported.
- The QuarterMuncher ES-DE entry is verified only by an owner session on the
  exact release archive. The release notes record that session with the archive
  SHA-256. If they record none for your archive, treat the entry as unverified.
- Earlier Deck play used the separate CPS-1 route. Desktop Linux install
  remains unqualified.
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
