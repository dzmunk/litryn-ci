/* The editor's session answers a request of the language service (litryn_editor_session_language)
 * as `litryn lsp` does about the same file, its places those of the text the Source pane shows. */
#include "editor_session_internal.h"
#include "example_documents.h"
#include "file_uri.h"
#include "language_desk.h"
#include "library.h"
#include "platform.h"
#include "test_live_native.h"
#include <stdarg.h>

static litryn_u64 revision_of(const litryn_editor_session *s)
{
    return litryn_editor_session_state(s).revision;
}

/* A session over `source`, with nothing composed. */
static litryn_editor_session *open_with(test_allocator_state *memory, const void *source,
                                        size_t length)
{
    const litryn_live_policy policy = session_policy();
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(memory), 5, &policy, source,
                                                  length, NULL, 0, NULL, &s) == LITRYN_OK);
    return s;
}

static void supply(litryn_editor_session *s, const char *path, const char *text)
{
    CHECK(litryn_editor_session_library_supply(s, path, text, strlen(text)) == LITRYN_OK);
}

/* The source's bytes [start, end) replaced, as an edit in Source. */
static void edit(litryn_editor_session *s, litryn_u64 sequence, size_t start, size_t end,
                 const char *text, size_t length)
{
    litryn_editor_source_change change = {.text = text, .length = length};
    litryn_editor_receipt receipt;
    CHECK(litryn_source_projection_to_utf16(s->projection, revision_of(s), start, &change.from) ==
              LITRYN_OK &&
          litryn_source_projection_to_utf16(s->projection, revision_of(s), end, &change.to) ==
              LITRYN_OK);
    const litryn_editor_command command = {.sequence = sequence,
                                           .revision = revision_of(s),
                                           .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                           .changes = &change,
                                           .count = 1};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
}

/* A request about unit `unit` of the text the pane shows. */
static litryn_result request(litryn_editor_session *s, const char *method, size_t unit,
                             litryn_vector *out)
{
    char text[192];
    CHECK((size_t)snprintf(
              text, sizeof(text),
              "{\"method\":\"%s\",\"params\":{\"position\":{\"line\":0,\"character\":%zu}}}",
              method, unit) < sizeof(text));
    return litryn_editor_session_language(s, revision_of(s), text, strlen(text), SIZE_MAX, out);
}

/* What mends the problem `code` at the units [from, to) of the text the pane shows. */
static litryn_result mend(litryn_editor_session *s, unsigned code, size_t from, size_t to,
                          litryn_vector *out)
{
    char text[256];
    CHECK((size_t)snprintf(text, sizeof(text),
                           "{\"method\":\"textDocument/codeAction\",\"params\":{\"context\":"
                           "{\"diagnostics\":[{\"range\":{\"start\":{\"line\":0,\"character\":%zu},"
                           "\"end\":{\"line\":0,\"character\":%zu}},\"code\":%u,\"data\":4}]}}}",
                           from, to, code) < sizeof(text));
    return litryn_editor_session_language(s, revision_of(s), text, strlen(text), SIZE_MAX, out);
}

static const char *reading = "a text"; /* What a failure is said of. */

/* The answer about byte `at` of the source, read; its text in `body`. */
static litryn_json answered(litryn_editor_session *s, const char *method, size_t at,
                            litryn_vector *body)
{
    size_t unit = 0;
    litryn_json json;
    CHECK(litryn_source_projection_to_utf16(s->projection, revision_of(s), at, &unit) == LITRYN_OK);
    const litryn_result r = request(s, method, unit, body);
    if (r != LITRYN_OK)
    {
        fprintf(stderr, "%s: %s at %zu: result %d\n", reading, method, at, (int)r);
        CHECK(false);
    }
    CHECK(litryn_json_read(litryn_allocator_system(), body->data, body->length, &json) ==
          LITRYN_OK);
    return json;
}

/* The byte at a place of an answer: the session's, or the desk's when there is one. */
static size_t byte_at(const litryn_json *json, size_t value, const litryn_editor_session *s,
                      desk *d)
{
    size_t byte = 0;
    litryn_line_place place;
    CHECK(litryn_language_read_place(json, value, &place));
    if (d)
    {
        const litryn_language_view view = view_of(d);
        CHECK(litryn_line_index_byte(view.lines, view.source, view.unit, place, &byte) ==
              LITRYN_OK);
        return byte;
    }
    CHECK(!place.line && litryn_source_projection_to_byte(s->projection, revision_of(s),
                                                          place.character, &byte) == LITRYN_OK);
    return byte;
}

/* An answer with each of its ranges as the bytes it covers. */
static litryn_vector in_bytes(const litryn_json *json, const litryn_editor_session *s, desk *d)
{
    litryn_vector out;
    const litryn_json_value *values = json->values.data;
    size_t copied = 0;
    CHECK(litryn_vector_init(&out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    for (size_t i = 0; i < json->values.length; ++i)
    {
        const size_t start = litryn_json_member(json, i, "start");
        const size_t end = litryn_json_member(json, i, "end");
        char range[64];
        if (start == LITRYN_JSON_NONE || end == LITRYN_JSON_NONE)
        {
            continue;
        }
        const int length = snprintf(range, sizeof(range), "[%zu,%zu]", byte_at(json, start, s, d),
                                    byte_at(json, end, s, d));
        CHECK(litryn_vector_append(&out, json->bytes + copied, values[i].start - copied) ==
                  LITRYN_OK &&
              litryn_vector_append(&out, range, (size_t)length) == LITRYN_OK);
        copied = values[i].start + values[i].length;
    }
    CHECK(litryn_vector_append(&out, json->bytes + copied, values[0].length - copied) ==
              LITRYN_OK &&
          litryn_vector_append(&out, "", 1) == LITRYN_OK);
    return out;
}

/* Both answer the same about byte `at`. */
static void same_answer(desk *d, litryn_editor_session *s, const char *method, size_t at)
{
    litryn_vector bodies[2];
    litryn_json read[2] = {answered(s, method, at, &bodies[0]), ask(d, method, at, &bodies[1])};
    litryn_vector plain[2] = {in_bytes(&read[0], s, NULL), in_bytes(&read[1], s, d)};
    if (strcmp(plain[0].data, plain[1].data))
    {
        fprintf(stderr, "%s: %s at %zu\nthe session: %s\nlitryn lsp: %s\n", reading, method, at,
                (const char *)plain[0].data, (const char *)plain[1].data);
        CHECK(false);
    }
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_vector_destroy(&plain[i]);
        litryn_json_destroy(&read[i]);
        litryn_vector_destroy(&bodies[i]);
    }
}

/* The bytes that a range of an answer covers in the text it leads to, `read` of the disk: of the
 * session, whose places there are units as of its own text, or of the desk. */
static void add_place(const litryn_json *json, size_t range, const desk *d,
                      const litryn_vector *read, litryn_vector *out)
{
    litryn_source *source = NULL;
    litryn_line_index lines;
    litryn_source_projection *units = NULL;
    size_t ends[2] = {0};
    char text[64];
    CHECK(litryn_source_create(litryn_allocator_system(), read->data, read->length, &source) ==
          LITRYN_OK);
    CHECK(litryn_line_index_create(litryn_allocator_system(), source, &lines) == LITRYN_OK);
    CHECK(litryn_source_projection_create(litryn_allocator_system(), read->data, read->length, 1,
                                          SIZE_MAX, LITRYN_PROJECTION_COPY, &units) == LITRYN_OK);
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_line_place place;
        CHECK(litryn_language_read_place(json, litryn_json_member(json, range, i ? "end" : "start"),
                                         &place));
        CHECK(d || !place.line);
        CHECK((d ? litryn_line_index_byte(&lines, source, d->unit, place, ends + i)
                 : litryn_source_projection_to_byte(units, 1, place.character, ends + i)) ==
              LITRYN_OK);
    }
    const int length = snprintf(text, sizeof(text), "[%zu,%zu]", ends[0], ends[1]);
    CHECK(litryn_vector_append(out, text, (size_t)length) == LITRYN_OK);
    litryn_source_projection_destroy(units);
    litryn_line_index_destroy(&lines);
    litryn_source_destroy(source);
}

/* The places a name is declared at, each the file's path in the folder `root` and the bytes there:
 * the session's, whose own text stands at `own`, or the desk's. */
static litryn_vector declared_in_bytes(const litryn_json *json, const desk *d, const char *root,
                                       const char *own)
{
    litryn_vector out;
    CHECK(litryn_vector_init(&out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    const bool any = litryn_json_kind_of(json, 0) == LITRYN_JSON_ARRAY;
    for (size_t link = any ? litryn_json_first(json, 0) : LITRYN_JSON_NONE;
         link != LITRYN_JSON_NONE; link = litryn_json_next(json, 0, link))
    {
        char path[4096];
        litryn_spelling named;
        litryn_vector read;
        const bool whole = file_told(json, litryn_json_member(json, link, "targetUri"), &named);
        CHECK(whole == (d != NULL));
        const bool inside = !whole && named.length;
        CHECK((size_t)snprintf(path, sizeof(path), "%s%s%s", inside ? root : "", inside ? "/" : "",
                               named.length ? named.bytes : own) < sizeof(path));
        CHECK(litryn_platform_read_file(litryn_allocator_system(), path, SIZE_MAX, &read, NULL) ==
              LITRYN_OK);
        CHECK(litryn_vector_append(&out, path, strlen(path)) == LITRYN_OK);
        add_place(json, litryn_json_member(json, link, "targetRange"), d, &read, &out);
        add_place(json, litryn_json_member(json, link, "targetSelectionRange"), d, &read, &out);
        litryn_vector_destroy(&read);
        litryn_spelling_destroy(&named);
    }
    CHECK(litryn_vector_append(&out, "", 1) == LITRYN_OK);
    return out;
}

/* Both find what is named at byte `at` declared at the same places. The files are read as they are
 * on the disk, so neither text is edited. */
static size_t same_places(desk *d, litryn_editor_session *s, const char *path, size_t at)
{
    static const char method[] = "textDocument/definition";
    char root[4096];
    const char *main = litryn_language_project_main(document_of(d))->path;
    litryn_vector bodies[2];
    litryn_json read[2] = {answered(s, method, at, &bodies[0]), ask(d, method, at, &bodies[1])};
    CHECK((size_t)snprintf(root, sizeof(root), "%.*s", (int)(strrchr(main, '/') - main), main) <
          sizeof(root));
    litryn_vector places[2] = {declared_in_bytes(&read[0], NULL, root, path),
                               declared_in_bytes(&read[1], d, root, path)};
    if (strcmp(places[0].data, places[1].data))
    {
        fprintf(stderr, "%s: declared, at %zu\nthe session: %s\nlitryn lsp: %s\n", reading, at,
                (const char *)places[0].data, (const char *)places[1].data);
        CHECK(false);
    }
    const size_t found = places[0].length > 1;
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_vector_destroy(&places[i]);
        litryn_json_destroy(&read[i]);
        litryn_vector_destroy(&bodies[i]);
    }
    return found;
}

/* Supplies the files that `text` names in the folder `root`, and those that these name. */
static void supply_named(litryn_editor_session *s, const char *root, const char *text,
                         size_t length)
{
    for (size_t at = 0; at < length; ++at)
    {
        char path[4096];
        char name[256];
        litryn_vector bytes;
        const char *from = text + at + 1;
        const char *to = text[at] == '"' ? memchr(from, '"', length - at - 1) : NULL;
        const size_t size = to ? (size_t)(to - from) : 0;
        const unsigned char *spelled = (const unsigned char *)from;
        const bool source = size < sizeof(name) && litryn_library_path_valid(spelled, size);
        if (size >= sizeof(name) ||
            (!source && !litryn_resource_path_valid(spelled, size) &&
             !litryn_font_path_valid(spelled, size) && !litryn_profile_path_valid(spelled, size)))
        {
            continue;
        }
        (void)snprintf(name, sizeof(name), "%.*s", (int)size, from);
        CHECK((size_t)snprintf(path, sizeof(path), "%s/%s", root, name) < sizeof(path));
        if (litryn_platform_read_file(litryn_allocator_system(), path, SIZE_MAX, &bytes, NULL) !=
            LITRYN_OK)
        {
            continue;
        }
        CHECK(litryn_editor_session_library_supply(s, name, bytes.data, bytes.length) == LITRYN_OK);
        if (source)
        {
            supply_named(s, root, bytes.data, bytes.length);
        }
        litryn_vector_destroy(&bytes);
    }
}

/* The session of the file `d` has open, as the editor holds it: a file of a book or a library
 * within the document that names it. */
static litryn_editor_session *session_of(desk *d, const char *path, const litryn_vector *text,
                                         test_allocator_state *memory)
{
    char root[4096];
    const char *main = litryn_language_project_main(document_of(d))->path;
    const size_t folder = (size_t)(strrchr(main, '/') - main);
    CHECK(folder < sizeof(root));
    (void)snprintf(root, sizeof(root), "%.*s", (int)folder, main);
    litryn_editor_session *s = open_with(memory, text->data, text->length);
    if (strcmp(main, path))
    {
        litryn_vector bytes;
        CHECK(litryn_platform_read_file(litryn_allocator_system(), main, SIZE_MAX, &bytes, NULL) ==
              LITRYN_OK);
        CHECK(litryn_editor_session_library_supply(s, main + folder + 1, bytes.data,
                                                   bytes.length) == LITRYN_OK);
        supply_named(s, root, bytes.data, bytes.length);
        CHECK(litryn_editor_session_book_context(s, main + folder + 1, path + folder + 1) ==
              LITRYN_OK);
        litryn_vector_destroy(&bytes);
    }
    supply_named(s, root, text->data, text->length);
    return s;
}

typedef struct tally
{
    size_t documents, parts, places, declared, cut;
} tally;

/* Opens the folder of an example of several files: one opened by itself is part of the document
 * there that names it. */
static void open_project(desk *d, const char *path)
{
    static const char examples[] = LITRYN_TEST_ROOT "/examples/";
    const char *name = strchr(path + sizeof(examples) - 1, '/');
    char uri[4200];
    if (name)
    {
        (void)snprintf(uri, sizeof(uri), FILE_URI "%.*s", (int)(name - path), path);
        CHECK(litryn_language_workspace_folder(&d->workspace, uri, true) == LITRYN_OK);
    }
}

static void same_at(desk *d, litryn_editor_session *s, size_t at)
{
    same_answer(d, s, "textDocument/completion", at);
    same_answer(d, s, "textDocument/hover", at);
    same_answer(d, s, "textDocument/signatureHelp", at);
}

/* Where names stand in a text, one of every few, and there with the rest of its line not written
 * yet. */
static void example_answers(void *user, const char *path)
{
    tally *t = user;
    desk d;
    litryn_vector text;
    litryn_vector ends; /* size_t */
    test_allocator_state memory = {0};
    reading = path;
    CHECK(litryn_platform_read_file(litryn_allocator_system(), path, SIZE_MAX, &text, NULL) ==
          LITRYN_OK);
    CHECK(litryn_vector_init(&ends, litryn_allocator_system(), sizeof(size_t), _Alignof(size_t)) ==
          LITRYN_OK);
    sit_down(&d, path, text.data, text.length);
    open_project(&d, path);
    d.unit = LITRYN_LINE_UTF16;
    d.client = (litryn_language_client){.nested = true,
                                        .described = true,
                                        .linked = true,
                                        .marked_offer = true,
                                        .marked_name = true};
    litryn_editor_session *s = session_of(&d, path, &text, &memory);
    t->parts += strcmp(litryn_language_project_main(document_of(&d))->path, path) != 0;
    same_answer(&d, s, "textDocument/documentSymbol", 0);
    litryn_syntax_node_info info;
    for (size_t node = 0; litryn_syntax_tree_node(d.file->text.syntax, node, &info) == LITRYN_OK;
         ++node)
    {
        const size_t end = info.start + info.length;
        const bool name = info.kind == LITRYN_SYNTAX_NAME || info.kind == LITRYN_SYNTAX_SYMBOL;
        CHECK(!name || litryn_vector_append(&ends, &end, 1) == LITRYN_OK);
    }
    const size_t step = 1 + ends.length / (test_size_reduced() ? 5 : 20);
    const char *bytes = text.data;
    litryn_u64 sequence = 0;
    for (size_t i = 0; i < ends.length; i += step)
    {
        const size_t at = ((const size_t *)ends.data)[i];
        same_at(&d, s, at);
        t->declared += same_places(&d, s, path, at);
        ++t->places;
        if (i / step % 5 == 0)
        {
            size_t end = at;
            while (end < text.length && bytes[end] != '\n' && bytes[end] != '\r')
            {
                ++end;
            }
            edit(s, ++sequence, at - 1, end, "(", 1);
            write_over(&d, at - 1, end - at + 1, "(", 1);
            same_at(&d, s, at);
            edit(s, ++sequence, at - 1, at, bytes + at - 1, end - at + 1);
            write_over(&d, at - 1, 1, bytes + at - 1, end - at + 1);
            ++t->cut;
        }
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    stand_up(&d);
    litryn_vector_destroy(&ends);
    litryn_vector_destroy(&text);
    ++t->documents;
}

static void test_examples(void)
{
    tally t = {0};
    each_document(LITRYN_TEST_ROOT "/examples", example_answers, &t);
    CHECK(t.documents && t.parts && t.declared);
    printf("PASS %zu examples, %zu of them parts of another: the session's answers are those of "
           "litryn lsp at %zu names, %zu found declared, and at %zu where a line ends unfinished\n",
           t.documents, t.parts, t.places, t.declared, t.cut);
}

/* Every one of `names`, between spaces, is offered at byte `at` when `are`, and none otherwise. */
static void offers(litryn_editor_session *s, size_t at, const char *names, bool are)
{
    char label[128];
    litryn_vector body;
    litryn_json json = answered(s, "textDocument/completion", at, &body);
    CHECK(litryn_vector_append(&body, "", 1) == LITRYN_OK);
    for (size_t length; *names; names += length + (names[length] == ' '))
    {
        length = strcspn(names, " ");
        CHECK((size_t)snprintf(label, sizeof(label), "{\"label\":\"%.*s\",", (int)length, names) <
              sizeof(label));
        if ((strstr(body.data, label) != NULL) != are)
        {
            fprintf(stderr, "at %zu %.*s is %s: %s\n", at, (int)length, names,
                    are ? "not offered" : "offered", (const char *)body.data);
            CHECK(false);
        }
    }
    litryn_json_destroy(&json);
    litryn_vector_destroy(&body);
}

/* A session over `marked`, its caret at the bar. */
static litryn_editor_session *open_at(test_allocator_state *memory, const char *marked, size_t *at)
{
    char text[1024];
    *at = cut_bar(marked, text, sizeof(text));
    return open_with(memory, text, strlen(text));
}

static void closed(litryn_editor_session *s, const test_allocator_state *memory)
{
    litryn_editor_session_destroy(s);
    CHECK(!memory->live_count && !memory->metadata_error);
}

/* A place is a unit of the text the pane shows: no byte order mark, one unit for a line's end
 * whatever ends it and for bytes no UTF-8 holds, two for a character past U+FFFF. */
static void test_places(void)
{
    static const char source[] = "\xef\xbb\xbf\\paginate(a){\r\nx\xff\xfe \xf0\x9f\x98\x80 "
                                 "\\head\r\n}\r\n";
    test_allocator_state memory = {0};
    litryn_vector body;
    litryn_editor_session *s = open_with(&memory, source, sizeof(source) - 1);
    CHECK(request(s, "textDocument/completion", 24, &body) == LITRYN_OK);
    CHECK(litryn_vector_append(&body, "", 1) == LITRYN_OK);
    CHECK(strstr(body.data, "{\"label\":\"heading\",") &&
          strstr(body.data, "\"range\":{\"start\":{\"line\":0,\"character\":21},"
                            "\"end\":{\"line\":0,\"character\":25}},\"newText\":\"heading\""));
    litryn_vector_destroy(&body);
    CHECK(request(s, "textDocument/hover", 3, &body) == LITRYN_OK);
    CHECK(litryn_vector_append(&body, "", 1) == LITRYN_OK);
    CHECK(strstr(body.data, "`\\\\paginate(") &&
          strstr(body.data, "\"range\":{\"start\":{\"line\":0,\"character\":1},"
                            "\"end\":{\"line\":0,\"character\":9}}"));
    litryn_vector_destroy(&body);
    closed(s, &memory);
    puts("PASS a place is a unit of the text the pane shows");
}

/* The name at byte `at` is found declared in the file the project calls `path`, "" for the
 * session's own, where `name` stands first in its text. */
static void leads(litryn_editor_session *s, size_t at, const char *path, const char *text,
                  const char *name)
{
    char wanted[256];
    litryn_vector body;
    litryn_json json = answered(s, "textDocument/definition", at, &body);
    const size_t start = (size_t)(strstr(text, name) - text);
    const size_t link = litryn_json_first(&json, 0);
    CHECK(litryn_json_kind_of(&json, 0) == LITRYN_JSON_ARRAY && link != LITRYN_JSON_NONE);
    CHECK(litryn_json_is(&json, litryn_json_member(&json, link, "targetUri"), path));
    CHECK((size_t)snprintf(wanted, sizeof(wanted),
                           "\"targetSelectionRange\":{\"start\":{\"line\":0,\"character\":%zu},"
                           "\"end\":{\"line\":0,\"character\":%zu}}",
                           start, start + strlen(name)) < sizeof(wanted));
    CHECK(litryn_vector_append(&body, "", 1) == LITRYN_OK);
    CHECK(strstr(body.data, wanted) != NULL);
    litryn_json_destroy(&json);
    litryn_vector_destroy(&body);
}

/* What another file of the project declares is offered where it may be written, and a name leads
 * there. */
static void test_projects(void)
{
    static const char main[] = "\\style(quiet, font-size: 9pt)\n"
                               "\\use(house, file: \"house.litryn\")\n"
                               "\\include(\"parts/one.litryn\")\n"
                               "\\paginate(b){\\heading(coast, level: 1){Coast}}\n";
    static const char house[] = "\\command(chip, inputs: (kind: \\choice([rust, slate]))){return "
                                "kind}\n\\style(hushed, font-size: 8pt)\n";
    test_allocator_state memory = {0};
    size_t at = 0;

    /* The main file. */
    litryn_editor_session *s = open_at(&memory,
                                       "\\use(house, file: \"house.litryn\")\n"
                                       "\\include(\"parts/one.litryn\")\n"
                                       "\\paginate(b){\\ref(|)}\n",
                                       &at);
    supply(s, "house.litryn", house);
    supply(s, "parts/one.litryn", "\\paginate(a){\\heading(tide, level: 1){Tide}}\n");
    offers(s, at, "tide", true);
    offers(s, at, "coast", false);
    /* The files it was given are those of its folders. */
    supply(s, "parts/two.litryn", "\\paginate(c){}\n");
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(s, &length);
    const size_t one = (size_t)(strstr(bytes, "parts/one") - bytes);
    offers(s, one, "parts/ house.litryn", true);
    offers(s, one + 6, "two.litryn", true);
    offers(s, one + 6, "house.litryn", false);
    /* Another file of theirs is known as soon as the session is given it. */
    supply(s, "parts/one.litryn", "\\paginate(a){\\heading(ebb, level: 1){Ebb}}\n");
    offers(s, at, "ebb", true);
    offers(s, at, "tide", false);
    edit(s, 1, at, at, "ebb", 3);
    leads(s, at, "parts/one.litryn", "\\paginate(a){\\heading(ebb, level: 1){Ebb}}\n", "ebb");
    bytes = (const char *)litryn_editor_session_bytes(s, &length);
    leads(s, (size_t)(strstr(bytes, "house.litryn") - bytes), "house.litryn", house, "");
    closed(s, &memory);

    /* A chapter, within its book. */
    s = open_at(&memory, "\\paginate(a){\\block(style: |){x}}\n", &at);
    supply(s, "book.litryn", main);
    supply(s, "house.litryn", house);
    CHECK(litryn_editor_session_book_context(s, "book.litryn", "parts/one.litryn") == LITRYN_OK);
    offers(s, at, "quiet house.hushed", true);
    offers(s, at, "hushed", false);
    supply(s, "house.litryn", "\\style(soft, font-size: 8pt)\n");
    offers(s, at, "house.soft", true);
    edit(s, 1, at, at, "quiet", 5);
    leads(s, at, "book.litryn", main, "quiet");
    edit(s, 2, at, at + 5, "house.soft", 10);
    leads(s, at, "book.litryn", main, "house");
    leads(s, at + 6, "house.litryn", "\\style(soft, font-size: 8pt)\n", "soft");
    closed(s, &memory);

    /* A library, within a document that uses it: it names what is its own. */
    s = open_at(&memory,
                "\\command(chip, inputs: (kind: \\choice([rust, slate]))){return kind}\n"
                "\\style(hushed, font-size: 8pt)\n\\style(low, base: |)\n",
                &at);
    supply(s, "book.litryn", main);
    supply(s, "parts/one.litryn", "\\paginate(a){}\n");
    supply(s, "house.litryn", house);
    CHECK(litryn_editor_session_book_context(s, "book.litryn", "house.litryn") == LITRYN_OK);
    offers(s, at, "hushed", true);
    offers(s, at, "quiet house.hushed", false);
    edit(s, 1, at, at, "hushed", 6);
    bytes = (const char *)litryn_editor_session_bytes(s, &length);
    leads(s, at, "", bytes, "hushed");
    closed(s, &memory);

    /* A document that lacks one of its files has the names its own text gives. */
    s = open_at(&memory,
                "\\style(quiet, font-size: 9pt)\n\\include(\"gone.litryn\")\n"
                "\\paginate(b){\\block(style: |){x}}\n",
                &at);
    offers(s, at, "quiet", true);
    closed(s, &memory);
    puts("PASS a file of a project is offered what it can name, and a name leads to its file");
}

/* A fix as it is to be written, its edits with ' for a quote. */
typedef struct mending
{
    const char *title, *kind, *file, *edits;
    bool best;
} mending;

#define EDIT(from, to, text) \
    "{'range':{'start':{'line':0,'character':" #from "},'end':{'line':0,'character':" #to \
    "}},'newText':'" text "'}"

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void add_format(litryn_vector *out, const char *format, ...)
{
    char text[512];
    va_list values;
    va_start(values, format);
    const int length = vsnprintf(text, sizeof(text), format, values);
    va_end(values);
    CHECK(length >= 0 && (size_t)length < sizeof(text));
    CHECK(litryn_vector_append(out, text, (size_t)length) == LITRYN_OK);
}

/* What mends the problem `code` that stands at `call` is `wanted`, each with the problem as it was
 * sent. */
static void mended(litryn_editor_session *s, unsigned code, const char *call, const mending *wanted,
                   size_t count)
{
    size_t units[2];
    size_t length = 0;
    litryn_vector all;
    litryn_vector out;
    const char *bytes = (const char *)litryn_editor_session_bytes(s, &length);
    const size_t start = (size_t)(strstr(bytes, call) - bytes);
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(litryn_source_projection_to_utf16(s->projection, revision_of(s),
                                                start + (i ? strlen(call) : 0),
                                                units + i) == LITRYN_OK);
    }
    CHECK(litryn_vector_init(&all, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    add_format(&all, "[");
    for (size_t i = 0; i < count; ++i)
    {
        const mending *w = &wanted[i];
        add_format(&all, "%s{'title':'%s','kind':'quickfix.%s','diagnostics':[", i ? "," : "",
                   w->title, w->kind);
        add_format(&all,
                   "{'range':{'start':{'line':0,'character':%zu},'end':{'line':0,'character':%zu}},"
                   "'code':%u,'data':4}],%s",
                   units[0], units[1], code, w->best ? "'isPreferred':true," : "");
        add_format(&all, "'edit':{'changes':{'%s':[%s]}}}", w->file, w->edits);
    }
    add_format(&all, "]");
    char *text = all.data;
    for (size_t i = 0; i < all.length; ++i)
    {
        text[i] = text[i] == '\'' ? '"' : text[i];
    }
    CHECK(mend(s, code, units[0], units[1], &out) == LITRYN_OK);
    if (out.length != all.length || memcmp(out.data, text, all.length) != 0)
    {
        fprintf(stderr, "%s\n  wanted %.*s\n  said   %.*s\n", call, (int)all.length, text,
                (int)out.length, (const char *)out.data);
        CHECK(false);
    }
    litryn_vector_destroy(&out);
    litryn_vector_destroy(&all);
}

/* A problem's fix is an edit of the text the pane shows, or of another file of the project. */
static void test_fixes(void)
{
    static const char source[] = "\xef\xbb\xbf\\paginate(a){\r\n\xf0\x9f\x98\x80 "
                                 "\\nosuch{y} z\r\n}\r\n";
    static const char main[] = "\\include(\"parts/one.litryn\")\n\\paginate(b){\\ref(tide)}\n";
    static const char calls[] =
        "\\command(shout, inputs: (level: 1), takes: inline){ return body }\n"
        "\\paginate(a){\\shout(levle: 2){x}}\n";
    static const mending kept = {"Remove the command and keep its text", "remove-command", "",
                                 EDIT(17, 25, "") "," EDIT(26, 27, ""), false};
    /* A style goes after the last declaration. */
    static const mending numbered[] = {
        {"Number this one", "number-one", "parts/one.litryn", EDIT(26, 26, ", numbering: arabic"),
         false},
        {"Number all level 1 headings", "number-all", "",
         EDIT(53, 53, "\\u000a\\\\style(for: \\\\heading(level: 1), numbering: arabic)"), false},
        {"Show its title instead", "show-title", "", EDIT(51, 51, ", show: title"), false}};
    static const mending renamed[] = {
        {"Remove the option", "remove-option", "", EDIT(85, 95, ""), false},
        {"Use level", "rename", "", EDIT(86, 91, "level"), true}};
    test_allocator_state memory = {0};
    litryn_editor_session *s = open_with(&memory, source, sizeof(source) - 1);
    mended(s, 2005, "\\nosuch{y}", &kept, 1);
    mended(s, 3150, "\\nosuch{y}", NULL, 0);
    closed(s, &memory);
    s = open_with(&memory, main, sizeof(main) - 1);
    supply(s, "parts/one.litryn", "\\paginate(a){\\heading(tide){Tide}}\n");
    mended(s, 2006, "\\ref(tide)", numbered, sizeof(numbered) / sizeof(*numbered));
    closed(s, &memory);
    /* An input of the document's own command, which only running that finds. */
    s = open_with(&memory, calls, sizeof(calls) - 1);
    mended(s, 3018, "levle", renamed, sizeof(renamed) / sizeof(*renamed));
    closed(s, &memory);
    puts("PASS a problem's fixes are edits of the text the pane shows and of its project's files");
}

/* A body still open takes what follows into it; what that declares is offered all the same, once it
 * was read before, whether or not something else is unfinished in the text all along. */
static void test_unfinished(void)
{
    static const char written[] = "page(cover){\\frame(photo){\\";
    static const char *const marked[] = {"\\|\n\\artwork(star){\n"
                                         "\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, "
                                         "fill: black)\n}\n\\paginate(b){Text}\n",
                                         "\\|\n\\artwork(star){\n"
                                         "\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, "
                                         "fill: black)\n}\n\\paginate(b, columns: "
                                         "){Text}\n"};
    for (size_t i = 0; i < sizeof(marked) / sizeof(*marked); ++i)
    {
        test_allocator_state memory = {0};
        size_t at = 0;
        litryn_editor_session *s = open_at(&memory, marked[i], &at);
        offers(s, at, "page", true);
        edit(s, 1, at, at, written, sizeof(written) - 1);
        offers(s, at + sizeof(written) - 1, "star", true);
        closed(s, &memory);
    }
    puts("PASS what follows a body that is still open is offered in it");
}

static void trust(litryn_editor_session *s, litryn_u64 sequence)
{
    litryn_editor_receipt receipt;
    const litryn_editor_command command = {
        .sequence = sequence, .revision = revision_of(s), .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
}

/* An answer needs no trust, and no Lua runs for it then. Where the document's Lua may run, the
 * answer reads the graph every other question about the revision reads, whose Lua runs once. */
static void test_lua(void)
{
    static const char marked[] =
        "\\command(wide, inputs: (cols: integer), returns: length){ cols * inch }\n"
        "\\page(p){\\frame(f, x: 0in, y: 0in, width: \\wide(cols: 2), height: 1in){\\body}}\n"
        "\\paginate(b){\\ref(|)}\n";
    for (int trusted = 0; trusted < 2; ++trusted)
    {
        test_allocator_state memory = {0};
        size_t at = 0;
        litryn_publishing_report graph = {0};
        litryn_editor_session *s = open_at(&memory, marked, &at);
        if (trusted)
        {
            trust(s, 1);
        }
        offers(s, at, "f", true);
        CHECK(litryn_editor_session_state(s).lua_runs == (litryn_u64)trusted);
        CHECK(litryn_editor_session_publishing(s, revision_of(s), &graph) == LITRYN_OK);
        litryn_publishing_report_destroy(&graph);
        CHECK(litryn_editor_session_state(s).lua_runs == (litryn_u64)trusted);
        closed(s, &memory);
    }
    puts("PASS an answer runs no Lua that was not allowed, and none a second time");
}

/* What is no request about this revision is refused, and leaves nothing. */
static void test_refusals(void)
{
    static const char *const requests[] = {
        "",
        "{",
        "[]",
        "{\"params\":{\"position\":{\"line\":0,\"character\":0}}}",
        "{\"method\":7,\"params\":{\"position\":{\"line\":0,\"character\":0}}}",
        "{\"method\":\"textDocument/rename\",\"params\":{}}",
        "{\"method\":\"textDocument/hover\"}",
        "{\"method\":\"textDocument/hover\",\"params\":{}}",
        "{\"method\":\"textDocument/codeAction\",\"params\":{}}",
        "{\"method\":\"textDocument/"
        "hover\",\"params\":{\"position\":{\"line\":1,\"character\":0}}}",
        "{\"method\":\"textDocument/"
        "hover\",\"params\":{\"position\":{\"line\":0,\"character\":99}}}",
        /* Its answer is in lines, which the pane's text has not here. */
        "{\"method\":\"textDocument/foldingRange\",\"params\":{}}",
    };
    static const char asked[] = "{\"method\":\"textDocument/"
                                "hover\",\"params\":{\"position\":{\"line\":0,\"character\":3}}}";
    test_allocator_state memory = {0};
    litryn_vector out = {0};
    size_t at = 0;
    litryn_editor_session *s = open_at(&memory, "\\paginate(b){|}\n", &at);
    for (size_t i = 0; i < sizeof(requests) / sizeof(*requests); ++i)
    {
        CHECK(litryn_editor_session_language(s, revision_of(s), requests[i], strlen(requests[i]),
                                             SIZE_MAX, &out) == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(litryn_editor_session_language(s, revision_of(s) + 1, asked, sizeof(asked) - 1, SIZE_MAX,
                                         &out) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_editor_session_language(s, revision_of(s), asked, sizeof(asked) - 1, 8, &out) ==
          LITRYN_ERROR_LIMIT);
    CHECK(!out.data);
    CHECK(litryn_editor_session_language(s, revision_of(s), asked, sizeof(asked) - 1, SIZE_MAX,
                                         &out) == LITRYN_OK);
    litryn_vector_destroy(&out);
    closed(s, &memory);
    puts("PASS what is no request of this revision is refused");
}

/* A request for which memory runs out anywhere is refused or answered whole, and so is the next:
 * one about the caret at the bar, or without a method what mends the problem `code` there. */
static void out_of_memory(const char *method, unsigned code, const char *marked)
{
    test_allocator_state memory = {0};
    size_t at = 0;
    size_t failures = 0;
    size_t refused = 0;
    litryn_editor_session *s = open_at(&memory, marked, &at);
    supply(s, "house.litryn", "\\let(ink: black)\n\\style(quiet, font-size: 8pt)\n");
    for (bool done = false; !done; ++failures)
    {
        litryn_vector out = {0};
        litryn_vector whole = {0};
        /* The names are read anew for a text that was edited. */
        edit(s, 2 * failures + 1, at, at, "q", 1);
        memory.fail_on_attempt = memory.attempts + failures + 1;
        const litryn_result r =
            method ? request(s, method, at + 1, &out) : mend(s, code, at + 1, at + 1, &out);
        done = memory.fail_on_attempt > memory.attempts;
        memory.fail_on_attempt = 0;
        CHECK((method ? request(s, method, at + 1, &whole)
                      : mend(s, code, at + 1, at + 1, &whole)) == LITRYN_OK);
        CHECK(whole.length > strlen("null"));
        CHECK(r == LITRYN_OK
                  ? out.length == whole.length && !memcmp(out.data, whole.data, whole.length)
                  : r == LITRYN_ERROR_OUT_OF_MEMORY && !out.data);
        refused += r != LITRYN_OK;
        litryn_vector_destroy(&out);
        litryn_vector_destroy(&whole);
        edit(s, 2 * failures + 2, at, at + 1, "", 0);
    }
    CHECK(refused);
    closed(s, &memory);
    printf("PASS of %zu allocation failures an answer survives %zu and is refused for the rest\n",
           failures - 1, failures - 1 - refused);
}

static void test_memory(void)
{
    out_of_memory("textDocument/completion", 0,
                  "\\style(quiet, font-size: 9pt)\n\\let(rule, 0.5pt)\n"
                  "\\paginate(b){\\block(style: |){x}}\n");
    out_of_memory("textDocument/definition", 0,
                  "\\use(house, file: \"house.litryn\")\n"
                  "\\paginate(b){\\block(style: house.|uiet){x}}\n");
    out_of_memory(NULL, 2006, "\\paginate(b){\\heading(coast, level: 2){Coast} |\\ref(coast)}\n");
    out_of_memory(NULL, 2005, "\\paginate(b){\n  |\\strogn(x: 1){\n    y\n  }\n}\n");
    out_of_memory(NULL, 3018, "\\paginate(b){\\block(leading: 14pt, |algn: left){Coast}}\n");
}

int main(void)
{
    test_allocator_state memory = {0};
    CHECK(session_fonts(&memory));
    test_places();
    test_projects();
    test_fixes();
    test_unfinished();
    test_lua();
    test_refusals();
    test_memory();
    test_examples();
    litryn_font_opentype_destroy(session_native.fonts);
    CHECK(!memory.live_count);
    return 0;
}
