# CPS-1 exploratory compatibility matrix

Final Fight (World, set 1) is the working control. Ghouls 'n Ghosts is the
first non-QSound candidate, and Cadillacs and Dinosaurs records the board
capability that a QSound title needs. The matrix is a private feedback loop,
not a support claim: an unobserved title stays `not run`, a refused title names
the refusing layer, and media and raw logs stay in private storage. This record
carries names, sizes and hashes only. Each MAME set name resolves to
`tools/cps1-sets/<set>.txt`, which is the hash source of truth for that set.

| Title | MAME set | Board | Expected capability | Members | Validation | First blocker | Frontend | Route |
|-------|----------|-------|---------------------|---------|------------|---------------|----------|-------|
| Final Fight (World, set 1) | ffight | CPS_B_04, S224B, 10 MHz | 10 MHz main CPU, CPS-B-04 register map, YM2151 + OKI6295, S224B graphics | 12 / 0x350000 | pass | none | listed | qualified |
| Ghouls 'n Ghosts (World, set 1) | ghouls | CPS_B_01, DM620, 10 MHz | 10 MHz main CPU, CPS-B-01 register map, YM2151 + OKI6295, no sample image, DM620 graphics | 26 / 0x410000 | pass | core-set-admission | launcher-refused | deferred |
| Cadillacs and Dinosaurs (World 930201, set 1) | dino | CPS_B_21_QS2, CD63B, 12 MHz, QSound | QSound, 12 MHz main CPU, CPS_B_21_QS2, Kabuki-encrypted Z80, EEPROM, 1.5 MB program, 4 MB graphics | 16 / 0x7a0000 | pass | core-set-admission | launcher-refused | deferred |
| Owner-extend slot | — | — | — | — | not run | — | not probed | deferred |

Observed: 2026-12-23 ffight control, validation=pass blocker=none screen=yes route=qualified.
Observed: 2026-12-23 ghouls run, validation=pass blocker=core-set-admission screen=no route=deferred.
Observed: 2026-12-23 dino run, validation=pass blocker=core-set-admission screen=no route=deferred.

Next target: Ghouls 'n Ghosts. Final Fight remains the positive control.

## Columns

- **Validation** is `not run`, `pass`, or `refused:<code>`. A validated set is
  not a playable title.
- **First blocker** is the first observed stop, or `none` for a row with no
  observed blocker. The closed vocabulary is `set-validation`,
  `core-set-admission`, `cpu-opcode`, `cpu-bus`, `cpu-alignment`, `cpu-vector`,
  `cpu-frame`, `cpu-state`, `es-de-system`, `es-de-extension` and
  `frontend-content`.
- **Frontend** names the refusing frontend layer: `listed` for a title the
  qualified system offers, `launcher-refused` when the dedicated launcher
  refuses the set before RetroArch starts it, and `not probed` until the
  owner's authored-zip probe records `es-de-extension` or `frontend-content`.
- **Route** is `qualified`, `deferred` or `staged`. A route is staged only after
  a second title reaches a recognizable frame through an owner observation.

Every row that is not `not run` carries a dated `Observed:` line with the
`validation=`, `blocker=`, `screen=` and `route=` tokens. The line carries no
host path, media file or raw log.
