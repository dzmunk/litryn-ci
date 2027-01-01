#ifndef LITRYN_COUNTED_DEPTH_CHECKS_H
#define LITRYN_COUNTED_DEPTH_CHECKS_H
/* Included by test_publication_locality.c after counted_work_checks.h. */

/* Work by depth: whatever can hold itself, directly or through what it holds, grows evenly with its
 * levels up to the 16th, to open and for a letter typed in the innermost. What a level costs more
 * than once an enclosing level does too, which doubles the cost with every level, and that no
 * length of a text shows.
 *
 * The commands come from the catalogue (command_names.h): each whose body holds it again, by the
 * shortest way there (a list by its item, an item by its list). One more command that holds itself
 * is tested without a word here, written `\name{…}` unless depth_openings has another form. What is
 * no command and holds itself is written out (depth_written). */
#include "command_names.h"
#include "test_file.h"

#if defined(__linux__)
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

enum
{
    DEPTHS = 4,      /* 2, 4, 8 and 16 levels (depth_levels). */
    DEPTH_STEPS = 8, /* The most commands on the way from one back to itself. */
    DEPTH_COMMANDS = 128,
    DEPTH_TEXT = 1 << 16
};

/* Instructions of this process, where the system lets it count them; else its processor time in
 * nanoseconds, which the machine's other work disturbs and which goes on in steps, of a millisecond
 * on some: the least of several runs, held to a wider bound. */
static int depth_counter = -1;
static litryn_u64 depth_step; /* The time's step. */

static litryn_u64 depth_count(void);

static void depth_count_open(void)
{
#if defined(__linux__)
    struct perf_event_attr attributes = {.type = PERF_TYPE_HARDWARE,
                                         .size = sizeof(attributes),
                                         .config = PERF_COUNT_HW_INSTRUCTIONS,
                                         .exclude_kernel = 1,
                                         .exclude_hv = 1};
    depth_counter = (int)syscall(SYS_perf_event_open, &attributes, 0, -1, -1, 0);
#endif
    const litryn_u64 from = depth_count();
    while (depth_counter < 0 && !depth_step)
    {
        depth_step = depth_count() - from;
    }
}

static litryn_u64 depth_count(void)
{
#if defined(__linux__)
    litryn_u64 count = 0;
    if (depth_counter >= 0 && read(depth_counter, &count, sizeof(count)) == (ssize_t)sizeof(count))
    {
        return count;
    }
#endif
    return (litryn_u64)clock() * (1000000000u / CLOCKS_PER_SEC);
}

typedef struct depth_text
{
    char bytes[DEPTH_TEXT];
    size_t length;
} depth_text;

static bool depth_put(depth_text *t, const char *s)
{
    const size_t n = strlen(s);
    CHECK(n < sizeof(t->bytes) - t->length);
    memcpy(t->bytes + t->length, s, n + 1);
    t->length += n;
    return true;
}

static bool depth_put_numbered(depth_text *t, const char *before, size_t number, const char *after)
{
    char digits[24];
    snprintf(digits, sizeof(digits), "%zu", number);
    return depth_put(t, before) && depth_put(t, digits) && depth_put(t, after);
}

/* How a command is written that needs more than its name and a body. */
static const struct
{
    const char *name, *open;
} depth_openings[] = {{"group", "\\group(arrange: column, gap: 1mm){"},
                      {"frame", "\\frame(width: 60mm, height: 60mm){"},
                      {"color", "\\color(black){"},
                      {"align", "\\align(center){"},
                      {"block", "\\block(end-indent: 0.1mm){"},
                      {"format", "\\format(tracking: 0.01em){"},
                      {"link", "\\link(\"https://example.org\"){"}};

/* What the language lets stand in itself less than 16 deep. */
static const struct
{
    const char *name;
    size_t most;
} depth_limits[] = {{"list", 8},
                    {"item", 8},
                    {"group", 15},
                    {"group fitted", 15},
                    {"group clipped", 15},
                    {"group see-through", 15},
                    {"group row in column", 7},
                    {"union", 7},
                    {"intersect", 7},
                    {"subtract", 7},
                    {"value", 14}};

/* The `k`th of the DEPTHS numbers of levels tested: each twice the one before, up to the most. A
 * level is `steps` commands, of which no text takes more than 32 in one another. */
static size_t depth_levels(const char *name, size_t steps, size_t k)
{
    size_t most = steps > 1 ? 31 / steps : 16;
    for (size_t i = 0; i < sizeof(depth_limits) / sizeof(*depth_limits); ++i)
    {
        most = strcmp(depth_limits[i].name, name) ? most : depth_limits[i].most;
    }
    const size_t levels = (size_t)(most > 8 ? 2 : 1) << k;
    return levels < most ? levels : most;
}

/* Problems of a text that is set all the same, its lines too narrow or too high for so many levels:
 * 3091, 4040, 4043. */
static bool depth_set(size_t code)
{
    return code == 3091 || code == 4040 || code == 4043;
}

/* The commands whose bodies the catalogue lets hold them again and that are refused there for what
 * they are. */
static const char *const depth_refused[] = {"heading", "figure", "caption",  "table",
                                            "row",     "cell",   "footnote", "endnote"};

#define DEPTH_SHAPE "\\rectangle(width: 3mm, height: 2mm)"

/* What stands in a command's body before the next level (`child`), or as the innermost (NULL). The
 * letter is typed before "Zq". */
static bool depth_body(depth_text *t, const litryn_built_in_command *c,
                       const litryn_built_in_command *child)
{
    const unsigned holds = (unsigned)c->holds;
    if (holds & LITRYN_STANDS_CELL)
    {
        return depth_put(t, child ? "beside | " : "Zq | beside");
    }
    if (holds & LITRYN_STANDS_INLINE)
    {
        const unsigned within = LITRYN_STANDS_INLINE | LITRYN_STANDS_FOOTNOTE |
                                LITRYN_STANDS_ENDNOTE | LITRYN_STANDS_PICTURE | LITRYN_STANDS_SHAPE;
        return depth_put(t, !child                             ? "Zq"
                            : (unsigned)child->stands & within ? "beside "
                                                               : "beside\n\n");
    }
    if (holds & LITRYN_STANDS_ITEM)
    {
        return depth_put(t, child ? "\\item{beside}\n" : "\\item{Zq}");
    }
    if (holds & LITRYN_STANDS_ROW)
    {
        return depth_put(t, child ? "\\row{beside | beside}\n" : "\\row{Zq | beside}");
    }
    if (holds & LITRYN_STANDS_FRAME)
    {
        return depth_put(t, child ? DEPTH_SHAPE "\n" : "\\frame(width: 20mm, height: 6mm){Zq}");
    }
    return depth_put(t, holds & LITRYN_STANDS_CAPTION ? (child ? "" : DEPTH_SHAPE)
                        : child                       ? DEPTH_SHAPE "\n"
                                                      : DEPTH_SHAPE DEPTH_SHAPE);
}

/* The shortest way from a command's body back to the command: the commands on it, the last one
 * itself; zero for none. No way leads from a text through a drawing in it, whose own text holds no
 * drawing with text (3019). */
static size_t depth_way(size_t from, size_t count, size_t way[DEPTH_STEPS])
{
    size_t queue[DEPTH_COMMANDS];
    size_t before[DEPTH_COMMANDS];
    size_t head = 0;
    size_t tail = 0;
    for (size_t i = 0; i < count; ++i)
    {
        before[i] = SIZE_MAX;
    }
    for (size_t at = from;; at = queue[head++])
    {
        /* Pages stand in a text's own blocks alone, and no page holds text that makes pages. */
        const unsigned all = (unsigned)litryn_command_at(at)->holds;
        const unsigned holds = all & ~(unsigned)(LITRYN_STANDS_PAGE | LITRYN_STANDS_SPREAD) &
                               (all & (LITRYN_STANDS_INLINE | LITRYN_STANDS_CAPTION)
                                    ? ~(unsigned)(LITRYN_STANDS_PICTURE | LITRYN_STANDS_SHAPE)
                                    : UINT_MAX);
        for (size_t i = 0; i < count; ++i)
        {
            if (before[i] == SIZE_MAX && ((unsigned)litryn_command_at(i)->stands & holds))
            {
                before[i] = at;
                queue[tail++] = i;
            }
        }
        if (before[from] != SIZE_MAX || head == tail)
        {
            break;
        }
    }
    if (before[from] == SIZE_MAX)
    {
        return 0;
    }
    size_t steps = 0;
    size_t at = from;
    do
    {
        ++steps;
        at = before[at];
    } while (at != from);
    if (steps > DEPTH_STEPS)
    {
        return 0;
    }
    at = from;
    for (size_t i = steps; i-- > 0; at = before[at])
    {
        way[i] = at;
    }
    return steps;
}

static bool depth_open(depth_text *t, const litryn_built_in_command *c)
{
    for (size_t i = 0; i < sizeof(depth_openings) / sizeof(*depth_openings); ++i)
    {
        if (!strcmp(depth_openings[i].name, c->name))
        {
            return depth_put(t, depth_openings[i].open);
        }
    }
    return depth_put(t, "\\") && depth_put(t, c->name) && depth_put(t, "{");
}

/* A document in which the command stands in itself `depth` levels deep. */
static bool depth_nested(depth_text *t, size_t command, const size_t *way, size_t steps,
                         size_t depth)
{
    const litryn_built_in_command *const outer = litryn_command_at(command);
    const unsigned stands = (unsigned)outer->stands;

    static const struct
    {
        unsigned stands;
        const char *open, *close;
    } around[] = {
        {LITRYN_STANDS_ITEM, "\\paginate(a){\\list{", "}}"},
        {LITRYN_STANDS_ROW, "\\paginate(a){\\table{", "}}"},
        {LITRYN_STANDS_CELL, "\\paginate(a){\\table{\\row{", "}}}"},
        {LITRYN_STANDS_CAPTION, "\\paginate(a){\\figure{" DEPTH_SHAPE, "}}"},
        {LITRYN_STANDS_FRAME | LITRYN_STANDS_PICTURE | LITRYN_STANDS_SHAPE, "\\page(p){", "}"},
        {UINT_MAX, "\\paginate(a){", "}"}};

    size_t k = 0;
    while (!(around[k].stands & stands))
    {
        ++k;
    }
    t->length = 0;
    CHECK(depth_put(t, around[k].open) && depth_open(t, outer));
    const litryn_built_in_command *at = outer;
    size_t closes = 1;
    for (size_t level = 1; level < depth; ++level)
    {
        for (size_t i = 0; i < steps; ++i)
        {
            const litryn_built_in_command *const next = litryn_command_at(way[i]);
            CHECK(depth_body(t, at, next) && depth_open(t, next));
            at = next;
            ++closes;
        }
    }
    CHECK(depth_body(t, at, NULL));
    while (closes--)
    {
        CHECK(depth_put(t, "}"));
    }
    return depth_put(t, around[k].close) && depth_put(t, "\n");
}

/* What holds itself and is no command of the catalogue, or is one in a form of its own: written
 * before each level, about the innermost, and after each level, in `open` … `close`. In the
 * declarations a level's number stands for `#` and that of the one it builds on for `@`. */
static const struct
{
    const char *name, *declares, *open, *each, *inner, *after, *close;
} depth_written[] = {
    {"group fitted", "", "\\page(p){",
     "\\group(width: 90mm, height: 90mm, fit: contain){" DEPTH_SHAPE,
     "\\frame(width: 20mm, height: 6mm){Zq}", "}", "}"},
    {"group clipped", "", "\\page(p){",
     "\\group(clip: \\rectangle(width: 90mm, height: 90mm)){" DEPTH_SHAPE,
     "\\frame(width: 20mm, height: 6mm){Zq}", "}", "}"},
    {"group see-through", "", "\\page(p){", "\\group(opacity: 90%, rotation: 1deg){" DEPTH_SHAPE,
     "\\frame(width: 20mm, height: 6mm){Zq}", "}", "}"},
    {"group row in column", "", "\\page(p){",
     "\\group(arrange: row, gap: 1mm){" DEPTH_SHAPE
     "\\group(arrange: column, gap: 1mm){" DEPTH_SHAPE,
     "\\frame(width: 20mm, height: 6mm){Zq}", "}}", "}"},
    {"artwork", "\\artwork(art#){\\art@(x: 1mm, y: 1mm)" DEPTH_SHAPE "}\n",
     "\\page(p){\\art#(x: 0mm, y: 0mm)", "", "\\frame(width: 20mm, height: 6mm){Zq}", "", "}"},
    {"artwork arranged", "\\artwork(art#){\\group(arrange: column){" DEPTH_SHAPE "\\art@}}\n",
     "\\page(p){\\art#(x: 0mm, y: 0mm)", "", "\\frame(width: 20mm, height: 6mm){Zq}", "", "}"},
    {"style", "\\style(style#, base: style@, tracking: 0.01em)\n", "\\paginate(a){\\block(style#){",
     "", "Zq", "", "}}"},
    {"style of styles", "\\style(style#, base: style@, tracking: 0.01em)\n", "\\paginate(a){",
     "\\block(style#){beside\n\n", "Zq", "}", "}"},
    {"shared value", "\\let(length#: length@ + 1mm)\n",
     "\\paginate(a){\\block(start-indent: length#){", "", "Zq", "", "}}"},
    {"value", "", "\\paginate(a){\\block(start-indent: ", "(1mm + ", "1mm", ")", "){Zq}}"},
    {"maths fraction", "", "\\paginate(a){Zq \\(", "\\frac{1}{1 + ", "x", "}", "\\)}"},
    {"maths root", "", "\\paginate(a){Zq \\(", "\\sqrt{1 + ", "x", "}", "\\)}"},
    {"maths parentheses", "", "\\paginate(a){Zq \\(", "\\left( 1 + ", "x", "\\right)", "\\)}"},
};

/* `text` with the numbers of a level. */
static bool depth_level(depth_text *t, const char *text, size_t number)
{
    for (; *text; ++text)
    {
        const char one[2] = {*text, 0};
        CHECK(*text == '#'   ? depth_put_numbered(t, "", number, "")
              : *text == '@' ? depth_put_numbered(t, "", number - 1, "")
                             : depth_put(t, one));
    }
    return true;
}

/* The commands a level of it is written with, at least one. */
static size_t depth_steps(size_t which)
{
    size_t open = 0;
    for (const char *at = depth_written[which].each; *at; ++at)
    {
        open += *at == '{';
        open -= *at == '}';
    }
    return open ? open : 1;
}

static bool depth_other(depth_text *t, size_t which, size_t depth)
{
    t->length = 0;
    const char *const declares = depth_written[which].declares;
    if (*declares)
    {
        /* The first of them, which builds on none. */
        CHECK(depth_put(t, !strncmp(declares, "\\artwork", 8) ? "\\artwork(art1){" DEPTH_SHAPE "}\n"
                           : !strncmp(declares, "\\style", 6)
                               ? "\\style(style1, tracking: 0.01em)\n"
                               : "\\let(length1: 1mm)\n"));
        for (size_t i = 2; i <= depth; ++i)
        {
            CHECK(depth_level(t, declares, i));
        }
    }
    CHECK(depth_level(t, depth_written[which].open, depth));
    for (size_t i = 1; i <= depth; ++i)
    {
        CHECK(depth_level(t, depth_written[which].each, i));
    }
    CHECK(depth_put(t, depth_written[which].inner));
    for (size_t i = 1; i <= depth; ++i)
    {
        CHECK(depth_put(t, depth_written[which].after));
    }
    return depth_level(t, depth_written[which].close, depth) && depth_put(t, "\n");
}

/* The work to open a text, and that of the second of two letters typed in the innermost level (zero
 * where there is no text); the first problem that leaves some of it unset (code zero for none). */
static bool depth_measure(const depth_text *t, litryn_u64 work[2], litryn_editor_problem *unset)
{
    const unsigned runs = depth_counter >= 0 ? 1 : 5;
    work[0] = work[1] = UINT64_MAX;
    for (unsigned run = 0; run < runs; ++run)
    {
        work_setup w;
        litryn_stage_work stages = {0};
        litryn_editor_session *s = NULL;
        litryn_live_report report = {0};
        litryn_u64 from = depth_count();
        CHECK(work_open(&w, t->bytes, t->length, 1, &stages, &s, &report));
        litryn_u64 spent = depth_count() - from;
        work[0] = spent < work[0] ? spent : work[0];
        *unset = (litryn_editor_problem){0};
        litryn_editor_problem one;
        for (size_t i = 0; !unset->code && litryn_editor_session_problems_from(s, i, &one, 1); ++i)
        {
            *unset = depth_set(one.code) ? *unset : one;
        }
        litryn_u64 revision = report.revision;
        for (litryn_u64 i = 0; i < 2 && strstr(t->bytes, "Zq"); ++i)
        {
            from = depth_count();
            CHECK(work_edit(s, &revision, i + 1, i ? "xZq" : "Zq", 0, "x"));
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            spent = depth_count() - from;
            work[1] = i && spent < work[1] ? spent : work[1];
        }
        work[1] = work[1] == UINT64_MAX ? 0 : work[1];
        litryn_editor_session_destroy(s);
    }
    return true;
}

/* Whether each of the last levels costs at most half as much again as one of those before them,
 * but for a small share of the whole, which differs from run to run: what a level reads of the
 * commands round it grows with their number, while work done twice for each level makes the last
 * ones cost sixteen times as much. A time is out by up to its step, and four are compared. */
static bool depth_even(const char *name, size_t steps, const litryn_u64 work[DEPTHS])
{
    double near = 0;
    for (size_t k = 1; k < DEPTHS - 1; ++k)
    {
        const double one =
            ((double)work[k] - (double)work[k - 1]) /
            (double)(depth_levels(name, steps, k) - depth_levels(name, steps, k - 1));
        near = one > near ? one : near;
    }
    const double levels = (double)(depth_levels(name, steps, 3) - depth_levels(name, steps, 2));
    const double share = depth_counter >= 0 ? 0.02 : 1.0;
    return (double)work[3] - (double)work[2] <=
           1.5 * levels * near + share * (double)work[0] + 4 * (double)depth_step;
}

static bool depth_refuses(const char *name)
{
    for (size_t i = 0; i < sizeof(depth_refused) / sizeof(*depth_refused); ++i)
    {
        if (!strcmp(depth_refused[i], name))
        {
            return true;
        }
    }
    return false;
}

/* The text being measured, told should the program end there. */
static const char *depth_text_now;

static void depth_tell(void)
{
    if (depth_text_now)
    {
        fprintf(stderr, "%s", depth_text_now);
    }
}

/* One way of holding itself, for a profiler: opened so often, then so many letters typed. */
typedef struct depth_profile
{
    const char *name;
    size_t levels, opens, letters;
} depth_profile;

static bool depth_repeated(const depth_text *t, const depth_profile *profile)
{
    for (size_t k = 0; k < profile->opens; ++k)
    {
        work_setup w;
        litryn_stage_work stages = {0};
        litryn_editor_session *s = NULL;
        litryn_live_report report = {0};
        CHECK(work_open(&w, t->bytes, t->length, 1, &stages, &s, &report));
        litryn_u64 revision = report.revision;
        for (size_t i = 0; k == profile->opens - 1 && i < profile->letters; ++i)
        {
            CHECK(work_edit(s, &revision, i + 1, "Zq", 0, "x"));
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
        }
        litryn_editor_session_destroy(s);
    }
    return true;
}

/* Every way of holding itself at 2, 4, 8 and 16 levels; with `table` what each costs is printed. */
static bool counted_depth(bool table, const depth_profile *profile)
{
    static depth_text text;
    depth_count_open();
    litryn_vector maths;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       &maths));
    session_native.math_font = (litryn_font_resource){.bytes = maths.data, .length = maths.length};
    CHECK(!atexit(depth_tell));
    size_t count = 0;
    while (litryn_command_at(count))
    {
        ++count;
    }
    CHECK(count <= DEPTH_COMMANDS);
    /* What the first session of a process makes for all. */
    litryn_u64 work[2];
    litryn_editor_problem unset;
    CHECK(depth_put(&text, "\\paginate(a){Zq}\n") && depth_measure(&text, work, &unset));
    bool good = true;
    size_t tested = 0;
    const size_t others = sizeof(depth_written) / sizeof(*depth_written);
    for (size_t c = 0; c < count + others; ++c)
    {
        const bool command = c < count;
        size_t way[DEPTH_STEPS];
        const size_t steps = command ? depth_way(c, count, way) : depth_steps(c - count);
        if (!steps)
        {
            continue;
        }
        const char *const name =
            command ? litryn_command_at(c)->name : depth_written[c - count].name;
        if (profile)
        {
            if (!strcmp(profile->name, name))
            {
                CHECK(command ? depth_nested(&text, c, way, steps, profile->levels)
                              : depth_other(&text, c - count, profile->levels));
                return depth_repeated(&text, profile);
            }
            continue;
        }
        const bool refused = command && depth_refuses(name);
        litryn_u64 spent[2][DEPTHS] = {{0}};
        bool whole = true;
        for (size_t d = 0; d < DEPTHS && whole; ++d)
        {
            const size_t depth = depth_levels(name, steps, d);
            CHECK(command ? depth_nested(&text, c, way, steps, depth)
                          : depth_other(&text, c - count, depth));
            depth_text_now = text.bytes; /* A check that fails ends the program. */
            CHECK(depth_measure(&text, work, &unset));
            depth_text_now = NULL;
            whole = !unset.code;
            if (!whole && !refused)
            {
                fprintf(stderr, "%s, %zu levels: problem %zu at %zu\n%s\n", name, depth,
                        (size_t)unset.code, (size_t)unset.from, text.bytes);
                good = false;
            }
            spent[0][d] = work[0];
            spent[1][d] = work[1];
        }
        if (whole == refused)
        {
            fprintf(stderr, "%s: %s\n", name,
                    refused ? "it can hold itself: take it out of depth_refused" : "refused");
            good = false;
        }
        for (size_t k = 0; k < 2 && whole; ++k)
        {
            const bool even = depth_even(name, steps, spent[k]);
            good = good && even;
            if (table || !even)
            {
                fprintf(table ? stdout : stderr, "%s%s %s:", even ? "" : "GROWS ", name,
                        k ? "letter" : "open");
                for (size_t d = 0; d < DEPTHS; ++d)
                {
                    fprintf(table ? stdout : stderr, " %.2f", (double)spent[k][d] / 1e6);
                }
                fprintf(table ? stdout : stderr, "\n");
            }
        }
        ++tested;
    }
    session_native.math_font = (litryn_font_resource){0};
    litryn_vector_destroy(&maths);
    if (good)
    {
        printf("PASS %zu things that can hold themselves grow evenly with their levels, to open "
               "and for "
               "a letter typed in the innermost\n",
               tested);
    }
    return good;
}

#endif
