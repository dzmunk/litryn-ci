#include <inttypes.h>
#include <stdio.h>
#include <time.h>

#include "authored_internal.h"
#include "litryn/version.h"

typedef struct counting_allocator
{
    size_t calls;
    size_t releases;
    size_t live_bytes;
    size_t peak_bytes;
} counting_allocator;

static void *count_allocate(void *user, size_t size, size_t alignment)
{
    counting_allocator *counter = (counting_allocator *)user;
    void *memory = NULL;
    if (size > SIZE_MAX - counter->live_bytes ||
        litryn_allocate(litryn_allocator_system(), size, alignment, &memory) != LITRYN_OK)
    {
        return NULL;
    }
    ++counter->calls;
    counter->live_bytes += size;
    if (counter->live_bytes > counter->peak_bytes)
    {
        counter->peak_bytes = counter->live_bytes;
    }
    return memory;
}

static void count_deallocate(void *user, void *memory, size_t size, size_t alignment)
{
    counting_allocator *counter = (counting_allocator *)user;
    if (memory == NULL)
    {
        return;
    }
    ++counter->releases;
    counter->live_bytes -= size;
    litryn_deallocate(litryn_allocator_system(), memory, size, alignment);
}

static litryn_allocator make_allocator(counting_allocator *counter)
{
    const litryn_allocator allocator = {counter, count_allocate, count_deallocate};
    return allocator;
}

static bool succeeded(litryn_result result)
{
    if (result != LITRYN_OK)
    {
        fprintf(stderr, "Benchmark failed: %s\n", litryn_result_string(result));
        return false;
    }
    return true;
}

static litryn_authored_builder_links origin_links(const litryn_u32 *origin)
{
    litryn_authored_builder_links links = {0};
    links.origins = origin;
    links.origin_count = 1;
    return links;
}

static bool begin_builder(litryn_authored_builder *builder, litryn_allocator allocator,
                          size_t source_length, litryn_u32 *out_origin, litryn_u32 *out_insertion,
                          litryn_authored_name *out_name)
{
    litryn_u32 source;
    litryn_u32 group;
    litryn_u32 segment;
    if (!succeeded(litryn_authored_builder_init(builder, allocator)))
    {
        return false;
    }
    if (!succeeded(litryn_authored_builder_add_source(
            builder, (litryn_authored_source_entry){{UINT64_C(1)}, 1, source_length}, &source)) ||
        !succeeded(
            litryn_authored_builder_add_origin_group(builder, source, 0, source_length, &group)) ||
        !succeeded(litryn_authored_builder_add_origin(
            builder, group, 0, source_length, LITRYN_AUTHORED_ORIGIN_WHOLE, 0, out_origin)) ||
        !succeeded(litryn_authored_builder_add_origin(builder, group, source_length, 0,
                                                      LITRYN_AUTHORED_ORIGIN_INSERTION_POINT, 0,
                                                      out_insertion)) ||
        !succeeded(litryn_authored_builder_add_origin(builder, group, 0, source_length == 0 ? 0 : 1,
                                                      LITRYN_AUTHORED_ORIGIN_NAME_SEGMENT, 0,
                                                      &segment)) ||
        !succeeded(litryn_authored_builder_add_name(builder, &segment, 1, out_name)))
    {
        litryn_authored_builder_destroy(builder);
        return false;
    }
    return true;
}

static bool finish_builder(litryn_authored_builder *builder, const litryn_authored_handle *children,
                           size_t child_count, litryn_u32 origin,
                           litryn_authored_result **out_result)
{
    litryn_authored_handle content;
    litryn_authored_handle document;
    litryn_authored_reference body;
    litryn_authored_builder_links links = origin_links(&origin);
    links.children = children;
    links.child_count = child_count;
    if (!succeeded(
            litryn_authored_builder_add_plain(builder, LITRYN_AUTHORED_CONTENT, &links, &content)))
    {
        return false;
    }
    body = (litryn_authored_reference){LITRYN_AUTHORED_REFERENCE_ROOT_CONTENT, content};
    links = origin_links(&origin);
    links.children = &content;
    links.child_count = 1;
    links.references = &body;
    links.reference_count = 1;
    return succeeded(litryn_authored_builder_add_document(
               builder, (litryn_authored_document_payload){0}, &links, &document)) &&
           succeeded(litryn_authored_builder_set_root(builder, document)) &&
           succeeded(litryn_authored_builder_finish(builder, out_result));
}

static bool build_plain(litryn_allocator allocator, size_t length,
                        litryn_authored_result **out_result)
{
    litryn_authored_builder builder;
    litryn_authored_handle text;
    litryn_authored_handle paragraph;
    litryn_authored_fragment_record fragment;
    litryn_authored_builder_links links;
    litryn_authored_name name;
    litryn_u32 origin;
    litryn_u32 insertion;
    bool success = false;
    if (!begin_builder(&builder, allocator, length, &origin, &insertion, &name))
    {
        return false;
    }
    (void)insertion;
    (void)name;
    fragment = (litryn_authored_fragment_record){origin, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                 LITRYN_AUTHORED_TEXT_LITERAL_BYTES};
    links = origin_links(&origin);
    if (!succeeded(litryn_authored_builder_add_text(&builder, &fragment, 1, &links, &text)))
    {
        goto done;
    }
    links = origin_links(&origin);
    links.children = &text;
    links.child_count = 1;
    if (!succeeded(litryn_authored_builder_add_plain(&builder, LITRYN_AUTHORED_PARAGRAPH, &links,
                                                     &paragraph)))
    {
        goto done;
    }
    success = finish_builder(&builder, &paragraph, 1, origin, out_result);
done:
    litryn_authored_builder_destroy(&builder);
    return success;
}

static bool build_inline(litryn_allocator allocator, size_t count,
                         litryn_authored_result **out_result)
{
    litryn_authored_builder builder;
    litryn_authored_handle *children = NULL;
    litryn_authored_name name;
    litryn_u32 origin;
    litryn_u32 insertion;
    size_t bytes;
    bool success = false;
    if (count == 0 || count > SIZE_MAX / sizeof(*children))
    {
        return false;
    }
    bytes = count * sizeof(*children);
    if (!succeeded(litryn_allocate(allocator, bytes, _Alignof(litryn_authored_handle),
                                   (void **)&children)) ||
        !begin_builder(&builder, allocator, count, &origin, &insertion, &name))
    {
        litryn_deallocate(allocator, children, bytes, _Alignof(litryn_authored_handle));
        return false;
    }
    (void)insertion;
    (void)name;
    for (size_t index = 0; index < count; ++index)
    {
        litryn_authored_fragment_record fragment = {origin, LITRYN_AUTHORED_INDEX_NONE, 0,
                                                    index % 7 == 0
                                                        ? LITRYN_AUTHORED_TEXT_ESCAPED_PUNCTUATION
                                                        : LITRYN_AUTHORED_TEXT_LITERAL_BYTES};
        litryn_authored_handle text;
        litryn_authored_builder_links links = origin_links(&origin);
        if (!succeeded(litryn_authored_builder_add_text(&builder, &fragment, 1, &links, &text)))
        {
            goto done;
        }
        links.children = &text;
        links.child_count = 1;
        if (!succeeded(litryn_authored_builder_add_plain(
                &builder, index % 2 == 0 ? LITRYN_AUTHORED_EMPHASIS : LITRYN_AUTHORED_STRONG,
                &links, &children[index])))
        {
            goto done;
        }
    }
    success = finish_builder(&builder, children, count, origin, out_result);
done:
    litryn_authored_builder_destroy(&builder);
    litryn_deallocate(allocator, children, bytes, _Alignof(litryn_authored_handle));
    return success;
}

static bool build_errors(litryn_allocator allocator, size_t count,
                         litryn_authored_result **out_result)
{
    litryn_authored_builder builder;
    litryn_authored_handle *children = NULL;
    litryn_authored_name name;
    litryn_u32 origin;
    litryn_u32 insertion;
    size_t bytes;
    bool success = false;
    if (count == 0 || count > SIZE_MAX / sizeof(*children))
    {
        return false;
    }
    bytes = count * sizeof(*children);
    if (!succeeded(litryn_allocate(allocator, bytes, _Alignof(litryn_authored_handle),
                                   (void **)&children)) ||
        !begin_builder(&builder, allocator, count, &origin, &insertion, &name))
    {
        litryn_deallocate(allocator, children, bytes, _Alignof(litryn_authored_handle));
        return false;
    }
    (void)name;
    for (size_t index = 0; index < count; ++index)
    {
        litryn_authored_builder_issue issue = {LITRYN_AUTHORED_ISSUE_SYNTAX, (litryn_u32)index,
                                               insertion};
        litryn_authored_builder_links links = origin_links(&insertion);
        links.issues = &issue;
        links.issue_count = 1;
        links.flags = LITRYN_AUTHORED_NODE_ERROR | LITRYN_AUTHORED_NODE_INCOMPLETE;
        if (!succeeded(litryn_authored_builder_add_missing(
                &builder,
                (litryn_authored_missing_payload){LITRYN_AUTHORED_MISSING_VALUE, false, 0}, &links,
                &children[index])))
        {
            goto done;
        }
    }
    success = finish_builder(&builder, children, count, origin, out_result);
done:
    litryn_authored_builder_destroy(&builder);
    litryn_deallocate(allocator, children, bytes, _Alignof(litryn_authored_handle));
    return success;
}

static litryn_u64 traverse(const litryn_authored_result *result)
{
    litryn_u64 checksum = 0;
    for (size_t index = 0; index < litryn_authored_result_node_count(result); ++index)
    {
        litryn_authored_handle node = {(litryn_u32)index};
        litryn_authored_node_info info;
        if (litryn_authored_result_node(result, node, &info) != LITRYN_OK)
        {
            return UINT64_MAX;
        }
        checksum += (litryn_u64)info.kind + info.child_count + info.entry_count +
                    info.reference_count + info.origin_count + info.issue_count;
        for (size_t child = 0; child < info.child_count; ++child)
        {
            litryn_authored_handle target;
            if (litryn_authored_result_child(result, node, child, &target) != LITRYN_OK)
            {
                return UINT64_MAX;
            }
            checksum += target.index;
        }
        for (size_t entry = 0; entry < info.entry_count; ++entry)
        {
            litryn_authored_entry relation;
            if (litryn_authored_result_entry(result, node, entry, &relation) != LITRYN_OK)
            {
                return UINT64_MAX;
            }
            checksum += relation.target.index + (litryn_u64)relation.kind;
        }
    }
    return checksum;
}

typedef bool (*build_case_fn)(litryn_allocator allocator, size_t amount,
                              litryn_authored_result **out_result);

static bool run_case(const char *name, build_case_fn build, size_t amount)
{
    counting_allocator counter = {0};
    litryn_allocator allocator = make_allocator(&counter);
    litryn_authored_result *result = NULL;
    litryn_authored_measurement measurement;
    clock_t build_start = clock();
    clock_t build_finish;
    clock_t traverse_start;
    clock_t traverse_finish;
    litryn_u64 checksum;
    size_t published_bytes;
    if (!build(allocator, amount, &result))
    {
        return false;
    }
    build_finish = clock();
    published_bytes = counter.live_bytes;
    measurement = litryn_authored_measure(result);
    traverse_start = clock();
    checksum = traverse(result);
    traverse_finish = clock();
    printf("%-20s nodes=%zu fragments=%zu origins=%zu ownership=%zu "
           "refs=%zu issues=%zu blocks=%zu metadata=%zu live=%zu peak=%zu "
           "allocs=%zu build=%.6f traverse=%.6f checksum=%" PRIu64 "\n",
           name, measurement.nodes, measurement.text_fragments + measurement.string_fragments,
           measurement.origins, measurement.ownership_relations, measurement.reference_relations,
           measurement.issues, measurement.allocated_blocks, measurement.minimum_payload_bytes,
           published_bytes, counter.peak_bytes, counter.calls,
           (double)(build_finish - build_start) / (double)CLOCKS_PER_SEC,
           (double)(traverse_finish - traverse_start) / (double)CLOCKS_PER_SEC, checksum);
    litryn_authored_result_destroy(result);
    return checksum != UINT64_MAX && counter.live_bytes == 0 && counter.calls == counter.releases;
}

int main(void)
{
    printf("Litryn %s authored storage (%s)\n", litryn_version_string(), litryn_build_compiler());
    return run_case("1 MiB plain", build_plain, (size_t)1 * 1024 * 1024) &&
                   run_case("10 MiB plain", build_plain, (size_t)10 * 1024 * 1024) &&
                   run_case("inline-heavy", build_inline, 50000) &&
                   run_case("error-heavy", build_errors, 50000)
               ? 0
               : 1;
}
