# Pinned private SheenBidi runtime

**SheenBidi 3.0.0 + Litryn Unicode-18 data/runtime patch**. Upstream tag `v3.0.0`,
commit `cfe430e7375a7845b679adae9d51dac6deaa8858`:
<https://github.com/Tehreer/SheenBidi/tree/cfe430e7375a7845b679adae9d51dac6deaa8858>.
Upstream 3.0.0 ships Unicode 17. The patched runtime targets **Unicode 18.0.0**;
its upstream version macro remains 3.0.0. This is not an upstream Unicode-18 release.

[LICENSE](LICENSE) is Apache-2.0. All upstream copyright/license notices remain;
there is no separate upstream root NOTICE. [manifest.json](manifest.json) records
current hashes, original upstream hashes and per-file classification. See
[LITRYN_PATCHES.md](LITRYN_PATCHES.md) for changes, inputs and reproduction.

Retained: complete upstream `Headers/`, `Source/`, `Tools/Generator`, `Tools/Parser`
and LICENSE. The generator is an opt-in offline maintenance tool, not a production
or ordinary-test dependency. Litryn compiles only `Source/SheenBidi.c` with
`SB_CONFIG_UNITY`; experimental Text API remains disabled. No upstream CMake project
is imported. No C++ compiler or network access is required for normal builds.
Do not run Litryn formatting/strict project warnings over dependency files.

Only optional typesetting consumes this runtime. Core never links it. Litryn never
changes SheenBidi's process-global allocator. Dependency objects use its unchanged
default allocator; caller failure sweeps cover only Litryn staging/results.

Upgrade together with utf8proc 2.12.0, exact optional HarfBuzz 14.5.0 and final
Unicode conformance corpora. All target Unicode 18.0.0. HarfBuzz is externally
supplied, never downloaded by Litryn configuration/build.
