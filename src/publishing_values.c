/* Values read from declarations: Lua values and calls, colours, gradients, lines, lists,
 * quantities, tab stops, areas, frame paint, furniture and outlines, bound inputs, numbering,
 * pages, paper and sequences. */
#include "authored_value.h"
#include "color_value.h"
#include "command_value.h"
#include "library.h"
#include "litryn/vector.h"
#include "publishing_internal.h"
#include "utf8.h"
#include "value_matrix.h"
#include <limits.h>
#include <string.h>

typedef struct lua_pending
{
    size_t entry;
    litryn_publishing_lua_miss miss;
    litryn_command_binding *bound;
    bool waits; /* For its answer. */
} lua_pending;

void litryn_publishing_lua_record(litryn_publishing_lua_values *t)
{
    t->record = true;
}

void litryn_publishing_lua_freeze(litryn_publishing_lua_values *t)
{
    t->frozen = true;
}

bool litryn_publishing_lua_recording(const litryn_publishing_lua_values *t)
{
    return t && t->record && !t->frozen;
}

bool litryn_publishing_lua_frozen(const litryn_publishing_lua_values *t)
{
    return t && t->frozen;
}

/* The refusal at `at` of the call an entry holds, which met a limit. */
typedef struct lua_limit
{
    size_t entry;
    litryn_authored_origin at;
} lua_limit;

void litryn_publishing_lua_values_stand_in(litryn_publishing_lua_values *t)
{
    if (t)
    {
        t->stand_ins = true;
    }
}

litryn_result litryn_publishing_lua_values_create(litryn_allocator allocator,
                                                  litryn_publishing_lua_values **out)
{
    if (!litryn_allocator_is_valid(allocator) || !out)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_publishing_lua_values *t = NULL;
    TRY(litryn_allocate(allocator, sizeof(*t), _Alignof(litryn_publishing_lua_values),
                        (void **)&t));
    *t = (litryn_publishing_lua_values){.allocator = allocator};
    litryn_held_names_init(&t->names, allocator);
    litryn_result r = litryn_vector_init(&t->keys, allocator, 1, 1);
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t->entries, allocator, sizeof(lua_entry), _Alignof(lua_entry));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t->misses, allocator, sizeof(lua_pending), _Alignof(lua_pending));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t->texts, allocator, 1, 1);
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t->stopped, allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (r == LITRYN_OK)
    {
        r = litryn_vector_init(&t->limits, allocator, sizeof(lua_limit), _Alignof(lua_limit));
    }
    if (r != LITRYN_OK)
    {
        litryn_publishing_lua_values_destroy(t);
        return r;
    }
    *out = t;
    return LITRYN_OK;
}

/* What a build found no value for names nodes of the authored result it read: another build finds
 * it anew. */
static void lua_forget(litryn_publishing_lua_values *t)
{
    lua_pending *misses = t->misses.data;
    for (size_t i = 0; i < t->misses.length; ++i)
    {
        ((lua_entry *)t->entries.data)[misses[i].entry].missed = false;
        litryn_command_binding_destroy(misses[i].bound);
    }
    t->misses.length = 0;
    t->waiting = 0;
}

void litryn_publish_lua_read(litryn_publishing_lua_values *t)
{
    if (t)
    {
        lua_forget(t);
        ++t->reading;
        t->stopped.length = t->limits.length = 0;
    }
}

/* Whether the command the first `length` bytes of `key` name is entry `e`'s. */
static bool lua_command_is(const litryn_publishing_lua_values *t, const lua_entry *e,
                           const unsigned char *key, size_t length)
{
    return e->command == length &&
           !memcmp((const unsigned char *)t->keys.data + e->key, key, length);
}

litryn_result litryn_publish_lua_stop(litryn_publishing_lua_values *t, litryn_authored_origin at)
{
    const lua_limit *limits = t->limits.data;
    size_t i = t->limits.length;
    while (i && !litryn_authored_origin_same(limits[i - 1].at, at))
    {
        --i;
    }
    /* One refused where a library's artwork or a value reads it is told where that is used. */
    i = i ? i : t->limits.length;
    return i ? litryn_vector_append(&t->stopped, &limits[i - 1].entry, 1) : LITRYN_OK;
}

void litryn_publishing_lua_values_destroy(litryn_publishing_lua_values *t)
{
    if (!t)
    {
        return;
    }
    lua_forget(t);
    litryn_held_names_destroy(&t->names);
    const lua_entry *entries = t->entries.data;
    for (size_t i = 0; t->record && i < t->entries.length; ++i)
    {
        litryn_content_destroy(entries[i].content);
    }
    litryn_vector_destroy(&t->keys);
    litryn_vector_destroy(&t->entries);
    litryn_vector_destroy(&t->misses);
    litryn_vector_destroy(&t->texts);
    litryn_vector_destroy(&t->stopped);
    litryn_vector_destroy(&t->limits);
    if (t->slots)
    {
        litryn_deallocate(t->allocator, t->slots, t->capacity * sizeof(size_t), _Alignof(size_t));
    }
    litryn_deallocate(t->allocator, t, sizeof(*t), _Alignof(litryn_publishing_lua_values));
}

size_t litryn_publishing_lua_values_misses(const litryn_publishing_lua_values *t)
{
    return t ? t->misses.length : 0;
}

size_t litryn_publishing_lua_values_count(const litryn_publishing_lua_values *t)
{
    return t ? t->answered : 0;
}

bool litryn_publishing_lua_values_waiting(const litryn_publishing_lua_values *t, size_t index)
{
    return t && index < t->misses.length && ((const lua_pending *)t->misses.data)[index].waits;
}

litryn_result litryn_publishing_lua_values_miss(const litryn_publishing_lua_values *t, size_t index,
                                                litryn_publishing_lua_miss *out)
{
    if (!t || !out || index >= t->misses.length)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = ((const lua_pending *)t->misses.data)[index].miss;
    return LITRYN_OK;
}

litryn_result litryn_publishing_lua_values_answer(litryn_publishing_lua_values *t, size_t index,
                                                  litryn_publishing_lua_answer answer,
                                                  litryn_quantity value)
{
    if (!litryn_publishing_lua_values_waiting(t, index) || answer > LITRYN_PUBLISHING_LUA_LIMIT)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    lua_pending *misses = t->misses.data;
    lua_entry *entries = t->entries.data;
    lua_entry *e = entries + misses[index].entry;
    ++t->answered;
    e->answer = (unsigned)answer;
    e->value = value;
    misses[index].waits = false;
    --t->waiting;
    const unsigned char *command = (const unsigned char *)t->keys.data + e->key;
    for (size_t i = index + 1; answer == LITRYN_PUBLISHING_LUA_LIMIT && i < t->misses.length; ++i)
    {
        if (misses[i].waits && lua_command_is(t, entries + misses[i].entry, command, e->command))
        {
            misses[i].waits = false; /* The next build meets it behind that limit, or anew. */
            --t->waiting;
        }
    }
    if (!t->waiting)
    {
        lua_forget(t);
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_lua_values_draw(litryn_publishing_lua_values *t, size_t index,
                                                litryn_publishing_lua_answer answer,
                                                const unsigned char *spelling, size_t length)
{
    if (!litryn_publishing_lua_values_waiting(t, index) || answer > LITRYN_PUBLISHING_LUA_LIMIT ||
        !(((const lua_pending *)t->misses.data)[index].miss.visual ||
          ((const lua_pending *)t->misses.data)[index].miss.spelled) ||
        (length && !spelling))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    const size_t at = t->texts.length;
    if (answer == LITRYN_PUBLISHING_LUA_VALUE && length)
    {
        TRY(litryn_vector_append(&t->texts, spelling, length));
    }
    lua_entry *e =
        (lua_entry *)t->entries.data + ((const lua_pending *)t->misses.data)[index].entry;
    e->text = at;
    e->text_length = answer == LITRYN_PUBLISHING_LUA_VALUE ? length : 0;
    return litryn_publishing_lua_values_answer(t, index, answer, (litryn_quantity){0});
}

static litryn_result lua_key_bytes(litryn_vector *key, const void *bytes, size_t length)
{
    return length ? litryn_vector_append(key, bytes, length) : LITRYN_OK;
}

static litryn_result lua_key_rational(litryn_vector *key, litryn_quantity_rational r)
{
    unsigned char bytes[17];
    for (unsigned i = 0; i < 8; ++i)
    {
        bytes[i] = (unsigned char)(r.numerator >> (8 * i));
        bytes[8 + i] = (unsigned char)(r.denominator >> (8 * i));
    }
    bytes[16] = r.negative;
    return lua_key_bytes(key, bytes, sizeof(bytes));
}

/* The exact bound call: its library and name, `*named` bytes, and each input's type, presence and
 * value. Lengths, strings and names are prefixed, so no two calls share a key. */
static litryn_result lua_key(litryn_vector *key, const char *library, const char *command,
                             const litryn_command_binding *bound, size_t *named)
{
    TRY(lua_key_bytes(key, library, strlen(library) + 1));
    TRY(lua_key_bytes(key, command, strlen(command) + 1));
    *named = strlen(library) + strlen(command) + 2;
    for (size_t i = 0; i < litryn_command_binding_count(bound); ++i)
    {
        litryn_command_field field;
        litryn_command_input input;
        TRY(litryn_command_binding_input(bound, i, &field, &input));
        const unsigned char head[2] = {(unsigned char)field.type, (unsigned char)input.presence};
        TRY(lua_key_bytes(key, head, sizeof(head)));
        if (input.presence == LITRYN_COMMAND_ABSENT || field.type == LITRYN_COMMAND_CONTENT)
        {
            continue;
        }
        if (field.type == LITRYN_COMMAND_BOOLEAN)
        {
            const unsigned char b = input.value.as.boolean;
            TRY(lua_key_bytes(key, &b, 1));
        }
        else if (litryn_command_type_bytes(field.type))
        {
            const litryn_quantity_rational length = {input.value.as.string.length, 1, false};
            TRY(lua_key_rational(key, length));
            TRY(lua_key_bytes(key, input.value.as.string.data, input.value.as.string.length));
        }
        else
        {
            const litryn_quantity q = input.value.as.quantity;
            const unsigned char kind = (unsigned char)q.kind;
            TRY(lua_key_bytes(key, &kind, 1));
            TRY(lua_key_rational(key, q.kind == LITRYN_QUANTITY_LENGTH ? q.as.length.absolute
                                                                       : q.as.scalar));
            if (q.kind == LITRYN_QUANTITY_LENGTH)
            {
                TRY(lua_key_rational(key, q.as.length.em));
            }
        }
    }
    return LITRYN_OK;
}

static litryn_u64 lua_hash(const unsigned char *bytes, size_t length)
{
    litryn_u64 h = 14695981039346656037u;
    for (size_t i = 0; i < length; ++i)
    {
        h = (h ^ bytes[i]) * 1099511628211u;
    }
    return h;
}

static size_t lua_find(const litryn_publishing_lua_values *t, const unsigned char *key,
                       size_t length, litryn_u64 hash)
{
    if (!t->capacity)
    {
        return SIZE_MAX;
    }
    const lua_entry *entries = t->entries.data;
    for (size_t at = (size_t)hash & (t->capacity - 1);; at = (at + 1) & (t->capacity - 1))
    {
        if (!t->slots[at])
        {
            return SIZE_MAX;
        }
        const lua_entry *e = entries + t->slots[at] - 1;
        if (e->hash == hash && e->length == length &&
            !memcmp((const unsigned char *)t->keys.data + e->key, key, length))
        {
            return t->slots[at] - 1;
        }
    }
}

static void lua_slot(litryn_publishing_lua_values *t, size_t entry)
{
    const lua_entry *e = (const lua_entry *)t->entries.data + entry;
    size_t at = (size_t)e->hash & (t->capacity - 1);
    while (t->slots[at])
    {
        at = (at + 1) & (t->capacity - 1);
    }
    t->slots[at] = entry + 1;
}

/* A new pending entry for a key the table lacks, its first `command` bytes the command's, the slots
 * grown to stay at most half full. */
static litryn_result lua_insert(litryn_publishing_lua_values *t, size_t key, size_t length,
                                size_t command, litryn_u64 hash, size_t *out)
{
    if ((t->entries.length + 1) * 2 > t->capacity)
    {
        const size_t capacity = t->capacity ? t->capacity * 2 : 16;
        if (capacity > SIZE_MAX / sizeof(size_t))
        {
            return LITRYN_ERROR_LIMIT;
        }
        size_t *slots = NULL;
        TRY(litryn_allocate(t->allocator, capacity * sizeof(size_t), _Alignof(size_t),
                            (void **)&slots));
        memset(slots, 0, capacity * sizeof(size_t));
        if (t->slots)
        {
            litryn_deallocate(t->allocator, t->slots, t->capacity * sizeof(size_t),
                              _Alignof(size_t));
        }
        t->slots = slots;
        t->capacity = capacity;
        for (size_t i = 0; i < t->entries.length; ++i)
        {
            lua_slot(t, i);
        }
    }
    const lua_entry e = {
        .key = key, .length = length, .command = command, .hash = hash, .answer = LUA_PENDING};
    TRY(litryn_vector_append(&t->entries, &e, 1));
    lua_slot(t, t->entries.length - 1);
    *out = t->entries.length - 1;
    return LITRYN_OK;
}

/* No option command has the empty name. Text adds the spelling of the whole call, including
 * Content. A page number can yield a field in text or a specific label in a decoration.
 * Only a command that asked for it depends on this distinction. */
enum
{
    TEXT_ANYWHERE,
    TEXT_LABEL,
    TEXT_FIELD,
    TEXT_SETUP
};

static litryn_result content_answer(litryn_publishing_lua_values *t, litryn_publishing_lua_text *q,
                                    unsigned char ask, size_t start, bool *stored)
{
    size_t named = 0;
    TRY(lua_key(&t->keys, q->library, "", q->bound, &named));
    TRY(lua_key_bytes(&t->keys, &ask, 1));
    if (ask == TEXT_LABEL)
    {
        TRY(lua_key_bytes(&t->keys, q->label, strlen(q->label) + 1));
    }
    if (q->whole.length > SIZE_MAX - t->keys.length)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    if (ask != TEXT_SETUP)
    {
        TRY(litryn_vector_reserve(&t->keys, t->keys.length + q->whole.length));
        TRY(litryn_authored_result_copy_origin(q->authored, &q->whole, q->id, q->source,
                                               (unsigned char *)t->keys.data + t->keys.length));
        t->keys.length += q->whole.length;
    }
    const unsigned char *key = (const unsigned char *)t->keys.data + start;
    const size_t length = t->keys.length - start;
    const litryn_u64 hash = lua_hash(key, length);
    size_t index = lua_find(t, key, length, hash);
    if (index == SIZE_MAX)
    {
        if (t->frozen)
        {
            return LITRYN_OK;
        }
        TRY(lua_insert(t, start, length, named, hash, &index));
        *stored = true;
        lua_entry *e = (lua_entry *)t->entries.data + index;
        if (q->error.message)
        {
            litryn_publishing_lua_error error = q->error;
            TRY(litryn_held_names_hold(&t->names, error.message, error.length, &error.message));
            e->error = error;
        }
        else
        {
            TRY(litryn_content_copy(t->allocator, q->content, NULL, NULL, NULL, &e->content));
        }
    }
    else if (t->frozen)
    {
        const lua_entry *e = (const lua_entry *)t->entries.data + index;
        q->content = e->content;
        q->error = e->error;
        q->page_label = ask == TEXT_LABEL;
        q->page_field = ask == TEXT_FIELD;
    }
    return LITRYN_OK;
}

litryn_result litryn_publishing_lua_content(litryn_publishing_lua_values *t,
                                            litryn_publishing_lua_text *q)
{
    if (!t || !t->record)
    {
        return LITRYN_OK;
    }
    const size_t start = t->keys.length;
    bool stored = false;
    const unsigned char ask = !q->bound       ? TEXT_SETUP
                              : q->page_label ? TEXT_LABEL
                              : q->page_field ? TEXT_FIELD
                                              : TEXT_ANYWHERE;
    litryn_result r = content_answer(t, q, ask, start, &stored);
    if (t->frozen && r == LITRYN_OK && q->bound && !q->content && !q->error.message)
    {
        t->keys.length = start;
        r = content_answer(t, q, q->decoration ? TEXT_LABEL : TEXT_FIELD, start, &stored);
    }
    if (!stored)
    {
        t->keys.length = start;
    }
    return r;
}

/* A value function's call in a field, `\\gutter(2)` or `\\house.gutter(2)`: the document's
 * declarations, or those of the library its qualifier names. */
litryn_result litryn_publish_call_value(const litryn_publishing *graph, const litryn_source *source,
                                        litryn_source_id id, const litryn_authored_result *authored,
                                        litryn_authored_handle invocation,
                                        const litryn_quantity_names *names,
                                        litryn_flow_budget *budget, bool visual,
                                        litryn_command_value_report *out)
{
    litryn_command_value_request r = {
        .names = names,
        .visual = visual,
        .source = source,
        .source_id = id,
        .authored = authored,
        .invocation = invocation,
        .manifest = graph->commands,
        .declaring_source = source,
        .declaring_id = id,
        .declaring_authored = authored,
        .limits = {.bytes = 1048576, .visits = 1048576, .depth = 1024, .storage_bytes = 4194304}};
    litryn_authored_construct_info construct;
    TRY(litryn_authored_result_construct(authored, invocation, &construct));
    size_t segments = 0;
    if (construct.has_name)
    {
        TRY(litryn_authored_result_name_segment_count(authored, construct.name, &segments));
    }
    /* `\\house.note`, or `\\note` in a library's artwork: the library's command. */
    litryn_authored_origin qualifier = {0};
    if (segments)
    {
        TRY(litryn_authored_result_name_segment(authored, construct.name, 0, &qualifier));
    }
    const char *in_library = segments == 1 ? litryn_publishing_library_at(graph, qualifier) : NULL;
    if (segments == 2 || in_library)
    {
        litryn_spelling name;
        litryn_spelling_init(&name, graph->allocator);
        r.manifest = NULL;
        litryn_result status = LITRYN_OK;
        if (in_library)
        {
            status = litryn_spelling_add(&name, in_library);
        }
        else
        {
            char *at = NULL;
            status = litryn_spelling_extend(&name, qualifier.length, &at);
            if (status == LITRYN_OK)
            {
                status = litryn_authored_result_copy_origin(authored, &qualifier, id, source, at);
            }
        }
        const litryn_publishing_use *uses = graph->uses.data;
        for (size_t i = 0; status == LITRYN_OK && i < graph->uses.length; ++i)
        {
            if (!strcmp(uses[i].library, name.bytes))
            {
                const litryn_library_view library = litryn_library_module_view(uses[i].module);
                r.qualified = !in_library;
                r.manifest = library.manifest;
                r.declaring_source = library.source;
                r.declaring_id = library.source_id;
                r.declaring_authored = library.authored;
            }
        }
        litryn_spelling_destroy(&name);
        TRY(status);
    }
    if (r.manifest == NULL)
    {
        *out = (litryn_command_value_report){.outcome = LITRYN_COMMAND_VALUE_UNKNOWN,
                                             .declaration = SIZE_MAX};
        return LITRYN_OK;
    }
    return litryn_command_value_evaluate(graph->allocator, &r, budget, out);
}

/* A name or call in a call's arguments, noting where the first of them read a Lua value. */
litryn_result litryn_publish_argument_name(void *user, litryn_authored_handle symbol,
                                           litryn_quantity_outcome *outcome, litryn_quantity *value,
                                           bool *contextual)
{
    collector *c = user;
    const size_t before = c->lua_reads;
    TRY(litryn_publish_collector_name(user, symbol, outcome, value, contextual));
    if (c->lua_reads != before && !c->lua_argument_set)
    {
        TRY(litryn_publish_whole(c, symbol, &c->lua_argument));
        c->lua_argument_set = true;
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_argument_call(void *user, litryn_authored_handle invocation,
                                           litryn_quantity_outcome *outcome, litryn_quantity *value,
                                           bool *contextual)
{
    collector *c = user;
    const size_t before = c->lua_reads;
    TRY(litryn_publish_collector_call(user, invocation, outcome, value, contextual));
    if (c->lua_reads != before && !c->lua_argument_set)
    {
        TRY(litryn_publish_whole(c, invocation, &c->lua_argument));
        c->lua_argument_set = true;
    }
    return LITRYN_OK;
}

/* Takes entry `entry` for the call at `here`, unless its Lua gave no value: refused then as that
 * says, a `visual` one's that is no visual as a visual command's. */
static litryn_result lua_take(collector *c, size_t entry, litryn_authored_origin here, bool visual)
{
    litryn_publishing_lua_values *t = c->lua;
    lua_entry *e = (lua_entry *)t->entries.data + entry;
    e->taken = t->reading;
    if (e->answer == LUA_PENDING || e->answer == LITRYN_PUBLISHING_LUA_VALUE)
    {
        return LITRYN_OK;
    }
    if (e->answer == LITRYN_PUBLISHING_LUA_LIMIT)
    {
        const lua_limit limit = {.entry = entry, .at = here};
        TRY(litryn_vector_append(&t->limits, &limit, 1));
        return hinted(c, here, LITRYN_PUBLISHING_HINT_LUA_LIMIT);
    }
    return hinted(c, here,
                  e->answer == LITRYN_PUBLISHING_LUA_FAILED ? LITRYN_PUBLISHING_HINT_LUA_FAILED
                  : visual                                  ? LITRYN_PUBLISHING_HINT_LUA_VISUAL
                                                            : LITRYN_PUBLISHING_HINT_COMMAND_KIND);
}

/* Whether the call of a command with this key is not to be run: one before it in this reading was
 * told to have met a limit (SCRIPTING "Limits of one call"). What the reading took before that, but
 * the one that met it, stands. */
static bool lua_unrun(const litryn_publishing_lua_values *t, const unsigned char *key,
                      size_t command, const lua_entry *known)
{
    const size_t *stopped = t->stopped.data;
    bool found = false;
    for (size_t i = 0; !found && i < t->stopped.length; ++i)
    {
        found = lua_command_is(t, (const lua_entry *)t->entries.data + stopped[i], key, command);
    }
    return found &&
           !(known && known->taken == t->reading && known->answer != LITRYN_PUBLISHING_LUA_LIMIT);
}

/* The table's entry for a bound call, which it takes: keyed by its command's library, its name and
 * the exact values bound, pending or with its value; refused `here` where its Lua gave none, and
 * where it is not run. The build's first call of a pending one is a miss, shaped as `shape`. */
litryn_result litryn_publish_lua_lookup(collector *c, litryn_authored_handle invocation,
                                        litryn_authored_origin here, litryn_command_binding *bound,
                                        litryn_publishing_lua_miss shape, size_t *found)
{
    litryn_result status = LITRYN_OK;
    litryn_publishing_lua_values *t = c->lua;
    litryn_spelling library;
    litryn_spelling command;
    litryn_spelling_init(&library, c->model->allocator);
    litryn_spelling_init(&command, c->model->allocator);
    litryn_authored_construct_info construct;
    size_t segments = 0;
    status = litryn_authored_result_construct(c->authored, invocation, &construct);
    if (status == LITRYN_OK && construct.has_name)
    {
        status = litryn_authored_result_name_segment_count(c->authored, construct.name, &segments);
    }
    for (size_t i = 0; status == LITRYN_OK && i < segments && i < 2; ++i)
    {
        litryn_authored_origin o;
        litryn_spelling *into = segments == 2 && i == 0 ? &library : &command;
        char *at = NULL;
        status = litryn_authored_result_name_segment(c->authored, construct.name, i, &o);
        if (status == LITRYN_OK)
        {
            status = litryn_spelling_extend(into, o.length, &at);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_authored_result_copy_origin(c->authored, &o, c->model->id,
                                                        c->model->source, at);
        }
        /* `\\note` in a library's artwork is that library's. */
        const char *in_library =
            status == LITRYN_OK && segments == 1 ? litryn_publishing_library_at(c->model, o) : NULL;
        if (in_library)
        {
            status = litryn_spelling_add(&library, in_library);
        }
    }
    const size_t start = t->keys.length;
    size_t named = 0;
    if (status == LITRYN_OK)
    {
        status = lua_key(&t->keys, library.bytes, command.bytes, bound, &named);
    }
    size_t length = 0;
    litryn_u64 hash = 0;
    if (status == LITRYN_OK)
    {
        const unsigned char *key = (const unsigned char *)t->keys.data + start;
        length = t->keys.length - start;
        hash = lua_hash(key, length);
        *found = lua_find(t, key, length, hash);
        ++c->lua_reads;
    }
    const lua_entry *known = status == LITRYN_OK && *found != SIZE_MAX
                                 ? (const lua_entry *)t->entries.data + *found
                                 : NULL;
    if (status == LITRYN_OK && t->frozen && (!known || known->answer == LUA_PENDING))
    {
        c->report.origin = here;
        status = refuse(c, LITRYN_PUBLISHING_UNRUN, LITRYN_PUBLISHING_HINT_LUA_TRUST);
    }
    else if (status == LITRYN_OK &&
             lua_unrun(t, (const unsigned char *)t->keys.data + start, named, known))
    {
        c->report.origin = here;
        status = refuse(c, LITRYN_PUBLISHING_UNRUN, LITRYN_PUBLISHING_HINT_LUA_LIMIT);
    }
    else if (status == LITRYN_OK && (!known || (known->answer == LUA_PENDING && !known->missed)))
    {
        shape.invocation = invocation;
        shape.origin = here;
        shape.bound = bound;
        lua_pending miss = {.bound = bound, .miss = shape, .waits = true};
        status = litryn_held_names_copy(&t->names, library.bytes, &miss.miss.library);
        if (status == LITRYN_OK)
        {
            status = litryn_held_names_copy(&t->names, command.bytes, &miss.miss.command);
        }
        const litryn_publishing_use *uses = c->model->uses.data;
        for (size_t i = 0; library.length && i < c->model->uses.length; ++i)
        {
            miss.miss.module =
                strcmp(uses[i].library, library.bytes) ? miss.miss.module : uses[i].module;
        }
        /* Room for the miss first: an entry is never left pending with no miss to answer it. */
        if (status == LITRYN_OK)
        {
            status = litryn_vector_reserve(&t->misses, t->misses.length + 1);
        }
        if (known)
        {
            t->keys.length = start; /* An earlier build's miss: its key is held. */
        }
        else if (status == LITRYN_OK)
        {
            status = lua_insert(t, start, length, named, hash, found);
        }
        if (status == LITRYN_OK)
        {
            miss.entry = *found;
            status = litryn_vector_append(&t->misses, &miss, 1);
        }
        if (status == LITRYN_OK)
        {
            ((lua_entry *)t->entries.data)[miss.entry].missed = true;
            ++t->waiting;
            bound = NULL; /* The miss holds it. */
        }
    }
    else if (status == LITRYN_OK)
    {
        t->keys.length = start;
    }
    if (status != LITRYN_OK)
    {
        t->keys.length = start;
    }
    litryn_command_binding_destroy(bound);
    litryn_spelling_destroy(&library);
    litryn_spelling_destroy(&command);
    return status == LITRYN_OK ? lua_take(c, *found, here, shape.visual) : status;
}

/* A Lua-valued call, bound (LANGUAGE §9): its value from the caller's table, or a miss, which
 * gives a stand-in of its kind so the build goes on to find every other; the graph is then
 * refused. Its arguments are literal data or values no Lua computes, never em or percent. */
static litryn_result lua_call(collector *c, litryn_authored_handle invocation,
                              litryn_authored_origin here, litryn_command_value_report *report,
                              bool tainted, litryn_authored_origin tainted_at,
                              litryn_quantity *value)
{
    litryn_command_binding *bound = report->bound;
    report->bound = NULL;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; !tainted && i < litryn_command_binding_count(bound); ++i)
    {
        litryn_command_field field;
        litryn_command_input input;
        status = litryn_command_binding_input(bound, i, &field, &input);
        if (status != LITRYN_OK)
        {
            break;
        }
        const litryn_quantity q = input.value.as.quantity;
        if (input.presence == LITRYN_COMMAND_SUPPLIED && field.type >= LITRYN_COMMAND_SCALAR &&
            field.type <= LITRYN_COMMAND_ANGLE &&
            (q.kind == LITRYN_QUANTITY_RATIO ||
             (q.kind == LITRYN_QUANTITY_LENGTH && q.as.length.em.numerator != 0)))
        {
            tainted = true;
            tainted_at = input.value_origin;
        }
    }
    const litryn_quantity_kind kinds[] = {LITRYN_QUANTITY_SCALAR, LITRYN_QUANTITY_LENGTH,
                                          LITRYN_QUANTITY_RATIO, LITRYN_QUANTITY_ANGLE};
    if (status != LITRYN_OK || tainted || report->result < LITRYN_COMMAND_SCALAR ||
        report->result > LITRYN_COMMAND_ANGLE || !c->lua)
    {
        litryn_command_binding_destroy(bound);
        TRY(status);
        c->report.origin = tainted ? tainted_at : here;
        c->report.hint =
            tainted ? LITRYN_PUBLISHING_HINT_LUA_ARGUMENT
            : report->result < LITRYN_COMMAND_SCALAR || report->result > LITRYN_COMMAND_ANGLE
                ? LITRYN_PUBLISHING_HINT_COMMAND_KIND
            : c->module ? LITRYN_PUBLISHING_HINT_LUA_LIBRARY
                        : LITRYN_PUBLISHING_HINT_LUA_TRUST;
        return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, c->report.hint);
    }
    const litryn_quantity_kind kind = kinds[report->result - LITRYN_COMMAND_SCALAR];
    size_t entry;
    TRY(litryn_publish_lua_lookup(
        c, invocation, here, bound,
        (litryn_publishing_lua_miss){.kind = kind, .integer = report->result_integer}, &entry));
    const lua_entry *e = (const lua_entry *)c->lua->entries.data + entry;
    if (e->answer == LITRYN_PUBLISHING_LUA_VALUE)
    {
        *value = e->value;
        return LITRYN_OK;
    }
    litryn_publishing_lua_values *t = c->lua;
    if (!c->lua_missed)
    {
        c->lua_missed = true;
        c->lua_miss = here;
    }
    if (t->stand_ins)
    {
        TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_NEEDS_TRUST, here));
    }
    /* A stand-in of the declared kind: one, an inch, all of the basis, no turn. */
    *value = (litryn_quantity){.kind = kind};
    const litryn_quantity_rational one = {1, 1, false};
    const litryn_quantity_rational zero = {0, 1, false};
    if (kind == LITRYN_QUANTITY_LENGTH)
    {
        value->as.length = (litryn_quantity_length){one, zero};
    }
    else
    {
        value->as.scalar = kind == LITRYN_QUANTITY_ANGLE ? zero : one;
    }
    return LITRYN_OK;
}

#define SPELLED_SOURCE ((litryn_source_id){0x76616c75u})

void litryn_publish_spelled_enter(collector *c, size_t fragment, spelled_frame *held)
{
    litryn_publishing *m = c->model;
    *held = (spelled_frame){c->authored, m->authored,        m->source,  m->id,
                            m->revision, m->warnings.length, c->spelling};
    const litryn_library_fragment *f =
        (const litryn_library_fragment *)c->fragments.data + fragment;
    c->authored = m->authored = f->authored;
    m->source = f->source;
    m->id = SPELLED_SOURCE;
    m->revision = litryn_source_revision(f->source);
    c->spelling = held;
}

/* While a spelling is read, a value or record it names is resolved where that is written, the
 * document the spelling stands in: `*inner` holds the spelling's, which
 * litryn_publish_spelled_inner restores. */
void litryn_publish_spelled_home(collector *c, spelled_frame *inner)
{
    litryn_publishing *m = c->model;
    const spelled_frame *home = c->spelling;
    *inner = (spelled_frame){c->authored, m->authored, m->source, m->id, m->revision, 0, home};
    c->authored = home->authored;
    m->authored = home->association;
    m->source = home->source;
    m->id = home->id;
    m->revision = home->revision;
    c->spelling = home->outer;
}

void litryn_publish_spelled_inner(collector *c, const spelled_frame *inner)
{
    litryn_publishing *m = c->model;
    c->authored = inner->authored;
    m->authored = inner->association;
    m->source = inner->source;
    m->id = inner->id;
    m->revision = inner->revision;
    c->spelling = inner->outer;
}

/* Back from a spelling: a refusal or a warning reading it made stands at the call `at`, so no
 * origin names a byte of the spelling. */
litryn_result litryn_publish_spelled_leave(collector *c, const spelled_frame *held,
                                           litryn_result read, litryn_authored_origin at)
{
    litryn_publishing *m = c->model;
    c->authored = held->authored;
    m->authored = held->association;
    m->source = held->source;
    m->id = held->id;
    m->revision = held->revision;
    c->spelling = held->outer;
    litryn_publishing_warning *warnings = m->warnings.data;
    for (size_t i = held->warnings; i < m->warnings.length; ++i)
    {
        warnings[i].origin = at;
    }
    if (read == LITRYN_ERROR_INVALID_ARGUMENT && c->report.outcome != LITRYN_PUBLISHING_READY)
    {
        c->report.origin = at;
    }
    return read;
}

/* A call of a `\\command` whose Lua returns a value of another kind than a number's, a string,
 * boolean, word, colour, paint, outline or list (LANGUAGE §9 "Results"): `*value` is the value its
 * answer spells, read as source where the call stands under the spelling's own Source, the
 * fragment `*fragment` of the collector's; before Lua has given it, a stand-in of its kind
 * (`black`, `""`, `false`, `[]`, `none`), the call a miss as a number's is. `*value` is null for
 * anything else, which its reader reads as it does. Its arguments are data no Lua computes. */
litryn_result litryn_publish_lua_spelled(collector *c, litryn_authored_handle h, size_t *fragment,
                                         litryn_authored_handle *value, bool *stand_in)
{
    *value = litryn_authored_handle_null();
    *stand_in = false;
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION || n.issue_count || c->generating)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin here;
    TRY(litryn_publish_whole(c, h, &here));
    litryn_command_value_report report;
    const litryn_quantity_names names = {c, litryn_publish_argument_name,
                                         litryn_publish_argument_call};
    const bool held = c->lua_argument_set;
    const litryn_authored_origin held_at = c->lua_argument;
    const size_t names_read = c->names_read;
    const size_t first_name = c->first_name;
    c->lua_argument_set = false;
    ++c->calls_open;
    const litryn_result evaluated =
        litryn_publish_call_value(c->model, c->model->source, c->model->id, c->authored, h, &names,
                                  &c->budget, false, &report);
    --c->calls_open;
    bool tainted = c->lua_argument_set;
    litryn_authored_origin tainted_at = c->lua_argument;
    c->lua_argument_set = held;
    c->lua_argument = held_at;
    c->names_read = names_read;
    c->first_name = first_name;
    TRY(evaluated);
    if (report.outcome != LITRYN_COMMAND_VALUE_LUA || report.visual ||
        (report.result >= LITRYN_COMMAND_SCALAR && report.result <= LITRYN_COMMAND_ANGLE) ||
        report.result == LITRYN_COMMAND_CONTENT)
    {
        litryn_command_binding_destroy(report.bound);
        return LITRYN_OK;
    }
    litryn_command_binding *bound = report.bound;
    litryn_result status = LITRYN_OK;
    for (size_t i = 0; !tainted && i < litryn_command_binding_count(bound); ++i)
    {
        litryn_command_field field;
        litryn_command_input input;
        status = litryn_command_binding_input(bound, i, &field, &input);
        if (status != LITRYN_OK)
        {
            break;
        }
        const litryn_quantity q = input.value.as.quantity;
        if (input.presence == LITRYN_COMMAND_SUPPLIED && field.type >= LITRYN_COMMAND_SCALAR &&
            field.type <= LITRYN_COMMAND_ANGLE &&
            (q.kind == LITRYN_QUANTITY_RATIO ||
             (q.kind == LITRYN_QUANTITY_LENGTH && q.as.length.em.numerator != 0)))
        {
            tainted = true;
            tainted_at = input.value_origin;
        }
    }
    if (status != LITRYN_OK || tainted || !c->lua)
    {
        litryn_command_binding_destroy(bound);
        TRY(status);
        return hinted(c, tainted ? tainted_at : here,
                      tainted     ? LITRYN_PUBLISHING_HINT_LUA_ARGUMENT
                      : c->module ? LITRYN_PUBLISHING_HINT_LUA_LIBRARY
                                  : LITRYN_PUBLISHING_HINT_LUA_TRUST);
    }
    size_t entry;
    TRY(litryn_publish_lua_lookup(c, h, here, bound, (litryn_publishing_lua_miss){.spelled = true},
                                  &entry));
    litryn_publishing_lua_values *t = c->lua;
    const lua_entry *e = (const lua_entry *)t->entries.data + entry;
    if (e->answer == LUA_PENDING)
    {
        if (!c->lua_missed)
        {
            c->lua_missed = true;
            c->lua_miss = here;
        }
        if (t->stand_ins)
        {
            TRY(litryn_publish_warn(c, LITRYN_PUBLISHING_WARNING_NEEDS_TRUST, here));
        }
    }
    const spelled_read *reads = c->spelled_reads.data;
    for (size_t i = 0; i < c->spelled_reads.length; ++i)
    {
        if (reads[i].entry == entry)
        {
            *fragment = reads[i].fragment;
            *value = reads[i].value;
            *stand_in = reads[i].stand_in;
            return LITRYN_OK;
        }
    }
    const char *standing =
        report.result == LITRYN_COMMAND_COLOR || report.result == LITRYN_COMMAND_PAINT ? "black"
        : report.result == LITRYN_COMMAND_STRING                                       ? "\"\""
        : report.result == LITRYN_COMMAND_BOOLEAN                                      ? "false"
        : report.result == LITRYN_COMMAND_LIST                                         ? "[]"
                                                                                       : "none";
    const unsigned char *spelling = e->answer == LITRYN_PUBLISHING_LUA_VALUE && e->text_length
                                        ? (const unsigned char *)t->texts.data + e->text
                                        : (const unsigned char *)standing;
    const size_t length =
        e->answer == LITRYN_PUBLISHING_LUA_VALUE ? e->text_length : strlen(standing);
    /* Written as one option's value, `\\spelled(value: …)`, so it reads as source writes it. */
    static const char open[] = "\\spelled(value: ";
    static const char close[] = ")";
    litryn_vector bytes;
    TRY(litryn_vector_init(&bytes, c->model->allocator, 1, 1));
    status = litryn_vector_append(&bytes, open, sizeof(open) - 1);
    status = status == LITRYN_OK ? litryn_vector_append(&bytes, spelling, length) : status;
    status = status == LITRYN_OK ? litryn_vector_append(&bytes, close, sizeof(close) - 1) : status;
    litryn_library_fragment parsed = {0};
    if (status == LITRYN_OK)
    {
        status = litryn_library_fragment_parse(c->model->allocator, bytes.data, bytes.length,
                                               SPELLED_SOURCE, &parsed);
    }
    litryn_vector_destroy(&bytes);
    litryn_authored_handle call = litryn_authored_handle_null();
    litryn_authored_handle found = call;
    if (status == LITRYN_OK && parsed.valid &&
        litryn_publish_picture_construct(parsed.authored, &call) == LITRYN_OK)
    {
        litryn_authored_node_info info;
        litryn_authored_entry option;
        litryn_authored_entry written;
        litryn_authored_node_info binding;
        if (litryn_authored_result_node(parsed.authored, call, &info) == LITRYN_OK &&
            info.entry_count == 1 &&
            litryn_authored_result_entry(parsed.authored, call, 0, &option) == LITRYN_OK &&
            litryn_authored_result_node(parsed.authored, option.target, &binding) == LITRYN_OK &&
            binding.kind == LITRYN_AUTHORED_BINDING && binding.entry_count == 1 &&
            litryn_authored_result_entry(parsed.authored, option.target, 0, &written) ==
                LITRYN_OK &&
            written.kind == LITRYN_AUTHORED_ENTRY_VALUE)
        {
            found = written.target;
        }
    }
    if (status == LITRYN_OK && !litryn_authored_handle_is_valid(found))
    {
        litryn_library_fragment_destroy(&parsed);
        return hinted(c, here, LITRYN_PUBLISHING_HINT_LUA_FAILED);
    }
    status = status == LITRYN_OK
                 ? litryn_vector_reserve(&c->spelled_reads, c->spelled_reads.length + 1)
                 : status;
    status = status == LITRYN_OK ? litryn_vector_append(&c->fragments, &parsed, 1) : status;
    if (status != LITRYN_OK)
    {
        litryn_library_fragment_destroy(&parsed);
        return status;
    }
    const spelled_read read = {entry, c->fragments.length - 1, found,
                               e->answer != LITRYN_PUBLISHING_LUA_VALUE};
    (void)litryn_vector_append(&c->spelled_reads, &read, 1); /* Reserved. */
    *fragment = read.fragment;
    *value = found;
    *stand_in = read.stand_in;
    return LITRYN_OK;
}

litryn_result litryn_publish_call_refused(collector *c, const litryn_command_value_report *r,
                                          litryn_authored_origin here)
{
    const bool option = r->outcome == LITRYN_COMMAND_VALUE_BINDING &&
                        r->binding == LITRYN_COMMAND_UNKNOWN_INPUT &&
                        litryn_authored_handle_is_valid(r->subject);
    if (option)
    {
        TRY(litryn_publish_whole(c, r->subject, &here));
    }
    return hinted(c, here,
                  option ? LITRYN_PUBLISHING_HINT_UNKNOWN_OPTION
                         : LITRYN_PUBLISHING_HINT_COMMAND_CALL);
}

/* A call in a field reads its declaration as a name reads a value: the field is a relationship. */
litryn_result litryn_publish_collector_call(void *user, litryn_authored_handle invocation,
                                            litryn_quantity_outcome *outcome,
                                            litryn_quantity *value, bool *contextual)
{
    collector *c = user;
    litryn_authored_origin here;
    TRY(litryn_publish_whole(c, invocation, &here));
    /* Calls nest as deep as the graph's depth quota lets them, as parentheses do. */
    if (c->calls_open >= c->budget.max_depth)
    {
        c->budget.exceeded = LITRYN_FLOW_LIMIT_DEPTH;
        return LITRYN_ERROR_LIMIT;
    }
    litryn_command_value_report report;
    const litryn_quantity_names names = {c, litryn_publish_argument_name,
                                         litryn_publish_argument_call};
    const bool held = c->lua_argument_set;
    const litryn_authored_origin held_at = c->lua_argument;
    c->lua_argument_set = false;
    ++c->calls_open;
    const litryn_result evaluated =
        litryn_publish_call_value(c->model, c->model->source, c->model->id, c->authored, invocation,
                                  &names, &c->budget, false, &report);
    --c->calls_open;
    const bool tainted = c->lua_argument_set;
    const litryn_authored_origin tainted_at = c->lua_argument;
    c->lua_argument_set = held;
    c->lua_argument = held_at;
    TRY(evaluated);
    if (report.outcome == LITRYN_COMMAND_VALUE_LUA)
    {
        TRY(lua_call(c, invocation, here, &report, tainted, tainted_at, value));
        if (!c->names_read++)
        {
            c->first_name = SIZE_MAX;
        }
        *contextual = value->kind == LITRYN_QUANTITY_RATIO ||
                      (value->kind == LITRYN_QUANTITY_LENGTH && value->as.length.em.numerator != 0);
        *outcome = LITRYN_QUANTITY_EVALUATED;
        return LITRYN_OK;
    }
    if (report.outcome == LITRYN_COMMAND_VALUE_LUA_INPUT)
    {
        return hinted(c, here, LITRYN_PUBLISHING_HINT_LUA_ARGUMENT);
    }
    if (report.outcome == LITRYN_COMMAND_VALUE_QUANTITY)
    {
        *outcome = report.quantity;
        return LITRYN_OK;
    }
    if (report.outcome == LITRYN_COMMAND_VALUE_UNKNOWN ||
        report.outcome == LITRYN_COMMAND_VALUE_KIND)
    {
        const bool unknown = report.outcome == LITRYN_COMMAND_VALUE_UNKNOWN;
        c->report.origin = here;
        return refuse(c, unknown ? LITRYN_PUBLISHING_REFERENCE : LITRYN_PUBLISHING_GEOMETRY,
                      unknown ? LITRYN_PUBLISHING_HINT_COMMAND_UNKNOWN
                              : LITRYN_PUBLISHING_HINT_COMMAND_KIND);
    }
    if (report.outcome != LITRYN_COMMAND_VALUE_EVALUATED)
    {
        return litryn_publish_call_refused(c, &report, here);
    }
    if (!c->names_read++)
    {
        c->first_name = SIZE_MAX;
    }
    *value = report.value;
    *contextual = report.contextual;
    *outcome = LITRYN_QUANTITY_EVALUATED;
    return LITRYN_OK;
}

/* The value a read of the value `at` counts as: a field's record (LANGUAGE §12, a field reads
 * its record), else itself. */
size_t litryn_publish_value_read(const collector *c, size_t at)
{
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    return at >= c->model->values.length - c->model->field_count ? v->record : at;
}

/* Whether the value `at` is left out though it is among the values: its declaration was read before
 * the problem that leaves it out was found (litryn_publish_unit). A hidden value (`#N`) is written
 * where it is given, and goes with it. */
bool litryn_publish_value_out(const collector *c, size_t at)
{
    const graph_builds *b = c->builds;
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    return b->hidden && v->id[0] != '#' && v->expression.index < b->count &&
           b->hidden[v->expression.index];
}

/* The value the first `length` bytes of `spelled` name, SIZE_MAX for none. */
size_t litryn_publish_value_called(collector *c, const char *spelled, size_t length)
{
    litryn_publish_asks_value(c, spelled, length);
    const litryn_vector *values = &c->model->values;
    const size_t at = spelled[length] ? litryn_publish_find_prefix(values, spelled, length)
                                      : litryn_publish_cfind(c, values, spelled);
    return at != SIZE_MAX && litryn_publish_value_out(c, at) ? SIZE_MAX : at;
}

/* Where the record ends in a dotted name `spelled`: before its last dot whose prefix names a
 * value, else before its first dot, so that an unknown record is refused as an unknown name; zero
 * without a dot. */
size_t litryn_publish_record_prefix(collector *c, const char *spelled)
{
    const char *first = strchr(spelled, '.');
    if (!first)
    {
        return 0;
    }
    const char *dot = strrchr(spelled, '.');
    while (dot > first)
    {
        const size_t base = (size_t)(dot - spelled);
        if (litryn_publish_value_called(c, spelled, base) != SIZE_MAX)
        {
            return base;
        }
        do
        {
            --dot;
        } while (dot > first && *dot != '.');
    }
    return (size_t)(first - spelled);
}

/* The field `spelled + base + 1` of the record value `spelled[0, base)`, read as a number where
 * one belongs. A record's fields are values as written: each is evaluated where it is read. */
static litryn_result record_field_value(collector *c, const char *spelled, size_t base,
                                        litryn_authored_origin here,
                                        litryn_quantity_outcome *outcome, litryn_quantity *value,
                                        bool *contextual)
{
    const size_t at = litryn_publish_value_called(c, spelled, base);
    if (at == SIZE_MAX)
    {
        c->report.origin = here;
        return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN);
    }
    TRY(litryn_publish_value_resolve(c, at));
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    const litryn_authored_handle record = v->expression;
    litryn_authored_node_info n = {0};
    /* A library's record has no bytes here: its fields are values of their own, found by name. */
    if (v->kind == LITRYN_PUBLISHING_VALUE_RECORD && litryn_authored_handle_is_valid(record))
    {
        TRY(node(c, record, &n));
    }
    litryn_authored_handle field = litryn_authored_handle_null();
    for (size_t i = 0; i < n.entry_count && !litryn_authored_handle_is_valid(field); ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, record, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_handle part;
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_FIELD, &part));
        const char *key = "";
        TRY(litryn_publish_name(c, e.target, &key));
        if (!strcmp(key, spelled + base + 1))
        {
            field = part;
        }
    }
    if (!litryn_authored_handle_is_valid(field))
    {
        return hinted(c, here, LITRYN_PUBLISHING_HINT_VALUE_FIELD);
    }
    for (const struct field_read *r = c->field_reads; r; r = r->outer)
    {
        if (litryn_authored_handle_equal(r->field, field))
        {
            c->report.origin = v->declaration;
            return refuse(c, LITRYN_PUBLISHING_CYCLE, LITRYN_PUBLISHING_HINT_VALUE_CYCLE);
        }
    }
    const struct field_read reading = {field, c->field_reads};
    c->field_reads = &reading;
    const size_t names_read = c->names_read;
    litryn_quantity_evaluation q;
    const litryn_result evaluated = litryn_publish_evaluate_field(c, field, &q);
    c->field_reads = reading.outer;
    TRY(evaluated);
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        *outcome = q.outcome;
        return LITRYN_OK;
    }
    /* A field reads its record: the relationship is with the record's value. */
    c->names_read = names_read;
    if (!c->names_read++)
    {
        c->first_name = litryn_publish_value_read(c, at);
    }
    *value = q.value;
    *contextual = q.contextual_units;
    *outcome = LITRYN_QUANTITY_EVALUATED;
    return LITRYN_OK;
}

litryn_result litryn_publish_collector_name(void *user, litryn_authored_handle symbol_node,
                                            litryn_quantity_outcome *outcome,
                                            litryn_quantity *value, bool *contextual)
{
    collector *c = user;
    const char *spelled = "";
    const litryn_authored_origin held = c->report.origin;
    litryn_authored_origin here;
    TRY(litryn_publish_whole(c, symbol_node, &here));
    c->report.origin = here;
    TRY(litryn_publish_qualified_symbol(c, symbol_node, &spelled));
    c->report.origin = held;
    size_t at;
    TRY(litryn_publish_value_named(c, spelled, &at));
    if (at == SIZE_MAX)
    {
        /* `card.width`: a field of a record a \let declares (LANGUAGE §12, "Names"); the
         * record is the longest prefix naming a value, `house.card` in `house.card.width`. */
        const size_t base = litryn_publish_record_prefix(c, spelled);
        if (base)
        {
            return record_field_value(c, spelled, base, here, outcome, value, contextual);
        }
        c->report.origin = here;
        return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN);
    }
    TRY(litryn_publish_value_resolve(c, at));
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (v->kind == LITRYN_PUBLISHING_VALUE_OUTLINE || v->kind == LITRYN_PUBLISHING_VALUE_LINE ||
        v->kind == LITRYN_PUBLISHING_VALUE_STRING || v->kind == LITRYN_PUBLISHING_VALUE_RECORD ||
        v->kind == LITRYN_PUBLISHING_VALUE_LIST)
    {
        /* An outline or a line where a number belongs. */
        c->report.origin = here;
        return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_VALUE_KIND);
    }
    if (v->kind != LITRYN_PUBLISHING_VALUE_QUANTITY)
    {
        /* A colour where a number belongs. */
        c->report.origin = here;
        return refuse(c, LITRYN_PUBLISHING_UNSUPPORTED, LITRYN_PUBLISHING_HINT_COLOR_NUMBER);
    }
    if (!c->names_read++)
    {
        c->first_name = litryn_publish_value_read(c, at);
    }
    *value = v->value;
    *contextual = v->contextual;
    *outcome = LITRYN_QUANTITY_EVALUATED;
    return LITRYN_OK;
}

/* Why a value where a quantity belongs was refused, at the value: a unit no quantity has (3332), em
 * or % with nothing to resolve them against (3034), arithmetic past the exact range (3033) or with
 * no result (3032), or no quantity at all, such as `none`, `true` or a record (3035). */
litryn_result litryn_publish_named_refusal(collector *c, const litryn_quantity_evaluation *q)
{
    c->report.hint =
        q->outcome == LITRYN_QUANTITY_UNKNOWN_UNIT ? LITRYN_PUBLISHING_HINT_UNIT_UNKNOWN
        : q->outcome == LITRYN_QUANTITY_CONTEXT_REQUIRED ||
                q->outcome == LITRYN_QUANTITY_CONTEXTUAL_UNIT_UNSUPPORTED
            ? LITRYN_PUBLISHING_HINT_VALUE_CONTEXT
        : q->outcome == LITRYN_QUANTITY_OVERFLOW      ? LITRYN_PUBLISHING_HINT_VALUE_OVERFLOW
        : q->outcome == LITRYN_QUANTITY_INVALID_VALUE ? LITRYN_PUBLISHING_HINT_VALUE_KIND
                                                      : LITRYN_PUBLISHING_HINT_VALUE_TYPE;
    return refuse(c, LITRYN_PUBLISHING_GEOMETRY, c->report.hint);
}

/* Read a name and a colon backwards, returning the first byte examined.
 * A byte stopping the scan belongs to this read too. */
static size_t read_field(const char *before, size_t at, char out[32])
{
    while (at && (before[at - 1] == ' ' || before[at - 1] == '\t' || before[at - 1] == '\n'))
    {
        --at;
    }
    if (!at || before[--at] != ':')
    {
        return at;
    }
    while (at && (before[at - 1] == ' ' || before[at - 1] == '\t'))
    {
        --at;
    }
    size_t end = at;
    while (at && (((before[at - 1] | 32) >= 'a' && (before[at - 1] | 32) <= 'z') ||
                  before[at - 1] == '-' || before[at - 1] == '_' ||
                  (before[at - 1] >= '0' && before[at - 1] <= '9')))
    {
        --at;
    }
    if (end > at && end - at < 32)
    {
        memcpy(out, before + at, end - at);
        out[end - at] = 0;
    }
    return at ? at - 1 : 0;
}

/* The field name written beside an expression: `name:` and any spaces directly before it, in the
 * expression's own file. Only an explanation reads this, so anything else there, such as a
 * comment, is simply no name. */
static litryn_result binding_field(const litryn_authored_result *authored,
                                   const litryn_publishing *m, litryn_authored_origin origin,
                                   char out[32])
{
    char before[48];
    const size_t start = origin.start;
    const size_t span = start < sizeof(before) ? start : sizeof(before);
    litryn_authored_origin preceding = {
        .source_entry = origin.source_entry, .start = start - span, .length = span};
    const bool noting = litryn_authored_reads_pause(authored);
    const litryn_result r =
        litryn_authored_result_copy_origin(authored, &preceding, m->id, m->source, before);
    litryn_authored_reads_resume(authored, noting, litryn_authored_handle_null(), 0);
    if (r == LITRYN_OK)
    {
        const size_t first = read_field(before, span, out);
        preceding.start += first;
        preceding.length -= first;
        litryn_authored_reads_note_bytes(authored, &preceding);
    }
    return r;
}

/* Remember a field that reads a value, once its whole expression is known good. */
litryn_result litryn_publish_value_bound(collector *c, const litryn_quantity_evaluation *q)
{
    if (!c->names_read)
    {
        return LITRYN_OK;
    }
    litryn_vector *bindings = &c->model->value_bindings;
    const litryn_publishing_value_binding *rows = bindings->data;
    for (size_t i = 0; i < bindings->length; ++i)
    {
        if (rows[i].origin.source_entry == q->origin.source_entry &&
            rows[i].origin.start == q->origin.start)
        {
            return LITRYN_OK; /* The same bytes, collected again for a repeated body. */
        }
    }
    /* A field reading an artwork's input reads each use's value: nothing one value fixes. */
    const litryn_authored_origin *read = &c->bound_read_at;
    if (c->bound_read != SIZE_MAX && read->source_entry == q->origin.source_entry &&
        read->start >= q->origin.start &&
        read->start + read->length <= q->origin.start + q->origin.length)
    {
        return LITRYN_OK;
    }
    litryn_publishing_value_binding row = {
        .origin = q->origin, .value = q->value, .first_value = c->first_name, .owner = ""};
    TRY(binding_field(c->authored, c->model, q->origin, row.field));
    return litryn_vector_append(bindings, &row, 1);
}

/* A name read as a colour: a `\\let` colour value; anything else is no colour here. */
/* `paper` (LANGUAGE §5) with a `\\document(paper-color:)`: previewed in the paper's colour, printed
 * as the built-in paper, no ink. Without one it is the built-in white. */
litryn_result litryn_publish_paper_paint(bool set, litryn_u32 paper_rgb, const char *spelled,
                                         litryn_u32 *rgb, litryn_ink *ink, bool *found)
{
    if (set && !strcmp(spelled, "paper"))
    {
        *found = litryn_color_builtin("paper", rgb, ink);
        *rgb = paper_rgb;
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_collector_color(void *user, litryn_authored_handle symbol_node,
                                             litryn_u32 *rgb, litryn_ink *ink, bool *found)
{
    collector *c = user;
    *found = false;
    const char *spelled = "";
    const litryn_authored_origin held = c->report.origin;
    TRY(litryn_publish_qualified_symbol(c, symbol_node, &spelled));
    c->report.origin = held;
    size_t at;
    TRY(litryn_publish_value_named(c, spelled, &at));
    if (at == SIZE_MAX)
    {
        TRY(litryn_publish_paper_paint(c->model->paper_set, c->model->paper_rgb, spelled, rgb, ink,
                                       found));
        /* The release's, below every declaration; an input given one reads as its name. */
        *found = *found || litryn_color_release(spelled, rgb, ink);
        return LITRYN_OK;
    }
    TRY(litryn_publish_value_resolve(c, at));
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (v->kind != LITRYN_PUBLISHING_VALUE_COLOR)
    {
        return LITRYN_OK;
    }
    if (!c->names_read++)
    {
        c->first_name = litryn_publish_value_read(c, at);
    }
    *rgb = v->rgb;
    *ink = v->ink;
    *found = true;
    return LITRYN_OK;
}

/* The document's spot ink of that digest (LANGUAGE §5), among `spots` of the graph; NULL for
 * none. */
const litryn_spot_ink *litryn_publish_spot_of(const litryn_publishing *m, litryn_u64 digest)
{
    const size_t at = litryn_spot_find(m->spots.data, m->spots.length, digest);
    return at == SIZE_MAX ? NULL : (const litryn_spot_ink *)m->spots.data + at;
}

/* `ink` among the graph's, added when none has its name or its digest. *disputed when one has and
 * is another ink, by its fallback or, for a digest two inks share, by its name: that one stays, and
 * `ink` is no ink of the document. */
litryn_result litryn_publish_spot_add(litryn_publishing *m, const litryn_spot_ink *ink,
                                      bool *disputed)
{
    const litryn_spot_ink *inks = m->spots.data;
    *disputed = false;
    for (size_t i = 0; i < m->spots.length; ++i)
    {
        if (inks[i].digest == ink->digest || !strcmp(inks[i].name, ink->name))
        {
            *disputed = !litryn_spot_ink_equal(&inks[i], ink);
            return LITRYN_OK;
        }
    }
    return litryn_vector_append(&m->spots, ink, 1);
}

const litryn_spot_ink *litryn_publish_collector_spot(void *user, litryn_u64 digest)
{
    const collector *c = user;
    return litryn_publish_spot_of(c->model, digest);
}

/* A gradient of `from`'s held in `into` (the same table keeps its handle). */
litryn_result litryn_publish_held_gradient(litryn_stop_table *into, const litryn_stop_table *from,
                                           litryn_gradient *g)
{
    return litryn_stop_table_translate_gradient(into, from, g->stops, &g->stops);
}

/* A line of `from`'s, its dash and gradient held in `into`. */
litryn_result litryn_publish_held_line(litryn_stop_table *into, const litryn_stop_table *from,
                                       litryn_line_value *l)
{
    TRY(litryn_stop_table_translate_dash(into, from, l->dash, &l->dash));
    return litryn_publish_held_gradient(into, from, &l->gradient);
}

/* A name read as a gradient: a `\\let` gradient value. */
static litryn_result collector_gradient(void *user, litryn_authored_handle symbol_node,
                                        litryn_stop_table *stops, litryn_gradient *out, bool *found)
{
    collector *c = user;
    *found = false;
    const char *spelled = "";
    const litryn_authored_origin held = c->report.origin;
    TRY(litryn_publish_qualified_symbol(c, symbol_node, &spelled));
    c->report.origin = held;
    size_t at;
    TRY(litryn_publish_value_named(c, spelled, &at));
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_value_resolve(c, at));
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (v->kind != LITRYN_PUBLISHING_VALUE_GRADIENT)
    {
        return LITRYN_OK;
    }
    if (!c->names_read++)
    {
        c->first_name = litryn_publish_value_read(c, at);
    }
    *out = v->gradient;
    *found = true;
    return litryn_publish_held_gradient(stops, &c->model->stop_lists, out);
}

/* A name read as a line: a `\\let` line value (LANGUAGE §5). */
static litryn_result collector_line(void *user, litryn_authored_handle symbol_node,
                                    litryn_stop_table *stops, litryn_line_value *out, bool *found)
{
    collector *c = user;
    *found = false;
    const char *spelled = "";
    const litryn_authored_origin held = c->report.origin;
    TRY(litryn_publish_qualified_symbol(c, symbol_node, &spelled));
    c->report.origin = held;
    size_t at;
    TRY(litryn_publish_value_named(c, spelled, &at));
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_value_resolve(c, at));
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (v->kind != LITRYN_PUBLISHING_VALUE_LINE)
    {
        return LITRYN_OK;
    }
    if (!c->names_read++)
    {
        c->first_name = litryn_publish_value_read(c, at);
    }
    *out = v->line;
    *found = true;
    return litryn_publish_held_line(stops, &c->model->stop_lists, out);
}

/* A list a line's `dash` names (litryn_line_names.list): a `\\let` list, `dash: pattern`, or a
 * field of a `\\let` record holding one, `dash: kit.dash`, both written in this document. A
 * library's list has no bytes here and is not found. The value's declaration is read as any name
 * a value reads is. */
static litryn_result list_named(collector *c, litryn_authored_handle symbol_node, unsigned depth,
                                litryn_authored_handle *out, bool *found)
{
    *found = false;
    const char *spelled = "";
    const litryn_authored_origin held = c->report.origin;
    TRY(litryn_publish_qualified_symbol(c, symbol_node, &spelled));
    c->report.origin = held;
    size_t at;
    TRY(litryn_publish_value_named(c, spelled, &at));
    const size_t base = at == SIZE_MAX ? litryn_publish_record_prefix(c, spelled) : 0;
    if (at == SIZE_MAX && base)
    {
        at = litryn_publish_value_called(c, spelled, base);
    }
    if (at == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_value_resolve(c, at));
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (!base && !litryn_authored_handle_is_valid(v->expression) &&
        v->kind == LITRYN_PUBLISHING_VALUE_LIST && v->id[0] == '#')
    {
        /* The empty list a required list input reads in its declared artwork (neutral_value). */
        *out = litryn_authored_handle_null();
        *found = true;
        return LITRYN_OK;
    }
    /* A record's field, or a line record's (`pen.dash`, a line being a record of its parts). */
    if (!litryn_authored_handle_is_valid(v->expression) ||
        (base ? v->kind != LITRYN_PUBLISHING_VALUE_RECORD && v->kind != LITRYN_PUBLISHING_VALUE_LINE
              : v->kind != LITRYN_PUBLISHING_VALUE_LIST))
    {
        return LITRYN_OK;
    }
    litryn_authored_handle list = v->expression;
    if (base)
    {
        litryn_authored_node_info n;
        TRY(node(c, v->expression, &n));
        list = litryn_authored_handle_null();
        for (size_t i = 0; i < n.entry_count && !litryn_authored_handle_is_valid(list); ++i)
        {
            litryn_authored_entry e;
            TRY(litryn_authored_result_entry(c->authored, v->expression, i, &e));
            if (omitted(c, e.target))
            {
                continue; /* Left out: as if not written. */
            }
            litryn_authored_handle part;
            TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_FIELD, &part));
            const char *key = "";
            TRY(litryn_publish_name(c, e.target, &key));
            list = strcmp(key, spelled + base + 1) ? list : part;
        }
        if (!litryn_authored_handle_is_valid(list))
        {
            return LITRYN_OK;
        }
        litryn_authored_node_info field;
        TRY(node(c, list, &field));
        if (field.kind == LITRYN_AUTHORED_SYMBOL && depth)
        {
            /* A field naming a list, `pen: (dash: pattern)`: that list, a few names deep (a
             * cycle of names finds none). */
            TRY(list_named(c, list, depth - 1, &list, found));
            if (!*found)
            {
                return LITRYN_OK;
            }
            *found = false;
        }
        else if (field.kind != LITRYN_AUTHORED_SEQUENCE)
        {
            return LITRYN_OK;
        }
    }
    if (!c->names_read++)
    {
        c->first_name = litryn_publish_value_read(c, at);
    }
    *out = list;
    *found = true;
    return LITRYN_OK;
}

static litryn_result collector_list(void *user, litryn_authored_handle symbol_node,
                                    litryn_authored_handle *out, bool *found)
{
    collector *c = user;
    return list_named(c, symbol_node, 8, out, found);
}

/* In an artwork, a name a stroke's word part (`cap: ends`) reads may be an input of words: the
 * word it is given (litryn_publish_bound_word). */
static litryn_result collector_word(void *user, litryn_authored_handle symbol_node, unsigned part,
                                    char word[64], bool *found)
{
    (void)part;
    const char *bound = "";
    TRY(litryn_publish_bound_word(user, symbol_node, &bound, found));
    const size_t length = strlen(bound);
    *found = *found && length < 64;
    if (*found)
    {
        memcpy(word, bound, length + 1);
    }
    return LITRYN_OK;
}

/* A library's list a dash names, `dash: house.beat` (LANGUAGE §12 "Names"): `\use` merged its
 * value without bytes, so its lengths are read in the library's own source and names. */
litryn_result litryn_publish_dash_of_library(const litryn_publishing *graph, const char *id,
                                             const char *field, litryn_flow_budget *budget,
                                             litryn_stop_table *stops, litryn_line_value *line,
                                             bool *valid)
{
    *valid = false;
    litryn_publishing_argument list = {.list = litryn_authored_handle_null()};
    TRY(field ? litryn_publish_library_field_list(graph, id, field, &list)
              : litryn_publish_library_list(graph, id, &list));
    if (!list.list_graph)
    {
        return LITRYN_OK;
    }
    litryn_publishing_names scope;
    const litryn_quantity_names *numbers = litryn_publishing_names_init(
        &scope, list.list_graph, list.list_source, list.list_id, list.list_authored);
    return litryn_line_dash_read(graph->allocator, list.list_source, list.list_id,
                                 list.list_authored, list.list, numbers, budget, stops, line,
                                 valid);
}

static litryn_result collector_library_dash(void *user, litryn_authored_handle symbol_node,
                                            litryn_stop_table *stops, litryn_line_value *line,
                                            bool *valid)
{
    collector *c = user;
    *valid = false;
    const char *spelled = "";
    const litryn_authored_origin held = c->report.origin;
    TRY(litryn_publish_qualified_symbol(c, symbol_node, &spelled));
    c->report.origin = held;
    size_t at;
    TRY(litryn_publish_value_named(c, spelled, &at));
    if (at == SIZE_MAX)
    {
        size_t owner;
        TRY(litryn_publish_library_field_dash(c->model, spelled, &c->budget, stops, line, valid,
                                              &owner));
        if (owner != SIZE_MAX && !c->names_read++)
        {
            c->first_name = litryn_publish_value_read(c, owner);
        }
        return LITRYN_OK;
    }
    TRY(litryn_publish_value_resolve(c, at));
    const litryn_publishing_value *v = (const litryn_publishing_value *)c->model->values.data + at;
    if (v->kind != LITRYN_PUBLISHING_VALUE_LIST || litryn_authored_handle_is_valid(v->expression))
    {
        return LITRYN_OK;
    }
    if (!c->names_read++)
    {
        c->first_name = litryn_publish_value_read(c, at);
    }
    return litryn_publish_dash_of_library(c->model, v->id, NULL, &c->budget, stops, line, valid);
}

/* A library's record's or line's field as a dash, `dash: house.pen.dash`: the library's value,
 * merged without bytes, holds it in its own source (litryn_publish_library_field_list). */
litryn_result litryn_publish_library_field_dash(const litryn_publishing *graph, const char *spelled,
                                                litryn_flow_budget *budget,
                                                litryn_stop_table *stops, litryn_line_value *line,
                                                bool *valid, size_t *owner_at)
{
    *valid = false;
    *owner_at = SIZE_MAX;
    const char *dot = strrchr(spelled, '.');
    if (!dot || dot == strchr(spelled, '.'))
    {
        return LITRYN_OK;
    }
    const size_t at = litryn_publish_find_prefix(&graph->values, spelled, (size_t)(dot - spelled));
    const litryn_publishing_value *v =
        at == SIZE_MAX ? NULL : (const litryn_publishing_value *)graph->values.data + at;
    if (!v || litryn_authored_handle_is_valid(v->expression) ||
        (v->kind != LITRYN_PUBLISHING_VALUE_RECORD && v->kind != LITRYN_PUBLISHING_VALUE_LINE))
    {
        return LITRYN_OK;
    }
    *owner_at = at;
    return litryn_publish_dash_of_library(graph, v->id, dot + 1, budget, stops, line, valid);
}

/* A line where an option takes one (LANGUAGE §5): a line's name or a record of the parts
 * `accepted` lists, located where it is wrong; LITRYN_LINE_NOT_LINE leaves the value to the
 * paint's reader. */
litryn_result litryn_publish_line_field(collector *c, litryn_authored_handle h, unsigned accepted,
                                        litryn_line_value *line, litryn_line_evaluation *e)
{
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, h, &spelled));
    c->report.origin = spelled;
    const litryn_quantity_names numbers = {c, litryn_publish_collector_name,
                                           litryn_publish_collector_call};
    const litryn_line_names lines = {c, collector_line, collector_list, collector_library_dash,
                                     collector_word};
    c->names_read = 0;
    TRY(litryn_line_evaluate(c->model->allocator, c->model->source, c->model->id, c->authored, h,
                             accepted, &lines, &numbers, &c->budget, &c->model->stop_lists, line,
                             e));
    if (e->outcome != LITRYN_LINE_EVALUATED && e->outcome != LITRYN_LINE_NOT_LINE)
    {
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, e->at, &at));
        return hinted(c, at, LITRYN_PUBLISHING_HINT_LINE_PART);
    }
    if (e->named && (line->written & ~accepted))
    {
        /* A line's name stands for the whole line: every part it writes must be taken here. */
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_LINE_PART);
    }
    return LITRYN_OK;
}

/* A colour or paint field written as a call whose Lua returns one (LANGUAGE §9 "Results"): read
 * as what its answer spells, written there (`*read` true); a colour wrong there is wrong at the
 * call, and none of its channels is an editable byte. */
static litryn_result paint_answered(collector *c, litryn_authored_handle h, bool gradient,
                                    litryn_gradient *g, litryn_color_evaluation *out, bool *read)
{
    size_t fragment;
    litryn_authored_handle answer;
    bool stand_in;
    TRY(litryn_publish_lua_spelled(c, h, &fragment, &answer, &stand_in));
    *read = litryn_authored_handle_is_valid(answer);
    if (!*read)
    {
        return LITRYN_OK;
    }
    litryn_authored_origin call;
    TRY(litryn_publish_whole(c, h, &call));
    spelled_frame held;
    litryn_publish_spelled_enter(c, fragment, &held);
    const litryn_result evaluated = gradient ? litryn_publish_gradient_field(c, answer, g, out)
                                             : litryn_publish_color_field(c, answer, out);
    TRY(litryn_publish_spelled_leave(c, &held, evaluated, call));
    out->literal = false;
    out->at = h;
    c->report.origin = call;
    return LITRYN_OK;
}

/* A field read as a gradient: `\\linear-gradient(...)`, `\\radial-gradient(...)` or a name. */
litryn_result litryn_publish_gradient_field(collector *c, litryn_authored_handle h,
                                            litryn_gradient *g, litryn_color_evaluation *out)
{
    bool answered;
    TRY(paint_answered(c, h, true, g, out, &answered));
    if (answered)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_whole(c, h, &c->report.origin));
    const litryn_quantity_names numbers = {c, litryn_publish_collector_name,
                                           litryn_publish_collector_call};
    const litryn_color_names colors = {c, litryn_publish_collector_color,
                                       litryn_publish_collector_spot};
    const litryn_gradient_names gradients = {c, collector_gradient};
    c->names_read = 0;
    return litryn_gradient_evaluate(c->model->allocator, c->model->source, c->model->id,
                                    c->authored, h, &gradients, &colors, &numbers, &c->budget,
                                    &c->model->stop_lists, g, out);
}

/* A field read as a colour (LANGUAGE §5): numbers in it may read shared values too. */
litryn_result litryn_publish_color_field(collector *c, litryn_authored_handle h,
                                         litryn_color_evaluation *out)
{
    bool answered;
    TRY(paint_answered(c, h, false, NULL, out, &answered));
    if (answered)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_whole(c, h, &c->report.origin));
    const litryn_quantity_names numbers = {c, litryn_publish_collector_name,
                                           litryn_publish_collector_call};
    const litryn_color_names colors = {c, litryn_publish_collector_color,
                                       litryn_publish_collector_spot};
    c->names_read = 0;
    return litryn_color_evaluate(c->model->allocator, c->model->source, c->model->id, c->authored,
                                 h, &colors, &numbers, &c->budget, out);
}

/* A colour a field must have: an unknown name is located as one, anything else as no colour. */
litryn_result litryn_publish_color_required(collector *c, litryn_authored_handle h,
                                            litryn_color_evaluation *out)
{
    size_t fragment;
    litryn_authored_handle answer;
    bool stand_in;
    TRY(litryn_publish_lua_spelled(c, h, &fragment, &answer, &stand_in));
    if (litryn_authored_handle_is_valid(answer))
    {
        /* Refused as what Lua answered would be written there, at the call. */
        litryn_authored_origin call;
        TRY(litryn_publish_whole(c, h, &call));
        spelled_frame held;
        litryn_publish_spelled_enter(c, fragment, &held);
        const litryn_result read = litryn_publish_color_required(c, answer, out);
        TRY(litryn_publish_spelled_leave(c, &held, read, call));
        out->literal = false;
        out->at = h;
        return LITRYN_OK;
    }
    TRY(litryn_publish_color_field(c, h, out));
    if (out->outcome == LITRYN_COLOR_EVALUATED)
    {
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, out->outcome == LITRYN_COLOR_INVALID ? out->at : h, &at));
    if (out->outcome == LITRYN_COLOR_NOT_COLOR && n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        const char *spelled = "";
        TRY(litryn_publish_qualified_symbol(c, h, &spelled));
        const size_t named = litryn_publish_value_called(c, spelled, strlen(spelled));
        if (named != SIZE_MAX &&
            ((const litryn_publishing_value *)c->model->values.data)[named].kind ==
                LITRYN_PUBLISHING_VALUE_LINE)
        {
            return hinted(c, at, LITRYN_PUBLISHING_HINT_VALUE_KIND); /* A line is no paint. */
        }
        c->report.origin = at;
        return refuse(c, LITRYN_PUBLISHING_REFERENCE, LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN);
    }
    return hinted(c, at, LITRYN_PUBLISHING_HINT_COLOR);
}

litryn_result litryn_publish_evaluate_field(collector *c, litryn_authored_handle h,
                                            litryn_quantity_evaluation *q)
{
    TRY(litryn_publish_whole(c, h, &c->report.origin));
    const litryn_quantity_names names = {c, litryn_publish_collector_name,
                                         litryn_publish_collector_call};
    c->names_read = 0;
    return litryn_quantity_evaluate_named(c->model->allocator, c->model->source, c->model->id,
                                          c->authored, h, &names, &c->budget, q);
}

litryn_result litryn_publish_quantity(collector *c, litryn_authored_handle h, litryn_quantity *out)
{
    litryn_quantity_evaluation q;
    TRY(litryn_publish_evaluate_field(c, h, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return litryn_publish_named_refusal(c, &q);
    }
    if (q.contextual_units)
    {
        /* An em or a percentage with nothing to resolve it against says so. */
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_VALUE_CONTEXT);
    }
    TRY(litryn_publish_value_bound(c, &q));
    *out = q.value;
    return LITRYN_OK;
}

/* A value that may be in em (LANGUAGE §6 "Relative values"), which layout resolves against the
 * paragraph's own font size: as litryn_publish_quantity() reads one, contextual units admitted. */
litryn_result litryn_publish_relative_quantity(collector *c, litryn_authored_handle h,
                                               litryn_quantity *out)
{
    litryn_quantity_evaluation q;
    TRY(litryn_publish_evaluate_field(c, h, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return litryn_publish_named_refusal(c, &q);
    }
    TRY(litryn_publish_value_bound(c, &q));
    *out = q.value;
    return LITRYN_OK;
}

/* A value where a length belongs that is no length: a number written without its unit (3331), as
 * typing `2` before `in` leaves it, or another value of the wrong kind or sign (3035). */
litryn_result litryn_publish_not_length(collector *c, const litryn_quantity *q)
{
    if (!c->names_read && q->kind == LITRYN_QUANTITY_SCALAR)
    {
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_LENGTH_UNIT);
    }
    return inadmissible(c);
}

litryn_result litryn_publish_integer(collector *c, litryn_authored_handle h, unsigned max,
                                     unsigned *out)
{
    litryn_quantity q = {0};
    TRY(litryn_publish_quantity(c, h, &q));
    if (q.kind != LITRYN_QUANTITY_SCALAR || q.as.scalar.negative || q.as.scalar.denominator != 1 ||
        q.as.scalar.numerator > max)
    {
        return inadmissible(c);
    }
    *out = (unsigned)q.as.scalar.numerator;
    return LITRYN_OK;
}

/* A Boolean option's value, `true` or `false`. */
litryn_result litryn_publish_flag(collector *c, litryn_authored_handle h, bool *out)
{
    const char *word = "";
    bool bound = false;
    TRY(litryn_publish_bound_word(c, h, &word, &bound));
    if (bound && (!strcmp(word, "true") || !strcmp(word, "false")))
    {
        *out = word[0] == 't';
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind != LITRYN_AUTHORED_BOOLEAN_LITERAL)
    {
        TRY(litryn_publish_whole(c, h, &c->report.origin));
        return inadmissible(c);
    }
    litryn_u32 value;
    TRY(litryn_authored_result_scalar(c->authored, h, &value));
    *out = value != 0;
    return LITRYN_OK;
}

litryn_result litryn_publish_length(collector *c, litryn_authored_handle h,
                                    litryn_quantity_length *out)
{
    litryn_quantity q = {0};
    TRY(litryn_publish_quantity(c, h, &q));
    if (q.kind != LITRYN_QUANTITY_LENGTH || q.as.length.absolute.negative ||
        q.as.length.em.numerator)
    {
        return litryn_publish_not_length(c, &q);
    }
    *out = q.as.length;
    return LITRYN_OK;
}

/* A stop's `leader: ". "`: text on one line, of any length, with no tab or other control
 * character; its bytes appended to `text`. */
static litryn_result tab_leader(collector *c, litryn_authored_handle h, litryn_vector *text,
                                litryn_tab_stop *out)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, h, &at));
    if (n.kind != LITRYN_AUTHORED_STRING_LITERAL || n.issue_count)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_TAB_STOPS);
    }
    const size_t start = text->length;
    bool valid = false;
    size_t copied = 0;
    TRY(litryn_authored_decode_string(c->model->source, c->model->id, c->authored, h, &c->budget,
                                      text, &copied, &valid));
    if (!valid)
    {
        TRY(malformed_value(c, h));
    }
    const unsigned char *bytes = (const unsigned char *)text->data + start;
    const size_t length = text->length - start;
    bool fits = valid && length;
    for (size_t i = 0; fits && i < length;)
    {
        const size_t character = litryn_utf8_text_at(bytes + i, length - i);
        fits = character && bytes[i] >= ' ' && !litryn_utf8_line_end_at(bytes + i, length - i);
        i += character;
    }
    if (!fits)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_TAB_STOPS);
    }
    out->leader = start;
    out->leader_length = length;
    return LITRYN_OK;
}

/* `tab-stops: [40mm, 80mm]` (LANGUAGE §4): increasing positive absolute lengths from the line's
 * content start, as many as written, its handle in the graph's lists; `[]` leaves only the
 * default stops. */
litryn_result litryn_publish_tab_stops(collector *c, litryn_authored_handle h,
                                       litryn_publishing_paragraph *out)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, h, &at));
    litryn_authored_list listed;
    TRY(litryn_authored_list_read(c->authored, h, &listed));
    if (!listed.bare && n.issue_count)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_TAB_STOPS);
    }
    litryn_vector stops;
    litryn_vector text;
    TRY(litryn_vector_init(&stops, c->model->allocator, sizeof(litryn_tab_stop),
                           _Alignof(litryn_tab_stop)));
    litryn_result status = litryn_vector_init(&text, c->model->allocator, 1, 1);
    if (status == LITRYN_OK)
    {
        status = litryn_vector_reserve_exact(&stops, listed.count);
    }
    litryn_quantity_length last = {0};
    bool before = false; /* A stop's length read: `last` holds it. */
    for (size_t i = 0; status == LITRYN_OK && i < listed.count; ++i)
    {
        litryn_tab_stop stop = {.align = LITRYN_TAB_ALIGN_START};
        litryn_authored_entry item = {0};
        status = litryn_authored_list_item(c->authored, &listed, i, &item.target);
        if (omitted(c, item.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info entry;
        if (status == LITRYN_OK)
        {
            status = node(c, item.target, &entry);
        }
        if (status == LITRYN_OK)
        {
            status = litryn_publish_whole(c, item.target, &at);
        }
        litryn_authored_handle position = item.target;
        if (status == LITRYN_OK && entry.kind == LITRYN_AUTHORED_RECORD)
        {
            /* `(at: 40mm | end, align: start | end | center | decimal | left | right,
             * leader: ". ")` (LANGUAGE §4). */
            static const char *const names[] = {"at", "align", "leader"};
            litryn_authored_handle values[3];
            /* A stop without its place is that item's problem (3416), never no stop. */
            status = litryn_publish_fields(c, item.target, names, 3, 1, values);
            position = values[0];
            if (status == LITRYN_OK && litryn_authored_handle_is_valid(values[2]))
            {
                status = tab_leader(c, values[2], &text, &stop);
            }
            if (status == LITRYN_OK && litryn_authored_handle_is_valid(values[1]))
            {
                const char *word = "";
                status = litryn_publish_symbol(c, values[1], &word);
                static const char *const aligns[] = {"start",   "end",  "center",
                                                     "decimal", "left", "right"};
                const unsigned words = sizeof(aligns) / sizeof(*aligns);
                unsigned k = 0;
                while (status == LITRYN_OK && k < words && strcmp(word, aligns[k]))
                {
                    ++k;
                }
                if (status == LITRYN_OK && k == words)
                {
                    status = litryn_publish_whole(c, values[1], &at);
                    status = status == LITRYN_OK ? hinted(c, at, LITRYN_PUBLISHING_HINT_TAB_STOPS)
                                                 : status;
                }
                stop.align = (unsigned char)k;
            }
        }
        litryn_authored_node_info p;
        if (status == LITRYN_OK)
        {
            status = node(c, position, &p);
        }
        if (status == LITRYN_OK && p.kind == LITRYN_AUTHORED_SYMBOL)
        {
            const char *word = "";
            status = litryn_publish_symbol(c, position, &word);
            if (status == LITRYN_OK && (strcmp(word, "end") || i + 1 != listed.count))
            {
                status = hinted(c, at, LITRYN_PUBLISHING_HINT_TAB_STOPS); /* `end` comes last. */
            }
            stop.end = true;
            stop.at_denominator = 1;
        }
        else if (status == LITRYN_OK)
        {
            litryn_quantity_length length_at;
            status = litryn_publish_length(c, position, &length_at);
            bool increasing = status == LITRYN_OK && length_at.absolute.numerator != 0;
            if (before && increasing)
            {
                litryn_quantity_order order;
                status = litryn_quantity_compare(
                    (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = length_at},
                    (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH, .as.length = last}, &order);
                increasing = status == LITRYN_OK && order.outcome == LITRYN_QUANTITY_EVALUATED &&
                             order.order > 0;
            }
            if (status == LITRYN_OK && !increasing)
            {
                status = hinted(c, at, LITRYN_PUBLISHING_HINT_TAB_STOPS);
            }
            if (status == LITRYN_OK)
            {
                last = length_at;
                before = true;
                stop.at_numerator = length_at.absolute.numerator;
                stop.at_denominator = length_at.absolute.denominator;
            }
        }
        if (status == LITRYN_OK)
        {
            status = litryn_vector_append(&stops, &stop, 1);
        }
    }
    if (status == LITRYN_OK)
    {
        const litryn_tab_stops list = {
            .stop = stops.data, .count = stops.length, .text = text.data};
        status = litryn_tab_table_intern(&c->model->tab_lists, &list, &out->tab_stops);
    }
    litryn_vector_destroy(&stops);
    litryn_vector_destroy(&text);
    return status;
}

/* A coordinate: absolute, either sign. */
litryn_result litryn_publish_signed_length(collector *c, litryn_authored_handle h,
                                           litryn_quantity_length *out)
{
    litryn_quantity q = {0};
    TRY(litryn_publish_quantity(c, h, &q));
    if (q.kind != LITRYN_QUANTITY_LENGTH || q.as.length.em.numerator)
    {
        return litryn_publish_not_length(c, &q);
    }
    *out = q.as.length;
    return LITRYN_OK;
}

litryn_result litryn_publish_ratio_value(collector *c, litryn_authored_handle h,
                                         litryn_quantity_rational *out)
{
    /* A Ratio's basis is stated by its property, so its percent is not a missing context. */
    litryn_quantity_evaluation q;
    TRY(litryn_publish_evaluate_field(c, h, &q));
    if (q.outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return litryn_publish_named_refusal(c, &q);
    }
    if (q.value.kind != LITRYN_QUANTITY_RATIO)
    {
        return inadmissible(c);
    }
    TRY(litryn_publish_value_bound(c, &q));
    *out = q.value.as.ratio;
    return LITRYN_OK;
}

/* value within [low, high], both given as fractions, exactly. */
bool litryn_publish_rational_within(litryn_quantity_rational value, litryn_u64 low_n,
                                    litryn_u64 low_d, litryn_u64 high_n, litryn_u64 high_d)
{
    const litryn_quantity a = {.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = value};
    const litryn_quantity low = {.kind = LITRYN_QUANTITY_SCALAR,
                                 .as.scalar = {low_n, low_d, false}};
    const litryn_quantity high = {.kind = LITRYN_QUANTITY_SCALAR,
                                  .as.scalar = {high_n, high_d, false}};
    litryn_quantity_order first;
    litryn_quantity_order second;
    return litryn_quantity_compare(a, low, &first) == LITRYN_OK &&
           litryn_quantity_compare(a, high, &second) == LITRYN_OK &&
           first.outcome == LITRYN_QUANTITY_EVALUATED &&
           second.outcome == LITRYN_QUANTITY_EVALUATED && first.order >= 0 && second.order <= 0;
}

/* The exact bytes of a value and of its whole `name: value` binding, by field name. */
litryn_result litryn_publish_field_binding(collector *c, litryn_authored_handle h,
                                           const char *field, litryn_authored_origin *value,
                                           litryn_authored_origin *binding)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_node_info target;
        if (e.kind != LITRYN_AUTHORED_ENTRY_ARGUMENT || node(c, e.target, &target) != LITRYN_OK ||
            target.kind != LITRYN_AUTHORED_BINDING)
        {
            continue; /* A subject is no binding. */
        }
        const char *spelling = "";
        TRY(litryn_publish_name(c, e.target, &spelling));
        if (!strcmp(spelling, field))
        {
            litryn_authored_handle v;
            TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_ARGUMENT, &v));
            TRY(litryn_publish_whole(c, v, value));
            return litryn_publish_whole(c, e.target, binding);
        }
    }
    *value = *binding = (litryn_authored_origin){0};
    return LITRYN_OK;
}

bool litryn_publish_fits(litryn_quantity_length extent, litryn_quantity_length before,
                         litryn_quantity_length after, litryn_quantity_length gutter,
                         unsigned columns)
{
    litryn_quantity rest = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = extent};
    const litryn_quantity g = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = gutter};
    litryn_quantity taken[3] = {{.kind = LITRYN_QUANTITY_LENGTH, .as.length = before},
                                {.kind = LITRYN_QUANTITY_LENGTH, .as.length = after}};
    litryn_quantity factor;
    litryn_quantity_outcome outcome;
    if (!columns || litryn_quantity_scalar(columns - 1, 1, false, &outcome, &factor) != LITRYN_OK ||
        outcome != LITRYN_QUANTITY_EVALUATED ||
        litryn_quantity_binary(g, factor, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome, &taken[2]) !=
            LITRYN_OK ||
        outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return false;
    }
    for (size_t i = 0; i < 3; ++i)
    {
        litryn_quantity less;
        if (litryn_quantity_binary(rest, taken[i], LITRYN_AUTHORED_OPERATOR_SUBTRACT, &outcome,
                                   &less) != LITRYN_OK ||
            outcome != LITRYN_QUANTITY_EVALUATED)
        {
            return false;
        }
        rest = less;
    }
    return !rest.as.length.absolute.negative && rest.as.length.absolute.numerator;
}

bool litryn_publish_difference(litryn_quantity_length a, litryn_quantity_length b,
                               litryn_quantity_length *out)
{
    litryn_quantity left = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = a};
    litryn_quantity right = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = b};
    litryn_quantity result;
    litryn_quantity_outcome outcome;
    if (litryn_quantity_binary(left, right, LITRYN_AUTHORED_OPERATOR_SUBTRACT, &outcome, &result) !=
            LITRYN_OK ||
        outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return false;
    }
    *out = result.as.length;
    return true;
}

bool litryn_publish_geometry(const litryn_publishing_frame *f)
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    return litryn_publish_fits(f->lengths[LITRYN_PUBLISHING_WIDTH],
                               f->lengths[LITRYN_PUBLISHING_INSET_LEFT],
                               f->lengths[LITRYN_PUBLISHING_INSET_RIGHT],
                               f->lengths[LITRYN_PUBLISHING_GUTTER], f->columns) &&
           litryn_publish_fits(f->lengths[LITRYN_PUBLISHING_HEIGHT],
                               f->lengths[LITRYN_PUBLISHING_INSET_TOP],
                               f->lengths[LITRYN_PUBLISHING_INSET_BOTTOM], zero, 1);
}

/* `area:` (LANGUAGE §5): a box of the page the leaf is on, by name. */
static litryn_result area_kind(collector *c, litryn_authored_handle h, unsigned char *kind)
{
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, h, &spelled));
    const char *named = "";
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_publish_name(c, h, &named));
    }
    *kind = !strcmp(named, "page")      ? LITRYN_PUBLISHING_AREA_PAGE
            : !strcmp(named, "bleed")   ? LITRYN_PUBLISHING_AREA_BLEED
            : !strcmp(named, "margins") ? LITRYN_PUBLISHING_AREA_MARGINS
            : !strcmp(named, "header")  ? LITRYN_PUBLISHING_AREA_HEADER
            : !strcmp(named, "footer")  ? LITRYN_PUBLISHING_AREA_FOOTER
                                        : LITRYN_PUBLISHING_AREA_NONE;
    return *kind ? LITRYN_OK : hinted(c, spelled, LITRYN_PUBLISHING_HINT_AREA);
}

/* Two thirds of a margin, exactly. */
static bool two_thirds(litryn_quantity_length margin, litryn_quantity_length *out)
{
    const litryn_quantity whole = {.kind = LITRYN_QUANTITY_LENGTH, .as.length = margin};
    litryn_quantity share;
    litryn_quantity part;
    litryn_quantity_outcome outcome;
    if (litryn_quantity_scalar(2, 3, false, &outcome, &share) != LITRYN_OK ||
        litryn_quantity_binary(whole, share, LITRYN_AUTHORED_OPERATOR_MULTIPLY, &outcome, &part) !=
            LITRYN_OK ||
        outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return false;
    }
    *out = part.as.length;
    return true;
}

/* x, y, width and height of that box, exactly: the page's trim, the trim grown by its bleed on
 * each edge (top, right, bottom, left), the trim less its margins, or the part of its top or
 * bottom margin a header or footer stands in. */
bool litryn_publish_area_rect(unsigned char kind, litryn_quantity_length width,
                              litryn_quantity_length height, const litryn_quantity_length bleed[4],
                              const litryn_quantity_length margins[4],
                              litryn_quantity_length out[4])
{
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    out[0] = out[1] = zero;
    out[2] = width;
    out[3] = height;
    if (kind == LITRYN_PUBLISHING_AREA_BLEED)
    {
        /* Each edge outward: left and top negated, right and bottom too, to subtract. */
        litryn_quantity_length out_edge[4];
        for (size_t k = 0; k < 4; ++k)
        {
            if (!litryn_publish_difference(zero, bleed[k], &out_edge[k]))
            {
                return false;
            }
        }
        out[0] = out_edge[3];
        out[1] = out_edge[0];
        return litryn_publish_difference(width, out_edge[3], &out[2]) &&
               litryn_publish_difference(out[2], out_edge[1], &out[2]) &&
               litryn_publish_difference(height, out_edge[0], &out[3]) &&
               litryn_publish_difference(out[3], out_edge[2], &out[3]);
    }
    if (litryn_publish_area_in_margins(kind))
    {
        out[0] = margins[3];
        if (!litryn_publish_difference(width, margins[3], &out[2]) ||
            !litryn_publish_difference(out[2], margins[1], &out[2]))
        {
            return false;
        }
        if (kind == LITRYN_PUBLISHING_AREA_HEADER)
        {
            return two_thirds(margins[0], &out[3]);
        }
        if (kind == LITRYN_PUBLISHING_AREA_FOOTER)
        {
            return two_thirds(margins[2], &out[3]) &&
                   litryn_publish_difference(height, out[3], &out[1]);
        }
        out[1] = margins[0];
        return litryn_publish_difference(height, margins[0], &out[3]) &&
               litryn_publish_difference(out[3], margins[2], &out[3]);
    }
    return kind == LITRYN_PUBLISHING_AREA_PAGE;
}

bool litryn_publish_area_sided(const collector *c, unsigned char kind)
{
    return c->box.valid && ((litryn_publish_area_in_margins(kind) && c->box.sided) ||
                            (kind == LITRYN_PUBLISHING_AREA_BLEED && c->box.sided_bleed));
}

void litryn_publish_area_apart(const collector *c, unsigned char kind, bool *sided,
                               litryn_quantity_length lengths[4])
{
    *sided = kind && litryn_publish_area_sided(c, kind);
    for (size_t k = 0; *sided && k < 4; ++k)
    {
        lengths[k] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    }
}

/* A leaf's geometry from `area:` on the page being read; in an artwork, a placeholder that each
 * decoration's own page replaces. Its own x, y, width or height beside it refuse. */
litryn_result litryn_publish_area_geometry(collector *c, litryn_authored_handle area,
                                           const litryn_authored_handle placed[4],
                                           unsigned char *kind, litryn_quantity_length out[4])
{
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, area, &spelled));
    for (size_t i = 0; i < 4; ++i)
    {
        if (litryn_authored_handle_is_valid(placed[i]))
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_AREA);
        }
    }
    TRY(area_kind(c, area, kind));
    /* Where the side decides the box, a page's top-level leaf takes it once page order gives the
     * side (expand); in a group it would move the group's bounds, so there it refuses. */
    if (c->tree_depth && litryn_publish_area_sided(c, *kind))
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_AREA);
    }
    if (!c->box.valid)
    {
        const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
        const litryn_quantity_length one = {.absolute = {1, 1, false}, .em = {0, 1, false}};
        out[0] = out[1] = zero;
        out[2] = out[3] = one;
        return LITRYN_OK;
    }
    return litryn_publish_area_rect(*kind, c->box.width, c->box.height, c->box.bleed,
                                    c->box.margins, out)
               ? LITRYN_OK
               : refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
}

/* The name an object is given, its subject: one of its own, no other object's of the document. */
static litryn_result written_id(collector *c, litryn_authored_handle subject, const char **out)
{
    const bool own = c->own_ids;
    c->own_ids = true;
    const litryn_result read = litryn_publish_symbol(c, subject, out);
    c->own_ids = own;
    return read;
}

/* An element's id, its subject, where the id only serves references: a frame holding its own
 * text, a paginate and a page need none (LANGUAGE §3, §5) and are `@frameN`, `@paginateN` or
 * `@pageN` here, numbered in source order among the id-less ones of their kind: a name no source
 * can spell, so nothing can name it, and a pure function of the source, so a warm compile names
 * them as a cold one does. The editor addresses them with a revision. */
static litryn_result optional_id(collector *c, litryn_authored_handle subject, const char *kind,
                                 size_t *counter, const char **out)
{
    if (litryn_authored_handle_is_valid(subject))
    {
        return written_id(c, subject, out);
    }
    const char *prefix[] = {"@", kind};
    const char *at = NULL;
    TRY(litryn_publish_held_join(c->model, prefix, 2, &at));
    return litryn_publish_held_numbered(c->model, at, ++*counter, out);
}

litryn_result litryn_publish_object_name(collector *c, litryn_authored_handle subject,
                                         const char **out)
{
    *out = "";
    return litryn_authored_handle_is_valid(subject) ? written_id(c, subject, out) : LITRYN_OK;
}

litryn_result litryn_publish_frame_id(collector *c, litryn_authored_handle subject,
                                      const char **out)
{
    return optional_id(c, subject, "frame", &c->unnamed_frames, out);
}

/* A frame's own paint (LANGUAGE §5): `fill:`, `stroke:` and `corner:` (given in that order),
 * read as a drawn rectangle's, then what a library's style gives (library, as
 * litryn_publish_object_style found it; NULL for none), its stroke of the parts `accepted`, into a
 * row of the frame paints; *out is one more than that row, or zero when none of the three is given.
 * Its box is its frame's, wherever that is resolved. */
litryn_result litryn_publish_frame_paint(collector *c, litryn_authored_handle h,
                                         const litryn_authored_handle given[3], unsigned accepted,
                                         const size_t library[3],
                                         const litryn_publish_object_stack *stack, size_t stroke,
                                         size_t node, size_t *out, bool *merged)
{
    *out = 0;
    if (merged)
    {
        *merged = false;
    }
    if (!litryn_authored_handle_is_valid(given[0]) && !litryn_authored_handle_is_valid(given[1]) &&
        !litryn_authored_handle_is_valid(given[2]) &&
        (!library || !(library[0] | library[1] | library[2])))
    {
        return LITRYN_OK;
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publishing_graphic g = {
        .id = "",
        .page_id = "",
        .page = SIZE_MAX,
        .sequence = SIZE_MAX,
        .shape = SIZE_MAX,
        .node = node,
        .kind = LITRYN_PUBLISHING_RECTANGLE,
        .lengths = {zero,
                    zero,
                    zero,
                    zero,
                    {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                     .em = {0, 1, false}}}};
    litryn_publishing_parts parts = {0};
    const bool own = !stack || (stack->own_written & ((litryn_u64)1 << stroke));
    TRY(litryn_publish_shape_paint(c, given[0], given[1], own ? accepted : STYLE_LINE, false, true,
                                   &g, &parts));
    litryn_publishing_line_takes(&parts.line.line, accepted);
    if (litryn_authored_handle_is_valid(given[2]))
    {
        TRY(litryn_publish_corner_field(c, given[2], &parts.corner));
    }
    if (library)
    {
        TRY(litryn_publish_library_paint(c, h, library, accepted, true, &g, &parts));
    }
    if (stack)
    {
        TRY(litryn_publish_paint_under(c, stack, stroke, stroke + 1, accepted, false, true, &g,
                                       &parts, merged));
    }
    TRY(litryn_publish_declaration_origins(c, h, &g.whole, &g.declaration));
    TRY(litryn_publish_part_rows(c->model, &parts, &g));
    TRY(litryn_vector_append(&c->model->frame_paints, &g, 1));
    *out = c->model->frame_paints.length;
    return LITRYN_OK;
}

/* `column-rule:` on a frame or a paginate (LANGUAGE §5): a line, read as a \\line's stroke is
 * (a paint, a `\\let` line's name or a record of paint, width, dash and cap, black and 1pt where
 * not written), into a row of the frame paints; *out is one more than that row, zero without. */
litryn_result litryn_publish_column_rule(collector *c, litryn_authored_handle value, size_t node,
                                         size_t *out)
{
    *out = 0;
    if (!litryn_authored_handle_is_valid(value))
    {
        return LITRYN_OK;
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publishing_graphic g = {
        .id = "",
        .page_id = "",
        .page = SIZE_MAX,
        .sequence = SIZE_MAX,
        .shape = SIZE_MAX,
        .node = node,
        .kind = LITRYN_PUBLISHING_LINE,
        .lengths = {zero,
                    zero,
                    zero,
                    zero,
                    {.absolute = {1, LITRYN_PUBLISHING_STROKE_WIDTH_DENOMINATOR, false},
                     .em = {0, 1, false}}}};
    litryn_publishing_parts parts = {0};
    TRY(litryn_publish_shape_paint(c, litryn_authored_handle_null(), value,
                                   LITRYN_LINE_PAINT | LITRYN_LINE_WIDTH | LITRYN_LINE_DASH |
                                       LITRYN_LINE_CAP,
                                   true, false, &g, &parts));
    TRY(litryn_publish_part_rows(c->model, &parts, &g));
    TRY(litryn_vector_append(&c->model->frame_paints, &g, 1));
    *out = c->model->frame_paints.length;
    return LITRYN_OK;
}

/* A frame's shape or path fields, to an artwork frame's outline and back to its instance's frame.
 */
void litryn_publish_outline_of(const litryn_publishing_frame *f,
                               litryn_publishing_outline_fields *o)
{
    *o = (litryn_publishing_outline_fields){.shaped = f->shaped,
                                            .along = f->along,
                                            .path_bottom = f->path_bottom,
                                            .path_written = f->path_written,
                                            .shape = f->shape,
                                            .shape_origin = f->shape_origin,
                                            .shape_binding = f->shape_binding,
                                            .path_align = f->path_align,
                                            .path_effect = f->path_effect,
                                            .along_start = f->along_start,
                                            .along_end = f->along_end,
                                            .along_length = f->along_length};
    o->shape_id = f->shape_id;
    memcpy(o->shape_box, f->shape_box, sizeof(o->shape_box));
    memcpy(o->path_bindings, f->path_bindings, sizeof(o->path_bindings));
    memcpy(o->path_set, f->path_set, sizeof(o->path_set));
    memcpy(o->path_lengths, f->path_lengths, sizeof(o->path_lengths));
    memcpy(o->path_origins, f->path_origins, sizeof(o->path_origins));
}

void litryn_publish_outline_to(const litryn_publishing_outline_fields *o,
                               litryn_publishing_frame *f)
{
    f->shaped = o->shaped;
    f->along = o->along;
    f->path_bottom = o->path_bottom;
    f->path_written = o->path_written;
    f->shape = o->shape;
    f->shape_origin = o->shape_origin;
    f->shape_binding = o->shape_binding;
    f->path_align = o->path_align;
    f->path_effect = o->path_effect;
    f->along_start = o->along_start;
    f->along_end = o->along_end;
    f->along_length = o->along_length;
    f->shape_id = o->shape_id;
    memcpy(f->shape_box, o->shape_box, sizeof(f->shape_box));
    memcpy(f->path_bindings, o->path_bindings, sizeof(f->path_bindings));
    memcpy(f->path_set, o->path_set, sizeof(f->path_set));
    memcpy(f->path_lengths, o->path_lengths, sizeof(f->path_lengths));
    memcpy(f->path_origins, o->path_origins, sizeof(f->path_origins));
}

/* A frame's `vertical-align:`, where its composed text stands in its box: a word, its bytes at
 * `spelled`. A shape's room changes with height, so its lines stay where composition set them. */
litryn_result litryn_publish_vertical_align(collector *c, litryn_authored_handle value, bool shaped,
                                            unsigned char *out, litryn_authored_origin *spelled)
{
    static const char *const aligns[] = {"top", "center", "bottom", "justify"};
    TRY(litryn_publish_whole(c, value, spelled));
    litryn_authored_node_info n;
    TRY(node(c, value, &n));
    const char *word = "";
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        TRY(litryn_publish_name(c, value, &word));
    }
    size_t chosen = 4;
    for (size_t j = 0; j < 4 && chosen == 4; ++j)
    {
        chosen = !strcmp(word, aligns[j]) ? j : chosen;
    }
    if (chosen == 4 || (chosen && shaped))
    {
        return hinted(c, *spelled, LITRYN_PUBLISHING_HINT_FRAME_ALIGN);
    }
    *out = (unsigned char)chosen;
    return LITRYN_OK;
}

litryn_result litryn_publish_furniture_record(collector *c, litryn_authored_handle h,
                                              litryn_publishing_story *story,
                                              litryn_publishing_furniture *out)
{
    const char *const names[] = {"*id",         "x",          "y",
                                 "width",       "height",     "body",
                                 "style",       "area",       "fill",
                                 "stroke",      "corner",     "shape",
                                 "along",       "path-side",  "path-align",
                                 "path-effect", "path-start", "path-end",
                                 "grow",        "text-style", "vertical-align",
                                 "inset"};
    litryn_authored_handle v[22];
    const litryn_authored_origin spelled = c->report.origin;
    TRY(litryn_publish_fields(c, h, names, 22, 0, v));
    litryn_u64 styled = 0;
    size_t library[3];
    size_t objects[22];
    litryn_publish_object_stack stack;
    TRY(litryn_publish_object_style(c, h, "frame", names, 22, 6, v, &styled, library, objects,
                                    &stack));
    /* A shape or a path, as a page's frame takes them: no box, area or corner with
     * either, and path options only with a path. */
    const bool along = litryn_authored_handle_is_valid(v[12]);
    const bool shaped = along || litryn_authored_handle_is_valid(v[11]);
    {
        static const unsigned boxed[] = {3, 4, 7, 10, 11};
        for (size_t i = 0; i < 5 + 5; ++i)
        {
            const unsigned k = i < 5 ? boxed[i] : (unsigned)(i - 5 + 13);
            if (litryn_authored_handle_is_valid(v[k]) &&
                (i < 5 ? shaped && (along || k != 11) : !along))
            {
                litryn_authored_origin at;
                TRY(litryn_publish_field_binding(c, h, names[k], &at, &at));
                return hinted(c, at,
                              along || i >= 5 ? LITRYN_PUBLISHING_HINT_FRAME_ALONG
                                              : LITRYN_PUBLISHING_HINT_FRAME_SHAPE);
            }
        }
    }
    for (size_t k = 20; along && k < 22; ++k)
    {
        if (litryn_authored_handle_is_valid(v[k]) || objects[k] != SIZE_MAX)
        {
            litryn_authored_origin at;
            TRY(litryn_publish_field_binding(c, h, names[k], &at, &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_FRAME_ALONG);
        }
    }
    /* A rectangle's omitted sizes fit its text, as a page's frame's do. */
    const bool rectangular = !shaped && !litryn_authored_handle_is_valid(v[7]);
    litryn_publishing_frame_fit fit = {0};
    TRY(litryn_publish_grow_option(c, h, v[18], rectangular, &fit));
    if (fit.grow && litryn_authored_handle_is_valid(v[4]))
    {
        return hinted(c, fit.grow_binding, LITRYN_PUBLISHING_HINT_FRAME_GROW);
    }
    fit.wide = rectangular && !litryn_authored_handle_is_valid(v[3]);
    if (rectangular && !litryn_authored_handle_is_valid(v[4]) && !fit.grow)
    {
        fit.grow = LITRYN_PUBLISHING_GROW_DOWN;
    }
    if (!litryn_authored_handle_is_valid(v[5]))
    {
        /* A frame in an artwork holds its own text; one reading a story could be used once. */
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_ARTWORK_TEXT);
    }
    litryn_publishing_furniture item = {.id = "", .outline = {.shape = SIZE_MAX, .shape_id = ""}};
    TRY(litryn_publish_frame_id(c, v[0], &item.id));
    for (size_t i = 0; i < 4; ++i)
    {
        /* Unstated, x and y are 0 (LANGUAGE §12); either may be negative. */
        item.lengths[i] = item.insets[i] =
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
        if (litryn_authored_handle_is_valid(v[i + 1]))
        {
            TRY(i < 2 ? litryn_publish_signed_length(c, v[i + 1], &item.lengths[i])
                      : litryn_publish_length(c, v[i + 1], &item.lengths[i]));
            TRY(litryn_publish_whole(c, v[i + 1], &item.values[i]));
        }
    }
    if (litryn_authored_handle_is_valid(v[7]))
    {
        TRY(litryn_publish_area_geometry(c, v[7], v + 1, &item.area, item.lengths));
    }
    TRY(litryn_publish_frame_inset(c, v[21], objects[21], &stack, 21, item.insets,
                                   item.inset_values, &item.inset_value));
    if (fit.wide || fit.grow)
    {
        litryn_publishing_frame sized = {.fit = fit};
        memcpy(sized.lengths + LITRYN_PUBLISHING_X, item.lengths, sizeof(item.lengths));
        memcpy(sized.lengths + LITRYN_PUBLISHING_INSET_TOP, item.insets, sizeof(item.insets));
        TRY(litryn_publish_fit_frame(c, &sized));
        memcpy(item.lengths, sized.lengths + LITRYN_PUBLISHING_X, sizeof(item.lengths));
        item.fit = sized.fit;
    }
    if (story)
    {
        litryn_authored_node_info n;
        TRY(litryn_publish_kind(c, v[5], LITRYN_AUTHORED_CONTENT, &n));
        story->body = v[5];
        TRY(litryn_publish_text_wrapper(c, story));
        TRY(litryn_publish_text_style_option(c, h, "text-style", v[19], story));
    }
    if (litryn_authored_handle_is_valid(v[20]))
    {
        TRY(litryn_publish_vertical_align(c, v[20], shaped, &item.vertical_align,
                                          &item.align_value));
    }
    /* Its node is the next one: its text is read before its row is added. */
    bool merged = false;
    TRY(litryn_publish_frame_paint(c, h, v + 8, BOX_LINE, library, &stack, 9,
                                   c->model->nodes.length, &item.paint_box, &merged));
    if ((styled || merged) && item.paint_box)
    {
        /* What its style gives is the style's: an editor writes the frame's own option. */
        TRY(litryn_publish_unstyle_graphic(
            c, (litryn_publishing_graphic *)c->model->frame_paints.data + item.paint_box - 1));
    }
    if (shaped)
    {
        /* Its outline or path, read as a page's frame reads it: a geometry call or a declared
         * outline's name, in an artwork with the inputs of the instance being read;
         * litryn_publish_frame_shapes resolves it. */
        const unsigned k = along ? 12u : 11u;
        const litryn_publishing_hint hint =
            along ? LITRYN_PUBLISHING_HINT_FRAME_ALONG : LITRYN_PUBLISHING_HINT_FRAME_SHAPE;
        litryn_publishing_frame f = {
            .shape_id = "", .own_id = "", .own_page_id = "", .story_id = ""};
        TRY(litryn_publish_field_binding(c, h, names[k], &f.shape_origin, &f.shape_binding));
        litryn_authored_node_info info;
        TRY(node(c, v[k], &info));
        if (info.kind != LITRYN_AUTHORED_CONSTRUCT_INVOCATION &&
            info.kind != LITRYN_AUTHORED_SYMBOL)
        {
            return hinted(c, f.shape_origin, hint);
        }
        f.shape = SIZE_MAX;
        TRY(litryn_publish_clip_value(c, v[k], &f.shape, &f.shape_id));
        TRY(litryn_publish_path_options(c, h, v + 13, &f));
        if (item.paint_box &&
            ((const litryn_publishing_graphic *)c->model->frame_paints.data)[item.paint_box - 1]
                .edges)
        {
            litryn_authored_origin at;
            TRY(litryn_publish_field_binding(c, h, "stroke", &at, &at));
            return hinted(c, at, hint); /* An outline has no edges. */
        }
        f.shaped = true;
        f.along = along;
        litryn_publish_outline_of(&f, &item.outline);
    }
    *out = item;
    return LITRYN_OK;
}

/* The geometry calls (LANGUAGE §3, §5): written where a value is expected, each is an outline.
 */
bool litryn_publish_geometry_name(const char *command)
{
    return !strcmp(command, "rectangle") || !strcmp(command, "ellipse") ||
           !strcmp(command, "path") || !strcmp(command, "union") || !strcmp(command, "intersect") ||
           !strcmp(command, "subtract");
}

/* The booleans, each one operation: `\\subtract` removes later outlines from the first. */
bool litryn_publish_boolean_name(const char *command, litryn_path_combine_kind *kind)
{
    static const char *const operations[] = {"union", "intersect", "subtract"};
    static const litryn_path_combine_kind kinds[] = {LITRYN_PATH_UNION, LITRYN_PATH_INTERSECT,
                                                     LITRYN_PATH_SUBTRACT};
    for (size_t i = 0; i < 3; ++i)
    {
        if (!strcmp(command, operations[i]))
        {
            if (kind)
            {
                *kind = kinds[i];
            }
            return true;
        }
    }
    return false;
}

/* The bytes of a call's name: what a rename of a declared outline rewrites where it is drawn. */
litryn_result litryn_publish_call_name_origin(collector *c, litryn_authored_handle h,
                                              litryn_authored_origin *out)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    for (size_t i = 0; i < n.origin_count; ++i)
    {
        litryn_authored_origin o;
        TRY(litryn_authored_result_origin(c->authored, h, i, &o));
        if (o.role == LITRYN_AUTHORED_ORIGIN_NAME)
        {
            *out = o;
            return LITRYN_OK;
        }
    }
    return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_FORM);
}

/* A boolean's operands (LANGUAGE §5): geometry calls and declared outlines written as
 * commands, `\\lens(x:, y:)`. Blank text between them, as between tree children, has no meaning. */
static litryn_result outline_operands(collector *c, body_parts *parts, size_t parent, size_t *count)
{
    if (!litryn_authored_handle_is_valid(parts->body))
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_next_part(c, parts));
    while (litryn_authored_handle_is_valid(parts->part))
    {
        if (!omitted(c, parts->part)) /* One left out is as if not written. */
        {
            size_t row;
            TRY(litryn_publish_outline_row(c, parts->part, parent, NULL, &row));
            ++*count;
        }
        TRY(litryn_publish_next_part(c, parts));
    }
    return LITRYN_OK;
}

/* A boolean's own outline row, its operands after it: at least two, at most
 * LITRYN_PATH_MAX_OPERANDS, nested at most LITRYN_PUBLISHING_SHAPE_DEPTH deep. */
litryn_result litryn_publish_boolean_row(collector *c, litryn_publishing_shape *row,
                                         litryn_authored_handle body,
                                         litryn_authored_origin spelled, size_t *out)
{
    litryn_publishing *m = c->model;
    row->kind = LITRYN_PUBLISHING_SHAPE_COMBINE;
    *out = m->shapes.length;
    TRY(litryn_vector_append(&m->shapes, row, 1));
    if (c->shape_depth + 1 >= LITRYN_PUBLISHING_SHAPE_DEPTH)
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
    }
    ++c->shape_depth;
    size_t count = 0;
    body_parts operands = {.body = body};
    TRY(outline_operands(c, &operands, *out, &count));
    --c->shape_depth;
    if (count > LITRYN_PATH_MAX_OPERANDS)
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_SHAPE_LIMIT);
    }
    return count < 2
               ? short_of_parts(c, &operands, spelled, spelled, LITRYN_PUBLISHING_HINT_SHAPE_FORM)
               : LITRYN_OK;
}

/* One outline (LANGUAGE §5): a geometry call written where a value is expected, named `id` by
 * a `\\let` or anonymous, or in a boolean's body (`parent`) a declared outline's name written as a
 * command. Its x and y offset it, zero unless written; a rectangle and an ellipse need their width
 * and height. What only a drawn shape has, its paint and layer, is an error here. */
litryn_result litryn_publish_outline_row(collector *c, litryn_authored_handle h, size_t parent,
                                         const char *id, size_t *out)
{
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, h, &spelled));
    litryn_authored_node_info info;
    TRY(node(c, h, &info));
    const char *command = "";
    bool simple = false;
    bool qualified = false;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_publish_simple_name(c, h, &command, &simple));
        /* A library's outline joins a boolean by its qualified name, `\\house.lens`. */
        if (!simple && parent != SIZE_MAX)
        {
            TRY(litryn_publish_qualified_call(c, h, &command, &qualified));
            simple = qualified;
        }
    }
    /* A declared outline is written as a command only where it joins a boolean. */
    if (!simple || (parent == SIZE_MAX && !litryn_publish_geometry_name(command)))
    {
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_SHAPE_FORM);
    }
    static const char *const drawn[] = {"fill", "stroke", "layer", "area"};
    for (size_t i = 0; i < sizeof(drawn) / sizeof(drawn[0]); ++i)
    {
        litryn_authored_origin value;
        litryn_authored_origin binding;
        TRY(litryn_publish_field_binding(c, h, drawn[i], &value, &binding));
        if (binding.length)
        {
            return hinted(c, binding, LITRYN_PUBLISHING_HINT_GEOMETRY_PAINT);
        }
    }
    const bool box = !strcmp(command, "rectangle") || !strcmp(command, "ellipse");
    const bool path = !strcmp(command, "path");
    litryn_path_combine_kind combine = LITRYN_PATH_UNION;
    const bool boolean = litryn_publish_boolean_name(command, &combine);

    enum
    {
        X,
        Y,
        WIDTH,
        HEIGHT,
        BODY,
        CORNER
    };

    static const char *const sized[] = {"x", "y", "width", "height", "corner"};
    static const char *const drawing[] = {"x", "y", "body"};
    litryn_authored_handle v[6];
    for (size_t i = 0; i < 6; ++i)
    {
        v[i] = litryn_authored_handle_null();
    }
    if (box)
    {
        /* Only a rectangle takes `corner:`: geometry, not paint (LANGUAGE §5). */
        litryn_authored_handle w[5];
        TRY(litryn_publish_fields(c, h, sized, !strcmp(command, "rectangle") ? 5 : 4, 0, w));
        for (size_t i = 0; i < 4; ++i)
        {
            v[i] = w[i];
        }
        v[CORNER] = !strcmp(command, "rectangle") ? w[4] : litryn_authored_handle_null();
    }
    else
    {
        litryn_authored_handle w[3];
        TRY(litryn_publish_fields(c, h, drawing, path || boolean ? 3 : 2, 0, w));
        v[X] = w[0];
        v[Y] = w[1];
        v[BODY] = path || boolean ? w[2] : litryn_authored_handle_null();
    }
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_publishing_shape row = {.id = "",
                                   .use_id = "",
                                   .parent = parent,
                                   .use = SIZE_MAX,
                                   .combine = combine,
                                   .lengths = {zero, zero, zero, zero}};
    row.id = row.use_id = "";
    if (id)
    {
        TRY(held_copy(c->model, id, &row.id));
    }
    for (size_t i = 0; i < 4; ++i)
    {
        if (!litryn_authored_handle_is_valid(v[i]))
        {
            if (box && i >= 2)
            {
                return hinted(c, spelled, LITRYN_PUBLISHING_HINT_SHAPE_FORM);
            }
            continue;
        }
        TRY(i < 2 ? litryn_publish_signed_length(c, v[i], &row.lengths[i])
                  : litryn_publish_length(c, v[i], &row.lengths[i]));
        TRY(litryn_publish_whole(c, v[i], &row.origins[i]));
        if (i >= 2 && !row.lengths[i].absolute.numerator)
        {
            c->report.origin = row.origins[i];
            return inadmissible(c);
        }
    }
    if (litryn_authored_handle_is_valid(v[CORNER]))
    {
        litryn_publishing_corner_part written = {0}; /* Only its corners are kept. */
        TRY(litryn_publish_corner_field(c, v[CORNER], &written));
        row.corner = written.corner;
    }
    c->report.origin = spelled;
    TRY(litryn_publish_declaration_origins(c, h, &row.whole, &row.declaration));
    if (boolean)
    {
        return litryn_publish_boolean_row(c, &row, v[BODY], spelled, out);
    }
    if (box)
    {
        row.kind = !strcmp(command, "ellipse") ? LITRYN_PUBLISHING_SHAPE_ELLIPSE
                                               : LITRYN_PUBLISHING_SHAPE_RECTANGLE;
    }
    else if (path)
    {
        row.kind = LITRYN_PUBLISHING_SHAPE_PATH;
        TRY(litryn_publish_path_body(c, v[BODY], spelled, row.lengths, &row.written,
                                     &row.written_count));
    }
    else
    {
        row.kind = LITRYN_PUBLISHING_SHAPE_USE;
        row.use_id = command;
        TRY(litryn_publish_call_name_origin(c, h, &row.use_origin));
    }
    *out = c->model->shapes.length;
    return litryn_vector_append(&c->model->shapes, &row, 1);
}

/* A hidden value holding what `h` writes, resolved as a `\\let` value is where `h` stands (in the
 * document and the instance reading it): what an input is given or defaults to when it is written
 * out rather than named, whose id `#N` its name then reads as (bound_name). A list, a record or an
 * outline stays as written, so one written in a Lua spelling, which is read elsewhere, is refused
 * at `h`: Lua gives one by a `\\let` name. */
static litryn_result hidden_value(collector *c, litryn_authored_handle h, const char **as)
{
    litryn_publishing_value v = {
        .id = "", .expression = h, .record = SIZE_MAX, .state = VALUE_UNVISITED};
    TRY(litryn_publish_whole(c, h, &v.whole));
    v.declaration = v.spelled = v.whole;
    TRY(litryn_publish_held_numbered(c->model, "#", c->hidden, &v.id));
    ++c->hidden;
    TRY(litryn_vector_append(&c->model->values, &v, 1));
    ++c->model->field_count;
    const size_t at = c->model->values.length - 1;
    const size_t names_read = c->names_read;
    const size_t first_name = c->first_name;
    c->names_read = 0;
    const litryn_result read = litryn_publish_value_resolve(c, at);
    c->names_read = names_read;
    c->first_name = first_name;
    TRY(read);
    const litryn_publishing_value_kind kind =
        ((const litryn_publishing_value *)c->model->values.data)[at].kind;
    if (c->home_authored &&
        (kind == LITRYN_PUBLISHING_VALUE_LIST || kind == LITRYN_PUBLISHING_VALUE_RECORD ||
         kind == LITRYN_PUBLISHING_VALUE_OUTLINE))
    {
        return hinted(c, v.whole, LITRYN_PUBLISHING_HINT_INPUT_FORM);
    }
    *as = v.id;
    return LITRYN_OK;
}

/* A hidden value no source writes: what a required input reads as in its declared artwork, which
 * no use draws so (LANGUAGE §12 "Inputs"): 1pt, 0deg, 100%, 1, an empty string, or `[]`. */
static litryn_result neutral_value(collector *c, unsigned char kind, litryn_authored_origin at,
                                   const char **as)
{
    litryn_publishing_value v = {.id = "",
                                 .expression = litryn_authored_handle_null(),
                                 .record = SIZE_MAX,
                                 .whole = at,
                                 .declaration = at,
                                 .state = VALUE_RESOLVED};
    const litryn_quantity_rational one = {1, 1, false};
    switch (kind)
    {
        case LITRYN_PUBLISHING_INPUT_LENGTH:
            v.value =
                (litryn_quantity){.kind = LITRYN_QUANTITY_LENGTH,
                                  .as.length = {.absolute = {1, 72, false}, .em = {0, 1, false}}};
            break;
        case LITRYN_PUBLISHING_INPUT_ANGLE:
            v.value = (litryn_quantity){.kind = LITRYN_QUANTITY_ANGLE, .as.angle = {0, 1, false}};
            break;
        case LITRYN_PUBLISHING_INPUT_PERCENTAGE:
            v.value = (litryn_quantity){.kind = LITRYN_QUANTITY_RATIO, .as.ratio = one};
            break;
        case LITRYN_PUBLISHING_INPUT_STRING:
            v.kind = LITRYN_PUBLISHING_VALUE_STRING;
            break;
        case LITRYN_PUBLISHING_INPUT_LIST:
            v.kind = LITRYN_PUBLISHING_VALUE_LIST;
            break;
        default:
            v.value = (litryn_quantity){.kind = LITRYN_QUANTITY_SCALAR, .as.scalar = one};
            break;
    }
    TRY(litryn_publish_held_numbered(c->model, "#", c->hidden, &v.id));
    ++c->hidden;
    TRY(litryn_vector_append(&c->model->values, &v, 1));
    ++c->model->field_count;
    *as = v.id;
    return LITRYN_OK;
}

/* The kind of value a bound name reads as (LANGUAGE §12 "Inputs"): `true` and `false` a
 * boolean, a built-in colour a colour, a declared value its own kind, `none` a word (CHOICE), and
 * where `words` are read (a `\\choice`'s entries, a value given an input of words) any other name
 * a word too; `*whole` for a number with no fraction. A line, a record or no value at all is
 * refused at `at`. */
litryn_result litryn_publish_bound_kind(collector *c, const char *as, litryn_authored_origin at,
                                        bool words, unsigned char *kind, bool *whole)
{
    *whole = false;
    if (!strcmp(as, "true") || !strcmp(as, "false"))
    {
        *kind = LITRYN_PUBLISHING_INPUT_BOOLEAN;
        return LITRYN_OK;
    }
    if (litryn_color_builtin(as, NULL, NULL))
    {
        *kind = LITRYN_PUBLISHING_INPUT_COLOR;
        return LITRYN_OK;
    }
    size_t named;
    TRY(litryn_publish_value_named(c, as, &named));
    if (named == SIZE_MAX && litryn_color_release(as, NULL, NULL))
    {
        *kind = LITRYN_PUBLISHING_INPUT_COLOR;
        return LITRYN_OK;
    }
    if (named == SIZE_MAX && (words || !strcmp(as, "none")) && as[0] != '#' && !strchr(as, '.'))
    {
        *kind = LITRYN_PUBLISHING_INPUT_CHOICE;
        return LITRYN_OK;
    }
    if (named == SIZE_MAX)
    {
        return hinted(c, at, LITRYN_PUBLISHING_HINT_VALUE_UNKNOWN);
    }
    TRY(litryn_publish_value_resolve(c, named));
    const litryn_publishing_value *v =
        (const litryn_publishing_value *)c->model->values.data + named;
    switch (v->kind)
    {
        case LITRYN_PUBLISHING_VALUE_QUANTITY:
            *kind = v->value.kind == LITRYN_QUANTITY_LENGTH  ? LITRYN_PUBLISHING_INPUT_LENGTH
                    : v->value.kind == LITRYN_QUANTITY_ANGLE ? LITRYN_PUBLISHING_INPUT_ANGLE
                    : v->value.kind == LITRYN_QUANTITY_RATIO ? LITRYN_PUBLISHING_INPUT_PERCENTAGE
                                                             : LITRYN_PUBLISHING_INPUT_NUMBER;
            *whole = v->value.kind == LITRYN_QUANTITY_SCALAR && v->value.as.scalar.denominator == 1;
            return LITRYN_OK;
        case LITRYN_PUBLISHING_VALUE_COLOR:
            *kind = LITRYN_PUBLISHING_INPUT_COLOR;
            return LITRYN_OK;
        case LITRYN_PUBLISHING_VALUE_GRADIENT:
            *kind = LITRYN_PUBLISHING_INPUT_PAINT;
            return LITRYN_OK;
        case LITRYN_PUBLISHING_VALUE_STRING:
            *kind = LITRYN_PUBLISHING_INPUT_STRING;
            return LITRYN_OK;
        case LITRYN_PUBLISHING_VALUE_LIST:
            *kind = LITRYN_PUBLISHING_INPUT_LIST;
            return LITRYN_OK;
        case LITRYN_PUBLISHING_VALUE_OUTLINE:
            *kind = LITRYN_PUBLISHING_INPUT_GEOMETRY;
            return LITRYN_OK;
        default:
            return hinted(c, at, LITRYN_PUBLISHING_HINT_INPUT_FORM);
    }
}

/* What a value `h` binds an input to, read where it is written (the calling document, or the
 * declaring one for a default), as a `\\let` value is: a bare name as it reads there, a declared
 * name or a word (an input of the enclosing artwork's reads as its own
 * binding), `true` or `false`, `none`, or else a hidden value holding what is written. */
litryn_result litryn_publish_bind_value(collector *c, litryn_authored_handle h, const char **as)
{
    *as = "";
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    if (n.kind == LITRYN_AUTHORED_SYMBOL && !n.issue_count)
    {
        return litryn_publish_qualified_symbol(c, h, as);
    }
    if (n.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL && !n.issue_count)
    {
        litryn_u32 value = 0;
        TRY(litryn_authored_result_scalar(c->authored, h, &value));
        *as = value ? "true" : "false";
        return LITRYN_OK;
    }
    if (n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL && !n.issue_count)
    {
        litryn_u32 sentinel = 0;
        TRY(litryn_authored_result_scalar(c->authored, h, &sentinel));
        if (sentinel == LITRYN_AUTHORED_SENTINEL_NONE)
        {
            *as = "none";
            return LITRYN_OK;
        }
    }
    /* A call whose Lua answers a name, a word or a Boolean binds it as written so; any other
     * answer is a hidden value of the call, which reads what it spells (value_answered). */
    size_t fragment;
    litryn_authored_handle answer;
    bool stand_in;
    TRY(litryn_publish_lua_spelled(c, h, &fragment, &answer, &stand_in));
    if (litryn_authored_handle_is_valid(answer))
    {
        litryn_authored_origin call;
        TRY(litryn_publish_whole(c, h, &call));
        spelled_frame held;
        litryn_publish_spelled_enter(c, fragment, &held);
        litryn_authored_node_info spelled;
        litryn_result read = node(c, answer, &spelled);
        const bool empty_list =
            read == LITRYN_OK && stand_in && spelled.kind == LITRYN_AUTHORED_SEQUENCE;
        const bool named = read == LITRYN_OK && !spelled.issue_count &&
                           (spelled.kind == LITRYN_AUTHORED_SYMBOL ||
                            spelled.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL ||
                            spelled.kind == LITRYN_AUTHORED_SENTINEL_LITERAL);
        if (named)
        {
            read = litryn_publish_bind_value(c, answer, as);
        }
        TRY(litryn_publish_spelled_leave(c, &held, read, call));
        if (named)
        {
            return LITRYN_OK;
        }
        if (empty_list)
        {
            /* Before Lua gives the list, the empty one a required list input reads. */
            return neutral_value(c, LITRYN_PUBLISHING_INPUT_LIST, call, as);
        }
    }
    return hidden_value(c, h, as);
}

/* Whether two bindings read alike: the same name or word, or values equal exactly (a quantity's
 * reduced fractions, a colour's channels and ink, a gradient's stops, a string's bytes, a list
 * written alike in one document). */
litryn_result litryn_publish_bound_equal(collector *c, const char *a, const char *b, bool *out)
{
    *out = !strcmp(a, b);
    if (*out)
    {
        return LITRYN_OK;
    }
    /* A word names no value (no declared name is one), so it equals only itself. */
    size_t x;
    size_t y;
    TRY(litryn_publish_value_named(c, a, &x));
    TRY(litryn_publish_value_named(c, b, &y));
    if (x == SIZE_MAX || y == SIZE_MAX)
    {
        return LITRYN_OK;
    }
    TRY(litryn_publish_value_resolve(c, x));
    TRY(litryn_publish_value_resolve(c, y));
    const litryn_publishing_value *values = c->model->values.data;
    const litryn_publishing_value *v = values + x;
    const litryn_publishing_value *w = values + y;
    if (v->kind != w->kind)
    {
        return LITRYN_OK;
    }
    switch (v->kind)
    {
        case LITRYN_PUBLISHING_VALUE_QUANTITY:
            if (v->value.kind == w->value.kind && v->contextual == w->contextual)
            {
                TRY(litryn_quantity_equal(v->value, w->value, out));
            }
            return LITRYN_OK;
        case LITRYN_PUBLISHING_VALUE_COLOR:
            *out = v->rgb == w->rgb && litryn_ink_equal(&v->ink, &w->ink);
            return LITRYN_OK;
        case LITRYN_PUBLISHING_VALUE_GRADIENT:
            *out = litryn_gradient_equal(&v->gradient, &w->gradient);
            return LITRYN_OK;
        case LITRYN_PUBLISHING_VALUE_STRING:
        {
            const char *strings = c->model->strings.data;
            *out = !strcmp(strings + v->string, strings + w->string);
            return LITRYN_OK;
        }
        case LITRYN_PUBLISHING_VALUE_LIST:
        {
            /* Written alike in one document read alike: a list holds lengths, words and names
             * that document reads, outside every instance (a literal list in an artwork is its
             * own). */
            if (!litryn_authored_handle_is_valid(v->expression) ||
                !litryn_authored_handle_is_valid(w->expression) ||
                v->spelled.length != w->spelled.length ||
                v->spelled.source_entry != w->spelled.source_entry || v->spelled.length >= 256 ||
                c->home_authored)
            {
                *out = litryn_authored_handle_equal(v->expression, w->expression);
                return LITRYN_OK;
            }
            char left[256];
            char right[256];
            TRY(litryn_authored_result_copy_origin(c->authored, &v->spelled, c->model->id,
                                                   c->model->source, left));
            TRY(litryn_authored_result_copy_origin(c->authored, &w->spelled, c->model->id,
                                                   c->model->source, right));
            *out = !memcmp(left, right, v->spelled.length);
            return LITRYN_OK;
        }
        default:
            return LITRYN_OK;
    }
}

/* Whether an input of kind `input` takes a value of kind `given` (litryn_publish_bound_kind): a
 * paint a colour too, a number a whole one, an integer only one. */
bool litryn_publish_input_takes(unsigned char input, unsigned char given, bool whole)
{
    return input == given ||
           (input == LITRYN_PUBLISHING_INPUT_PAINT && given == LITRYN_PUBLISHING_INPUT_COLOR) ||
           (input == LITRYN_PUBLISHING_INPUT_INTEGER && given == LITRYN_PUBLISHING_INPUT_NUMBER &&
            whole);
}

/* The type names of `inputs:` (LANGUAGE §12 "Inputs"), each a required input of that kind. */
static const struct
{
    const char *name;
    unsigned char kind;
} input_types[] = {{"length", LITRYN_PUBLISHING_INPUT_LENGTH},
                   {"percentage", LITRYN_PUBLISHING_INPUT_PERCENTAGE},
                   {"angle", LITRYN_PUBLISHING_INPUT_ANGLE},
                   {"number", LITRYN_PUBLISHING_INPUT_NUMBER},
                   {"integer", LITRYN_PUBLISHING_INPUT_INTEGER},
                   {"string", LITRYN_PUBLISHING_INPUT_STRING},
                   {"boolean", LITRYN_PUBLISHING_INPUT_BOOLEAN},
                   {"color", LITRYN_PUBLISHING_INPUT_COLOR},
                   {"paint", LITRYN_PUBLISHING_INPUT_PAINT},
                   {"geometry", LITRYN_PUBLISHING_INPUT_GEOMETRY},
                   {"list", LITRYN_PUBLISHING_INPUT_LIST}};

const char *litryn_publishing_input_type(unsigned char kind)
{
    for (size_t k = 0; k < sizeof(input_types) / sizeof(input_types[0]); ++k)
    {
        if (input_types[k].kind == kind)
        {
            return input_types[k].name;
        }
    }
    return "choice";
}

/* `\\choice([a, b, …])` (LANGUAGE §12 "Inputs"): one of those, the first the default, at most 64,
 * all different. Of values when every entry is a declared name or a value written in place, all of
 * the first's kind (a built-in colour is a colour); of words when none is; a mix of the two is
 * refused at the `\\choice` (3365). Each entry is bound as a default is; `as` takes the first. */
static litryn_result input_choice(collector *c, litryn_authored_handle h, size_t row,
                                  litryn_publishing_input *input, const char **as)
{
    litryn_authored_handle values = litryn_authored_handle_null();
    const char *const names[] = {"*values"};
    TRY(litryn_publish_fields(c, h, names, 1, 1, &values));
    litryn_authored_node_info list = {0};
    if (litryn_authored_handle_is_valid(values))
    {
        TRY(node(c, values, &list));
    }
    if (list.kind != LITRYN_AUTHORED_SEQUENCE || !list.entry_count)
    {
        return hinted(c, input->declaration, LITRYN_PUBLISHING_HINT_INPUT_FORM);
    }
    const size_t from = c->model->choices.length;
    for (size_t i = 0; i < list.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, values, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_publishing_choice entry = {.input = row};
        TRY(litryn_publish_whole(c, e.target, &entry.at));
        TRY(litryn_publish_bind_value(c, e.target, &entry.as));
        unsigned char kind;
        bool whole_number;
        TRY(litryn_publish_bound_kind(c, entry.as, entry.at, true, &kind, &whole_number));
        if (kind == LITRYN_PUBLISHING_INPUT_BOOLEAN)
        {
            kind = LITRYN_PUBLISHING_INPUT_CHOICE; /* `true` and `false` are words too. */
        }
        if (c->model->choices.length == from)
        {
            input->kind = kind;
        }
        if ((kind == LITRYN_PUBLISHING_INPUT_CHOICE) !=
            (input->kind == LITRYN_PUBLISHING_INPUT_CHOICE))
        {
            return hinted(c, input->spelled, LITRYN_PUBLISHING_HINT_CHOICE_MIX);
        }
        bool fresh = kind == input->kind;
        const litryn_publishing_choice *seen = c->model->choices.data;
        for (size_t k = from; fresh && k < c->model->choices.length; ++k)
        {
            bool same;
            TRY(litryn_publish_bound_equal(c, seen[k].as, entry.as, &same));
            fresh = !same;
        }
        if (!fresh)
        {
            return hinted(c, entry.at, LITRYN_PUBLISHING_HINT_INPUT_FORM);
        }
        TRY(litryn_vector_append(&c->model->choices, &entry, 1));
    }
    if (c->model->choices.length == from)
    {
        return hinted(c, input->declaration, LITRYN_PUBLISHING_HINT_INPUT_FORM);
    }
    *as = ((const litryn_publishing_choice *)c->model->choices.data)[from].as;
    return LITRYN_OK;
}

/* An input's type and default (LANGUAGE §12 "Inputs"): a type name makes a required input, whose
 * declared artwork reads a neutral value (neutral_value; `false`, black); a `\\choice` one of its
 * entries; any other value a default of its kind, bound in the declaring document. A whole number
 * written without a fraction is an integer input, any other number a number input. A line or a
 * record is no input's value, and `symbol` no type: a choice of words is written `\\choice`. */
static litryn_result input_default(collector *c, litryn_authored_handle h, size_t row,
                                   litryn_publishing_input *input, const char **as)
{
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    const char *called = "";
    bool simple = false;
    if (n.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_publish_simple_name(c, h, &called, &simple));
    }
    if (simple && !strcmp(called, "choice"))
    {
        return input_choice(c, h, row, input, as);
    }
    if (n.kind == LITRYN_AUTHORED_SYMBOL)
    {
        const char *spelled = "";
        TRY(litryn_publish_qualified_symbol(c, h, &spelled));
        for (size_t k = 0; k < sizeof(input_types) / sizeof(input_types[0]); ++k)
        {
            if (strcmp(spelled, input_types[k].name))
            {
                continue;
            }
            input->kind = input_types[k].kind;
            input->required = true;
            if (input->kind == LITRYN_PUBLISHING_INPUT_GEOMETRY)
            {
                /* No outline stands for every outline a use gives. */
                return hinted(c, input->declaration, LITRYN_PUBLISHING_HINT_INPUT_FORM);
            }
            if (input->kind == LITRYN_PUBLISHING_INPUT_COLOR ||
                input->kind == LITRYN_PUBLISHING_INPUT_PAINT)
            {
                *as = "black";
                return LITRYN_OK;
            }
            if (input->kind == LITRYN_PUBLISHING_INPUT_BOOLEAN)
            {
                *as = "false";
                return LITRYN_OK;
            }
            return neutral_value(c, input->kind, input->spelled, as);
        }
    }
    TRY(litryn_publish_bind_value(c, h, as));
    bool whole_number = false;
    TRY(litryn_publish_bound_kind(c, *as, input->spelled, false, &input->kind, &whole_number));
    if (input->kind == LITRYN_PUBLISHING_INPUT_CHOICE)
    {
        /* A word alone is no default: a choice of words lists them. */
        return hinted(c, input->declaration, LITRYN_PUBLISHING_HINT_INPUT_FORM);
    }
    if (input->kind == LITRYN_PUBLISHING_INPUT_NUMBER && whole_number && input->text[0] &&
        !strchr(input->text, '.'))
    {
        input->kind = LITRYN_PUBLISHING_INPUT_INTEGER;
    }
    return LITRYN_OK;
}

/* `length` bytes of a string, with no NUL among them, held in the graph's strings: *out their
 * offset there, ended by a NUL. */
litryn_result litryn_publish_string_hold(litryn_publishing *m, const void *bytes, size_t length,
                                         size_t *out)
{
    if (!length)
    {
        *out = 0;
        return LITRYN_OK;
    }
    if (length == SIZE_MAX)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    TRY(litryn_vector_reserve(&m->strings, m->strings.length + length + 1));
    const size_t at = m->strings.length;
    TRY(litryn_vector_append(&m->strings, bytes, length));
    TRY(litryn_vector_append(&m->strings, "", 1));
    *out = at;
    return LITRYN_OK;
}

/* The string a binding reads as, decoded (litryn_publishing_text_input shows it): *out its offset
 * in the graph's strings. */
litryn_result litryn_publish_bound_string(collector *c, const char *as, size_t *out)
{
    *out = 0;
    size_t named;
    TRY(litryn_publish_value_named(c, as, &named));
    if (named != SIZE_MAX)
    {
        TRY(litryn_publish_value_resolve(c, named));
        *out = ((const litryn_publishing_value *)c->model->values.data)[named].string;
    }
    return LITRYN_OK;
}

/* `inputs: (name: default, ...)` on an artwork (LANGUAGE §12 "Inputs"): each named like no option
 * of a use and like no word of an option that reads its kind (input_word), at most 128, bound to
 * its default as the artwork's own instance `instance` reads it. */
/* The option that reads an input's kind and a word of which the input is named like (LANGUAGE §12
 * "Names"): read there, it would be the word; a choice of words is read where its first word is.
 * NULL for none. */
static const litryn_value_row *input_word(collector *c, const litryn_publishing_input *input)
{
    static const litryn_value_kind kinds[][2] = {
        [LITRYN_PUBLISHING_INPUT_LENGTH] = {LITRYN_VALUE_LENGTH, LITRYN_VALUE_EM},
        [LITRYN_PUBLISHING_INPUT_COLOR] = {LITRYN_VALUE_RECORD, LITRYN_VALUE_RECORD},
        [LITRYN_PUBLISHING_INPUT_PAINT] = {LITRYN_VALUE_RECORD, LITRYN_VALUE_RECORD},
        [LITRYN_PUBLISHING_INPUT_STRING] = {LITRYN_VALUE_STRING, LITRYN_VALUE_STRING},
        [LITRYN_PUBLISHING_INPUT_LIST] = {LITRYN_VALUE_KIND_COUNT, LITRYN_VALUE_KIND_COUNT},
        [LITRYN_PUBLISHING_INPUT_CHOICE] = {LITRYN_VALUE_SYMBOL, LITRYN_VALUE_SYMBOL},
        [LITRYN_PUBLISHING_INPUT_ANGLE] = {LITRYN_VALUE_ANGLE, LITRYN_VALUE_ANGLE},
        [LITRYN_PUBLISHING_INPUT_PERCENTAGE] = {LITRYN_VALUE_RATIO, LITRYN_VALUE_RATIO},
        [LITRYN_PUBLISHING_INPUT_NUMBER] = {LITRYN_VALUE_INTEGER, LITRYN_VALUE_FRACTION},
        [LITRYN_PUBLISHING_INPUT_INTEGER] = {LITRYN_VALUE_INTEGER, LITRYN_VALUE_FRACTION},
        [LITRYN_PUBLISHING_INPUT_BOOLEAN] = {LITRYN_VALUE_BOOLEAN, LITRYN_VALUE_BOOLEAN},
        [LITRYN_PUBLISHING_INPUT_GEOMETRY] = {LITRYN_VALUE_GEOMETRY, LITRYN_VALUE_GEOMETRY}};
    if (input->kind >= sizeof(kinds) / sizeof(kinds[0]))
    {
        return NULL;
    }
    if (input->kind == LITRYN_PUBLISHING_INPUT_CHOICE)
    {
        /* Its words are read where an option takes its first: none of that option's words. */
        const litryn_publishing_choice *entries = c->model->choices.data;
        for (size_t e = 0; e < c->model->choices.length; ++e)
        {
            if (entries[e].input != c->model->inputs.length)
            {
                continue;
            }
            for (size_t i = 0; i < litryn_value_matrix_count(); ++i)
            {
                const litryn_value_row *row = litryn_value_matrix_row(i);
                if (row->words[0] && strcmp(row->words, "*") &&
                    litryn_value_row_word(row, entries[e].as) &&
                    litryn_value_row_word(row, input->id))
                {
                    return row;
                }
            }
            return NULL;
        }
        return NULL;
    }
    const litryn_value_row *option = litryn_value_word_of_kind(kinds[input->kind][0], input->id);
    return option ? option : litryn_value_word_of_kind(kinds[input->kind][1], input->id);
}

static litryn_result artwork_inputs(collector *c, litryn_authored_handle record, size_t owner,
                                    size_t instance)
{
    static const char *const reserved[] = {"x",    "y",        "anchor", "layer",    "style",
                                           "alt",  "rotation", "wrap",   "wrap-gap", "wrap-side",
                                           "body", "width",    "height", "id"};
    litryn_authored_node_info n;
    TRY(node(c, record, &n));
    litryn_authored_origin located;
    TRY(litryn_publish_whole(c, record, &located));
    if (n.kind != LITRYN_AUTHORED_RECORD || n.entry_count > 128)
    {
        return hinted(c, located, LITRYN_PUBLISHING_HINT_INPUT_FORM);
    }
    const size_t first = c->model->inputs.length;
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, record, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_publishing_input input = {.id = "", .owner = owner};
        litryn_authored_handle expression;
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_FIELD, &expression));
        TRY(litryn_publish_name(c, e.target, &input.id));
        TRY(litryn_publish_whole(c, e.target, &input.declaration));
        bool taken = false;
        for (size_t k = 0; k < sizeof(reserved) / sizeof(reserved[0]); ++k)
        {
            taken = taken || !strcmp(input.id, reserved[k]);
        }
        const litryn_publishing_input *seen = c->model->inputs.data;
        for (size_t k = first; k < c->model->inputs.length; ++k)
        {
            taken = taken || !strcmp(seen[k].id, input.id);
        }
        if (taken)
        {
            return hinted(c, input.declaration, LITRYN_PUBLISHING_HINT_INPUT_FORM);
        }
        TRY(litryn_publish_whole(c, expression, &input.spelled));
        if (input.spelled.length < sizeof(input.text))
        {
            TRY(litryn_authored_result_copy_origin(c->authored, &input.spelled, c->model->id,
                                                   c->model->source, input.text));
        }
        bound_input bound = {.input = c->model->inputs.length};
        TRY(input_default(c, expression, bound.input, &input, &bound.as));
        const litryn_value_row *option = input_word(c, &input);
        if (option)
        {
            return word_name(c, input.declaration, option);
        }
        if (input.kind == LITRYN_PUBLISHING_INPUT_STRING)
        {
            TRY(litryn_publish_bound_string(c, bound.as, &input.string));
        }
        TRY(litryn_vector_append(&c->model->inputs, &input, 1));
        TRY(litryn_vector_append(&c->bound, &bound, 1));
        ++((artwork_instance *)c->model->artwork_instances.data)[instance].count;
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_artwork_declaration(collector *c, litryn_authored_handle h)
{
    const char *const names[] = {"*id", "inputs"};
    litryn_authored_handle v[2];
    TRY(litryn_publish_fields(c, h, names, 2, 1, v));
    litryn_publishing_owner owner = {
        .id = "", .drawn = "", .kind = LITRYN_PUBLISHING_OWNER_ARTWORK, .sequence = SIZE_MAX};
    const char *id = "";
    TRY(litryn_publish_symbol(c, v[0], &id));
    TRY(litryn_publish_whole(c, v[0], &owner.id_origin));
    /* A use is the artwork's name written as a command: no built-in command's name. */
    if (built_in_command(id))
    {
        return hinted(c, owner.id_origin, LITRYN_PUBLISHING_HINT_ARTWORK_NAME);
    }
    TRY(litryn_publish_library_declared(c, v[0], &id)); /* A library's is `house.header`. */
    TRY(litryn_publish_declaration_origins(c, h, &owner.whole, &owner.declaration));
    litryn_authored_handle body;
    TRY(litryn_publish_declaration_body(c, h, &body));
    if (litryn_authored_handle_is_valid(body))
    {
        TRY(litryn_publish_whole(c, body, &owner.body));
    }
    /* Its own instance reads its inputs' defaults (LANGUAGE §12 "Inputs"). */
    const size_t at = c->model->owners.length;
    const artwork_instance instance = {.artwork = at,
                                       .owner = at,
                                       .first = c->bound.length,
                                       .body = body,
                                       .unnamed_frames = c->unnamed_frames};
    TRY(litryn_vector_append(&c->model->artwork_instances, &instance, 1));
    const size_t in = c->model->artwork_instances.length - 1;
    if (litryn_authored_handle_is_valid(v[1]))
    {
        TRY(artwork_inputs(c, v[1], at, in));
    }
    c->scope = in;
    const litryn_result read = litryn_publish_tree_owner(c, owner, id, 0, body);
    c->scope = SIZE_MAX;
    return read;
}

static bool sided_margins(const litryn_publishing_edges *const *levels, size_t count);

/* `label-separator:` (LANGUAGE §8): a String litryn_counter_separator_valid admits, held in the
 * graph's names; anything else is refused at `spelled`. */
litryn_result litryn_publish_label_separator(collector *c, litryn_authored_handle value,
                                             litryn_authored_origin spelled, const char **out)
{
    litryn_authored_node_info n;
    TRY(node(c, value, &n));
    bool valid = false;
    litryn_vector text = {0};
    TRY(litryn_vector_init(&text, c->model->allocator, 1, 1));
    litryn_result r = LITRYN_OK;
    if (n.kind == LITRYN_AUTHORED_STRING_LITERAL && !n.flags && !n.issue_count)
    {
        size_t read = 0;
        bool decoded = false;
        r = litryn_authored_decode_string(c->model->source, c->model->id, c->authored, value,
                                          &c->budget, &text, &read, &decoded);
        valid = r == LITRYN_OK && decoded && litryn_counter_separator_valid(text.data, text.length);
        r = valid ? held_name(c->model, text.length ? text.data : "", text.length, out) : r;
        r = r == LITRYN_OK && !decoded ? malformed_value(c, value) : r;
    }
    litryn_vector_destroy(&text);
    TRY(r);
    return valid ? LITRYN_OK : hinted(c, spelled, LITRYN_PUBLISHING_HINT_LABEL_SEPARATOR);
}

/* `numbering:` (LANGUAGE §7 and §8): a style's name, or a page format, a string with text only
 * before one `{n}` or `{n:i}`, `{n:I}`, `{n:a}`, `{n:A}`, `{n:*}`. */
litryn_result litryn_publish_numbering_value(collector *c, litryn_authored_handle h,
                                             litryn_publishing_numbering *out)
{
    static const char *const styles[] = {"arabic",      "roman",   "upper-roman", "alpha",
                                         "upper-alpha", "symbols", "none"};
    TRY(litryn_publish_whole(c, h, &out->origin));
    litryn_authored_node_info v;
    TRY(node(c, h, &v));
    if (v.kind == LITRYN_AUTHORED_SENTINEL_LITERAL)
    {
        /* `none` is the language's sentinel, never a symbol. */
        litryn_u32 sentinel;
        TRY(litryn_authored_result_scalar(c->authored, h, &sentinel));
        if (sentinel != LITRYN_AUTHORED_SENTINEL_NONE)
        {
            return hinted(c, out->origin, LITRYN_PUBLISHING_HINT_NUMBERING);
        }
        out->style = LITRYN_PUBLISHING_NUMBERING_NONE;
        return LITRYN_OK;
    }
    if (v.kind == LITRYN_AUTHORED_SYMBOL)
    {
        const char *named = "";
        TRY(litryn_publish_name(c, h, &named));
        for (unsigned k = 0; k < 6; ++k)
        {
            if (!strcmp(named, styles[k]))
            {
                out->style = (unsigned char)(LITRYN_PUBLISHING_NUMBERING_ARABIC + k);
                return LITRYN_OK;
            }
        }
        return hinted(c, out->origin, LITRYN_PUBLISHING_HINT_NUMBERING);
    }
    if (v.kind != LITRYN_AUTHORED_STRING_LITERAL)
    {
        return hinted(c, out->origin, LITRYN_PUBLISHING_HINT_NUMBERING);
    }
    litryn_vector text = {0};
    TRY(litryn_vector_init(&text, c->model->allocator, 1, 1));
    bool valid = false;
    size_t copied = 0;
    litryn_result r = litryn_authored_decode_string(c->model->source, c->model->id, c->authored, h,
                                                    &c->budget, &text, &copied, &valid);
    size_t prefix = 0;
    size_t fault = 0;
    size_t fault_length = 0;
    /* Its text, each brace written once, held whole however long. */
    const unsigned char style = r == LITRYN_OK && valid
                                    ? litryn_counter_page_format(text.data, text.length, text.data,
                                                                 &prefix, &fault, &fault_length)
                                    : LITRYN_COUNTER_UNSET;
    litryn_authored_origin place = out->origin;
    if (style != LITRYN_COUNTER_UNSET)
    {
        out->format = true;
        out->style = style;
        out->prefix_length = prefix;
        r = held_name(c->model, text.data, prefix, &out->prefix);
    }
    else if (r == LITRYN_OK && valid)
    {
        r = litryn_authored_string_span(c->authored, h, fault, fault_length, &place);
    }
    litryn_vector_destroy(&text);
    TRY(r);
    if (!valid)
    {
        TRY(malformed_value(c, h));
    }
    return style != LITRYN_COUNTER_UNSET ? LITRYN_OK
           : valid                       ? hinted(c, place, LITRYN_PUBLISHING_HINT_PAGE_FORMAT)
                                         : hinted(c, out->origin, LITRYN_PUBLISHING_HINT_NUMBERING);
}

/* `start:`: a whole number from 1, the count's value at the producer's first page. */
static litryn_result numbering_start(collector *c, litryn_authored_handle h,
                                     litryn_publishing_numbering *out)
{
    TRY(litryn_publish_whole(c, h, &out->start_origin));
    litryn_quantity q = {0};
    TRY(litryn_publish_quantity(c, h, &q));
    if (q.kind != LITRYN_QUANTITY_SCALAR || q.as.scalar.negative || q.as.scalar.denominator != 1 ||
        !q.as.scalar.numerator || q.as.scalar.numerator > LITRYN_PUBLISHING_START_MAX)
    {
        return hinted(c, out->start_origin, LITRYN_PUBLISHING_HINT_NUMBERING);
    }
    out->start = (unsigned)q.as.scalar.numerator;
    return LITRYN_OK;
}

/* The whole `numbering:` and `start:` bindings of a page producer, for removal. */
static litryn_result numbering_bindings(collector *c, litryn_authored_handle h,
                                        litryn_publishing_numbering *out)
{
    litryn_authored_origin unused;
    TRY(litryn_publish_field_binding(c, h, "numbering", &unused, &out->bindings[0]));
    return litryn_publish_field_binding(c, h, "start", &unused, &out->bindings[1]);
}

/* Whether a page written in a paginate's text has its paginate's paper, bleed and margins, so the
 * boxes its paginate's decorations were placed by are its own. */
static bool same_paper(const litryn_publishing_paper *p, const litryn_publishing_sequence *flow)
{
    bool same = same_length(p->width, flow->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH]) &&
                same_length(p->height, flow->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT]);
    for (size_t k = 0; k < 4; ++k)
    {
        same = same && same_length(p->bleed[k], flow->bleed[k]) &&
               same_length(p->margins[k], flow->lengths[LITRYN_PUBLISHING_MARGIN_TOP + k]);
    }
    return same;
}

/* A designed page. Written inside a paginate's text (`flow` that flow, `index` its own), it takes
 * the paginate's paper by default and is placed after the occurrence its position falls on. */
litryn_result litryn_publish_page_record(collector *c, litryn_authored_handle h,
                                         const litryn_publishing_sequence *flow, size_t index)
{
    const char *const names[] = {"*id",   "size",        "width", "height", "margin",
                                 "bleed", "decorations", "x",     "y",      "numbering",
                                 "start", "header",      "footer"};
    litryn_authored_handle v[13];
    TRY(litryn_publish_fields(c, h, names, 13, 0, v));
    /* Where a page stands is a free spread's to say (LANGUAGE §7). */
    for (size_t i = 7; i < 9 && !c->spread_free; ++i)
    {
        if (litryn_authored_handle_is_valid(v[i]))
        {
            litryn_authored_origin at;
            TRY(litryn_publish_whole(c, v[i], &at));
            return hinted(c, at, LITRYN_PUBLISHING_HINT_PAGE_PLACE);
        }
    }
    c->decorations = v[6];
    /* A designed page merges over the document's; a page written in a paginate paints the
     * paginate's when it names none (`decorated`), and its own list replaces them. */
    c->inherited_decorations = flow ? litryn_authored_handle_null() : c->document_decorations;
    /* Its header and footer are its own levels', on any paper (LANGUAGE §7). */
    for (size_t k = 0; k < 2; ++k)
    {
        c->margin_texts[0][k] = c->document_margin_texts[k];
        c->margin_texts[1][k] = flow ? flow->margin_texts[k] : litryn_authored_handle_null();
        c->margin_texts[2][k] = v[11 + k];
    }
    litryn_publishing_paper paper = {0};
    litryn_publishing_page p = {.own_id = "", .sequence = SIZE_MAX, .decorated = SIZE_MAX};
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    const litryn_publishing_sequence defaults = c->producer_defaults;
    if (flow)
    {
        p.inserted = index + 1;
        paper.width = flow->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH];
        paper.height = flow->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT];
    }
    else
    {
        /* The document's paper, else A4 (LANGUAGE §7), unless the page writes its own. */
        paper.width = defaults.lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH];
        paper.height = defaults.lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT];
    }
    if (litryn_authored_handle_is_valid(v[6]))
    {
        TRY(litryn_publish_whole(c, v[6], &p.decorations_origin));
    }
    for (size_t k = 0; k < 2; ++k)
    {
        if (litryn_authored_handle_is_valid(v[11 + k]))
        {
            TRY(litryn_publish_whole(c, v[11 + k], &p.margin_text_origins[k]));
        }
        TRY(litryn_publish_margin_written(c, v[11 + k], k != 0, &p.margin_written[k]));
    }
    TRY(optional_id(c, v[0], "page", &c->unnamed_pages, &p.own_id));
    if (litryn_authored_handle_is_valid(v[9]))
    {
        TRY(litryn_publish_numbering_value(c, v[9], &p.numbering));
    }
    if (litryn_authored_handle_is_valid(v[10]))
    {
        TRY(numbering_start(c, v[10], &p.numbering));
    }
    TRY(numbering_bindings(c, h, &p.numbering));
    litryn_authored_origin size_spelled = {0};
    TRY(litryn_publish_paper(c, v[1], v[2], v[3], &paper.width, &paper.height, &size_spelled));
    if (litryn_authored_handle_is_valid(v[4]))
    {
        litryn_authored_origin edges[4] = {{0}};
        bool record = false;
        TRY(litryn_publish_insets(c, v[4], &paper.margin_edges, edges, &record));
    }
    /* Its margins as on a right page, for what is read in it. */
    const litryn_publishing_edges *levels[] = {
        &c->model->document_margin, flow ? &flow->margin_edges : NULL, &paper.margin_edges};
    litryn_publish_margins_for(
        levels, 3, c->model->binding ? LITRYN_PUBLISHING_SIDE_RIGHT : LITRYN_PUBLISHING_SIDE_NONE,
        paper.width, paper.height, paper.margins);
    if (litryn_authored_handle_is_valid(v[5]))
    {
        litryn_authored_origin edges[4] = {{0}};
        bool record = false;
        TRY(litryn_publish_insets(c, v[5], &paper.bleed_edges, edges, &record));
    }
    /* Its bleed and slug by edge, as its margins. */
    {
        const unsigned side =
            c->model->binding ? LITRYN_PUBLISHING_SIDE_RIGHT : LITRYN_PUBLISHING_SIDE_NONE;
        const litryn_publishing_edges *bleeds[] = {
            &c->model->document_bleed, flow ? &flow->bleed_edges : NULL, &paper.bleed_edges};
        const litryn_publishing_edges *slug[] = {&c->model->document_slug};
        litryn_publish_edges_for(bleeds, 3, side, zero, paper.bleed);
        litryn_publish_edges_for(slug, 1, side, zero, paper.slug);
        if (c->spread_page.active)
        {
            p.spine = c->spread_page.spine;
            litryn_publish_spine_bleed(p.spine, paper.bleed);
        }
    }
    if (!litryn_publish_fits(paper.width, zero, zero, zero, 1) ||
        !litryn_publish_fits(paper.height, zero, zero, zero, 1))
    {
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
    }
    litryn_authored_handle body;
    TRY(litryn_publish_declaration_body(c, h, &body));
    if (litryn_authored_handle_is_valid(body))
    {
        TRY(litryn_publish_whole(c, body, &p.body_origin));
    }
    TRY(litryn_publish_declaration_origins(c, h, &p.own_origin, &p.declaration));
    const litryn_publishing_owner owner = {.id = "",
                                           .drawn = "",
                                           .kind = LITRYN_PUBLISHING_OWNER_PAGE,
                                           .sequence = SIZE_MAX,
                                           .whole = p.own_origin,
                                           .declaration = p.declaration,
                                           .body = p.body_origin};
    p.owner = c->model->owners.length;
    p.decorated = flow && !litryn_authored_handle_is_valid(c->decorations) ? flow->owner : SIZE_MAX;
    if (p.decorated != SIZE_MAX && !same_paper(&paper, flow))
    {
        /* On other paper its paginate's decorations are placed for it, by its own boxes. */
        p.decorated = SIZE_MAX;
        c->decorations = flow->decorations;
        c->inherited_decorations = c->document_decorations;
        c->borrowed_decorations = true;
    }
    c->box.valid = true;
    c->box.sided = c->model->binding && sided_margins(levels, 3);
    {
        const litryn_publishing_edges *bleeds[] = {
            &c->model->document_bleed, flow ? &flow->bleed_edges : NULL, &paper.bleed_edges};
        c->box.sided_bleed = c->model->binding && sided_margins(bleeds, 3);
    }
    c->box.width = paper.width;
    c->box.height = paper.height;
    memcpy(c->box.bleed, paper.bleed, sizeof(c->box.bleed));
    memcpy(c->box.margins, paper.margins, sizeof(c->box.margins));
    p.call = !flow                   ? litryn_authored_handle_null()
             : c->spread_page.active ? c->spread_page.call
                                     : h;
    const litryn_result read = litryn_publish_tree_owner(c, owner, p.own_id, 0, body);
    c->box.valid = false;
    TRY(read);
    if (!flow)
    {
        ++c->declared_pages;
    }
    paper.sided = c->model->binding != 0;
    for (size_t k = 0; paper.sided && k < 4; ++k)
    {
        paper.margins[k] = paper.bleed[k] = paper.slug[k] = zero; /* Its side gives them. */
    }
    return litryn_publish_written_page(c->model, &p, &paper);
}

litryn_result litryn_publish_page(collector *c, litryn_authored_handle h)
{
    return litryn_publish_page_record(c, h, NULL, 0);
}

static litryn_result inserted_pages(collector *c, litryn_authored_handle text, size_t index);

/* The pages written in `child`, a child of a paginate's text or of a paragraph or a `\\block`
 * there. */
static litryn_result inserted_in(collector *c, litryn_authored_handle child, size_t index)
{
    if (omitted(c, child))
    {
        return LITRYN_OK; /* Left out: as if not written. */
    }
    litryn_authored_node_info info;
    TRY(node(c, child, &info));
    if (info.kind == LITRYN_AUTHORED_PARAGRAPH)
    {
        return inserted_pages(c, child, index);
    }
    const char *command = "";
    bool simple = false;
    if (info.kind == LITRYN_AUTHORED_CONSTRUCT_INVOCATION)
    {
        TRY(litryn_publish_simple_name(c, child, &command, &simple));
    }
    if (simple && (!strcmp(command, "page") || !strcmp(command, "spread")))
    {
        /* A spread there follows once a left page is next (expand). */
        const litryn_publishing_sequence flow =
            ((const litryn_publishing_sequence *)c->model->sequences.data)[index];
        return !strcmp(command, "page") ? litryn_publish_page_record(c, child, &flow, index)
                                        : litryn_publish_spread_in(c, child, &flow, index);
    }
    for (size_t e = 0;
         simple && litryn_command_is_block(command, strlen(command)) && e < info.entry_count; ++e)
    {
        litryn_authored_entry entry;
        TRY(litryn_authored_result_entry(c->authored, child, e, &entry));
        if (omitted(c, entry.target))
        {
            continue; /* Left out: as if not written. */
        }
        if (entry.kind == LITRYN_AUTHORED_ENTRY_CONTENT_ARGUMENT)
        {
            TRY(inserted_pages(c, entry.target, index));
        }
    }
    return LITRYN_OK;
}

/* Pages written in a paginate's text (LANGUAGE §4 rule 3): a `\\page` or `\\spread` call among
 * its blocks, inside one of its paragraphs (which continues after it), or inside a `\\block`
 * there. Of a text with chunks only its children holding such a call are read. */
static litryn_result inserted_pages(collector *c, litryn_authored_handle text, size_t index)
{
    const litryn_publishing_text_chunks *chunks = litryn_publish_text_chunks_of(c, text);
    if (chunks)
    {
        const litryn_u64 paged = UINT64_C(1) << LITRYN_PUBLISH_TEXT_PAGES;
        size_t from = 0;
        for (litryn_authored_handle child = litryn_publish_text_child(chunks, paged, &from);
             litryn_authored_handle_is_valid(child);
             child = litryn_publish_text_child(chunks, paged, &from))
        {
            TRY(inserted_in(c, child, index));
        }
        return LITRYN_OK;
    }
    litryn_authored_node_info n;
    TRY(node(c, text, &n));
    for (size_t i = 0; i < n.child_count; ++i)
    {
        litryn_authored_handle child;
        TRY(litryn_authored_result_child(c->authored, text, i, &child));
        TRY(inserted_in(c, child, index));
    }
    return LITRYN_OK;
}

/* A paginate's margins on its pages of each side, under the document's `margin`. */
static void sequence_margins(const collector *c, const litryn_publishing_edges *document,
                             litryn_publishing_sequence *t)
{
    const litryn_publishing_edges *levels[] = {document, &t->margin_edges};
    const litryn_quantity_length width = t->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH];
    const litryn_quantity_length height = t->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT];
    litryn_publish_margins_for(
        levels, 2, c->model->binding ? LITRYN_PUBLISHING_SIDE_RIGHT : LITRYN_PUBLISHING_SIDE_NONE,
        width, height, t->lengths + LITRYN_PUBLISHING_MARGIN_TOP);
    litryn_publish_margins_for(levels, 2, LITRYN_PUBLISHING_SIDE_LEFT, width, height,
                               t->margins_left);
}

/* Whether a paginate's text has room on its pages, a left one's too. */
static bool sequence_room(const collector *c, const litryn_publishing_sequence *t)
{
    litryn_publishing_sequence left = *t;
    memcpy(left.lengths + LITRYN_PUBLISHING_MARGIN_TOP, t->margins_left, sizeof(t->margins_left));
    litryn_quantity_length w;
    litryn_quantity_length h;
    return litryn_publish_sequence_body(t, &w, &h) &&
           (!c->model->binding || litryn_publish_sequence_body(&left, &w, &h));
}

/* What leaves a paginate's text no room, left out: of its `gutter`, `columns`, `margin`, `size`,
 * `height` and `width`, then the document's `margin`, `size`, `height` and `width`, the first
 * without which it has some, else the first written. `own` holds the paginate's in that order. */
static litryn_result sequence_roomless(collector *c, const litryn_publishing_sequence *t,
                                       const litryn_authored_handle own[6])
{
    enum
    {
        GUTTER,
        COLUMNS,
        MARGIN,
        SIZE,
        HEIGHT,
        WIDTH,
        OWN
    };

    const litryn_publishing_sequence defaults = litryn_publish_sequence_defaults();
    const litryn_authored_handle *document = c->document_room;
    const litryn_authored_handle values[] = {own[GUTTER], own[COLUMNS], own[MARGIN], own[SIZE],
                                             own[HEIGHT], own[WIDTH],   document[3], document[0],
                                             document[2], document[1]};
    size_t out = SIZE_MAX;
    bool found = false;
    for (size_t k = 0; !found && k < sizeof(values) / sizeof(*values); ++k)
    {
        if (!litryn_authored_handle_is_valid(values[k]))
        {
            continue;
        }
        litryn_publishing_sequence without = *t;
        const litryn_publishing_edges none = {0};
        const size_t option = k < OWN ? k : MARGIN + (k - OWN);
        const litryn_publishing_sequence *from = k < OWN ? &c->producer_defaults : &defaults;
        if (option == GUTTER)
        {
            without.lengths[LITRYN_PUBLISHING_SEQUENCE_GUTTER] = litryn_publish_gutter();
        }
        else if (option == COLUMNS)
        {
            without.columns = 1;
        }
        else if (option == MARGIN && k < OWN)
        {
            without.margin_edges = none;
        }
        if (option == SIZE || option == WIDTH)
        {
            without.lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH] =
                from->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH];
        }
        if (option == SIZE || option == HEIGHT)
        {
            without.lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT] =
                from->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT];
        }
        sequence_margins(c, option == MARGIN && k > OWN - 1 ? &none : &c->model->document_margin,
                         &without);
        found = sequence_room(c, &without);
        out = found || out == SIZE_MAX ? k : out;
    }
    if (out == SIZE_MAX)
    {
        return refuse(c, LITRYN_PUBLISHING_GEOMETRY, LITRYN_PUBLISHING_HINT_OBJECT_BOX);
    }
    litryn_authored_origin at;
    TRY(litryn_publish_whole(c, values[out], &at));
    return hinted(c, at, LITRYN_PUBLISHING_HINT_PAGE_ROOM);
}

/* A named paper (LANGUAGE §7), exact (named_papers). */
static bool named_paper(const char *name, litryn_quantity_length *width,
                        litryn_quantity_length *height)
{
    const struct named_paper *papers = named_papers;
    for (size_t i = 0; i < NAMED_PAPERS; ++i)
    {
        if (!strcmp(name, papers[i].name))
        {
            *width = (litryn_quantity_length){.absolute = {papers[i].w, papers[i].wd, false},
                                              .em = {0, 1, false}};
            *height = (litryn_quantity_length){.absolute = {papers[i].h, papers[i].hd, false},
                                               .em = {0, 1, false}};
            return true;
        }
    }
    return false;
}

/* `size:` beside `width:` and `height:`: a paper name, or the two lengths, never both. */
litryn_result litryn_publish_paper(collector *c, litryn_authored_handle size,
                                   litryn_authored_handle width, litryn_authored_handle height,
                                   litryn_quantity_length *w, litryn_quantity_length *h,
                                   litryn_authored_origin *spelled)
{
    if (litryn_authored_handle_is_valid(size))
    {
        TRY(litryn_publish_whole(c, size, spelled));
        const char *named = "";
        litryn_authored_node_info n;
        TRY(node(c, size, &n));
        if (n.kind == LITRYN_AUTHORED_SYMBOL)
        {
            TRY(litryn_publish_name(c, size, &named));
        }
        if (litryn_authored_handle_is_valid(width) || litryn_authored_handle_is_valid(height) ||
            !named_paper(named, w, h))
        {
            return hinted(c, *spelled, LITRYN_PUBLISHING_HINT_SIZE);
        }
        return LITRYN_OK;
    }
    const litryn_authored_handle written[] = {width, height};
    litryn_quantity_length *const out[] = {w, h};
    for (size_t i = 0; i < 2; ++i)
    {
        if (litryn_authored_handle_is_valid(written[i]))
        {
            litryn_quantity_length length;
            TRY(litryn_publish_length(c, written[i], &length));
            if (!length.absolute.numerator)
            {
                litryn_authored_origin at;
                TRY(litryn_publish_whole(c, written[i], &at));
                return hinted(c, at, LITRYN_PUBLISHING_HINT_VALUE_KIND);
            }
            *out[i] = length;
        }
    }
    return LITRYN_OK;
}

/* A record of edges' names by edge; the editor names them from this table. */
static const char *const edge_names[] = {"top", "right", "bottom", "left", "inside", "outside"};

const char *litryn_publishing_edge_name(unsigned edge)
{
    return edge < LITRYN_PUBLISHING_EDGE_COUNT ? edge_names[edge] : "";
}

unsigned litryn_publishing_edge_named(const char *name)
{
    unsigned edge = 0;
    while (edge < LITRYN_PUBLISHING_EDGE_COUNT && strcmp(name, edge_names[edge]) != 0)
    {
        ++edge;
    }
    return edge;
}

/* `margin:` as Insets: one length for every edge, or a record of `top`, `right`, `bottom` and
 * `left`, or `inside` and `outside` in place of `left` and `right` (LANGUAGE "Binding").
 * `out` holds the edges as written; litryn_publish_margins_for resolves them on a page's side.
 * `origins` are the physical edges' entries, for the planners. */
litryn_result litryn_publish_insets(collector *c, litryn_authored_handle h,
                                    litryn_publishing_edges *out, litryn_authored_origin origins[4],
                                    bool *record)
{
    *out = (litryn_publishing_edges){0};
    litryn_authored_node_info n;
    TRY(node(c, h, &n));
    *record = n.kind == LITRYN_AUTHORED_RECORD;
    if (n.kind == LITRYN_AUTHORED_STRING_LITERAL || n.kind == LITRYN_AUTHORED_BOOLEAN_LITERAL ||
        n.kind == LITRYN_AUTHORED_SENTINEL_LITERAL || n.kind == LITRYN_AUTHORED_COLOR_LITERAL ||
        n.kind == LITRYN_AUTHORED_SEQUENCE)
    {
        /* Neither a length nor a record of edges (3052), never arithmetic's problem. */
        litryn_authored_origin at;
        TRY(litryn_publish_whole(c, h, &at));
        return hinted(c, at, LITRYN_PUBLISHING_HINT_INSETS);
    }
    if (!*record)
    {
        litryn_quantity_length all;
        TRY(litryn_publish_length(c, h, &all));
        for (size_t i = 0; i < 4; ++i)
        {
            out->v[i] = all;
        }
        out->set = 0xfu;
        return LITRYN_OK;
    }
    for (size_t i = 0; i < n.entry_count; ++i)
    {
        litryn_authored_entry e;
        TRY(litryn_authored_result_entry(c->authored, h, i, &e));
        if (omitted(c, e.target))
        {
            continue; /* Left out: as if not written. */
        }
        litryn_authored_handle value;
        TRY(litryn_publish_binding_value(c, e, LITRYN_AUTHORED_ENTRY_FIELD, &value));
        const char *edge = "";
        TRY(litryn_publish_name(c, e.target, &edge));
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, e.target, &spelled));
        const unsigned k = litryn_publishing_edge_named(edge);
        if (k == LITRYN_PUBLISHING_EDGE_COUNT || (out->set >> k) & 1u)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_INSETS);
        }
        out->set |= 1u << k;
        TRY(litryn_publish_length(c, value, &out->v[k]));
        if (k < 4)
        {
            TRY(litryn_publish_whole(c, value, &origins[k]));
        }
    }
    /* A record names left and right, or inside and outside, never both kinds. */
    if ((out->set & 0xau) && (out->set & 0x30u))
    {
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, h, &spelled));
        return hinted(c, spelled, LITRYN_PUBLISHING_HINT_INSETS);
    }
    return LITRYN_OK;
}

litryn_result litryn_publish_box_inset(collector *c, litryn_authored_handle h,
                                       litryn_publishing_edges *out,
                                       litryn_authored_origin origins[4])
{
    litryn_authored_origin spelled;
    TRY(litryn_publish_whole(c, h, &spelled));
    for (size_t k = 0; k < 4; ++k)
    {
        origins[k] = spelled;
    }
    bool record = false;
    litryn_authored_handle read;
    TRY(litryn_publish_named_record(c, h, &read));
    TRY(litryn_publish_insets(c, read, out, origins, &record));
    return out->set & 0x30u ? hinted(c, spelled, LITRYN_PUBLISHING_HINT_INSETS) : LITRYN_OK;
}

/* A page's margin where none is written (LANGUAGE §7): 1in, or an eighth of its shorter side when
 * that is less. */
static litryn_quantity_length default_margin(litryn_quantity_length width,
                                             litryn_quantity_length height)
{
    const litryn_quantity_length inch = {.absolute = {1, 1, false}, .em = {0, 1, false}};
    int64_t w;
    int64_t h;
    if (litryn_publish_signed_units(width, &w) != LITRYN_OK ||
        litryn_publish_signed_units(height, &h) != LITRYN_OK)
    {
        return inch;
    }
    const litryn_quantity shorter = {.kind = LITRYN_QUANTITY_LENGTH,
                                     .as.length = w < h ? width : height};
    const litryn_quantity_rational side = shorter.as.length.absolute;
    litryn_quantity eight;
    litryn_quantity eighth;
    litryn_quantity_outcome outcome;
    if (side.negative || side.numerator / 8 >= side.denominator ||
        litryn_quantity_scalar(8, 1, false, &outcome, &eight) != LITRYN_OK ||
        litryn_quantity_binary(shorter, eight, LITRYN_AUTHORED_OPERATOR_DIVIDE, &outcome,
                               &eighth) != LITRYN_OK ||
        outcome != LITRYN_QUANTITY_EVALUATED)
    {
        return inch;
    }
    return eighth.as.length;
}

/* The margins (top, right, bottom, left) of a page of `width` by `height` on `side`: the language
 * default, then each record as written, nearest last, an edge it names replacing the one it maps to
 * there (LANGUAGE §7). */
void litryn_publish_margins_for(const litryn_publishing_edges *const *levels, size_t count,
                                unsigned side, litryn_quantity_length width,
                                litryn_quantity_length height, litryn_quantity_length out[4])
{
    litryn_publish_edges_for(levels, count, side, default_margin(width, height), out);
}

/* Any Insets option's edges on a page of `side`, `fallback` where no record names one: a margin's
 * default, a bleed's or slug's zero. */
void litryn_publish_edges_for(const litryn_publishing_edges *const *levels, size_t count,
                              unsigned side, litryn_quantity_length fallback,
                              litryn_quantity_length out[4])
{
    for (size_t i = 0; i < 4; ++i)
    {
        out[i] = fallback;
    }
    for (size_t l = 0; l < count; ++l)
    {
        const litryn_publishing_edges *e = levels[l];
        for (size_t k = 0; e && k < 4; ++k)
        {
            if ((e->set >> k) & 1u)
            {
                out[k] = e->v[k];
            }
        }
        /* The inside edge is at the spine: a left page's right edge, a right page's left. */
        if (e && (e->set >> 4) & 1u)
        {
            out[side == LITRYN_PUBLISHING_SIDE_LEFT ? 1 : 3] = e->v[4];
        }
        if (e && (e->set >> 5) & 1u)
        {
            out[side == LITRYN_PUBLISHING_SIDE_LEFT ? 3 : 1] = e->v[5];
        }
    }
}

/* Whether any of these records says inside or outside: then a page's margins depend on its side. */
static bool sided_margins(const litryn_publishing_edges *const *levels, size_t count)
{
    for (size_t l = 0; l < count; ++l)
    {
        if (levels[l] && (levels[l]->set & 0x30u))
        {
            return true;
        }
    }
    return false;
}

/* \paginate's options. Its id is its subject and its text's; omitted geometry is the language
 * default (see litryn_publish_sequence_defaults). The text is the `body` handle. */
static litryn_result sequence_fields(collector *c, litryn_authored_handle h,
                                     litryn_publishing_sequence *t, litryn_authored_handle *text,
                                     litryn_authored_handle *text_style,
                                     litryn_publishing_note_area *notes)
{
    const char *const names[] = {"*id",           "size",           "width",       "height",
                                 "margin",        "bleed",          "gutter",      "columns",
                                 "decorations",   "body",           "layer",       "numbering",
                                 "start",         "column-balance", "column-rule", "text-style",
                                 "footnote-rule", "footnote-space", "header",      "footer"};
    litryn_authored_handle v[20];
    TRY(litryn_publish_fields(c, h, names, 20, 0, v));
    *text_style = v[15];
    TRY(litryn_publish_note_area_field(c, v[16], v[17], notes));
    TRY(litryn_publish_column_rule(c, v[14], SIZE_MAX, &t->rule_box));
    if (litryn_authored_handle_is_valid(v[13]))
    {
        TRY(litryn_publish_flag(c, v[13], &t->column_balance));
        TRY(litryn_publish_field_binding(c, h, "column-balance", &t->balance_origin,
                                         &t->balance_binding));
    }
    if (litryn_authored_handle_is_valid(v[11]))
    {
        TRY(litryn_publish_numbering_value(c, v[11], &t->numbering));
    }
    if (litryn_authored_handle_is_valid(v[12]))
    {
        TRY(numbering_start(c, v[12], &t->numbering));
    }
    TRY(numbering_bindings(c, h, &t->numbering));
    t->text_layer = LITRYN_PUBLISHING_LAYER_DEFAULT;
    if (litryn_authored_handle_is_valid(v[10]))
    {
        litryn_authored_origin spelled;
        TRY(litryn_publish_whole(c, v[10], &spelled));
        const char *named = "";
        TRY(litryn_publish_symbol(c, v[10], &named));
        const size_t k = litryn_publish_document_layer(c->model, named);
        if (k == c->model->document_layers.length)
        {
            return hinted(c, spelled, LITRYN_PUBLISHING_HINT_LAYERS);
        }
        t->text_layer = (unsigned)k;
    }
    c->decorations = v[8];
    t->decorations = v[8];
    for (size_t k = 0; k < 2; ++k)
    {
        t->margin_texts[k] = v[18 + k];
        TRY(litryn_publish_margin_written(c, v[18 + k], k != 0, &t->margin_written[k]));
        c->margin_texts[0][k] = c->document_margin_texts[k];
        c->margin_texts[2][k] = v[18 + k];
    }
    c->inherited_decorations = c->document_decorations;
    if (litryn_authored_handle_is_valid(v[8]))
    {
        TRY(litryn_publish_whole(c, v[8], &t->decorations_origin));
    }
    TRY(optional_id(c, v[0], "paginate", &c->unnamed_paginates, &t->id));
    /* An id-less paginate's text is `@@paginateN`, as an id-less frame's is `@@frameN`: a story
     * named `@` and a frame's id is that frame's own text, so `@paginateN` could be a frame's. */
    if (litryn_authored_handle_is_valid(v[0]))
    {
        t->story_id = t->id;
    }
    else
    {
        const char *parts[] = {"@", t->id};
        TRY(litryn_publish_held_join(c->model, parts, 2, &t->story_id));
    }
    TRY(litryn_publish_whole(c, litryn_authored_handle_is_valid(v[0]) ? v[0] : h,
                             &t->story_origin));
    TRY(litryn_publish_paper(c, v[1], v[2], v[3], &t->lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH],
                             &t->lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT], &t->size_origin));
    if (litryn_authored_handle_is_valid(v[1]))
    {
        TRY(litryn_publish_field_binding(c, h, "size", &t->size_origin, &t->size_binding));
    }
    for (size_t i = 0; i < 2; ++i)
    {
        if (litryn_authored_handle_is_valid(v[2 + i]))
        {
            TRY(litryn_publish_whole(c, v[2 + i],
                                     &t->origins[LITRYN_PUBLISHING_SEQUENCE_WIDTH + i]));
        }
    }
    if (litryn_authored_handle_is_valid(v[4]))
    {
        TRY(litryn_publish_whole(c, v[4], &t->margin_origin));
        TRY(litryn_publish_insets(c, v[4], &t->margin_edges,
                                  t->origins + LITRYN_PUBLISHING_MARGIN_TOP, &t->margin_record));
    }
    sequence_margins(c, &c->model->document_margin, t);
    if (litryn_authored_handle_is_valid(v[5]))
    {
        TRY(litryn_publish_whole(c, v[5], &t->bleed_origin));
        TRY(litryn_publish_insets(c, v[5], &t->bleed_edges, t->bleed_origins, &t->bleed_record));
    }
    {
        const litryn_publishing_edges *levels[] = {&c->model->document_bleed, &t->bleed_edges};
        litryn_publish_edges_for(
            levels, 2,
            c->model->binding ? LITRYN_PUBLISHING_SIDE_RIGHT : LITRYN_PUBLISHING_SIDE_NONE,
            (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}}, t->bleed);
    }
    if (litryn_authored_handle_is_valid(v[6]))
    {
        TRY(litryn_publish_length(c, v[6], &t->lengths[LITRYN_PUBLISHING_SEQUENCE_GUTTER]));
        TRY(litryn_publish_whole(c, v[6], &t->origins[LITRYN_PUBLISHING_SEQUENCE_GUTTER]));
    }
    if (litryn_authored_handle_is_valid(v[7]))
    {
        TRY(litryn_publish_integer(c, v[7], LITRYN_PUBLISHING_COLUMNS_MAX, &t->columns));
        TRY(litryn_publish_whole(c, v[7], &t->columns_origin));
    }
    if (!t->columns)
    {
        return inadmissible(c);
    }
    *text = v[9];
    const litryn_authored_handle own[] = {v[6], v[7], v[4], v[1], v[3], v[2]};
    return sequence_room(c, t) ? LITRYN_OK : sequence_roomless(c, t, own);
}

/* The body (page minus margins) must give every column a positive measure. */
bool litryn_publish_sequence_body(const litryn_publishing_sequence *t,
                                  litryn_quantity_length *width, litryn_quantity_length *height)
{
    const litryn_quantity_length *l = t->lengths;
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    return litryn_publish_difference(l[LITRYN_PUBLISHING_SEQUENCE_WIDTH],
                                     l[LITRYN_PUBLISHING_MARGIN_LEFT], width) &&
           litryn_publish_difference(*width, l[LITRYN_PUBLISHING_MARGIN_RIGHT], width) &&
           litryn_publish_difference(l[LITRYN_PUBLISHING_SEQUENCE_HEIGHT],
                                     l[LITRYN_PUBLISHING_MARGIN_TOP], height) &&
           litryn_publish_difference(*height, l[LITRYN_PUBLISHING_MARGIN_BOTTOM], height) &&
           litryn_publish_fits(*width, zero, zero, l[LITRYN_PUBLISHING_SEQUENCE_GUTTER],
                               t->columns) &&
           litryn_publish_fits(*height, zero, zero, zero, 1);
}

/* The space between two columns of a paginate or a frame that writes none: 4mm (20/127in). */
litryn_quantity_length litryn_publish_gutter(void)
{
    return (litryn_quantity_length){.absolute = {20, 127, false}, .em = {0, 1, false}};
}

/* The language defaults: A4 (210mm x 297mm, in inches 1050/127 x 1485/127) with 1in margins,
 * one column. */
litryn_publishing_sequence litryn_publish_sequence_defaults(void)
{
    litryn_publishing_sequence t = {.id = "",
                                    .story_id = "",
                                    .story = SIZE_MAX,
                                    .columns = 1,
                                    .first_page = SIZE_MAX,
                                    .first_frame = SIZE_MAX};
    for (size_t i = 0; i < LITRYN_PUBLISHING_SEQUENCE_LENGTHS; ++i)
    {
        t.lengths[i] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    }
    t.lengths[LITRYN_PUBLISHING_SEQUENCE_WIDTH].absolute =
        (litryn_quantity_rational){1050, 127, false};
    t.lengths[LITRYN_PUBLISHING_SEQUENCE_HEIGHT].absolute =
        (litryn_quantity_rational){1485, 127, false};
    t.lengths[LITRYN_PUBLISHING_SEQUENCE_GUTTER] = litryn_publish_gutter();
    for (size_t i = LITRYN_PUBLISHING_MARGIN_TOP; i <= LITRYN_PUBLISHING_MARGIN_LEFT; ++i)
    {
        t.lengths[i].absolute.numerator = 1;
    }
    for (size_t k = 0; k < 4; ++k)
    {
        t.bleed[k] = (litryn_quantity_length){.absolute = {0, 1, false}, .em = {0, 1, false}};
    }
    return t;
}

/* \paginate(id, ...){text} (LANGUAGE §4): auto-flowing text, on as many pages as it needs.
 * Its text is a story of the same id, set in the page minus its margins on every page; the
 * pages hold nothing authored but its decorations. */
litryn_result litryn_publish_sequence_declaration(collector *c, litryn_authored_handle h)
{
    litryn_publishing_sequence t = c->producer_defaults;
    t.position = c->declared_pages;
    litryn_authored_handle text;
    litryn_authored_handle text_style;
    litryn_publishing_note_area notes;
    TRY(sequence_fields(c, h, &t, &text, &text_style, &notes));
    TRY(litryn_publish_declaration_origins(c, h, &t.whole, &t.declaration));
    litryn_publishing_story story = {.id = "",
                                     .text_style = "",
                                     .style_option = "text-style",
                                     .wrapper_style = "",
                                     .first_frame = SIZE_MAX,
                                     .sequence = SIZE_MAX,
                                     .body = text};
    story.composition = litryn_authored_handle_null();
    story.route = litryn_authored_handle_null();
    story.id = t.story_id;
    if (!litryn_authored_handle_is_valid(text))
    {
        c->report.origin = t.whole;
        return refuse(c, LITRYN_PUBLISHING_STRUCTURE, LITRYN_PUBLISHING_HINT_OPTION_REQUIRED);
    }
    litryn_authored_node_info n;
    TRY(litryn_publish_kind(c, text, LITRYN_AUTHORED_CONTENT, &n));
    story.whole = t.whole;
    story.declaration = t.declaration;
    story.paginated = true;
    story.notes = litryn_publish_note_area_of(c->model, &notes);
    TRY(litryn_publish_text_wrapper(c, &story));
    TRY(litryn_publish_text_style_option(c, h, "text-style", text_style, &story));
    TRY(litryn_vector_append(&c->model->stories, &story, 1));
    litryn_publishing_owner owner = {.id = "",
                                     .drawn = "",
                                     .kind = LITRYN_PUBLISHING_OWNER_FLOW,
                                     .sequence = c->model->sequences.length,
                                     .whole = t.whole,
                                     .declaration = t.declaration};
    t.owner = c->model->owners.length;
    TRY(litryn_publish_tree_owner(c, owner, t.id, 0, litryn_authored_handle_null()));
    /* Declarations so far are root pages (position) and insertions from earlier
     * flows. This text contributes a contiguous range in source order. */
    const size_t first = c->model->pages.length;
    const size_t index = c->model->sequences.length;
    t.first_insertion = first - t.position;
    TRY(litryn_vector_append(&c->model->sequences, &t, 1));
    TRY(inserted_pages(c, text, index));
    litryn_publishing_sequence *flows = c->model->sequences.data;
    flows[index].insertion_count = c->model->pages.length - first;
    return LITRYN_OK;
}
