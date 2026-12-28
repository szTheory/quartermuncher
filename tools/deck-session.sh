#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# One isolated Deck session on a release candidate. It needs no repository.
#   setup ARCHIVE PREPARED.qmff ARCHIVE_SHA256 REVISION   in Desktop Mode
#   (start the launcher it names, from Gaming Mode)
#   check                                                 in Desktop Mode
#   clean                                                 to drop a kept session
#   self-test                                             stand-ins, no frontend
set -u

app=org.libretro.RetroArch
real_home=$HOME
s=$real_home/qm-launch-session      # not /tmp: Flatpak cannot see it
flatpak_user=${FLATPAK_USER_DIR:-$real_home/.local/share/flatpak}

die() { printf 'STOP: %s\n' "$*" >&2; exit 1; }
digest() { sha256sum "$1" | cut -d' ' -f1; }
isolate() {
    export HOME=$s/home FLATPAK_USER_DIR=$flatpak_user
    unset XDG_CONFIG_HOME XDG_DATA_HOME XDG_CACHE_HOME XDG_STATE_HOME
}

setup() {
    [ $# -eq 4 ] || die 'usage: setup ARCHIVE PREPARED.qmff ARCHIVE_SHA256 REVISION'
    local archive=$1 set_file=$2 archive_sha=$3 revision=$4 esde core_sha version ra xml export_bin
    [[ $archive_sha =~ ^[0-9a-f]{64}$ ]] || die 'the archive SHA-256 is not 64 hexadecimal digits'
    [[ $revision =~ ^[0-9a-f]{40}$ ]] || die 'the revision is not a full commit SHA'
    [ ! -e "$s" ] || die 'a session already exists; run check or clean'
    case $real_home in '' | *[[:space:]\&\|\"\<\>]*) die 'unsupported home path' ;; esac
    [ -f "$archive" ] || die 'archive not found'
    [ -s "$set_file" ] || die 'prepared set not found'
    esde=${QM_ESDE:-}
    if [ -z "$esde" ]; then
        for esde in "$real_home"/Applications/ES-DE*.AppImage; do break; done
    fi
    [ -n "$esde" ] && [ -x "$esde" ] || die 'ES-DE AppImage not found; set QM_ESDE=/path/to/it'
    command -v xmllint >/dev/null || die 'xmllint is missing'
    flatpak info "$app" >/dev/null 2>&1 || die 'RetroArch Flatpak not found'
    [ "$(digest "$archive")" = "$archive_sha" ] || die 'the archive digest does not match the candidate'

    # A setup that stops part way leaves nothing behind.
    setup_done=no
    trap '[ "$setup_done" = yes ] || rm -rf "$s"' EXIT
    mkdir -p "$s/home" "$s/pkg" || die 'cannot create the session'
    tar -xzf "$archive" -C "$s/pkg" || die 'cannot extract the archive'
    ( cd "$s/pkg" &&
      sha256sum -c PAYLOAD.SHA256 >/dev/null &&
      grep -Fx "Source revision $revision" BUILD.txt >/dev/null &&
      grep -Fx 'Source tree clean' BUILD.txt >/dev/null &&
      test -s es_systems.xml && test -s quartermuncher.cfg ) || die 'package check failed'
    # The archive is pinned by its digest, so its manifest is too.
    core_sha=$(sed -n 's/^\([0-9a-f]\{64\}\)  quartermuncher_libretro\.so$/\1/p' "$s/pkg/PAYLOAD.SHA256")
    [ -n "$core_sha" ] || die 'the manifest does not list the core'
    version=$(sed -n 's/^Version \([0-9A-Za-z.-]*\)$/\1/p' "$s/pkg/BUILD.txt")
    [ -n "$version" ] || die 'the build receipt names no version'
    printf '%s\n' "$archive_sha" > "$s/archive-sha256" &&
    printf '%s\n' "$revision" > "$s/revision" &&
    printf '%s\n' "$version" > "$s/version" &&
    printf '%s\n' "$core_sha" > "$s/core-sha256" || die 'cannot record the candidate'

    ra=$s/home/.var/app/$app/config/retroarch
    mkdir -p "$ra/cores" "$ra/info" "$s/home/ROMs/quartermuncher" "$s/home/ES-DE/custom_systems" &&
    cp "$s/pkg/quartermuncher_libretro.so" "$ra/cores/" &&
    cp "$s/pkg/quartermuncher_libretro.info" "$ra/info/" &&
    cp "$set_file" "$s/home/ROMs/quartermuncher/ffight.qmff" || die 'install failed'
    xml=$s/home/ES-DE/custom_systems/es_systems.xml
    sed "s|@PACKAGE_DIR@|$s/pkg|g" "$s/pkg/es_systems.xml" > "$xml" &&
    xmllint --nonet --noout "$xml" || die 'entry creation failed'

    # A per-user Flatpak lives in the real home; let ES-DE find it from the temporary one.
    export_bin=$flatpak_user/exports/bin/$app
    if [ -e "$export_bin" ]; then
        mkdir -p "$s/home/.local/share/flatpak/exports/bin" &&
        ln -s "$export_bin" "$s/home/.local/share/flatpak/exports/bin/$app" || die 'link failed'
    fi

    {
        printf '#!/usr/bin/env bash\n'
        printf 'export HOME=%q FLATPAK_USER_DIR=%q\n' "$s/home" "$flatpak_user"
        printf 'unset XDG_CONFIG_HOME XDG_DATA_HOME XDG_CACHE_HOME XDG_STATE_HOME\n'
        printf 'exec %q --debug\n' "$esde"
    } > "$s/start-es-de.sh" && chmod +x "$s/start-es-de.sh" || die 'cannot write the launcher'
    setup_done=yes
    printf 'Ready: version %s. Add this to Steam as a non-Steam game, with a gamepad layout:\n  %s\n' \
        "$version" "$s/start-es-de.sh"
}

ask() {
    local a
    printf '%s [y/n] ' "$1" >&2
    read -r a || a=n
    case $a in y|Y) echo yes ;; *) echo no ;; esac
}

check() {
    local archive_sha revision version core_sha log private
    local mode listed pad picture sound quit relaunch
    local system line core core_found core_in_place core_match command_ok part rom cfg
    local replay rc es_version ra_version shown result all

    [ -s "$s/core-sha256" ] || die 'no session; run setup first'
    archive_sha=$(cat "$s/archive-sha256")
    revision=$(cat "$s/revision")
    version=$(cat "$s/version")
    core_sha=$(cat "$s/core-sha256")
    log=$s/home/ES-DE/logs/es_log.txt
    [ -s "$log" ] || die 'no ES-DE log; start the launcher first'
    umask 077
    private=$(mktemp -d "$real_home/qm-launch-private.XXXXXX") || die 'no private directory'
    cp "$log" "$private/es_log.txt"

    mode=$(ask 'Did you run ES-DE from Gaming Mode with the built-in controls?')
    listed=$(ask 'Did QuarterMuncher appear and list Final Fight?')
    pad=$(ask 'Did you launch, play and quit with the controller only?')
    picture=$(ask 'Did the game picture appear and move?')
    sound=$(ask 'With RetroArch volume at 0 dB, did the music and effects sound right?')
    quit=$(ask 'Did L1+R1, pressed once, return you to ES-DE?')
    relaunch=$(ask 'Did you launch it a second time and hear no stuck audio?')

    system=no
    grep -F 'from system "QuarterMuncher (quartermuncher)"' "$log" >/dev/null && system=yes
    # ES-DE writes the command on the line after this heading; the last one counts.
    line=$(grep -F -A 1 'Expanded emulator launch command:' "$log" | tail -n 1 | sed 's/^.*Info: *//')
    core=$(printf '%s \n' "$line" | sed -n 's/.* -L "\{0,1\}\([^" ]*quartermuncher_libretro\.so\)"\{0,1\} .*/\1/p')
    rom=$s/home/ROMs/quartermuncher/ffight.qmff
    cfg=$s/pkg/quartermuncher.cfg

    command_ok=yes
    for part in "$app" "--appendconfig \"$cfg\"" "$rom"; do
        case $line in *"$part"*) ;; *) command_ok=no ;; esac
    done
    [ -n "$core" ] || command_ok=no

    # ES-DE logs only a core it cannot find, so the evidence is a real file at
    # the -L path and no such error.
    core_found=missing
    core_in_place=no
    if [ -n "$core" ] && [ -f "$core" ]; then
        core_found=$(digest "$core")
        grep -F "Couldn't launch game, emulator core file" "$log" >/dev/null || core_in_place=yes
    fi
    core_match=no
    [ "$core_found" = "$core_sha" ] && core_match=yes

    replay=skipped
    if [ "$command_ok" = yes ] && [ "$core_match" = yes ]; then
        ( isolate; flatpak run "$app" --verbose --max-frames=1 \
              --appendconfig "$cfg" -L "$core" "$rom" ) < /dev/null > "$private/replay.log" 2>&1
        rc=$?
        replay=fail
        [ "$rc" -eq 0 ] &&
            grep -F 'admitted Final Fight (World, set 1)' "$private/replay.log" >/dev/null &&
            replay=pass
    fi

    es_version=$(grep -m 1 -oE 'ES-DE [0-9]+\.[0-9]+\.[0-9]+' "$log")
    ra_version=$(flatpak info "$app" 2>/dev/null | sed -n 's/^ *Version: *//p')
    # The publication step refuses a record that holds a home directory, so every
    # one is replaced, the temporary home before the directories that hold it.
    shown=$(printf '%s' "$line" | sed \
        -e "s|$s/pkg|@PACKAGE_DIR@|g" -e "s|$rom|%ROM%|g" \
        -e "s|$s/home|<temp-home>|g" -e "s|$s|<session>|g" -e "s|$real_home|<home>|g" \
        -e 's|/home/[^/ "]*|<home>|g' -e 's|/Users/[^/ "]*|<home>|g')

    all="$mode $listed $pad $picture $sound $quit $relaunch $system $command_ok $core_in_place $core_match $replay"
    result=incomplete
    [ "$all" = 'yes yes yes yes yes yes yes yes yes yes yes pass' ] && result=pass

    {
        printf 'archive sha256=%s\nrevision=%s\nversion=%s\n' "$archive_sha" "$revision" "$version"
        printf 'es-de=%s\nretroarch=%s\n' "${es_version:-not found in log}" "${ra_version:-unknown}"
        printf 'gaming mode=%s\nlisted=%s\ncontroller only=%s\npicture moved=%s\n' \
            "$mode" "$listed" "$pad" "$picture"
        printf 'sound at 0 dB=%s\nl1+r1 quit=%s\nrelaunch without stuck audio=%s\n' \
            "$sound" "$quit" "$relaunch"
        printf 'log names system=%s\ncommand parts=%s\ncore found=%s\n' "$system" "$command_ok" "$core_in_place"
        printf 'command=%s\n' "$shown"
        printf 'package core sha256=%s\n-L core sha256=%s\nreplay=%s\n' "$core_sha" "$core_found" "$replay"
        printf 'result=%s\n' "$result"
    } > "$private/session-record.txt" || die 'cannot write the session record'

    printf '\n--- paste this back ---\n'
    cat "$private/session-record.txt"
    printf -- '--- end ---\n'
    if [ "$result" = pass ]; then
        rm -rf "$s" && printf 'temporary home removed=yes\n'
    else
        printf 'temporary home removed=no (run clean when done)\n'
    fi
    printf 'Private logs and session-record.txt (do not share the logs): %s\n' "$private"
    printf 'Also remove the non-Steam game you added.\n'
}

clean() {
    rm -rf "$s" && echo removed
}

# The self-test drives setup and check through a temporary home, a synthetic
# archive, a stand-in flatpak and ES-DE, and a log in ES-DE's line shape.
self_test() {
    command -v xmllint >/dev/null 2>&1 || {
        printf '%s\n' 'deck session self-test skipped: xmllint absent'
        return 0
    }
    local t self fake_home session rev sha core_line
    self=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)/$(basename -- "$0")
    t=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-deck.XXXXXXXX") || die 'no work directory'
    t=$(CDPATH='' cd -- "$t" && pwd -P)
    # shellcheck disable=SC2064 # The directory is fixed now.
    trap "rm -rf '$t'" EXIT
    # A home shaped like the Deck's, so the redaction is judged on real shapes.
    fake_home=$t/home/player
    session=$fake_home/qm-launch-session
    rev=0123456789abcdef0123456789abcdef01234567
    mkdir -p "$t/bin" "$t/pkg" "$t/other" "$fake_home/Applications"

    printf '#!/bin/sh\nexit 0\n' > "$fake_home/Applications/ES-DE_x64.AppImage"
    cat > "$t/bin/flatpak" <<'STUB'
#!/bin/sh
case $1 in
    info) printf '     Version: 1.22.2\n' ;;
    run)
        for word; do
            case $word in
                *.so | *.qmff | *.cfg) [ -f "$word" ] || exit 1 ;;
            esac
        done
        printf 'QuarterMuncher admitted Final Fight (World, set 1) for startup diagnostics\n'
        ;;
    *) exit 1 ;;
esac
STUB
    chmod +x "$t/bin/flatpak" "$fake_home/Applications/ES-DE_x64.AppImage"

    printf '%s\n' '<?xml version="1.0"?>' '<systemList><system><name>quartermuncher</name>' \
        '<command>--appendconfig "@PACKAGE_DIR@/quartermuncher.cfg"</command>' \
        '</system></systemList>' > "$t/pkg/es_systems.xml"
    printf 'input_max_users = "1"\n' > "$t/pkg/quartermuncher.cfg"
    printf 'display_name = "QuarterMuncher"\n' > "$t/pkg/quartermuncher_libretro.info"
    printf 'authored core stand-in\n' > "$t/pkg/quartermuncher_libretro.so"
    printf 'another build\n' > "$t/other/quartermuncher_libretro.so"
    printf '%s\n' "Source revision $rev" 'Source tree clean' 'Version 0.0.0-preview.0' > "$t/pkg/BUILD.txt"
    ( cd "$t/pkg" &&
      sha256sum BUILD.txt es_systems.xml quartermuncher.cfg quartermuncher_libretro.info \
          quartermuncher_libretro.so > PAYLOAD.SHA256 &&
      COPYFILE_DISABLE=1 tar -czf "$t/candidate.tar.gz" BUILD.txt es_systems.xml quartermuncher.cfg \
          quartermuncher_libretro.info quartermuncher_libretro.so PAYLOAD.SHA256 ) ||
        die 'self-test: cannot pack the synthetic archive'
    printf 'prepared stand-in\n' > "$t/set.qmff"
    sha=$(digest "$t/candidate.tar.gz")

    run() {
        env -u QM_ESDE -u FLATPAK_USER_DIR HOME="$fake_home" PATH="$t/bin:$PATH" bash "$self" "$@"
    }
    # log_launch CORE: what ES-DE writes when it launches the entry.
    log_launch() {
        mkdir -p "$session/home/ES-DE/logs"
        printf '%s\n' \
            'Dec 28 12:00:00 Info:   ES-DE 3.4.0 (r60), built 2025-01-01' \
            'Dec 28 12:00:05 Info:   Launching game "ffight" from system "QuarterMuncher (quartermuncher)"...' \
            'Dec 28 12:00:05 Info:   Expanded emulator launch command:' \
            "Dec 28 12:00:05 Info:   $session/home/.local/share/flatpak/exports/bin/$app --appendconfig \"$session/pkg/quartermuncher.cfg\" -L $1 $session/home/ROMs/quartermuncher/ffight.qmff" \
            > "$session/home/ES-DE/logs/es_log.txt"
    }
    fail() {
        cat "$t/out" >&2
        die "self-test: $*"
    }
    # session_result ANSWER...: set up, launch with core_line, answer and check.
    session_result() {
        rm -rf "$session" "$fake_home"/qm-launch-private.*
        run setup "$t/candidate.tar.gz" "$t/set.qmff" "$sha" "$rev" > "$t/out" 2>&1 || fail 'setup failed'
        log_launch "$core_line"
        printf '%s\n' "$@" | run check > "$t/out" 2>&1 || fail 'check failed'
    }

    core_line=$session/home/.var/app/$app/config/retroarch/cores/quartermuncher_libretro.so
    session_result y y y y y y y
    grep -qx 'result=pass' "$t/out" || fail 'the good session did not pass'
    [ ! -e "$session" ] || fail 'a passed session kept its temporary home'
    set -- "$fake_home"/qm-launch-private.*/session-record.txt
    grep -qxF "archive sha256=$sha" "$1" || fail 'the record does not name the archive'
    grep -qxF 'es-de=ES-DE 3.4.0' "$1" || fail 'the record has no ES-DE version'
    ! grep -qE '/home/|/Users/' "$1" || fail 'the record holds a home directory'
    # Exactly, so a redaction that eats part of a path is caught too.
    grep -qxF "command=<temp-home>/.local/share/flatpak/exports/bin/$app --appendconfig \"@PACKAGE_DIR@/quartermuncher.cfg\" -L <temp-home>/.var/app/$app/config/retroarch/cores/quartermuncher_libretro.so %ROM%" "$1" ||
        fail 'the recorded command is not the redacted launch command'
    printf '%s\n' 'passed the good dry run'

    rm -rf "$session"
    if run setup "$t/candidate.tar.gz" "$t/set.qmff" "$(printf '%064d' 0)" "$rev" > "$t/out" 2>&1; then
        fail 'setup accepted another archive digest'
    fi
    grep -qF 'the archive digest does not match' "$t/out" || fail 'setup refused for another reason'
    [ ! -e "$session" ] || fail 'a refused setup left a session'
    printf '%s\n' 'refused a wrong archive digest'

    core_line=$t/other/quartermuncher_libretro.so
    session_result y y y y y y y
    grep -qx 'result=incomplete' "$t/out" || fail 'another core passed'
    grep -qx 'replay=skipped' "$t/out" || fail 'another core was replayed'
    printf '%s\n' 'refused a wrong -L core'

    core_line=$session/home/.var/app/$app/config/retroarch/cores/quartermuncher_libretro.so
    session_result y y y y n y y
    grep -qx 'result=incomplete' "$t/out" || fail 'a no answer passed'
    grep -qx 'sound at 0 dB=no' "$t/out" || fail 'the no answer is not recorded'
    [ -e "$session" ] || fail 'a failed session was removed'
    printf '%s\n' 'refused one no answer'

    printf '%s\n' 'deck session self-test passed'
}

case ${1:-} in
    setup) shift; setup "$@" ;;
    check) check ;;
    clean) clean ;;
    self-test) self_test ;;
    *) die 'use: setup ARCHIVE PREPARED.qmff SHA256 REVISION | check | clean | self-test' ;;
esac
