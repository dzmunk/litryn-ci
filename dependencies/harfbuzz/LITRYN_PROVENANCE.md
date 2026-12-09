# HarfBuzz provenance

- Project: HarfBuzz, https://github.com/harfbuzz/harfbuzz
- Version: **14.5.0**
- Upstream commit: **863d3f7787c6df18d20e4535c5906bf3eb803bd5**
- Annotated release tag: `14.5.0`, tag object
  `77a9ee80e038320a050ccf1f0e96c280a3d4fd91`, peeled to the commit above.
- Acquisition: complete upstream commit archive from
  `https://codeload.github.com/harfbuzz/harfbuzz/tar.gz/863d3f7787c6df18d20e4535c5906bf3eb803bd5`.
- Archive SHA-256:
  `35d6211b9310646c8d6b7c06d697439efd26d787ec8fff2508e6b936836ca492`.
- Local upstream modifications: **none**. The archive's root directory prefix is
  removed; all retained upstream files/symlinks are unchanged. This file and
  `LITRYN_MANIFEST.json` are Litryn-owned additions. The manifest records each
  upstream file's SHA-256 (symlinks record their literal target).
- License: upstream `COPYING` describes the Old MIT license and copyright notices.
  Subdirectory COPYING/license files and individual-file notices are retained,
  including licenses for upstream test assets. The optional production build uses
  the shaping library, not these test fonts/tools/data.

Litryn integration is outside this snapshot in `cmake/harfbuzz/CMakeLists.txt`.
It invokes upstream's actual multi-source CMake library build; it does not compile
an amalgamation. Upstream notes that Meson is its primary build system and CMake
is community-maintained. Tests validate this pinned CMake configuration explicitly.

The source is present in the checkout; configure/build perform no acquisition.
Adapter OFF neither configures HarfBuzz nor requires C++. Adapter ON defaults to
this vendored provider. Optional `system` mode requires exactly `harfbuzz=14.5.0`.
Compile-time and runtime adapter version guards remain in force for both modes.

Upgrading the pin is a deliberate compatibility change: acquire/verify the new
commit, update provenance and all hashes, review Unicode-generation coherence, and
rerun generic-output validation, monotone clusters, BOT/EOT, both unsafe flags,
concat capability, reconstruction, discretionary shaping, composition, optimizer
candidate/replay behavior and native/Wasm determinism where supported. Never track
an upstream branch or fetch a new version during a build.
