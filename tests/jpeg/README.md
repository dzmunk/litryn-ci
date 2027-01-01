# JPEG conformance fixtures

Inputs to `litryn_jpeg_tests` (`tests/test_jpeg.c`), embedded at configure time
(`cmake/Tests.cmake`) so native and Wasm runs read the same bytes. Each is an original Litryn test
pattern under the repository license, no external artwork: pixel (x, y) of a 33×17 image (40×23,
2×9 and 1×1 for the restart, narrow and one-pixel cases, from other seeds) is
`((37x + 11y) mod 256, (5x + 29y + (xy mod 17)) mod 256, b)`, with b a seeded random value on every
third 4×4 cell and `xy mod 256` elsewhere.

They were encoded with Pillow 12.3.0 (libjpeg-turbo): grey, YCbCr 4:4:4, 4:2:2 progressive,
4:2:0 with restarts every 3 blocks, 4:2:0 progressive with restarts every 2, RGB kept by the Adobe
transform 0 (`keep_rgb`), CMYK progressive with Adobe's inversion, 4:2:0 at 2×9 and 1×1; with
ImageMagick 7 for 4:1:1 and 4:4:0 (`-sampling-factor 4x1`, `1x2`). `ycck-adobe.jpg` is the CMYK
file's baseline encoding with the Adobe transform byte set to 2, which libjpeg reads as YCCK.

The test holds each file's SHA-256 and the SHA-256 of the RGBA pixels Pillow decodes from it
(libjpeg-turbo's ISLOW IDCT and fancy upsampling; CMYK as `round(light(c) × light(k) / 255)` of
Pillow's ink values, light being 255 less ink), so the in-tree decoder is held to an independent
one exactly. Malformed, refused and truncated inputs are made from these bytes by the test itself.
