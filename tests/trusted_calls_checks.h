#ifndef LITRYN_TRUSTED_CALLS_CHECKS_H
#define LITRYN_TRUSTED_CALLS_CHECKS_H
/* Included by test_publication_locality.c after trusted_lua_checks.h: trusted texts whose calls
 * make text, kept like any other's (PUBLISHING "Retained story results"). */
#include "test.h"
#include <stdio.h>
#include <string.h>

/* What the Lua of one command reads that its call may not name, and an edit of that alone. */
typedef struct call_reading
{
    const char *name, *declared, *call, *from, *to;
    bool lua;    /* It lapses the trust, which is then given again. */
    bool blocks; /* The command returns blocks, which no header holds. */
} call_reading;

/* A text of its own words and one that shows the call, or with `header` one whose pages' header
 * does. */
static bool calling_text(const call_reading *c, bool header, char *out, size_t size, size_t *length)
{
    const int made = snprintf(out, size,
                              "\\document(font-family: \"Tinos\", font-size: 12pt%s%s%s)\n"
                              "\\style(for: \\heading, numbering: \"{n}\")\n%s\n"
                              "\\paginate(one, width: 4in, height: 3in){\\heading(id: tides){Tides}"
                              "\n\nFirst words of one.\n\nLast words of one.}\n"
                              "\\paginate(two, width: 4in, height: 3in){Before it.\n\n%s\n\n"
                              "After it.}\n",
                              header ? ", header: {" : "", header ? c->call : "", header ? "}" : "",
                              c->declared, header ? "In its place." : c->call);
    CHECK(made > 0 && (size_t)made < size);
    *length = (size_t)made;
    return true;
}

/* How many stories each of the first two sessions made and kept. */
static bool stories_kept(const session *t, size_t made, size_t kept, const char *name)
{
    for (size_t i = 0; i < 2; ++i)
    {
        const litryn_live_report *r = &t[i].report;
        if (r->stories_evaluated != made || r->stories_retained != kept)
        {
            fprintf(stderr, "%s: %zu stories made and %zu kept in session %zu\n", name,
                    r->stories_evaluated, r->stories_retained, i);
        }
        CHECK(r->stories_evaluated == made && r->stories_retained == kept);
    }
    return true;
}

/* An edit of what a call's Lua reads is followed wherever the call is shown, in a text or in every
 * page's header, though neither the call nor its text says a word of it; a letter elsewhere, which
 * changes none of it, leaves the result as it stands. */
static bool calls_follow_what_their_lua_reads(void)
{
    static const call_reading readings[] = {
        {"a colour it names",
         "\\let(rust: (r: 180, g: 80, b: 40))\n"
         "\\command(said){ return doc.color{color = 'rust', body = 'Said'} }",
         "\\said", "r: 180", "r: 90", false, false},
        {"a value an argument names",
         "\\let(wide: 3mm)\n\\command(said, inputs: (w: 1mm)){\n"
         "  return doc.content{'Said ', doc.rectangle{width = w, height = 3 * mm}}\n}",
         "\\said(w: wide)", "wide: 3mm", "wide: 7mm", false, false},
        {"a helper",
         "\\lua{function loud(s) return s .. '!' end}\n"
         "\\command(said){ return doc.text(loud('Said')) }",
         "\\said", "'!'", "' twice'", true, false},
        {"its own Lua", "\\command(said){ return doc.text('Said') }", "\\said", "'Said'", "'Told'",
         true, false},
        {"a style",
         "\\style(quiet, font-size: 9pt)\n"
         "\\command(said){ return doc.format{style = 'quiet', body = 'Said'} }",
         "\\said", "9pt", "15pt", false, false},
        {"a title elsewhere", "\\command(said){ return doc.ref{target = 'tides', show = 'title'} }",
         "\\said", "{Tides}", "{Tides and more}", false, false},
        {"a number elsewhere",
         "\\command(said){ return doc.ref{target = 'tides', show = 'number'} }", "\\said",
         "\\heading(id: tides)", "\\heading{New}\n\n\\heading(id: tides)", false, false},
        {"the entries of a contents",
         "\\command(said, returns: blocks){ return doc.contents{page_numbers = false} }", "\\said",
         "First words", "\\heading{New}\n\nFirst words", false, true},
        {"and their pages",
         "\\command(said, returns: blocks){ return doc.contents{page_numbers = true} }", "\\said",
         "\\heading(id: tides)", "Before.\\break(page)\n\n\\heading(id: tides)", false, true},
        {"the page count", "\\command(said){ return doc.page_count() }", "\\said",
         "\\heading(id: tides)", "Before.\\break(page)\n\n\\heading(id: tides)", false, false},
        {"its own page", "\\command(said){ return doc.page_number() }", "\\said",
         "\\heading(id: tides)", "Before.\\break(page)\n\n\\heading(id: tides)", false, false},
    };
    static const char letter[] = "a letter elsewhere", again[] = "one more after it";
    size_t paged = 0;
    for (size_t i = 0; i < 2 * sizeof(readings) / sizeof(*readings); ++i)
    {
        const call_reading *c = &readings[i / 2];
        const bool header = i % 2;
        char text[1024];
        size_t length = 0;
        if (header && c->blocks)
        {
            continue;
        }
        CHECK(calling_text(c, header, text, sizeof(text), &length));
        session t[3];
        const size_t others = header ? 3 : 1; /* The other text, and each page's header. */
        CHECK(open_three(t, text, length, true) && published_again(t, true, false, c->name));
        trust_sessions = true;
        /* The first letter once trusted makes its text whole: it was read untrusted. Where the call
         * shows a page the document is composed twice, the second time with what the first made of
         * the text edited, which shows none. */
        const bool typed = edit_all(t, 3, "Last words", "Last xwords", letter) &&
                           edit_all(t, 3, "Last xwords", "Last xywords", letter);
        const size_t twice = t[0].report.page_passes == 2;
        paged += twice;
        const bool kept = typed && stories_kept(t, 1 - twice, others + twice, letter);
        trust_sessions = false;
        CHECK(kept);
        if (c->lua)
        {
            CHECK(edit_unpublished(t, c->from, c->to) && published_again(t, true, false, c->name));
        }
        trust_sessions = true;
        const bool followed = (c->lua || edit_all(t, 3, c->from, c->to, c->name)) &&
                              edit_all(t, 3, "Last xywords", "Last words", again) &&
                              edit_all(t, 3, NULL, NULL, "undone");
        trust_sessions = false;
        CHECK(followed && close_three(t));
    }
    CHECK(paged == 3); /* The pages of a contents, the page count and its own page, in a text. */
    puts("PASS a call's text or header follows each thing its Lua reads, and is kept while an edit "
         "leaves them");
    return true;
}

/* So does a picture whose file alone changes, another of another size under the same path. */
static bool calls_follow_their_files(void)
{
    static const char *const paths[2] = {"examples/resources/fade.png",
                                         "examples/resources/gradient.png"};
    static unsigned char files[2][4096];
    size_t lengths[2] = {0};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(read_file(paths[i], files[i], sizeof(files[i]), &lengths[i]));
    }
    /* Named where it is declared, and by a path its Lua puts together. */
    static const char *const declared[2] = {
        "\\command(said){ return doc.image{file = 'images/art.png'} }",
        "\\command(said){ return doc.image{file = 'images/' .. 'art.png'} }"};
    static const char art[] = "images/art.png", nothing[] = "";
    const char *none = nothing;
    for (size_t i = 0; i < 4; ++i)
    {
        const bool header = i % 2;
        const call_reading picture = {.declared = declared[i / 2], .call = "\\said"};
        char text[1024];
        size_t length = 0;
        CHECK(calling_text(&picture, header, text, sizeof(text), &length));
        session t[3];
        const size_t others = header ? 3 : 1;
        CHECK(open_three(t, text, length, true) && supply_all(t, 3, art, files[0], lengths[0]));
        cold_files[0] = (cold_file){art, files[0], lengths[0]};
        cold_file_count = 1;
        CHECK(published_again(t, true, false, "a file a call names"));
        trust_sessions = true;
        CHECK(edit_all(t, 3, "Last words", "Last xwords", "a letter elsewhere") &&
              edit_all(t, 3, "Last xwords", "Last xywords", "another") &&
              stories_kept(t, 1, others, "another"));
        cold_files[0] = (cold_file){art, files[1], lengths[1]};
        CHECK(supply_all(t, 3, art, files[1], lengths[1]) &&
              edits_all(t, 3, &none, &none, 0, "another file there"));
        CHECK(edit_all(t, 3, "Last xywords", "Last words", "a letter after it"));
        trust_sessions = false;
        cold_file_count = 0;
        CHECK(close_three(t));
    }
    puts("PASS a call's text or header follows the size of a file its Lua names");
    return true;
}

/* Such a file comes while the pages past the first are left pending: the publication that makes
 * them exact evaluates the text from the one before the file came, and makes the call again. */
static bool completions_follow_changed_files(void)
{
    static unsigned char files[2][4096];
    size_t lengths[2] = {0};
    CHECK(read_file("examples/resources/fade.png", files[0], sizeof(files[0]), &lengths[0]) &&
          read_file("examples/resources/gradient.png", files[1], sizeof(files[1]), &lengths[1]));
    size_t n = (size_t)snprintf(
        source, CAP,
        "\\document(font-family: \"Tinos\", font-size: 12pt)\n"
        "\\command(said, returns: blocks){ return doc.image{file = 'images/' .. 'art.png'} }\n"
        "\\paginate(body, width: 4in, height: 3in){");
    for (size_t p = 0; p < 24; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n, "%sParagraph %zu of a few words.\n\n",
                              p == 20 ? "\\said\n\n" : "", p);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last words.}\n");
    static const char art[] = "images/art.png", nothing[] = "";
    const char *none = nothing;
    session t[3];
    CHECK(open_three(t, source, n, true) && supply_all(t, 3, art, files[0], lengths[0]));
    cold_files[0] = (cold_file){art, files[0], lengths[0]};
    cold_file_count = 1;
    CHECK(published_again(t, true, false, "a file a call names"));
    trust_sessions = true;
    CHECK(edit_all(t, 3, "Last words", "Last xwords", "a letter elsewhere"));
    cold_files[0] = (cold_file){art, files[1], lengths[1]};
    CHECK(supply_all(t, 3, art, files[1], lengths[1]));
    for (size_t i = 0; i < 3; ++i)
    {
        size_t stops[4] = {0};
        t[i].native.exact_pages = 1;
        CHECK(litryn_editor_session_prepare(t[i].s, &t[i].report) == LITRYN_OK &&
              t[i].report.phase == LITRYN_LIVE_READY && t[i].report.status == LITRYN_OK);
        CHECK(reuse_tuple(t[i].s, "pendingPages", stops, 4) == 4 && stops[0]);
        t[i].native.exact_pages = 0;
    }
    CHECK(edits_all(t, 3, &none, &none, 0, "the pages past the first"));
    trust_sessions = false;
    cold_file_count = 0;
    CHECK(close_three(t));
    puts("PASS a completion makes a call again whose file came since the capture it reads");
    return true;
}

/* What a text's calls make keeps its names while paragraphs are put, split, joined and taken out
 * before it, whatever numbers that changes: each edit makes its own chunks again and takes the
 * others, the numbers, notes, pages and entries they show following. */
static bool calls_are_taken_with_their_text(void)
{
    static const char text[] =
        "\\document(font-family: \"Tinos\", font-size: 12pt)\n"
        "\\style(for: \\heading, numbering: \"{n}\")\n"
        "\\command(sec, inputs: (name: symbol), takes: inline, returns: blocks){\n"
        "  return doc.content{doc.heading{level = 1, id = name, body = doc.forward(body)},\n"
        "      doc.content{'See ', doc.ref{target = name, show = 'number'}, ' on ',\n"
        "      doc.page_number(), ' of ', doc.page_count(), '.'}}\n}\n"
        "\\command(term, takes: inline){ return doc.strong{body = doc.forward(body)} }\n"
        "\\command(steps, returns: blocks){\n"
        "  return doc.list{kind = 'numbered', body = {doc.item{body = 'One'}, "
        "doc.item{body = 'Two'}}}\n}\n"
        "\\command(under, returns: blocks){\n"
        "  return doc.list{kind = 'numbered', numbering = '{p}{1}.{n}', start = 2, body = {\n"
        "      doc.item{body = 'Under'}, doc.item{body = doc.content{'Over',\n"
        "      doc.list{body = {doc.item{body = 'Dot'}}}}}}}\n}\n"
        "\\command(aside, takes: blocks, returns: blocks){\n"
        "  return doc.block{align = 'end', body = doc.forward(body)}\n}\n"
        "\\command(listed, returns: blocks){ return doc.contents{page_numbers = false} }\n"
        "\\paginate(s, width: 4in, height: 3in){\\listed\n\n"
        "First words of a \\term{plain} text.\n\nSecond words\\footnote{A \\term{noted} "
        "word.} of it.\n\n\\sec(name: one){One}\n\nWords \\term{between} them.\n\n"
        "\\steps\n\n\\aside{\\heading{Two}\n\nWords set at the \\term{end}.}\n\n"
        "\\list(kind: numbered){\\item{Held\n\n\\under}\\item{Next}}\n\n"
        "Words after\\footnote{Another note.} it.\n\n\\sec(name: three){Three}\n\n"
        "Told in \\ref(one) and \\ref(three).\n\nLast words.}\n";

    static const struct
    {
        const char *name, *from, *to;
    } edits[] = {
        {"a letter in plain words", "Last words", "Last xwords"},
        {"one beside a call", "First words", "First xwords"},
        {"one in a call's body", "{plain}", "{plainx}"},
        {"one in a heading a call makes", "{One}", "{Ones}"},
        {"a paragraph with a call put before them", "First xwords",
         "New \\term{words}.\n\nFirst xwords"},
        {"one with a call that makes a heading", "New \\term",
         "\\sec(name: zero){None}\n\nNew \\term"},
        {"a paragraph split between its words", "Second words", "Second\n\nwords"},
        {"and joined", "Second\n\nwords", "Second words"},
        {"a call split from its text", "First xwords of a ", "First xwords of a\n\n"},
        {"and joined", "First xwords of a\n\n", "First xwords of a "},
        {"a note put before the others", "New \\term", "New\\footnote{First.} \\term"},
        {"and taken out", "\\footnote{First.}", ""},
        {"an item put before one a call stands in", "\\item{Held", "\\item{Before}\\item{Held"},
        {"a letter in what a call sets", "Words set", "Wordsx set"},
        {"a paragraph more in it", "Wordsx set", "More words.\n\nWordsx set"},
        {"a heading taken out", "\\sec(name: zero){None}\n\n", ""},
        {"a paragraph with a call taken out", "New \\term{words}.\n\n", ""},
        {"it put behind them", "Last xwords", "New \\term{words}.\n\nLast xwords"},
        {"a call typed in plain words", "Last xwords", "Last \\term{xwords}"},
        {"a call taken out", "\\term{between}", "between"},
    };

    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true) &&
          published_again(t, true, false, "a text of calls"));
    for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
    {
        CHECK(trusted_letter(t, edits[k].from, edits[k].to, edits[k].name));
    }
    for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
    {
        CHECK(trusted_letter(t, NULL, NULL, "an edit undone"));
    }
    CHECK(close_three(t));
    puts("PASS an edit in a text of calls makes its own chunks again and takes what the others "
         "made, whatever numbers it changes");
    return true;
}

/* A text declares any number of commands and uses what it likes of them, one with all the inputs
 * Lua has room for and one of any length that nothing calls among them (LANGUAGE "Limits"): it
 * opens, shows its calls, and takes a letter and a call typed as any other text does. */
static bool any_number_of_commands_are_declared(void)
{
    size_t n = (size_t)snprintf(source, CAP,
                                "\\document(font-family: \"Tinos\", font-size: 12pt)\n"
                                "\\command(wide, inputs: (last: 1");
    for (size_t i = 1; i < 128; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, ", p%zu: %zu", i, i);
    }
    n += (size_t)snprintf(source + n, CAP - n,
                          ")){ return 'a sum of ' .. last + p127 }\n\\command(long){\n");
    for (size_t i = 0; i < 3000; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n, "  -- Some words of what the Lua is for.\n");
    }
    n += (size_t)snprintf(source + n, CAP - n, "  return 'Never said'\n}\n");
    for (size_t i = 0; i < 400; ++i)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "\\command(c%zu, inputs: (by: %zu)){ return 'Said by ' .. by }\n", i,
                              i);
    }
    n += (size_t)snprintf(source + n, CAP - n,
                          "\\paginate(one, width: 4in, height: 3in){First \\c399 and "
                          "\\wide(p127: 2).\n\nPlain words.\n\nLast words.}\n");
    CHECK(n < CAP);

    session t[3];
    CHECK(open_three(t, source, n, true) &&
          published_again(t, true, false, "a text of 402 commands"));
    CHECK(trusted_letter(t, "Last words", "Last xwords", "a letter in it") &&
          trusted_letter(t, "Plain words", "Plain \\c7(by: 12) words", "another call") &&
          trusted_letter(t, NULL, NULL, "it undone"));
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_editor_problem told;
        CHECK(litryn_editor_session_problems_from(t[i].s, &t[i].report, 0, &told, 1) == 0);
    }
    CHECK(close_three(t));
    puts(
        "PASS a text of 402 commands, one of 128 inputs and one of 120,000 bytes, opens, shows its "
        "calls and takes a letter");
    return true;
}

/* What bounds the calls of a document together, by number, and last the depth its text may nest to,
 * which bounds each place alone (litryn_document_limits). */
enum
{
    LIMIT_EMPTY = 14, /* Empty paragraphs. */
    LIMIT_DEPTH = 17,
    DOCUMENT_LIMITS
};

static void limit_set(litryn_document_limits *l, size_t which, size_t most)
{
    size_t *const sizes[] = {&l->calls,
                             &l->storage_bytes,
                             &l->payload_bytes,
                             &l->table_entries,
                             &l->binding_visits,
                             &l->binding_bytes,
                             &l->graph_nodes,
                             &l->graph_edges,
                             &l->graph_bytes,
                             &l->flow.visits,
                             &l->flow.inspected_bytes,
                             &l->flow.records,
                             &l->flow.logical_bytes,
                             &l->flow.storage_bytes,
                             &l->flow.persistent_empty};
    const size_t count = sizeof(sizes) / sizeof(*sizes);
    if (which < count)
    {
        *sizes[which] = most;
    }
    else if (which < LIMIT_DEPTH)
    {
        *(which == count ? &l->instructions : &l->native_operations) = most;
    }
    else if (which == LIMIT_DEPTH)
    {
        l->flow.depth = most;
    }
}

/* A trusted session of the text, prepared, with `most` for one limit, DOCUMENT_LIMITS for none. */
static bool limited_open(session *t, const char *text, size_t length, size_t which, size_t most,
                         bool reuse)
{
    *t = (session){.native = session_native};
    t->native.reuse_plans = t->native.update_sections = reuse;
    t->native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    t->native.retention_allocator = litryn_allocator_system();
    t->policy = session_policy();
    t->policy.native = &t->native;
    limit_set(&t->policy.document.limits, which, most);
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t->memory), 8, &t->policy,
                                                  text, length, NULL, 0, NULL, &t->s) == LITRYN_OK);
    CHECK(session_trust_now(t->s, ++t->sequence));
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK);
    return true;
}

static bool limited_ready(const session *t)
{
    return t->report.phase == LITRYN_LIVE_READY && t->report.status == LITRYN_OK;
}

/* The least a limit may be for a new session to take the text. */
static bool least_taken(const char *text, size_t length, size_t which, size_t *least)
{
    size_t refused = 0, taken = 0;
    while (!taken || taken - refused > 1)
    {
        const size_t most = taken ? refused + (taken - refused) / 2 : refused ? refused * 2 : 1;
        CHECK(most < SIZE_MAX / 4);
        session t;
        CHECK(limited_open(&t, text, length, which, most, false));
        *(limited_ready(&t) ? &taken : &refused) = most;
        CHECK(close_sessions(&t, 1));
    }
    *least = taken;
    return true;
}

/* The session answers its text as a new one with the same limit does: it takes it, publishing the
 * same, or refuses it for the same limit at the same place. */
static bool limited_as_new(session *t, size_t which, size_t most, const char *name)
{
    size_t length = 0;
    const char *bytes = (const char *)litryn_editor_session_bytes(t->s, &length);
    session cold;
    CHECK(limited_open(&cold, bytes, length, which, most, false));
    const litryn_live_report *w = &t->report, *c = &cold.report;
    litryn_editor_problem told[2][8] = {0};
    const size_t count[2] = {litryn_editor_session_problems_from(t->s, w, 0, told[0], 8),
                             litryn_editor_session_problems_from(cold.s, c, 0, told[1], 8)};
    bool same = w->phase == c->phase && w->status == c->status &&
                w->document.outcome == c->document.outcome &&
                w->document.limit == c->document.limit && count[0] == count[1];
    for (size_t i = 0; same && i < count[0]; ++i)
    {
        same = told[0][i].code == told[1][i].code && told[0][i].from == told[1][i].from &&
               told[0][i].to == told[1][i].to;
    }
    for (size_t i = 0; !same && i < 2; ++i)
    {
        const litryn_live_report *r = i ? c : w;
        fprintf(stderr,
                "%s, limit %zu of %zu, %s session: phase %d status %d outcome %d limit %d, "
                "%zu problems, the first %zu at %zu to %zu\n",
                name, which, most, i ? "a new" : "the edited", (int)r->phase, (int)r->status,
                (int)r->document.outcome, (int)r->document.limit, count[i], told[i][0].code,
                told[i][0].from, told[i][0].to);
    }
    CHECK(same);
    trust_sessions = true;
    CHECK(!limited_ready(t) || equals_cold(t->s, w));
    trust_sessions = false;
    return close_sessions(&cold, 1);
}

/* `from` made `to`, or NULL for Undo, and published. */
static bool limited_edit(session *t, const char *from, const char *to)
{
    if (!from)
    {
        CHECK(undo_step(t));
    }
    else
    {
        const size_t at = position_of(t->s, from);
        CHECK(at != SIZE_MAX);
        const litryn_editor_source_change change = {at, at + strlen(from), to, strlen(to)};
        const litryn_editor_command edit = {.sequence = ++t->sequence,
                                            .revision = t->report.revision,
                                            .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                            .changes = &change,
                                            .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t->s, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        t->report.revision = receipt.update.revision;
    }
    CHECK(litryn_editor_session_prepare(t->s, &t->report) == LITRYN_OK);
    return true;
}

/* Where a total bounds a document's calls, an edit that crosses it is refused at the call a new
 * session refuses, though the texts before that call are the last publication's, and one that goes
 * back under it is taken: nothing kept stands for calls it did not count. The depth text may nest
 * to is no total, and refuses at the same place with the rest taken. */
static bool calls_refuse_where_a_new_session_does(void)
{
    static const char declared[] = "\\command(term, inputs: (w: 3mm), takes: inline){\n"
                                   "  return doc.content{doc.strong{body = doc.forward(body)}, ' "
                                   "of ', doc.show(w, 'mm')}\n}\n";
    static const char *const words[] = {"Plain words", "Last words"};
    static const char added[] = "\\term(w: 2mm){\\strong{\\emph{\\term{Said}}}} words";
    for (size_t i = 0; i < 2 * DOCUMENT_LIMITS; ++i)
    {
        const size_t which = i / 2;
        const char *from = words[i % 2];
        char text[2][1024];
        size_t length[2], least = 0;
        for (size_t k = 0; k < 2; ++k)
        {
            const int n =
                snprintf(text[k], sizeof(text[k]),
                         "%s\\paginate(one){First \\term{word}.\n\n%s.}\n"
                         "\\paginate(two){Second \\term{word} and \\term{more}.\n\n%s.}\n",
                         declared, k && !(i % 2) ? added : words[0], k && i % 2 ? added : words[1]);
            CHECK(n > 0 && (size_t)n < sizeof(text[k]));
            length[k] = (size_t)n;
        }
        CHECK(least_taken(text[1], length[1], which, &least));
        CHECK((least > 1) == (which != LIMIT_EMPTY)); /* The text has none. */
        for (size_t under = 0; under < 2 && under < least; ++under)
        {
            const size_t most = least - under;
            session t;
            CHECK(limited_open(&t, text[0], length[0], which, most, true) && limited_ready(&t) &&
                  limited_as_new(&t, which, most, "opened"));
            for (size_t k = 0; k < 2; ++k)
            {
                CHECK(limited_edit(&t, from, added) && limited_ready(&t) == !under &&
                      limited_as_new(&t, which, most, "calls added"));
                CHECK(limited_edit(&t, "First", "Worst") && limited_ready(&t) == !under &&
                      limited_as_new(&t, which, most, "a word replaced"));
                CHECK((t.report.stories_retained != 0) == (!under && which == LIMIT_DEPTH));
                CHECK(limited_edit(&t, NULL, NULL) && limited_edit(&t, NULL, NULL) &&
                      limited_ready(&t) && limited_as_new(&t, which, most, "both undone"));
            }
            CHECK(close_sessions(&t, 1));
        }
    }
    puts("PASS an edit that crosses a limit of the document is refused where a new session refuses "
         "it, and taken back under it");
    return true;
}

/* An edit of text a call's Lua names, which takes the name away or moves it to another element, is
 * answered as a new session answers it, and undone. */
static bool calls_name_what_goes(void)
{
    static const struct
    {
        const char *name, *declared, *text, *from, *to;
    } cases[] = {
        {"a page's name", "\\command(said){ return doc.link{target = 'plate', body = 'Go'} }",
         "\\said", "\\page(plate,", "\\page(other,"},
        {"a heading's", "\\command(said){ return doc.ref{target = 'tides'} }",
         "\\heading(id: tides){Tides}\n\n\\said", "(id: tides)", "(id: other)"},
        {"a value's",
         "\\let(rust: black)\n\\command(said){ return doc.color{color = 'rust', "
         "body = 'Said'} }",
         "\\said", "\\let(rust: ", "\\let(other: "},
        {"a style's",
         "\\style(quiet, font-size: 9pt)\n\\command(said){ return doc.format{style = 'quiet', "
         "body = 'Said'} }",
         "\\said", "\\style(quiet, ", "\\style(other, "},
        {"an id two elements a call makes and shows share",
         "\\command(said, inputs: (last: false), takes: blocks, returns: blocks){\n"
         "  local made = doc.heading{level = 1, id = 'same', body = 'Made'}\n"
         "  if last then return doc.content{doc.forward(body), made} end\n"
         "  return doc.content{made, doc.forward(body)}\n}",
         "\\said(last: false){\\heading(id: same){Written}}\n\nSee \\ref(same, show: title).",
         "last: false){", "last: true){"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        char text[1024];
        const int n = snprintf(text, sizeof(text),
                               "\\document(font-family: \"Tinos\", font-size: 12pt)\n%s\n"
                               "\\paginate(one, width: 4in, height: 3in){First words.\n\n%s\n\n"
                               "Last words.}\n\\page(plate, width: 4in, height: 3in){\n"
                               "\\frame(f, x: 0in, y: 0in, width: 2in, height: 1in){A plate.}}\n",
                               cases[i].declared, cases[i].text);
        CHECK(n > 0 && (size_t)n < sizeof(text));
        session t;
        CHECK(limited_open(&t, text, (size_t)n, DOCUMENT_LIMITS, 0, true) && limited_ready(&t));
        CHECK(limited_edit(&t, "First", "Firsts") &&
              limited_as_new(&t, DOCUMENT_LIMITS, 0, cases[i].name));
        CHECK(limited_edit(&t, cases[i].from, cases[i].to) &&
              limited_as_new(&t, DOCUMENT_LIMITS, 0, cases[i].name));
        CHECK(limited_edit(&t, NULL, NULL) && limited_ready(&t) &&
              limited_as_new(&t, DOCUMENT_LIMITS, 0, cases[i].name));
        CHECK(close_sessions(&t, 1));
    }
    puts("PASS a name a call's Lua gives that an edit takes away or moves is answered as a new "
         "session answers it");
    return true;
}

/* References to a page in calls' bodies settle as those written in text do
 * (page_references_settle): a paragraph more moves the heading they name, and the wider number may
 * move it again. */
static bool calls_settle_with_the_pages(void)
{
    static char text[16384];
    size_t n = (size_t)snprintf(
        text, sizeof(text),
        "\\style(for: \\heading, font-size: 2em)\n"
        "\\command(term, takes: inline){ return doc.strong{body = doc.forward(body)} }\n"
        "\\document(size: a6, margin: 0.75in, orphans: 0, widows: 0)\n\\paginate(body){\nSee");
    for (unsigned i = 0; i < 60; ++i)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, " \\term{\\ref(late, show: page)}");
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, ".\n\n");
    for (unsigned i = 0; i < 50; ++i)
    {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "%s", SETTLE_PARAGRAPH);
    }
    n += (size_t)snprintf(text + n, sizeof(text) - n, "\\heading(late, level: 1){Late}\n}\n");
    CHECK(n < sizeof(text));
    session t[3];
    CHECK(open_three(t, text, n, true) && published_again(t, true, false, "pages named in calls"));
    const size_t edits = test_size_reduced() ? 14 : 18;
    size_t most = 0;
    trust_sessions = true;
    for (size_t k = 0; k < edits; ++k)
    {
        CHECK(edit_all(t, 3, "\\heading(late", SETTLE_PARAGRAPH "\\heading(late", "one more"));
        most = t[0].report.page_passes > most ? t[0].report.page_passes : most;
    }
    for (size_t k = 0; k < edits; ++k)
    {
        CHECK(edit_all(t, 3, NULL, NULL, "one less"));
    }
    trust_sessions = false;
    CHECK(most == 3 && close_three(t));
    puts("PASS pages named in calls' bodies settle as those written in text do");
    return true;
}

#endif
