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

## Run a set

Extract a non-merged World set 1 zip to a private loose directory, then:

```sh
tools/validate-set.sh DIR tools/cps1-sets/<set>.txt
tools/explore-set.sh --set <set> --dir DIR
```

Record the validation result, the first blocker code, the frontend layer and the
route state in the matrix. Keep raw logs private.

## What is not here

- The route is not in the release archive's member lists or `BUILD.txt` scope.
- The qualified `quartermuncher` entry, its append-config and
  `tools/verify-ffight.sh` are untouched.
- No host path beyond the documented `$HOME` forms appears in this document.
