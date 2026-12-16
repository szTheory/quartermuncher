# QuarterMuncher Linux preview

Use this package with Linux x86-64 RetroArch. Put the archive and its detached
checksum in the same directory and run
`sha256sum -c quartermuncher-linux-x86_64-preview.tar.gz.sha256`. Extract the
archive and run `sha256sum -c PAYLOAD.SHA256` from the extracted directory.

Install `quartermuncher_libretro.so` in RetroArch's Cores directory and
`quartermuncher_libretro.info` in Core Info. Both directories are listed in
RetroArch under Settings, Directory. Open the core and load
`quartermuncher-diagnostic.qmd`. You can also launch directly:

```sh
retroarch -L ./quartermuncher_libretro.so ./quartermuncher-diagnostic.qmd
```

Use RetroPad Select for coin, Start to begin, and Right to move the
sprite. The authored program makes a short cue on Start. The published
package contains its tested frontend and compiler versions in `BUILD.txt`.

This preview covers a compact project-authored CPS-1 diagnostic and a
bounded startup diagnostic for Final Fight (World, set 1) with locally
prepared owner media. Retail attract and play, save states, other operating
systems, ES-DE integration and physical Steam Deck play are unqualified.
The Linux package gate runs RetroArch and uses a separate callback harness
on the same extracted module to check input, pixels, audio, reset, reload
and refusal.

See the source repository's [retail smoke instructions](https://github.com/szTheory/quartermuncher/blob/main/docs/retail-admission.md#installed-retroarch-smoke)
for media preparation and the exact-set startup procedure.

See [RetroArch's core installation guide](https://docs.libretro.com/guides/download-cores/)
for manual directory setup.
