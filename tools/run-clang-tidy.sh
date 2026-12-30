#!/bin/sh

set -eu

usage()
{
    echo "usage: tools/run-clang-tidy.sh BUILD_DIR [PRODUCTION_TU ...]" >&2
    exit 2
}

[ "$#" -ge 1 ] || usage

repository=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build_directory=$1
shift

case "$build_directory" in
    /*) ;;
    *) build_directory="$repository/$build_directory" ;;
esac

[ -f "$build_directory/compile_commands.json" ] || {
    echo "missing compilation database: $build_directory/compile_commands.json" >&2
    exit 2
}

if [ "${LITRYN_CLANG_TIDY:-}" ]; then
    tidy=$LITRYN_CLANG_TIDY
else
    # The newest installed clang-tidy of major 22 or later (versioned names first).
    tidy=
    for candidate in clang-tidy-30 clang-tidy-29 clang-tidy-28 clang-tidy-27 clang-tidy-26 \
        clang-tidy-25 clang-tidy-24 clang-tidy-23 clang-tidy-22 clang-tidy; do
        if command -v "$candidate" >/dev/null 2>&1; then
            tidy=$(command -v "$candidate")
            break
        fi
    done
    if [ -z "$tidy" ]; then
        echo "clang-tidy 22 or later is required; set LITRYN_CLANG_TIDY to its path" >&2
        exit 2
    fi
fi

version=$("$tidy" --version)
major=$(printf '%s\n' "$version" | sed -n 's/.*LLVM version \([0-9][0-9]*\)\..*/\1/p' | head -n 1)
if [ -z "$major" ] || [ "$major" -lt 22 ]; then
    echo "expected clang-tidy major 22 or later, got:" >&2
    echo "$version" >&2
    exit 2
fi
echo "clang-tidy major $major" >&2

cd "$repository"
"$tidy" --verify-config >/dev/null

if [ "$#" -eq 0 ]; then
    set -- src/*.c app/*.c
fi

exec "$tidy" -p "$build_directory" "$@"
