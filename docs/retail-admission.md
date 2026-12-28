# Final Fight runtime admission

Final Fight (World, set 1) is the only commercial set. The supported route is
coin, Start, fighter selection, then movement and attack in the first section.
The game's own music and effects play. The level was measured against pinned
MAME at matched frontend gain. The published prereleases are listed on the
[releases page](https://github.com/szTheory/quartermuncher/releases).

Source version: 0.1.0-preview.4 <!-- x-release-please-version -->

The QuarterMuncher ES-DE entry is verified only by an owner session on the exact
release archive. The release notes record that session with the archive
SHA-256. If they record none for your archive, treat the entry as unverified.
Earlier Deck play used the separate CPS-1 route.

Use the maintainer check with authorized local loose ROM files for Final
Fight (World, set 1). The tool verifies the exact runtime files, loads them
into QuarterMuncher's machine, and checks representative assembled bytes.
By default it reports admission and assembly without starting guest execution.

Pass only the twelve runtime files, in any order. Keep the inputs outside
the checkout or under its ignored `.local/` directory. The tool reads the
files in place and writes no media or assembled image.

```sh
rom_dir=.local/ffight
tools/verify-ffight.sh \
    "$rom_dir/ff_36.11f" "$rom_dir/ff_42.11h" "$rom_dir/ff_37.12f" \
    "$rom_dir/ffe_43.12h" "$rom_dir/ff-32m.8h" "$rom_dir/ff-5m.7a" \
    "$rom_dir/ff-7m.9a" "$rom_dir/ff-1m.3a" "$rom_dir/ff-3m.5a" \
    "$rom_dir/ff_09.12b" "$rom_dir/ff_18.11c" "$rom_dir/ff_19.12c"
```

To diagnose cold startup, insert `--startup` before the first filename.
After the same admission and assembly checks, the tool resets the machine
with all cabinet inputs released and runs for at most 10 million 68000
cycles. A guest fault returns failure and reports its kind, elapsed cycle,
PC, address and opcode without local paths. Budget exhaustion reports
whether the guest was running or waiting. The current retail diagnostic
exercises the main CPU and its startup device writes.

Use `--checkpoint` in the same position to compare the first eight
CPS-A and CPS-B register writes against the pinned MAME reference. The
tool checks the write order and values and requires success before the
first vertical blank. A successful retail run confirms early hardware
initialization. Attract, gameplay, audio, and frontend behavior require
separate observations.

Use `--object-clear` to replay the next initialization step. After
matching the same register writes, the verifier checks 1024 ordered
zero-word writes to the 2 KiB object table and the CPU state on return
from the clear loop. The same first-vblank limit applies. To reproduce
the bounded reference comparison, use cold resets with released inputs
and a separate 60-second host timeout for each process.

Use `--palette-clear` to verify both earlier checkpoints and the following
palette RAM clear. The verifier checks 3072 ordered zero-word writes,
reads the cleared range back, and checks the CPU's return from the clear
loop before the first vertical blank. The same cold-reset conditions and
host timeout apply.

Use `--palette-populate "$pattern"` before the filenames to continue through
the first complete palette source RAM population. Set `pattern` to the sixteen
words from the predeclared v0.5 reference as 64 hexadecimal digits in bus
order, with no spaces. The verifier checks the prior checkpoints, all 3072
full-word writes in order, the committed RAM contents, and the guest loop
exit at PC 05eb7c before the following register write. Use the same cold
reset and 60-second host timeout.

Use `--cps-b-self-test "$pattern"` in the same position to verify all four
checkpoints and the CPS-B-04 startup decision. The verifier checks one
word read at 800160 returning 0004, the resulting D0 and status register,
and the taken equality branch to PC 05e852. The new check ends within
10 million main CPU cycles at 10 MHz. Use a fresh process and the same
60-second host timeout. This check establishes guest progress through the
board self-test.

Use `--palette-self-test "$pattern"` to continue through the palette RAM
self-test. The verifier checks the prior checkpoints, then the ordered
original read, trial write, comparison read and restoration for each
word in all four passes. It checks the restored RAM and the guest return
to PC 05e878. Use the same pattern, cold start and 60-second host timeout.
The replay stays within 10 million main CPU cycles at 10 MHz.

The tool accepts regular files and checks exact names, sizes, CRC32 and
SHA-1. Its manifest comes from the pinned MAME `ffight` definition.
Diagnostics identify the problem without echoing local paths. Use original
files with the pinned labels. Archive extraction, aliases and clone
resolution are separate from the check. [Pinned set definition](https://github.com/mamedev/mame/blob/774a180df2b6ef9c53e48337792256817c50f768/src/mame/capcom/cps1.cpp#L5526)

The machine targets the standard 10 MHz non-QSound configuration and the
reference identifies CPS-B-04 with the S224B graphics mapper. PLD entries
in MAME document board logic. They are outside the runtime manifest and
are refused if supplied to the tool. The machine retains the populated
68000 window, interleaved graphics, fixed and banked Z80 source bytes, and
both sample ROMs. The assembled audio bytes establish placement only.
[Pinned board mapping](https://github.com/mamedev/mame/blob/774a180df2b6ef9c53e48337792256817c50f768/src/mame/capcom/cps1_v.cpp#L1796)

Run `tools/check.sh` for source-only controls. They use project-authored
test bytes and detect failures in identity, digests and mapping.

## Installed RetroArch smoke

For the installed preview, insert `--prepare "$private_dir/ffight.qmff"` before
the twelve filenames in the first command. Use a new destination in private
storage. The command checks member identities and writes a local bundle.
The core checks the length, format and all member identities again at load.
Keep the prepared file with your private media.

Use the matching core and info from the extracted Linux x86-64 preview.
Launch with a temporary RetroArch configuration, with controls released.
The command runs 1789 frames, 30 emulated seconds, under a 120-second host
limit. On a host without a D-Bus session, RetroArch 1.18 may need
`dbus-run-session --` before `retroarch`.
Keep the verbose log private, since RetroArch can log host paths.

```sh
(
    set -eu
    config_dir=$(mktemp -d)
    trap 'rm -rf "$config_dir"' EXIT
    cat > "$config_dir/retroarch.cfg" <<EOF
libretro_directory = "$PWD"
libretro_info_path = "$PWD"
savefile_directory = "$config_dir"
savestate_directory = "$config_dir"
system_directory = "$config_dir"
config_save_on_exit = "false"
history_list_enable = "false"
audio_enable = "false"
EOF
    timeout 120s retroarch --config "$config_dir/retroarch.cfg" --verbose \
        -L ./quartermuncher_libretro.so "$private_dir/ffight.qmff" --max-frames=1789
)
```

Record the core's admission line, any palette RAM self-test return, the
"retail guest still running" line near the end of the run and any guest
fault. The core draws the frames the guest renders: self-test screens, the
warning notice and then the story introduction. The core produces the game's
own music and effects on the documented play route;
`packaging/installed-core-record.txt` is the installed-core PCM evidence, and
this 1,789-frame startup smoke with controls released is not a sound
observation. The install guide documents the matched-gain re-listen and the
owner hand-play that record the observation.

A scripted harness that drives the core through the libretro interface checks
the play route against reference pixels: coin, Start, fighter selection, then
movement and attack in the first section, with no guest stop within 30
emulated seconds. To judge every declared checkpoint in one bounded process,
pass the route, the prepared file and the private reference described below:

```sh
tools/retail-witness.sh --sweep tools/ffight-play.route \
    "$private_dir/ffight.qmff" "$play_reference_dir"
```

It prints one line per checkpoint and a matched and declared count, and fails
on a guest stop, on an unusable reference and on a route with no checkpoint.
The checkpoints include `k3d-intro` (reference frame 1449, window 1440-1458),
a frame of the introduction after the confirm with sprites on it, and `k4-section`,
`k5-walked` and `k6-attack` in the first section.

The automated RetroArch checks run in an emulated Linux container, with
RetroArch 1.18.0, default keyboard bindings and synthetic key events, and no
physical keyboard or gamepad. They check that coin and Start reach character
selection, that two Escape presses quit, that a relaunch reaches selection
again and that the route keys log no guest stop. With an earlier build, a
direction and button 1 were observed to move and confirm the highlight.

The installed core runs until you quit. The installed smoke stays bounded at
30 emulated seconds and 120 host seconds per process, while a separate
long-play probe covers at least three emulated minutes with no fault; play
beyond that bound stays unmeasured. See the
[install guide](preview-install.md) for the features that are not drawn or
not implemented.

To check an existing archive against a matching checkout without rebuilding
the core, run on Linux x86-64 with RetroArch, Xvfb, xauth and Python 3:

```sh
tools/qualify-preview.sh "$archive" "$private_dir/ffight.qmff" "$reference_dir"
```

The reference directory is private and holds the declared reference frame
and its window. The command prints a path-free record.
[RetroArch CLI](https://docs.libretro.com/guides/cli-intro/)

## Private reference files

The reference recipe runs Final Fight (World, set 1) from cold reset in the
pinned MAME and requires that executable's SHA-256 digest. Give it the
directory that holds `ffight.zip` and a new private output directory for each
run.

```sh
tools/mame-reference.sh "$mame" "$rom_dir" "$new_private_dir" 1 \
    tools/ffight-attract.route
tools/mame-reference.sh "$mame" "$rom_dir" "$other_new_private_dir" 1 \
    tools/ffight-play.route
```

The number before the route lists extra frames to dump. Each run writes
`frames.txt` (one line of hashes per frame), `mame.log`, `frame-N.bgra` dumps
and, for each mark in the route, `NAME.bgra` with `NAME.window`.

`ffight-attract.route` presses nothing and writes the released checkpoints,
including `witness`. `tools/retail-witness.sh BUNDLE DIR NAME FRAMES
MIN_DISTINCT` and its `--witness-negatives` form read that directory, and so
does `tools/qualify-preview.sh` as its reference directory.

`ffight-play.route` presses coin, Start and controls, and writes checkpoints
k1 to k6, k3c-confirm and k3d-intro. It also writes `inputs.txt`, and it fails without checkpoint files
when the guest never reads a press.

A run is bounded at 1789 frames (30 emulated seconds) and 120 host seconds
per process; the recipe stops MAME after 110 host seconds. The outputs hold
retail frames. Keep them private, under `.local/` or outside the checkout.
