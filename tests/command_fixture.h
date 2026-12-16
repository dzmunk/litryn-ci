#ifndef LITRYN_COMMAND_FIXTURE_H
#define LITRYN_COMMAND_FIXTURE_H
#include "authored_reuse.h"
#include "command_binding.h"
#include "command_manifest.h"
#include "litryn/lexer.h"
#include "litryn/syntax.h"
#include "test.h"
#include <string.h>

typedef struct fixture
{
    litryn_source *source;
    litryn_token_stream *tokens;
    litryn_syntax_tree *syntax;
    litryn_authored_result *authored;
    litryn_command_manifest *declared; /* NULL when the source's declarations refuse. */
} fixture;

static const litryn_source_id source_id = {103};

static void destroy(fixture *f)
{
    litryn_command_manifest_destroy(f->declared);
    litryn_authored_result_destroy(f->authored);
    litryn_syntax_tree_destroy(f->syntax);
    litryn_token_stream_destroy(f->tokens);
    litryn_source_destroy(f->source);
}

/* A command has one signature: invocation reads it from the same source. */
static inline bool fixture_declare(fixture *f)
{
    litryn_command_manifest_destroy(f->declared);
    f->declared = NULL;
    const litryn_command_limits schema = {.fields = 256,
                                          .bytes = 1024 * 1024,
                                          .visits = 1024 * 1024,
                                          .depth = 64,
                                          .storage_bytes = 8 * 1024 * 1024};
    litryn_command_manifest_report declared;
    CHECK(litryn_command_manifest_collect(
              litryn_allocator_system(), f->source, source_id, f->authored,
              (litryn_command_manifest_limits){.commands = 1024, .schema = schema},
              &declared) == LITRYN_OK);
    f->declared = declared.result;
    return true;
}

static bool create(fixture *f, const char *text, unsigned mode)
{
    *f = (fixture){0};
    CHECK(litryn_source_create(litryn_allocator_system(), text, strlen(text), &f->source) ==
          LITRYN_OK);
    if (mode == 2)
    {
        for (size_t i = 0; i < strlen(text); ++i)
        {
            litryn_source_edit edit = {
                .start = i, .delete_length = 1, .insert = "?", .insert_length = 1};
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
            edit.insert = text + i;
            CHECK(litryn_source_apply(f->source, litryn_source_revision(f->source), &edit, 1) ==
                  LITRYN_OK);
        }
    }
    CHECK(litryn_token_stream_create(litryn_allocator_system(), &f->tokens) == LITRYN_OK);
    CHECK(litryn_syntax_tree_create(litryn_allocator_system(), &f->syntax) == LITRYN_OK);
    CHECK(litryn_token_stream_lex(f->tokens, f->source, litryn_source_revision(f->source)) ==
          LITRYN_OK);
    CHECK(litryn_syntax_tree_parse(f->syntax, f->source, f->tokens,
                                   litryn_source_revision(f->source)) == LITRYN_OK);
    CHECK(litryn_authored_lower_full(litryn_allocator_system(), f->source, f->syntax, source_id,
                                     &f->authored) == LITRYN_OK);
    if (mode == 1)
    {
        litryn_authored_result *reusable = NULL;
        CHECK(litryn_authored_reuse_initialize(f->authored, &reusable, NULL) == LITRYN_OK);
        bool equal = false;
        CHECK(litryn_authored_reuse_result_equal(f->authored, reusable, &equal) == LITRYN_OK &&
              equal);
        litryn_authored_result_destroy(f->authored);
        f->authored = reusable;
    }
    return fixture_declare(f);
}

static inline bool find_kind(const litryn_authored_result *a, litryn_authored_handle h,
                             litryn_authored_kind kind, litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    if (litryn_authored_result_node(a, h, &n) != LITRYN_OK)
        return false;
    if (n.kind == kind)
    {
        *out = h;
        return true;
    }
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle c;
        if (litryn_authored_result_child(a, h, i, &c) != LITRYN_OK)
            return false;
        if (find_kind(a, c, kind, out))
            return true;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        if (litryn_authored_result_entry(a, h, i, &e) != LITRYN_OK)
            return false;
        if (find_kind(a, e.target, kind, out))
            return true;
    }
    return false;
}

static litryn_command_bytes bytes(const char *s)
{
    return (litryn_command_bytes){.data = (const unsigned char *)s, .length = strlen(s)};
}

static litryn_command_limits command_limits(void)
{
    return (litryn_command_limits){.fields = 1000,
                                   .bytes = 1000000,
                                   .visits = 100000,
                                   .depth = 1000,
                                   .storage_bytes = 16000000};
}

/* The first invocation that is not a declaration, which is data and never a call. */
static inline bool find_call(const fixture *f, litryn_authored_handle h,
                             litryn_authored_handle *out)
{
    litryn_authored_node_info n;
    if (litryn_authored_result_node(f->authored, h, &n) != LITRYN_OK)
        return false;
    if (n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        bool declaration = false;
        if (litryn_command_manifest_is_declaration(f->source, source_id, f->authored, h,
                                                   &declaration) != LITRYN_OK)
            return false;
        if (declaration)
            return false;
        *out = h;
        return true;
    }
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle c;
        if (litryn_authored_result_child(f->authored, h, i, &c) != LITRYN_OK)
            return false;
        if (find_call(f, c, out))
            return true;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        if (litryn_authored_result_entry(f->authored, h, i, &e) != LITRYN_OK)
            return false;
        if (find_call(f, e.target, out))
            return true;
    }
    return false;
}

static inline litryn_command_bind_request binding_request(const fixture *f, const char *name,
                                                          const litryn_command_signature *signature)
{
    litryn_authored_handle call = litryn_authored_handle_null();
    (void)find_call(f, litryn_authored_result_root(f->authored), &call);
    return (litryn_command_bind_request){.source = f->source,
                                         .authored = f->authored,
                                         .source_id = source_id,
                                         .revision = litryn_source_revision(f->source),
                                         .source_length = litryn_source_length(f->source),
                                         .invocation = call,
                                         .name = bytes(name),
                                         .signature = signature,
                                         .identity = 871,
                                         .version = 3,
                                         .limits = command_limits()};
}
#endif
