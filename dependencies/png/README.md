# Optional PNG provider

Unmodified portable C sources from **libpng 1.6.59** and **zlib 1.3.2** are pinned for the
publishing image adapter. `LITRYN_BUILD_RASTER_PNG=ON` builds the two private static
provider targets. It defaults off, requires no C++ or OS image service and does not
change the dependency-free core. The publishing adapter and its closed PNG profile
are separate from upstream's broader codec capabilities.

[libpng](https://www.libpng.org/pub/png/libpng.html) and
[zlib](https://zlib.net/) publish the archive checksums recorded in each
`manifest.json`. The retained source/license files are byte-identical to those
archives. No upstream build system, tests, tools, zlib gzip/file-I/O helpers,
CPU-specific assembly or libpng write sources (`pngw*.c`) is imported. The provider
decodes only: `cmake/PNG.cmake` writes the upstream prebuilt `pnglibconf.h` into the
build directory with each of its 54 write options (`WRITE`, every `WRITE_` and
`SIMPLIFIED_WRITE_` option, `CONVERT_tIME`, `SAVE_INT_32`) turned off as libpng's own
option scripts write a disabled one, and refuses a header with any other count. zlib's
`deflate.c` and `trees.c` build only `litryn_zlib_deflate_oracle`, which tests alone
link; core's `src/deflate.c` writes every PNG and stream. The header retains upstream
libpng stdio read APIs; the image adapter must use explicit bounded memory callbacks,
never those file APIs. Dependency warning settings are isolated;
project code remains under strict warnings. Sanitizer builds instrument these
provider objects too. Configuration and building are offline.

Licenses and attribution: [libpng LICENSE](libpng/LICENSE),
[libpng AUTHORS](libpng/AUTHORS), [zlib LICENSE](zlib/LICENSE). No system packages
are installed, replaced or upgraded. This is a coordinated initial image-provider
pin, not an upgrade to the existing shaping/Lua providers.

Audit the checked-in files:

```sh
python3 -B tools/png_provider.py --audit
```

Explicit bootstrap/reproduction, outside normal builds: obtain the exact archives
from the URLs in the manifests, verify the published SHA-256 values, then run the
following in a checkout whose `dependencies/png/libpng` and `dependencies/png/zlib`
destinations do not exist. The importer verifies both archive hashes and selected
regular files before writing; it refuses existing trees rather than overwriting.
It performs no download or package installation.

```sh
python3 -B tools/png_provider.py \
  --libpng-archive /path/to/libpng-1.6.59.tar.xz \
  --zlib-archive /path/to/zlib-1.3.2.tar.xz
```

The private `src/raster_png.h` adapter admits noninterlaced 8-bit RGB/RGBA PNG,
with IHDR/IDAT/IEND and optional sRGB intent 0 only. Other chunks, palette/gray,
16-bit, interlace, orientation/profile metadata and animation refuse. Untagged
pixels are explicitly sRGB. It returns exact straight-alpha RGBA in top-left row
order; RGB gains opaque alpha. This is decoding infrastructure; image placement
in the editor is not yet connected.

All chunk bounds, CRCs and profile checks precede allocation. The caller supplies
encoded-byte, dimension, pixel and live-memory limits and an allocator; there is
no default allocator. Provider allocations and retained pixels are included in the
reported peak. Decoder warnings are errors, and failure leaves the output owner
unchanged. The input is borrowed for the call, the resulting pixels are immutable,
and no file callbacks or simplified/default-allocation API is used. Tests use
independently specified stored-deflate/CRC/filter fixtures, corrupt streams and
complete allocation-failure sweeps on native and Wasm builds.
