#include "semantic_index.h"
#include <string.h>

#define TRY(expr) \
    do \
    { \
        const litryn_result status_ = (expr); \
        if (status_ != LITRYN_OK) \
            return status_; \
    } while (0)

litryn_result litryn_semantic_options_read(const litryn_source *source, litryn_source_id id,
                                           const litryn_authored_result *authored,
                                           litryn_authored_handle node, size_t entries,
                                           litryn_authored_handle *subject,
                                           const litryn_semantic_option *options, size_t count)
{
    if (subject)
    {
        *subject = litryn_authored_handle_null();
    }
    for (size_t j = 0; j < count; ++j)
    {
        *options[j].value = litryn_authored_handle_null();
    }
    size_t remaining = count;
    for (size_t i = 0; i < entries && (remaining || subject); ++i)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(authored, node, i, &entry));
        if (entry.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT)
        {
            continue;
        }
        litryn_authored_node_info argument;
        TRY(litryn_authored_result_node(authored, entry.target, &argument));
        if (subject)
        {
            /* Only the first argument can supply a subject, never a named binding. */
            if (argument.kind == LITRYN_AUTHORED_POSITIONAL_ARGUMENT && argument.entry_count == 1)
            {
                litryn_authored_entry value;
                TRY(litryn_authored_result_entry(authored, entry.target, 0, &value));
                *subject = value.target;
            }
            subject = NULL;
        }
        if (!remaining || argument.kind != LITRYN_AUTHORED_BINDING || argument.entry_count != 1)
        {
            continue;
        }
        litryn_authored_name name;
        size_t segments;
        TRY(litryn_authored_result_name(authored, entry.target, &name));
        TRY(litryn_authored_result_name_segment_count(authored, name, &segments));
        if (segments != 1)
        {
            continue;
        }
        litryn_authored_origin segment;
        TRY(litryn_authored_result_name_segment(authored, name, 0, &segment));
        char bytes[32];
        if (segment.length >= sizeof(bytes))
        {
            continue;
        }
        bool copied = false;
        for (size_t j = 0; j < count; ++j)
        {
            const litryn_semantic_option *option = &options[j];
            if (litryn_authored_handle_is_valid(*option->value) ||
                strlen(option->name) != segment.length)
            {
                continue;
            }
            if (!copied)
            {
                TRY(litryn_authored_result_copy_origin(authored, &segment, id, source, bytes));
                copied = true;
            }
            if (!memcmp(bytes, option->name, segment.length))
            {
                litryn_authored_entry value;
                litryn_authored_node_info written;
                TRY(litryn_authored_result_entry(authored, entry.target, 0, &value));
                TRY(litryn_authored_result_node(authored, value.target, &written));
                if (written.kind != LITRYN_AUTHORED_MISSING)
                {
                    *option->value = value.target;
                    --remaining;
                }
            }
        }
    }
    return LITRYN_OK;
}

litryn_result litryn_semantic_option_value(const litryn_source *source, litryn_source_id id,
                                           const litryn_authored_result *authored,
                                           litryn_authored_handle node, const char *key,
                                           litryn_authored_handle *out)
{
    litryn_authored_node_info info;
    TRY(litryn_authored_result_node(authored, node, &info));
    const bool subject = !strcmp(key, "id") || !strcmp(key, "target") || !strcmp(key, "file");
    const litryn_semantic_option option = {key, out};
    return litryn_semantic_options_read(source, id, authored, node, info.entry_count,
                                        subject ? out : NULL, &option, subject ? 0 : 1);
}
