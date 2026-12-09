#!/usr/bin/env bash
# Reclaim build products only; never remove a current or session-pinned release.
set -euo pipefail
root=$1
[[ -f $root/.litryn-build-root ]] || exit 2
exec 8>"$root/run/releases.lock"
flock -x 8
python3 - "$root" <<'PY'
from pathlib import Path
import shutil, sys
root = Path(sys.argv[1]).resolve()
releases = root / 'releases'
current = (root / 'current').resolve(strict=True)
keep = {current}
for session in (root / 'run/sessions').glob('*'):
    # An incomplete/unknown lease blocks pruning rather than risking active assets.
    if not session.is_dir():
        continue
    pin = session / 'release-path'
    if not pin.is_file():
        raise SystemExit(f'Release cleanup deferred: missing session lease {session.name}')
    keep.add(Path(pin.read_text().strip()).resolve(strict=True))
for release in releases.iterdir():
    # Only complete releases published by this builder are eligible. The builder
    # separately removes its own failed attempt, never somebody else's work.
    if release.is_symlink() or not release.is_dir() or release.resolve() in keep:
        continue
    if not (release / '.build-complete').is_file():
        continue
    shutil.rmtree(release)
    print(f'Removed unused release: {release.name}')
PY
