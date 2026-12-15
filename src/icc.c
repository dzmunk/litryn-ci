#include "icc.h"

/* Byte `at` of the profile the parts make, or -1 past its end. */
static int icc_byte(const litryn_icc_parts *icc, size_t at)
{
    for (unsigned k = 0; k < icc->count; ++k)
    {
        if (at < icc->lengths[k])
        {
            return icc->bytes[k][at];
        }
        at -= icc->lengths[k];
    }
    return -1;
}

static bool icc_u32(const litryn_icc_parts *icc, size_t at, uint32_t *out)
{
    uint32_t v = 0;
    for (size_t k = 0; k < 4; ++k)
    {
        const int b = at <= SIZE_MAX - k ? icc_byte(icc, at + k) : -1;
        if (b < 0)
        {
            return false;
        }
        v = (v << 8) | (uint32_t)b;
    }
    *out = v;
    return true;
}

static int32_t s15(uint32_t v)
{
    return v & 0x80000000u ? -(int32_t)(~v) - 1 : (int32_t)v;
}

/* A tag's offset and size, found within the profile; false when absent or past its end. */
static bool icc_tag(const litryn_icc_parts *icc, uint32_t size, const char *name, uint32_t *offset,
                    uint32_t *length)
{
    uint32_t count;
    if (!icc_u32(icc, 128, &count) || count > (size - 132) / 12)
    {
        return false;
    }
    const uint32_t want = ((uint32_t)(unsigned char)name[0] << 24) |
                          ((uint32_t)(unsigned char)name[1] << 16) |
                          ((uint32_t)(unsigned char)name[2] << 8) | (unsigned char)name[3];
    for (uint32_t i = 0; i < count; ++i)
    {
        uint32_t sig, o, l;
        if (!icc_u32(icc, 132 + 12 * (size_t)i, &sig) || !icc_u32(icc, 136 + 12 * (size_t)i, &o) ||
            !icc_u32(icc, 140 + 12 * (size_t)i, &l))
        {
            return false;
        }
        if (sig == want)
        {
            if (o > size || l > size - o)
            {
                return false;
            }
            *offset = o;
            *length = l;
            return true;
        }
    }
    return false;
}

/* Whether a value is within `tolerance` of `expected` (s15Fixed16 units). */
static bool near(int32_t value, int32_t expected, int32_t tolerance)
{
    return value >= expected - tolerance && value <= expected + tolerance;
}

/* The sRGB curve (IEC 61966-2-1) at k / 255, times 65535, rounded. */
static const uint16_t srgb_curve[256] = {
    0,     20,    40,    60,    80,    99,    119,   139,   159,   179,   199,   219,   241,
    264,   288,   313,   340,   367,   396,   427,   458,   491,   526,   562,   599,   637,
    677,   718,   761,   805,   851,   898,   947,   997,   1048,  1101,  1156,  1212,  1270,
    1330,  1391,  1453,  1517,  1583,  1651,  1720,  1790,  1863,  1937,  2013,  2090,  2170,
    2250,  2333,  2418,  2504,  2592,  2681,  2773,  2866,  2961,  3058,  3157,  3258,  3360,
    3464,  3570,  3678,  3788,  3900,  4014,  4129,  4247,  4366,  4488,  4611,  4736,  4864,
    4993,  5124,  5257,  5392,  5530,  5669,  5810,  5953,  6099,  6246,  6395,  6547,  6701,
    6856,  7014,  7174,  7336,  7500,  7666,  7834,  8004,  8177,  8352,  8528,  8708,  8889,
    9072,  9258,  9445,  9635,  9828,  10022, 10219, 10417, 10619, 10822, 11028, 11235, 11446,
    11658, 11873, 12090, 12309, 12530, 12754, 12980, 13209, 13440, 13673, 13909, 14146, 14387,
    14629, 14874, 15122, 15371, 15623, 15878, 16135, 16394, 16656, 16920, 17187, 17456, 17727,
    18001, 18277, 18556, 18837, 19121, 19407, 19696, 19987, 20281, 20577, 20876, 21177, 21481,
    21787, 22096, 22407, 22721, 23038, 23357, 23678, 24002, 24329, 24658, 24990, 25325, 25662,
    26001, 26344, 26688, 27036, 27386, 27739, 28094, 28452, 28813, 29176, 29542, 29911, 30282,
    30656, 31033, 31412, 31794, 32179, 32567, 32957, 33350, 33745, 34143, 34544, 34948, 35355,
    35764, 36176, 36591, 37008, 37429, 37852, 38278, 38706, 39138, 39572, 40009, 40449, 40891,
    41337, 41785, 42236, 42690, 43147, 43606, 44069, 44534, 45002, 45473, 45947, 46423, 46903,
    47385, 47871, 48359, 48850, 49344, 49841, 50341, 50844, 51349, 51858, 52369, 52884, 53401,
    53921, 54445, 54971, 55500, 56032, 56567, 57105, 57646, 58190, 58737, 59287, 59840, 60396,
    60955, 61517, 62082, 62650, 63221, 63795, 64372, 64952, 65535};

/* Whether a tone curve tag is the sRGB curve: a parametric curve of type 3 (or 4 with no offsets)
 * whose parameters are sRGB's within 0.001, or a sampled curve of at least two points that,
 * interpolated, stays within half an 8-bit step of it at every 8-bit input. */
static bool srgb_trc(const litryn_icc_parts *icc, uint32_t offset, uint32_t length)
{
    uint32_t type;
    if (length < 12 || !icc_u32(icc, offset, &type))
    {
        return false;
    }
    if (type == 0x70617261u) /* para */
    {
        uint32_t head;
        if (!icc_u32(icc, offset + 8, &head))
        {
            return false;
        }
        const unsigned function = head >> 16;
        const unsigned params = function == 3 ? 5 : function == 4 ? 7 : 0;
        if (!params || length < 12 + 4 * params)
        {
            return false;
        }
        /* g 2.4, a 1/1.055, b 0.055/1.055, c 1/12.92, d 0.04045, then e and f 0. */
        static const int32_t srgb[7] = {157286, 62119, 3417, 5072, 2651, 0, 0};
        for (unsigned i = 0; i < params; ++i)
        {
            uint32_t v;
            if (!icc_u32(icc, offset + 12 + 4 * i, &v) || !near(s15(v), srgb[i], 66))
            {
                return false;
            }
        }
        return true;
    }
    uint32_t points;
    if (type != 0x63757276u || !icc_u32(icc, offset + 8, &points) || points < 2 ||
        points > (length - 12) / 2) /* curv */
    {
        return false;
    }
    for (uint32_t k = 0; k < 256; ++k)
    {
        /* Position k / 255 among points - 1 intervals, in 1/255ths of an interval. */
        const uint64_t at = (uint64_t)k * (points - 1);
        const uint32_t i = (uint32_t)(at / 255) < points - 1 ? (uint32_t)(at / 255) : points - 2;
        const uint64_t fraction = at - (uint64_t)i * 255;
        const int b0 = icc_byte(icc, offset + 12 + 2 * (size_t)i);
        const int b1 = icc_byte(icc, offset + 13 + 2 * (size_t)i);
        const int b2 = icc_byte(icc, offset + 14 + 2 * (size_t)i);
        const int b3 = icc_byte(icc, offset + 15 + 2 * (size_t)i);
        if (b0 < 0 || b1 < 0 || b2 < 0 || b3 < 0)
        {
            return false;
        }
        const int64_t y0 = (b0 << 8) | b1;
        const int64_t y1 = (b2 << 8) | b3;
        const int64_t value = (y0 * 255 + (y1 - y0) * (int64_t)fraction) / 255;
        if (value < (int64_t)srgb_curve[k] - 128 || value > (int64_t)srgb_curve[k] + 128)
        {
            return false;
        }
    }
    return true;
}

/* Whether the parts make one whole profile that is sRGB: an RGB display profile to XYZ with no
 * lookup tables (A2B, B2A or D2B tags), whose colorants are IEC 61966-2-1's adapted to D50 within
 * 0.001 and whose three curves are the sRGB curve (srgb_trc). Identified by its colorimetry, never
 * by its name; Display P3, Adobe RGB, Rec. 709 and every other profile are not sRGB. */
static bool srgb_profile(const litryn_icc_parts *icc, uint32_t size)
{
    uint32_t space, pcs;
    if (!icc_u32(icc, 16, &space) || space != LITRYN_ICC_RGB || !icc_u32(icc, 20, &pcs) ||
        pcs != 0x58595A20u)
    {
        return false;
    }
    static const char *const tables[] = {"A2B0", "A2B1", "A2B2", "B2A0", "B2A1",
                                         "B2A2", "D2B0", "D2B1", "D2B2", "D2B3"};
    uint32_t offset, length;
    for (size_t t = 0; t < sizeof(tables) / sizeof(tables[0]); ++t)
    {
        if (icc_tag(icc, size, tables[t], &offset, &length))
        {
            return false;
        }
    }
    static const char *const colorants[3] = {"rXYZ", "gXYZ", "bXYZ"};
    static const int32_t srgb[3][3] = {
        {28579, 14582, 913}, {25236, 46982, 6364}, {9377, 3973, 46804}};
    static const char *const curves[3] = {"rTRC", "gTRC", "bTRC"};
    for (size_t c = 0; c < 3; ++c)
    {
        if (!icc_tag(icc, size, colorants[c], &offset, &length) || length < 20)
        {
            return false;
        }
        for (size_t axis = 0; axis < 3; ++axis)
        {
            uint32_t v;
            if (!icc_u32(icc, offset + 8 + 4 * axis, &v) || !near(s15(v), srgb[c][axis], 66))
            {
                return false;
            }
        }
        if (!icc_tag(icc, size, curves[c], &offset, &length) || !srgb_trc(icc, offset, length))
        {
            return false;
        }
    }
    return true;
}

litryn_icc_verdict litryn_icc_judge(const litryn_icc_parts *icc, litryn_icc_space space,
                                    uint32_t *size)
{
    uint32_t version, kind, data, pcs, signature, count;
    *size = 0;
    if (!icc->count || icc->seen != icc->count || !icc_u32(icc, 0, size) || *size < 132 ||
        *size > icc->total || !icc_u32(icc, 36, &signature) || signature != 0x61637370u ||
        !icc_u32(icc, 8, &version) || !icc_u32(icc, 12, &kind) || !icc_u32(icc, 16, &data) ||
        !icc_u32(icc, 20, &pcs) || !icc_u32(icc, 128, &count) || count > (*size - 132) / 12)
    {
        return LITRYN_ICC_REFUSED;
    }
    /* Input, display, output and colour space profiles; v2 and v4, which PDF 1.7 carries. */
    const bool usable = (kind == 0x73636E72u || kind == 0x6D6E7472u || kind == 0x70727472u ||
                         kind == 0x73706163u) &&
                        (version >> 24 == 2 || version >> 24 == 4) &&
                        (pcs == 0x58595A20u || pcs == 0x4C616220u) && data == (uint32_t)space;
    if (!usable)
    {
        return LITRYN_ICC_REFUSED;
    }
    return space == LITRYN_ICC_RGB && srgb_profile(icc, *size) ? LITRYN_ICC_SRGB
                                                               : LITRYN_ICC_PROFILE;
}

uint32_t litryn_icc_version(const litryn_icc_parts *icc)
{
    uint32_t version;
    return icc_u32(icc, 8, &version) ? version : 0;
}

bool litryn_icc_version_pdfx(uint32_t version)
{
    return version >> 24 == 2 || (version >> 24 == 4 && (version >> 20 & 0xFu) <= 4);
}

bool litryn_icc_version_pdfx_newer(uint32_t version)
{
    return version >> 24 == 4 && (version >> 20 & 0xFu) >= 3 && (version >> 20 & 0xFu) <= 4;
}
