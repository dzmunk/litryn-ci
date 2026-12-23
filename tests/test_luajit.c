#include "authored_check.h"
#include "authored_reuse.h"
#include "authored_update.h"
#include "content_checks.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "lua_cases.h"
#include "lua_runtime.h"
#include "realization_checks.h"
#include "syntax_evidence.h"
#include "test.h"
#include <stdint.h>
#include <string.h>

static const litryn_source_id source_id = {901};

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_authored_handle site;
} fixture;

static bool find_site(const litryn_authored_result *r, litryn_authored_handle h,
                      litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    if (litryn_authored_result_node(r, h, &n) != LITRYN_OK)
        return false;
    if (n.kind == LITRYN_AUTHORED_LUA)
    {
        *out = h;
        return true;
    }
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        if (litryn_authored_result_child(r, h, i, &child) != LITRYN_OK)
            return false;
        if (find_site(r, child, out))
            return true;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry entry;
        if (litryn_authored_result_entry(r, h, i, &entry) != LITRYN_OK)
            return false;
        if (find_site(r, entry.target, out))
            return true;
    }
    return false;
}

static void destroy(fixture *f)
{
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
    *f = (fixture){0};
}

static bool create(fixture *f, const void *bytes, size_t length, unsigned mode)
{
    *f = (fixture){0};
    const litryn_allocator a = litryn_allocator_system();
    CHECK(litryn_source_create(a, bytes, length, &f->source) == LITRYN_OK);
    if (mode == 2)
    {
        for (size_t i = 0; i < length; ++i)
        {
            litryn_source_edit edit = {
                .start = i, .delete_length = 1, .insert = "?", .insert_length = 1};
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
            edit.insert = (const unsigned char *)bytes + i;
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
        }
    }
    CHECK(litryn_token_stream_create(a, &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(a, &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, litryn_source_revision(f->source)) ==
          LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens,
                                   litryn_source_revision(f->source)) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(a, f->source, f->syntax, source_id, &f->authored) ==
          LITRYN_OK);
    if (mode == 1)
    {
        litryn_authored_result *reuse = NULL;
        CHECK(litryn_authored_reuse_initialize(f->authored, &reuse, NULL) == LITRYN_OK);
        litryn_authored_result_destroy(f->authored);
        f->authored = reuse;
    }
    CHECK(find_site(f->authored, litryn_authored_result_root(f->authored), &f->site));
    return true;
}

static litryn_luajit_request request_for(const fixture *f)
{
    return (litryn_luajit_request){.source = f->source,
                                   .authored = f->authored,
                                   .site = f->site,
                                   .source_id = source_id,
                                   .revision = litryn_source_revision(f->source),
                                   .source_length = litryn_source_length(f->source),
                                   .mode = LITRYN_LUAJIT_EVALUATE,
                                   .limits = {.payload_bytes = 65536,
                                              .vm_bytes = 4 * 1024 * 1024,
                                              .instructions = 10000,
                                              .result_bytes = 4096,
                                              .diagnostic_bytes = 256,
                                              .input_count = 64,
                                              .native_operations = 10000,
                                              .table_entries = 100000,
                                              .content = {.storage_bytes = 8 * 1024 * 1024,
                                                          .nodes = 20000,
                                                          .edges = 40000,
                                                          .text_bytes = 100000,
                                                          .depth = 20000}}};
}

static bool rational_is(litryn_quantity_rational r, litryn_u64 n, litryn_u64 d, bool negative)
{
    return r.numerator == n && r.denominator == d && r.negative == negative;
}

static bool execute(const litryn_luajit_request *q, litryn_luajit_outcome expected,
                    litryn_luajit_result **out, litryn_luajit_view *v)
{
    CHECK(litryn_luajit_run(litryn_allocator_system(), q, out) == LITRYN_OK);
    CHECK(litryn_luajit_get(*out, v) == LITRYN_OK);
    if (v->outcome != expected)
        fprintf(stderr, "outcome wanted %d got %d: %.*s\n", (int)expected, (int)v->outcome,
                (int)v->diagnostic_length, v->diagnostic);
    CHECK(v->outcome == expected && v->work.vm_live_bytes == 0);
    CHECK(strcmp(v->runtime_version, LITRYN_LUAJIT_VERSION) == 0);
    CHECK(strcmp(v->runtime_commit, LITRYN_LUAJIT_COMMIT) == 0);
    CHECK(v->source_id.value == source_id.value && v->revision == q->revision);
    return true;
}

static bool exports_and_compile(void)
{
    const struct
    {
        const char *payload;
        litryn_luajit_outcome outcome;
        litryn_luajit_value_kind kind;
        double number;
        const char *bytes;
        size_t length;
    } cases[] = {
        {"local function sum(n) local v=0 for i=1,n do v=v+i end return v end return sum(10)",
         LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_NUMBER, 55, NULL, 0},
        {"local t={left=20,right=22};return t.left+t.right", LITRYN_LUAJIT_EVALUATED,
         LITRYN_LUAJIT_NUMBER, 42, NULL, 0},
        {"local keys={2147483647,2147483648,-2147483648,-2147483649,"
         "9007199254740992,18446744073709551616,1/0,-1/0,0.5} "
         "local t={} for i=1,9 do t[keys[i]]=i end "
         "local sum=0 for i=1,9 do sum=sum+t[keys[i]] end return sum",
         LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_NUMBER, 45, NULL, 0},
        {"local t={} t[0/0]=1 return 1", LITRYN_LUAJIT_RUNTIME_ERROR, 0, 0, NULL, 0},
        {"local function f(x) return function(y) return x+y end end return f(20)(22)",
         LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_NUMBER, 42, NULL, 0},
        {"return '\\065'", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_BYTES, 0, "A", 1},
        {"-- goto const continue \\x41\nreturn [=[\\x41]=]", LITRYN_LUAJIT_EVALUATED,
         LITRYN_LUAJIT_BYTES, 0, "\\x41", 4},
        {"return 0x41", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_NUMBER, 65, NULL, 0},
        /* pairs in sorted key order, numbers before strings; ipairs to the first hole; the
         * pinned maths (LANGUAGE §9). */
        {"local s='' for k,v in pairs({b=1,a=2,[2]=3,[1]=4,ab=5}) do s=s..k..v end return s",
         LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_BYTES, 0, "1423a2ab5b1", 11},
        {"local s=0 for i,v in ipairs({5,6,7,nil,9}) do s=s+i*v end return s",
         LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_NUMBER, 38, NULL, 0},
        {"return math.floor(-2.5)+math.ceil(2.1)+math.abs(-3)+math.max(1,9,4)+math.min(2,-1)"
         "+math.fmod(7,3)+math.sqrt(16)",
         LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_NUMBER, 16, NULL, 0},
        {"for k in pairs({[true]=1}) do end return 1", LITRYN_LUAJIT_RUNTIME_ERROR, 0, 0, NULL, 0},
        {"return math.floor('1')", LITRYN_LUAJIT_RUNTIME_ERROR, 0, 0, NULL, 0},
        {"return true", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_BOOLEAN, 1, NULL, 0},
        {"return false", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_BOOLEAN, 0, NULL, 0},
        {"return nil", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_NIL, 0, NULL, 0},
        {"return 'Hello'", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_BYTES, 0, "Hello", 5},
        {"return ''", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_BYTES, 0, "", 0},
        {"return 'a\\000\\255b'", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_BYTES, 0,
         "a\0\xff"
         "b",
         4},
        {"return '12'", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_BYTES, 0, "12", 2},
        {"return -0.25", LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_NUMBER, -0.25, NULL, 0},
        {"return", LITRYN_LUAJIT_RESULT_ARITY, 0, 0, NULL, 0},
        {"return nil,nil", LITRYN_LUAJIT_RESULT_ARITY, 0, 0, NULL, 0},
        {"return {}", LITRYN_LUAJIT_UNSUPPORTED_RESULT, 0, 0, NULL, 0},
        {"return function() end", LITRYN_LUAJIT_UNSUPPORTED_RESULT, 0, 0, NULL, 0},
        {"return 1/0", LITRYN_LUAJIT_NONFINITE_NUMBER, 0, 0, NULL, 0},
        {"return 0/0", LITRYN_LUAJIT_NONFINITE_NUMBER, 0, 0, NULL, 0},
        {"while true do end", LITRYN_LUAJIT_INSTRUCTION_LIMIT, 0, 0, NULL, 0},
        {"local function f() return 1+f() end return f()", LITRYN_LUAJIT_INSTRUCTION_LIMIT, 0, 0,
         NULL, 0},
    };

    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            char text[1024];
            int n = snprintf(text, sizeof(text), "\\lua{%s}\n\nAfter.", cases[i].payload);
            CHECK(n > 0 && (size_t)n < sizeof(text));
            fixture f;
            CHECK(create(&f, text, (size_t)n, mode));
            litryn_luajit_request q = request_for(&f);
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            q.mode = LITRYN_LUAJIT_COMPILE;
            CHECK(execute(&q, LITRYN_LUAJIT_COMPILED, &r, &v));
            CHECK(v.work.hook_polls == 0 && v.work.jit_disabled);
            litryn_luajit_destroy(r);
            q.mode = LITRYN_LUAJIT_EVALUATE;
            CHECK(execute(&q, cases[i].outcome, &r, &v));
            CHECK(v.payload.start == 5 && v.payload.length == strlen(cases[i].payload) &&
                  v.whole.length == v.payload.length + 6);
            CHECK(v.work.source_bytes == v.payload.length && v.work.jit_disabled);
            destroy(&f); /* No VM/source/authored pointer may back exported values. */
            if (v.outcome == LITRYN_LUAJIT_EVALUATED)
            {
                CHECK(v.kind == cases[i].kind);
                if (v.kind == LITRYN_LUAJIT_NUMBER)
                    CHECK(v.number == cases[i].number);
                if (v.kind == LITRYN_LUAJIT_BOOLEAN)
                    CHECK(v.boolean == (cases[i].number != 0));
                if (v.kind == LITRYN_LUAJIT_BYTES)
                    CHECK(v.byte_length == cases[i].length &&
                          (v.byte_length == 0 ||
                           memcmp(v.bytes, cases[i].bytes, v.byte_length) == 0));
            }
            else
                CHECK(v.diagnostic_length != 0 && v.bytes == NULL);
            litryn_luajit_destroy(r);
        }
    puts("PASS: LuaJIT exports and compile-only (canonical, reusable, fragmented)");
    return true;
}

static bool lexical_oracle(void)
{
    static const bool lua_profile_admitted[] = {true,  true,  true,  true,  false, false,
                                                true,  true,  false, true,  true,  true,
                                                false, false, false, false, false};
    _Static_assert(sizeof(lua_profile_admitted) / sizeof(lua_profile_admitted[0]) ==
                       sizeof(lua_valid_payloads) / sizeof(lua_valid_payloads[0]),
                   "Lua profile corpus inventory");
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < sizeof(lua_valid_payloads) / sizeof(lua_valid_payloads[0]); ++i)
        {
            char text[1024];
            int n = snprintf(text, sizeof(text), "\\lua{%s}\n\nAfter.", lua_valid_payloads[i]);
            CHECK(n > 0 && (size_t)n < sizeof(text));
            fixture f;
            CHECK(create(&f, text, (size_t)n, mode));
            litryn_luajit_request q = request_for(&f);
            q.mode = LITRYN_LUAJIT_COMPILE;
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(
                &q, lua_profile_admitted[i] ? LITRYN_LUAJIT_COMPILED : LITRYN_LUAJIT_COMPILE_ERROR,
                &r, &v));
            CHECK(v.payload.start == 5 && v.payload.length == strlen(lua_valid_payloads[i]) &&
                  v.whole.length == v.payload.length + 6);
            litryn_luajit_destroy(r);
            destroy(&f);
        }
    puts("PASS: pinned LuaJIT lexical compiler oracle (canonical, reusable, fragmented)");
    return true;
}

static bool isolation_and_errors(void)
{
    const char *absent[] = {"doc.outline",
                            "require",
                            "package",
                            "io",
                            "os",
                            "debug",
                            "jit",
                            "ffi",
                            "coroutine",
                            "pcall",
                            "xpcall",
                            "load",
                            "loadstring",
                            "loadfile",
                            "dofile",
                            "print",
                            "getfenv",
                            "setfenv",
                            "collectgarbage",
                            "string",
                            "table",
                            "newproxy"};
    for (size_t i = 0; i < sizeof(absent) / sizeof(absent[0]); ++i)
    {
        char text[128];
        int n = snprintf(text, sizeof(text), "\\lua{return %s}", absent[i]);
        CHECK(n > 0);
        fixture f;
        CHECK(create(&f, text, (size_t)n, 0));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        CHECK(v.kind == LITRYN_LUAJIT_NIL);
        litryn_luajit_destroy(r);
        destroy(&f);
    }

    const struct
    {
        const char *text;
        litryn_luajit_outcome outcome;
    } cases[] = {
        {"\\lua{saved=(saved or 0)+1;return saved}", LITRYN_LUAJIT_EVALUATED},
        {"\\lua{local x=nil;return x.field}", LITRYN_LUAJIT_RUNTIME_ERROR},
        {"\\lua{return doc.strikethrough({body=doc.text('x')})}", LITRYN_LUAJIT_RUNTIME_ERROR},
        {"\\lua{return jit.on()}", LITRYN_LUAJIT_RUNTIME_ERROR},
        {"\\lua{return require('ffi')}", LITRYN_LUAJIT_RUNTIME_ERROR},
        {"\\lua{return +}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{local n=1 n+=2 return n}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{local n='a' n..='b' return n}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return \"\\x41\"}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return \"\\u{41}\"}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return \"\\z hi\"}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return 1_000}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return 0x1p2}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{local goto=1}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{local const=1}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{local continue=1}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{::again:: goto again}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return 1<<2}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return 1>>2}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return 1~2}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return true&&false}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return true||false}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return 1!=2}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return nil??1}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return x?.y}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return (x)->x}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return \"\\256\"}", LITRYN_LUAJIT_COMPILE_ERROR},

        {"\\lua{return 1LL}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return 1i}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return 3//2}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{return '\\q'}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{\033LJ\002}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{\xef\xbb\xbf\033LJ\002}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua{# header\n\033LJ\002}", LITRYN_LUAJIT_COMPILE_ERROR},
        {"\\lua(x: 1){return 1}", LITRYN_LUAJIT_INVALID_SITE},
        /* One body: {Extra} is text after the site, not part of it (LANGUAGE §12). */
        {"\\lua{return 1}{Extra}", LITRYN_LUAJIT_EVALUATED},
        /* Empty options mean nothing (LANGUAGE §12 "Tokens"). */
        {"\\lua(\n-- options\n){return 42}", LITRYN_LUAJIT_EVALUATED},
        {"\\lua{return 1", LITRYN_LUAJIT_INVALID_SITE},
        {"\\lua", LITRYN_LUAJIT_INVALID_SITE},
        {"\\lua{# }\nreturn 42}", LITRYN_LUAJIT_COMPILE_ERROR},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        fixture f;
        CHECK(create(&f, cases[i].text, strlen(cases[i].text), 0));
        litryn_luajit_request q = request_for(&f);
        for (unsigned repeat = 0; repeat < 2; ++repeat)
        {
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, cases[i].outcome, &r, &v));
            if (i == 0)
                CHECK(v.number == 1);
            if (strstr(cases[i].text, "{Extra}"))
                CHECK(v.kind == LITRYN_LUAJIT_NUMBER && v.number == 1 &&
                      v.work.source_bytes == strlen("return 1"));
            if (v.outcome == LITRYN_LUAJIT_INVALID_SITE)
                CHECK(v.work.vm_allocations == 0 && v.work.source_bytes == 0);
            litryn_luajit_destroy(r);
        }
        destroy(&f);
    }
    const char binary[] = "\\lua{\033LJ\002\000}";
    fixture f;
    CHECK(create(&f, binary, sizeof(binary) - 1, 2));
    litryn_luajit_request q = request_for(&f);
    litryn_luajit_result *r = NULL;
    litryn_luajit_view v;
    CHECK(execute(&q, LITRYN_LUAJIT_COMPILE_ERROR, &r, &v));
    litryn_luajit_destroy(r);
    destroy(&f);
    puts("PASS: LuaJIT isolation, absent capabilities, text-only loading and refusals");
    return true;
}

static bool limits_and_diagnostics(void)
{
    fixture f;
    const char *source = "\\lua{local t={} for i=1,100000 do t[i]={i} end return 'owned bytes'}";
    CHECK(create(&f, source, strlen(source), 0));
    litryn_luajit_request q = request_for(&f);
    litryn_luajit_result *r = NULL;
    litryn_luajit_view v;
    q.limits.payload_bytes = 1;
    CHECK(execute(&q, LITRYN_LUAJIT_PAYLOAD_LIMIT, &r, &v));
    CHECK(v.work.source_bytes == 0 && v.work.vm_allocations == 0);
    litryn_luajit_destroy(r);
    q = request_for(&f);
    q.limits.vm_bytes = 1;
    CHECK(execute(&q, LITRYN_LUAJIT_VM_LIMIT, &r, &v));
    CHECK(v.work.vm_allocations == 0);
    litryn_luajit_destroy(r);
    q = request_for(&f);
    q.limits.vm_bytes = 32768;
    q.limits.instructions = 1000000;
    CHECK(execute(&q, LITRYN_LUAJIT_VM_LIMIT, &r, &v));
    CHECK(v.work.vm_peak_bytes <= 32768 && v.work.vm_allocations > 0);
    litryn_luajit_destroy(r);
    destroy(&f);
    source = "\\lua{return 'owned bytes'}";
    CHECK(create(&f, source, strlen(source), 2));
    q = request_for(&f);
    q.limits.result_bytes = 2;
    CHECK(execute(&q, LITRYN_LUAJIT_RESULT_LIMIT, &r, &v));
    CHECK(v.byte_length == 0 && v.bytes == NULL);
    litryn_luajit_destroy(r);
    q = request_for(&f);
    CHECK(litryn_source_compact(f.source, q.revision) == LITRYN_OK);
    CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
    CHECK(v.byte_length == 11 && memcmp(v.bytes, "owned bytes", 11) == 0);
    litryn_luajit_destroy(r);
    /* Invalid associations and limits must leave the complete caller output alone. */
    litryn_luajit_result *sentinel = (litryn_luajit_result *)(uintptr_t)1;
    const litryn_luajit_request good = q;
    q.source_id.value++;
    r = sentinel;
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          r == sentinel);
    q = good;
    q.revision++;
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_REVISION_MISMATCH &&
          r == sentinel);
    q = good;
    q.source_length++;
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          r == sentinel);
    q = good;
    q.site = litryn_authored_result_root(f.authored);
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          r == sentinel);
    q = good;
    q.limits.instructions = 0;
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          r == sentinel);
    litryn_source_edit edit = {.start = 0, .insert = " ", .insert_length = 1};
    CHECK(litryn_source_apply(f.source, good.revision, &edit, 1) == LITRYN_OK);
    CHECK(litryn_luajit_run(litryn_allocator_system(), &good, &r) ==
              LITRYN_ERROR_REVISION_MISMATCH &&
          r == sentinel);
    destroy(&f);
    const char *endings[] = {"\n", "\r\n", "\r", "\n\r", "\r\n\n", "\n\r\r"};
    for (size_t i = 0; i < 6; ++i)
    {
        char text[128];
        int n = snprintf(text, sizeof(text), "\\lua{local t=nil%sreturn t.value}", endings[i]);
        CHECK(n > 0);
        CHECK(create(&f, text, (size_t)n, 2));
        q = request_for(&f);
        CHECK(execute(&q, LITRYN_LUAJIT_RUNTIME_ERROR, &r, &v));
        CHECK(v.chunk_line == (i < 4 ? 2u : 3u) && v.has_line_range);
        CHECK(v.line_range.start == 5 + strlen("local t=nil") + strlen(endings[i]) &&
              v.line_range.length == 14);
        litryn_luajit_destroy(r);
        q.limits.diagnostic_bytes = 4;
        CHECK(execute(&q, LITRYN_LUAJIT_RUNTIME_ERROR, &r, &v));
        CHECK(v.diagnostic_length == 4 && v.diagnostic_truncated && v.has_line_range);
        destroy(&f);
        CHECK(memcmp(v.diagnostic, "litr", 4) == 0);
        litryn_luajit_destroy(r);
    }
    puts("PASS: LuaJIT quotas, recursion/loop termination, associations and diagnostic lines");
    return true;
}

static bool allocation_failures(void)
{
    const char *sources[] = {
        "\\lua{local t={} for i=1,256 do t[i]=i end return 'owned bytes'}",
        "\\lua{local t=nil;return t.value}",
        "\\lua{local = }",
        "\\lua{local x=...;local total=0*inch;for i=1,30 do total=total+x end return total}",
        "\\lua{return (1*pt)/0}",
        "\\lua{return (2^65)*inch}"};
    for (size_t which = 0; which < sizeof(sources) / sizeof(sources[0]); ++which)
    {
        fixture f;
        CHECK(create(&f, sources[which], strlen(sources[which]), 1));
        litryn_luajit_request q = request_for(&f);
        const litryn_luajit_input input = {
            .kind = LITRYN_LUAJIT_INPUT_QUANTITY,
            .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH,
                            .as.length = {{1, 10, false}, {0, 1, false}}},
            .identity = 77,
            .version = 88};
        if (which >= 3)
        {
            q.inputs = &input;
            q.input_count = 1;
        }
        test_allocator_state state = {0};
        litryn_allocator a = test_allocator_make(&state);
        litryn_luajit_result *r = NULL;
        CHECK(litryn_luajit_run(a, &q, &r) == LITRYN_OK);
        const size_t attempts = state.attempts;
        litryn_luajit_destroy(r);
        CHECK(state.live_count == 0 && !state.metadata_error);
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            state = (test_allocator_state){.fail_on_attempt = fail};
            litryn_luajit_result *sentinel = (litryn_luajit_result *)(uintptr_t)1;
            r = sentinel;
            CHECK(litryn_luajit_run(a, &q, &r) == LITRYN_ERROR_OUT_OF_MEMORY && r == sentinel);
            CHECK(state.live_count == 0 && !state.metadata_error);
            state.fail_on_attempt = 0;
            const litryn_result retry = litryn_luajit_run(a, &q, &r);
            if (retry != LITRYN_OK)
                fprintf(stderr,
                        "retry case=%zu failed-allocation=%zu result=%d attempts=%zu live=%zu "
                        "metadata=%d\n",
                        which, fail, (int)retry, state.attempts, state.live_count,
                        state.metadata_error);
            CHECK(retry == LITRYN_OK);
            litryn_luajit_view view;
            CHECK(litryn_luajit_get(r, &view) == LITRYN_OK);
            const litryn_luajit_outcome expected[] = {
                LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_RUNTIME_ERROR, LITRYN_LUAJIT_COMPILE_ERROR,
                LITRYN_LUAJIT_EVALUATED, LITRYN_LUAJIT_NATIVE_ERROR,  LITRYN_LUAJIT_NATIVE_ERROR};
            CHECK(view.outcome == expected[which]);
            if (which == 0)
                CHECK(view.kind == LITRYN_LUAJIT_BYTES && view.byte_length == 11 &&
                      memcmp(view.bytes, "owned bytes", 11) == 0);
            else if (which == 3)
                CHECK(view.kind == LITRYN_LUAJIT_QUANTITY &&
                      view.quantity.kind == LITRYN_QUANTITY_LENGTH &&
                      rational_is(view.quantity.as.length.absolute, 3, 1, false));
            else if (which >= 4)
                CHECK(view.quantity_outcome ==
                      (which == 4 ? LITRYN_QUANTITY_DIVIDE_BY_ZERO : LITRYN_QUANTITY_OVERFLOW));
            else
                CHECK(view.diagnostic_length != 0);
            litryn_luajit_destroy(r);
            CHECK(state.live_count == 0 && !state.metadata_error);
        }
        char bytes[256];
        CHECK(litryn_source_copy(f.source, q.revision, 0, q.source_length, bytes) == LITRYN_OK);
        CHECK(memcmp(bytes, sources[which], q.source_length) == 0);
        printf("LuaJIT allocation sweep case=%zu attempts=%zu retry=complete\n", which, attempts);
        destroy(&f);
    }
    puts("PASS: LuaJIT allocator failure/retry and output/source atomicity");
    return true;
}

static bool locality(void)
{
    const size_t owners[] = {0, 100, 1000};
    const char *payload = "local total=0 for i=1,10 do total=total+i end return total";
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        litryn_luajit_work control = {0};
        for (size_t run = 0; run < 3; ++run)
        {
            char text[16000];
            size_t length = 0;
            for (size_t i = 0; i < owners[run]; ++i)
            {
                memcpy(text + length, "Other.\n\n", 8);
                length += 8;
            }
            int n = snprintf(text + length, sizeof(text) - length, "\\lua{%s}", payload);
            CHECK(n > 0 && (size_t)n < sizeof(text) - length);
            length += (size_t)n;
            fixture f;
            CHECK(create(&f, text, length, mode));
            litryn_luajit_request q = request_for(&f);
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
            CHECK(v.number == 55 && v.work.source_bytes == strlen(payload));
            if (run == 0)
                control = v.work;
            CHECK(v.work.source_bytes == control.source_bytes &&
                  v.work.adapter_allocations == control.adapter_allocations &&
                  v.work.adapter_bytes == control.adapter_bytes &&
                  v.work.vm_allocations == control.vm_allocations &&
                  v.work.vm_peak_bytes == control.vm_peak_bytes &&
                  v.work.hook_polls == control.hook_polls);
            printf("LuaJIT locality reusable=%u owners=%zu source=%zu VM_allocations=%zu "
                   "VM_peak=%zu adapter_allocations=%zu adapter_bytes=%zu hooks=%llu\n",
                   mode, owners[run], v.work.source_bytes, v.work.vm_allocations,
                   v.work.vm_peak_bytes, v.work.adapter_allocations, v.work.adapter_bytes,
                   (unsigned long long)v.work.hook_polls);
            litryn_luajit_destroy(r);
            destroy(&f);
        }
    }
    for (size_t count = 1; count <= 100; count *= 10)
    {
        char text[256];
        int n = snprintf(text, sizeof(text), "\\lua{local v=0 for i=1,%zu do v=v+1 end return v}",
                         count);
        CHECK(n > 0);
        fixture f;
        CHECK(create(&f, text, (size_t)n, 2));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        CHECK(v.number == (double)count);
        printf("LuaJIT execution iterations=%zu source=%zu hooks=%llu\n", count,
               v.work.source_bytes, (unsigned long long)v.work.hook_polls);
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    puts("PASS: LuaJIT selected-source and executed-work locality");
    return true;
}

static bool payload_work(void)
{
    const size_t levels[] = {0, 32, 1024};
    for (size_t run = 0; run < 3; ++run)
    {
        const size_t level = levels[run];
        char text[5000];
        size_t n = 0;
        memcpy(text, "\\lua{--[", 8);
        n = 8;
        memset(text + n, '=', level);
        n += level;
        text[n++] = '[';
        /* A too-long near closer remains opaque, including its brace. */
        text[n++] = ']';
        memset(text + n, '=', level + 1);
        n += level + 1;
        memcpy(text + n, "] } ", 4);
        n += 4;
        text[n++] = ']';
        memset(text + n, '=', level);
        n += level;
        static const char tail[] = "]return 42}\n\nFollowing.";
        memcpy(text + n, tail, sizeof(tail) - 1);
        n += sizeof(tail) - 1;
        for (unsigned mode = 0; mode < 3; ++mode)
        {
            fixture f;
            CHECK(create(&f, text, n, mode));
            litryn_luajit_request q = request_for(&f);
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
            CHECK(v.number == 42 && v.payload.start == 5 && v.payload.length == 21 + 3 * level);
            CHECK(v.work.source_bytes == v.payload.length && v.work.hook_polls == 2);
            printf("LuaJIT payload level=%zu storage=%u copied=%zu hooks=%llu\n", level, mode,
                   v.work.source_bytes, (unsigned long long)v.work.hook_polls);
            litryn_luajit_destroy(r);
            destroy(&f);
        }
    }
    puts("PASS: LuaJIT payload/fragmentation work and long-level near closers");
    return true;
}

static bool source_history(void)
{
    const char *texts[] = {
        "\\lua{return 42}\n\nFollowing.",
        "\\lua{# }\nreturn 55}\n\nFollowing.",
        "\\lua{\xef\xbb\xbf# }\r\nreturn 42}\n\nFollowing.",
        "\\lua{return [=[ } ]=]}\n\nFollowing.",
        "\\lua{return [=[ } ]==]}\n\nFollowing.",
        "\\lua{return 55}\n\nFollowing.",
        "\\lua{return (2*mm)}\n\nFollowing.",
        "\\lua{local x=...;return x}\n\nFollowing.",
        "\\lua{local body=...;return doc.strong({body=body})}\n\nBefore.",
        "\\lua{local body=...;return doc.strong({body=body})}\n\nBefore.\n\nAfter."};
    fixture f;
    CHECK(create(&f, texts[0], strlen(texts[0]), 2));
    const litryn_allocator a = litryn_allocator_system();
    litryn_authored_result *initialized = NULL;
    litryn_authored_sidecar *sidecar = NULL;
    CHECK(litryn_authored_update_initialize(a, f.source, f.syntax, source_id, &initialized,
                                            &sidecar, NULL) == LITRYN_OK);
    litryn_authored_result_destroy(f.authored);
    f.authored = initialized;
    for (size_t i = 1; i < sizeof(texts) / sizeof(texts[0]); ++i)
    {
        const size_t old_length = strlen(texts[i - 1]);
        const size_t new_length = strlen(texts[i]);
        size_t prefix = 0;
        size_t suffix = 0;
        while (prefix < old_length && prefix < new_length &&
               texts[i - 1][prefix] == texts[i][prefix])
            ++prefix;
        while (suffix < old_length - prefix && suffix < new_length - prefix &&
               texts[i - 1][old_length - suffix - 1] == texts[i][new_length - suffix - 1])
            ++suffix;
        const litryn_u64 rev = litryn_source_revision(f.source);
        const litryn_source_edit edit = {prefix, old_length - prefix - suffix, texts[i] + prefix,
                                         new_length - prefix - suffix};
        const litryn_text_change change = {prefix, edit.delete_length, edit.insert_length};
        const litryn_text_transition transition = {rev,        rev + 1, old_length,
                                                   new_length, &change, 1};
        litryn_syntax_evidence *evidence = NULL;
        CHECK(litryn_source_apply(f.source, rev, &edit, 1) == LITRYN_OK);
        CHECK(litryn_token_stream_update(f.tokens, f.source, &transition) == LITRYN_OK);
        CHECK(litryn_syntax_tree_update_evidenced(f.syntax, f.source, f.tokens, &transition,
                                                  &evidence) == LITRYN_OK);
        litryn_authored_result *next = NULL;
        litryn_authored_sidecar *next_sidecar = NULL;
        CHECK(litryn_authored_update(f.authored, sidecar, f.source, f.syntax, source_id,
                                     &transition, evidence, &next, &next_sidecar,
                                     NULL) == LITRYN_OK);
        litryn_syntax_evidence_destroy(evidence);
        litryn_authored_sidecar_destroy(sidecar);
        litryn_authored_result_destroy(f.authored);
        f.authored = next;
        sidecar = next_sidecar;
        CHECK(find_site(f.authored, litryn_authored_result_root(f.authored), &f.site));
        CHECK(litryn_source_compact(f.source, rev + 1) == LITRYN_OK);
        litryn_token_stream *tokens = NULL;
        litryn_syntax_tree *syntax = NULL;
        litryn_authored_result *full = NULL;
        CHECK(litryn_token_stream_create(a, &tokens) == LITRYN_OK);
        CHECK(litryn_syntax_tree_create(a, &syntax) == LITRYN_OK);
        CHECK(litryn_token_stream_lex(tokens, f.source, rev + 1) == LITRYN_OK);
        CHECK(litryn_syntax_tree_parse(syntax, f.source, tokens, rev + 1) == LITRYN_OK);
        CHECK(litryn_authored_lower_full(a, f.source, syntax, source_id, &full) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_result_equal(f.authored, full, &equal) == LITRYN_OK && equal);
        litryn_luajit_request q = request_for(&f);
        const litryn_luajit_input input = {
            .kind = LITRYN_LUAJIT_INPUT_QUANTITY,
            .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH,
                            .as.length = {{10, 127, false}, {0, 1, false}}},
            .identity = 44,
            .version = 2};
        if (i == 7)
        {
            q.inputs = &input;
            q.input_count = 1;
        }
        litryn_luajit_input body_input = {0};
        if (i >= 8)
        {
            litryn_authored_handle content;
            CHECK(litryn_authored_result_root_content(f.authored, &content) == LITRYN_OK);
            body_input =
                (litryn_luajit_input){.kind = LITRYN_LUAJIT_INPUT_CONTENT,
                                      .identity = 55,
                                      .version = rev + 1,
                                      .as.content = {.source = f.source,
                                                     .authored = f.authored,
                                                     .reference = {.source_id = source_id,
                                                                   .revision = rev + 1,
                                                                   .source_length = new_length,
                                                                   .content = content}}};
            q.inputs = &body_input;
            q.input_count = 1;
        }
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q,
                      i == 4  ? LITRYN_LUAJIT_INVALID_SITE
                      : i < 3 ? LITRYN_LUAJIT_COMPILE_ERROR
                              : LITRYN_LUAJIT_EVALUATED,
                      &r, &v));
        if (i == 3)
            CHECK(v.kind == LITRYN_LUAJIT_BYTES && v.byte_length == 3 &&
                  memcmp(v.bytes, " } ", 3) == 0);
        else if (i >= 8)
        {
            CHECK(v.kind == LITRYN_LUAJIT_CONTENT && v.dependency_count == 1 &&
                  v.dependencies[0].as.content.content.index ==
                      body_input.as.content.reference.content.index &&
                  v.dependencies[0].as.content.revision == rev + 1);
            litryn_content_node node;
            CHECK(litryn_content_inspect(v.content, litryn_content_root(v.content), &node) ==
                      LITRYN_OK &&
                  node.kind == LITRYN_CONTENT_STRONG &&
                  node.generator.payload.start == v.payload.start);
        }
        else if (i >= 6)
        {
            CHECK(v.kind == LITRYN_LUAJIT_QUANTITY && v.quantity.kind == LITRYN_QUANTITY_LENGTH &&
                  v.quantity.as.length.absolute.numerator == 10 &&
                  v.quantity.as.length.absolute.denominator == 127);
        }
        else if (i == 5)
            CHECK(v.kind == LITRYN_LUAJIT_NUMBER && v.number == 55);
        else if (i < 3)
            CHECK(v.diagnostic_length != 0 && v.content == NULL);
        litryn_luajit_request fresh = q;
        fresh.authored = full;
        litryn_luajit_input fresh_input = body_input;
        if (i >= 8)
        {
            /* A foreign snapshot descriptor cannot be silently relabeled. */
            litryn_luajit_result *sentinel = (litryn_luajit_result *)(uintptr_t)1;
            CHECK(litryn_luajit_run(a, &fresh, &sentinel) == LITRYN_ERROR_INVALID_ARGUMENT &&
                  sentinel == (litryn_luajit_result *)(uintptr_t)1);
            fresh_input.as.content.authored = full;
            CHECK(litryn_authored_result_root_content(
                      full, &fresh_input.as.content.reference.content) == LITRYN_OK);
            fresh.inputs = &fresh_input;
        }
        CHECK(find_site(full, litryn_authored_result_root(full), &fresh.site));
        litryn_luajit_result *fresh_result = NULL;
        litryn_luajit_view fresh_view;
        CHECK(execute(&fresh, v.outcome, &fresh_result, &fresh_view));
        CHECK(fresh_view.kind == v.kind && fresh_view.number == v.number &&
              fresh_view.byte_length == v.byte_length);
        if (v.kind == LITRYN_LUAJIT_QUANTITY)
            CHECK(litryn_quantity_equal(v.quantity, fresh_view.quantity, &equal) == LITRYN_OK &&
                  equal);
        if (v.kind == LITRYN_LUAJIT_CONTENT)
        {
            litryn_content_node a_node;
            litryn_content_node b_node;
            litryn_content_handle a_child;
            litryn_content_handle b_child;
            CHECK(litryn_content_child(v.content, litryn_content_root(v.content), 0, &a_child) ==
                  LITRYN_OK);
            CHECK(litryn_content_child(fresh_view.content, litryn_content_root(fresh_view.content),
                                       0, &b_child) == LITRYN_OK);
            CHECK(litryn_content_inspect(v.content, a_child, &a_node) == LITRYN_OK &&
                  litryn_content_inspect(fresh_view.content, b_child, &b_node) == LITRYN_OK);
            CHECK(a_node.kind == LITRYN_CONTENT_AUTHORED &&
                  b_node.kind == LITRYN_CONTENT_AUTHORED &&
                  a_node.reference.revision == b_node.reference.revision &&
                  a_node.reference.source_length == b_node.reference.source_length &&
                  b_node.reference.content.index == fresh_input.as.content.reference.content.index);
        }
        if (v.byte_length != 0)
            CHECK(memcmp(v.bytes, fresh_view.bytes, v.byte_length) == 0);
        litryn_luajit_destroy(fresh_result);
        litryn_luajit_destroy(r);
        litryn_authored_result_destroy(full);
        litryn_syntax_tree_destroy(syntax);
        litryn_token_stream_destroy(tokens);
    }
    litryn_authored_sidecar_destroy(sidecar);
    destroy(&f);
    puts("PASS: LuaJIT source histories, authored updates, fresh reconstruction and compaction");
    return true;
}

static bool quantity_exports(void)
{
    const struct
    {
        const char *expression;
        litryn_quantity_kind kind;
        litryn_u64 numerator, denominator, em_n, em_d, ratio_n, ratio_d;
        bool negative;
    } cases[] = {
        {"80*mm / 2 + 2*mm", LITRYN_QUANTITY_LENGTH, 210, 127, 0, 1, 0, 1, false},
        {"6*pt + em/2", LITRYN_QUANTITY_LENGTH, 1, 12, 1, 2, 0, 1, false},
        /* A percentage times a length is a length (LANGUAGE §12). */
        {"doc.percent(25) * (2*inch)", LITRYN_QUANTITY_LENGTH, 1, 2, 0, 1, 0, 1, false},
        /* A Lua number meeting a length is the nearest decimal with nine fractional digits
         * (LANGUAGE §12); in inches the length's coefficient is that decimal. */
        {"0.1*inch", LITRYN_QUANTITY_LENGTH, 1, 10, 0, 1, 0, 1, false},
        {"1/3*inch", LITRYN_QUANTITY_LENGTH, 333333333, 1000000000, 0, 1, 0, 1, false},
        {"(180 - 10) / 3 * mm", LITRYN_QUANTITY_LENGTH, 56666666667ULL, 25400000000ULL, 0, 1, 0, 1,
         false},
        {"inch/10", LITRYN_QUANTITY_LENGTH, 1, 10, 0, 1, 0, 1, false},
        {"inch/-10", LITRYN_QUANTITY_LENGTH, 1, 10, 0, 1, 0, 1, true},
        {"-inch/-10", LITRYN_QUANTITY_LENGTH, 1, 10, 0, 1, 0, 1, false},
        {"-2.5*inch", LITRYN_QUANTITY_LENGTH, 5, 2, 0, 1, 0, 1, true},
        {"0*inch", LITRYN_QUANTITY_LENGTH, 0, 1, 0, 1, 0, 1, false},
        {"-(2^-63)*inch", LITRYN_QUANTITY_LENGTH, 0, 1, 0, 1, 0, 1, false},
        {"-0*inch", LITRYN_QUANTITY_LENGTH, 0, 1, 0, 1, 0, 1, false},
        {"(2^-63)*inch", LITRYN_QUANTITY_LENGTH, 0, 1, 0, 1, 0, 1, false},
        {"12345678901.5*inch", LITRYN_QUANTITY_LENGTH, 24691357803ULL, 2, 0, 1, 0, 1, false},
        /* Ties go to the even ninth digit: 976562.5 and 2929687.5 billionths. */
        {"2^-10*inch", LITRYN_QUANTITY_LENGTH, 488281, 500000000, 0, 1, 0, 1, false},
        {"-3*2^-10*inch", LITRYN_QUANTITY_LENGTH, 366211, 125000000, 0, 1, 0, 1, true},
        {"0.9999999996*inch", LITRYN_QUANTITY_LENGTH, 1, 1, 0, 1, 0, 1, false},
        {"18446744073709549568*inch", LITRYN_QUANTITY_LENGTH, UINT64_MAX - 2047, 1, 0, 1, 0, 1,
         false},
        {"9007199254740991*inch + 2*inch", LITRYN_QUANTITY_LENGTH, 9007199254740993ULL, 1, 0, 1, 0,
         1, false},
        {"9007199254740993*inch", LITRYN_QUANTITY_LENGTH, 9007199254740992ULL, 1, 0, 1, 0, 1,
         false},
        {"inch*7/3", LITRYN_QUANTITY_LENGTH, 7, 3, 0, 1, 0, 1, false},
        {"inch/10 + inch/10 + inch/10", LITRYN_QUANTITY_LENGTH, 3, 10, 0, 1, 0, 1, false},
        {"2.5*mm", LITRYN_QUANTITY_LENGTH, 25, 254, 0, 1, 0, 1, false},
        {"mm/10", LITRYN_QUANTITY_LENGTH, 1, 254, 0, 1, 0, 1, false},
        {"pc", LITRYN_QUANTITY_LENGTH, 1, 6, 0, 1, 0, 1, false},
        {"inch", LITRYN_QUANTITY_LENGTH, 1, 1, 0, 1, 0, 1, false},
        {"cm", LITRYN_QUANTITY_LENGTH, 50, 127, 0, 1, 0, 1, false},
        {"doc.percent(75)", LITRYN_QUANTITY_RATIO, 3, 4, 0, 1, 0, 1, false},
        {"doc.percent(25)", LITRYN_QUANTITY_RATIO, 1, 4, 0, 1, 0, 1, false},
        {"2*inch - 3*inch", LITRYN_QUANTITY_LENGTH, 1, 1, 0, 1, 0, 1, true},
        {"inch*2/4", LITRYN_QUANTITY_LENGTH, 1, 2, 0, 1, 0, 1, false},
        {"2*(6*pt)", LITRYN_QUANTITY_LENGTH, 1, 6, 0, 1, 0, 1, false},
        {"-(6*pt)", LITRYN_QUANTITY_LENGTH, 1, 12, 0, 1, 0, 1, true},
        {"6*pt + (doc.percent(100) - doc.percent(100)) * pt", LITRYN_QUANTITY_LENGTH, 1, 12, 0, 1,
         0, 1, false},
    };

    for (unsigned mode = 0; mode < 3; ++mode)
    {
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            char text[512];
            int n = snprintf(text, sizeof(text), "\\lua{return %s}", cases[i].expression);
            CHECK(n > 0 && (size_t)n < sizeof(text));
            fixture f;
            CHECK(create(&f, text, (size_t)n, mode));
            litryn_luajit_request q = request_for(&f);
            CHECK(litryn_source_compact(f.source, q.revision) == LITRYN_OK);
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
            CHECK(v.kind == LITRYN_LUAJIT_QUANTITY && v.quantity.kind == cases[i].kind);
            litryn_quantity_rational primary = v.quantity.as.scalar;
            if (v.quantity.kind == LITRYN_QUANTITY_LENGTH)
                primary = v.quantity.as.length.absolute;
            CHECK(
                rational_is(primary, cases[i].numerator, cases[i].denominator, cases[i].negative));
            if (v.quantity.kind == LITRYN_QUANTITY_LENGTH)
                CHECK(rational_is(v.quantity.as.length.em, cases[i].em_n, cases[i].em_d, false));
            if (i == 1)
            {
                litryn_quantity_length materialized;
                litryn_quantity_outcome outcome;
                const litryn_quantity_length basis = {{1, 6, false}, {0, 1, false}};
                CHECK(litryn_quantity_resolve_em(v.quantity.as.length, basis, &outcome,
                                                 &materialized) == LITRYN_OK);
                CHECK(outcome == LITRYN_QUANTITY_EVALUATED &&
                      rational_is(materialized.absolute, 1, 6, false) &&
                      rational_is(materialized.em, 0, 1, false));
            }
            destroy(&f);
            CHECK(litryn_quantity_is_valid(v.quantity));
            litryn_luajit_destroy(r);
        }
        printf("PASS: Lua native exact exports mode=%u cases=%zu\n", mode,
               sizeof(cases) / sizeof(cases[0]));
    }
    return true;
}

static bool authored_quantity_peers(void)
{
    /* 0.000000000000000000254cm is exactly 1e-19in: doc.decimal reads digits past the nine a Lua
     * number keeps. A dimensionless result is a Lua number in Lua, so every peer here has a unit.
     */
    const char *native[] = {"80mm/2 + 2mm",
                            "6pt + 0.5em",
                            "70%*1cm",
                            "0.1in",
                            "0.1pt",
                            "0.1mm",
                            "0.000000000000000000254cm",
                            "0.5em",
                            "12.5%",
                            "1in/3",
                            "0.1in + 0.2cm"};
    const char *lua[] = {"80*mm/2+2*mm",
                         "6*pt+em/2",
                         "doc.percent(70)*cm",
                         "doc.decimal(\"0.1\",\"in\")",
                         "0.1*pt",
                         "mm/10",
                         "doc.decimal(\"0.000000000000000000254\",\"cm\")",
                         "doc.decimal(\"0.5\",\"em\")",
                         "doc.percent(12.5)",
                         "inch/3",
                         "0.1*inch+0.2*cm"};
    for (size_t i = 0; i < sizeof(native) / sizeof(native[0]); ++i)
    {
        char text[256];
        int n = snprintf(text, sizeof(text), "\\measure(value: %s)\n\n\\lua{return %s}", native[i],
                         lua[i]);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 0));
        bool found = false;
        for (litryn_authored_handle node = litryn_authored_handle_null();
             litryn_authored_result_next_node(f.authored, &node);)
        {
            litryn_authored_node_info info;
            CHECK(litryn_authored_result_node(f.authored, node, &info) == LITRYN_OK);
            if (info.kind != LITRYN_AUTHORED_BINDING)
                continue;
            litryn_authored_entry entry;
            CHECK(litryn_authored_result_entry(f.authored, node, 0, &entry) == LITRYN_OK &&
                  entry.kind == LITRYN_AUTHORED_ENTRY_VALUE);
            litryn_quantity_evaluation evaluated;
            CHECK(litryn_quantity_evaluate(litryn_allocator_system(), f.source, source_id,
                                           f.authored, entry.target, NULL,
                                           &evaluated) == LITRYN_OK);
            CHECK(evaluated.outcome == LITRYN_QUANTITY_EVALUATED);
            litryn_luajit_request q = request_for(&f);
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
            bool equal = false;
            CHECK(v.kind == LITRYN_LUAJIT_QUANTITY &&
                  litryn_quantity_equal(v.quantity, evaluated.value, &equal) == LITRYN_OK && equal);
            CHECK(!litryn_authored_handle_equal(v.site, evaluated.expression));
            litryn_luajit_destroy(r);
            found = true;
            break;
        }
        CHECK(found);
        destroy(&f);
    }
    puts("PASS: authored/native/Lua quantity peers retain distinct computation origins");
    return true;
}

static bool quantity_comparisons(void)
{
    const char *cases[] = {
        "return cm==10*mm and inch==72*pt and pc==12*pt and 3*mm==mm*3",
        "return 0.1*inch==inch/10 and 1/3*inch~=inch/3 and 2^-64*inch==0*inch",
        /* Binary rounding never reaches a length: 0.1 + 0.2 is not 0.3 in Lua. */
        "return 0.1+0.2~=0.3 and (0.1+0.2)*inch==0.3*inch",
        "return doc.decimal('0.1','in')==inch/10 and doc.decimal('0.1','in')==0.1*inch",
        "return doc.decimal('0.100','in')==doc.decimal('0.1000','in') and "
        "doc.decimal('+1','in')==inch",
        "return doc.decimal('0','in')==0*inch and doc.decimal('0.000000','%')==doc.percent(0)",
        "return doc.decimal('0.1','in')+doc.decimal('0.2','in')==doc.decimal('0.3','in')",
        /* A dimensionless result is a Lua number, so it compares with one. */
        "return (6*pt)/(3*pt)==2 and (1*mm)/(4*mm)==0.25 and (1*mm)/(4*mm)<1",
        "return 0~=doc.percent(0)",
        "return (1*pt)<(2*pt) and (2*pt)>(1*pt) and (2*pt)>=(2*pt) and (1*pt)<=(2*pt)",
        "local a=2*pt local b=2*pt local t={[a]=true} return a==b and t[b]==nil and t[a]",
        "local a=2*mm local b=a b=b*3 return a==2*mm and b==6*mm",
        "return doc.kind(1*mm)=='length' and doc.kind(doc.percent(1))=='percentage' and "
        "doc.kind(doc.percent(50)*mm)=='length'",
        "return doc.kind(doc.deg(90))=='angle' and doc.deg(45)*2==doc.deg(90) and "
        "doc.deg(30)<doc.deg(31) and -doc.deg(5)==doc.deg(-5)",
        "local p=doc.percent doc={} return p(2)==p(2)",
        "local a=10*pt local b=a b=b+2*pt b=b*3 b=b/6 b=b-pt return a==10*pt and b==5*pt",
        "local a=80*mm local t={a} t[1]=t[1]/2 t[1]=t[1]+2*mm return a==80*mm and t[1]==42*mm",
        "return doc['in']==nil and doc.outline==nil and "
        "doc.require==nil",
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char text[512];
        int n = snprintf(text, sizeof(text), "\\lua{%s}", cases[i]);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 0));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        CHECK(v.kind == LITRYN_LUAJIT_BOOLEAN && v.boolean);
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    puts("PASS: Lua quantity comparison, immutable aliases, namespace and key identity");
    return true;
}

static bool quantity_errors(void)
{
    const struct
    {
        const char *expression;
        litryn_quantity_outcome error;
    } cases[] = {
        {"doc.decimal()", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1','pt','x')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal(' 1','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1 ','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('.5','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1.','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1e','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1e3','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1e+','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('--1','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('0x10','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1,5','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1pt','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1\\0002','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('nan','in')", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.decimal('1','px')", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"doc.decimal('1','')", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"doc.decimal('1','inch')", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"doc.decimal('1','PT')", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"doc.decimal('1','pt\\000')", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"doc.decimal('1','vmin')", LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED},
        {"doc.decimal('"
         "10000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "0000000000000000000000000000000000','in')",
         LITRYN_QUANTITY_OVERFLOW},
        {"doc.decimal('0."
         "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
         "000000000000000000000000000000001','in')",
         LITRYN_QUANTITY_OVERFLOW},
        {"doc.decimal('1','bp')", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"doc.decimal('1','texpt')", LITRYN_QUANTITY_UNKNOWN_UNIT},
        {"doc.decimal('18446744073709551616','in')", LITRYN_QUANTITY_OVERFLOW},
        {"doc.decimal('1234567890123456789012345678901234567890123456789012345678901234567890."
         "123','in')",
         LITRYN_QUANTITY_OVERFLOW},
        {"doc.decimal(0.1,'in')", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.decimal(nil,'in')", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.decimal({},'in')", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.decimal(true,'in')", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.decimal('1',1)", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.decimal('1',nil)", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.decimal('1',pt)", LITRYN_QUANTITY_TYPE_ERROR},
        {"(2^65)*inch", LITRYN_QUANTITY_OVERFLOW},
        {"-(2^70)*inch", LITRYN_QUANTITY_OVERFLOW},
        {"(2^64)*inch", LITRYN_QUANTITY_OVERFLOW},
        {"(2^64)*pt", LITRYN_QUANTITY_OVERFLOW},
        {"(2^65)*mm", LITRYN_QUANTITY_OVERFLOW},
        {"(0/0)*inch", LITRYN_QUANTITY_INVALID_VALUE},
        {"(1/0)*inch", LITRYN_QUANTITY_INVALID_VALUE},
        {"(-1/0)*inch", LITRYN_QUANTITY_INVALID_VALUE},
        {"inch/(1/0)", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.percent()", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.percent(1,2)", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.percent('1')", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.percent(pt)", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.percent(0/0)", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.deg('90')", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.deg(1/0)", LITRYN_QUANTITY_INVALID_VALUE},
        {"doc.deg(1)+1*mm", LITRYN_QUANTITY_TYPE_ERROR},
        {"true*inch", LITRYN_QUANTITY_TYPE_ERROR},
        {"inch+nil", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.kind(1)", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.kind('x')", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.kind(doc)", LITRYN_QUANTITY_TYPE_ERROR},
        {"({})*inch", LITRYN_QUANTITY_TYPE_ERROR},
        {"pt*pt", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.percent(1)*doc.percent(2)", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.percent(1)/doc.percent(2)", LITRYN_QUANTITY_TYPE_ERROR},
        {"1/(2*pt)", LITRYN_QUANTITY_TYPE_ERROR},
        {"(pt+doc.percent(1))/(2*pt+doc.percent(2))", LITRYN_QUANTITY_TYPE_ERROR},
        {"pt/em", LITRYN_QUANTITY_CONTEXT_REQUIRED},
        {"pt<em", LITRYN_QUANTITY_CONTEXT_REQUIRED},
        {"doc.percent(1)<pt", LITRYN_QUANTITY_TYPE_ERROR},
        {"doc.percent(70)-cm", LITRYN_QUANTITY_TYPE_ERROR},
        {"pt/0", LITRYN_QUANTITY_DIVIDE_BY_ZERO},
        {"pt/(0*pt)", LITRYN_QUANTITY_DIVIDE_BY_ZERO},
        {"(2^63)*inch*2", LITRYN_QUANTITY_OVERFLOW},
        {"inch+(2^65)*inch", LITRYN_QUANTITY_OVERFLOW},
        {"inch+'1'", LITRYN_QUANTITY_TYPE_ERROR},
        {"inch+doc", LITRYN_QUANTITY_TYPE_ERROR},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char text[512];
        int n = snprintf(text, sizeof(text), "\\lua{return %s}", cases[i].expression);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 1));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_NATIVE_ERROR, &r, &v));
        CHECK(v.quantity_outcome == cases[i].error && v.operation != LITRYN_LUAJIT_OP_NONE);
        litryn_luajit_destroy(r);
        q.mode = LITRYN_LUAJIT_COMPILE;
        CHECK(execute(&q, LITRYN_LUAJIT_COMPILED, &r, &v));
        CHECK(v.work.native_operations == 0 && v.work.namespace_lookups == 0 &&
              v.work.native_bindings == 0);
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    /* doc.percent is the one quantity constructor: it takes one Lua number. */
    const char *arguments[] = {"'2'", "pt", "true", "nil", "", "1,2"};
    for (size_t j = 0; j < 6; ++j)
    {
        char text[128];
        int n = snprintf(text, sizeof(text), "\\lua{return doc.percent(%s)}", arguments[j]);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 0));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_NATIVE_ERROR, &r, &v));
        CHECK(v.quantity_outcome ==
              (j < 4 ? LITRYN_QUANTITY_TYPE_ERROR : LITRYN_QUANTITY_INVALID_VALUE));
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    /* Refusals name the expected form without replacing the structured cause. */
    {
        const char *text = "\\lua{return doc.decimal('1pt')}";
        fixture f;
        CHECK(create(&f, text, strlen(text), 0));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_NATIVE_ERROR, &r, &v));
        CHECK(v.quantity_outcome == LITRYN_QUANTITY_INVALID_VALUE &&
              v.operation == LITRYN_LUAJIT_OP_DECIMAL && v.diagnostic_length > 11 &&
              memcmp(v.diagnostic, "doc.decimal", 11) == 0);
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    /* A length never compares with a Lua number: Lua itself raises, as it does for any
     * userdata. */
    const char *runtime[] = {"return pt<2",
                             "return pt<=2",
                             "doc.percent=1 return 1",
                             "local q=pt q.x=2 return q",
                             "return pt%2",
                             "return pt^2",
                             "return #pt",
                             "return pt..'x'",
                             "local a=pt a=a%2 return a"};
    for (size_t i = 0; i < sizeof(runtime) / sizeof(runtime[0]); ++i)
    {
        char text[128];
        int n = snprintf(text, sizeof(text), "\\lua{%s}", runtime[i]);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 0));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_RUNTIME_ERROR, &r, &v));
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    puts("PASS: Lua native conversion/type/context/overflow errors and VM-only refusals");
    return true;
}

static bool quantity_inputs(void)
{
    const litryn_quantity_rational huge = {UINT64_MAX, UINT64_MAX - 1, true};
    const litryn_quantity_rational tiny = {1, UINT64_MAX, false};
    litryn_luajit_input inputs[4] = {
        {.kind = LITRYN_LUAJIT_INPUT_QUANTITY,
         .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = {tiny, huge}},
         .identity = 11,
         .version = 5},
        {.kind = LITRYN_LUAJIT_INPUT_QUANTITY,
         .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = {huge, tiny}},
         .identity = 12,
         .version = 6},
        {.kind = LITRYN_LUAJIT_INPUT_QUANTITY,
         .as.quantity = {.kind = LITRYN_QUANTITY_RATIO, .as.ratio = huge},
         .identity = 13,
         .version = 7},
        {.kind = LITRYN_LUAJIT_INPUT_QUANTITY,
         .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = {tiny, huge}},
         .identity = 14,
         .version = 8}};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < 4; ++i)
        {
            const char *text = "\\lua{local x=...;return x}";
            fixture f;
            CHECK(create(&f, text, strlen(text), mode));
            litryn_luajit_request q = request_for(&f);
            q.inputs = &inputs[i];
            q.input_count = 1;
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
            bool equal = false;
            CHECK(v.kind == LITRYN_LUAJIT_QUANTITY &&
                  litryn_quantity_equal(v.quantity, inputs[i].as.quantity, &equal) == LITRYN_OK &&
                  equal);
            CHECK(v.dependency_count == 1 &&
                  (const void *)v.dependencies != (const void *)q.inputs &&
                  v.dependencies[0].identity == 11 + i && v.dependencies[0].version == 5 + i);
            CHECK(v.work.inputs_marshaled == 1 && v.work.inputs_validated == 1 &&
                  v.work.native_operations == 0);
            destroy(&f);
            CHECK(litryn_quantity_equal(v.dependencies[0].as.quantity, inputs[i].as.quantity,
                                        &equal) == LITRYN_OK &&
                  equal);
            litryn_luajit_destroy(r);
        }
    const char *text = "\\lua{local width,gap=...;return width/2+gap}";
    fixture f;
    CHECK(create(&f, text, strlen(text), 2));
    litryn_luajit_input supplied[3] = {
        {.kind = LITRYN_LUAJIT_INPUT_QUANTITY,
         .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH,
                         .as.length = {{400, 127, false}, {0, 1, false}}},
         .identity = 101,
         .version = 1},
        {.kind = LITRYN_LUAJIT_INPUT_QUANTITY,
         .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH,
                         .as.length = {{10, 127, false}, {0, 1, false}}},
         .identity = 102,
         .version = 2},
        {.kind = LITRYN_LUAJIT_INPUT_QUANTITY,
         .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH,
                         .as.length = {{10, 127, false}, {0, 1, false}}},
         .identity = 103,
         .version = 3}};
    unsigned char input_bytes[sizeof(supplied)];
    memcpy(input_bytes, supplied, sizeof(supplied));
    litryn_luajit_request q = request_for(&f);
    q.inputs = supplied;
    q.input_count = 3;
    q.limits.input_count = 3;
    litryn_luajit_result *r = NULL;
    litryn_luajit_view v;
    CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
    CHECK(rational_is(v.quantity.as.length.absolute, 210, 127, false) && v.dependency_count == 3 &&
          v.dependencies[2].identity == 103);
    litryn_luajit_destroy(r);
    q.limits.input_count = 2;
    CHECK(execute(&q, LITRYN_LUAJIT_INPUT_LIMIT, &r, &v));
    CHECK(v.work.vm_allocations == 0);
    litryn_luajit_destroy(r);
    q.limits.input_count = 3;
    q.mode = LITRYN_LUAJIT_COMPILE;
    CHECK(execute(&q, LITRYN_LUAJIT_COMPILED, &r, &v));
    CHECK(v.dependency_count == 3 && v.work.inputs_marshaled == 0 && v.work.native_operations == 0);
    litryn_luajit_destroy(r);
    q.mode = LITRYN_LUAJIT_EVALUATE;
    q.limits.native_operations = 1;
    CHECK(execute(&q, LITRYN_LUAJIT_NATIVE_LIMIT, &r, &v));
    CHECK(v.work.native_operations == 1 && v.operation == LITRYN_LUAJIT_OP_ADD);
    litryn_luajit_destroy(r);
    q.limits.native_operations = 2;
    CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
    CHECK(v.work.native_operations == 2);
    CHECK(memcmp(input_bytes, supplied, sizeof(supplied)) == 0);
    litryn_luajit_result *prior = r;
    test_allocator_state failed = {.fail_on_attempt = 1};
    CHECK(litryn_luajit_run(test_allocator_make(&failed), &q, &r) == LITRYN_ERROR_OUT_OF_MEMORY &&
          r == prior);
    CHECK(failed.live_count == 0 && !failed.metadata_error);
    CHECK(litryn_luajit_get(prior, &v) == LITRYN_OK &&
          rational_is(v.quantity.as.length.absolute, 210, 127, false));
    memset(supplied, 0, sizeof(supplied));
    destroy(&f);
    CHECK(v.dependencies[2].identity == 103 &&
          rational_is(v.dependencies[2].as.quantity.as.length.absolute, 10, 127, false));
    litryn_luajit_destroy(r);
    text = "\\lua{return ...}";
    CHECK(create(&f, text, strlen(text), 0));
    q = request_for(&f);
    q.inputs = inputs;
    q.input_count = 1;
    litryn_luajit_result *sentinel = (litryn_luajit_result *)(uintptr_t)1;
    r = sentinel;
    inputs[0].as.quantity.as.scalar.denominator = 0;
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          r == sentinel);
    q.inputs = NULL;
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          r == sentinel);
    q.inputs = inputs;
    q.input_count = SIZE_MAX;
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          r == sentinel);
    q = request_for(&f);
    q.limits.native_operations = 0;
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          r == sentinel);
    q = request_for(&f);
    q.limits.input_count = 0;
    CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) == LITRYN_ERROR_INVALID_ARGUMENT &&
          r == sentinel);
    destroy(&f);
    const char *large_sources[] = {"\\lua{local x=...;return x+0*inch}",
                                   "\\lua{local x=...;return x/72}"};
    const litryn_luajit_input largest = {
        .kind = LITRYN_LUAJIT_INPUT_QUANTITY,
        .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH,
                        .as.length = {{.numerator = UINT64_MAX, .denominator = 1}, {0, 1, false}}},
        .identity = 55,
        .version = 66};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(create(&f, large_sources[i], strlen(large_sources[i]), 1));
        q = request_for(&f);
        q.inputs = &largest;
        q.input_count = 1;
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        CHECK(v.kind == LITRYN_LUAJIT_QUANTITY);
        if (i == 0)
            CHECK(v.quantity.kind == LITRYN_QUANTITY_LENGTH &&
                  rational_is(v.quantity.as.length.absolute, UINT64_MAX, 1, false));
        else
            CHECK(v.quantity.kind == LITRYN_QUANTITY_LENGTH &&
                  rational_is(v.quantity.as.length.absolute, UINT64_C(6148914691236517205), 24,
                              false));
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    puts("PASS: Lua native inputs, exact large coefficients, dependency lifetime and limits");
    return true;
}

static bool quantity_work(void)
{
    const size_t owners[] = {0, 100, 1000};
    const litryn_luajit_input input = {
        .kind = LITRYN_LUAJIT_INPUT_QUANTITY,
        .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH,
                        .as.length = {{1, 10, false}, {0, 1, false}}},
        .identity = 19,
        .version = 20};
    const char *payload = "local x=...;local v=0*inch;for i=1,10 do v=v+x end return v";
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        litryn_luajit_work control = {0};
        for (size_t i = 0; i < 3; ++i)
        {
            char text[16000];
            size_t at = 0;
            for (size_t j = 0; j < owners[i]; ++j)
            {
                memcpy(text + at, "Other.\n\n", 8);
                at += 8;
            }
            int n = snprintf(text + at, sizeof(text) - at, "\\lua{%s}", payload);
            CHECK(n > 0 && (size_t)n < sizeof(text) - at);
            fixture f;
            CHECK(create(&f, text, at + (size_t)n, mode));
            litryn_luajit_request q = request_for(&f);
            q.inputs = &input;
            q.input_count = 1;
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
            CHECK(v.kind == LITRYN_LUAJIT_QUANTITY &&
                  rational_is(v.quantity.as.length.absolute, 1, 1, false));
            CHECK(v.work.native_operations == 11 && v.work.inputs_marshaled == 1 &&
                  v.work.native_bindings == 63 && v.work.namespace_lookups == 0);
            if (i == 0)
                control = v.work;
            CHECK(v.work.source_bytes == control.source_bytes &&
                  v.work.vm_allocations == control.vm_allocations &&
                  v.work.vm_peak_bytes == control.vm_peak_bytes &&
                  v.work.adapter_bytes == control.adapter_bytes &&
                  v.work.adapter_allocations == control.adapter_allocations &&
                  v.work.hook_polls == control.hook_polls);
            printf("Native Lua locality reusable=%u owners=%zu source=%zu VM_allocations=%zu "
                   "VM_peak=%zu adapter_allocations=%zu adapter_bytes=%zu hooks=%llu native=%llu "
                   "inputs=%zu\n",
                   mode, owners[i], v.work.source_bytes, v.work.vm_allocations,
                   v.work.vm_peak_bytes, v.work.adapter_allocations, v.work.adapter_bytes,
                   (unsigned long long)v.work.hook_polls,
                   (unsigned long long)v.work.native_operations, v.work.inputs_marshaled);
            litryn_luajit_destroy(r);
            destroy(&f);
        }
    }
    for (size_t count = 1; count <= 10000; count *= 10)
    {
        char text[256];
        int n = snprintf(text, sizeof(text),
                         "\\lua{local x=0*inch for i=1,%zu do x=x+inch end return x}", count);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 0));
        litryn_luajit_request q = request_for(&f);
        q.limits.instructions = 1000000;
        q.limits.native_operations = count + 1;
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        CHECK(rational_is(v.quantity.as.length.absolute, count, 1, false) &&
              v.work.native_operations == count + 1);
        printf("Native Lua operations=%zu VM_allocations=%zu VM_peak=%zu hooks=%llu native=%llu\n",
               count, v.work.vm_allocations, v.work.vm_peak_bytes,
               (unsigned long long)v.work.hook_polls, (unsigned long long)v.work.native_operations);
        litryn_luajit_destroy(r);
        q.limits.native_operations = count;
        CHECK(execute(&q, LITRYN_LUAJIT_NATIVE_LIMIT, &r, &v));
        CHECK(v.work.native_operations == count);
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    const char *text = "\\lua{return ...}";
    fixture f;
    CHECK(create(&f, text, strlen(text), 0));
    litryn_luajit_input inputs[64];
    for (size_t i = 0; i < 64; ++i)
        inputs[i] = input;
    for (size_t count = 1; count <= 64; count *= 8)
    {
        litryn_luajit_request q = request_for(&f);
        q.inputs = inputs;
        q.input_count = count;
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(
            execute(&q, count == 1 ? LITRYN_LUAJIT_EVALUATED : LITRYN_LUAJIT_RESULT_ARITY, &r, &v));
        CHECK(v.work.inputs_marshaled == count && v.work.native_operations == 0 &&
              v.dependency_count == count);
        printf("Native Lua input count=%zu adapter_bytes=%zu VM_peak=%zu\n", count,
               v.work.adapter_bytes, v.work.vm_peak_bytes);
        litryn_luajit_destroy(r);
    }
    destroy(&f);
    const char *limited[] = {
        "\\lua{local t={} for i=1,100000 do t[i]=pt*i end return t[1]}",
        "\\lua{local function f() local x=pt; while true do x=x+pt end end return f()}"};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(create(&f, limited[i], strlen(limited[i]), 0));
        litryn_luajit_request q = request_for(&f);
        q.limits.native_operations = 1000000;
        if (i == 0)
        {
            q.limits.vm_bytes = 40960;
            q.limits.instructions = 1000000;
        }
        else
            q.limits.instructions = 100;
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(
            execute(&q, i == 0 ? LITRYN_LUAJIT_VM_LIMIT : LITRYN_LUAJIT_INSTRUCTION_LIMIT, &r, &v));
        CHECK(v.work.native_operations > 0 && v.work.vm_live_bytes == 0);
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    const char *unsupported[] = {"\\lua{return doc}", "\\lua{return {(1*mm)}}"};
    for (size_t i = 0; i < 2; ++i)
    {
        CHECK(create(&f, unsupported[i], strlen(unsupported[i]), 0));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_UNSUPPORTED_RESULT, &r, &v));
        litryn_luajit_destroy(r);
        destroy(&f);
    }

    const struct
    {
        const char *expression;
        litryn_luajit_operation operation;
        litryn_u64 limit;
    } quota_cases[] = {{"doc.kind((1*mm))", LITRYN_LUAJIT_OP_KIND, 1},
                       {"(1*mm) == (1*mm)", LITRYN_LUAJIT_OP_EQUAL, 2},
                       {"(1*mm) < (2*mm)", LITRYN_LUAJIT_OP_LESS, 2},
                       {"(1*mm) <= (2*mm)", LITRYN_LUAJIT_OP_LESS_EQUAL, 2},
                       {"doc.percent(1) + doc.percent(1)", LITRYN_LUAJIT_OP_PERCENT, 1}};

    for (size_t i = 0; i < sizeof(quota_cases) / sizeof(quota_cases[0]); ++i)
    {
        char source[128];
        int n = snprintf(source, sizeof(source), "\\lua{return %s}", quota_cases[i].expression);
        CHECK(n > 0 && create(&f, source, (size_t)n, 0));
        litryn_luajit_request q = request_for(&f);
        q.limits.native_operations = quota_cases[i].limit;
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_NATIVE_LIMIT, &r, &v));
        CHECK(v.operation == quota_cases[i].operation &&
              v.work.native_operations == quota_cases[i].limit);
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    puts("PASS: Lua native locality, independent input/operation costs, GC pressure and "
         "termination");
    return true;
}

static bool generated_content(void)
{
    const char *hello = "\\lua{return doc.content({doc.text('Hello, "
                        "'),doc.strong({body=doc.text('Litryn!')})})}";
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        CHECK(create(&f, hello, strlen(hello), mode));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        CHECK(v.kind == LITRYN_LUAJIT_CONTENT && v.content != NULL &&
              v.work.native_operations == 4);
        CHECK(v.work.content.nodes == 4 && v.work.content.finalized_nodes == 4 &&
              v.work.content.finalized_edges == 3 && v.work.content.finalized_bytes == 14);
        destroy(&f);
        CHECK(content_hello(v.content, true));
        litryn_content_node root;
        CHECK(litryn_content_inspect(v.content, litryn_content_root(v.content), &root) ==
                  LITRYN_OK &&
              root.generator.source_id.value == source_id.value &&
              root.generator.revision == q.revision &&
              root.generator.payload.start == v.payload.start &&
              root.generator.payload.length == v.payload.length);
        litryn_luajit_destroy(r);
        const char *style =
            "\\lua{local parts={doc.text('A'),doc.text('B')}; local body=doc.content(parts); "
            "parts[1]=doc.text('changed');local "
            "p={body=body,font_family='Tést',font_size=(6*pt)+(em*1/2),"
            "language='EN-gb',font_weight=400,italic=true}; local "
            "s=doc.format(p);p.body=doc.text('lost');p.font_weight=700;return s}";
        CHECK(create(&f, style, strlen(style), mode));
        q = request_for(&f);
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        CHECK(v.kind == LITRYN_LUAJIT_CONTENT && v.work.content.nodes == 6 &&
              v.work.content.finalized_nodes == 4);
        const litryn_content_handle h = litryn_content_root(v.content);
        CHECK(litryn_content_inspect(v.content, h, &root) == LITRYN_OK &&
              root.kind == LITRYN_CONTENT_STYLE && root.property_count == 5);
        unsigned seen = 0;
        for (size_t i = 0; i < 5; ++i)
        {
            litryn_content_property p;
            CHECK(litryn_content_property_at(v.content, h, i, &p) == LITRYN_OK);
            seen |= 1u << (unsigned)p.kind;
            if (p.kind == LITRYN_PRESENTATION_FAMILY)
                CHECK(p.as.text.length == 5 && memcmp(p.as.text.data, "Tést", 5) == 0);
            if (p.kind == LITRYN_PRESENTATION_LANGUAGE)
                CHECK(p.as.text.length == 5 && memcmp(p.as.text.data, "en-gb", 5) == 0);
            if (p.kind == LITRYN_PRESENTATION_SIZE)
                CHECK(rational_is(p.as.size.as.length.absolute, 1, 12, false) &&
                      rational_is(p.as.size.as.length.em, 1, 2, false));
            if (p.kind == LITRYN_PRESENTATION_STRONG)
                CHECK(p.as.choice == 400);
            if (p.kind == LITRYN_PRESENTATION_EMPHASIS)
                CHECK(p.as.choice == LITRYN_CONTENT_ITALIC);
        }
        CHECK(seen == 31);
        litryn_content_handle body;
        litryn_content_handle child;
        CHECK(litryn_content_child(v.content, h, 0, &body) == LITRYN_OK);
        CHECK(litryn_content_child(v.content, body, 0, &child) == LITRYN_OK &&
              content_text_is(v.content, child, "A", 1));
        CHECK(litryn_content_child(v.content, body, 1, &child) == LITRYN_OK &&
              content_text_is(v.content, child, "B", 1));
        litryn_luajit_destroy(r);
        destroy(&f);
        const char *literal =
            "\\lua{return doc.text('\\\\strong{literal} -- note\\r\\n\\t\" é 😀')}";
        const char *expected = "\\strong{literal} -- note\r\n\t\" é 😀";
        CHECK(create(&f, literal, strlen(literal), mode));
        q = request_for(&f);
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        CHECK(
            content_text_is(v.content, litryn_content_root(v.content), expected, strlen(expected)));
        litryn_luajit_destroy(r);
        destroy(&f);
        printf("PASS: Lua Content generated graph, literal text, immutable tables and Style "
               "mode=%u\n",
               mode);
    }
    /* A string item is its text node, built once: the same work as doc.text. */
    {
        const char *forms[] = {"\\lua{return doc.content({'ab', 'cd'})}",
                               "\\lua{return doc.content({doc.text('ab'), doc.text('cd')})}"};
        litryn_content_work work[2];
        for (size_t i = 0; i < 2; ++i)
        {
            fixture f;
            CHECK(create(&f, forms[i], strlen(forms[i]), 0));
            litryn_luajit_request q = request_for(&f);
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
            work[i] = v.work.content;
            litryn_luajit_destroy(r);
            destroy(&f);
        }
        CHECK(work[0].nodes == 3 && work[0].nodes == work[1].nodes &&
              work[0].edges == work[1].edges && work[0].text_bytes == work[1].text_bytes);
    }
    const char *codes[] = {"return doc.content({})", "return doc.text('')",
                           "return doc.emph({body=doc.strong({body=doc.content({})})})",
                           "return doc.kind(doc.text(''))=='content' and doc.kind(pt)=='length'"};
    for (size_t i = 0; i < 4; ++i)
    {
        char text[256];
        int n = snprintf(text, sizeof(text), "\\lua{%s}", codes[i]);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 0));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        if (i == 3)
            CHECK(v.kind == LITRYN_LUAJIT_BOOLEAN && v.boolean);
        else
        {
            litryn_content_node info;
            CHECK(v.kind == LITRYN_LUAJIT_CONTENT &&
                  litryn_content_inspect(v.content, litryn_content_root(v.content), &info) ==
                      LITRYN_OK);
            CHECK(info.kind == (i == 0   ? LITRYN_CONTENT_SEQUENCE
                                : i == 1 ? LITRYN_CONTENT_TEXT
                                         : LITRYN_CONTENT_EMPHASIS));
            if (i == 0)
                CHECK(info.child_count == 0);
        }
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    return true;
}

static bool content_errors(void)
{
    const struct
    {
        const char *code;
        litryn_content_outcome expected;
    } cases[] = {
        {"return doc.heading{level=7,body=doc.text('x')}", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.heading{level=(1/2),body=doc.text('x')}", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.heading{level=(1*pt),body=doc.text('x')}", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.heading{level=1}", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.text(12)", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.text('a','b')", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.text('\\0')", LITRYN_CONTENT_INVALID_TEXT},
        {"return doc.text('\\255')", LITRYN_CONTENT_INVALID_TEXT},
        {"return doc.text('\\237\\160\\128')", LITRYN_CONTENT_INVALID_TEXT},
        {"return doc.content(nil)", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.content({[2]=doc.text('x')})", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.content({[1000000000]=doc.text('x')})", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.content({[0]=doc.text('x')})", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.content({[-1]=doc.text('x')})", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.content({[1.5]=doc.text('x')})", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.content({[1]=doc.text('x'),extra=doc.text('y')})",
         LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.content({{doc.text('x')}})", LITRYN_CONTENT_INVALID_INPUT},
        {"local t={} t[1]=t return doc.content(t)", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.content({1})", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.strong({})", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.strong({body=1})", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.heading{level=0/0,body='x'}", LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.heading{level=1/0,body='x'}", LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.emph({body=doc})", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.format({body=doc.text(''),['font-size']=(12*pt)})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.strong({body=doc.text(''),font_weight=700})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),font_size=12})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),font_size='12pt'})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),font_size=12})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),strong=1})", LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),language='en--US'})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),language='1en'})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),font_family=''})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),font_family='a\\n'})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        /* A family list (LANGUAGE "Selection") holds at least one family, each a string. */
        {"return doc.format({body=doc.text(''),font_family={}})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),font_family={'Tinos',1}})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),font_family={'Tinos','a\\n'}})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        /* A colour is a record or a name (`color='rust'`, resolved at realization). */
        {"return doc.format({body=doc.text(''),color=true})", LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),caps=true})", LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),no_such=true})",
         LITRYN_CONTENT_UNSUPPORTED_PROPERTY},
        {"return doc.format({body=doc.text(''),[1]=true})", LITRYN_CONTENT_INVALID_INPUT},
        {"return doc.format({body=doc.text('')}, {})", LITRYN_CONTENT_INVALID_INPUT}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        char text[512];
        int n = snprintf(text, sizeof(text), "\\lua{%s}", cases[i].code);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 0));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_CONTENT_ERROR, &r, &v));
        if (v.content_outcome != cases[i].expected)
            fprintf(stderr, "content refusal %s: outcome %d\n", cases[i].code, v.content_outcome);
        CHECK(v.content == NULL && v.content_outcome == cases[i].expected &&
              v.diagnostic_length != 0);
        litryn_luajit_destroy(r);
        q.mode = LITRYN_LUAJIT_COMPILE;
        CHECK(execute(&q, LITRYN_LUAJIT_COMPILED, &r, &v) && v.work.content.nodes == 0 &&
              v.work.native_operations == 0);
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    const char *runtime[] = {"local x=doc.text('') x.body=1 return x", "doc.style=1 return 1",
                             "doc.text=nil return 1"};
    for (size_t i = 0; i < 3; ++i)
    {
        char text[128];
        int n = snprintf(text, sizeof(text), "\\lua{%s}", runtime[i]);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 0));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_RUNTIME_ERROR, &r, &v));
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    const char *unsupported[] = {"return doc", "return {doc.text('a')}"};
    for (size_t i = 0; i < 2; ++i)
    {
        char text[128];
        int n = snprintf(text, sizeof(text), "\\lua{%s}", unsupported[i]);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 0));
        litryn_luajit_request q = request_for(&f);
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_UNSUPPORTED_RESULT, &r, &v));
        litryn_luajit_destroy(r);
        destroy(&f);
    }
    printf("PASS: Lua Content invalid input/property/text cases=%zu, compile-only, readonly and "
           "exact exports\n",
           sizeof(cases) / sizeof(cases[0]));
    return true;
}

/* Test fixture traversal only; the adapter never walks reference descendants. */
static bool collect_contents(const litryn_authored_result *r, litryn_authored_handle h,
                             litryn_authored_handle *out, size_t *count)
{
    litryn_authored_node_info n;
    CHECK(litryn_authored_result_node(r, h, &n) == LITRYN_OK);
    if (n.kind == LITRYN_AUTHORED_CONTENT)
    {
        CHECK(*count < 32);
        out[(*count)++] = h;
    }
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        CHECK(litryn_authored_result_child(r, h, i, &child) == LITRYN_OK);
        CHECK(collect_contents(r, child, out, count));
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry entry;
        CHECK(litryn_authored_result_entry(r, h, i, &entry) == LITRYN_OK);
        CHECK(collect_contents(r, entry.target, out, count));
    }
    return true;
}

static litryn_luajit_input content_input(const fixture *f, litryn_authored_handle content)
{
    return (litryn_luajit_input){
        .kind = LITRYN_LUAJIT_INPUT_CONTENT,
        .identity = 101,
        .version = 9,
        .as.content = {.source = f->source,
                       .authored = f->authored,
                       .reference = {.source_id = source_id,
                                     .revision = litryn_source_revision(f->source),
                                     .source_length = litryn_source_length(f->source),
                                     .content = content}}};
}

static bool content_references(void)
{
    const char *sources[] = {
        "\\lua{local body=... return doc.strong({body=doc.content({doc.text('Important: "
        "'),body})})}\n\nFirst.\n\nSecond.",
        "\\lua{local a,b=... return doc.content({b,a,a})}\n\n\\pair{Named}{A "
        "\\strong{B.\n\nC.}\n-- [note]\n}{\\unknown{D} $x$ \\lua{return 99}}"};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t which = 0; which < 2; ++which)
        {
            fixture f;
            CHECK(create(&f, sources[which], strlen(sources[which]), mode));
            litryn_authored_handle handles[32];
            size_t count = 0;
            CHECK(collect_contents(f.authored, litryn_authored_result_root(f.authored), handles,
                                   &count));
            CHECK(count >= (which == 0 ? 1 : 4));
            litryn_luajit_input inputs[2] = {
                content_input(&f, handles[which == 0 ? 0 : 1]),
                content_input(&f, handles[which == 0 ? 0 : count - 1])};
            litryn_luajit_request q = request_for(&f);
            q.inputs = inputs;
            q.input_count = which == 0 ? 1 : 2;
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
            CHECK(v.kind == LITRYN_LUAJIT_CONTENT && v.work.content.references == q.input_count &&
                  v.dependency_count == q.input_count);
            litryn_content_handle seq = litryn_content_root(v.content);
            litryn_content_handle ref;
            if (which == 0)
            {
                CHECK(litryn_content_child(v.content, seq, 0, &seq) == LITRYN_OK);
                CHECK(litryn_content_child(v.content, seq, 0, &ref) == LITRYN_OK &&
                      content_text_is(v.content, ref, "Important: ", 11));
            }
            for (size_t j = 0; j < (which == 0 ? 1 : 3); ++j)
            {
                const size_t expected = which == 0 ? 0 : j == 0 ? 1 : 0;
                CHECK(litryn_content_child(v.content, seq, which == 0 ? 1 : j, &ref) == LITRYN_OK);
                litryn_content_node n;
                CHECK(litryn_content_inspect(v.content, ref, &n) == LITRYN_OK);
                CHECK(n.kind == LITRYN_CONTENT_AUTHORED && n.child_count == 0 &&
                      n.reference.input_ordinal == expected &&
                      n.reference.content.index ==
                          inputs[expected].as.content.reference.content.index &&
                      n.reference.source_id.value == source_id.value &&
                      n.reference.revision == q.revision && n.reference.identity == 101);
            }
            q.mode = LITRYN_LUAJIT_COMPILE;
            litryn_luajit_result *compiled = NULL;
            litryn_luajit_view cv;
            CHECK(execute(&q, LITRYN_LUAJIT_COMPILED, &compiled, &cv));
            CHECK(cv.dependency_count == q.input_count && cv.work.inputs_marshaled == 0 &&
                  cv.work.content.nodes == 0);
            litryn_luajit_destroy(compiled);
            q.mode = LITRYN_LUAJIT_EVALUATE;
            litryn_luajit_result *sentinel = (litryn_luajit_result *)(uintptr_t)1;
            inputs[0].as.content.reference.content = f.site;
            CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &sentinel) ==
                      LITRYN_ERROR_INVALID_ARGUMENT &&
                  sentinel == (litryn_luajit_result *)(uintptr_t)1);
            inputs[0] = content_input(&f, handles[0]);
            inputs[0].as.content.reference.revision++;
            CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &sentinel) ==
                  LITRYN_ERROR_INVALID_ARGUMENT);
            memset(inputs, 0, sizeof(inputs));
            destroy(&f);
            CHECK(v.dependencies[0].as.content.source_id.value == source_id.value &&
                  v.dependencies[0].as.content.revision == q.revision);
            litryn_content_node n;
            CHECK(litryn_content_inspect(v.content, ref, &n) == LITRYN_OK &&
                  n.kind == LITRYN_CONTENT_AUTHORED);
            litryn_luajit_destroy(r);
            printf("PASS: Lua Content references mode=%u case=%zu "
                   "occurrences/lifetime/compile-only\n",
                   mode, which);
        }
    const char *text = "\\lua{local size,body=...; return "
                       "doc.format({font_size=size,body=body})}\n\nText.";
    fixture f;
    CHECK(create(&f, text, strlen(text), 1));
    litryn_authored_handle handles[32];
    size_t count = 0;
    CHECK(collect_contents(f.authored, litryn_authored_result_root(f.authored), handles, &count));
    litryn_luajit_input inputs[] = {{.kind = LITRYN_LUAJIT_INPUT_QUANTITY,
                                     .as.quantity = {.kind = LITRYN_QUANTITY_LENGTH,
                                                     .as.length = {{1, 12, false}, {1, 2, false}}},
                                     .identity = 8},
                                    content_input(&f, handles[0])};
    litryn_luajit_request q = request_for(&f);
    q.inputs = inputs;
    q.input_count = 2;
    litryn_luajit_result *r = NULL;
    litryn_luajit_view v;
    CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
    litryn_content_property p;
    CHECK(litryn_content_property_at(v.content, litryn_content_root(v.content), 0, &p) ==
              LITRYN_OK &&
          p.kind == LITRYN_PRESENTATION_SIZE);
    CHECK(rational_is(p.as.size.as.length.em, 1, 2, false) &&
          rational_is(p.as.size.as.length.absolute, 1, 12, false));
    CHECK(v.dependencies[0].kind == LITRYN_LUAJIT_INPUT_QUANTITY &&
          v.dependencies[1].kind == LITRYN_LUAJIT_INPUT_CONTENT);
    litryn_luajit_destroy(r);
    destroy(&f);
    return true;
}

static bool content_failures(void)
{
    const char *codes[] = {
        "return doc.format({body=doc.content({doc.text('hello'),...}),language='EN-gb'})",
        "return doc.format({body=doc.text('hello'),language='en--bad'})", "return doc.text('\\0')"};
    for (size_t which = 0; which < 3; ++which)
    {
        char text[256];
        int n = snprintf(text, sizeof(text), "\\lua{%s}\n\nCaller.", codes[which]);
        fixture f;
        CHECK(n > 0 && create(&f, text, (size_t)n, 1));
        litryn_authored_handle handles[32];
        size_t count = 0;
        CHECK(
            collect_contents(f.authored, litryn_authored_result_root(f.authored), handles, &count));
        litryn_luajit_input input = content_input(&f, handles[0]);
        litryn_luajit_request q = request_for(&f);
        q.inputs = &input;
        q.input_count = 1;
        test_allocator_state state = {0};
        litryn_allocator a = test_allocator_make(&state);
        litryn_luajit_result *r = NULL;
        CHECK(litryn_luajit_run(a, &q, &r) == LITRYN_OK);
        const size_t attempts = state.attempts;
        litryn_luajit_destroy(r);
        CHECK(state.live_count == 0 && !state.metadata_error);
        for (size_t fail = 1; fail <= attempts; ++fail)
        {
            state = (test_allocator_state){.fail_on_attempt = fail};
            r = (litryn_luajit_result *)(uintptr_t)1;
            CHECK(litryn_luajit_run(a, &q, &r) == LITRYN_ERROR_OUT_OF_MEMORY &&
                  r == (litryn_luajit_result *)(uintptr_t)1);
            CHECK(state.live_count == 0 && !state.metadata_error);
            state.fail_on_attempt = 0;
            CHECK(litryn_luajit_run(a, &q, &r) == LITRYN_OK);
            litryn_luajit_view v;
            CHECK(litryn_luajit_get(r, &v) == LITRYN_OK);
            CHECK(v.outcome ==
                  (which == 0 ? LITRYN_LUAJIT_EVALUATED : LITRYN_LUAJIT_CONTENT_ERROR));
            if (which == 0)
            {
                litryn_content_node node;
                CHECK(v.kind == LITRYN_LUAJIT_CONTENT &&
                      litryn_content_inspect(v.content, litryn_content_root(v.content), &node) ==
                          LITRYN_OK &&
                      node.kind == LITRYN_CONTENT_STYLE);
            }
            else
                CHECK(v.content_outcome == (which == 1 ? LITRYN_CONTENT_UNSUPPORTED_PROPERTY
                                                       : LITRYN_CONTENT_INVALID_TEXT));
            litryn_luajit_destroy(r);
            CHECK(state.live_count == 0 && !state.metadata_error);
        }
        printf("PASS: Lua Content allocation sweep case=%zu attempts=%zu semantic retry "
               "verified\n",
               which, attempts);
        destroy(&f);
    }
    const char *text =
        "\\lua{return doc.strong({body=doc.content({doc.text('abc'),doc.text('def')})})}";
    fixture f;
    CHECK(create(&f, text, strlen(text), 0));
    const litryn_content_outcome expected[] = {
        LITRYN_CONTENT_STORAGE_LIMIT, LITRYN_CONTENT_NODE_LIMIT,  LITRYN_CONTENT_EDGE_LIMIT,
        LITRYN_CONTENT_TEXT_LIMIT,    LITRYN_CONTENT_DEPTH_LIMIT, LITRYN_CONTENT_TABLE_LIMIT};
    for (size_t which = 0; which < 6; ++which)
    {
        litryn_luajit_request q = request_for(&f);
        if (which == 0)
            q.limits.content.storage_bytes = 1;
        if (which == 1)
            q.limits.content.nodes = 2;
        if (which == 2)
            q.limits.content.edges = 1;
        if (which == 3)
            q.limits.content.text_bytes = 5;
        if (which == 4)
            q.limits.content.depth = 2;
        if (which == 5)
            q.limits.table_entries = 3;
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_CONTENT_ERROR, &r, &v) &&
              v.content_outcome == expected[which] && v.content == NULL);
        litryn_luajit_destroy(r);
    }
    destroy(&f);
    puts("PASS: Lua Content storage/node/edge/text/depth/table quotas");
    return true;
}

static bool content_locality(void)
{
    const size_t counts[] = {0, 100, 1000};
    for (unsigned mode = 0; mode < 2; ++mode)
    {
        litryn_luajit_work control = {0};
        for (size_t which = 0; which < 3; ++which)
        {
            char text[16000];
            size_t length = 0;
            for (size_t i = 0; i < counts[which]; ++i)
            {
                memcpy(text + length, "Other.\n\n", 8);
                length += 8;
            }
            const char *tail =
                "\\lua{local body=...;return doc.content({doc.text('Prefix'),body,body})}";
            memcpy(text + length, tail, strlen(tail));
            length += strlen(tail);
            fixture f;
            CHECK(create(&f, text, length, mode));
            litryn_authored_handle content;
            CHECK(litryn_authored_result_root_content(f.authored, &content) == LITRYN_OK);
            litryn_luajit_input input = content_input(&f, content);
            litryn_luajit_request q = request_for(&f);
            q.inputs = &input;
            q.input_count = 1;
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
            if (which == 0)
                control = v.work;
            CHECK(v.work.source_bytes == control.source_bytes &&
                  v.work.vm_allocations == control.vm_allocations &&
                  v.work.content.allocations == control.content.allocations &&
                  v.work.content.peak_bytes == control.content.peak_bytes &&
                  v.work.content.nodes == 3 && v.work.content.edges == 3 &&
                  v.work.content.references == 1 && v.work.content.text_bytes == 6 &&
                  v.work.native_operations == 2 && v.work.table_entries == 6);
            printf("Content locality mode=%u unrelated/reference paragraphs=%zu payload=%zu "
                   "native_nodes=%zu edges=%zu text=%zu native_peak=%zu native_allocations=%zu "
                   "VM_peak=%zu table=%zu\n",
                   mode, counts[which], v.work.source_bytes, v.work.content.nodes,
                   v.work.content.edges, v.work.content.text_bytes, v.work.content.peak_bytes,
                   v.work.content.allocations, v.work.vm_peak_bytes, v.work.table_entries);
            litryn_luajit_destroy(r);
            destroy(&f);
        }
    }
    puts("PASS: opaque Content import independent of referenced subtree and unrelated owners");
    return true;
}

static bool content_work_axes(void)
{
    for (size_t axis = 0; axis < 4; ++axis)
        for (size_t count = 1; count <= 1000; count *= 10)
        {
            char text[8192];
            int n;
            if (axis == 0)
                n = snprintf(text, sizeof(text), "\\lua{return doc.text('%.*s')}", (int)count,
                             ""); /* Filled below so byte work is independent of graph depth. */
            else if (axis == 1)
                n = snprintf(text, sizeof(text),
                             "\\lua{local t={} local x=doc.text('x') for i=1,%zu do t[i]=x end "
                             "return doc.content(t)}",
                             count);
            else if (axis == 2)
                n = snprintf(text, sizeof(text),
                             "\\lua{local x=doc.text('x') for i=1,%zu do "
                             "x=doc.strong({body=x}) end return x}",
                             count);
            else
                n = snprintf(text, sizeof(text),
                             "\\lua{local x=doc.text('x') local s=doc.content({}) for i=1,%zu do "
                             "s=doc.content({s,x}) end return s}",
                             count);
            if (axis == 0)
            {
                const char *prefix = "\\lua{return doc.text('";
                size_t len = strlen(prefix);
                memcpy(text, prefix, len);
                memset(text + len, 'x', count);
                memcpy(text + len + count, "')}", 3);
                n = (int)(len + count + 3);
            }
            fixture f;
            CHECK(n > 0 && create(&f, text, (size_t)n, 0));
            litryn_luajit_request q = request_for(&f);
            q.limits.instructions = 100000;
            litryn_luajit_result *r = NULL;
            litryn_luajit_view v;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
            CHECK(v.kind == LITRYN_LUAJIT_CONTENT && v.work.content.live_bytes == 0);
            if (axis == 0)
                CHECK(v.work.content.nodes == 1 && v.work.content.copied_bytes == count &&
                      v.work.content.text_bytes == count &&
                      v.work.content.finalized_bytes == count);
            if (axis == 1)
                CHECK(v.work.content.nodes == 2 && v.work.content.edges == count &&
                      v.work.table_entries == count * 2 && v.work.content.depth == 2);
            if (axis == 2)
                CHECK(v.work.content.nodes == count + 1 && v.work.content.edges == count &&
                      v.work.content.depth == count + 1);
            if (axis == 3)
                CHECK(v.work.content.nodes == count + 2 && v.work.content.edges == count * 2 &&
                      v.work.content.finalized_nodes == count + 2 &&
                      v.work.content.copied_bytes == 1);
            printf("Content work axis=%zu count=%zu nodes=%zu edges=%zu text=%zu table=%zu "
                   "depth=%zu peak=%zu allocations=%zu finalized=%zu\n",
                   axis, count, v.work.content.nodes, v.work.content.edges,
                   v.work.content.copied_bytes, v.work.table_entries, v.work.content.depth,
                   v.work.content.peak_bytes, v.work.content.allocations,
                   v.work.content.finalized_nodes);
            litryn_luajit_destroy(r);
            destroy(&f);
        }
    const char *text = "\\lua{local first=...;return doc.text('unused inputs')}\n\nCaller.";
    fixture f;
    CHECK(create(&f, text, strlen(text), 1));
    litryn_authored_handle root;
    CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
    litryn_luajit_input inputs[64];
    for (size_t i = 0; i < 64; ++i)
    {
        inputs[i] = content_input(&f, root);
        inputs[i].identity = i + 1;
    }
    for (size_t count = 1; count <= 64; count *= 8)
    {
        litryn_luajit_request q = request_for(&f);
        q.inputs = inputs;
        q.input_count = count;
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        CHECK(v.dependency_count == count && v.work.content.references == count &&
              v.work.content.finalized_nodes == 1);
        for (size_t i = 0; i < count; ++i)
            CHECK(v.dependencies[i].identity == i + 1 &&
                  v.dependencies[i].as.content.input_ordinal == i);
        CHECK(content_text_is(v.content, litryn_content_root(v.content), "unused inputs", 13));
        printf("Content unused input count=%zu native_nodes=%zu final_nodes=%zu "
               "adapter_bytes=%zu\n",
               count, v.work.content.nodes, v.work.content.finalized_nodes, v.work.adapter_bytes);
        litryn_luajit_destroy(r);
    }
    destroy(&f);
    puts("PASS: Content independent byte/edge/depth/append/input cost axes");
    return true;
}

static bool content_publication(void)
{
    const char *text = "\\lua{return doc.content({doc.text('Hello, "
                       "'),doc.strong({body=doc.text('Litryn!')})})}";
    fixture f;
    CHECK(create(&f, text, strlen(text), 0));
    litryn_luajit_request q = request_for(&f);
    litryn_luajit_result *prior = NULL;
    litryn_luajit_view first;
    CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &prior, &first));
    litryn_luajit_result *next = prior;
    test_allocator_state allocations = {.fail_on_attempt = 1};
    CHECK(litryn_luajit_run(test_allocator_make(&allocations), &q, &next) ==
              LITRYN_ERROR_OUT_OF_MEMORY &&
          next == prior);
    CHECK(allocations.live_count == 0 && content_hello(first.content, true));
    q.limits.content.nodes = 1;
    litryn_luajit_view refused;
    CHECK(execute(&q, LITRYN_LUAJIT_CONTENT_ERROR, &next, &refused) &&
          refused.content_outcome == LITRYN_CONTENT_NODE_LIMIT);
    CHECK(content_hello(first.content, true));
    litryn_luajit_destroy(next);
    q = request_for(&f);
    CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &next, &refused));
    destroy(&f);
    CHECK(content_hello(first.content, true) && content_hello(refused.content, true));
    litryn_luajit_destroy(next);
    litryn_luajit_destroy(prior);
    puts("PASS: prior Content publication survives later failure/refusal/success and source "
         "destruction");
    return true;
}

static bool ordered_content_inputs(void)
{
    /* Three Content inputs: a call's one body and the two groups after it, which are its
     * paragraph's own Content (LANGUAGE §12). Text in braces as a value is diagnosed but kept
     * for recovery as a ContentValue, which is no Content input. */
    const char *text = "\\lua{local a,b,c=...;return doc.content({c,a,b,a})}\n\n\\pair{Named}{A}{B}"
                       "\n\n\\x(label: {V})";
    for (unsigned mode = 0; mode < 3; ++mode)
    {
        fixture f;
        CHECK(create(&f, text, strlen(text), mode));
        litryn_authored_handle root;
        litryn_authored_handle paragraph;
        litryn_authored_handle pair;
        litryn_authored_handle recovery;
        CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK);
        CHECK(litryn_authored_result_child(f.authored, root, 1, &paragraph) == LITRYN_OK);
        litryn_authored_node_info info;
        CHECK(litryn_authored_result_node(f.authored, paragraph, &info) == LITRYN_OK &&
              info.kind == LITRYN_AUTHORED_PARAGRAPH && info.child_count == 3);
        CHECK(litryn_authored_result_child(f.authored, paragraph, 0, &pair) == LITRYN_OK);
        CHECK(litryn_authored_result_node(f.authored, pair, &info) == LITRYN_OK &&
              info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION && info.entry_count == 1);
        litryn_authored_entry body;
        litryn_authored_entry first = {0};
        litryn_authored_entry second = {0};
        litryn_authored_entry option;
        litryn_authored_entry value;
        CHECK(litryn_authored_result_entry(f.authored, pair, 0, &body) == LITRYN_OK &&
              body.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT);
        const litryn_authored_handle named = body.target;
        CHECK(litryn_authored_result_child(f.authored, paragraph, 1, &first.target) == LITRYN_OK &&
              litryn_authored_result_child(f.authored, paragraph, 2, &second.target) == LITRYN_OK);
        CHECK(litryn_authored_result_node(f.authored, second.target, &info) == LITRYN_OK &&
              info.kind == LITRYN_AUTHORED_CONTENT);
        CHECK(litryn_authored_result_child(f.authored, root, 2, &recovery) == LITRYN_OK &&
              litryn_authored_result_node(f.authored, recovery, &info) == LITRYN_OK &&
              info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION);
        CHECK(litryn_authored_result_entry(f.authored, recovery, 0, &option) == LITRYN_OK &&
              option.kind == LITRYN_AUTHORED_ENTRY_ARGUMENT);
        CHECK(litryn_authored_result_entry(f.authored, option.target, 0, &value) == LITRYN_OK &&
              value.kind == LITRYN_AUTHORED_ENTRY_VALUE);
        CHECK(litryn_authored_result_node(f.authored, value.target, &info) == LITRYN_OK &&
              info.kind == LITRYN_AUTHORED_CONTENT_VALUE);
        litryn_luajit_input inputs[] = {content_input(&f, named), content_input(&f, first.target),
                                        content_input(&f, second.target)};
        litryn_luajit_request q = request_for(&f);
        q.inputs = inputs;
        q.input_count = 3;
        litryn_luajit_result *r = NULL;
        litryn_luajit_view v;
        CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &r, &v));
        const size_t expected[] = {2, 0, 1, 0};
        for (size_t i = 0; i < 4; ++i)
        {
            litryn_content_handle h;
            litryn_content_node n;
            CHECK(litryn_content_child(v.content, litryn_content_root(v.content), i, &h) ==
                      LITRYN_OK &&
                  litryn_content_inspect(v.content, h, &n) == LITRYN_OK);
            CHECK(n.kind == LITRYN_CONTENT_AUTHORED && n.reference.input_ordinal == expected[i] &&
                  n.reference.content.index ==
                      inputs[expected[i]].as.content.reference.content.index);
        }
        litryn_content_binding bindings[3];
        for (size_t i = 0; i < 3; ++i)
            bindings[i] = (litryn_content_binding){.source = f.source,
                                                   .authored = f.authored,
                                                   .reference = v.dependencies[i].as.content};
        litryn_content_realize_request rq = realization_request(v.content);
        rq.bindings = bindings;
        rq.binding_count = 3;
        litryn_content_realize_report realized;
        CHECK(litryn_content_realize(litryn_allocator_system(), &rq, &realized) == LITRYN_OK &&
              realized.outcome == LITRYN_CONTENT_REALIZED &&
              realization_text(realized.result, "BNamedANamed", NULL));
        litryn_text_itemization_view items;
        CHECK(litryn_text_itemization_get(litryn_content_realization_items(realized.result),
                                          &items) == LITRYN_OK &&
              items.mapping_count == 4);
        CHECK(litryn_text_mapping_get(&items, 1).origin.start ==
                  litryn_text_mapping_get(&items, 3).origin.start &&
              litryn_text_mapping_get(&items, 1).owner.occurrence !=
                  litryn_text_mapping_get(&items, 3).owner.occurrence);
        litryn_content_realization_destroy(realized.result);
        litryn_luajit_destroy(r);
        inputs[0].as.content.reference.content = value.target;
        r = (litryn_luajit_result *)(uintptr_t)1;
        CHECK(litryn_luajit_run(litryn_allocator_system(), &q, &r) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              r == (litryn_luajit_result *)(uintptr_t)1);
        destroy(&f);
    }
    puts("PASS: a body versus two following groups, reordered/shared occurrences, no "
         "ContentValue coercion");
    return true;
}

static bool realize_generated(void)
{
    const char *chunks[] = {
        "\\lua{return doc.content({doc.text(\"Hello, "
        "\"),doc.strong({body=doc.text(\"Litryn!\")})})}",
        "\\lua{return doc.content({doc.text(\"Before "
        "\"),doc.strong({body=doc.text(\"A.\\n\\nB.\")}),doc.text(\" after.\")})}",
        "\\lua{local body=...;return doc.strong({body=doc.content({doc.text(\"Important: "
        "\"),body})})}\n\n\\pair{First.\n\nSecond.}"};
    for (unsigned mode = 0; mode < 3; ++mode)
        for (size_t i = 0; i < 3; ++i)
        {
            fixture f;
            CHECK(create(&f, chunks[i], strlen(chunks[i]), mode));
            litryn_luajit_request q = request_for(&f);
            litryn_luajit_input input = {0};
            if (i == 2)
            {
                litryn_authored_handle root;
                litryn_authored_handle call;
                litryn_authored_entry body;
                CHECK(litryn_authored_result_root_content(f.authored, &root) == LITRYN_OK &&
                      litryn_authored_result_child(f.authored, root, 1, &call) == LITRYN_OK &&
                      litryn_authored_result_entry(f.authored, call, 0, &body) == LITRYN_OK);
                input = content_input(&f, body.target);
                q.inputs = &input;
                q.input_count = 1;
            }

            litryn_luajit_result *lua = NULL;
            litryn_luajit_view view;
            CHECK(execute(&q, LITRYN_LUAJIT_EVALUATED, &lua, &view) &&
                  view.kind == LITRYN_LUAJIT_CONTENT);
            litryn_content_realize_request request = realization_request(view.content);
            litryn_content_binding binding = {0};
            if (i == 2)
            {
                binding = (litryn_content_binding){.source = f.source,
                                                   .authored = f.authored,
                                                   .reference = view.dependencies[0].as.content};
                request.bindings = &binding;
                request.binding_count = 1;
            }
            litryn_content_realize_report report;
            CHECK(litryn_content_realize(litryn_allocator_system(), &request, &report) ==
                      LITRYN_OK &&
                  report.outcome == LITRYN_CONTENT_REALIZED);
            litryn_luajit_destroy(lua);
            destroy(&f);
            CHECK(realization_text(report.result,
                                   i == 0   ? "Hello, Litryn!"
                                   : i == 1 ? "Before A."
                                            : "Important: First.",
                                   i == 0   ? NULL
                                   : i == 1 ? "B. after."
                                            : "Second."));
            litryn_content_occurrence first;
            CHECK(litryn_content_realization_occurrence(report.result, &(litryn_text_cursor){0}, 0,
                                                        &first) == LITRYN_OK &&
                  first.generator.lua && first.generator.source_id.value == source_id.value);
            litryn_content_realization_destroy(report.result);
        }
    puts("PASS: real Lua -> native realization Hello, Litryn! and Before A. | B. after.; three "
         "storage modes including Important prefix/forwarded body, VM/graph/source destroyed");
    return true;
}

int main(void)
{
    if (!realize_generated() || !ordered_content_inputs() || !content_publication() ||
        !content_work_axes() || !generated_content() || !content_errors() ||
        !content_references() || !content_failures() || !content_locality() ||
        !authored_quantity_peers() || !quantity_work() || !quantity_exports() ||
        !quantity_comparisons() || !quantity_errors() || !quantity_inputs() ||
        !exports_and_compile() || !lexical_oracle() || !isolation_and_errors() ||
        !limits_and_diagnostics() || !allocation_failures() || !locality() || !payload_work() ||
        !source_history())
        return 1;
    puts("PASS: isolated source-backed LuaJIT adapter");
    return 0;
}
