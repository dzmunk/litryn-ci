#include "editor_protocol.h"
#include "editor_response.h"
#include "native_publication.h"
#include "test.h"
#include "test_live_native.h"
#include "test_png_fixture.h"

#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct capture
{
    unsigned char bytes[16384];
    size_t length;
    size_t limit;
} capture;

static bool collect(void *user, const void *bytes, size_t length)
{
    capture *c = user;
    if (length > c->limit - c->length)
    {
        return false;
    }
    if (length)
    {
        memcpy(c->bytes + c->length, bytes, length);
    }
    c->length += length;
    return true;
}

/* Counts a response and keeps its tail, for payloads beyond the capture buffer. */
typedef struct tail
{
    size_t length;
    unsigned char last;
} tail;

static bool count(void *user, const void *bytes, size_t length)
{
    tail *t = user;
    if (length)
    {
        t->last = ((const unsigned char *)bytes)[length - 1];
    }
    t->length += length;
    return true;
}

/* Holds a response longer than the capture buffer, whole. */
typedef struct buffer
{
    unsigned char *bytes;
    size_t length;
    size_t capacity;
} buffer;

static bool buffered(void *user, const void *bytes, size_t length)
{
    buffer *b = user;
    if (length > b->capacity - b->length)
    {
        return false;
    }
    if (length)
    {
        memcpy(b->bytes + b->length, bytes, length);
    }
    b->length += length;
    return true;
}

/* Deliberately literal offsets: generated encoder constants are not the oracle. */
static litryn_u64 word(const capture *c, size_t index)
{
    litryn_u64 value = 0;
    for (size_t i = 0; i < 8; ++i)
    {
        value = value * 256 + c->bytes[4 + index * 8 + i];
    }
    return value;
}

static bool response_contract(void)
{
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session = NULL;
    const char source[] = "\xef\xbb\xbf"
                          "A\r\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 17, &policy, source,
                                                  sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    const litryn_editor_receipt receipt = {
        .sequence = 9,
        .update = {.committed = true, .derived_status = LITRYN_ERROR_LIMIT, .revision = 1},
        .snapshot = UINT64_MAX};
    const litryn_live_report report = {.status = LITRYN_ERROR_LIMIT};
    capture c = {.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_sections_response(session, 2, 17, LITRYN_OK, &receipt, &report, false,
                                                11, 22, NULL, 0, NULL, NULL, NULL, NULL, NULL, NULL,
                                                collect, &c));
    CHECK(c.length == 4 + 2040 + 6 + 2);
    CHECK(c.bytes[0] == 0 && c.bytes[1] == 0 && c.bytes[2] == 8 && c.bytes[3] == 0);
    CHECK(word(&c, 0) == LITRYN_APP_VERSION && word(&c, 1) == 2 && word(&c, 2) == 17);
    CHECK(word(&c, 3) == 9 && word(&c, 4) == 1 && word(&c, 6) == 1);
    CHECK(word(&c, 7) == LITRYN_ERROR_LIMIT && word(&c, 20) == LITRYN_ERROR_LIMIT);
    CHECK(word(&c, 16) == 6 && word(&c, 17) == 2 && word(&c, 40) == UINT64_MAX);
    CHECK(word(&c, 30) == 11 && word(&c, 31) == 22);
    /* Flow outcome, failing flow, passes, unplaced stories and the reserved word. */
    CHECK(word(&c, 186) == 0 && word(&c, 187) == 0 && word(&c, 188) == 0 && word(&c, 189) == 0 &&
          word(&c, 190) == 0);
    CHECK(!memcmp(c.bytes + 4 + 2040, source, 6));
    CHECK(!memcmp(c.bytes + 4 + 2040 + 6, "A\n", 2));
    for (size_t limit = 0; limit < c.length; ++limit)
    {
        capture refused = {.limit = limit};
        CHECK(!litryn_editor_write_sections_response(session, 2, 17, LITRYN_OK, &receipt, &report,
                                                     false, 11, 22, NULL, 0, NULL, NULL, NULL, NULL,
                                                     NULL, NULL, collect, &refused));
        CHECK(litryn_editor_session_state(session).revision == 1);
    }
    const char plain[] = "B\xc3\xa9\nEnd";
    c = (capture){.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_sections_response(session, 30, 17, LITRYN_OK, &receipt, &report,
                                                false, 0, 0, plain, sizeof(plain) - 1, NULL, NULL,
                                                NULL, NULL, NULL, NULL, collect, &c));
    CHECK(word(&c, 180) == sizeof(plain) - 1 && word(&c, 0) == LITRYN_APP_VERSION &&
          !memcmp(c.bytes + c.length - (sizeof(plain) - 1), plain, sizeof(plain) - 1));
    for (size_t limit = 0; limit < c.length; ++limit)
    {
        capture refused = {.limit = limit};
        CHECK(!litryn_editor_write_sections_response(
            session, 30, 17, LITRYN_OK, &receipt, &report, false, 0, 0, plain, sizeof(plain) - 1,
            NULL, NULL, NULL, NULL, NULL, NULL, collect, &refused));
    }
    /* A clipboard has no ceiling (DEVELOPMENT "No artificial limits"): one past the former 64 KiB
     * is written whole. */
    {
        static char large[65537];
        memset(large, 'x', sizeof(large));
        large[sizeof(large) - 1] = 'z';
        tail t = {0};
        CHECK(litryn_editor_write_sections_response(session, 30, 17, LITRYN_OK, &receipt, &report,
                                                    false, 0, 0, large, sizeof(large), NULL, NULL,
                                                    NULL, NULL, NULL, NULL, count, &t) &&
              t.length > sizeof(large) && t.last == 'z');
    }
    capture refused = {.limit = sizeof(c.bytes)};
    CHECK(!litryn_editor_write_sections_response(session, 2, 17, LITRYN_OK, &receipt, &report,
                                                 false, 0, 0, plain, sizeof(plain) - 1, NULL, NULL,
                                                 NULL, NULL, NULL, NULL, collect, &refused) &&
          refused.length == 0);
    unsigned char fact_bytes[56] = {'L', 'T', 'F', '1', 'L', 'E', 0, 0};
    litryn_vector facts = {.data = fact_bytes, .length = sizeof(fact_bytes), .element_size = 1};
    c = (capture){.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_sections_response(session, 44, 17, LITRYN_OK, &receipt, &report,
                                                false, 0, 0, NULL, 0, NULL, &facts, NULL, NULL,
                                                NULL, NULL, collect, &c));
    CHECK(word(&c, 183) == 56 && word(&c, 0) == LITRYN_APP_VERSION && word(&c, 1) == 44 &&
          c.length == 4 + 2040 + 6 + 2 + 56 && !memcmp(c.bytes + c.length - 56, fact_bytes, 56));
    for (size_t limit = 0; limit < c.length; ++limit)
    {
        capture short_write = {.limit = limit};
        CHECK(!litryn_editor_write_sections_response(session, 44, 17, LITRYN_OK, &receipt, &report,
                                                     false, 0, 0, NULL, 0, NULL, &facts, NULL, NULL,
                                                     NULL, NULL, collect, &short_write));
    }
    CHECK(!litryn_editor_write_sections_response(session, 44, 17, LITRYN_OK, &receipt, &report,
                                                 false, 0, 0, NULL, 0, NULL, NULL, NULL, NULL, NULL,
                                                 NULL, collect, &refused) &&
          !refused.length);
    CHECK(!litryn_editor_write_sections_response(session, 2, 17, LITRYN_OK, &receipt, &report,
                                                 false, 0, 0, NULL, 0, NULL, &facts, NULL, NULL,
                                                 NULL, NULL, collect, &refused) &&
          !refused.length);
    facts.length = SIZE_MAX;
    CHECK(!litryn_editor_write_sections_response(session, 44, 17, LITRYN_OK, &receipt, &report,
                                                 false, 0, 0, NULL, 0, NULL, &facts, NULL, NULL,
                                                 NULL, NULL, collect, &refused) &&
          !refused.length);
    CHECK(litryn_editor_session_state(session).revision == 1 &&
          litryn_editor_session_history(session).steps == 0);
    unsigned flags[] = {0, 3, 4};
    litryn_native_preflight preflight = {.pages = 2, .stories = 3, .blocked = 2, .flags = flags};
    c = (capture){.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_sections_response(session, 45, 17, LITRYN_OK, &receipt, &report,
                                                false, 0, 0, NULL, 0, NULL, NULL, &preflight, NULL,
                                                NULL, NULL, collect, &c));
    CHECK(word(&c, 184) == 56 && word(&c, 185) == 0 && word(&c, 0) == LITRYN_APP_VERSION);
    const unsigned char expected[] = {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0,
                                      0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0,
                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 4};
    CHECK(!memcmp(c.bytes + c.length - sizeof(expected), expected, sizeof(expected)));
    for (size_t limit = 0; limit < c.length; ++limit)
    {
        capture short_write = {.limit = limit};
        CHECK(!litryn_editor_write_sections_response(session, 45, 17, LITRYN_OK, &receipt, &report,
                                                     false, 0, 0, NULL, 0, NULL, NULL, &preflight,
                                                     NULL, NULL, NULL, collect, &short_write));
    }
    for (unsigned variant = 0; variant < 5; ++variant)
    {
        unsigned bad_flags[] = {0, 3, 4};
        litryn_native_preflight bad = preflight;
        bad.flags = bad_flags;
        if (variant == 0)
        {
#if SIZE_MAX > UINT32_MAX
            bad.pages = (size_t)LITRYN_PUBLISHING_PAGE_NUMBERS + 1;
#else
            bad.flags = NULL; /* A 32-bit size_t cannot hold more pages than a page number. */
#endif
        }
        if (variant == 1)
            bad.flags = NULL; /* Stories without their flags. */
        if (variant == 2)
            bad.blocked = 1;
        if (variant == 3)
            bad_flags[0] = 8;
        if (variant == 4)
            bad.stories = 0;
        capture refused_proof = {.limit = sizeof(c.bytes)};
        CHECK(!litryn_editor_write_sections_response(session, 45, 17, LITRYN_OK, &receipt, &report,
                                                     false, 0, 0, NULL, 0, NULL, NULL, &bad, NULL,
                                                     NULL, NULL, collect, &refused_proof) &&
              !refused_proof.length);
    }
    for (unsigned op = 46; op <= 47; ++op)
    {
        unsigned char exact[10];
        memcpy(exact, op == 46 ? "%PDF-1.7" : "<svg xml", 8);
        exact[8] = 0;
        exact[9] = 255;
        litryn_vector proof = {.data = exact, .length = 10, .element_size = 1};
        c = (capture){.limit = sizeof(c.bytes)};
        CHECK(litryn_editor_write_sections_response(session, op, 17, LITRYN_OK, &receipt, &report,
                                                    false, 0, 0, NULL, 0, NULL, NULL, NULL, &proof,
                                                    NULL, NULL, collect, &c));
        CHECK(word(&c, 185) == 10 && word(&c, 184) == 0 &&
              !memcmp(c.bytes + c.length - 10, exact, 10));
        for (size_t limit = 0; limit < c.length; ++limit)
        {
            capture short_write = {.limit = limit};
            CHECK(!litryn_editor_write_sections_response(
                session, op, 17, LITRYN_OK, &receipt, &report, false, 0, 0, NULL, 0, NULL, NULL,
                NULL, &proof, NULL, NULL, collect, &short_write));
        }
        capture refused_proof = {.limit = sizeof(c.bytes)};
        CHECK(!litryn_editor_write_sections_response(session, op, 17, LITRYN_OK, &receipt, &report,
                                                     false, 0, 0, NULL, 0, NULL, NULL, NULL, NULL,
                                                     NULL, NULL, collect, &refused_proof) &&
              !refused_proof.length);
        CHECK(!litryn_editor_write_sections_response(
                  session, op, 17, LITRYN_ERROR_LIMIT, &receipt, &report, false, 0, 0, NULL, 0,
                  NULL, NULL, NULL, &proof, NULL, NULL, collect, &refused_proof) &&
              !refused_proof.length);
        proof.length = SIZE_MAX;
        CHECK(!litryn_editor_write_sections_response(session, op, 17, LITRYN_OK, &receipt, &report,
                                                     false, 0, 0, NULL, 0, NULL, NULL, NULL, &proof,
                                                     NULL, NULL, collect, &refused_proof) &&
              !refused_proof.length);
        proof.length = 10;
        exact[0] = 0;
        CHECK(!litryn_editor_write_sections_response(session, op, 17, LITRYN_OK, &receipt, &report,
                                                     false, 0, 0, NULL, 0, NULL, NULL, NULL, &proof,
                                                     NULL, NULL, collect, &refused_proof) &&
              !refused_proof.length);
    }
    litryn_editor_session_destroy(session);
    CHECK(memory.live_count == 0);
    return true;
}

/* A field computed by a value function's call reads no shared value: its binding's first value is
 * all ones in eight bytes on every word size, so a 32-bit build's SIZE_MAX reads the same. */
static bool call_binding_contract(void)
{
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session = NULL;
    const char source[] = "\\command(lines, inputs: (n: 1), subject: n, value: n * 0.25in)\n"
                          "\\story(a,through:[called]){Alpha.}\n"
                          "\\page(p,width:6in,height:9in){\\frame(called,x:1in,y:1in,width:"
                          "2in,height:\\lines(8))}\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 17, &policy, source,
                                                  sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    const litryn_editor_receipt receipt = {0};
    const litryn_live_report report = {0};
    capture c = {.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_sections_response(session, 24, 17, LITRYN_OK, &receipt, &report,
                                                false, 0, 0, NULL, 0, NULL, NULL, NULL, NULL, NULL,
                                                NULL, collect, &c));
    bool found = false;
    /* The binding's name, `called` padded to eight bytes, then its field and its first value. */
    for (size_t at = 0; at + 64 <= c.length && !found; ++at)
    {
        if (!memcmp(c.bytes + at, "called\0\0height\0", 15))
        {
            found = true;
            for (size_t k = 0; k < 8; ++k)
            {
                CHECK(c.bytes[at + 8 + 48 + k] == 0xff);
            }
        }
    }
    CHECK(found);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool publishing_contract(void)
{
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session = NULL;
    const char source[] =
        "\\style(body-style,font-size:12pt,leading:18pt,break-before:page,keep-with-next:1,"
        "orphans:2,widows:3,composer:line)\n"
        "\\page(page,width:8in,height:10in,bleed:0in,margin:(top:1in,right:2in,bottom:3in,left:4in)"
        "){\n"
        "  \\frame(frame,x:1in / 3,y:1in,width:3in,height:5in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(body,text-style:body-style,through:[frame]){\\block(composer:line){Exact "
        "text.}}\n"
        "\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 17, &policy, source,
                                                  sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    const litryn_editor_receipt receipt = {0};
    const litryn_live_report report = {0};
    capture c = {.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_sections_response(session, 24, 17, LITRYN_OK, &receipt, &report,
                                                false, 0, 0, NULL, 0, NULL, NULL, NULL, NULL, NULL,
                                                NULL, collect, &c));
    CHECK(word(&c, 5) == 0 && word(&c, 26) == 2 && word(&c, 10) == 0);
    /* No flow declared: no flow record. One page owner, one frame node, one layer row; then the
     * identity's, the CMYK profile's and the hyphenation exceptions' six lengths, the document
     * layers' count, none declared, the baseline grid's increment and start (none), the size a
     * page writing none takes (A4), the paper's colour (none), the counts of artworks' inputs
     * and of the values uses give them (none) and of the headers and footers written (none). */
    /* Each record is its names, a length and the bytes padded to eight, then its words: the page
     * `page`, the story `body`, the frame `frame`, the style `body-style` and its empty kind, the
     * page's owner `page`, the frame's node `frame` with no clip, mask or document layer; the
     * paper's colour has no name. */
    const size_t graph_size = 168 + (16 + 16 + 8 + 392) + (16 + 24) + (16 + 336) + (24 + 8 + 1248) +
                              (16 + 56) + (16 + 3 * 8 + 912) + 64 + 48 + 8 + 32 + 32 + (8 + 16) +
                              16 + 8;
    CHECK(word(&c, 179) == graph_size);
    const size_t start = 4 + 2040 + (sizeof(source) - 1) * 2;
    CHECK(c.length == start + graph_size);
    for (size_t i = c.length - 16; i < c.length; ++i)
    {
        CHECK(c.bytes[i] == 0);
    }
    /* Decode an independently specified record boundary, not encoder constants. */
    capture graph = {.length = c.length - start + 4, .limit = sizeof(graph.bytes)};
    memcpy(graph.bytes + 4, c.bytes + start, c.length - start);
    /* Header counts: images (11); furniture, instances, graphics (8-10); flows and generated
     * frames (12, 13); pages, stories, frames (4-6); owners, nodes, layers (14-16). */
    CHECK(word(&graph, 0) == 1 && word(&graph, 1) == 0 && word(&graph, 11) == 0);
    CHECK(word(&graph, 8) == 0 && word(&graph, 9) == 0 && word(&graph, 10) == 0);
    CHECK(word(&graph, 12) == 0 && word(&graph, 13) == 0);
    CHECK(word(&graph, 4) == 1 && word(&graph, 5) == 1 && word(&graph, 6) == 1);
    CHECK(word(&graph, 14) == 1 && word(&graph, 15) == 1 && word(&graph, 16) == 1);
    /* Each record is its names, then its words (EDITOR_APP "Names"). The page at byte 168, its
     * name four bytes long, its label `1` and no format's prefix; then its width, sequence and
     * occurrence. */
    CHECK(word(&graph, 21) == 4 && !memcmp(graph.bytes + 4 + 176, "page\0\0\0\0", 8));
    CHECK(word(&graph, 23) == 1 && !memcmp(graph.bytes + 4 + 192, "1\0\0\0\0\0\0\0", 8) &&
          word(&graph, 25) == 0);
    CHECK(word(&graph, 38) == UINT64_MAX && word(&graph, 39) == 0);
    CHECK(word(&graph, 26) == 8 && word(&graph, 27) == 1 && word(&graph, 28) == 0);
    /* Then its numbering, unset (LANGUAGE §7). */
    CHECK(word(&graph, 40) == 0 && word(&graph, 41) == 0);
    /* Its other bleed edges and its slug, none: zero inches. */
    for (size_t i = 42; i < 63; i += 3)
    {
        CHECK(word(&graph, i) == 0 && word(&graph, i + 1) == 1 && word(&graph, i + 2) == 0);
    }
    /* Each page margin in inches, clockwise from the top. */
    for (size_t edge = 0; edge < 4; ++edge)
    {
        const size_t i = 63 + 3 * edge;
        CHECK(word(&graph, i) == edge + 1 && word(&graph, i + 1) == 1 && word(&graph, i + 2) == 0);
    }
    /* The story at byte 600: first frame, style, flow. */
    CHECK(word(&graph, 75) == 4 && !memcmp(graph.bytes + 4 + 608, "body\0\0\0\0", 8));
    CHECK(word(&graph, 77) == 0);
    CHECK(word(&graph, 7) == 1 && word(&graph, 78) == 0);
    CHECK(word(&graph, 79) == UINT64_MAX);
    /* The frame at byte 640, then the style at byte 992: its name and its empty kind. */
    CHECK(word(&graph, 80) == 5 && !memcmp(graph.bytes + 4 + 648, "frame\0\0\0", 8));
    CHECK(word(&graph, 124) == 10 && !memcmp(graph.bytes + 4 + 1000, "body-style\0\0\0\0\0\0", 16));
    CHECK(word(&graph, 127) == 0 && word(&graph, 128) == UINT64_MAX);
    CHECK(word(&graph, 129) == 121 && word(&graph, 130) == 1 && word(&graph, 131) == 4 &&
          word(&graph, 132) == 0 && word(&graph, 133) == 0 && word(&graph, 134) == 1 &&
          word(&graph, 135) == 0 && word(&graph, 136) == 0 && word(&graph, 137) == 1 &&
          word(&graph, 138) == 0 && word(&graph, 139) == 3 && word(&graph, 140) == 1 &&
          word(&graph, 141) == 2 && word(&graph, 142) == 3);
    /* Frame fields: page, story, next, columns, derived paint, then the x length. */
    CHECK(word(&graph, 82) == 0 && word(&graph, 83) == 0 && word(&graph, 84) == UINT64_MAX);
    CHECK(word(&graph, 85) == 1 && word(&graph, 86) == 0);
    CHECK(word(&graph, 87) == 1 && word(&graph, 88) == 3 && word(&graph, 89) == 0);
    /* Generated, flow, occurrence, the tree node and column-balance, not written. */
    CHECK(word(&graph, 114) == 0 && word(&graph, 115) == UINT64_MAX && word(&graph, 116) == 0);
    CHECK(word(&graph, 117) == 0 && word(&graph, 118) == 0);
    /* A rectangle's bounds start nowhere but at its x and y. */
    CHECK(word(&graph, 119) == 0 && word(&graph, 120) == 0);
    /* Its first-baseline's length, none: zero inches. */
    CHECK(word(&graph, 121) == 0 && word(&graph, 122) == 1 && word(&graph, 123) == 0);
    /* The style's `for:` selector: none, so command and level are zero (its kind empty). */
    for (size_t i = 143; i < 146; ++i)
    {
        CHECK(word(&graph, i) == 0);
    }
    /* No paragraph box (LANGUAGE §6): none of its five properties set. */
    CHECK(word(&graph, 146) == 0);
    /* Then the presentation properties it writes (`font-size`), and the source spans of what it
     * writes, to byte 2240. */
    CHECK(word(&graph, 147) != 0);
    /* The name in the declaration and its text-style reference. */
    CHECK(word(&graph, 280) == 2);
    /* The declaration itself is the first line without its newline. */
    CHECK(word(&graph, 281) == 0 && word(&graph, 282) == strcspn(source, "\n"));
    /* The owner at byte 2264, the node at byte 2336 (its id, then no clip, mask or document
     * layer, none declared, and no wrap's gap), the layer row at byte 3296. */
    CHECK(word(&graph, 283) == 4 && !memcmp(graph.bytes + 4 + 2272, "page\0\0\0\0", 8) &&
          word(&graph, 285) == 0);
    CHECK(word(&graph, 292) == 5 && !memcmp(graph.bytes + 4 + 2344, "frame\0\0\0", 8) &&
          word(&graph, 294) == 0 && word(&graph, 295) == 0 && word(&graph, 296) == 0 &&
          word(&graph, 297) == 0 && word(&graph, 298) == LITRYN_PUBLISHING_NODE_FRAME);
    /* The node's effect flags, its output, then its accumulated map: the identity. */
    CHECK(word(&graph, 306) == 0 && word(&graph, 307) == 0);
    CHECK(word(&graph, 308) == UINT64_C(4294967296) && word(&graph, 309) == 0 &&
          word(&graph, 310) == 0 && word(&graph, 311) == UINT64_C(4294967296) &&
          word(&graph, 312) == 0 && word(&graph, 313) == 0);
    /* Its pages: every one. */
    CHECK(word(&graph, 351) == 0); /* On every page. */
    /* Its children's map, the identity too; no box, no fit, centred, no clip to the box. */
    CHECK(word(&graph, 352) == UINT64_C(4294967296) && word(&graph, 353) == 0 &&
          word(&graph, 354) == 0 && word(&graph, 355) == UINT64_C(4294967296) &&
          word(&graph, 356) == 0 && word(&graph, 357) == 0);
    for (size_t i = 358; i < 365; ++i)
    {
        CHECK(word(&graph, i) == 0);
    }
    CHECK(word(&graph, 365) == 4 && word(&graph, 366) == 0);
    /* No paint of its own, no corner and no stroke by edge, no wrap, no arrangement, no corners
     * past the first and nothing from a style: forty-five zero words. */
    for (size_t i = 367; i < 412; ++i)
    {
        CHECK(word(&graph, i) == 0);
    }
    CHECK(word(&graph, 412) == 0 && word(&graph, 413) == 0 && word(&graph, 414) == 0 &&
          word(&graph, 415) == 0 && word(&graph, 416) == LITRYN_PUBLISHING_LAYER_FRAME &&
          word(&graph, 417) == 0 && word(&graph, 418) == 0 && word(&graph, 419) == UINT64_MAX);
    const size_t live = memory.live_count;
    for (size_t limit = 0; limit < c.length; ++limit)
    {
        capture refused = {.limit = limit};
        CHECK(!litryn_editor_write_sections_response(session, 24, 17, LITRYN_OK, &receipt, &report,
                                                     false, 0, 0, NULL, 0, NULL, NULL, NULL, NULL,
                                                     NULL, NULL, collect, &refused));
        CHECK(memory.live_count == live);
        CHECK(litryn_editor_session_state(session).revision == 1);
        CHECK(litryn_editor_session_history(session).steps == 0);
        CHECK(!litryn_editor_session_trusted(session));
    }
    litryn_editor_session_destroy(session);
    /* A refused graph is a header only: located outcome, no records. A file its book does not
     * include has none. */
    const char refused_source[] = "\\paginate(s){Text.}";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 17, &policy,
                                                  refused_source, sizeof(refused_source) - 1, NULL,
                                                  0, NULL, &session) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(session, "book.litryn", refused_source,
                                               sizeof(refused_source) - 1) == LITRYN_OK &&
          litryn_editor_session_book_context(session, "book.litryn", "part.litryn") == LITRYN_OK);
    capture r = {.limit = sizeof(r.bytes)};
    CHECK(litryn_editor_write_sections_response(session, 24, 17, LITRYN_OK, &receipt, &report,
                                                false, 0, 0, NULL, 0, NULL, NULL, NULL, NULL, NULL,
                                                NULL, collect, &r));
    const size_t refused_start = 4 + 2040 + (sizeof(refused_source) - 1) * 2;
    CHECK(word(&r, 179) == 168 && r.length == refused_start + 168);
    capture header = {.length = 148, .limit = sizeof(header.bytes)};
    memcpy(header.bytes + 4, r.bytes + refused_start, 144);
    CHECK(word(&header, 0) == 1 && word(&header, 1) == LITRYN_PUBLISHING_UNSUPPORTED &&
          word(&header, 4) == 0 && word(&header, 5) == 0 && word(&header, 13) == 0);
    litryn_editor_session_destroy(session);
    CHECK(memory.live_count == 0 && !memory.metadata_error);
    return true;
}

static litryn_u64 at_word(const unsigned char *bytes)
{
    litryn_u64 value = 0;
    for (size_t i = 0; i < 8; ++i)
    {
        value = value * 256 + bytes[i];
    }
    return value;
}

/* A graph ends with artworks' inputs and the values uses give them, then the headers and footers
 * written (a count, none here): two counts, then each input (its name, its artwork's owner row,
 * kind with bit 8 for a required one, its default as written) and each value (the use's node, the
 * input's row, its bytes in source and their text). */
static bool use_inputs_contract(void)
{
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session = NULL;
    const char source[] = "\\let(navy: (r: 30, g: 60, b: 90))\n"
                          "\\artwork(tag, inputs: (tone: navy, size: 1in, ink: color)){"
                          "\\rectangle(x: 0in, y: 0in, width: size, height: 1in, fill: tone)}\n"
                          "\\page(p, width: 4in, height: 4in){\\tag(x: 1in, y: 1in, ink: navy, "
                          "tone: (r: 1, g: 2, b: 3))}\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 17, &policy, source,
                                                  sizeof(source) - 1, NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    const litryn_editor_receipt receipt = {0};
    const litryn_live_report report = {0};
    capture c = {.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_sections_response(session, 24, 17, LITRYN_OK, &receipt, &report,
                                                false, 0, 0, NULL, 0, NULL, NULL, NULL, NULL, NULL,
                                                NULL, collect, &c));
    /* Each input's name is four bytes or fewer, its length and one padded word. */
    const size_t input = 16 + 144;
    const size_t ending = 16 + 3 * input + 2 * 160 + 8;
    CHECK(c.length > ending);
    const unsigned char *t = c.bytes + c.length - ending;
    CHECK(at_word(t) == 3 && at_word(t + 8) == 2);
    static const char *const names[] = {"tone", "size", "ink"};
    static const char *const texts[] = {"navy", "1in", "color"};
    static const litryn_u64 kinds[] = {1, 0, 1 | 256};
    const litryn_u64 owner = at_word(t + 16 + 16);
    for (size_t k = 0; k < 3; ++k)
    {
        const unsigned char *row = t + 16 + k * input;
        CHECK(at_word(row) == strlen(names[k]) && !strcmp((const char *)row + 8, names[k]));
        CHECK(at_word(row + 16) == owner && at_word(row + 24) == kinds[k] &&
              !strcmp((const char *)row + 32, texts[k]));
    }
    /* In the order of the artwork's inputs, not of the call. */
    const char *written[] = {"(r: 1, g: 2, b: 3)", "navy"};
    const litryn_u64 inputs[] = {0, 2};
    const litryn_u64 node = at_word(t + 16 + 3 * input);
    for (size_t k = 0; k < 2; ++k)
    {
        const unsigned char *given = t + 16 + 3 * input + k * 160;
        const char *spelled = strstr(source, k ? "ink: navy" : "(r: 1") + (k ? 5 : 0);
        CHECK(at_word(given) == node && at_word(given + 8) == inputs[k]);
        CHECK(at_word(given + 16) == (litryn_u64)(spelled - source) &&
              at_word(given + 24) == strlen(written[k]));
        CHECK(!strcmp((const char *)given + 32, written[k]));
    }
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A shared gradient of `stops` evenly spaced stops goes out as its name and its whole text, then
 * its words. */
static bool gradient_value(size_t stops, bool radial, const char *expected_start)
{
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session = NULL;
    const size_t room = 256 + stops * 64;
    char *source = malloc(room);
    char *text = malloc(room);
    unsigned char *bytes = malloc(room * 4 + 16384);
    CHECK(source && text && bytes);
    size_t n =
        (size_t)snprintf(source, room, "\\let(dusk: \\%s-gradient([", radial ? "radial" : "linear");
    for (size_t k = 0; k < stops; ++k)
    {
        n += (size_t)snprintf(source + n, room - n, "%s(r: %u, g: 0, b: 7)", k ? ", " : "",
                              (unsigned)(k % 256));
    }
    n += (size_t)snprintf(source + n, room - n, "]%s))\n", radial ? "" : ", angle: 22.5deg");
    /* Evenly spaced stops, as CSS spells them. */
    size_t t =
        (size_t)snprintf(text, room, radial ? "radial-gradient(" : "linear-gradient(67.5deg");
    for (size_t k = 0; k < stops; ++k)
    {
        char share[32];
        (void)snprintf(share, sizeof(share), "%g", 100.0 * (double)k / (double)(stops - 1));
        for (char *c = share; *c; ++c)
        {
            *c = *c == ',' ? '.' : *c;
        }
        t += (size_t)snprintf(text + t, room - t, "%s#%02x0007 %s%%", k || !radial ? ", " : "",
                              (unsigned)(k % 256), share);
    }
    t += (size_t)snprintf(text + t, room - t, ")");
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 17, &policy, source,
                                                  n, NULL, 0, NULL, &session) == LITRYN_OK);
    const litryn_editor_receipt receipt = {0};
    const litryn_live_report report = {0};
    buffer c = {.bytes = bytes, .capacity = room * 4 + 16384};
    CHECK(litryn_editor_write_sections_response(session, 24, 17, LITRYN_OK, &receipt, &report,
                                                false, 0, 0, NULL, 0, NULL, NULL, NULL, NULL, NULL,
                                                NULL, buffered, &c));
    /* The graph has this one value and no page: its record follows the header. */
    const unsigned char *row = bytes + 4 + 2040 + 2 * n + 168;
    const size_t padded = t + (8 - t % 8) % 8;
    CHECK(at_word(row) == 4 && !memcmp(row + 8, "dusk\0\0\0", 8));
    CHECK(at_word(row + 16) == t && !memcmp(row + 24, text, t));
    for (size_t i = t; i < padded; ++i)
    {
        CHECK(!row[24 + i]);
    }
    CHECK(strncmp(text, expected_start, strlen(expected_start)) == 0);
    const unsigned char *words = row + 24 + padded;
    CHECK(at_word(words) ==
              (litryn_u64)(strstr(source, radial ? "\\radial" : "\\linear") - source) &&
          at_word(words + 16) == 0);
    CHECK(c.length == (size_t)(words - bytes) + 152 + 48 + 8 + 32 + 32 + (8 + 16) + 16 + 8);
    litryn_editor_session_destroy(session);
    CHECK(!memory.live_count && !memory.metadata_error);
    free(bytes);
    free(text);
    free(source);
    return true;
}

static bool gradient_values(void)
{
    return gradient_value(2, false, "linear-gradient(67.5deg, #000007 0%, #010007 100%)") &&
           gradient_value(4, false, "linear-gradient(67.5deg, #000007 0%, #010007 33.3333%, ") &&
           gradient_value(4, true, "radial-gradient(#000007 0%, #010007 33.3333%, ") &&
           gradient_value(1000, false, "linear-gradient(67.5deg, #000007 0%, #010007 0.1001%, ");
}

/* A shared value's text is sent whole, however many stops its gradient has, and its numbers take
 * a full stop in a locale that writes a comma. */
static bool shared_value_contract(void)
{
    CHECK(gradient_values());
    static const char *const commas[] = {"da_DK.UTF-8", "de_DE.UTF-8", "fr_FR.UTF-8", "da_DK",
                                         "de_DE",       "fr_FR",       "de-DE",       "da-DK"};
    for (size_t i = 0; i < sizeof(commas) / sizeof(commas[0]); ++i)
    {
        if (setlocale(LC_NUMERIC, commas[i]) && !strcmp(localeconv()->decimal_point, ","))
        {
            char number[32];
            const bool passed =
                gradient_values() &&
                litryn_publishing_number_text(number, sizeof(number), 72.009) == 6 &&
                !strcmp(number, "72.009") &&
                litryn_publishing_number_text(number, sizeof(number), -1.5e-7) > 0 &&
                !strcmp(number, "-1.5e-07");
            CHECK(setlocale(LC_NUMERIC, "C"));
            CHECK(passed);
            printf("PASS number text in %s\n", commas[i]);
            return true;
        }
    }
    CHECK(setlocale(LC_NUMERIC, "C"));
    printf("UNRUN number text in a decimal-comma locale: none is installed\n");
    return true;
}

static bool resource_contract(void)
{
#if LITRYN_NATIVE_RASTER
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_live_resource resource = {.bytes = test_png_bytes, .length = sizeof(test_png_bytes)};
    memcpy(resource.digest, test_png_digest, sizeof(resource.digest));
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 18, &policy,
                                                  "ExactPNG.", 9, NULL, 0, NULL, &s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(s, "images/a.png", test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    const litryn_editor_receipt receipt = {0};
    const litryn_live_report report = {0};
    capture c = {.limit = sizeof(c.bytes)};
    /* A project file's section; field 182 is the files generation. */
    CHECK(litryn_editor_write_sections_response(s, 76, 18, LITRYN_OK, &receipt, &report, false, 0,
                                                0, NULL, 0, &resource, NULL, NULL, NULL, NULL, NULL,
                                                collect, &c));
    CHECK(word(&c, 0) == LITRYN_APP_VERSION && word(&c, 1) == 76 && word(&c, 181) == 1 &&
          word(&c, 182) == 32 + sizeof(test_png_bytes));
    CHECK(c.length == 4 + 2040 + 9 + 9 + 32 + sizeof(test_png_bytes));
    CHECK(!memcmp(c.bytes + 4 + 2040 + 18, test_png_digest, 32) &&
          !memcmp(c.bytes + c.length - sizeof(test_png_bytes), test_png_bytes,
                  sizeof(test_png_bytes)));
    for (size_t n = 0; n < c.length; ++n)
    {
        capture short_write = {.limit = n};
        CHECK(!litryn_editor_write_sections_response(s, 76, 18, LITRYN_OK, &receipt, &report, false,
                                                     0, 0, NULL, 0, &resource, NULL, NULL, NULL,
                                                     NULL, NULL, collect, &short_write));
    }
    capture rejected = {.limit = sizeof(c.bytes)};
    CHECK(!litryn_editor_write_sections_response(s, 2, 18, LITRYN_OK, &receipt, &report, false, 0,
                                                 0, NULL, 0, &resource, NULL, NULL, NULL, NULL,
                                                 NULL, collect, &rejected) &&
          !rejected.length);
    CHECK(litryn_editor_session_resource_count(s) == 1 && !litryn_editor_session_trusted(s) &&
          !litryn_editor_session_history(s).steps && litryn_editor_session_state(s).revision == 1);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
#endif
    return true;
}

/* Keeps everything written. */
static bool keep(void *user, const void *bytes, size_t length)
{
    return litryn_vector_append(user, bytes, length) == LITRYN_OK;
}

/* Accepts the first `limit` bytes only. */
typedef struct cut
{
    size_t length, limit;
} cut;

static bool cut_write(void *user, const void *bytes, size_t length)
{
    (void)bytes;
    cut *c = user;
    if (length > c->limit - c->length)
    {
        return false;
    }
    c->length += length;
    return true;
}

/* A complete publication's paint goes out from what holds it: the svg, the packet (encoded as
 * base64 as it is written) and the writer's filled buffers, never joined into one. The response
 * is byte for byte the one-buffer control's, whose paint is its one buffer; a write refused
 * anywhere in the paint refuses the response. */
static bool paint_by_reference(void)
{
    char source[16384];
    size_t n = (size_t)snprintf(source, sizeof(source), "\\paginate(body){\\heading{Pieces}\n\n");
    for (size_t p = 0; p < 40; ++p)
    {
        n += (size_t)snprintf(source + n, sizeof(source) - n,
                              "Paragraph %zu holds enough words to wrap across several lines of "
                              "its page, a list after it.\n\n\\list{\\item{one} \\item{two}}\n\n",
                              p);
    }
    n += (size_t)snprintf(source + n, sizeof(source) - n, "End.}\n");
    litryn_vector response[2] = {0};
    size_t paint[2] = {0};
    size_t peak[2] = {0};
    size_t packet = 0;
    for (size_t k = 0; k < 2; ++k)
    {
        test_allocator_state memory = {0};
        litryn_live_native_policy native = session_native;
        native.one_buffer = k == 1;
        litryn_live_policy policy = session_policy();
        policy.native = &native;
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 21, &policy,
                                                      source, n, NULL, 0, NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        litryn_live_snapshot snapshot;
        CHECK(litryn_editor_session_snapshot(s, &snapshot) == LITRYN_OK);
        size_t encoded = 0;
        for (size_t i = 0; i < snapshot.piece_count; ++i)
        {
            encoded += snapshot.pieces[i].base64 != 0;
            packet += snapshot.pieces[i].base64 ? snapshot.pieces[i].length : 0;
        }
        peak[k] = litryn_editor_session_state(s).peak_bytes;
        /* The svg, the packet and filled buffers; the control has one buffer and no piece. */
        CHECK(k ? !snapshot.piece_count : snapshot.piece_count >= 3 && encoded == 1);
        paint[k] = k ? snapshot.html_length : snapshot.sections_length;
        const litryn_editor_receipt receipt = {.update = {.revision = report.revision}};
        CHECK(litryn_vector_init(&response[k], litryn_allocator_system(), 1, 1) == LITRYN_OK);
        CHECK(litryn_editor_write_sections_response(
            s, LITRYN_APP_OP_PREPARE, 21, LITRYN_OK, &receipt, &report, true, 0, 0, NULL, 0, NULL,
            NULL, NULL, NULL, NULL, NULL, keep, &response[k]));
        if (!k)
        {
            /* Refused at points across the paint, in the svg and in the encoded packet among them.
             */
            for (size_t at = 4 + 1984; at < response[0].length; at += response[0].length / 97 + 1)
            {
                cut short_write = {.limit = at};
                CHECK(!litryn_editor_write_sections_response(
                    s, LITRYN_APP_OP_PREPARE, 21, LITRYN_OK, &receipt, &report, true, 0, 0, NULL, 0,
                    NULL, NULL, NULL, NULL, NULL, NULL, cut_write, &short_write));
            }
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    /* After the header (whose times differ run to run): the source, the paint and the rest. */
    const size_t header = 4 + 1984;
    const unsigned char *a = response[0].data;
    const unsigned char *b = response[1].data;
    litryn_u64 length[2] = {0, 0};
    for (size_t i = 0; i < 8; ++i)
    {
        length[0] = length[0] * 256 + a[4 + LITRYN_APP_FIELD_PAINT_LENGTH * 8 + i];
        length[1] = length[1] * 256 + b[4 + LITRYN_APP_FIELD_PAINT_LENGTH * 8 + i];
    }
    CHECK(paint[0] == paint[1] && paint[0] > 100000 && length[0] == paint[0] &&
          length[1] == paint[1]);
    CHECK(response[0].length == response[1].length && response[0].length > header + paint[0] &&
          !memcmp(a + header, b + header, response[0].length - header));
    litryn_vector_destroy(&response[0]);
    litryn_vector_destroy(&response[1]);
    /* The control's peak holds its whole paint in one buffer (and, as that grew, the one before
     * it, beside the svg and the packet it copied); by reference the session's peak is lower by
     * at least the paint, and the packet's base64 was never held at all. */
    CHECK(packet && peak[0] + paint[0] <= peak[1]);
    printf("PASS a complete paint is written out by reference, equal to one buffer's (peak %zu "
           "against %zu bytes, paint %zu)\n",
           peak[0], peak[1], paint[0]);
    return true;
}

/* A sections response's paint length field. */
static litryn_u64 paint_length(const litryn_vector *response)
{
    const unsigned char *b = response->data;
    litryn_u64 value = 0;
    for (size_t i = 0; i < 8; ++i)
    {
        value = value * 256 + b[4 + LITRYN_APP_FIELD_PAINT_LENGTH * 8 + i];
    }
    return value;
}

/* The entries of a sections response's directory of references: its literal units and runs; 0 when
 * it refers to nothing (PUBLISHING "Reference runs"). */
static size_t reference_entries(const litryn_vector *response)
{
    const unsigned char *b = response->data;
    for (size_t at = 0; at + 48 <= response->length; ++at)
    {
        if (!memcmp(b + at, "LITRYNR1", 8))
        {
            size_t bytes = 0;
            for (size_t i = 40; i < 48; ++i)
            {
                bytes = bytes * 256 + b[at + i];
            }
            return bytes / 16;
        }
    }
    return 0;
}

/* One prepare of the session and, when `transport` is given, its sections response through it;
 * the snapshot in *out. */
static bool sections_prepared(litryn_editor_session *s, litryn_editor_section_transport *transport,
                              litryn_live_snapshot *out)
{
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(litryn_editor_session_snapshot(s, out) == LITRYN_OK && out->sections_length);
    if (transport)
    {
        const litryn_editor_receipt receipt = {.update = {.revision = report.revision}};
        litryn_vector response;
        CHECK(litryn_vector_init(&response, litryn_allocator_system(), 1, 1) == LITRYN_OK);
        const bool sent = litryn_editor_write_sections_response(
            s, LITRYN_APP_OP_PREPARE_SECTIONS, 23, LITRYN_OK, &receipt, &report, true, 0, 0, NULL,
            0, NULL, NULL, NULL, NULL, transport, NULL, keep, &response);
        /* Sent whole: every unit literal, none referred to the sections held. */
        const bool whole = sent && paint_length(&response) == out->sections_length;
        litryn_vector_destroy(&response);
        CHECK(sent && whole && !transport->verify_failures);
    }
    return true;
}

/* The sections a response refers to are the ones its host holds. The worker resets its transport
 * when it opens a document: a host holding none is sent the new document's sections whole, every
 * unit literal, though they are segments and units of the same lengths as the last document's.
 * Then an edit's sections refer to what that host now holds, and the verify control finds every
 * reference the same bytes. */
static bool sections_across_sessions(void)
{
    litryn_live_native_policy native = session_native;
    native.reuse_plans = native.update_sections = native.glyph_runs = true;
    native.publication_reuse = LITRYN_PUBLICATION_REUSE_ON;
    /* The first two pages are in view; those without paint share their units. */
    native.demand = (litryn_page_demand){.some = true, .built = {{0, 2}}, .kept = {{0, 3}}};
    native.retention_allocator = litryn_allocator_system();
    litryn_live_policy policy = session_policy();
    policy.native = &native;
    test_allocator_state memory = {0};
    litryn_editor_section_transport transport;
    CHECK(litryn_editor_section_transport_init(&transport, test_allocator_make(&memory)) ==
          LITRYN_OK);
    transport.verify = true;
    /* Two documents whose units have the same lengths: tabular digits, other glyphs. */
    static char source[2][16384];
    size_t length[2];
    for (size_t d = 0; d < 2; ++d)
    {
        length[d] = (size_t)snprintf(source[d], sizeof(source[d]),
                                     "\\paginate(body, height: 2in, margin: 0.4in){");
        for (size_t p = 0; p < 200; ++p)
        {
            length[d] += (size_t)snprintf(source[d] + length[d], sizeof(source[d]) - length[d],
                                          "Paragraph %zu holds words that wrap across lines.\n\n",
                                          d ? 9 - p % 10 : p % 10);
        }
        length[d] += (size_t)snprintf(source[d] + length[d], sizeof(source[d]) - length[d], "}\n");
        CHECK(length[d] < sizeof(source[d]));
    }
    litryn_editor_session *first = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 23, &policy,
                                                  source[0], length[0], NULL, 0, NULL,
                                                  &first) == LITRYN_OK);
    litryn_live_snapshot snapshot;
    CHECK(sections_prepared(first, &transport, &snapshot) && transport.held &&
          snapshot.segment_count);
    /* The worker opens the second document. */
    litryn_editor_section_transport_reset(&transport);
    CHECK(!transport.held && !transport.sent_count);
    litryn_editor_session_destroy(first);
    litryn_editor_session *second = NULL;
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 23, &policy,
                                                  source[1], length[1], NULL, 0, NULL,
                                                  &second) == LITRYN_OK);
    /* Its first sections are not sent (a prepare whose response was not written); the next are,
     * whole, to the host that holds none. */
    CHECK(sections_prepared(second, NULL, &snapshot));
    CHECK(sections_prepared(second, &transport, &snapshot) && transport.held);
    /* A letter: its sections refer to the host's. */
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(second, &report) == LITRYN_OK);
    const litryn_editor_source_change change = {length[1] - 4, length[1] - 4, "z", 1};
    litryn_editor_command command = {.sequence = 1,
                                     .revision = report.revision,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(second, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_prepare(second, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_vector response;
    CHECK(litryn_vector_init(&response, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    const litryn_editor_receipt sent_receipt = {.update = {.revision = report.revision}};
    CHECK(litryn_editor_write_sections_response(
        second, LITRYN_APP_OP_PREPARE_SECTIONS, 23, LITRYN_OK, &sent_receipt, &report, true, 0, 0,
        NULL, 0, NULL, NULL, NULL, NULL, &transport, NULL, keep, &response));
    CHECK(litryn_editor_session_snapshot(second, &snapshot) == LITRYN_OK);
    const size_t referred = snapshot.sections_length - (size_t)paint_length(&response);
    CHECK(!transport.verify_failures && paint_length(&response) * 2 < snapshot.sections_length);
    /* Only a unit that is sent cuts a run of the host's: units alike, such as what closes each
     * line, are each taken in their place. */
    size_t sent_units = 0;
    for (size_t i = 0; i < sizeof(transport.literal_units) / sizeof(*transport.literal_units); ++i)
    {
        sent_units += transport.literal_units[i];
    }
    const size_t written = reference_entries(&response);
    CHECK(written > sent_units && written <= 2 * sent_units + 1);
    litryn_vector_destroy(&response);
    litryn_editor_section_transport_destroy(&transport);
    litryn_editor_session_destroy(second);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("PASS a new session's sections are sent whole, never matched against the last one's, "
           "and its next refer to them (%zu bytes not sent)\n",
           referred);
    return true;
}

/* One response of `source` through `sources`, its bytes in *c. */
static bool respond_with(test_allocator_state *memory, const char *source, size_t length,
                         litryn_editor_source_transport *sources, capture *c)
{
    litryn_live_policy policy = session_policy();
    litryn_editor_session *session = NULL;
    const litryn_editor_receipt receipt = {0};
    const litryn_live_report report = {0};
    *c = (capture){.limit = sizeof(c->bytes)};
    const bool written =
        litryn_editor_session_create_with_files(test_allocator_make(memory), 17, &policy, source,
                                                length, NULL, 0, NULL, &session) == LITRYN_OK &&
        litryn_editor_write_sections_response(session, 7, 17, LITRYN_OK, &receipt, &report, false,
                                              0, 0, NULL, 0, NULL, NULL, NULL, NULL, NULL, sources,
                                              collect, c);
    litryn_editor_session_destroy(session);
    return written;
}

/* Words 244 to 250: whether it replaces, then the source's and the projection's kept bytes at
 * each end, then the projection's kept UTF-16 units at each end. */
static bool kept_words(const capture *c, litryn_u64 replaces, litryn_u64 source_start,
                       litryn_u64 source_end, litryn_u64 text_start, litryn_u64 text_end,
                       litryn_u64 units_start, litryn_u64 units_end)
{
    return word(c, 244) == replaces && word(c, 245) == source_start && word(c, 246) == source_end &&
           word(c, 247) == text_start && word(c, 248) == text_end && word(c, 249) == units_start &&
           word(c, 250) == units_end;
}

static bool source_replacements(void)
{
    test_allocator_state memory = {0};
    test_allocator_state held = {0};
    litryn_editor_source_transport sources;
    CHECK(litryn_editor_source_transport_init(&sources, test_allocator_make(&held)) == LITRYN_OK);
    capture c;
    /* Before the host asks, every response is whole. */
    const char first[] = "\\paginate(t){abc\xc3\xa9X\xf0\x9f\x99\x82 def}\r\n";
    CHECK(respond_with(&memory, first, sizeof(first) - 1, &sources, &c));
    CHECK(kept_words(&c, 0, 0, 0, 0, 0, 0, 0) && word(&c, 16) == sizeof(first) - 1);
    /* Asked, the first is whole and the next carries what lies between the kept ends. */
    sources.replaces = true;
    CHECK(respond_with(&memory, first, sizeof(first) - 1, &sources, &c));
    CHECK(kept_words(&c, 0, 0, 0, 0, 0, 0, 0) && word(&c, 16) == sizeof(first) - 1);
    /* é (C3 A9) becomes è (C3 A8): the source keeps C3, the projection only whole characters,
     * and the kept end holds the emoji's two units; CRLF projects as one LF. */
    const char second[] = "\\paginate(t){abc\xc3\xa8X\xf0\x9f\x99\x82 def}\r\n";
    CHECK(respond_with(&memory, second, sizeof(second) - 1, &sources, &c));
    CHECK(kept_words(&c, 1, 17, 12, 16, 11, 16, 9));
    CHECK(word(&c, 16) == 1 && word(&c, 17) == 2 && word(&c, 13) == 16 + 1 + 9);
    CHECK(!memcmp(c.bytes + 4 + 2040, "\xa8", 1) && !memcmp(c.bytes + 4 + 2040 + 1, "\xc3\xa8", 2));
    /* Equal sources keep everything and carry nothing; the kept ends never overlap. */
    CHECK(respond_with(&memory, second, sizeof(second) - 1, &sources, &c));
    CHECK(kept_words(&c, 1, sizeof(second) - 1, 0, sizeof(second) - 2, 0, 26, 0) &&
          word(&c, 16) == 0 && word(&c, 17) == 0);
    const char third[] = "\\paginate(t){abc}\r\n";
    CHECK(respond_with(&memory, third, sizeof(third) - 1, &sources, &c));
    CHECK(kept_words(&c, 1, 16, 3, 16, 2, 16, 2) && word(&c, 16) == 0 && word(&c, 17) == 0);
    /* A held copy that cannot be made sends the next response whole, then replaces again. */
    const char longer[] = "\\paginate(t){abc\xc3\xa9X\xf0\x9f\x99\x82 def, longer than held}\r\n";
    held.fail = true;
    CHECK(respond_with(&memory, longer, sizeof(longer) - 1, &sources, &c) && !sources.held);
    CHECK(word(&c, 244) == 1);
    held.fail = false;
    CHECK(respond_with(&memory, second, sizeof(second) - 1, &sources, &c));
    CHECK(kept_words(&c, 0, 0, 0, 0, 0, 0, 0) && word(&c, 16) == sizeof(second) - 1);
    CHECK(respond_with(&memory, first, sizeof(first) - 1, &sources, &c));
    CHECK(kept_words(&c, 1, 17, 12, 16, 11, 16, 9));
    litryn_editor_source_transport_destroy(&sources);
    CHECK(memory.live_count == 0 && held.live_count == 0);
    printf("PASS a response carries its source as a replacement of the last one's\n");
    return true;
}

/* Words 252 to 254: the atoms kept of the last response's at its start and, moved by the change in
 * units and bytes, at its end, then how many follow the projection as records of three words. */
static bool kept_atoms(const capture *c, litryn_u64 start, litryn_u64 end, litryn_u64 count)
{
    return word(c, 252) == start && word(c, 253) == end && word(c, 254) == count &&
           c->length == 4 + 2040 + word(c, 16) + word(c, 17) + 24 * count;
}

/* The response's atom record `i`: its unit, first byte and length. */
static bool atom_record(const capture *c, size_t i, litryn_u64 unit, litryn_u64 byte,
                        litryn_u64 length)
{
    const size_t at = 4 + 2040 + (size_t)word(c, 16) + (size_t)word(c, 17) + 24 * i;
    litryn_u64 v[3] = {0};
    for (size_t k = 0; k < 24; ++k)
    {
        v[k / 8] = v[k / 8] << 8 | c->bytes[at + k];
    }
    return v[0] == unit && v[1] == byte && v[2] == length;
}

static bool atom_replacements(void)
{
    test_allocator_state memory = {0};
    test_allocator_state held = {0};
    litryn_editor_source_transport sources;
    CHECK(litryn_editor_source_transport_init(&sources, test_allocator_make(&held)) == LITRYN_OK);
    sources.replaces = true;
    capture c;
    /* E9 at byte 14, the run FF FE at 16, a NUL at 20 (unit 19: the run is one unit). */
    const char first[] = "\\paginate(t){a\xe9"
                         "b\xff\xfe c\0d}\n";
    CHECK(respond_with(&memory, first, sizeof(first) - 1, &sources, &c));
    CHECK(kept_atoms(&c, 0, 0, 3) && atom_record(&c, 0, 14, 14, 1) &&
          atom_record(&c, 1, 16, 16, 2) && atom_record(&c, 2, 19, 20, 1));
    /* Two letters typed after E9: it is kept at the start, the other two at the end, moved. */
    const char second[] = "\\paginate(t){a\xe9"
                          "xyb\xff\xfe c\0d}\n";
    CHECK(respond_with(&memory, second, sizeof(second) - 1, &sources, &c));
    CHECK(kept_atoms(&c, 1, 2, 0));
    /* The run deleted: the NUL is kept at the end, moved back by its two bytes and one unit. */
    const char third[] = "\\paginate(t){a\xe9"
                         "xyb c\0d}\n";
    CHECK(respond_with(&memory, third, sizeof(third) - 1, &sources, &c));
    CHECK(kept_atoms(&c, 1, 1, 0));
    /* A run of three made between them is carried; a source with none keeps none. */
    const char fourth[] = "\\paginate(t){a\xe9"
                          "xyb \xc0\xc1\xf5"
                          "c\0d}\n";
    CHECK(respond_with(&memory, fourth, sizeof(fourth) - 1, &sources, &c));
    CHECK(kept_atoms(&c, 1, 1, 1) && atom_record(&c, 0, 19, 19, 3));
    const char none[] = "\\paginate(t){abc}\n";
    CHECK(respond_with(&memory, none, sizeof(none) - 1, &sources, &c));
    CHECK(kept_atoms(&c, 0, 0, 0));
    /* A held copy that cannot be made sends the next response whole, its atoms with it. */
    CHECK(respond_with(&memory, first, sizeof(first) - 1, &sources, &c) && sources.held);
    const char longer[] = "\\paginate(t){a\xe9"
                          "b\xff\xfe c\0d, longer than any held}\n";
    held.fail = true;
    CHECK(respond_with(&memory, longer, sizeof(longer) - 1, &sources, &c) && !sources.held &&
          kept_atoms(&c, 3, 0, 0));
    held.fail = false;
    CHECK(respond_with(&memory, second, sizeof(second) - 1, &sources, &c) && word(&c, 244) == 0 &&
          kept_atoms(&c, 0, 0, 3));
    litryn_editor_source_transport_destroy(&sources);
    CHECK(memory.live_count == 0 && held.live_count == 0);
    printf("PASS a response carries the atoms between those it keeps of the last one's\n");
    return true;
}

int main(void)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    const int result = response_contract() && publishing_contract() && call_binding_contract() &&
                               use_inputs_contract() && shared_value_contract() &&
                               resource_contract() && paint_by_reference() &&
                               sections_across_sessions() && source_replacements() &&
                               atom_replacements()
                           ? 0
                           : 1;
    litryn_font_opentype_destroy(session_native.fonts);
    return result || fonts.live_count || fonts.metadata_error;
}
