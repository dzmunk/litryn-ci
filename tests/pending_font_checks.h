#ifndef LITRYN_PENDING_FONT_CHECKS_H
#define LITRYN_PENDING_FONT_CHECKS_H
/* Included by test_publication_locality.c after its sessions: what a pending page is drawn in while
 * the document's faces become others (PUBLISHING "Pending pages"). */

/* The outline of the next glyph drawn from *at on, before `end`: past the id its `<use>` names, to
 * what that defines; false for none left. */
static bool next_outline(const litryn_vector *whole, const char **at, const char *end,
                         const char **outline, size_t *length)
{
    static const char use[] = "<use href=\"#g";
    const char *found = whole_find(whole, *at, use);
    if (!found || found >= end)
    {
        return false;
    }
    found += sizeof(use) - 2;
    const size_t name = strcspn(found, "\"");
    char path[64];
    const int n = snprintf(path, sizeof(path), "<path id=\"%.*s\" d=\"", (int)name, found);
    *at = found + name;
    *outline = n > 0 && (size_t)n < sizeof(path) ? whole_find(whole, whole->data, path) : NULL;
    *length = *outline ? strcspn(*outline += n, "\"") : 0;
    return true;
}

/* Whether page `p` draws in `now` what it drew in `was`, glyph after glyph; how many. */
static bool page_drawn_alike(const litryn_vector *was, const litryn_vector *now, size_t p,
                             size_t *glyphs)
{
    const litryn_vector *const whole[2] = {was, now};
    const char *at[2];
    const char *end[2];
    char tag[48];
    snprintf(tag, sizeof(tag), "<section data-page=\"%zu\"", p);
    for (size_t k = 0; k < 2; ++k)
    {
        at[k] = whole_find(whole[k], whole[k]->data, tag);
        end[k] = at[k] ? whole_find(whole[k], at[k], "</section>") : NULL;
        CHECK(end[k]);
    }
    const char *outline[2];
    size_t length[2];
    while (next_outline(was, &at[0], end[0], &outline[0], &length[0]))
    {
        CHECK(next_outline(now, &at[1], end[1], &outline[1], &length[1]) && outline[0] &&
              outline[1] && length[0] == length[1] && !memcmp(outline[0], outline[1], length[0]));
        ++*glyphs;
    }
    CHECK(!next_outline(now, &at[1], end[1], &outline[1], &length[1]));
    return true;
}

/* A step of a document whose pages past the first two are pending: `from` in it, where there is
 * such text, becomes `to`. */
typedef struct face_step
{
    const char *from, *to;
} face_step;

/* The document `head` declares and names its faces in, a body of several pages after it. Each step
 * is made with the later pages pending, which draw what they did before it; then every page is
 * exact, and the document the one composed anew. */
static bool pending_faces_kept(const char *head, const char *text, const face_step *steps,
                               size_t count, const cold_file *files, size_t file_count)
{
    size_t n = (size_t)snprintf(source, CAP, "%s\\paginate(body, margin: 0.75in){", head);
    for (size_t p = 0; p < 110; ++p)
    {
        n += (size_t)snprintf(source + n, CAP - n,
                              "Paragraph %zu of the body has words enough to go on for several "
                              "lines of its page, some %s, and then a few more words after "
                              "them.\n\n",
                              p, p % 5 ? "plain" : text);
    }
    n += (size_t)snprintf(source + n, CAP - n, "Last of it.}\n");
    CHECK(n < CAP);
    session t = {0};
    t.native = session_native;
    t.native.reuse_plans = true;
    t.native.update_sections = true;
    t.native.publication_reuse = LITRYN_PUBLICATION_REUSE_VERIFY;
    t.native.retention_allocator = litryn_allocator_system();
    t.policy = session_policy();
    t.policy.native = &t.native;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&t.memory), 8, &t.policy,
                                                  source, n, NULL, 0, NULL, &t.s) == LITRYN_OK);
    for (size_t k = 0; k < file_count; ++k)
    {
        CHECK(litryn_editor_session_library_supply(t.s, files[k].path, files[k].bytes,
                                                   files[k].length) == LITRYN_OK);
        cold_files[k] = files[k];
    }
    litryn_live_snapshot snap;
    litryn_vector whole = {0};
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK &&
          litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK && snapshot_whole(&snap, &whole));
    const size_t exact = 2;
    unsigned char states[16];
    size_t glyphs = 0;
    for (size_t e = 0; e < count; ++e)
    {
        t.native.demand = viewed_pages(0, exact, -1);
        const size_t at = offset_of(t.s, steps[e].from);
        const litryn_editor_source_change change = {at, at + strlen(steps[e].from), steps[e].to,
                                                    strlen(steps[e].to)};
        litryn_editor_command command = {.sequence = ++t.sequence,
                                         .revision = t.report.revision,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt;
        litryn_vector was = whole;
        whole = (litryn_vector){0};
        CHECK(litryn_editor_session_execute(t.s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
              t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK &&
              litryn_editor_session_snapshot(t.s, &snap) == LITRYN_OK &&
              snapshot_whole(&snap, &whole));
        const size_t pages = sections_pages(&whole);
        size_t pending = 0;
        CHECK(pages > exact && pages <= sizeof(states) && page_states(&whole, pages, states));
        for (size_t p = 0; p < pages; ++p)
        {
            if (!states[p])
            {
                CHECK(page_drawn_alike(&was, &whole, p, &glyphs));
                ++pending;
            }
        }
        CHECK(states[0] == 1 && states[1] == 1 && pending >= 2);
        litryn_vector_destroy(&was);
    }
    CHECK(glyphs > 1000 * count);
    t.native.demand = (litryn_page_demand){0};
    CHECK(litryn_editor_session_prepare(t.s, &t.report) == LITRYN_OK &&
          t.report.phase == LITRYN_LIVE_READY && t.report.status == LITRYN_OK);
    cold_file_count = file_count;
    const bool cold = equals_cold(t.s, &t.report);
    cold_file_count = 0;
    CHECK(cold);
    litryn_vector_destroy(&whole);
    session_close(&t);
    return true;
}

/* A pending page is drawn in the faces it was painted with, whatever the document's are by now: the
 * text's family another one, which takes its place among them; a family of some later words given
 * up, so that there are fewer; and declared faces changed for others, taken away and given back. */
static bool pending_pages_keep_their_faces(void)
{
    static const char *const families[] = {"EB Garamond", "Crimson Pro", "IBM Plex Mono"};
    static const face_step text[] = {{"\"EB Garamond\"", "\"Crimson Pro\""},
                                     {"Paragraph 1 ", "One more Paragraph 1 "},
                                     {"\"Crimson Pro\"", "\"EB Garamond\""},
                                     {"\"EB Garamond\"", "\"Tinos\""}};
    static const face_step words[] = {{"\"IBM Plex Mono\"", "\"Tinos\""},
                                      {"Paragraph 1 ", "One more Paragraph 1 "}};
    static const face_step declared[] = {
        {"\\font(\"Own\", file: \"fonts/a.ttf\")", "\\font(\"Own\", file: \"fonts/b.ttf\")"},
        {"Paragraph 1 ", "One more Paragraph 1 "},
        {"\\font(\"Own\", file: \"fonts/b.ttf\")", ""},
        {"\\style(own", "\\font(\"Own\", file: \"fonts/a.ttf\")\\style(own"}};
    static unsigned char bytes[2][1u << 20];
    cold_file files[2] = {{"fonts/a.ttf", bytes[0], 0}, {"fonts/b.ttf", bytes[1], 0}};
    CHECK(read_file("dependencies/fonts/ibm-plex-mono/IBMPlexMono-Regular.ttf", bytes[0],
                    sizeof(bytes[0]), &files[0].length) &&
          read_file("dependencies/fonts/ibm-plex-mono/IBMPlexMono-Bold.ttf", bytes[1],
                    sizeof(bytes[1]), &files[1].length));
    const litryn_live_native_policy saved = session_native;
    litryn_font_resource *const faces =
        session_families_open(families, sizeof(families) / sizeof(*families));
    CHECK(faces);
    CHECK(pending_faces_kept("\\style(basic, font-family: \"EB Garamond\")\n"
                             "\\document(style: basic)\n",
                             "\\strong{bold}", text, sizeof(text) / sizeof(*text), NULL, 0));
    CHECK(pending_faces_kept("\\style(code, font-family: \"IBM Plex Mono\")\n",
                             "\\format(style: code){of a machine}", words,
                             sizeof(words) / sizeof(*words), NULL, 0));
    CHECK(pending_faces_kept("\\font(\"Own\", file: \"fonts/a.ttf\")\n"
                             "\\style(own, font-family: \"Own\")\n",
                             "\\format(style: own){of its own}", declared,
                             sizeof(declared) / sizeof(*declared), files, 2));
    session_families_close(faces);
    session_native = saved;
    puts("PASS a pending page is drawn in the faces it was painted with while the document's are "
         "others");
    return true;
}
#endif
