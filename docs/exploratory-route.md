# Exploratory ES-DE route

This is a private, optional route for trying a second CPS-1 title. It is a
separate ES-DE system and never changes the qualified `quartermuncher` entry or
the release archive.

## What it is

- System id: `quartermuncher-explore`
- ROM directory: `$HOME/ROMs/quartermuncher-explore`
- Append-config: `packaging/quartermuncher-explore.cfg`, byte-identical to the
  qualified `packaging/quartermuncher.cfg`
- Extensions: `.zip .ZIP`

The route is staged only after a second title reaches a recognizable screen.
Until then `docs/cps1-compat-matrix.md` records the blocker and the route stays
`deferred`.

## Stage the route

The staging script reads the matrix and refuses unless a candidate row has a
dated `Observed:` line with `validation=pass`, `blocker=none` and `screen=yes`.
It never requires `Route: staged` before staging; that value is recorded only
after the script succeeds.

From the checkout, run:

```sh
tools/stage-explore-route.sh
```

The script:

1. Refuses a package path containing `&`, `|`, `"`, `<` or `>`.
2. Creates `$HOME/ROMs/quartermuncher-explore`.
3. Merges the `<system>` block from `packaging/es_systems-explore.xml` into
   `$HOME/ES-DE/custom_systems/es_systems.xml`, refusing a duplicate entry or a
   malformed file, and checks that the qualified `quartermuncher` block is
   byte-identical before and after.
4. Prints the dated `Observed:` line to add to the matrix with
   `route=staged`.

Override the defaults with `ES_DE_DIR`, `ROM_ROOT` and `PACKAGE_DIR`:

```sh
ES_DE_DIR="$HOME/ES-DE" ROM_ROOT="$HOME/ROMs" PACKAGE_DIR="$PWD/packaging" \
    tools/stage-explore-route.sh
```

`PACKAGE_DIR` must contain `quartermuncher-explore.cfg`; the default is the
checkout's `packaging` directory.

## Frontend probe (do this first)

Set `package_dir` to the extracted package from the install guide. The probe
uses the installed authored diagnostic, so it needs no commercial media, and it
names the frontend layer that refuses a `.zip` before the matrix records a
candidate.

1. Zip the installed authored diagnostic in a private temporary directory:

   ```sh
   probe_dir=$(mktemp -d "$HOME/qm-probe.XXXXXX")
   cd "$package_dir"
   zip "$probe_dir/quartermuncher-diagnostic.zip" quartermuncher-diagnostic.qmd
   ```

   If `zip` is absent, `python3 -m zipfile -c "$probe_dir/quartermuncher-diagnostic.zip" quartermuncher-diagnostic.qmd`
   makes the same archive.

2. Offer the zip to ES-DE on the qualified route. The qualified system scans
   `$HOME/ROMs/quartermuncher`, so copy the zip there first, then start the
   ES-DE binary or AppImage you installed with `--debug` and keep its debug
   output private:

   ```sh
   cp "$probe_dir/quartermuncher-diagnostic.zip" "$HOME/ROMs/quartermuncher/"
   ES-DE --debug > "$probe_dir/es-de.log" 2>&1
   ```

   Open the `QuarterMuncher` entry. If the zip is not listed, the first
   refusing layer is `es-de-extension`.

3. Launch the zip directly through RetroArch with the qualified append-config:

   ```sh
   flatpak run org.libretro.RetroArch \
       --appendconfig "$package_dir/quartermuncher.cfg" \
       -L "$package_dir/quartermuncher_libretro.so" \
       "$probe_dir/quartermuncher-diagnostic.zip" \
       > "$probe_dir/retroarch.log" 2>&1
   ```

   On a system RetroArch, use `retroarch` in place of the `flatpak run` prefix.
   If ES-DE does list the zip, this launch settles the layer: record
   `frontend-content` when RetroArch or the core refuses it. The core's own
   `QuarterMuncher refused content` line in the private log means the core
   refused; a RetroArch message with no such line means RetroArch refused
   before the core.

4. Delete the probe files, including the zip in the qualified ROM directory:

   ```sh
   rm -f "$HOME/ROMs/quartermuncher/quartermuncher-diagnostic.zip"
   rm -rf "$probe_dir"
   ```

The zip, both logs and the probe directory stay private. Record the layer that
actually refused on the qualified route, `es-de-extension` or
`frontend-content`, in the row's `Frontend` cell; the control row stays
`listed`.

## Run a set

Run these steps from the checkout on a host with `python3` and a C compiler
(`cc`); the frontend probe above is the only step that needs ES-DE and
RetroArch. For the Final Fight control, Ghouls 'n Ghosts and Cadillacs and
Dinosaurs:

1. Extract a non-merged World set 1 zip to a private loose directory. Keep the
   runtime members only: the board-logic PLDs (`aboardplds`, `bboardplds`, and
   for `dino` `cboardplds`, `dboardplds`) are not in the manifest and are
   refused as `set-extra`. A merged parent/clone zip carries clone members and
   is refused the same way.

   ```sh
   mkdir -p "$HOME/qm-sets/ghouls"
   unzip -j "$HOME/ROMs/arcade/ghouls.zip" -d "$HOME/qm-sets/ghouls" \
       -x 'aboardplds' 'bboardplds' 'cboardplds' 'dboardplds'
   ```

2. Validate before any boot:

   ```sh
   tools/validate-set.sh "$HOME/qm-sets/ghouls" tools/cps1-sets/ghouls.txt
   ```

   A pass prints the set name and member count. A refusal names the first
   mismatch (`set-missing`, `set-extra`, `set-size`, `set-digest`) with no host
   path.

3. Run the bounded boot:

   ```sh
   tools/explore-set.sh --set ghouls --dir "$HOME/qm-sets/ghouls"
   ```

   The one-line result carries `blocker=` and `detail=`. The expected first
   blocker for a candidate is `core-set-admission` with
   `detail=count admitted=12`: a refusal at the core's set admission, never a
   boot or a screen.

4. Record the result in `docs/cps1-compat-matrix.md`:

   - `Validation`: `pass` or `refused:<code>`.
   - `First blocker`: the observed code. A refused candidate is
     `core-set-admission`.
   - `Frontend`: the probed layer from the step above.
   - `Route`: `deferred` unless a second title reached a recognizable screen.

   Add one dated `Observed:` line per set, for example:

   ```text
   Observed: YYYY-MM-DD ghouls run, validation=pass blocker=core-set-admission screen=no route=deferred.
   ```

   The line carries the four tokens `validation=`, `blocker=`, `screen=` and
   `route=` and no other `key=value` token, and it carries no path, media file
   or raw log.

5. If, and only if, a second title shows a recognizable screen, run
   `tools/stage-explore-route.sh` and add the `Observed:` line it prints with
   `route=staged` only after the script succeeds. Otherwise the route stays
   `deferred`.

6. Run `tools/check-cps1-matrix.sh` and confirm it passes. Raw logs stay in
   private storage; they never enter the repository.

## What is not here

- The route is not in the release archive's member lists or `BUILD.txt` scope.
- The qualified `quartermuncher` entry, its append-config and
  `tools/verify-ffight.sh` are untouched.
- No host path beyond the documented `$HOME` forms appears in this document.
