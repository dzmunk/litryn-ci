#!/usr/bin/env bash
# Run from an authenticated local checkout; no GitHub credential is sent to the server.
set -Eeuo pipefail
if [[ ${1:-} == --help ]]; then
  echo 'Usage: tools/build_server.sh [user@server] [absolute server directory]'
  exit 0
fi
[[ $# -le 2 ]] || exit 2
host=${1:-david@192.168.1.10}
root=${2:-/home/david/repositories/litryn}
[[ $host =~ ^[a-zA-Z0-9][a-zA-Z0-9@.:-]*$ && $root =~ ^/[a-zA-Z0-9_./-]+$ && $root != / && $root != */..* ]] || { echo 'Invalid host or destination' >&2; exit 2; }
repo=$(git -C "$(dirname "$0")/.." rev-parse --show-toplevel)
git -C "$repo" fetch --no-tags origin refs/heads/master:refs/remotes/origin/master
sha=$(git -C "$repo" rev-parse refs/remotes/origin/master)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
git -C "$repo" bundle create "$tmp/source.bundle" refs/remotes/origin/master
ssh -o BatchMode=yes "$host" "bash -s -- '$root'" <<'REMOTE'
set -euo pipefail
root=$1
if [[ -e $root && ! -f $root/.litryn-build-root ]]; then
  echo "Refusing unowned destination: $root" >&2; exit 1
fi
mkdir -p "$root/uploads" "$root/releases" "$root/tools" "$root/run" "$root/logs"
touch "$root/.litryn-build-root"
REMOTE
upload=$(ssh -o BatchMode=yes "$host" "mktemp -d '$root/uploads/build.XXXXXXXX'")
[[ $upload == "$root/uploads/build."* && $upload =~ ^/[a-zA-Z0-9_./-]+$ ]] || exit 1
scp -q "$tmp/source.bundle" "$repo/tools/hosting/build.sh" "$host:$upload/"
scp -qr "$repo/tools/hosting" "$host:$upload/hosting"
ssh -o BatchMode=yes "$host" "bash '$upload/build.sh' '$root' '$upload' '$sha'"
printf '\nBuild complete. On the server: %s/hosting/control.sh start\n' "$root"
