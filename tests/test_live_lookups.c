/* What the session finds in its page's order and its source's tree, against a reading of every stop
 * and every node: the next stop of a story on either side, the command at a place of the source,
 * and a paragraph's first and last stops. Each is asked everywhere in documents with several
 * stories, formulas broken over lines, empty paragraphs and generated text. The implementations are
 * included, what they find standing in no header. */
#include "test_live_lookups.h"
#include "../app/live_session.c"
#include "font_catalogue.h"
#include "native_policy.h"
#include "platform.h"
#include "test.h"
#include "test_live_native.h"

/* The most stops of a story its neighbours are asked for, spread over it: each is found once more
 * by reading all of them. */
enum
{
    STOPS_ASKED = 600
};

/* Each kind of text, in stories of pages of their own and of one page's frames. */
static const char every_kind[] =
    "\\style(for: \\heading, numbering: arabic)\n"
    "\\command(marked, takes: inline){ return doc.content({doc.text('Mark: '), doc.forward(body), "
    "doc.text('kept')}) }\n"
    "\\paginate(first, size: a5, margin: 40mm){\n"
    "\\contents\n\n"
    "\\heading(one){A heading \\(a + b\\)}\n\n"
    "Plain words, \\strong{strong \\emph{and nested} words}, x^{up}, "
    "\\link(\"https://example.org\"){a "
    "link}, \\verb{code}, \\verb[=[more]=] and \\ref(one).\n\n"
    "\\blankline\n\n\\blankline\n\n\\blankline\n\n"
    "A formula over lines \\(a + b + c + d + e + f + g + h = i + j + k + l + m + n + o + p\\) and "
    "on\\newline after\\tab a tab,\\space a space \\nobreak{kept so} \\page-number.\n"
    "-- A remark.\n"
    "\\rectangle(width: 0.3in, height: 0.1in, fill: accent) begins, and ends "
    "\\rectangle(width: 0.3in, height: 0.1in, fill: accent)\n\n"
    "אבג Hebrew דהו words\n\n"
    "A note.\\footnote{\\marked{} in it.} \\marked{}\n\n"
    "\\marked{given} \\marked{}\n\n"
    "A note.\\footnote{Its text.\n\nMore of it.} An end one.\\endnote{Its text.}\n\n"
    "\\list{\n  \\item{One}\n  \\item{Two\\list{\\item{Deeper}\\item{\\blankline}}}\n}\n\n"
    "\\quote{Quoted words.\n\n\\blankline\n\nMore of them.}\n\n"
    "\\equation{a &= b + c \\\\ d &= e}\n\n"
    "\\figure(f){\\rectangle(width: 1in, height: 0.3in, fill: accent)\n\\caption{A caption}}\n\n"
    "\\table{\\row{\\cell{a}\n\\cell{\\blankline}}\n\\row{\\cell{c}\n\\cell{d e}}}\n\n"
    "\\verbatim{\nlines of\n\n  code\n}\n\n"
    "\\block(align: center){\nIn a block.\n\n\\block(style: \"none\"){In one in "
    "it.}\n\n\\blankline\n}\n\n"
    "\\endnotes\n}\n"
    "\\paginate(second){\\blankline}\n"
    "\\paginate(third){\n\\heading{Another}\n\nIts words.}\n"
    "\\page(shared, width: 6in, height: 6in){\n"
    "  \\frame(left, x: 1in, y: 1in, width: 1in, height: 0.5in)\n"
    "  \\frame(right, x: 3in, y: 1in, width: 2in, height: 3in)\n"
    "  \\frame(own, x: 1in, y: 3in, width: 2in, height: 2in){Words of a frame.}\n"
    "}\n"
    "\\story(threaded, through: [left, right]){Words that run from the one frame on into the "
    "other.\n\n\\blankline\n\nAnd end there.}\n";

/* The story's stop nearest to `from` on `side`, of all its stops read. */
static bool read_beside(const litryn_live_stops *in, const litryn_native_edit_stop *from, int side,
                        litryn_native_edit_stop *out, bool *found)
{
    *found = false;
    for (size_t i = 0; i < in->view.count * 2; ++i)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(in->index, i / 2, &cell) == LITRYN_OK);
        if (cell.target < in->first || cell.target >= in->end ||
            !litryn_native_edit_has_stop(&cell, i % 2 != 0))
        {
            continue;
        }
        litryn_native_edit_stop stop;
        CHECK(litryn_native_edit_stop_get(in->index, in->view.identity, i, &stop) == LITRYN_OK);
        if (litryn_native_edit_stop_order(&stop, from) * side > 0 &&
            (!*found || litryn_native_edit_stop_order(&stop, out) * side < 0))
        {
            *out = stop;
            *found = true;
        }
    }
    return true;
}

/* Every stop's neighbours in its story. */
static bool stops_beside(const litryn_live_session *s, const litryn_native_presentation *owner,
                         size_t *asked)
{
    native_selection story;
    CHECK(litryn_live_story_selection(s, owner, &story) == LITRYN_OK);
    litryn_live_stops in = {0};
    CHECK(litryn_live_stops_of(&story, &in) == LITRYN_OK);
    const size_t apart = 1 + story.owner->interaction.stop_count / STOPS_ASKED;
    size_t own = 0;
    for (size_t i = 0; i < in.view.count * 2; ++i)
    {
        litryn_native_edit_cell cell;
        CHECK(litryn_native_edit_read_cell(in.index, i / 2, &cell) == LITRYN_OK);
        if (cell.target < in.first || cell.target >= in.end ||
            !litryn_native_edit_has_stop(&cell, i % 2 != 0) || own++ % apart)
        {
            continue;
        }
        CHECK(litryn_native_edit_stop_get(in.index, in.view.identity, i, &in.caret) == LITRYN_OK);
        for (int side = -1; side < 2; side += 2)
        {
            litryn_native_edit_stop found_stop;
            litryn_native_edit_stop read_stop;
            bool found = false;
            bool read = false;
            CHECK(litryn_live_stop_beside(&in, &in.caret, side, &found_stop, &found) == LITRYN_OK &&
                  read_beside(&in, &in.caret, side, &read_stop, &read));
            if (found != read || (found && found_stop.id != read_stop.id))
            {
                fprintf(stderr, "stop %zu, side %d: %zu found, %zu read\n", i, side,
                        found ? found_stop.id : SIZE_MAX, read ? read_stop.id : SIZE_MAX);
                return false;
            }
            ++*asked;
        }
    }
    return true;
}

/* As `command_at`, of every child and option on the way read. */
static bool command_read(const litryn_authored_result *authored, size_t at, bool ending,
                         size_t *out)
{
    *out = at;
    litryn_authored_handle node = litryn_authored_result_root(authored);
    for (bool deeper = !ending || at; deeper;)
    {
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_node(authored, node, &info) == LITRYN_OK);
        deeper = false;
        for (size_t i = 0; !deeper && i < info.child_count + info.entry_count; ++i)
        {
            litryn_authored_entry entry = {0};
            CHECK((i < info.child_count
                       ? litryn_authored_result_child(authored, node, i, &entry.target)
                       : litryn_authored_result_entry(authored, node, i - info.child_count,
                                                      &entry)) == LITRYN_OK);
            litryn_authored_origin whole;
            deeper = holds_byte(authored, entry.target, at - ending, &whole);
            if (deeper)
            {
                node = entry.target;
                bool holds = false;
                if ((ending ? whole.start + whole.length : whole.start) == at)
                {
                    CHECK(holds_text(authored, node, &holds) == LITRYN_OK);
                }
                if (holds)
                {
                    *out = ending ? whole.start : whole.start + whole.length;
                    return true;
                }
            }
        }
    }
    return true;
}

static bool commands_at(const litryn_live_session *s, size_t *asked)
{
    const litryn_authored_result *const authored = document_authored(s);
    for (size_t at = 0; at <= litryn_source_length(s->source); ++at)
    {
        for (int ending = 0; ending < 2; ++ending)
        {
            size_t found;
            size_t read;
            CHECK(command_at(authored, at, ending != 0, &found) == LITRYN_OK &&
                  command_read(authored, at, ending != 0, &read));
            if (found != read)
            {
                fprintf(stderr, "command at %zu, ending %d: %zu found, %zu read\n", at, ending,
                        found, read);
                return false;
            }
            ++*asked;
        }
    }
    return true;
}

/* Asks everything of the document `source` in turn. */
static bool lookups_agree(const char *name, const char *source, size_t length, bool must)
{
    litryn_live_policy policy = session_policy();
    litryn_live_session *s = NULL;
    litryn_live_report report = {0};
    CHECK(litryn_live_create(litryn_allocator_system(), 1, &policy, source, length, &s) ==
              LITRYN_OK &&
          litryn_live_trust(s) == LITRYN_OK);
    const litryn_result made = litryn_live_prepare(s, 1, 1, 1, &report);
    if (made != LITRYN_OK || report.phase != LITRYN_LIVE_READY)
    {
        fprintf(stderr, "%s: not laid out (%d, phase %d, status %d)\n", name, (int)made,
                (int)report.phase, (int)report.status);
        litryn_live_destroy(s);
        return !must;
    }
    CHECK(litryn_live_adopt(s, 1, 1, 1, report.publication) == LITRYN_OK);
    const litryn_native_scene *const scene = snapshot_scene(&s->good);
    litryn_native_scene_view stories = {.story_count = 1};
    CHECK(!scene || litryn_native_scene_get(scene, &stories) == LITRYN_OK);
    size_t asked[3] = {0, 0, 0};
    size_t gaps = 0;
    bool agree = commands_at(s, &asked[1]);
    for (size_t i = 0; agree && i < stories.story_count; ++i)
    {
        const litryn_native_presentation *owner = &s->good.native;
        CHECK(!scene || (litryn_live_story_current(s, i) == LITRYN_OK &&
                         litryn_native_scene_child(scene, i, &owner) == LITRYN_OK));
        agree = stops_beside(s, owner, &asked[0]) && test_paragraph_ends_agree(s, owner, &asked[2]);
        for (size_t id = litryn_forward_gap_from(&owner->edits, NULL, 0, SIZE_MAX); id != SIZE_MAX;
             id = litryn_forward_gap_from(&owner->edits, NULL, id + 1, SIZE_MAX))
        {
            ++gaps;
        }
    }
    fprintf(stderr, "%s %s: %zu stories, %zu stops, %zu commands, %zu paragraphs, %zu gaps\n",
            agree ? "same" : "DIFFERS", name, stories.story_count, asked[0], asked[1], asked[2],
            gaps);
    litryn_live_destroy(s);
    return agree;
}

static bool file_agrees(const char *path, bool must)
{
    litryn_vector text = {0};
    CHECK(read_fixture(path, &text));
    const bool agree = lookups_agree(path, text.data, text.length, must);
    litryn_vector_destroy(&text);
    return agree;
}

/* Each of the catalogue's families that the repository holds, and the maths face. */
static bool faces_open(litryn_font_resource **out, size_t *size, litryn_vector *maths)
{
    const litryn_allocator allocator = litryn_allocator_system();
    *size = litryn_font_catalogue_face_count() * sizeof(litryn_font_resource);
    litryn_font_resource *faces = NULL;
    CHECK(litryn_allocate(allocator, *size, _Alignof(litryn_font_resource), (void **)&faces) ==
          LITRYN_OK);
    memset(faces, 0, *size);
    for (size_t i = 0; i < litryn_font_catalogue_family_count(); ++i)
    {
        size_t missing;
        const litryn_result read = litryn_font_catalogue_read(
            allocator, LITRYN_TEST_ROOT "/dependencies/fonts", i, faces, &missing);
        CHECK(read == LITRYN_OK || read == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    session_native.catalogue = *out = faces;
    CHECK(read_fixture(LITRYN_TEST_ROOT "/dependencies/fonts/stix-two-math/STIXTwoMath-Regular.otf",
                       maths));
    session_native.math_font =
        (litryn_font_resource){.bytes = maths->data, .length = maths->length};
    return true;
}

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    litryn_font_resource *faces = NULL;
    litryn_vector maths = {0};
    size_t size = 0;
    if (!session_fonts(&fonts) || !faces_open(&faces, &size, &maths))
    {
        return 1;
    }
    static const char *const files[] = {"declared-commands", "footnotes", "frame-text",
                                        "headings",          "maths",     "tables",
                                        "copying",           "indents"};
    bool agree = argc > 1 || lookups_agree("every kind", every_kind, sizeof(every_kind) - 1, true);
    for (size_t i = 0; argc == 1 && i < sizeof(files) / sizeof(*files); ++i)
    {
        char path[512];
        snprintf(path, sizeof(path), "%s/examples/%s.litryn", LITRYN_TEST_ROOT, files[i]);
        agree = file_agrees(path, true) && agree;
    }
    /* Any other document, by hand. */
    for (int i = 1; i < argc; ++i)
    {
        agree = file_agrees(argv[i], false) && agree;
    }
    litryn_font_catalogue_release(litryn_allocator_system(), faces);
    litryn_deallocate(litryn_allocator_system(), faces, size, _Alignof(litryn_font_resource));
    litryn_vector_destroy(&maths);
    litryn_font_opentype_destroy(session_native.fonts);
    return !agree || fonts.live_count || fonts.metadata_error;
}
