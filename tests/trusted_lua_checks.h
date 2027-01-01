#ifndef LITRYN_TRUSTED_LUA_CHECKS_H
#define LITRYN_TRUSTED_LUA_CHECKS_H
/* Included by test_publication_locality.c after its session fixtures (session, open_three,
 * close_three, edit_all, position_of, realization_taken, snapshot_whole, equals_cold and the trust
 * its cold sessions are given), which it reads: a text that shows what Lua gives without calling a
 * content command itself, a picture a visual command draws, a value and an option's length. */
#include "test.h"
#include <stdio.h>
#include <string.h>

/* `from` made `to` in the source (NULL: no edit), the same in each of three sessions. */
static bool edit_unpublished(session *t, const char *from, const char *to)
{
    for (size_t i = 0; from && i < 3; ++i)
    {
        const size_t at = position_of(t[i].s, from);
        CHECK(at != SIZE_MAX);
        const litryn_editor_source_change change = {at, at + strlen(from), to, strlen(to)};
        const litryn_editor_command edit = {.sequence = ++t[i].sequence,
                                            .revision = t[i].report.revision,
                                            .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                            .changes = &change,
                                            .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(t[i].s, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        t[i].report.revision = receipt.update.revision;
    }
    return true;
}

/* Each session published, trusted first when `trust`: the reusing one's sections are verify's, a
 * trusted one is what a cold session composes (an untrusted one gives no facts to compare), and
 * the first two took the last realization or, unless `taken`, did not. */
static bool published_again(session *t, bool trust, bool taken, const char *name)
{
    litryn_vector whole[2] = {0};
    for (size_t i = 0; i < 3; ++i)
    {
        CHECK(!litryn_editor_session_authorized(t[i].s));
        CHECK(!trust || session_trust_now(t[i].s, ++t[i].sequence));
        t[i].work = (litryn_stage_work){0};
        const litryn_result prepared = litryn_editor_session_prepare(t[i].s, &t[i].report);
        if (prepared != LITRYN_OK || t[i].report.status != LITRYN_OK)
        {
            fprintf(stderr, "%s in session %zu: %d status %d\n", name, i, (int)prepared,
                    (int)t[i].report.status);
        }
        CHECK(prepared == LITRYN_OK && t[i].report.phase == LITRYN_LIVE_READY &&
              t[i].report.status == LITRYN_OK);
        trust_sessions = trust;
        const bool cold = !trust || equals_cold(t[i].s, &t[i].report);
        trust_sessions = false;
        CHECK(cold);
        if (i < 2)
        {
            litryn_live_snapshot snap;
            CHECK(litryn_editor_session_snapshot(t[i].s, &snap) == LITRYN_OK &&
                  snapshot_whole(&snap, &whole[i]));
        }
    }
    CHECK(whole[0].length == whole[1].length &&
          !memcmp(whole[0].data, whole[1].data, whole[0].length));
    litryn_vector_destroy(&whole[0]);
    litryn_vector_destroy(&whole[1]);
    return realization_taken(t, taken, name);
}

/* A letter in a trusted text, which takes the last realization. */
static bool trusted_letter(session *t, const char *from, const char *to, const char *name)
{
    trust_sessions = true;
    const bool same = edit_all(t, 3, from, to, name);
    trust_sessions = false;
    CHECK(same);
    return realization_taken(t, true, name);
}

/* Trust changes what Lua gives with no byte of the source changed, alone or with a letter typed
 * before the publication that shows both: the text is then made whole, and a letter after it takes
 * the last one again. */
static bool trust_makes_the_text_again(void)
{
    static const char text[] =
        "\\command(badge, inputs: (w: 3mm), returns: visual){\n"
        "  return doc.rectangle{width = w, height = 3 * mm}\n"
        "}\n"
        "\\command(wide, returns: length){ return 4 * mm }\n"
        "\\command(count, returns: number){ return 12 }\n"
        "\\let(total: \\count())\n"
        "\\paginate(s, width: 4in, height: 3in){First words of the text.\n\n"
        "A picture \\badge(w: 2mm) stands in this line.\n\n"
        "There are \\total in all.\n\n"
        "\\block(first-indent: \\wide()){Set in by it, and long enough to wrap to a second line "
        "of the page.}\n\n"
        "Last words.}\n";
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    CHECK(published_again(t, true, false, "trust alone"));
    CHECK(trusted_letter(t, "First", "Firsts", "a letter once trusted"));

    /* Other Lua lapses the trust: its values stand in again, until a letter and the trust before
     * one publication. */
    CHECK(edit_unpublished(t, "return 4 * mm", "return 7 * mm"));
    CHECK(published_again(t, false, false, "other Lua"));
    CHECK(edit_unpublished(t, "Last", "Lasts"));
    CHECK(published_again(t, true, false, "a letter and trust"));
    CHECK(trusted_letter(t, "Lasts", "Last", "a letter after both"));

    /* The same with both before one publication: no stand-in was shown between. */
    CHECK(edit_unpublished(t, "return 12", "return 13"));
    CHECK(published_again(t, true, false, "other Lua, trusted"));
    CHECK(trusted_letter(t, "Firsts", "First", "a letter after it"));
    CHECK(close_three(t));
    puts("PASS a text whose pictures and values Lua gives is made again once it is trusted, and "
         "taken by the letters after");
    return true;
}

/* Until its Lua is trusted a command's call is its bytes, which list nothing: a letter takes the
 * last realization, beside one, in one or in a heading, and only trust makes the text again,
 * showing what the calls make with no byte of the source changed. */
static bool calls_awaiting_trust_are_their_bytes(void)
{
    static const char text[] =
        "\\command(term, takes: inline){ return doc.strong{body = doc.forward(body)} }\n"
        "\\command(aside, takes: blocks, returns: blocks){\n"
        "  return doc.block{align = 'end', body = doc.forward(body)}\n}\n"
        "\\paginate(s, width: 4in, height: 3in){First words of the text.\n\n"
        "A line with a \\term{word} in it.\n\n\\heading{One}\n\n"
        "\\aside{\\heading{Two}}\n\n\\heading{Three}\n\n\\contents\n\nLast words.}\n";

    static const struct
    {
        const char *from, *to, *name;
    } edits[] = {{"First", "Firsts", "a letter with calls that await trust"},
                 {"A line", "Aline", "a letter beside one"},
                 {"{word}", "{words}", "a letter in one"},
                 {"in it.", "in \\term{it}.", "one more"},
                 {"{One}", "{Ones}", "a letter in a heading"},
                 {"{Two}", "{Twos}", "a letter in a heading one holds"},
                 {"Last words", "Last\n\nwords", "a split after them"}};

    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    for (size_t k = 0; k < sizeof(edits) / sizeof(*edits); ++k)
    {
        CHECK(edit_unpublished(t, edits[k].from, edits[k].to));
        CHECK(published_again(t, false, true, edits[k].name));
    }
    CHECK(published_again(t, true, false, "trust alone"));
    CHECK(edit_unpublished(t, "align = 'end'", "align = 'center'"));
    CHECK(published_again(t, false, false, "other Lua"));
    CHECK(edit_unpublished(t, "Firsts", "First"));
    CHECK(published_again(t, false, true, "a letter after other Lua"));
    CHECK(close_three(t));
    puts(
        "PASS a call that awaits trust is its bytes: an edit makes the chunks beside it again, and "
        "trust the text");
    return true;
}

/* A call to no command stands as its bytes until one of that name is declared, wherever: every such
 * call is then that command's, shown as needing trust and once trusted as what it makes, its
 * headings among the text's, and its bytes again when the command goes. */
static bool calls_follow_what_is_declared(void)
{
#define ASIDE(align) \
    "Last words.}\n\\command(aside, takes: blocks, returns: blocks){\n" \
    "  return doc.block{align = '" align "', body = doc.forward(body)}\n}\n"
    static const char text[] = "\\paginate(s, width: 4in, height: 3in){First words of the text.\n\n"
                               "\\aside{A call on lines of its own.}\n\n"
                               "\\heading{One}\n\n\\aside{\\heading{Two}}\n\n\\heading{Three}\n\n"
                               "\\contents\n\nLast words.}\n";
    session t[3];
    CHECK(open_three(t, text, sizeof(text) - 1, true));
    CHECK(trusted_letter(t, "First", "Firsts", "a letter beside calls to no command"));
    CHECK(edit_unpublished(t, "Last words.}\n", ASIDE("end")));
    CHECK(published_again(t, false, false, "a command of that name declared"));
    CHECK(published_again(t, true, false, "it trusted"));
    CHECK(edit_unpublished(t, ASIDE("end"), ASIDE("center")));
    CHECK(published_again(t, true, false, "another command of that name"));
    trust_sessions = true;
    const bool gone = edit_all(t, 3, ASIDE("center"), "Last words.}\n", "no command of that name");
    trust_sessions = false;
    CHECK(gone);
    CHECK(realization_taken(t, false, "no command of that name"));
    CHECK(trusted_letter(t, "Firsts", "First", "a letter beside calls to no command again"));
    CHECK(close_three(t));
#undef ASIDE
    puts("PASS a call stands as its bytes until a command of its name is declared, and again when "
         "it goes");
    return true;
}

#endif
