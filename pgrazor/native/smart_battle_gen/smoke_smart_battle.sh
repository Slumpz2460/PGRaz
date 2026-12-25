#!/system/bin/sh
# PGRazor Smart Battle Gen on-device smoke test (non-root safe).
#
# Install / copy to the device:
#   adb push pgrazor/native/smart_battle_gen/smoke_smart_battle.sh /storage/emulated/0/Download/
#   adb shell chmod 755 /storage/emulated/0/Download/smoke_smart_battle.sh
# Run 3+ consecutive GBL sets with Batch PvP / Auto PvP active, then:
#   adb shell sh /storage/emulated/0/Download/smoke_smart_battle.sh
#
# Optional environment overrides:
#   PKG=com.nianticlabs.pokemongo  SETS=3  TIMEOUT_S=0
#   TAG=pgraz_smart_battle  GBL_TAG=PGRazorGBL
#
# This script never calls root tools. It works from adb shell (non-root) and also
# works when root is present without relying on it.
#
# Checks:
#   1. libil2cpp.so mapping from /proc/<pid>/maps when readable, otherwise from the
#      library's own /proc/self/maps "pgraz_smart_battle" mapping log line.
#   2. pgraz_smart_battle Dobby hook logs: every hook line has rc=0 armed=1, summary
#      "SMART_BATTLE_GEN hooks armed=<armed> total=<total> ... rc=0".
#   3. Zero "out of range" warnings and zero "hook failed" log lines.
#   4. Zero crash buffers or tombstones for the game process (tombstone directory is
#      checked only when readable; non-root devices may deny it).
#   5. At least SETS GBL combat starts (op=CombatStart) when TIMEOUT_S > 0 waits.
set -u

PKG="${PKG:-com.nianticlabs.pokemongo}"
SETS="${SETS:-3}"
TAG="${TAG:-pgraz_smart_battle}"
GBL_TAG="${GBL_TAG:-PGRazorGBL}"
TIMEOUT_S="${TIMEOUT_S:-0}"

fail=0
note() { echo "smoke_smart_battle: $*"; }
bad() { echo "smoke_smart_battle: FAIL: $*"; fail=1; }

read_logs() {
    out="$(logcat -d -s "$TAG" "$GBL_TAG" 2>/dev/null)"
    if [ -z "$out" ]; then
        out="$(logcat -d 2>/dev/null | grep -E "pgraz_smart_battle|SMART_BATTLE_GEN|$GBL_TAG|op=CombatStart")"
    fi
    printf '%s' "$out"
}

logs="$(read_logs)"
if [ -z "$logs" ]; then
    bad "no logcat output for $TAG / $GBL_TAG (is Smart Battle Gen installed and the game running?)"
fi

# 1. Dynamic libil2cpp.so mapping: use /proc/<pid>/maps when readable, otherwise the
#    library's own /proc/self/maps mapping log line.
pid=""
find_pid() {
    pid="$(pidof "$PKG" 2>/dev/null | tr ' ' '\n' | head -n 1)"
    if [ -z "$pid" ]; then
        pid="$(ps -A 2>/dev/null | awk -v p="$PKG" '$NF == p {print $2; exit}')"
    fi
}
find_pid

maps=""
if [ -n "$pid" ] && [ -r "/proc/$pid/maps" ]; then
    maps="$(grep libil2cpp.so "/proc/$pid/maps" 2>/dev/null)"
fi
if [ -n "$maps" ]; then
    first="$(printf '%s\n' "$maps" | head -n 1 | awk '{print $1}')"
    base="${first%%-*}"
    end=""
    while IFS= read -r line; do
        range="$(printf '%s' "$line" | awk '{print $1}')"
        end="${range##*-}"
    done <<EOF
$maps
EOF
    note "libil2cpp.so mapped (/proc/$pid/maps) base=0x$base end=0x$end"
else
    map_line="$(printf '%s\n' "$logs" | grep "mapping libil2cpp.so base=" | tail -n 1)"
    if [ -z "$map_line" ]; then
        bad "libil2cpp.so mapping not found in /proc/<pid>/maps or pgraz_smart_battle logs"
    else
        base="$(printf '%s' "$map_line" | sed -n 's/.*base=\(0x[0-9a-fA-F]*\).*/\1/p')"
        end="$(printf '%s' "$map_line" | sed -n 's/.*end=\(0x[0-9a-fA-F]*\).*/\1/p')"
        note "libil2cpp.so mapped (pgraz_smart_battle /proc/self/maps log) base=$base end=$end"
    fi
fi

# 2. Dobby hooks armed, per-hook rc=0 logs, bounds warnings and hook failures.
armed_line="$(printf '%s\n' "$logs" | grep "SMART_BATTLE_GEN hooks armed=" | tail -n 1)"
if [ -z "$armed_line" ]; then
    bad "no 'SMART_BATTLE_GEN hooks armed=' log line (is Smart Battle Gen installed and a GBL battle running?)"
else
    armed="$(printf '%s' "$armed_line" | sed -n 's/.*armed=\([0-9][0-9]*\).*/\1/p')"
    total="$(printf '%s' "$armed_line" | sed -n 's/.*total=\([0-9][0-9]*\).*/\1/p')"
    oor="$(printf '%s' "$armed_line" | sed -n 's/.*outOfRange=\([0-9][0-9]*\).*/\1/p')"
    rc="$(printf '%s' "$armed_line" | sed -n 's/.*rc=\(-\{0,1\}[0-9][0-9]*\).*/\1/p')"
    note "Dobby hooks armed=$armed total=$total outOfRange=${oor:-?} rc=${rc:-?}"
    if [ -z "$armed" ] || [ -z "$total" ] || [ "$total" -le 0 ] || [ "$armed" -ne "$total" ]; then
        bad "Dobby hooks are not all armed ($armed/$total)"
    fi
    if [ "${rc:-1}" -ne 0 ]; then
        bad "Dobby hook registration rc=${rc:-?} (expected rc=0)"
    fi
    if [ "${oor:-1}" -ne 0 ]; then
        bad "Dobby hook summary reports outOfRange=${oor:-?}"
    fi
    dobby_ok="$(printf '%s\n' "$logs" | grep -c "hook=DobbyHook .* rc=0 armed=1")"
    if [ "${dobby_ok:-0}" -le 0 ]; then
        bad "no 'pgraz_smart_battle' hook=DobbyHook rc=0 logs found"
    elif [ -n "${total:-}" ] && [ "$dobby_ok" -lt "$total" ]; then
        bad "only $dobby_ok DobbyHook rc=0 log line(s) for $total hook(s)"
    else
        note "DobbyHook rc=0 log lines=$dobby_ok"
    fi
fi

out_of_range="$(printf '%s\n' "$logs" | grep -ci "out of range")"
if [ "${out_of_range:-0}" -ne 0 ]; then
    bad "$out_of_range 'out of range' warning(s) in logcat"
else
    note "out of range warnings=0"
fi

hook_failed="$(printf '%s\n' "$logs" | grep -c "hook failed")"
if [ "${hook_failed:-0}" -ne 0 ]; then
    bad "$hook_failed hook failure(s) in logcat"
else
    note "hook failures=0"
fi

# 3. Crash buffer and tombstones (non-root safe: unreadable root-only paths are noted
#    and not treated as a failure).
crash_log="$(logcat -d -b crash 2>/dev/null)"
if [ -n "$crash_log" ]; then
    crashes="$(printf '%s\n' "$crash_log" | grep -E "Fatal signal|SIGSEGV|SIGABRT|$PKG" | grep -E "$PKG|pid ([0-9]+)" | head -n 5)"
    if [ -n "$crashes" ]; then
        bad "crash entries found in crash logcat buffer:"
        printf '%s\n' "$crashes"
    else
        note "crash buffer clean"
    fi
else
    note "crash buffer clean or unavailable (non-root safe)"
fi

if ls /data/tombstones >/dev/null 2>&1; then
    tombstones="$(ls -1 /data/tombstones/tombstone_* 2>/dev/null | tail -n 20)"
    tomb_hit=0
    while IFS= read -r tomb; do
        [ -n "$tomb" ] || continue
        if grep -q "$PKG" "$tomb" 2>/dev/null; then
            tomb_hit=$((tomb_hit + 1))
        fi
    done <<EOF
$tombstones
EOF
    if [ "$tomb_hit" -ne 0 ]; then
        bad "$tomb_hit tombstone(s) mention $PKG"
    else
        note "tombstones=0"
    fi
else
    note "tombstones not readable in this shell (non-root safe; crash buffer checked)"
fi

# 4. Consecutive GBL sets. Count combat starts; wait up to TIMEOUT_S when requested.
count_starts() {
    printf '%s\n' "$logs" | grep -c "op=CombatStart"
}
starts="$(count_starts)"
if [ "$TIMEOUT_S" -gt 0 ] && [ "$starts" -lt "$SETS" ]; then
    waited=0
    while [ "$waited" -lt "$TIMEOUT_S" ]; do
        sleep 5
        waited=$((waited + 5))
        logs="$(read_logs)"
        starts="$(count_starts)"
        if [ "$starts" -ge "$SETS" ]; then
            break
        fi
    done
fi
note "GBL combat starts=$starts required=$SETS"
if [ "$starts" -lt "$SETS" ]; then
    bad "fewer than $SETS GBL combat starts observed"
fi

if [ "$fail" -ne 0 ]; then
    note "RESULT: FAIL"
    exit 1
fi
note "RESULT: PASS (libil2cpp mapping, Dobby hooks armed rc=0, zero out-of-range, zero tombstones, $starts combat starts)"
exit 0
