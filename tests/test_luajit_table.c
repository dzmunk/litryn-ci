/* Private C-only adversarial seam: constructs VM values unavailable through the
 * library-free script surface, then calls the actual protected constructors. */
#include "../src/luajit.c"
#include "command_fixture.h"
#include "test.h"

static int unexpected_metacall(lua_State *state)
{
    environment(state)->status = LITRYN_ERROR_INVALID_ARGUMENT;
    return lua_error(state);
}

static int probe(lua_State *state)
{
    evaluation *e = environment(state);
    lua_settop(state, 0);
    install_quantities(state);
    lua_getglobal(state, "doc");
    lua_getfield(state, -1, "content");
    lua_remove(state, -2);
    lua_newtable(state);
    lua_newtable(state);
    lua_pushcfunction(state, unexpected_metacall);
    lua_setfield(state, -2, "__index");
    lua_pushcfunction(state, unexpected_metacall);
    lua_setfield(state, -2, "__len");
    (void)lua_setmetatable(state, -2);
    if (lua_pcall(state, 1, 1, 0) == 0)
    {
        e->status = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    return 0;
}

static bool metatable_input(void)
{
    test_allocator_state allocations = {0};
    litryn_luajit_result result = {.allocator = test_allocator_make(&allocations)};
    litryn_luajit_request request = {.limits = {.vm_bytes = 1024 * 1024,
                                                .native_operations = 100,
                                                .table_entries = 100,
                                                .content = {.storage_bytes = 1024 * 1024,
                                                            .nodes = 100,
                                                            .edges = 100,
                                                            .text_bytes = 100,
                                                            .depth = 100}}};
    evaluation e = {.request = &request, .result = &result};
    lua_State *state = lua_newstate(vm_allocate, &e);
    CHECK(state != NULL);
    CHECK(lua_cpcall(state, probe, &e) == 0 && e.status == LITRYN_OK);
    CHECK(result.view.outcome == LITRYN_LUAJIT_CONTENT_ERROR &&
          result.view.content_outcome == LITRYN_CONTENT_INVALID_INPUT);
    lua_close(state);
    litryn_content_builder_destroy(e.builder);
    CHECK(allocations.live_count == 0 && !allocations.metadata_error);
    puts("PASS: raw Content table metatable refusal without metamethod execution");
    return true;
}

static bool manifest_mismatch(void)
{
    fixture f;
    CHECK(create(&f,
                 "\\command(x){ while true do end }\n"
                 "\n"
                 "\\x",
                 0));
    /* No helpers: the setup is an empty chunk. */
    const litryn_authored_handle setup = litryn_authored_handle_null();
    litryn_luajit_command_request q = {
        .setup = {.source = f.source,
                  .authored = f.authored,
                  .source_id = source_id,
                  .revision = litryn_source_revision(f.source),
                  .source_length = litryn_source_length(f.source),
                  .site = setup,
                  .mode = LITRYN_LUAJIT_EVALUATE,
                  .limits = {.payload_bytes = 10000,
                             .vm_bytes = 1000000,
                             .instructions = 1000,
                             .result_bytes = 10000,
                             .diagnostic_bytes = 256,
                             .input_count = 100,
                             .native_operations = 1000,
                             .table_entries = 1000,
                             .content = {1000000, 100, 100, 10000, 100}}},
        .identity = 99,
        .registrations = 10,
        .registry = command_limits(),
        .binding = command_limits(),
        .declared = f.declared,
        .invocation = binding_request(&f, "x", NULL).invocation};
    const litryn_luajit_setup_request prep = {.setup = q.setup,
                                              .identity = 99,
                                              .registrations = q.registrations,
                                              .registry = q.registry,
                                              .declared = f.declared};
    litryn_luajit_result *prepared = NULL;
    litryn_luajit_result *refused = NULL;
    CHECK(litryn_luajit_prepare(litryn_allocator_system(), &prep, &prepared) == LITRYN_OK &&
          prepared->view.outcome == LITRYN_LUAJIT_PREPARED);
    /* Private corruption seam: the public immutable result has no mutation API. */
    unsigned char changed[4096];
    CHECK(prepared->view.invocation.manifest_length > 0 &&
          prepared->view.invocation.manifest_length <= sizeof(changed));
    memcpy(changed, prepared->view.invocation.manifest, prepared->view.invocation.manifest_length);
    changed[prepared->view.invocation.manifest_length - 1] ^= 1;
    litryn_luajit_result contrary = *prepared;
    contrary.view.invocation.manifest = changed;
    CHECK(litryn_luajit_replay(litryn_allocator_system(), &q, &contrary, &refused) == LITRYN_OK &&
          refused->view.outcome == LITRYN_LUAJIT_COMMAND_ERROR &&
          refused->view.invocation.outcome == LITRYN_LUAJIT_COMMAND_ENVIRONMENT &&
          refused->view.work.callback_executions == 0 && refused->view.content == NULL &&
          refused->view.invocation.binding.result == NULL);
    litryn_luajit_destroy(refused);
    litryn_luajit_destroy(prepared);
    destroy(&f);
    puts("PASS prepared manifest mismatch refuses before binding/looping callback");
    return true;
}

int main(void)
{
    return metatable_input() && manifest_mismatch() ? 0 : 1;
}
