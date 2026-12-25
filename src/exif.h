#ifndef LITRYN_EXIF_H
#define LITRYN_EXIF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A resolution an image file states: on each axis, pixels per `unit` (1 the inch, 2 the
 * centimetre) as the fraction x[0] / x[1] and y[0] / y[1], each part above zero; unit 0 states
 * none. */
typedef struct litryn_image_resolution
{
    unsigned unit;
    uint32_t x[2], y[2];
} litryn_image_resolution;

/* EXIF's orientation (TIFF tag 0x0112 in IFD0, one SHORT, 1 to 8) in the TIFF structure EXIF is
 * (its byte-order mark first: a JPEG's APP1 after "Exif\0\0", a PNG's eXIf chunk whole), or 1: a
 * structure that does not read, or a value out of range, states none, as viewers read it. Reads
 * only within the `count` bytes given; no allocation. */
unsigned litryn_exif_orientation(const unsigned char *tiff, size_t count);

/* EXIF's resolution in the same structure: XResolution and YResolution (0x011A, 0x011B, one
 * RATIONAL each) in IFD0, in its ResolutionUnit (0x0128: 2 the inch, its default, or 3 the
 * centimetre). False, *out unchanged, when either is absent, zero or unreadable, or the unit is
 * another (1 states only an aspect). */
bool litryn_exif_resolution(const unsigned char *tiff, size_t count, litryn_image_resolution *out);

/* XMP's resolution in an XMP packet's text: tiff:XResolution and tiff:YResolution, each an
 * attribute (`tiff:XResolution="300/1"`) or an element's text (`<tiff:XResolution>300/1<`), a
 * fraction or a whole number, in tiff:ResolutionUnit as EXIF's (2, the default, or 3). False, *out
 * unchanged, as for EXIF. Only the `tiff:` prefix is read, as XMP writers spell it. */
bool litryn_xmp_resolution(const unsigned char *text, size_t count, litryn_image_resolution *out);

#endif
