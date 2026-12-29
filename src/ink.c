#include "ink.h"
#include <stdint.h>
#include <string.h>

bool litryn_ink_equal(const litryn_ink *a, const litryn_ink *b)
{
    return a->space == b->space && a->flags == b->flags && a->spot == b->spot &&
           !memcmp(a->value, b->value, sizeof(a->value));
}

bool litryn_spot_ink_equal(const litryn_spot_ink *a, const litryn_spot_ink *b)
{
    return !strcmp(a->name, b->name) && !memcmp(a->fallback, b->fallback, sizeof(a->fallback));
}

static litryn_u64 mix(litryn_u64 hash, litryn_u32 byte)
{
    return (hash ^ (byte & 0xffu)) * UINT64_C(0x100000001b3);
}

litryn_u64 litryn_spot_digest(const litryn_spot_ink *ink)
{
    litryn_u64 hash = UINT64_C(0xcbf29ce484222325);
    size_t length = 0;
    do
    {
        hash = mix(hash, (unsigned char)ink->name[length]); /* Its end too. */
    } while (ink->name[length++]);
    for (size_t i = 0; i < 4; ++i)
    {
        hash = mix(mix(hash, ink->fallback[i]), ink->fallback[i] >> 8);
    }
    return hash ? hash : 1;
}

size_t litryn_spot_find(const litryn_spot_ink *inks, size_t count, litryn_u64 digest)
{
    for (size_t i = 0; i < count; ++i)
    {
        if (inks[i].digest == digest)
        {
            return i;
        }
    }
    return SIZE_MAX;
}

/* round(255 (1 - a)(1 - b)) half up, each share over LITRYN_INK_ONE squared: at most 5.1e18. */
static litryn_u32 level(litryn_u64 a, litryn_u64 b)
{
    const litryn_u64 one = (litryn_u64)LITRYN_INK_ONE * LITRYN_INK_ONE;
    return (litryn_u32)((510u * (one - a) * (one - b) + one * one) / (2u * one * one));
}

/* Fixed point 2^-30, floor division: every step is an integer operation, the same on every host. */
#define FIXED 30
#define ONE_FIXED ((int64_t)1 << FIXED)

static int64_t floor_div(int64_t n, int64_t d)
{
    const int64_t q = n / d;
    return q * d > n ? q - 1 : q;
}

/* sRGB's transfer: the least linear value, in 2^-30, that encodes to v (1..255) once rounded,
 * ((v - 0.5) / 255) decoded and rounded up. */
static const litryn_u32 encoded_from[255] = {
    162955u,     488865u,     814775u,     1140684u,    1466594u,    1792503u,    2118413u,
    2444323u,    2770232u,    3096142u,    3423413u,    3768039u,    4132097u,    4515888u,
    4919706u,    5343839u,    5788569u,    6254172u,    6740919u,    7249076u,    7778904u,
    8330659u,    8904593u,    9500955u,    10119986u,   10761928u,   11427015u,   12115482u,
    12827556u,   13563464u,   14323428u,   15107668u,   15916401u,   16749839u,   17608196u,
    18491677u,   19400491u,   20334839u,   21294924u,   22280943u,   23293093u,   24331568u,
    25396561u,   26488261u,   27606856u,   28752533u,   29925475u,   31125865u,   32353884u,
    33609709u,   34893519u,   36205488u,   37545791u,   38914599u,   40312084u,   41738413u,
    43193756u,   44678277u,   46192143u,   47735516u,   49308558u,   50911430u,   52544293u,
    54207303u,   55900618u,   57624393u,   59378784u,   61163943u,   62980023u,   64827175u,
    66705550u,   68615295u,   70556560u,   72529490u,   74534232u,   76570931u,   78639731u,
    80740774u,   82874202u,   85040158u,   87238780u,   89470208u,   91734581u,   94032036u,
    96362709u,   98726737u,   101124254u,  103555395u,  106020294u,  108519082u,  111051891u,
    113618853u,  116220098u,  118855756u,  121525955u,  124230823u,  126970489u,  129745078u,
    132554717u,  135399531u,  138279645u,  141195183u,  144146268u,  147133023u,  150155571u,
    153214032u,  156308527u,  159439178u,  162606103u,  165809422u,  169049253u,  172325714u,
    175638923u,  178988996u,  182376050u,  185800200u,  189261562u,  192760250u,  196296378u,
    199870060u,  203481409u,  207130538u,  210817558u,  214542582u,  218305720u,  222107084u,
    225946782u,  229824925u,  233741622u,  237696982u,  241691113u,  245724123u,  249796119u,
    253907208u,  258057497u,  262247092u,  266476098u,  270744621u,  275052765u,  279400635u,
    283788335u,  288215968u,  292683638u,  297191447u,  301739498u,  306327892u,  310956732u,
    315626118u,  320336152u,  325086933u,  329878562u,  334711139u,  339584763u,  344499534u,
    349455548u,  354452906u,  359491705u,  364572043u,  369694016u,  374857722u,  380063258u,
    385310719u,  390600201u,  395931801u,  401305613u,  406721733u,  412180255u,  417681272u,
    423224881u,  428811173u,  434440243u,  440112183u,  445827087u,  451585046u,  457386153u,
    463230501u,  469118179u,  475049280u,  481023896u,  487042115u,  493104030u,  499209730u,
    505359304u,  511552844u,  517790437u,  524072174u,  530398142u,  536768431u,  543183129u,
    549642323u,  556146102u,  562694552u,  569287762u,  575925819u,  582608808u,  589336816u,
    596109930u,  602928236u,  609791819u,  616700765u,  623655160u,  630655087u,  637700632u,
    644791880u,  651928915u,  659111820u,  666340680u,  673615579u,  680936599u,  688303824u,
    695717337u,  703177221u,  710683558u,  718236430u,  725835919u,  733482108u,  741175078u,
    748914910u,  756701686u,  764535486u,  772416391u,  780344482u,  788319840u,  796342544u,
    804412675u,  812530311u,  820695534u,  828908421u,  837169053u,  845477508u,  853833866u,
    862238203u,  870690600u,  879191134u,  887739884u,  896336926u,  904982339u,  913676200u,
    922418587u,  931209576u,  940049244u,  948937669u,  957874926u,  966861092u,  975896244u,
    984980456u,  994113805u,  1003296367u, 1012528218u, 1021809431u, 1031140083u, 1040520249u,
    1049950002u, 1059429419u, 1068958573u};

/* CIE's inverse of f for Lab, of f = n / 2900000: the cube above 6/29, else the line below it. */
static int64_t lab_inverse(int64_t n)
{
    if (n > 600000)
    {
        const int64_t f = floor_div(n * ONE_FIXED, 2900000);
        return floor_div(floor_div(f * f, ONE_FIXED) * f, ONE_FIXED);
    }
    return floor_div(108 * (n - 400000) * ONE_FIXED, (int64_t)841 * 2900000);
}

static litryn_u32 lab_preview(const litryn_ink *ink)
{
    /* f(Y) = (L + 16) / 116, f(X) = f(Y) + a / 500, f(Z) = f(Y) - b / 200, over 2900000. */
    const int64_t l = ink->value[0], a = (int64_t)ink->value[1] - LITRYN_INK_LAB_OFFSET,
                  b = (int64_t)ink->value[2] - LITRYN_INK_LAB_OFFSET;
    const int64_t fy = 250 * (l + 1600);
    /* D50 white, as the PDF's /Lab space states it: X 0.9642, Y 1, Z 0.8249. */
    const int64_t xyz[3] = {floor_div(lab_inverse(fy + 58 * a) * 9642, 10000), lab_inverse(fy),
                            floor_div(lab_inverse(fy - 145 * b) * 8249, 10000)};
    /* XYZ under D50 to linear sRGB, Bradford-adapted to D65, to 10^-7. */
    static const int64_t matrix[3][3] = {{31338561, -16168667, -4906146},
                                         {-9787684, 19161415, 334540},
                                         {719453, -2289914, 14052427}};
    litryn_u32 rgb = 0;
    for (size_t row = 0; row < 3; ++row)
    {
        int64_t linear = floor_div(
            matrix[row][0] * xyz[0] + matrix[row][1] * xyz[1] + matrix[row][2] * xyz[2], 10000000);
        linear = linear < 0 ? 0 : linear > ONE_FIXED ? ONE_FIXED : linear;
        litryn_u32 encoded = 0;
        while (encoded < 255 && (int64_t)encoded_from[encoded] <= linear)
        {
            ++encoded;
        }
        rgb |= encoded << (16 - 8 * row);
    }
    return rgb;
}

litryn_u32 litryn_ink_preview(const litryn_ink *ink, const litryn_u16 fallback[4])
{
    const litryn_u64 one = LITRYN_INK_ONE;
    litryn_u64 cmyk[4] = {0};
    switch (ink->space)
    {
        case LITRYN_INK_GRAY:
            cmyk[3] = ink->value[0] * one;
            break;
        case LITRYN_INK_CMYK:
            for (size_t i = 0; i < 4; ++i)
            {
                cmyk[i] = ink->value[i] * one;
            }
            break;
        case LITRYN_INK_SPOT:
            for (size_t i = 0; fallback && i < 4; ++i)
            {
                cmyk[i] = (litryn_u64)fallback[i] * ink->value[0];
            }
            break;
        case LITRYN_INK_REGISTRATION:
            for (size_t i = 0; i < 4; ++i)
            {
                cmyk[i] = ink->value[0] * one;
            }
            break;
        case LITRYN_INK_LAB:
            return lab_preview(ink);
        default:
            return 0;
    }
    return level(cmyk[0], cmyk[3]) << 16 | level(cmyk[1], cmyk[3]) << 8 | level(cmyk[2], cmyk[3]);
}
