#!/usr/bin/env bash
set -Eeuo pipefail
root=$1; upload=$2; sha=$3
[[ $root =~ ^/[a-zA-Z0-9_./-]+$ && $upload == "$root/uploads/"* && $sha =~ ^[0-9a-f]{40}$ && -f $root/.litryn-build-root ]] || exit 2
exec 9>"$root/build.lock"
flock -n 9 || { echo 'Another build is running' >&2; exit 1; }
exec > >(tee "$upload/build.log") 2>&1
release=''
published=0
finish() {
  code=$?
  if ((code)); then
    echo "Build failed. Log: $upload/build.log" >&2
    if [[ -n $release && $published == 0 ]]; then
      # Preserve actual test logs, not abandoned binaries and dependency trees.
      [[ ! -d $release/evidence ]] || cp -a "$release/evidence" "$upload/failed-evidence"
      rm -rf -- "$release"
    fi
  fi
  rm -f -- "$upload/source.bundle"
}
trap finish EXIT
for tool in git cmake gcc g++ make python3 curl tar xz dpkg-deb apt-get systemd-run; do command -v "$tool"; done
[[ $(uname -sm) == 'Linux x86_64' ]] || { echo 'This bootstrap requires Linux x86_64'; exit 1; }
node_version=24.18.0
node_dir=$root/tools/node-v$node_version-linux-x64
if [[ ! -x $node_dir/bin/node ]]; then
  archive=$root/tools/node-v$node_version-linux-x64.tar.xz
  curl --fail --location --proto '=https' --tlsv1.2 "https://nodejs.org/dist/v$node_version/node-v$node_version-linux-x64.tar.xz" -o "$archive"
  echo "55aa7153f9d88f28d765fcdad5ae6945b5c0f98a36881703817e4c450fa76742  $archive" | sha256sum -c -
  tar -xJf "$archive" -C "$root/tools"
fi
sdk=$root/tools/emsdk
if [[ ! -d $sdk ]]; then git clone https://github.com/emscripten-core/emsdk.git "$sdk"; fi
[[ -z $(git -C "$sdk" status --porcelain) ]] || { echo 'SDK checkout has local edits'; exit 1; }
git -C "$sdk" checkout --detach 33aee63cfc6362558d3adcc68a333035e75a391f
"$sdk/emsdk" install 6.0.9
"$sdk/emsdk" activate 6.0.9
set +u
source "$sdk/emsdk_env.sh"
set -u
export PATH="$node_dir/bin:$PATH"
export npm_config_cache="$root/tools/npm-cache"
export PYTHONDONTWRITEBYTECODE=1
[[ $(node --version) == v24.18.0 ]]
emcc --version; cmake --version; gcc --version
# Extract the authenticated distro package privately; no apt install or sudo.
if [[ ! -x $root/tools/bubblewrap/usr/bin/bwrap ]]; then
  mkdir -p "$root/tools/bubblewrap-download"
  (cd "$root/tools/bubblewrap-download"; apt-get download bubblewrap=0.12.0-1~deb13u1)
  deb=$root/tools/bubblewrap-download/bubblewrap_0.12.0-1~deb13u1_amd64.deb
  echo "70aca4fa8daeacb677ec00e8063eb586f08ae3d94b1f11e684370b5524c43431  $deb" | sha256sum -c -
  dpkg-deb -x "$deb" "$root/tools/bubblewrap"
fi
"$root/tools/bubblewrap/usr/bin/bwrap" --version
release=$(mktemp -d "$root/releases/${sha:0:12}.XXXXXXXX")
git init "$release/source"
git -C "$release/source" fetch "$upload/source.bundle" refs/remotes/origin/master
[[ $(git -C "$release/source" rev-parse FETCH_HEAD) == "$sha" ]]
git -C "$release/source" checkout --detach "$sha"
cd "$release/source"
npm --prefix apps/editor ci --ignore-scripts
python3 -B tools/validate.py --jobs 2 --build-root "$release/build" --evidence-dir "$release/evidence" editor-app --suite unit
python3 - "$release/build/editor-app/manifest.json" "$sha" <<'PY'
import json,sys
m=json.load(open(sys.argv[1]));assert m['commit']==sys.argv[2] and not m['dirty']
PY
# Install hosting code separately from immutable master source/build assets.
# A running gateway retains its own loaded code and old releases remain untouched.
hosting=$root/hosting-releases/$(basename "$upload")
mkdir -p "$root/hosting-releases"
cp -a "$upload/hosting" "$hosting"
printf '%s\n' "$node_dir/bin/node" > "$hosting/node-path"
printf '%s\n' "$root" > "$hosting/root-path"
chmod +x "$hosting/control.sh"
exec 8>"$root/run/releases.lock"
flock -x 8
# A release becomes eligible for pruning only while activation owns the lock.
touch "$release/.build-complete"
ln -s "$hosting" "$root/.hosting-next"
mv -Tf "$root/.hosting-next" "$root/hosting"
ln -s "$release" "$root/.current-next"
mv -Tf "$root/.current-next" "$root/current"
published=1
flock -u 8
bash "$hosting/prune.sh" "$root" || echo "Build selected; unused-release cleanup deferred (see above)."
echo "Passed unit acceptance. Current: $release"
echo 'Browser/platform acceptance is not part of this server build. No editor was restarted.'
