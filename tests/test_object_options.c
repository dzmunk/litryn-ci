/* The options Properties writes on an object in text (LANGUAGE "Anchored objects"), given to and
 * taken from every kind of object at every place it can stand: what the language takes there is
 * written, one Undo step whose Undo gives the bytes back, the object then lists it, and an option
 * goes or comes along only where the language reads the two together. What else a change brings,
 * the problem the page then shows, and every refusal with the problem it names are the lines of
 * tests/object_option_effects.txt: a change, what comes of it, at which places, for which objects.
 * --list prints them, --bytes each source written. */
#include "test_editor_session.h"

typedef struct object
{
    const char *name;
    const char *command, *first, *options, *body; /* As written, `first` its first argument. */
    bool figure;
} object;

#define ARTWORK "\\artwork(dot){\\rectangle(width: 1in, height: 0.5in, fill: black)}\n"
#define PICTURE "\"images/dot.png\""
#define BOX "width: 1in, height: 0.5in"

static const object objects[] = {
    {"image", "image", PICTURE, "", "", false},
    {"image by width", "image", PICTURE, "width: 1in", "", false},
    {"image by height", "image", PICTURE, "height: 1in, alt: \"A dot\"", "", false},
    {"use", "dot", "", "", "", false},
    {"use by width", "dot", "", "width: 1in, alt: \"A dot\"", "", false},
    {"group", "group", "", "", "{\\dot}", false},
    {"group with a box", "group", "", BOX ", alt: \"A dot\"", "{\\dot}", false},
    {"group of a described image", "group", "", BOX, "{\\image(" PICTURE ", alt: \"A dot\")}",
     false},
    {"rectangle", "rectangle", "", BOX, "", false},
    {"ellipse", "ellipse", "", BOX ", fill: black", "", false},
    {"line", "line", "", "to: (x: 1in, y: 0.5in)", "", false},
    {"path", "path", "", "", "{\\to(x: 1in, y: 0in) \\to(x: 1in, y: 0.5in) \\close}", false},
    {"visual call", "drawn", "", "", "", false},
    {"figure of an image", "figure", "", "", "{\\image(" PICTURE ")}", true},
    {"figure of a sized image", "figure", "", "", "{\\image(" PICTURE ", width: 1in)}", true},
    {"figure of a use", "figure", "", "", "{\\dot}", true},
    {"figure of a group", "figure", "", "", "{\\group{\\dot}}", true},
    {"figure of a group with a box", "figure", "", "", "{\\group(" BOX "){\\dot}}", true},
    {"figure of a rectangle", "figure", "", "", "{\\rectangle(" BOX ")}", true},
    {"figure of a line", "figure", "", "", "{\\line(to: (x: 1in, y: 0.5in))}", true},
    {"figure of a path", "figure", "", "",
     "{\\path{\\to(x: 1in, y: 0in) \\to(x: 1in, y: 0.5in) \\close}}", true},
    {"figure of a visual call", "figure", "", "", "{\\drawn}", true},
    {"figure with a caption", "figure", "", "", "{\\image(" PICTURE ")\\caption{A dot.}}", true},
};

/* Where it stands: the options that say so, for an object and for a figure (NULL where it cannot
 * stand). Each holds what only that place reads. */
static const struct
{
    const char *name, *object, *figure;
} places[] = {
    {"in its line", "", NULL},
    {"above", "anchor: above, align: end, span: all", "align: end, span: all"},
    {"top", "anchor: top, align: start", "anchor: top, align: start"},
    {"margin", "anchor: outside, wrap: bounds, wrap-gap: 2mm, wrap-side: left", "anchor: outside"},
    {"free", "anchor: free, x: 10pt, y: 20pt", NULL},
};

/* What Properties writes: one option, one side of the gap a wrap keeps, or two options at once. An
 * empty value takes the option out. */
static const struct
{
    const char *name[2], *value[2];
} changes[] = {
    {{"width"}, {"2in"}},
    {{"width"}, {"50%"}},
    {{"width"}, {""}},
    {{"height"}, {"30mm"}},
    {{"height"}, {""}},
    {{"width", "height"}, {"2in", "1in"}},
    {{"width", "height"}, {"", ""}},
    {{"x"}, {"5mm"}},
    {{"x"}, {""}},
    {{"y"}, {"-4pt"}},
    {{"y"}, {""}},
    {{"alt"}, {"\"A view\""}},
    {{"alt"}, {"\"\""}},
    {{"alt"}, {""}},
    {{"anchor"}, {"inline"}},
    {{"anchor"}, {"above"}},
    {{"anchor"}, {"top"}},
    {{"anchor"}, {"bottom"}},
    {{"anchor"}, {"outside"}},
    {{"anchor"}, {"inside"}},
    {{"anchor"}, {"free"}},
    {{"anchor"}, {""}},
    {{"align"}, {"start"}},
    {{"align"}, {"center"}},
    {{"align"}, {"end"}},
    {{"align"}, {""}},
    {{"span"}, {"all"}},
    {{"span"}, {"2"}},
    {{"span"}, {""}},
    {{"fill"}, {"(r: 200, g: 40, b: 40)"}},
    {{"fill"}, {"none"}},
    {{"fill"}, {""}},
    {{"stroke"}, {"(paint: black, width: 1pt)"}},
    {{"stroke"}, {""}},
    {{"wrap"}, {"none"}},
    {{"wrap"}, {"bounds"}},
    {{"wrap"}, {"outline"}},
    {{"wrap"}, {"jump"}},
    {{"wrap"}, {"jump-column"}},
    {{"wrap"}, {""}},
    {{"wrap-side"}, {"right"}},
    {{"wrap-side"}, {"both"}},
    {{"wrap-side"}, {""}},
    {{"wrap-gap"}, {"3mm"}},
    {{"wrap-gap"}, {"0mm"}},
    {{"wrap-gap"}, {""}},
    {{"wrap-gap.top"}, {"3mm"}},
    {{"wrap-gap.top"}, {""}},
    {{"wrap-gap.outside"}, {"3mm"}},
    {{"wrap-gap.top", "wrap-gap.bottom"}, {"1mm", "2mm"}},
};

enum
{
    OBJECTS = sizeof(objects) / sizeof(*objects),
    PLACES = sizeof(places) / sizeof(*places),
    CHANGES = sizeof(changes) / sizeof(*changes),
    OWN = 128,
    FINDINGS = 256,
    OPTIONS = 24
};

/* An option as the session lists it. */
typedef struct shown_option
{
    char name[24], value[72];
} shown_option;

typedef struct shown_object
{
    shown_option options[OPTIONS];
    size_t count;
    bool sized;
} shown_object;

/* A line of the listing: a change, what came of it, the places it was so at and the objects. */
typedef struct finding
{
    size_t change;
    char what[112], places[48], objects[480];
} finding;

static finding of_object[OWN], findings[FINDINGS];
static size_t own_count, finding_count, written_count, kept_count;
static bool listing, bytes_shown;

/* The object, place and change being tried, named when a check ends the test. */
static struct
{
    const char *object, *place, *change;
} trying;

static void name_tried(void)
{
    if (trying.object)
    {
        fprintf(stderr, "FAIL %s, %s, %s\n", trying.object, trying.place,
                trying.change ? trying.change : "as written");
    }
}

static const char *change_name(size_t change)
{
    static char name[96];
    const char *const *const names = changes[change].name;
    const char *const *const values = changes[change].value;
    snprintf(name, sizeof(name), "%s: %s%s%s%s%s", names[0], *values[0] ? values[0] : "-",
             names[1] ? ", " : "", names[1] ? names[1] : "", names[1] ? ": " : "",
             !names[1]    ? ""
             : *values[1] ? values[1]
                          : "-");
    return name;
}

static bool add_word(char *list, size_t room, const char *separator, const char *word)
{
    const size_t used = strlen(list);
    const int n = snprintf(list + used, room - used, "%s%s", used ? separator : "", word);
    return n > 0 && (size_t)n < room - used;
}

/* What came of a change to the object being tried, at `place`. */
static bool found(size_t change, const char *what, const char *place)
{
    size_t i = 0;
    while (i < own_count && (of_object[i].change != change || strcmp(of_object[i].what, what) != 0))
    {
        ++i;
    }
    CHECK(i < OWN && strlen(what) < sizeof(of_object[i].what));
    if (i == own_count)
    {
        of_object[own_count++] = (finding){.change = change};
        snprintf(of_object[i].what, sizeof(of_object[i].what), "%s", what);
    }
    CHECK(add_word(of_object[i].places, sizeof(of_object[i].places), ", ", place));
    return true;
}

/* The object's findings among those of the objects before it. */
static bool gather(const object *o)
{
    for (size_t k = 0; k < own_count; ++k)
    {
        const finding *const own = &of_object[k];
        size_t i = 0;
        while (i < finding_count &&
               (findings[i].change != own->change || strcmp(findings[i].what, own->what) != 0 ||
                strcmp(findings[i].places, own->places) != 0))
        {
            ++i;
        }
        CHECK(i < FINDINGS);
        if (i == finding_count)
        {
            findings[finding_count++] = *own;
        }
        CHECK(add_word(findings[i].objects, sizeof(findings[i].objects), ", ", o->name));
    }
    own_count = 0;
    return true;
}

/* The next JSON string at or after `at`, unescaped into `out`; what follows it, or NULL. */
static const char *json_string(const char *at, char *out, size_t room)
{
    at = strchr(at, '"');
    size_t used = 0;
    for (++at; *at && *at != '"' && used + 1 < room; ++at)
    {
        at += *at == '\\';
        out[used++] = *at;
    }
    out[used] = 0;
    return *at == '"' ? at + 1 : NULL;
}

/* The options listed from `at`, `[["name","value",start],…]`, added to *out. */
static bool list_options(const char *at, shown_object *out)
{
    ++at;
    while (*at == '[' || *at == ',')
    {
        shown_option *const option = &out->options[out->count++];
        CHECK(out->count <= OPTIONS);
        at = json_string(at, option->name, sizeof(option->name));
        CHECK(at && (at = json_string(at, option->value, sizeof(option->value))) != NULL);
        at = strchr(at, ']') + 1;
    }
    return *at == ']';
}

/* The document's one object as the session lists it for Properties: its options, a figure's
 * picture's among them. */
static bool read_options(litryn_editor_session *s, shown_object *out)
{
    static const char key[] = "\"options\":";
    litryn_vector json = {0};
    CHECK(litryn_editor_session_text_objects(s, litryn_editor_session_state(s).revision, 1u << 20,
                                             &json) == LITRYN_OK);
    CHECK(litryn_vector_push(&json, "", 1) == LITRYN_OK);
    *out = (shown_object){.sized = strstr(json.data, "\"sized\":true") != NULL};
    const char *const own = strstr(json.data, key);
    CHECK(own && list_options(own + strlen(key), out));
    const char *const picture = strstr(own, "\"picture\":{");
    CHECK(!picture || list_options(strstr(picture, key) + strlen(key), out));
    litryn_vector_destroy(&json);
    return true;
}

static const char *value_of(const shown_object *o, const char *name)
{
    for (size_t k = 0; k < o->count; ++k)
    {
        if (!strcmp(o->options[k].name, name))
        {
            return o->options[k].value;
        }
    }
    return "";
}

/* The value the object lists once `name` is given `value`: none where that is the object's without
 * the option. */
static const char *listed_as(const object *o, const char *name, const char *value)
{
    const struct
    {
        const char *name, *value;
    } own[] = {
        {"anchor", o->figure ? "above" : "inline"},
        {"align", "center"},
        {"wrap", "none"},
        {"wrap-side", "both"},
        {"wrap-gap", "0mm"},
    };

    for (size_t k = 0; k < sizeof(own) / sizeof(*own); ++k)
    {
        if (!strcmp(name, own[k].name) && !strcmp(value, own[k].value))
        {
            return "";
        }
    }
    return value;
}

/* Whether `list`, the sides a record names, gives side `name` the length `value`; none gives it to
 * none. */
static bool side_listed(const char *list, const char *name, const char *value)
{
    char side[32];
    snprintf(side, sizeof(side), "%s: %s", name, value);
    return *value ? strstr(list, side) != NULL : !strstr(list, side);
}

/* Whether `name` is the option the change's `given` names, or one side of. */
static bool names(const char *given, const char *name)
{
    const size_t length = strlen(name);
    return given && !strncmp(given, name, length) && (!given[length] || given[length] == '.');
}

/* Whether the object lists what the change gave; what else came or went, into `along`. */
static bool as_given(const object *o, size_t change, const shown_object *before,
                     const shown_object *after, char *along, size_t room)
{
    *along = 0;
    for (size_t k = 0; k < 2 && changes[change].name[k]; ++k)
    {
        const char *const name = changes[change].name[k], *const value = changes[change].value[k];
        const char *const side = strchr(name, '.');
        CHECK(side ? side_listed(value_of(after, "wrap-gap"), side + 1, value)
                   : !strcmp(value_of(after, name), listed_as(o, name, value)));
    }
    for (size_t pass = 0; pass < 2; ++pass)
    {
        const shown_object *const from = pass ? after : before;
        const shown_object *const to = pass ? before : after;
        for (size_t k = 0; k < from->count; ++k)
        {
            const char *const name = from->options[k].name;
            const bool given =
                names(changes[change].name[0], name) || names(changes[change].name[1], name);
            if (given || !strcmp(value_of(to, name), from->options[k].value))
            {
                continue;
            }
            CHECK(!*value_of(to, name)); /* Nothing else is given another value. */
            const size_t used = strlen(along);
            const int n = snprintf(along + used, room - used, "%s%s %s%s%s", used ? ", " : "",
                                   pass ? "with" : "without", name, pass ? ": " : "",
                                   pass ? from->options[k].value : "");
            CHECK(n > 0 && (size_t)n < room - used);
        }
    }
    return true;
}

static size_t problems_of(litryn_editor_session *s, litryn_editor_problem found_problems[16])
{
    litryn_live_report report;
    return litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                   report.phase == LITRYN_LIVE_READY
               ? litryn_editor_session_problems_from(s, 0, found_problems, 16)
               : SIZE_MAX;
}

static bool document_of(const object *o, const char *place, char *out, size_t room)
{
    char list[256];
    const char *const parts[] = {o->first, o->options, place};
    size_t used = 0;
    for (size_t k = 0; k < 3; ++k)
    {
        const int n = snprintf(list + used, sizeof(list) - used, "%s%s",
                               used && *parts[k] ? ", " : "", parts[k]);
        CHECK(n >= 0 && (size_t)n < sizeof(list) - used);
        used += (size_t)n;
    }
    const bool alone = *place || o->figure;
    const int n = snprintf(
        out, room,
        ARTWORK
        "\\command(drawn, returns: visual){return doc.rectangle{width = 24 * mm, height = 12 * "
        "mm}}\n"
        "\\paginate(text, width: 13in, height: 12in, margin: 3.5in){\n"
        "Words before it.%s\\%s%s%s%s%s%sWords after it.\n}\n",
        alone ? "\n\n" : " ", o->command, used || !*o->body ? "(" : "", list,
        used || !*o->body ? ")" : "", o->body, alone ? "\n\n" : " ");
    return n > 0 && (size_t)n < room;
}

/* The change as the command's payload: the story, then each option's name and value, NUL after
 * each. */
static size_t payload_of(size_t change, char *out, size_t room)
{
    size_t used = (size_t)snprintf(out, room, "text") + 1;
    for (size_t k = 0; k < 2 && changes[change].name[k]; ++k)
    {
        used += (size_t)snprintf(out + used, room - used, "%s", changes[change].name[k]) + 1;
        used += (size_t)snprintf(out + used, room - used, "%s", changes[change].value[k]) + 1;
    }
    return used;
}

typedef struct trial
{
    litryn_editor_session *s;
    const object *o;
    const char *source, *place;
    litryn_u64 sequence;
    shown_object before;
} trial;

/* A session of `source` with the picture it names; `policy` outlives it. */
static bool session_of(const char *source, test_allocator_state *memory, litryn_live_policy *policy,
                       litryn_editor_session **out)
{
    return litryn_editor_session_create_with_files(test_allocator_make(memory), 77, policy, source,
                                                   strlen(source), NULL, 0, NULL,
                                                   out) == LITRYN_OK &&
           litryn_editor_session_library_supply(*out, "images/dot.png", test_png_bytes,
                                                sizeof(test_png_bytes)) == LITRYN_OK;
}

static bool executed(trial *t, litryn_editor_command c, litryn_editor_receipt *receipt)
{
    *receipt = (litryn_editor_receipt){0};
    c.sequence = ++t->sequence;
    c.revision = litryn_editor_session_state(t->s).revision;
    CHECK(litryn_editor_session_execute(t->s, &c, receipt) == LITRYN_OK);
    return true;
}

/* A figure's option written by its ordinal, as the outline does: the bytes the object's own command
 * wrote, or refused as it is. */
static bool same_by_ordinal(trial *t, size_t change, const litryn_editor_receipt *own,
                            const char *written)
{
    static const char *const fields[] = {"width", "height", "alt", "id", "anchor", "align", "span"};
    unsigned field = 0;
    while (field < 7 && strcmp(fields[field], changes[change].name[0]))
    {
        ++field;
    }
    if (field == 7 || changes[change].name[1])
    {
        return true;
    }
    litryn_editor_receipt receipt;
    CHECK(executed(t,
                   (litryn_editor_command){.kind = LITRYN_EDITOR_FIGURE_SET,
                                           .furniture_field = field,
                                           .text = changes[change].value[0],
                                           .length = strlen(changes[change].value[0])},
                   &receipt));
    CHECK(receipt.status == own->status && receipt.refusal_problem == own->refusal_problem &&
          receipt.update.committed == own->update.committed && bytes_are(t->s, written));
    if (receipt.update.committed)
    {
        CHECK(executed(t, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt));
        CHECK(bytes_are(t->s, t->source));
    }
    CHECK(ready(t->s));
    return true;
}

static bool change_tried(trial *t, size_t change)
{
    char what[192];
    char payload[160];
    trying.change = change_name(change);
    litryn_editor_receipt receipt;
    const size_t length = payload_of(change, payload, sizeof(payload));
    CHECK(executed(t,
                   (litryn_editor_command){
                       .kind = LITRYN_EDITOR_TEXT_OBJECT_SET, .text = payload, .length = length},
                   &receipt));
    size_t size = 0;
    const unsigned char *const bytes = litryn_editor_session_bytes(t->s, &size);
    char written[1400];
    CHECK(size < sizeof(written));
    memcpy(written, bytes, size);
    written[size] = 0;
    const litryn_editor_receipt own = receipt;
    /* What the session lists as sized by its options takes a width, a share of its column only
     * where it is an image; a line takes its end. */
    CHECK(strcmp(changes[change].name[0], "width") != 0 || changes[change].name[1] ||
          !*changes[change].value[0] || strchr(changes[change].value[0], '%') ||
          strstr(t->o->name, "line") || t->before.sized == (receipt.status == LITRYN_OK));
    if (receipt.status != LITRYN_OK)
    {
        CHECK(!receipt.update.committed && bytes_are(t->s, t->source));
        snprintf(what, sizeof(what), "refused %u", receipt.refusal_problem);
        CHECK(found(change, what, t->place));
        return !t->o->figure || same_by_ordinal(t, change, &own, written);
    }
    shown_object after;
    char along[128];
    if (!strcmp(t->place, places[0].name) && !t->o->figure && !changes[change].name[1] &&
        !strcmp(changes[change].name[0], "align"))
    {
        /* One in its line is aligned with its paragraph, and lists no place of its own. */
        const char *const value = changes[change].value[0];
        char opened[64] = "";
        (void)snprintf(opened, *value ? sizeof(opened) : 1, "\\align(%s){", value);
        CHECK(receipt.update.committed == (*value != 0) && strstr(written, opened) && ready(t->s) &&
              read_options(t->s, &after) && !*value_of(&after, "align"));
        CHECK(!receipt.update.committed ||
              (executed(t, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
               receipt.status == LITRYN_OK && bytes_are(t->s, t->source) && ready(t->s)));
        return true;
    }
    if (!receipt.update.committed)
    {
        CHECK(bytes_are(t->s, t->source) &&
              as_given(t->o, change, &t->before, &t->before, along, sizeof(along)));
        ++kept_count;
        return !t->o->figure || same_by_ordinal(t, change, &own, written);
    }
    ++written_count;
    if (bytes_shown)
    {
        const char *const at = strchr(strstr(written, "before it."), '\\');
        printf("%s | %s | %s | %.*s\n", t->o->name, t->place, trying.change,
               (int)(strstr(at, "Words after") - at), at);
    }
    litryn_editor_problem problems[16];
    const size_t count = problems_of(t->s, problems);
    CHECK(count != SIZE_MAX && read_options(t->s, &after) &&
          as_given(t->o, change, &t->before, &after, along, sizeof(along)));
    /* What the language takes there may still not lie on the page as it asks. */
    snprintf(what, sizeof(what), "%s%s", along, count && *along ? ", " : "");
    if (count)
    {
        const size_t used = strlen(what);
        snprintf(what + used, sizeof(what) - used, "problem %zu then", problems[0].code);
    }
    CHECK(!*what || found(change, what, t->place));
    CHECK(executed(t, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt));
    CHECK(receipt.status == LITRYN_OK && bytes_are(t->s, t->source) && ready(t->s));
    return !t->o->figure || same_by_ordinal(t, change, &own, written);
}

static bool object_at(const object *o, size_t place)
{
    const char *const stands = o->figure ? places[place].figure : places[place].object;
    if (!stands || (strstr(o->body, "\\caption") && !strcmp(places[place].name, "margin")) ||
        (*stands && !strcmp(o->command, "drawn")))
    {
        return true; /* A figure in the margin has no caption; a visual call takes no option. */
    }
    static char source[1200];
    trying.object = o->name;
    trying.place = places[place].name;
    trying.change = NULL;
    CHECK(document_of(o, stands, source, sizeof(source)));
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    trial t = {.o = o, .source = source, .place = places[place].name};
    CHECK(session_of(source, &memory, &policy, &t.s));
    litryn_editor_receipt receipt;
    CHECK(executed(&t, (litryn_editor_command){.kind = LITRYN_EDITOR_TRUST}, &receipt));
    litryn_editor_problem problems[16];
    const size_t count = problems_of(t.s, problems);
    if (count)
    {
        fprintf(stderr, "FAIL %s, %s: problem %zu in\n%s", o->name, places[place].name,
                count == SIZE_MAX ? 0 : problems[0].code, source);
        litryn_editor_session_destroy(t.s);
        trying.object = NULL;
        return false;
    }
    CHECK(read_options(t.s, &t.before));
    for (size_t k = 0; k < CHANGES; ++k)
    {
        CHECK(change_tried(&t, k));
    }
    litryn_editor_session_destroy(t.s);
    CHECK(!memory.live_count);
    trying.object = NULL;
    return true;
}

static size_t line_of(const finding *f, char *out, size_t room)
{
    const int n = snprintf(out, room, "\n%s | %s | %s | %s\n", change_name(f->change), f->what,
                           f->places, f->objects);
    return n > 0 && (size_t)n < room ? (size_t)n : 0;
}

/* The findings are the listed ones, no more and no fewer. */
static bool as_listed(const char *listed)
{
    bool same = true;
    size_t lines = 0;
    for (const char *at = strchr(listed, '\n'); at && at[1]; at = strchr(at + 1, '\n'))
    {
        ++lines;
    }
    for (size_t i = 0; i < finding_count; ++i)
    {
        char line[sizeof(finding) + 128];
        if (!line_of(&findings[i], line, sizeof(line)) || !strstr(listed, line))
        {
            fprintf(stderr, "FAIL not listed:%s", line);
            same = false;
        }
    }
    if (same && lines != finding_count)
    {
        fprintf(stderr, "FAIL %zu lines listed, %zu found\n", lines, finding_count);
        same = false;
    }
    return same;
}

/* One option given to an object, by its figure's ordinal and as the object chosen in text (an id by
 * the ordinal alone): its call as written before, and as written then; NULL where it is refused and
 * nothing is written. */
static const struct
{
    const char *before, *name, *value, *after;
} forms[] = {
    /* A figure's id is its first argument, its other options its own. */
    {"\\figure{\\dot}", "id", "f", "\\figure(f){\\dot}"},
    {"\\figure(numbering: none){\\dot}", "id", "f", "\\figure(f, numbering: none){\\dot}"},
    {"\\figure(numbering:none){\\dot}", "id", "f", "\\figure(f,numbering:none){\\dot}"},
    {"\\figure(f){\\dot}", "id", "g", NULL},
    {"\\figure{\\dot}", "id", "two words", NULL},
    {"\\figure{\\dot}", "id", "text", NULL},
    {"\\figure{\\dot}", "id", "none", NULL},
    {"\\figure{\\dot}", "id", "true", NULL},
    {"\\figure{\\dot}", "id", "false", NULL},
    {"\\figure(f){\\dot}", "anchor", "top", "\\figure(f, anchor: top){\\dot}"},
    {"\\figure(f, anchor: top){\\dot}", "anchor", "bottom", "\\figure(f, anchor: bottom){\\dot}"},
    {"\\figure(f, anchor: top){\\dot}", "anchor", "above", "\\figure(f){\\dot}"},
    {"\\figure(f, align: end, span: all){\\dot}", "anchor", "outside",
     "\\figure(f, anchor: outside){\\dot}"},
    {"\\figure(f){\\dot}", "anchor", "inline", NULL},
    {"\\figure(f){\\dot}", "anchor", "beside", NULL},
    {"\\figure(f, align: end){\\dot}", "align", "start", "\\figure(f, align: start){\\dot}"},
    {"\\figure(f, align: end){\\dot}", "align", "center", "\\figure(f){\\dot}"},
    {"\\figure(align: end){\\dot}", "align", "center", "\\figure{\\dot}"},
    {"\\figure(f){\\dot}", "align", "justify", NULL},
    /* The place its style gives is what the option is left out for. */
    {"\\figure(f, style: edge){\\dot}", "align", "center",
     "\\figure(f, style: edge, align: center){\\dot}"},
    {"\\figure(f, style: edge, align: center){\\dot}", "align", "end",
     "\\figure(f, style: edge){\\dot}"},
    {"\\figure(f, style: edge, align: center){\\dot}", "align", "",
     "\\figure(f, style: edge){\\dot}"},
    /* So is the place the element round it gives. */
    {"\\align(end){\\figure(f){\\dot}}", "align", "center",
     "\\align(end){\\figure(f, align: center){\\dot}}"},
    {"\\align(end){\\figure(f, align: center){\\dot}}", "align", "end",
     "\\align(end){\\figure(f){\\dot}}"},
    {"\\block(align: start){\\dot(anchor: above)}", "align", "end",
     "\\block(align: start){\\dot(anchor: above, align: end)}"},
    {"\\block(align: start){\\dot(anchor: above, align: end)}", "align", "start",
     "\\block(align: start){\\dot(anchor: above)}"},
    /* One standing in a line takes none of its own: its paragraph is aligned. */
    {"Words \\image(" PICTURE ", width: 1in) there.", "align", "end",
     "\\align(end){Words \\image(" PICTURE ", width: 1in) there.}"},
    {"\\figure(f){\\dot}", "span", "all", "\\figure(f, span: all){\\dot}"},
    {"\\figure(f, span: all){\\dot}", "span", "40", "\\figure(f, span: 40){\\dot}"},
    {"\\figure(f, span: all){\\dot}", "span", "", "\\figure(f){\\dot}"},
    {"\\figure(f){\\dot}", "span", "1", NULL},
    {"\\figure(f){\\dot}", "span", "4294967295", NULL},
    {"\\figure(f){\\dot}", "span", "two", NULL},
    /* The size and alternative text are its picture's, wherever that stands in it. */
    {"\\figure(f){\\dot}", "width", "2in", "\\figure(f){\\dot(width: 2in)}"},
    {"\\figure(f){\\dot(width: 2in)}", "height", "1in", "\\figure(f){\\dot(height: 1in)}"},
    {"\\figure(f){\\dot\n\\caption{C.}}", "alt", "\"A dot\"",
     "\\figure(f){\\dot(alt: \"A dot\")\n\\caption{C.}}"},
    {"\\figure(f){\\dot(alt: \"Old\")}", "alt", "\"New\"", "\\figure(f){\\dot(alt: \"New\")}"},
    {"\\figure(f){\\dot(alt: \"Old\")}", "alt", "", "\\figure(f){\\dot}"},
    {"\\figure(f){\\dot}", "alt", "A dot", NULL},
    {"\\figure(f){\\caption{C.}\\group(" BOX "){\\dot}}", "alt", "\"A dot\"",
     "\\figure(f){\\caption{C.}\\group(" BOX ", alt: \"A dot\"){\\dot}}"},
    /* The image in a group holds the text it writes; a group without gets its own. */
    {"\\figure(f){\\group(" BOX "){\\image(" PICTURE ", alt: \"Old\")}}", "alt", "\"New\"",
     "\\figure(f){\\group(" BOX "){\\image(" PICTURE ", alt: \"New\")}}"},
    {"\\group(" BOX "){\\image(" PICTURE ", alt: \"Old\")}", "alt", "",
     "\\group(" BOX "){\\image(" PICTURE ")}"},
    {"\\group(" BOX ", alt: \"Old\"){\\image(" PICTURE ", alt: \"A dot\")}", "alt", "\"New\"",
     "\\group(" BOX ", alt: \"New\"){\\image(" PICTURE ", alt: \"A dot\")}"},
    {"\\group(" BOX "){\\image(" PICTURE ")}", "alt", "\"New\"",
     "\\group(" BOX ", alt: \"New\"){\\image(" PICTURE ")}"},
    {"\\figure(f){\n  \\image(" PICTURE ")\n  \\caption{C.}\n}", "height", "1in",
     "\\figure(f){\n  \\image(" PICTURE ", height: 1in)\n  \\caption{C.}\n}"},
    {"\\figure(f){\\image(" PICTURE ",width:2in)}", "width", "3in",
     "\\figure(f){\\image(" PICTURE ",width:3in)}"},
    {"\\figure(f){\\caption{C.}}", "width", "2in", NULL},
    {"\\figure(f){\\caption{C.}}", "alt", "\"A dot\"", NULL},
    /* The one length of an image or a use stands where the other did. */
    {"\\image(" PICTURE ", width: 2in, alt: \"A dot\", anchor: above)", "height", "1in",
     "\\image(" PICTURE ", height: 1in, alt: \"A dot\", anchor: above)"},
    {"\\image(" PICTURE ",height:2in,anchor:above)", "width", "1in",
     "\\image(" PICTURE ",width:1in,anchor:above)"},
    {"\\image(" PICTURE ", width: 2in, anchor: above)", "width", "",
     "\\image(" PICTURE ", anchor: above)"},
    /* A group with no box is given one, its width first. */
    {"\\group(alt: \"A dot\", anchor: above){\\dot}", "height", "20mm",
     "\\group(alt: \"A dot\", anchor: above, width: 40mm, height: 20mm, fit: stretch){\\dot}"},
    {"\\group(anchor: above){\\dot}", "width", "2in",
     "\\group(anchor: above, width: 2in, height: 1in, fit: stretch){\\dot}"},
    /* One side of a wrap's gap: the record of the sides there, each once, or one length where all
     * are alike. */
    {"\\dot(anchor: above, wrap: bounds)", "wrap-gap.left", "3mm",
     "\\dot(anchor: above, wrap: bounds, wrap-gap: (left: 3mm))"},
    {"\\dot(anchor: above, wrap: bounds, wrap-gap: (left: 3mm))", "wrap-gap.left", "",
     "\\dot(anchor: above, wrap: bounds)"},
    {"\\dot(anchor:above,wrap:bounds,wrap-gap:2mm)", "wrap-gap.left", "3mm",
     "\\dot(anchor:above,wrap:bounds,wrap-gap:(top:2mm,right:2mm,bottom:2mm,left:3mm))"},
    {"\\dot(anchor: above, wrap-gap: (top: 2mm, right: 2mm, bottom: 2mm, left: 3mm), wrap: jump)",
     "wrap-gap.left", "2mm", "\\dot(anchor: above, wrap-gap: 2mm, wrap: jump)"},
    {"\\dot(anchor: above, wrap: bounds, wrap-gap: 2mm)", "wrap-gap.outside", "3mm",
     "\\dot(anchor: above, wrap: bounds, wrap-gap: (top: 2mm, bottom: 2mm, inside: 2mm, "
     "outside: 3mm))"},
    {"\\dot(anchor: above, wrap: bounds, wrap-gap: (left: 2mm))", "wrap-gap.outside", "3mm", NULL},
    {"\\dot(anchor: above, wrap: bounds)", "wrap-gap.middle", "3mm", NULL},
    {"\\dot(anchor: above, wrap: bounds)", "wrap-gap.left", "thick", NULL},
    {"\\dot(anchor: above, wrap: bounds)", "wrap-side", "middle", NULL},
    {"\\dot(anchor: above)", "wrap-gap", "3mm", NULL},
};

static bool form_written(size_t form)
{
    static const char *const fields[] = {"width", "height", "alt", "id", "anchor", "align", "span"};
    static char documents[2][1200];
    const bool figure = !strncmp(forms[form].before, "\\figure", 7);
    unsigned field = 0;
    while (field < 7 && strcmp(fields[field], forms[form].name) != 0)
    {
        ++field;
    }
    for (size_t k = 0; k < 2; ++k)
    {
        const char *const call = k && forms[form].after ? forms[form].after : forms[form].before;
        const int n = snprintf(
            documents[k], sizeof(documents[k]),
            ARTWORK
            "\\style(edge, align: end)\n\\paginate(text, columns: 2){\nWords before it.\n\n%s\n\n"
            "Words after it.\n}\n",
            call);
        CHECK(n > 0 && (size_t)n < sizeof(documents[k]));
    }
    /* By the figure's ordinal, then as the object in text. */
    for (size_t way = figure ? 0 : 1; way < (field == LITRYN_EDITOR_FIGURE_ID ? 1U : 2U); ++way)
    {
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        trial t = {.source = documents[0]};
        CHECK(session_of(documents[0], &memory, &policy, &t.s) && ready(t.s));
        char payload[160];
        const int length = snprintf(payload, sizeof(payload), "text%c%s%c%s%c", 0, forms[form].name,
                                    0, forms[form].value, 0);
        CHECK(length > 0 && (size_t)length < sizeof(payload));
        litryn_editor_receipt receipt;
        CHECK(executed(&t,
                       way ? (litryn_editor_command){.kind = LITRYN_EDITOR_TEXT_OBJECT_SET,
                                                     .text = payload,
                                                     .length = (size_t)length}
                           : (litryn_editor_command){.kind = LITRYN_EDITOR_FIGURE_SET,
                                                     .furniture_field = field,
                                                     .text = forms[form].value,
                                                     .length = strlen(forms[form].value)},
                       &receipt));
        CHECK((receipt.status == LITRYN_OK) == (forms[form].after != NULL) &&
              receipt.update.committed == (forms[form].after != NULL) &&
              bytes_are(t.s, documents[1]));
        if (receipt.update.committed)
        {
            CHECK(executed(&t, (litryn_editor_command){.kind = LITRYN_EDITOR_UNDO}, &receipt) &&
                  bytes_are(t.s, documents[0]));
        }
        litryn_editor_session_destroy(t.s);
        CHECK(!memory.live_count);
    }
    return true;
}

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts) || atexit(name_tried))
    {
        return 1;
    }
    for (int i = 1; i < argc; ++i)
    {
        listing = listing || !strcmp(argv[i], "--list");
        bytes_shown = bytes_shown || !strcmp(argv[i], "--bytes");
    }
    litryn_vector listed = {0};
    CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/object_option_effects.txt", &listed) &&
          litryn_vector_push(&listed, "", 1) == LITRYN_OK);
    bool passed = true;
    for (size_t i = 0; i < OBJECTS; ++i)
    {
        for (size_t k = 0; k < PLACES; ++k)
        {
            passed = object_at(&objects[i], k) && passed;
        }
        CHECK(gather(&objects[i]));
    }
    for (size_t change = 0; listing && change < CHANGES; ++change)
    {
        for (size_t i = 0; i < finding_count; ++i)
        {
            char line[sizeof(finding) + 128];
            CHECK(line_of(&findings[i], line, sizeof(line)));
            printf("%s", findings[i].change == change ? line + 1 : "");
        }
    }
    passed = passed && (listing || as_listed(listed.data));
    for (size_t i = 0; i < sizeof(forms) / sizeof(*forms); ++i)
    {
        trying.object = forms[i].before;
        trying.place = forms[i].name;
        trying.change = forms[i].value;
        CHECK(form_written(i));
        trying.object = NULL;
    }
    fprintf(listing ? stderr : stdout,
            "object options: %zu written, %zu as they stood, %zu lines\n", written_count,
            kept_count, finding_count);
    litryn_vector_destroy(&listed);
    litryn_font_opentype_destroy(session_native.fonts);
    return passed ? 0 : 1;
}
