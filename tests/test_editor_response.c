#include "editor_protocol.h"
#include "editor_response.h"
#include "test.h"
#include "test_live_native.h"
#include "test_png_fixture.h"

#include <string.h>

typedef struct capture
{
    unsigned char bytes[8192];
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 17, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    const litryn_editor_receipt receipt = {
        .sequence = 9,
        .update = {.committed = true, .derived_status = LITRYN_ERROR_LIMIT, .revision = 1},
        .snapshot = UINT64_MAX};
    const litryn_live_report report = {.status = LITRYN_ERROR_LIMIT};
    capture c = {.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_response(session, 2, 17, LITRYN_OK, &receipt, &report, false, 11, 22,
                                       NULL, 0, NULL, NULL, NULL, NULL, collect, &c));
    CHECK(c.length == 4 + 1984 + 6 + 2);
    CHECK(c.bytes[0] == 0 && c.bytes[1] == 0 && c.bytes[2] == 7 && c.bytes[3] == 200);
    CHECK(word(&c, 0) == LITRYN_APP_VERSION && word(&c, 1) == 2 && word(&c, 2) == 17);
    CHECK(word(&c, 3) == 9 && word(&c, 4) == 1 && word(&c, 6) == 1);
    CHECK(word(&c, 7) == LITRYN_ERROR_LIMIT && word(&c, 20) == LITRYN_ERROR_LIMIT);
    CHECK(word(&c, 16) == 6 && word(&c, 17) == 2 && word(&c, 40) == UINT64_MAX);
    CHECK(word(&c, 30) == 11 && word(&c, 31) == 22);
    /* Flow outcome, failing flow, passes, unplaced stories and the reserved word. */
    CHECK(word(&c, 187) == 0 && word(&c, 188) == 0 && word(&c, 189) == 0 && word(&c, 190) == 0 &&
          word(&c, 191) == 0);
    CHECK(!memcmp(c.bytes + 4 + 1984, source, 6));
    CHECK(!memcmp(c.bytes + 4 + 1984 + 6, "A\n", 2));
    for (size_t limit = 0; limit < c.length; ++limit)
    {
        capture refused = {.limit = limit};
        CHECK(!litryn_editor_write_response(session, 2, 17, LITRYN_OK, &receipt, &report, false, 11,
                                            22, NULL, 0, NULL, NULL, NULL, NULL, collect,
                                            &refused));
        CHECK(litryn_editor_session_state(session).revision == 1);
    }
    const char plain[] = "B\xc3\xa9\nEnd";
    c = (capture){.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_response(session, 30, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                       plain, sizeof(plain) - 1, NULL, NULL, NULL, NULL, collect,
                                       &c));
    CHECK(word(&c, 181) == sizeof(plain) - 1 && word(&c, 0) == LITRYN_APP_VERSION &&
          !memcmp(c.bytes + c.length - (sizeof(plain) - 1), plain, sizeof(plain) - 1));
    for (size_t limit = 0; limit < c.length; ++limit)
    {
        capture refused = {.limit = limit};
        CHECK(!litryn_editor_write_response(session, 30, 17, LITRYN_OK, &receipt, &report, false, 0,
                                            0, plain, sizeof(plain) - 1, NULL, NULL, NULL, NULL,
                                            collect, &refused));
    }
    /* A clipboard has no ceiling (ROADMAP D11): one past the former 64 KiB is written whole. */
    {
        static char large[65537];
        memset(large, 'x', sizeof(large));
        large[sizeof(large) - 1] = 'z';
        tail t = {0};
        CHECK(litryn_editor_write_response(session, 30, 17, LITRYN_OK, &receipt, &report, false, 0,
                                           0, large, sizeof(large), NULL, NULL, NULL, NULL, count,
                                           &t) &&
              t.length > sizeof(large) && t.last == 'z');
    }
    capture refused = {.limit = sizeof(c.bytes)};
    CHECK(!litryn_editor_write_response(session, 2, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                        plain, sizeof(plain) - 1, NULL, NULL, NULL, NULL, collect,
                                        &refused) &&
          refused.length == 0);
    unsigned char fact_bytes[56] = {'L', 'T', 'F', '1', 'L', 'E', 0, 0};
    litryn_vector facts = {.data = fact_bytes, .length = sizeof(fact_bytes), .element_size = 1};
    c = (capture){.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_response(session, 44, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                       NULL, 0, NULL, &facts, NULL, NULL, collect, &c));
    CHECK(word(&c, 184) == 56 && word(&c, 0) == LITRYN_APP_VERSION && word(&c, 1) == 44 &&
          c.length == 4 + 1984 + 6 + 2 + 56 && !memcmp(c.bytes + c.length - 56, fact_bytes, 56));
    for (size_t limit = 0; limit < c.length; ++limit)
    {
        capture short_write = {.limit = limit};
        CHECK(!litryn_editor_write_response(session, 44, 17, LITRYN_OK, &receipt, &report, false, 0,
                                            0, NULL, 0, NULL, &facts, NULL, NULL, collect,
                                            &short_write));
    }
    CHECK(!litryn_editor_write_response(session, 44, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                        NULL, 0, NULL, NULL, NULL, NULL, collect, &refused) &&
          !refused.length);
    CHECK(!litryn_editor_write_response(session, 2, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                        NULL, 0, NULL, &facts, NULL, NULL, collect, &refused) &&
          !refused.length);
    facts.length = SIZE_MAX;
    CHECK(!litryn_editor_write_response(session, 44, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                        NULL, 0, NULL, &facts, NULL, NULL, collect, &refused) &&
          !refused.length);
    CHECK(litryn_editor_session_state(session).revision == 1 &&
          litryn_editor_session_history(session).steps == 0);
    unsigned flags[] = {0, 3, 4};
    litryn_native_preflight preflight = {.pages = 2, .stories = 3, .blocked = 2, .flags = flags};
    c = (capture){.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_response(session, 45, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                       NULL, 0, NULL, NULL, &preflight, NULL, collect, &c));
    CHECK(word(&c, 185) == 56 && word(&c, 186) == 0 && word(&c, 0) == LITRYN_APP_VERSION);
    const unsigned char expected[] = {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0,
                                      0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0,
                                      0, 0, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 4};
    CHECK(!memcmp(c.bytes + c.length - sizeof(expected), expected, sizeof(expected)));
    for (size_t limit = 0; limit < c.length; ++limit)
    {
        capture short_write = {.limit = limit};
        CHECK(!litryn_editor_write_response(session, 45, 17, LITRYN_OK, &receipt, &report, false, 0,
                                            0, NULL, 0, NULL, NULL, &preflight, NULL, collect,
                                            &short_write));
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
        CHECK(!litryn_editor_write_response(session, 45, 17, LITRYN_OK, &receipt, &report, false, 0,
                                            0, NULL, 0, NULL, NULL, &bad, NULL, collect,
                                            &refused_proof) &&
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
        CHECK(litryn_editor_write_response(session, op, 17, LITRYN_OK, &receipt, &report, false, 0,
                                           0, NULL, 0, NULL, NULL, NULL, &proof, collect, &c));
        CHECK(word(&c, 186) == 10 && word(&c, 185) == 0 &&
              !memcmp(c.bytes + c.length - 10, exact, 10));
        for (size_t limit = 0; limit < c.length; ++limit)
        {
            capture short_write = {.limit = limit};
            CHECK(!litryn_editor_write_response(session, op, 17, LITRYN_OK, &receipt, &report,
                                                false, 0, 0, NULL, 0, NULL, NULL, NULL, &proof,
                                                collect, &short_write));
        }
        capture refused_proof = {.limit = sizeof(c.bytes)};
        CHECK(!litryn_editor_write_response(session, op, 17, LITRYN_OK, &receipt, &report, false, 0,
                                            0, NULL, 0, NULL, NULL, NULL, NULL, collect,
                                            &refused_proof) &&
              !refused_proof.length);
        CHECK(!litryn_editor_write_response(session, op, 17, LITRYN_ERROR_LIMIT, &receipt, &report,
                                            false, 0, 0, NULL, 0, NULL, NULL, NULL, &proof, collect,
                                            &refused_proof) &&
              !refused_proof.length);
        proof.length = SIZE_MAX;
        CHECK(!litryn_editor_write_response(session, op, 17, LITRYN_OK, &receipt, &report, false, 0,
                                            0, NULL, 0, NULL, NULL, NULL, &proof, collect,
                                            &refused_proof) &&
              !refused_proof.length);
        proof.length = 10;
        exact[0] = 0;
        CHECK(!litryn_editor_write_response(session, op, 17, LITRYN_OK, &receipt, &report, false, 0,
                                            0, NULL, 0, NULL, NULL, NULL, &proof, collect,
                                            &refused_proof) &&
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 17, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    const litryn_editor_receipt receipt = {0};
    const litryn_live_report report = {0};
    capture c = {.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_response(session, 24, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                       NULL, 0, NULL, NULL, NULL, NULL, collect, &c));
    bool found = false;
    for (size_t at = 0; at + 120 <= c.length && !found; ++at)
    {
        if (!memcmp(c.bytes + at, "called\0", 7) && !memcmp(c.bytes + at + 64, "height\0", 7))
        {
            found = true;
            for (size_t k = 0; k < 8; ++k)
            {
                CHECK(c.bytes[at + 112 + k] == 0xff);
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
        "\\style(body-style,font-size:12pt,leading:18pt,break-before:page,keep-with-next:true,"
        "orphans:2,widows:3,composer:line)\n"
        "\\page(page,width:8in,height:10in,bleed:0in){\n"
        "  \\frame(frame,x:1in / 3,y:1in,width:3in,height:5in,inset:0in,gutter:0in,columns:1)\n"
        "}\n"
        "\\story(body,through:[frame]){\\block(body-style,composer:line){Exact "
        "text.}}\n"
        "\n";
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 17, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    const litryn_editor_receipt receipt = {0};
    const litryn_live_report report = {0};
    capture c = {.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_response(session, 24, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                       NULL, 0, NULL, NULL, NULL, NULL, collect, &c));
    CHECK(word(&c, 5) == 0 && word(&c, 26) == 2 && word(&c, 10) == 0);
    /* No flow declared: no flow record. One page owner, one frame node, one layer row; then the
     * identity's and the CMYK profile's five lengths, the document layers' count and bits, none
     * declared, the baseline grid's increment and start (none), the paper's colour (none) and
     * the counts of artworks' inputs and of the values uses give them (none). */
    const size_t graph_size = 168 + 472 + 96 + 328 + 288 + 120 + 1168 + 64 + 40 + 16 + 32 + 80 + 16;
    CHECK(word(&c, 180) == graph_size);
    const size_t start = 4 + 1984 + (sizeof(source) - 1) * 2;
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
    /* Page record at byte 168: its width, then sequence and occurrence. */
    CHECK(!memcmp(graph.bytes + 4 + 168, "page\0", 5));
    CHECK(word(&graph, 41) == UINT64_MAX && word(&graph, 42) == 0);
    CHECK(word(&graph, 29) == 8 && word(&graph, 30) == 1 && word(&graph, 31) == 0);
    /* Then its label, 1, and its numbering, unset (LANGUAGE_12 §7). */
    CHECK(!memcmp(graph.bytes + 4 + 168 + 176, "1\0", 2) && word(&graph, 51) == 0 &&
          word(&graph, 52) == 0);
    /* Its other bleed edges and its slug, none: zero inches (protocol 116). */
    for (size_t i = 59; i < 80; i += 3)
    {
        CHECK(word(&graph, i) == 0 && word(&graph, i + 1) == 1 && word(&graph, i + 2) == 0);
    }
    /* Story record at byte 640: first frame, line composer, style, flow. */
    CHECK(!memcmp(graph.bytes + 4 + 640, "body\0", 5));
    CHECK(word(&graph, 88) == 0 && word(&graph, 89) == 1);
    CHECK(word(&graph, 7) == 1 && word(&graph, 90) == 0);
    CHECK(word(&graph, 91) == UINT64_MAX);
    /* Frame record at byte 736, then the style record at byte 1064. */
    CHECK(!memcmp(graph.bytes + 4 + 736, "frame\0", 6));
    CHECK(!memcmp(graph.bytes + 4 + 1064, "body-style\0", 11) && word(&graph, 141) == UINT64_MAX);
    CHECK(word(&graph, 142) == 249 && word(&graph, 143) == 1 && word(&graph, 144) == 4 &&
          word(&graph, 145) == 0 && word(&graph, 146) == 0 && word(&graph, 147) == 1 &&
          word(&graph, 148) == 0 && word(&graph, 149) == 0 && word(&graph, 150) == 1 &&
          word(&graph, 151) == 0 && word(&graph, 152) == 1 && word(&graph, 153) == 3 &&
          word(&graph, 154) == 1 && word(&graph, 155) == 2 && word(&graph, 156) == 3);
    /* Frame fields: page, story, next, columns, derived paint, then the x length. */
    CHECK(word(&graph, 100) == 0 && word(&graph, 101) == 0 && word(&graph, 102) == UINT64_MAX);
    CHECK(word(&graph, 103) == 1 && word(&graph, 104) == 0);
    CHECK(word(&graph, 105) == 1 && word(&graph, 106) == 3 && word(&graph, 107) == 0);
    /* Generated, flow, occurrence, the tree node and column-balance, not written. */
    CHECK(word(&graph, 123) == 0 && word(&graph, 124) == UINT64_MAX && word(&graph, 125) == 0);
    CHECK(word(&graph, 126) == 0 && word(&graph, 127) == 0);
    /* A rectangle's bounds start nowhere but at its x and y (protocol 89). */
    CHECK(word(&graph, 128) == 0 && word(&graph, 129) == 0);
    /* Its first-baseline's length, none: zero inches (protocol 113). */
    CHECK(word(&graph, 130) == 0 && word(&graph, 131) == 1 && word(&graph, 132) == 0);
    /* The style's `for:` selector: none, so command, level and kind are all zero. */
    for (size_t i = 157; i < 168; ++i)
    {
        CHECK(word(&graph, i) == 0);
    }
    /* No paragraph box (LANGUAGE_12 §6): none of its five properties set. */
    CHECK(word(&graph, 168) == 0);
    /* Owner record at byte 1352, node record at byte 1472, layer record at byte 2640. */
    CHECK(!memcmp(graph.bytes + 4 + 1352, "page\0", 5) && word(&graph, 177) == 0);
    CHECK(!memcmp(graph.bytes + 4 + 1472, "frame\0", 6) &&
          word(&graph, 192) == LITRYN_PUBLISHING_NODE_FRAME);
    /* The node's effect flags, its output, then its accumulated map: the identity. */
    CHECK(word(&graph, 200) == 0 && word(&graph, 201) == 0);
    CHECK(word(&graph, 202) == UINT64_C(4294967296) && word(&graph, 203) == 0 &&
          word(&graph, 204) == 0 && word(&graph, 205) == UINT64_C(4294967296) &&
          word(&graph, 206) == 0 && word(&graph, 207) == 0);
    /* Its pages: every one. */
    CHECK(word(&graph, 261) == 0); /* On every page. */
    /* Its document layer's name: none declared. */
    for (size_t i = 262; i < 270; ++i)
    {
        CHECK(word(&graph, i) == 0);
    }
    /* Its children's map, the identity too; no box, no fit, centred, no clip to the box. */
    CHECK(word(&graph, 270) == UINT64_C(4294967296) && word(&graph, 271) == 0 &&
          word(&graph, 272) == 0 && word(&graph, 273) == UINT64_C(4294967296) &&
          word(&graph, 274) == 0 && word(&graph, 275) == 0);
    for (size_t i = 276; i < 283; ++i)
    {
        CHECK(word(&graph, i) == 0);
    }
    CHECK(word(&graph, 283) == 4 && word(&graph, 284) == 0);
    /* No paint of its own, no corner and no stroke by edge, no wrap (a group's or a use's), no
     * arrangement (protocol 117), no corners past the first and nothing from a style (protocol
     * 126): forty-five zero words. */
    for (size_t i = 285; i < 330; ++i)
    {
        CHECK(word(&graph, i) == 0);
    }
    CHECK(word(&graph, 330) == 0 && word(&graph, 331) == 0 && word(&graph, 332) == 0 &&
          word(&graph, 333) == 0 && word(&graph, 334) == LITRYN_PUBLISHING_LAYER_FRAME &&
          word(&graph, 335) == 0 && word(&graph, 336) == 0 && word(&graph, 337) == UINT64_MAX);
    const size_t live = memory.live_count;
    for (size_t limit = 0; limit < c.length; ++limit)
    {
        capture refused = {.limit = limit};
        CHECK(!litryn_editor_write_response(session, 24, 17, LITRYN_OK, &receipt, &report, false, 0,
                                            0, NULL, 0, NULL, NULL, NULL, NULL, collect, &refused));
        CHECK(memory.live_count == live);
        CHECK(litryn_editor_session_state(session).revision == 1);
        CHECK(litryn_editor_session_history(session).steps == 0);
        CHECK(!litryn_editor_session_trusted(session));
    }
    litryn_editor_session_destroy(session);
    /* A refused graph is a header only: located outcome, no records. */
    const char refused_source[] = "\\document(layout:(version:1))\nText.";
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 17, &policy, refused_source,
                                       sizeof(refused_source) - 1, &session) == LITRYN_OK);
    capture r = {.limit = sizeof(r.bytes)};
    CHECK(litryn_editor_write_response(session, 24, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                       NULL, 0, NULL, NULL, NULL, NULL, collect, &r));
    const size_t refused_start = 4 + 1984 + (sizeof(refused_source) - 1) * 2;
    CHECK(word(&r, 180) == 168 && r.length == refused_start + 168);
    capture header = {.length = 148, .limit = sizeof(header.bytes)};
    memcpy(header.bytes + 4, r.bytes + refused_start, 144);
    CHECK(word(&header, 0) == 1 && word(&header, 1) == 2 && word(&header, 3) > 0 &&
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

/* A graph ends with artworks' inputs and the values uses give them (protocol 123): two counts,
 * then each input (its artwork's owner row, its name, kind with bit 8 for a required one, its
 * default as written) and each value (the use's node, the input's row, its bytes in source and
 * their text). */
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
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 17, &policy, source,
                                       sizeof(source) - 1, &session) == LITRYN_OK);
    const litryn_editor_receipt receipt = {0};
    const litryn_live_report report = {0};
    capture c = {.limit = sizeof(c.bytes)};
    CHECK(litryn_editor_write_response(session, 24, 17, LITRYN_OK, &receipt, &report, false, 0, 0,
                                       NULL, 0, NULL, NULL, NULL, NULL, collect, &c));
    const size_t ending = 16 + 3 * 208 + 2 * 160;
    CHECK(c.length > ending);
    const unsigned char *t = c.bytes + c.length - ending;
    CHECK(at_word(t) == 3 && at_word(t + 8) == 2);
    static const char *const names[] = {"tone", "size", "ink"};
    static const char *const texts[] = {"navy", "1in", "color"};
    static const litryn_u64 kinds[] = {1, 0, 1 | 256};
    const litryn_u64 owner = at_word(t + 16);
    for (size_t k = 0; k < 3; ++k)
    {
        const unsigned char *input = t + 16 + k * 208;
        CHECK(at_word(input) == owner && !strcmp((const char *)input + 8, names[k]));
        CHECK(at_word(input + 72) == kinds[k] && !strcmp((const char *)input + 80, texts[k]));
    }
    /* In the order of the artwork's inputs, not of the call. */
    const char *written[] = {"(r: 1, g: 2, b: 3)", "navy"};
    const litryn_u64 inputs[] = {0, 2};
    const litryn_u64 node = at_word(t + 16 + 3 * 208);
    for (size_t k = 0; k < 2; ++k)
    {
        const unsigned char *given = t + 16 + 3 * 208 + k * 160;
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

static bool resource_contract(void)
{
#if LITRYN_NATIVE_RASTER
    test_allocator_state memory = {0};
    litryn_live_policy policy = session_policy();
    litryn_live_resource resource = {.bytes = test_png_bytes, .length = sizeof(test_png_bytes)};
    memcpy(resource.digest, test_png_digest, sizeof(resource.digest));
    litryn_editor_session *s = NULL;
    CHECK(litryn_editor_session_create(test_allocator_make(&memory), 18, &policy, "ExactPNG.", 9,
                                       &s) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(s, "images/a.png", test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    const litryn_editor_receipt receipt = {0};
    const litryn_live_report report = {0};
    capture c = {.limit = sizeof(c.bytes)};
    /* A project file's section; field 182 is the files generation. */
    CHECK(litryn_editor_write_response(s, 76, 18, LITRYN_OK, &receipt, &report, false, 0, 0, NULL,
                                       0, &resource, NULL, NULL, NULL, collect, &c));
    CHECK(word(&c, 0) == LITRYN_APP_VERSION && word(&c, 1) == 76 && word(&c, 182) == 1 &&
          word(&c, 183) == 32 + sizeof(test_png_bytes));
    CHECK(c.length == 4 + 1984 + 9 + 9 + 32 + sizeof(test_png_bytes));
    CHECK(!memcmp(c.bytes + 4 + 1984 + 18, test_png_digest, 32) &&
          !memcmp(c.bytes + c.length - sizeof(test_png_bytes), test_png_bytes,
                  sizeof(test_png_bytes)));
    for (size_t n = 0; n < c.length; ++n)
    {
        capture short_write = {.limit = n};
        CHECK(!litryn_editor_write_response(s, 76, 18, LITRYN_OK, &receipt, &report, false, 0, 0,
                                            NULL, 0, &resource, NULL, NULL, NULL, collect,
                                            &short_write));
    }
    capture rejected = {.limit = sizeof(c.bytes)};
    CHECK(!litryn_editor_write_response(s, 2, 18, LITRYN_OK, &receipt, &report, false, 0, 0, NULL,
                                        0, &resource, NULL, NULL, NULL, collect, &rejected) &&
          !rejected.length);
    CHECK(litryn_editor_session_resource_count(s) == 1 && !litryn_editor_session_trusted(s) &&
          !litryn_editor_session_history(s).steps && litryn_editor_session_state(s).revision == 1);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
#endif
    return true;
}

int main(void)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    const int result = response_contract() && publishing_contract() && call_binding_contract() &&
                               use_inputs_contract() && resource_contract()
                           ? 0
                           : 1;
    litryn_font_opentype_destroy(session_native.fonts);
    return result || fonts.live_count || fonts.metadata_error;
}
