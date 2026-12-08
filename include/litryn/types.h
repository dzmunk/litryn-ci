#ifndef LITRYN_TYPES_H
#define LITRYN_TYPES_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

/* Memory sizes/indices use size_t; fixed-width values are for explicit IDs/data. */
typedef uint8_t litryn_u8;
typedef uint16_t litryn_u16;
typedef uint32_t litryn_u32;
typedef uint64_t litryn_u64;
typedef int8_t litryn_i8;
typedef int16_t litryn_i16;
typedef int32_t litryn_i32;
typedef int64_t litryn_i64;

_Static_assert(CHAR_BIT == 8, "word requires eight-bit bytes");

#endif
