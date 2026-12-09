#!/bin/bash
# The editor model check's long run (docs/VALIDATION.md "Editor model check"): one commit of a
# repository, built in this run's own directories, then tests/editor_action_sequences_browser.mjs
# over every bundled example with fresh seeds until a given time, in headless Chrome on the native
# and the browser-engine (Wasm) routes; and the boundary sweep for the refusal table. Shrunk
# repros (action files) and summaries go to a dated folder. Firefox stays with the gating journey:
# headless Firefox drops typed characters, and its windowed route needs a display.
#
#   tools/editor_model_check_nightly.sh REPOSITORY REF UNTIL [HOME]
#
# REPOSITORY a git repository holding REF; UNTIL the local time (HH:MM) the run ends by; HOME the
# run's own directory (default ~/litryn-model-check), holding:
#   src/              a clone of REPOSITORY, checked out at REF each run
#   build/ inspection/ app/ wasm/ browser-app/   its builds (incremental)
#   runs/YYYY-MM-DD/  that night's repros (*.json action files), summaries and logs
#   tmp/              the browsers' temporaries
# Nothing outside HOME is written or removed. Browsers run headless (LITRYN_EDITOR_HEADLESS=1): no
# input reaches a desktop, and no IME test runs (LITRYN_ALLOW_DESKTOP_IME is never set).
# The systemd user units in tools/systemd/ run it nightly; VALIDATION says how to stop it.
set -u
repo=${1:?repository} ref=${2:?ref} until=${3:?HH:MM} home=${4:-$HOME/litryn-model-check}
unset LITRYN_ALLOW_DESKTOP_IME
export LITRYN_EDITOR_HEADLESS=1
end=$(date -d "$until" +%s) || exit 2
[ "$end" -gt "$(date +%s)" ] || end=$(date -d "tomorrow $until" +%s)
day=$(date +%F)
out=$home/runs/$day
mkdir -p "$out" "$home/tmp"
exec >>"$out/run.log" 2>&1
echo "start $(date -Is), until $(date -d "@$end" -Is), $repo $ref"
export TMPDIR=$home/tmp
left() { echo $(( (end - $(date +%s)) / 60 )); }

src=$home/src
[ -d "$src/.git" ] || git clone -q --no-checkout "$repo" "$src" || exit 1
git -C "$src" fetch -q --force "$repo" "$ref" || exit 1
git -C "$src" checkout -q --detach --force FETCH_HEAD || exit 1
git -C "$src" log --oneline -1
cd "$src" || exit 1

step() { # name, command...
    local name=$1; shift
    "$@" >"$out/$name.log" 2>&1 || { echo "FAILED: $name, see $out/$name.log"; exit 1; }
}
lock=$(sha256sum apps/editor/package-lock.json | cut -c1-64)
if [ "$(cat apps/editor/node_modules/.litryn-lock 2>/dev/null)" != "$lock" ]; then
    step npm npm ci --prefix apps/editor --no-audit --no-fund
    echo "$lock" >apps/editor/node_modules/.litryn-lock
fi
[ -f "$home/build/Makefile" ] || step configure cmake -S . -B "$home/build" -DCMAKE_BUILD_TYPE=Release \
    -DLITRYN_PROFILE=editor -DLITRYN_BUILD_TESTS=ON -DLITRYN_BUILD_LUAJIT=ON
step build cmake --build "$home/build" -j 8 --target litryn_editor_worker litryn
source "${EMSDK_ENV:-$HOME/projects/emsdk/emsdk_env.sh}" >/dev/null 2>&1
TC=$EMSDK/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake
[ -f "$home/inspection/Makefile" ] || step inspection-configure cmake -S wasm/inspection \
    -B "$home/inspection" -DCMAKE_TOOLCHAIN_FILE="$TC" -DCMAKE_BUILD_TYPE=Release
step inspection cmake --build "$home/inspection" -j 8
step app node apps/editor/build.mjs "$home/app" "$home/build/litryn_editor_worker" "$home/inspection"
[ -f "$home/wasm/Makefile" ] || step wasm-configure emcmake cmake -S . -B "$home/wasm" \
    -DCMAKE_BUILD_TYPE=Release -DLITRYN_PROFILE=editor -DLITRYN_LUA_PROVIDER=lua51 -DLITRYN_BUILD_TESTS=ON
step wasm cmake --build "$home/wasm" -j 8 --target litryn_editor_worker
step browser-app node apps/editor/build.mjs "$home/browser-app" "$home/wasm/litryn_editor_worker.mjs" \
    "$home/inspection" --browser
export LITRYN_EDITOR_ASSETS=$home/app LITRYN_INSPECTION_ASSETS=$home/inspection \
    LITRYN_BROWSER_ASSETS=$home/browser-app
examples=$(ls examples/*.litryn | xargs -n1 basename | sed 's/\.litryn$//' | paste -sd, -)
seed=$(date +%Y%m%d)
# The boundary sweep first (its table is the general edit path's worklist), then random
# sequences in each browser and route, each given an even share of the time left.
timeout $(( $(left) * 60 / 5 ))s node tests/editor_action_sequences_browser.mjs \
    "$home/build/litryn_editor_worker" google-chrome native --sweep --examples "$examples" \
    --out "$out" >"$out/sweep.log" 2>&1
echo "sweep exit $?"
runs=("google-chrome native" "google-chrome wasm")
for k in "${!runs[@]}"; do
    share=$(( $(left) / (${#runs[@]} - k) - 2 ))
    [ "$share" -ge 2 ] || break
    set -- ${runs[$k]}
    # The run stops starting sequences after its share; the timeout ends one that overruns.
    timeout $(( (share + 4) * 60 ))s node tests/editor_action_sequences_browser.mjs \
        "$home/build/litryn_editor_worker" "$1" "$2" --seed "$seed" --actions 120 \
        --examples "$examples" --minutes "$share" --shrink-seconds 300 --out "$out" \
        >"$out/$1-$2.log" 2>&1
    echo "$1 $2 exit $?"
done
grep -h '^FINDING' "$out"/*.log >"$out/findings.txt"
echo "end $(date -Is): $(wc -l <"$out/findings.txt") findings"
