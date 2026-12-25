/* The lengths the editor writes (src/source_length.h): how one is spelled, the unit of the call it
 * goes into, and what a drag, an arrow key and an object carried onto its page make of a value. */
#include "publishing.h"
#include "source_length.h"
#include "test.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum
{
    NONE = LITRYN_PUBLISHING_UNIT_DERIVED,
    INCH = LITRYN_PUBLISHING_UNIT_IN,
    MM = LITRYN_PUBLISHING_UNIT_MM,
    CM = LITRYN_PUBLISHING_UNIT_CM,
    PT = LITRYN_PUBLISHING_UNIT_PT,
    PC = LITRYN_PUBLISHING_UNIT_PC
};

/* `1.5in`, `-2mm` or a fraction, `1in / 3`. */
static bool value_of(const char *text, litryn_quantity_length *out)
{
    static const struct
    {
        const char *name;
        litryn_u64 numerator, denominator; /* In inches. */
    } units[] = {{"in", 1, 1}, {"mm", 5, 127}, {"cm", 50, 127}, {"pt", 1, 72}, {"pc", 1, 6}};

    const bool negative = *text == '-';
    litryn_u64 numerator = 0;
    litryn_u64 denominator = 1;
    bool point = false;
    const char *at = text + negative;
    for (; (*at >= '0' && *at <= '9') || *at == '.'; ++at)
    {
        if (*at == '.')
        {
            point = true;
            continue;
        }
        numerator = numerator * 10 + (litryn_u64)(*at - '0');
        denominator *= point ? 10 : 1;
    }
    size_t unit = 0;
    while (unit < sizeof(units) / sizeof(units[0]) && strncmp(at, units[unit].name, 2))
    {
        ++unit;
    }
    CHECK(unit < sizeof(units) / sizeof(units[0]));
    denominator *= at[2] ? strtoull(at + 5, NULL, 10) : 1;
    litryn_quantity_outcome outcome;
    litryn_quantity value;
    CHECK(litryn_quantity_scalar(numerator * units[unit].numerator,
                                 denominator * units[unit].denominator, negative, &outcome,
                                 &value) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_EVALUATED);
    *out = (litryn_quantity_length){.absolute = value.as.scalar, .em = {0, 1, false}};
    return true;
}

static bool spelled_as(litryn_quantity_length value, unsigned typed, unsigned own,
                       const char *expected)
{
    char text[64] = {0};
    CHECK(litryn_form_length(text, sizeof(text), value, typed, own) == LITRYN_OK);
    if (strcmp(text, expected))
    {
        fprintf(stderr, "wrote %s, expected %s\n", text, expected);
    }
    CHECK(!strcmp(text, expected));
    return true;
}

/* The unit typed, then the call's own where the value is a short decimal of it, then points,
 * millimetres and inches, then the exact quotient. */
static bool lengths_are_spelled(void)
{
    static const struct
    {
        const char *value;
        unsigned typed, own;
        const char *text;
    } rows[] = {
        {"8.5in", INCH, NONE, "8.5in"},
        {"8.5in", NONE, NONE, "612pt"},
        {"8.5in", NONE, INCH, "8.5in"},
        {"8.5in", NONE, MM, "215.9mm"},
        {"8.5in", PT, INCH, "612pt"},
        {"1cm", NONE, CM, "1cm"},
        {"1pc", NONE, PC, "1pc"},
        {"1mm", PT, NONE, "1mm"},
        {"1in / 3", NONE, INCH, "24pt"}, /* No decimal of an inch. */
        {"1in / 7", NONE, MM, "1in / 7"},
        {"0.1234in", NONE, INCH, "0.1234in"},
        {"0.123456in", INCH, MM, "0.123456in"}, /* A person's own decimal, however long. */
        {"0in", NONE, MM, "0mm"},
        {"-0.5in", NONE, INCH, "-0.5in"},
        {"-1in / 7", NONE, INCH, "-1in / 7"},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        litryn_quantity_length value;
        CHECK(value_of(rows[i].value, &value) &&
              spelled_as(value, rows[i].typed, rows[i].own, rows[i].text));
    }
    char text[64];
    litryn_quantity_length value;
    CHECK(value_of("1in", &value));
    CHECK(litryn_form_length(text, 3, value, INCH, NONE) == LITRYN_ERROR_LIMIT);
    value.em = (litryn_quantity_rational){1, 2, false};
    CHECK(litryn_form_length(text, sizeof(text), value, INCH, NONE) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    puts("PASS lengths: the unit typed, the call's own, points, millimetres, inches, a quotient");
    return true;
}

/* The unit of a call's length: its own where it has one, else the call's first, else points; what
 * a string, a comment, a literal group, Content or a name spells is no length. `<` and `>` stand
 * round the value asked for. */
static bool units_are_the_calls(void)
{
    static const struct
    {
        const char *call;
        unsigned unit;
    } rows[] = {
        {"(x: <36pt>, y: 1in)", PT},
        {"(x: <>, y: 1in, width: 5mm)", INCH},
        {"(x: <2em>, y: 10mm)", MM},
        {"(x: <1em + 2mm>, y: 1in)", MM},
        {"(x: <margin>, y: .5in)", INCH},
        {"(x: <3>, y: 50%, width: 2pc)", PC},
        {"(<>offset: (x: 1cm, y: 1in))", CM},
        {"(<>fill: red, alt: \"3in wide\")", PT},
        {"(<>alt: \"a \\\" 3in\", width: 1cm)", CM},
        {"(<>-- 5mm\n y: 1pc)", PC},
        {"(<>name: [[5mm]], width: 1cm)", CM},
        {"(<>name: [=[5mm]]]=], width: 1cm)", CM},
        {"(<>text: {5mm {6in}}, width: 1cm)", CM},
        {"(<>w3in: 4cm)", CM},
        {"(<>w: 4inner, y: 2pt)", PT},
        {"(<>)", PT},
        {"<>", PT},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        char bytes[128];
        size_t length = 0;
        size_t marks[2] = {0};
        for (const char *p = rows[i].call; *p; ++p)
        {
            if (*p == '<' || *p == '>')
            {
                marks[*p == '>'] = length;
                continue;
            }
            bytes[length++] = *p;
        }
        litryn_source *source;
        CHECK(litryn_source_create(litryn_allocator_system(), bytes, length, &source) == LITRYN_OK);
        const litryn_authored_origin value = {.start = marks[0], .length = marks[1] - marks[0]};
        const litryn_authored_origin list = {.length = length};
        const unsigned unit = litryn_form_unit(source, 1, value, list);
        if (unit != rows[i].unit)
        {
            fprintf(stderr, "%s: unit %u, expected %u\n", rows[i].call, unit, rows[i].unit);
        }
        CHECK(unit == rows[i].unit);
        litryn_source_destroy(source);
    }
    puts("PASS a call's unit: the length's own, its first, points; no text, comment or name");
    return true;
}

typedef struct settled
{
    unsigned given; /* A litryn_form_given. */
    unsigned unit;
    const char *before; /* NULL for a value made anew. */
    const char *value;
    const char *text;
    bool positive;
} settled;

/* A value as one so given is written: its unit's nearest step, whole steps from where it was, or
 * the first step at or past it. */
static bool values_settle(void)
{
    enum
    {
        EXACT = LITRYN_FORM_EXACT,
        DRAGGED = LITRYN_FORM_DRAGGED,
        NUDGED = LITRYN_FORM_NUDGED,
        REACHED = LITRYN_FORM_REACHED
    };

    static const settled rows[] = {
        {EXACT, INCH, "1in", "1.2345in", "1.2345in", false},
        {DRAGGED, INCH, "3.89in", "3.8903in", "3.89in", false},
        {DRAGGED, INCH, "3.89in", "3.897in", "3.9in", false},
        {DRAGGED, PT, NULL, "1.125pt", "1pt", false},
        {DRAGGED, PT, NULL, "1.5pt", "2pt", false},
        {DRAGGED, PT, NULL, "-1.5pt", "-2pt", false},
        {DRAGGED, MM, "50mm", "50.2mm", "50mm", false},
        {DRAGGED, MM, "50mm", "50.26mm", "50.5mm", false},
        {DRAGGED, CM, "1cm", "1.03cm", "1.05cm", false},
        {DRAGGED, PC, "6pc", "6.04pc", "6pc", false},
        {DRAGGED, PC, "6pc", "6.06pc", "6.1pc", false},
        /* Between two steps, it stays until it moves half of one. */
        {DRAGGED, INCH, "1.234in", "1.236in", "1.234in", false},
        {DRAGGED, INCH, "1.234in", "1.244in", "1.24in", false},
        {DRAGGED, INCH, "1in / 3", "0.35in", "0.35in", false},
        /* An arrow key's sixty-fourth of an inch and its eighth, in each unit. */
        {NUDGED, INCH, "3.89in", "3.905625in", "3.91in", false},
        {NUDGED, INCH, "3.89in", "4.015in", "4.02in", false},
        {NUDGED, PT, "36pt", "37.125pt", "37pt", false},
        {NUDGED, PT, "36pt", "27pt", "27pt", false},
        {NUDGED, MM, "50mm", "50.4mm", "50.5mm", false},
        {NUDGED, CM, "5cm", "5.04cm", "5.05cm", false},
        {NUDGED, PC, "6pc", "6.09375pc", "6.1pc", false},
        /* Less than a step is one, and a value between two steps keeps its place there. */
        {NUDGED, INCH, "1in", "1.001in", "1.01in", false},
        {NUDGED, INCH, "1in", "0.999in", "0.99in", false},
        {NUDGED, INCH, "1.234in", "1.25in", "1.254in", false},
        {NUDGED, INCH, "1in / 3", "0.349in", "0.35in", false},
        {REACHED, INCH, "1in", "1.231in", "1.24in", false},
        {REACHED, INCH, "1in", "0.769in", "0.76in", false},
        {REACHED, INCH, "1in", "1.25in", "1.25in", false},
        {REACHED, MM, "-20mm", "3.1mm", "3.5mm", false},
        {DRAGGED, INCH, "0.5in", "0.002in", "0.01in", true},
        {DRAGGED, PT, NULL, "-3pt", "1pt", true},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        litryn_quantity_length before;
        litryn_quantity_length value;
        CHECK((!rows[i].before || value_of(rows[i].before, &before)) &&
              value_of(rows[i].value, &value));
        CHECK(litryn_form_settle((litryn_form_given)rows[i].given, rows[i].unit,
                                 rows[i].before ? &before : NULL, rows[i].positive,
                                 &value) == LITRYN_OK);
        if (!spelled_as(value, rows[i].unit, rows[i].unit, rows[i].text))
        {
            fprintf(stderr, "settled %zu: %s to %s\n", i, rows[i].before ? rows[i].before : "new",
                    rows[i].value);
            return false;
        }
    }
    litryn_quantity_length value;
    CHECK(value_of("1in", &value));
    CHECK(litryn_form_settle(LITRYN_FORM_DRAGGED, NONE, NULL, false, &value) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    CHECK(litryn_form_settle(LITRYN_FORM_GIVEN_COUNT, INCH, NULL, false, &value) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    value.em = (litryn_quantity_rational){1, 1, false};
    CHECK(litryn_form_settle(LITRYN_FORM_DRAGGED, INCH, NULL, false, &value) ==
          LITRYN_ERROR_INVALID_ARGUMENT);
    puts("PASS settled lengths: dragged, nudged, reached and exact, in every unit");
    return true;
}

static bool moved_by(litryn_quantity_length *value, litryn_quantity_length by, bool back)
{
    litryn_quantity_outcome outcome;
    litryn_quantity sum;
    CHECK(litryn_quantity_binary(
              (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = *value},
              (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = by},
              back ? LITRYN_AUTHORED_OPERATOR_SUBTRACT : LITRYN_AUTHORED_OPERATOR_ADD, &outcome,
              &sum) == LITRYN_OK &&
          outcome == LITRYN_QUANTITY_EVALUATED);
    *value = sum.as.length;
    return true;
}

/* An arrow key moves every time, and as many presses back give the first value again, whatever
 * decimal of whichever unit it was. */
static bool nudges_return(void)
{
    static const char *const starts[] = {"0in",  "1in",      "3.4062in", "-0.255in", "86.5mm",
                                         "-3mm", "12.345cm", "245.25pt", "-7pt",     "11.07pc"};
    static const char *const keys[] = {"0.015625in", "0.125in", "0.001in"};
    static const unsigned units[] = {INCH, MM, CM, PT, PC};
    size_t pressed = 0;
    for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); ++i)
    {
        for (size_t u = 0; u < sizeof(units) / sizeof(units[0]); ++u)
        {
            litryn_quantity_length start;
            CHECK(value_of(starts[i], &start));
            if (!litryn_form_fits(start, units[u]))
            {
                continue;
            }
            for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); ++k)
            {
                litryn_quantity_length by;
                CHECK(value_of(keys[k], &by));
                litryn_quantity_length at = start;
                for (unsigned press = 0; press < 48; ++press)
                {
                    const litryn_quantity_length before = at;
                    CHECK(moved_by(&at, by, press >= 24));
                    CHECK(litryn_form_settle(LITRYN_FORM_NUDGED, units[u], &before, false, &at) ==
                          LITRYN_OK);
                    CHECK(!litryn_quantity_length_same(at, before) &&
                          litryn_form_fits(at, units[u]));
                    ++pressed;
                }
                CHECK(litryn_quantity_length_same(at, start));
            }
        }
    }
    CHECK(pressed > 1000);
    puts("PASS arrow keys: every press moves, and as many back return to the first value");
    return true;
}

/* x, y, width and height changed together: the edge or the centre that stands does, and each value
 * goes in its own unit. */
static bool boxes_settle(void)
{
    static const struct
    {
        const char *what;
        litryn_form_given given;
        const char *before[4]; /* NULL for a box made anew. */
        const char *after[4];
        unsigned units[4];
        const char *text[4];
        bool run;
    } rows[] = {
        {"moved",
         LITRYN_FORM_DRAGGED,
         {"1in", "2in", "3in", "4in"},
         {"1.256in", "1.9in", "3in", "4in"},
         {INCH, INCH, INCH, INCH},
         {"1.26in", "1.9in", "3in", "4in"},
         false},
        {"its right edge dragged",
         LITRYN_FORM_DRAGGED,
         {"1in", "2in", "3in", "4in"},
         {"1in", "2in", "3.127in", "4in"},
         {INCH, INCH, INCH, INCH},
         {"1in", "2in", "3.13in", "4in"},
         false},
        {"its left edge dragged: the right one stands",
         LITRYN_FORM_DRAGGED,
         {"1in", "2in", "3.255in", "4in"},
         {"0.873in", "2in", "3.382in", "4in"},
         {INCH, INCH, INCH, INCH},
         {"0.87in", "2in", "3.385in", "4in"},
         false},
        {"its corner dragged about the centre",
         LITRYN_FORM_DRAGGED,
         {"10mm", "10mm", "20mm", "20mm"},
         {"8.2mm", "9mm", "23.6mm", "22mm"},
         {MM, MM, MM, MM},
         {"8mm", "9mm", "24mm", "22mm"},
         false},
        {"in two units, each its own",
         LITRYN_FORM_DRAGGED,
         {"72pt", "2in", "1in", "36pt"},
         {"90.4pt", "1.996in", "1in", "36pt"},
         {PT, INCH, INCH, PT},
         {"90pt", "2in", "1in", "36pt"},
         false},
        {"dragged to nothing",
         LITRYN_FORM_DRAGGED,
         {"1in", "1in", "1in", "1in"},
         {"1in", "1in", "0.001in", "1in"},
         {INCH, INCH, INCH, INCH},
         {"1in", "1in", "0.01in", "1in"},
         false},
        {"drawn: both its edges where they were pointed at",
         LITRYN_FORM_DRAGGED,
         {NULL, NULL, NULL, NULL},
         {"36.4pt", "10.6pt", "20.3pt", "30.2pt"},
         {PT, PT, PT, PT},
         {"36pt", "11pt", "21pt", "30pt"},
         false},
        {"a line's start dragged: its end stands",
         LITRYN_FORM_DRAGGED,
         {"1in", "1in", "2in", "0in"},
         {"1.252in", "0.75in", "1.748in", "0.25in"},
         {INCH, INCH, INCH, INCH},
         {"1.25in", "0.75in", "1.75in", "0.25in"},
         true},
        {"one size follows the other",
         LITRYN_FORM_DRAGGED,
         {"1in", "1in", "2in", "1in"},
         {"1in", "1in", "2.128in", "1.064in"},
         {INCH, INCH, INCH, NONE},
         {"1in", "1in", "2.13in", "1.064in"},
         false},
        {"exact",
         LITRYN_FORM_EXACT,
         {"1in", "1in", "2in", "1in"},
         {"1.0001in", "1in", "2.1234in", "1in"},
         {INCH, INCH, INCH, INCH},
         {"1.0001in", "1in", "2.1234in", "1in"},
         false},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        litryn_quantity_length before[4];
        litryn_quantity_length box[4];
        litryn_form_box how = {.given = rows[i].given, .run = rows[i].run};
        for (size_t k = 0; k < 4; ++k)
        {
            CHECK((!rows[i].before[k] || value_of(rows[i].before[k], &before[k])) &&
                  value_of(rows[i].after[k], &box[k]));
            how.before[k] = rows[i].before[k] ? &before[k] : NULL;
            how.units[k] = rows[i].units[k];
        }
        CHECK(litryn_form_settle_box(&how, box) == LITRYN_OK);
        for (size_t k = 0; k < 4; ++k)
        {
            const unsigned unit = rows[i].units[k] == NONE ? (unsigned)INCH : rows[i].units[k];
            if (!spelled_as(box[k], unit, unit, rows[i].text[k]))
            {
                fprintf(stderr, "%s: value %zu\n", rows[i].what, k);
                return false;
            }
        }
    }
    puts("PASS boxes: moved, resized at an edge, a corner and about the centre, drawn, a line");
    return true;
}

/* A size that holds a curve is a decimal, never less than the curve. */
static bool covers_hold(void)
{
    static const struct
    {
        const char *value;
        unsigned unit;
        const char *text;
    } rows[] = {
        {"3in", INCH, "3in"},          {"169in / 48", INCH, "253.5pt"}, /* A decimal already, of
                                                                           points. */
        {"25in / 7", INCH, "3.572in"}, {"25in / 7", MM, "90.75mm"},     {"25in / 7", PT, "257.2pt"},
        {"100in / 7", CM, "36.29cm"},  {"100in / 7", PC, "85.72pc"},
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        litryn_quantity_length value;
        CHECK(value_of(rows[i].value, &value) &&
              litryn_form_cover(rows[i].unit, &value) == LITRYN_OK &&
              spelled_as(value, NONE, rows[i].unit, rows[i].text));
    }
    puts("PASS sizes that hold a curve: a decimal at its extreme or just past it");
    return true;
}

int main(void)
{
    return lengths_are_spelled() && units_are_the_calls() && values_settle() && nudges_return() &&
                   boxes_settle() && covers_hold()
               ? 0
               : 1;
}
