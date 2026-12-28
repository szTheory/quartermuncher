# QuarterMuncher 0.1.0-preview.5 for Linux <!-- x-release-please-version -->

- Final Fight (World, set 1) is the only commercial set.
- The supported route is coin, Start, fighter selection, then movement and
  attack in the first section.
- The game's own music and effects play.

The package holds the core, its info file, a small test program that needs no
game files, and the two ES-DE entry files. It holds no game media.

## What you need

- Linux x86-64.
- RetroArch. The tested one is 1.18.0 from Ubuntu 24.04. Flatpak is tried on
  the Deck; Snap and Steam builds are not tried.
- On the Deck, ES-DE 3.x (its AppImage or your distribution's package) and a
  controller. ES-DE keeps its data in `$HOME/ES-DE`, and the route below writes
  `$HOME/ES-DE/custom_systems/es_systems.xml`.
- `xmllint` for the ES-DE entry step. Check with `command -v xmllint`. On
  Debian and Ubuntu it is in the `libxml2-utils` package:
  `sudo apt-get install -y libxml2-utils`.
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

`BUILD.txt` records the version and the source revision. To check that the
package is the one the release notes describe, run:

```sh
grep '^Source revision ' BUILD.txt
grep -Fx 'Source tree clean' BUILD.txt
```

The revision must match the "Built from" line in the release notes. Stop if it
differs, or if the second command prints nothing.

## Install

Copy `quartermuncher_libretro.so` to RetroArch's Cores directory and
`quartermuncher_libretro.info` to Core Info. Both directories are listed in
RetroArch under Settings, Directory. See
[RetroArch's core installation guide](https://docs.libretro.com/guides/download-cores/)
for manual directory setup.

## Check the core without game files

Load `quartermuncher-diagnostic.qmd` with the core, or launch it directly:

```sh
cd "$package_dir"
retroarch -L ./quartermuncher_libretro.so ./quartermuncher-diagnostic.qmd
```

Use RetroPad Select for coin, Start to begin, and Right to move the sprite.
You should hear a short sound on Start.

## Final Fight (World, set 1)

Only this exact set is accepted, from media you own, prepared by you. The
computer that prepares it does not have to be the one you play on: copy the one
prepared file across, and set `private_dir` there to the directory that holds
it.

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

RetroArch logs can contain paths from your computer. Read them before you
share them.

### Your first game

The keys are RetroArch's default keyboard bindings; the Deck's pad controls are
listed further down. Times are approximate and counted from launch.

1. Wait through the self-test screens. The warning notice appears at about 2
   seconds and the story introduction from about 12 seconds.
2. At about 12.5 seconds press Right Shift (RetroPad Select, coin).
3. At about 13.7 seconds press Enter (Start). Character selection appears.
4. At about 15 seconds press Right once to move the highlight.
5. At about 16.7 seconds press Z (RetroPad B, button 1) to confirm the
   fighter.
6. The first section appears at about 24 seconds.
7. From about 25 to 26.7 seconds hold Right to walk.
8. At about 27.5 seconds press Z to attack. The checks of this preview stop
   about here; you can keep playing.

Play is qualified to at least three emulated minutes with no fault. The core
runs until you quit, and play beyond that bound may stop the game. When that
happens the screen goes blank and the RetroArch log names the fault.

## Quit and relaunch

Press Escape, then press Escape again straight away. RetroArch 1.18.0 asks for
the second press by default, so one press leaves it running. Then run the same
launch command again (step 5 above). The game starts from the beginning, since
save states are unsupported.

## Steam Deck (Gaming Mode)

This route is for Steam Deck Gaming Mode with RetroArch from the Flatpak or
Discover route, version 1.22.2, and ES-DE 3.x. Every path below is under
`$HOME`, so no step needs a root-owned directory. Do the setup in Desktop Mode,
after checking the download and preparing the set as above.

The QuarterMuncher ES-DE entry is verified only by an owner session on the
exact release archive. The release notes record that session with the archive
SHA-256. If they record none for your archive, treat the entry as unverified.

1. Install ES-DE 3.x from its AppImage or your distribution's package and start
   it once. ES-DE keeps its data in `$HOME/ES-DE`. If the AppImage will not
   start on your computer, use your distribution's package.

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

5. Add ES-DE to Steam as a non-Steam game with a gamepad controller layout,
   and start it from Gaming Mode. Open the QuarterMuncher system and launch
   Final Fight. Keep the extracted package directory where it is: the entry
   reads `quartermuncher.cfg` from it.

   That file is applied through `--appendconfig` for this launch only:

   ```ini
   input_max_users = "1"
   config_save_on_exit = "false"
   input_quit_gamepad_combo = "6"
   confirm_quit = "false"
   quit_press_twice = "false"
   ```

   It limits the launch to one player, so one pad cannot drive both fighters,
   does not save your settings on exit, sets L1 + R1 to quit and turns off the
   quit confirmation.

### Controls on the Deck

Launch, play and quit from the pad, with no keyboard and no remapping. These
bindings are also the documented route for TV play.

| Control | Action |
|---------|--------|
| View | Add a credit |
| Menu | Start |
| D-pad | Move |
| A | Attack |
| B | Jump |
| L1 + R1 | Quit to ES-DE |

L1 and R1 are the two shoulder buttons. A keyboard still works: press Escape
once. The desktop launch above asks for a second press.

## What has been checked, and what does not work yet

- Sprites are drawn. They and the rest of the picture have been compared with
  reference pixels from the game only at eight declared checkpoints: four up to
  the fighter confirm, one in the introduction and three in the first section.
  One fighter and one highlight move were tried.
- The automated checks use simulated input, not a physical keyboard or pad.
- Play is qualified to at least three emulated minutes with no fault.
- The game's own music and effects play. The level was measured against pinned
  MAME at matched frontend gain. High frequencies are quieter than in the
  reference: the 2000-8000 Hz band measured 2.16 dB below it, and the
  8000-20000 Hz share is 0.1 percent against 0.26 percent.
- Rowscroll, flip screen and stars are not drawn.
- Sprite priority, tile priority, block sprites, vertical flip and the third
  scroll layer have not been compared separately with the game.
- MULU, MULS, DIVU, DIVS, NBCD and LINK are unimplemented and stop the game.
  STOP works only in its supervisor form. Other instruction forms not seen in
  the tested window also stop it.
- Save states are unsupported.
- The Deck route is for one player.
- Desktop Linux install compatibility remains unverified.
- This preview is published. The release notes name its version and revision.
