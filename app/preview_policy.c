#include "preview_policy.h"
#include "library.h"

litryn_document_request litryn_preview_policy(const litryn_source *source,
                                              const litryn_authored_result *authored)
{
    return (litryn_document_request){
        .document = {.source = source, .authored = authored, .source_id = {11103}},
        .revision = litryn_source_revision(source),
        .identity = 1,
        .source_length = litryn_source_length(source),
        .baseline = {.font_family = "serif",
                     .font_family_length = 5,
                     .font_size = {{1, 6, false}, {0, 1, false}},
                     .language = "en-US",
                     .language_length = 5,
                     .origin_id = 1},
        .registrations = 100,
        .registry = {100, 100000, 100000, 1000, 16000000},
        .binding = {100, 100000, 100000, 1000, 16000000},
        .operation = {.payload_bytes = 100000,
                      .vm_bytes = (size_t)4 * 1024 * 1024,
                      .instructions = 100000,
                      .result_bytes = 100000,
                      .diagnostic_bytes = 100000, /* A call's message whole, as its result. */
                      .input_count = 100,
                      .native_operations = 10000,
                      .table_entries = 100000,
                      .content = {(size_t)8 * 1024 * 1024, 20000, 40000, 100000, 1000}},
        /* Document totals: any number of calls and their work (DEVELOPMENT "No artificial limits").
         * Each call keeps the bounds in `operation`, `registry` and `binding` above. */
        .limits = {.calls = SIZE_MAX,
                   .storage_bytes = SIZE_MAX,
                   .payload_bytes = SIZE_MAX,
                   .instructions = UINT64_MAX,
                   .native_operations = UINT64_MAX,
                   .table_entries = SIZE_MAX,
                   .registry_visits = SIZE_MAX,
                   .registry_bytes = SIZE_MAX,
                   .binding_visits = SIZE_MAX,
                   .binding_bytes = SIZE_MAX,
                   .graph_nodes = SIZE_MAX,
                   .graph_edges = SIZE_MAX,
                   .graph_bytes = SIZE_MAX,
                   /* Realization covers the whole document: no fixed ceiling but its depth
                      (DEVELOPMENT "No artificial limits"). */
                   .flow = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX, 1000, SIZE_MAX, SIZE_MAX}}};
}

/* The file's root `\\lua` helpers, or null. */
static litryn_result root_setup(const litryn_authored_result *authored, litryn_authored_handle *out)
{
    *out = litryn_authored_handle_null();
    litryn_authored_handle root;
    litryn_authored_node_info info;
    litryn_result r = litryn_authored_result_root_content(authored, &root);
    if (r == LITRYN_OK)
    {
        r = litryn_authored_result_node(authored, root, &info);
    }
    for (size_t i = 0; r == LITRYN_OK && i < info.child_count; ++i)
    {
        litryn_authored_handle child;
        litryn_authored_node_info n;
        r = litryn_authored_result_child(authored, root, i, &child);
        if (r == LITRYN_OK)
        {
            r = litryn_authored_result_node(authored, child, &n);
        }
        if (r == LITRYN_OK && n.kind == LITRYN_AUTHORED_LUA)
        {
            *out = child;
            return LITRYN_OK;
        }
    }
    return r;
}

/* Runs one call the build found no value for and answers it. */
static litryn_result run_miss(litryn_allocator allocator, const litryn_source *source,
                              litryn_source_id id, const litryn_authored_result *authored,
                              litryn_command_manifest **document_commands,
                              litryn_publishing_lua_values *values, size_t index)
{
    litryn_publishing_lua_miss miss;
    litryn_result r = litryn_publishing_lua_values_miss(values, index, &miss);
    if (r != LITRYN_OK)
    {
        return r;
    }
    const litryn_document_request policy = litryn_preview_policy(source, authored);
    litryn_luajit_command_request request = {
        .setup = {.source = source,
                  .authored = authored,
                  .source_id = id,
                  .revision = litryn_source_revision(source),
                  .source_length = litryn_source_length(source),
                  .mode = LITRYN_LUAJIT_EVALUATE,
                  .limits = policy.operation},
        .invocation = miss.invocation,
        .identity = 1,
        .registrations = policy.registrations,
        .registry = policy.registry,
        .binding = policy.binding,
        .bound = miss.bound};
    if (miss.module)
    {
        const litryn_library_view library = litryn_library_module_view(miss.module);
        request.setup.source = library.source;
        request.setup.authored = library.authored;
        request.setup.source_id = library.source_id;
        request.setup.revision = litryn_source_revision(library.source);
        request.setup.source_length = litryn_source_length(library.source);
        request.setup.site = library.setup;
        request.setup.style_qualifier = miss.library;
        /* Its own values, which a visual's names qualify as the document reads them. */
        litryn_publishing_view own;
        if (litryn_publishing_get(library.graph, &own) == LITRYN_OK)
        {
            request.setup.library_values[0].first = own.value_count ? &own.values[0].id : NULL;
            request.setup.library_values[0].stride = sizeof(*own.values);
            request.setup.library_values[0].count = own.value_count;
            request.setup.library_values[1].first = own.field_count ? &own.fields[0].id : NULL;
            request.setup.library_values[1].stride = sizeof(*own.fields);
            request.setup.library_values[1].count = own.field_count;
            request.setup.library_artworks.first = own.owner_count ? &own.owners[0].id : NULL;
            request.setup.library_artworks.stride = sizeof(*own.owners);
            request.setup.library_artworks.count = own.owner_count;
        }
        request.declared = library.manifest;
        /* `\\house.bar` names its library; `\\bar` in that library's artwork does not. */
        litryn_authored_construct_info call;
        size_t segments = 0;
        if (litryn_authored_result_construct(authored, miss.invocation, &call) == LITRYN_OK &&
            call.has_name)
        {
            (void)litryn_authored_result_name_segment_count(authored, call.name, &segments);
        }
        request.call = (litryn_luajit_call_source){.source = source,
                                                   .authored = authored,
                                                   .source_id = id,
                                                   .revision = litryn_source_revision(source),
                                                   .source_length = litryn_source_length(source),
                                                   .qualified = segments == 2};
    }
    else
    {
        if (*document_commands == NULL)
        {
            litryn_command_manifest_report declared;
            r = litryn_command_manifest_collect(
                allocator, source, id, authored,
                (litryn_command_manifest_limits){.commands = SIZE_MAX, .schema = policy.registry},
                &declared);
            if (r != LITRYN_OK)
            {
                return r;
            }
            *document_commands = declared.result;
        }
        request.declared = *document_commands;
        r = root_setup(authored, &request.setup.site);
    }
    litryn_luajit_result *ran = NULL;
    if (r == LITRYN_OK && request.declared != NULL)
    {
        r = litryn_luajit_invoke(allocator, &request, &ran);
    }
    litryn_luajit_view view = {.outcome = LITRYN_LUAJIT_RUNTIME_ERROR};
    if (r == LITRYN_OK && ran != NULL)
    {
        r = litryn_luajit_get(ran, &view);
    }
    if (r == LITRYN_OK)
    {
        const bool kind = view.outcome == LITRYN_LUAJIT_COMMAND_ERROR &&
                          view.invocation.outcome == LITRYN_LUAJIT_COMMAND_RETURN_TYPE;
        /* A number leaves Lua as a Lua number whose exact value is the view's quantity. */
        const bool value =
            view.outcome == LITRYN_LUAJIT_EVALUATED &&
            (view.kind == LITRYN_LUAJIT_QUANTITY ||
             (view.kind == LITRYN_LUAJIT_NUMBER && miss.kind == LITRYN_QUANTITY_SCALAR));
        /* A visual, or a value of another kind than a number's, leaves Lua as its spelling
         * (LANGUAGE §9), which the graph reads. */
        const bool drawn = view.outcome == LITRYN_LUAJIT_EVALUATED &&
                           view.kind == LITRYN_LUAJIT_BYTES && view.byte_length;
        r = miss.visual || miss.spelled
                ? litryn_publishing_lua_values_draw(values, index,
                                                    drawn  ? LITRYN_PUBLISHING_LUA_VALUE
                                                    : kind ? LITRYN_PUBLISHING_LUA_KIND
                                                           : LITRYN_PUBLISHING_LUA_FAILED,
                                                    view.bytes, view.byte_length)
                : litryn_publishing_lua_values_answer(values, index,
                                                      value  ? LITRYN_PUBLISHING_LUA_VALUE
                                                      : kind ? LITRYN_PUBLISHING_LUA_KIND
                                                             : LITRYN_PUBLISHING_LUA_FAILED,
                                                      view.quantity);
    }
    litryn_luajit_destroy(ran);
    return r;
}

static litryn_result graph_results(litryn_allocator allocator, const litryn_source *source,
                                   litryn_source_id id, const litryn_authored_result *authored,
                                   const litryn_publishing_occurrences *occurrences,
                                   const litryn_library_bank *libraries, bool trusted,
                                   bool stand_ins, litryn_publishing_lua_values *results,
                                   const litryn_publishing_pictures *pictures,
                                   const litryn_publishing_derivation *from, size_t *ran,
                                   litryn_publishing_report *out);

litryn_result litryn_preview_graph(litryn_allocator allocator, const litryn_source *source,
                                   litryn_source_id id, const litryn_authored_result *authored,
                                   const litryn_publishing_occurrences *occurrences,
                                   const litryn_library_bank *libraries, bool trusted,
                                   litryn_publishing_report *out)
{
    size_t ran = 0;
    return litryn_preview_graph_results(allocator, source, id, authored, occurrences, libraries,
                                        trusted, false, NULL, NULL, &ran, out);
}

litryn_result litryn_preview_graph_composing(litryn_allocator allocator,
                                             const litryn_source *source, litryn_source_id id,
                                             const litryn_authored_result *authored,
                                             const litryn_publishing_occurrences *occurrences,
                                             const litryn_library_bank *libraries, bool trusted,
                                             const litryn_publishing_pictures *pictures,
                                             litryn_publishing_report *out)
{
    return litryn_preview_graph_deriving(allocator, source, id, authored, occurrences, libraries,
                                         trusted, pictures, NULL, out);
}

litryn_result litryn_preview_graph_deriving(
    litryn_allocator allocator, const litryn_source *source, litryn_source_id id,
    const litryn_authored_result *authored, const litryn_publishing_occurrences *occurrences,
    const litryn_library_bank *libraries, bool trusted, const litryn_publishing_pictures *pictures,
    const litryn_publishing_derivation *from, litryn_publishing_report *out)
{
    size_t ran = 0;
    return graph_results(allocator, source, id, authored, occurrences, libraries, trusted, !trusted,
                         NULL, pictures, from, &ran, out);
}

litryn_result litryn_preview_graph_results(litryn_allocator allocator, const litryn_source *source,
                                           litryn_source_id id,
                                           const litryn_authored_result *authored,
                                           const litryn_publishing_occurrences *occurrences,
                                           const litryn_library_bank *libraries, bool trusted,
                                           bool stand_ins, litryn_publishing_lua_values *results,
                                           const litryn_publishing_pictures *pictures, size_t *ran,
                                           litryn_publishing_report *out)
{
    return graph_results(allocator, source, id, authored, occurrences, libraries, trusted,
                         stand_ins, results, pictures, NULL, ran, out);
}

static litryn_result graph_results(litryn_allocator allocator, const litryn_source *source,
                                   litryn_source_id id, const litryn_authored_result *authored,
                                   const litryn_publishing_occurrences *occurrences,
                                   const litryn_library_bank *libraries, bool trusted,
                                   bool stand_ins, litryn_publishing_lua_values *results,
                                   const litryn_publishing_pictures *pictures,
                                   const litryn_publishing_derivation *from, size_t *ran,
                                   litryn_publishing_report *out)
{
    litryn_publishing_lua_values *values = results;
    litryn_result r = results ? LITRYN_OK : litryn_publishing_lua_values_create(allocator, &values);
    *ran = 0;
    litryn_command_manifest *commands = NULL;
    litryn_publishing_report report = {0};
    litryn_stage_count work = {0}; /* Every round's. */
    /* Each round gives every call it met a value; a later round meets only calls a stand-in kept
     * the earlier from reaching, so the rounds end. */
    while (r == LITRYN_OK)
    {
        report = (litryn_publishing_report){0};
        r = litryn_publishing_build_values(allocator, source, id, authored, occurrences, libraries,
                                           values, pictures, from, &report);
        litryn_stage_count_add(&work, &report.work);
        report.work = work;
        const size_t misses = litryn_publishing_lua_values_misses(values);
        /* A file still to be supplied comes first: no Lua runs until the graph has them all. */
        if (r != LITRYN_OK || !misses || !trusted || report.outcome == LITRYN_PUBLISHING_DEPENDENCY)
        {
            break;
        }
        litryn_publishing_report_destroy(&report);
        for (size_t i = 0; r == LITRYN_OK && i < misses; ++i)
        {
            r = run_miss(allocator, source, id, authored, &commands, values, i);
            *ran += r == LITRYN_OK;
        }
    }
    litryn_command_manifest_destroy(commands);
    if (values != results)
    {
        litryn_publishing_lua_values_destroy(values);
    }
    if (r == LITRYN_OK && stand_ins && !trusted &&
        report.outcome == LITRYN_PUBLISHING_UNSUPPORTED &&
        report.hint == LITRYN_PUBLISHING_HINT_LUA_TRUST)
    {
        /* A fresh table of stand-ins, never the caller's: no stand-in is kept as a value. */
        litryn_publishing_lua_values *standing = NULL;
        litryn_publishing_report shown = {0};
        r = litryn_publishing_lua_values_create(allocator, &standing);
        if (r == LITRYN_OK)
        {
            litryn_publishing_lua_values_stand_in(standing);
            r = litryn_publishing_build_values(allocator, source, id, authored, occurrences,
                                               libraries, standing, pictures, from, &shown);
        }
        litryn_publishing_lua_values_destroy(standing);
        if (r == LITRYN_OK && shown.outcome == LITRYN_PUBLISHING_READY)
        {
            litryn_publishing_report_destroy(&report);
            report = shown;
        }
        else
        {
            litryn_publishing_report_destroy(&shown);
        }
    }
    if (r == LITRYN_OK)
    {
        *out = report;
    }
    else
    {
        litryn_publishing_report_destroy(&report);
    }
    return r;
}
