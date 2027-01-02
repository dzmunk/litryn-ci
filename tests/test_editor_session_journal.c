/* One session's journal: opening, replay, problems, settings, and object and style commands. */
#include "test_editor_session.h"

static bool lifecycle(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    const char original[] = "\xef\xbb\xbfHello\r\nworld.\rTail\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 42, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    CHECK(litryn_editor_session_eol(s) == LITRYN_SOURCE_EOL_CRLF);
    const litryn_editor_source_change changes[] = {{0, 5, "Hi", 2}, {6, 11, "earth\nAgain", 11}};
    litryn_editor_command command = {.sequence = 1,
                                     .revision = 1,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = changes,
                                     .count = 2};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(receipt.update.committed && receipt.update.revision == 2);
    CHECK(bytes_are(s, "\xef\xbb\xbfHi\r\nearth\r\nAgain.\rTail\n"));
    CHECK(litryn_editor_session_history(s).steps == 1);
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK && receipt.replayed);
    CHECK(litryn_editor_session_state(s).revision == 2 &&
          litryn_editor_session_history(s).steps == 1);
    command.revision = 2;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
    command = (litryn_editor_command){.sequence = 2, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(bytes_are(s, original) && receipt.update.revision == 3 && !receipt.history_object);
    command = (litryn_editor_command){.sequence = 3, .revision = 3, .kind = LITRYN_EDITOR_REDO};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(bytes_are(s, "\xef\xbb\xbfHi\r\nearth\r\nAgain.\rTail\n"));
    litryn_editor_source_change malformed = {0, 0, "\\lua{error('broken')}", 21};
    command = (litryn_editor_command){.sequence = 4,
                                      .revision = 4,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &malformed,
                                      .count = 1};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(receipt.update.committed && litryn_editor_session_history(s).steps == 2);
    litryn_live_report report;
    /* Untrusted it composes, running nothing, its root text left out and listed. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_editor_problem root;
    CHECK(litryn_editor_session_problems_from(s, 0, &root, 1) == 1);
    command = (litryn_editor_command){.sequence = 5, .revision = 5, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    /* Trusted, nothing calls the helper: it does not run. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_state(s).revision == 5);
    command = (litryn_editor_command){.sequence = 6, .revision = 5, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK);
    CHECK(bytes_are(s, "\xef\xbb\xbfHi\r\nearth\r\nAgain.\rTail\n"));
    /* Old accepted request is never executed again, including after eviction. */
    for (litryn_u64 i = 7; i < 18; ++i)
    {
        command = (litryn_editor_command){
            .sequence = i, .revision = 6, .kind = LITRYN_EDITOR_SOURCE_EDIT};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              !receipt.update.committed);
    }
    command = (litryn_editor_command){.sequence = 2, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_ERROR_REVISION_MISMATCH);
    CHECK(litryn_editor_session_history(s).cursor == 1);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A command past the former 4 MiB keeps its exact receipt: it commits and replays, and the
 * receipt store stays budgeted by evicting what came before it (DEVELOPMENT "No artificial
 * limits"). */
static bool large_commands_replay(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 7, &policy, "ab", 2,
                                                  NULL, 0, NULL, &s) == LITRYN_OK);
    const size_t length = (size_t)5 * 1048576;
    char *text = malloc(length);
    CHECK(text);
    memset(text, 'x', length);
    const litryn_editor_source_change change = {1, 1, text, length};
    litryn_editor_command command = {.sequence = 1,
                                     .revision = 1,
                                     .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                     .changes = &change,
                                     .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK && receipt.replayed);
    const litryn_editor_source_change small = {0, 0, "y", 1};
    command = (litryn_editor_command){.sequence = 2,
                                      .revision = 2,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &small,
                                      .count = 1};
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK && receipt.replayed);
    litryn_editor_session_destroy(s);
    free(text);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A command sent, and what became of it when its sequence came again. */
typedef struct repeated_command
{
    litryn_editor_session *session;
    litryn_editor_command *command;
    size_t changed, answered;
} repeated_command;

/* The command as it is: its receipt, the first time and again. */
static bool sent(repeated_command *r)
{
    litryn_editor_receipt first = {0};
    litryn_editor_receipt again = {0};
    ++r->command->sequence;
    r->command->revision = litryn_editor_session_state(r->session).revision;
    CHECK(litryn_editor_session_execute(r->session, r->command, &first) == LITRYN_OK &&
          !first.replayed);
    CHECK(litryn_editor_session_execute(r->session, r->command, &again) == LITRYN_OK &&
          again.replayed && again.status == first.status);
    return true;
}

/* The command with one field changed, of its own or of what it points at, at `at`: its sequence is
 * another command's, and it must be refused. */
static void changed_alone(repeated_command *r, const char *field, void *at)
{
    unsigned char *const byte = at;
    litryn_editor_receipt receipt;
    *byte ^= 1;
    const litryn_result result = litryn_editor_session_execute(r->session, r->command, &receipt);
    *byte ^= 1;
    ++r->changed;
    if (result != LITRYN_ERROR_REVISION_MISMATCH)
    {
        fprintf(stderr, "%s changed alone: result %d\n", field, (int)result);
        ++r->answered;
    }
}

#define ALONE(field) changed_alone(&r, #field, &(field))
#define LENGTH_ALONE(field) \
    do \
    { \
        ALONE((field).absolute.numerator); \
        ALONE((field).absolute.denominator); \
        ALONE((field).absolute.negative); \
        ALONE((field).em.numerator); \
        ALONE((field).em.denominator); \
        ALONE((field).em.negative); \
    } while (0)
#define PROPERTY_ALONE(property) \
    do \
    { \
        ALONE((property).field); \
        ALONE((property).inherit); \
        ALONE((property).boolean); \
        LENGTH_ALONE((property).size); \
        ALONE((property).length); \
        ALONE((property).unit); \
    } while (0)

/* A sequence answers the one command it was given: each field of a command, and of what it points
 * at, changed alone is refused under the same sequence, whichever kind of command reads it. All
 * but `fit_plan`, a measurement of the frame the command names. */
static bool each_field_tells_a_command(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 7, &policy, "ab", 2,
                                                  NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_editor_command c = {0};
    repeated_command r = {.session = s, .command = &c};
    char text[] = "abc";
    char other[] = "def";
    char name[] = "ghi";
    const char *const names[] = {name};
    /* What a command holds itself. */
    litryn_editor_source_change change = {1, 1, text, 3};
    c = (litryn_editor_command){.kind = LITRYN_EDITOR_SOURCE_EDIT,
                                .changes = &change,
                                .count = 1,
                                .property = {.text = (const unsigned char *)other, .length = 3}};
    CHECK(sent(&r));
    ALONE(c.typing);
    ALONE(c.count);
    ALONE(change.from);
    ALONE(change.to);
    ALONE(change.length);
    ALONE(text[2]);
    for (size_t i = 0; i < 4; ++i)
    {
        ALONE(c.places[i / 2][i % 2]);
        LENGTH_ALONE(c.image_window[i]);
    }
    ALONE(c.target.epoch);
    ALONE(c.target.generation);
    ALONE(c.target.revision);
    ALONE(c.target.attempt);
    ALONE(c.target.publication);
    ALONE(c.target.evaluation);
    ALONE(c.target.resources);
    ALONE(c.target.target);
    ALONE(c.target.anchor);
    ALONE(c.target.focus);
    ALONE(c.action);
    ALONE(c.from);
    ALONE(c.to);
    ALONE(c.wrapper);
    ALONE(c.wrapper_state);
    ALONE(c.paragraph_kind);
    ALONE(c.level);
    ALONE(c.table_operation);
    ALONE(c.level_of);
    ALONE(c.deeper);
    ALONE(c.take_away);
    ALONE(c.insert_place);
    ALONE(c.reference.from);
    ALONE(c.reference.to);
    ALONE(c.reference.show);
    ALONE(c.snapshot);
    ALONE(c.composition_field);
    ALONE(c.composition_value);
    ALONE(c.composition_amount);
    ALONE(c.image_fit);
    ALONE(c.image_align);
    LENGTH_ALONE(c.furniture_length);
    PROPERTY_ALONE(c.property);
    ALONE(c.paragraph_field);
    ALONE(c.paragraph_choice);
    LENGTH_ALONE(c.paragraph_length);
    ALONE(c.frame_fields);
    ALONE(c.frame_columns);
    ALONE(c.graphic_operation);
    ALONE(c.image_operation);
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        LENGTH_ALONE(c.frame_lengths[i]);
    }
    ALONE(c.furniture_field);
    ALONE(c.format_visual);
    ALONE(c.compact_source);
    ALONE(c.reveal_component);
    ALONE(c.source_places);
    ALONE(c.saved);
    ALONE(c.composition_inherit);
    ALONE(c.paragraph_inherit);
    ALONE(c.frame_balance);
    c = (litryn_editor_command){.sequence = c.sequence, .kind = LITRYN_EDITOR_UNDO};
    CHECK(sent(&r));
    ALONE(c.kind);
    ALONE(c.revision);
    /* Text at a caret with its formats and its source, a key held down, an object it chose. */
    litryn_editor_typing_format format = {
        .property = {.text = (const unsigned char *)other, .length = 3}, .text = name, .length = 3};
    c = (litryn_editor_command){.sequence = c.sequence,
                                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                .text = text,
                                .length = 3,
                                .source = other,
                                .source_length = 3,
                                .formats = &format,
                                .format_count = 1};
    CHECK(sent(&r));
    ALONE(text[2]);
    ALONE(c.length);
    ALONE(other[2]);
    ALONE(c.source_length);
    ALONE(c.format_count);
    ALONE(format.kind);
    ALONE(format.wrapper);
    ALONE(format.on);
    ALONE(format.revision);
    PROPERTY_ALONE(format.property);
    ALONE(name[2]);
    ALONE(format.length);
    c = (litryn_editor_command){.sequence = c.sequence,
                                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                .action = LITRYN_LIVE_EDIT_PARAGRAPH_BREAK};
    CHECK(sent(&r));
    ALONE(c.repeats);
    c.action = LITRYN_LIVE_EDIT_DELETE_BACKWARD;
    CHECK(sent(&r));
    ALONE(c.taking);
    /* Texts that arrived one after another before the next frame, with the source of each. */
    char texts[] = "abcdef";
    char sources[] = "uvwxyz";
    litryn_live_input_end ends[] = {{2, 2}, {4, 4}};
    c = (litryn_editor_command){.sequence = c.sequence,
                                .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                .text = texts,
                                .length = 6,
                                .source = sources,
                                .source_length = 6,
                                .cuts = ends,
                                .repeats = 2};
    CHECK(sent(&r));
    for (size_t i = 0; i < 2; ++i)
    {
        ALONE(ends[i].text);
        ALONE(ends[i].source);
    }
    /* Settings by their names and numbers. */
    litryn_composition_field field = 0;
    long value = 0;
    c = (litryn_editor_command){.sequence = c.sequence,
                                .kind = LITRYN_EDITOR_COMPOSITION_RECORD,
                                .composition_fields = &field,
                                .composition_values = &value,
                                .composition_count = 1};
    CHECK(sent(&r));
    ALONE(field);
    ALONE(value);
    ALONE(c.composition_count);
    litryn_publishing_style_values style = {
        .language = (const unsigned char *)other, .language_length = 3, .composition = text};
    c = (litryn_editor_command){.sequence = c.sequence,
                                .kind = LITRYN_EDITOR_STYLE_CREATE,
                                .style = name,
                                .style_values = &style};
    CHECK(sent(&r));
    ALONE(name[2]);
    ALONE(style.written);
    LENGTH_ALONE(style.size);
    LENGTH_ALONE(style.leading);
    LENGTH_ALONE(style.space_before);
    LENGTH_ALONE(style.space_after);
    ALONE(style.weight);
    ALONE(style.break_before);
    ALONE(style.keep_with_next);
    ALONE(style.orphans);
    ALONE(style.widows);
    ALONE(style.italic);
    ALONE(other[2]);
    ALONE(style.language_length);
    ALONE(text[2]);
    c = (litryn_editor_command){
        .sequence = c.sequence, .kind = LITRYN_EDITOR_USE_INPUT, .style = name, .input = other};
    CHECK(sent(&r));
    ALONE(name[2]);
    ALONE(other[2]);
    /* Objects of a page. */
    litryn_publishing_graphic graphic = {.id = name, .page_id = other};
    c = (litryn_editor_command){
        .sequence = c.sequence, .kind = LITRYN_EDITOR_GRAPHIC, .graphic = &graphic};
    CHECK(sent(&r));
    ALONE(c.given);
    ALONE(name[2]);
    ALONE(other[2]);
    ALONE(graphic.kind);
    for (size_t i = 0; i < 5; ++i)
    {
        LENGTH_ALONE(graphic.lengths[i]);
    }
    for (size_t i = 0; i < 3; ++i)
    {
        ALONE(graphic.rgb[i]);
    }
    litryn_publishing_image image = {.id = name, .page_id = other};
    c = (litryn_editor_command){
        .sequence = c.sequence, .kind = LITRYN_EDITOR_IMAGE, .image = &image};
    CHECK(sent(&r));
    ALONE(name[2]);
    ALONE(other[2]);
    ALONE(image.digest[0]);
    ALONE(image.digest[31]);
    ALONE(image.specified);
    for (size_t i = 0; i < 4; ++i)
    {
        LENGTH_ALONE(image.lengths[i]);
    }
    char story[] = "jkl";
    litryn_publishing_frame_create frame = {
        .id = name, .page = other, .story = story, .after = text};
    c = (litryn_editor_command){
        .sequence = c.sequence, .kind = LITRYN_EDITOR_FRAME_CREATE, .frame_create = &frame};
    CHECK(sent(&r));
    ALONE(name[2]);
    ALONE(other[2]);
    ALONE(story[2]);
    ALONE(text[2]);
    ALONE(frame.columns);
    ALONE(frame.unit);
    ALONE(frame.given);
    for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
    {
        LENGTH_ALONE(frame.lengths[i]);
    }
    c = (litryn_editor_command){.sequence = c.sequence,
                                .kind = LITRYN_EDITOR_FRAME_THREAD,
                                .text = text,
                                .length = 3,
                                .frame_order = names,
                                .frame_count = 1};
    CHECK(sent(&r));
    ALONE(name[2]);
    ALONE(c.frame_count);
    c = (litryn_editor_command){.sequence = c.sequence,
                                .kind = LITRYN_EDITOR_PAGE_ORDER,
                                .page_order = names,
                                .page_count = 1};
    CHECK(sent(&r));
    ALONE(name[2]);
    ALONE(c.page_count);
    c = (litryn_editor_command){.sequence = c.sequence,
                                .kind = LITRYN_EDITOR_OWNER_DECORATIONS,
                                .text = text,
                                .length = 3,
                                .decorations = names,
                                .decoration_count = 1};
    CHECK(sent(&r));
    ALONE(name[2]);
    ALONE(c.decoration_count);
    size_t layer = 0;
    c = (litryn_editor_command){.sequence = c.sequence,
                                .kind = LITRYN_EDITOR_NON_PRINTING,
                                .layers = &layer,
                                .layer_count = 1};
    CHECK(sent(&r));
    ALONE(layer);
    ALONE(c.layer_count);
    litryn_publishing_tree_request tree = {
        .ids = names, .count = 1, .target = other, .before = story, .name = text};
    c = (litryn_editor_command){
        .sequence = c.sequence, .kind = LITRYN_EDITOR_PAGE_TREE, .tree = &tree};
    CHECK(sent(&r));
    ALONE(tree.action);
    ALONE(name[2]);
    ALONE(tree.count);
    ALONE(other[2]);
    ALONE(story[2]);
    ALONE(text[2]);
    LENGTH_ALONE(tree.dx);
    LENGTH_ALONE(tree.dy);
    ALONE(tree.compact);
    ALONE(tree.given);
    ALONE(tree.field);
    ALONE(tree.clear);
    for (size_t i = 0; i < 2; ++i)
    {
        ALONE(tree.ratio[i].numerator);
        ALONE(tree.ratio[i].denominator);
        ALONE(tree.ratio[i].negative);
    }
    LENGTH_ALONE(tree.width);
    LENGTH_ALONE(tree.height);
    ALONE(tree.specified);
    for (size_t i = 0; i < 3; ++i)
    {
        ALONE(tree.rgb[i]);
        LENGTH_ALONE(tree.placed[i]);
    }
    ALONE(tree.content_align);
    CHECK(!r.answered);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    printf("PASS a sequence answers its own command alone: %zu fields changed one by one are "
           "refused\n",
           r.changed);
    return true;
}

#undef ALONE
#undef LENGTH_ALONE
#undef PROPERTY_ALONE

/* A paginate's id is read whole, however long: one naming no paginate is refused by its planner
 * and leaves the source as it was. An empty id or one holding NUL is refused before the command
 * is read, as each other id-naming kind's is. */
static bool flow_ids_whole(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    static const char source[] = "\\paginate(body){Text.}\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 7, &policy, source,
                                                  sizeof(source) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    char id[200];
    memset(id, 'b', sizeof(id));
    const size_t lengths[] = {64, sizeof(id), 0};
    litryn_u64 sequence = 0;
    for (size_t i = 0; i < 4; ++i)
    {
        litryn_editor_command c = {.sequence = ++sequence,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_FLOW_SET,
                                   .furniture_field = LITRYN_PUBLISHING_SEQUENCE_LENGTHS,
                                   .frame_columns = 2,
                                   .text = i < 3 ? id : "bo\0dy",
                                   .length = i < 3 ? lengths[i] : 5};
        litryn_editor_receipt receipt;
        const litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
        CHECK(i < 2 ? r == LITRYN_OK && receipt.status != LITRYN_OK
                    : r == LITRYN_ERROR_INVALID_ARGUMENT);
    }
    CHECK(bytes_are(s, source) && litryn_editor_session_state(s).revision == 1);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

static bool allocation_failures(void)
{
    size_t sites = 0;
    size_t before = 0;
    size_t after = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      "abc", 3, NULL, 0, NULL, &s) == LITRYN_OK);
        const size_t initial = memory.attempts;
        if (failure)
        {
            memory.fail_on_attempt = initial + failure;
        }
        const litryn_editor_source_change change = {1, 2, "XY", 2};
        litryn_editor_command command = {.sequence = 1,
                                         .revision = 1,
                                         .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                         .changes = &change,
                                         .count = 1};
        litryn_editor_receipt receipt = {0};
        const litryn_result result = litryn_editor_session_execute(s, &command, &receipt);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(result == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            ++before;
            CHECK(bytes_are(s, "abc") && litryn_editor_session_history(s).steps == 0);
            command.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK);
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        }
        else
        {
            ++after;
            CHECK(result == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed);
            CHECK(litryn_editor_session_history(s).steps == 1);
        }
        CHECK(bytes_are(s, "aXYc"));
        CHECK(litryn_editor_session_projection(s).revision == 2);
        command = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK);
        CHECK(receipt.status == LITRYN_OK && bytes_are(s, "abc"));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("editor session: %zu mutation allocation sites; %zu precommit refusals, %zu "
           "committed/recovered cases\n",
           sites, before, after);
    return true;
}

static bool construction_and_replay_failures(void)
{
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = (litryn_editor_session *)(uintptr_t)1;
        litryn_live_policy policy = session_policy();
        memory.fail_on_attempt = failure;
        const litryn_result r = litryn_editor_session_create_with_files(
            test_allocator_make(&memory), 8, &policy, "abc", 3, NULL, 0, NULL, &session);
        if (!failure)
        {
            sites = memory.attempts;
            CHECK(r == LITRYN_OK);
        }
        else if (r != LITRYN_OK)
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY &&
                  session == (litryn_editor_session *)(uintptr_t)1 && !memory.live_count);
            memory.fail_on_attempt = 0;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 8, &policy,
                                                          "abc", 3, NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("editor constructor: %zu allocation sites, unchanged output and retry\n", sites);
    for (unsigned redo = 0; redo < 2; ++redo)
    {
        sites = 0;
        for (size_t failure = 0; failure <= sites; ++failure)
        {
            test_allocator_state memory = {0};
            litryn_editor_session *session = NULL;
            litryn_live_policy policy = session_policy();
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 8, &policy,
                                                          "abc", 3, NULL, 0, NULL,
                                                          &session) == LITRYN_OK);
            const litryn_editor_source_change change = {1, 2, "XY", 2};
            litryn_editor_command command = {.sequence = 1,
                                             .revision = 1,
                                             .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                             .changes = &change,
                                             .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.update.committed);
            command =
                (litryn_editor_command){.sequence = 2, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            if (redo)
            {
                CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                      receipt.update.committed);
                command = (litryn_editor_command){
                    .sequence = 3, .revision = 3, .kind = LITRYN_EDITOR_REDO};
            }
            const size_t before = memory.attempts;
            if (failure)
                memory.fail_on_attempt = before + failure;
            const litryn_result r = litryn_editor_session_execute(session, &command, &receipt);
            if (!failure)
                sites = memory.attempts - before;
            memory.fail_on_attempt = 0;
            if (litryn_editor_session_state(session).revision == command.revision)
            {
                CHECK(bytes_are(session, redo ? "abc" : "aXYc"));
                CHECK(litryn_editor_session_history(session).cursor == (redo ? 0u : 1u));
                ++command.sequence;
                CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                      receipt.update.committed);
            }
            else
                CHECK(r == LITRYN_OK && receipt.update.committed);
            CHECK(bytes_are(session, redo ? "aXYc" : "abc"));
            CHECK(litryn_editor_session_history(session).cursor == (redo ? 1u : 0u));
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
        printf("editor %s: %zu allocation sites, commit/frontier atomicity and retry\n",
               redo ? "Redo" : "Undo", sites);
    }
    return true;
}

static bool checkpoints(void)
{
    /* A checkpoint holds the session's own text: only its acknowledgement allocates. */
    for (size_t failure = 0; failure <= 1; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        const char bytes[] = "\xef\xbb\xbf"
                             "a\r\nb\rc\n";
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      bytes, sizeof(bytes) - 1, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_editor_receipt receipt = {0};
        litryn_editor_command c = {
            .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_EXPORT_SNAPSHOT};
        const size_t live = memory.live_count;
        if (failure)
        {
            memory.fail_on_attempt = memory.attempts + failure;
        }
        const litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
        memory.fail_on_attempt = 0;
        if (failure)
        {
            CHECK(
                (r == LITRYN_ERROR_OUT_OF_MEMORY || receipt.status == LITRYN_ERROR_OUT_OF_MEMORY) &&
                bytes_are(s, bytes) && litryn_editor_session_history(s).steps == 0);
            CHECK(!litryn_editor_session_checkpoints(s).storage_bytes);
            /* A refused command may retain its exact acknowledgement signature. */
            CHECK(memory.live_count <= live + 1);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        }
        CHECK(receipt.status == LITRYN_OK && receipt.snapshot == 1);
        const litryn_u64 token = receipt.snapshot;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && receipt.replayed);
        const litryn_editor_source_change change = {0, 1, "X", 1};
        c = (litryn_editor_command){.sequence = 3,
                                    .revision = 1,
                                    .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                    .changes = &change,
                                    .count = 1};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.update.committed);
        c = (litryn_editor_command){.sequence = 4,
                                    .revision = 2,
                                    .kind = LITRYN_EDITOR_MARK_SNAPSHOT,
                                    .snapshot = token,
                                    .saved = true};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(!litryn_editor_session_checkpoints(s).saved &&
              litryn_editor_session_checkpoints(s).saved_revision == 1);
        c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.update.committed);
        CHECK(litryn_editor_session_checkpoints(s).saved && bytes_are(s, bytes));
        CHECK(receipt.has_selection && receipt.selection_from == 0 && receipt.selection_to == 1);
        c = (litryn_editor_command){
            .sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_EXPORT_SNAPSHOT};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && receipt.snapshot == 2);
        c = (litryn_editor_command){
            .sequence = 7, .revision = 3, .kind = LITRYN_EDITOR_MARK_SNAPSHOT, .snapshot = 2};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_checkpoints(s).exported);
        c.sequence = 8;
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_ERROR_REVISION_MISMATCH);
        CHECK(litryn_editor_session_state(s).revision == 3 &&
              litryn_editor_session_history(s).steps == 1);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

/* A value its option refuses carries what the option takes, as `litryn compile` says it, from its
 * value matrix row in the first context its command reads options in; an option its command does
 * not take the commands that do, those a document declares last; any other problem, and a value
 * written as no command's option, carries none. */
static bool problem_notes(void)
{
    static const struct
    {
        const char *source, *value, *note;
    } cases[] = {
        {"\\style(s, space-before: -1pt)\n\\paginate(t){\\block(s){A}}\n", "-1pt",
         "`space-before` takes a nonnegative Length, absolute or in em of the paragraph's own font "
         "size, inherited as written (LANGUAGE \xc2\xa7"
         "6)"},
        {"\\paginate(body, width: 50%){x}\n", "50%", "`width` takes a positive absolute Length"},
        {"\\style(s, word-spacing: (min: 200%))\n\\paginate(t){\\block(s){A}}\n", "200%",
         "`min` in `word-spacing` takes a Ratio"},
        {"\\page(p, width: 2in, height: 2in){\\group(origin: 5){}}\n", "5",
         "`origin` takes a record of "},
        {"\\style(s, for: \\list(kind: hue))\n\\paginate(t){A}\n", "hue",
         "`kind` takes bulleted or numbered"},
        /* A name that is a word of an option reading names of its kind names that option. */
        {"\\artwork(a, inputs: (spread: true)){}\n\\paginate(t){A}\n", "spread",
         "`hyphenate-across` takes a Boolean, or the Symbol spread"},
        {"\\page(p, width: 2in, height: 2in){\n"
         "\\frame(x: 0in, y: 0in, width: 1in, height: 1in, font-weight: 700){A}}\n",
         "font-weight",
         "`font-weight` is an option of `\\author`, `\\block`, `\\caption` and others"},
        {"\\command(shout, inputs: (tone: 1), takes: inline){return body}\n"
         "\\page(p, width: 2in, height: 2in){\n"
         "\\ellipse(x: 0in, y: 0in, width: 1in, height: 1in, tone: 2)}\n",
         "tone: 2", "`tone` is an option of `\\shout`"},
        {"\\let(gap: -1pt)\n\\paginate(t){A}\n", "-1pt", ""},
        {"\\paginate(t){\\nothing{A}}\n", "\\nothing", ""},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                      cases[k].source, strlen(cases[k].source),
                                                      NULL, 0, NULL, &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        litryn_editor_problem out[8];
        const size_t count = litryn_editor_session_problems_from(s, 0, out, 8);
        const size_t at = (size_t)(strstr(cases[k].source, cases[k].value) - cases[k].source);
        bool found = !cases[k].note[0] && !count;
        for (size_t i = 0; i < count; ++i)
        {
            litryn_spelling note;
            litryn_spelling_init(&note, litryn_allocator_system());
            CHECK(litryn_editor_session_problem_note(s, &out[i], &note) == LITRYN_OK);
            if (out[i].source_start != at)
            {
                CHECK(!note.length || out[i].source_start == SIZE_MAX);
            }
            else if (strncmp(note.bytes, cases[k].note, strlen(cases[k].note)) ||
                     (!cases[k].note[0] && note.length))
            {
                fprintf(stderr, "note %zu: code %zu said \"%s\"\n", k, out[i].code, note.bytes);
                CHECK(false);
            }
            found |= out[i].source_start == at;
            litryn_spelling_destroy(&note);
        }
        if (!found)
            fprintf(stderr, "note %zu: no problem at %zu of %zu\n", k, at, count);
        CHECK(found);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts(
        "PASS a value its option refuses carries what the option takes, any other problem nothing");
    return true;
}

static bool problems(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    const char original[] = "\xef\xbb\xbf"
                            "\\paginate(s){Hi\r\n\\strong{world";
    const char closing[] = "}}\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 1, &policy,
                                                  original, sizeof(original) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_editor_problem out[64];
    const size_t count = litryn_editor_session_problems_from(s, 0, out, 64);
    CHECK(count > 0 && count <= 64);
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(out[i].from <= out[i].to && out[i].to <= sizeof(original) - 5);
    }
    litryn_editor_command c = {.sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
    litryn_live_report report;
    /* Unclosed, both bodies close at the end of the source: the document composes, the
     * incomplete \\strong standing in as its bytes, marked (LANGUAGE "Problems and their
     * stand-ins"). */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    CHECK(litryn_editor_session_problems_from(s, 0, out, 64) == count);
    CHECK(litryn_editor_session_state(s).revision == 1 &&
          litryn_editor_session_history(s).steps == 0);
    const size_t length = litryn_editor_session_projection(s).utf16_length;
    const litryn_editor_source_change change = {length, length, closing, sizeof(closing) - 1};
    c = (litryn_editor_command){.sequence = 2,
                                .revision = 1,
                                .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                .changes = &change,
                                .count = 1};
    CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && receipt.update.committed);
    CHECK(litryn_editor_session_problems_from(s, 0, out, 64) == 0);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    /* Every problem, read in windows: a hundred stray braces are a hundred problems, past the
     * former 64 a response carried (DEVELOPMENT "No artificial limits"). */
    char stray[512] = "\\story(s,through:[]){";
    for (int i = 0; i < 100; ++i)
    {
        strcat(stray, "a} ");
    }
    strcat(stray, "}\n");
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2, &policy, stray,
                                                  strlen(stray), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_editor_problem whole[101];
    CHECK(litryn_editor_session_problems_from(s, 0, whole, 101) == 100);
    for (size_t room = 1; room <= 64; room = room * 3 + 1)
    {
        size_t total = 0;
        for (size_t got; (got = litryn_editor_session_problems_from(s, total, out, room)) != 0;)
        {
            CHECK(total + got <= 100 && (got == room || total + got == 100));
            for (size_t i = 0; i < got; ++i, ++total)
            {
                CHECK(out[i].code == whole[total].code && out[i].from == whole[total].from &&
                      out[i].to == whole[total].to);
            }
        }
        CHECK(total == 100 && !litryn_editor_session_problems_from(s, total, out, room));
    }
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

enum
{
    MANY_PARAGRAPHS = 60,
    MANY_KINDS = 6,
    MANY_PROBLEMS = MANY_KINDS * MANY_PARAGRAPHS + 1
};

static bool spelled(litryn_spelling *text, const char *bytes)
{
    return litryn_spelling_append(text, bytes, strlen(bytes)) == LITRYN_OK;
}

/* All a session lists, each told once in the order of its place, the warnings after the others. */
static bool many_problems(const litryn_editor_session *s, litryn_editor_problem *out, size_t *count)
{
    *count = litryn_editor_session_problems_from(s, 0, out, MANY_PROBLEMS + 1);
    for (size_t i = 1; i < *count; ++i)
    {
        const bool warned = out[i].code >= LITRYN_PUBLISHING_WARNING_BASE;
        const bool behind = out[i - 1].code >= LITRYN_PUBLISHING_WARNING_BASE;
        CHECK(warned == behind ? out[i - 1].from < out[i].from : warned);
    }
    return true;
}

/* However many problems a text has, each is told: of an unknown command, a reference to nothing, a
 * value refused, bytes that are no text and the two that the syntax finds in an option of no name,
 * all in each paragraph. What the pages told stays between an edit and its next pages, where the
 * edit left its bytes, and goes with them; the pages then tell what a new session does. */
static bool problems_outlast_an_edit(void)
{
    static const char paragraph[] = "Words \\nosuch{a}, \\ref(nowhere), \\color(5){b}, \xff and "
                                    "\\strong(:){c}.\n\n";
    static const char *const at[MANY_KINDS] = {"\\nosuch", "\\ref", "5", "\xff", "(:", ":"};
    static litryn_editor_problem told[MANY_PROBLEMS + 1];
    static litryn_editor_problem moved[MANY_PROBLEMS + 1];
    static litryn_editor_problem again[MANY_PROBLEMS + 1];
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_editor_session *cold = NULL;
    litryn_live_policy policy = session_policy();
    litryn_live_report report;
    litryn_spelling text;
    size_t count;
    litryn_spelling_init(&text, litryn_allocator_system());
    CHECK(spelled(&text, "\\style(unused, leading: 15pt)\n\\paginate(s){"));
    const size_t first = text.length;
    for (size_t i = 0; i < MANY_PARAGRAPHS; ++i)
    {
        CHECK(spelled(&text, paragraph));
    }
    CHECK(spelled(&text, "End.}\n"));
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 4, &policy,
                                                  text.bytes, text.length, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(many_problems(s, told, &count) && count == MANY_PROBLEMS);
    for (size_t i = 0; i + 1 < count; ++i)
    {
        const char *const where = strstr(paragraph, at[i % MANY_KINDS]);
        CHECK(told[i].from ==
                  first + i / MANY_KINDS * strlen(paragraph) + (size_t)(where - paragraph) &&
              told[i].code == told[i % MANY_KINDS].code);
    }
    CHECK(told[count - 1].code ==
          LITRYN_PUBLISHING_WARNING_BASE + LITRYN_PUBLISHING_WARNING_UNUSED_STYLE);

    /* Words before them all: each stands behind these, the style's warning where it was. */
    const litryn_editor_source_change words = {first, first, "So ", 3};
    litryn_editor_command c = {.sequence = 1,
                               .revision = litryn_editor_session_state(s).revision,
                               .kind = LITRYN_EDITOR_SOURCE_EDIT,
                               .changes = &words,
                               .count = 1};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && receipt.update.committed);
    CHECK(many_problems(s, moved, &count) && count == MANY_PROBLEMS);
    for (size_t i = 0; i < count; ++i)
    {
        const size_t on = i + 1 < count ? 3 : 0;
        CHECK(moved[i].code == told[i].code && moved[i].from == told[i].from + on &&
              moved[i].to == told[i].to + on);
    }
    /* A reference taken away takes its problem with it at once. */
    const litryn_editor_source_change gone = {moved[1].from, moved[1].to, "", 0};
    c = (litryn_editor_command){.sequence = 2,
                                .revision = litryn_editor_session_state(s).revision,
                                .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                .changes = &gone,
                                .count = 1};
    CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK && receipt.update.committed);
    CHECK(many_problems(s, told, &count) && count == MANY_PROBLEMS - 1);
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK && report.status == LITRYN_OK);
    CHECK(many_problems(s, moved, &count) && count == MANY_PROBLEMS - 1);
    size_t length = 0;
    const unsigned char *const bytes = litryn_editor_session_bytes(s, &length);
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 5, &policy,
                                                  (const char *)bytes, length, NULL, 0, NULL,
                                                  &cold) == LITRYN_OK);
    CHECK(litryn_editor_session_prepare(cold, &report) == LITRYN_OK && report.status == LITRYN_OK);
    CHECK(many_problems(cold, again, &count) && count == MANY_PROBLEMS - 1);
    for (size_t i = 0; i < count; ++i)
    {
        CHECK(told[i].code == moved[i].code && told[i].from == moved[i].from &&
              told[i].to == moved[i].to);
        CHECK(again[i].code == moved[i].code && again[i].from == moved[i].from &&
              again[i].to == moved[i].to && again[i].stands == moved[i].stands);
    }
    litryn_editor_session_destroy(cold);
    litryn_editor_session_destroy(s);
    litryn_spelling_destroy(&text);
    CHECK(!memory.live_count && !memory.metadata_error);
    puts(
        "PASS each of many problems is told once in the order of its place, and stays told between "
        "an edit and its pages");
    return true;
}

/* A call to no command in an artwork use's body, which reaches the page through the artwork
 * frame's `\body` and no story's index, is listed at its bytes as one in a story's text is. */
static bool unknown_in_artwork_listed(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    const char source[] =
        "\\artwork(tag){\\frame(t,x:0in,y:0in,width:3in,height:1in){Tag: \\emph{\\body} end}}\n"
        "\\page(q,width:8in,height:10in){\n"
        "  \\tag(x:1in,y:1in){Methods}\n"
        "  \\tag(x:1in,y:3in){Results \\nosuch}\n"
        "}\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 3, &policy, source,
                                                  sizeof(source) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_editor_problem out[8];
    const size_t count = litryn_editor_session_problems_from(s, 0, out, 8);
    const size_t at = (size_t)(strstr(source, "\\nosuch") - source);
    if (count != 1 || out[0].code != 2005 || out[0].from != at)
        for (size_t i = 0; i < count; ++i)
            fprintf(stderr, "problem %zu: %zu %zu..%zu\n", i, out[i].code, out[i].from, out[i].to);
    CHECK(count == 1 && out[0].code == 2005 && out[0].from == at &&
          out[0].to == at + strlen("\\nosuch"));
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A document with problems in its text publishes at its revision, each problem standing in where
 * it is, and lists each: an unknown command (2005) and a heading inside a formatting command
 * (3321), located at their bytes in UTF-16 units; clicking a stand-in and Show in Source selects
 * them. */
static bool problems_stand_in(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    const char source[] =
        "\\paginate(s){Some \\nosuch{x} text.\n\nBefore \\emph{\\heading{H}}\n\nAfter.}\n";
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 3, &policy, source,
                                                  sizeof(source) - 1, NULL, 0, NULL,
                                                  &s) == LITRYN_OK);
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
    litryn_live_snapshot snapshot;
    CHECK(litryn_editor_session_snapshot(s, &snapshot) == LITRYN_OK &&
          snapshot.revision == litryn_editor_session_state(s).revision);
    litryn_editor_problem out[8];
    const size_t count = litryn_editor_session_problems_from(s, 0, out, 8);
    const size_t unknown = (size_t)(strstr(source, "\\nosuch") - source);
    const size_t heading = (size_t)(strstr(source, "\\heading") - source);
    bool found_unknown = false, found_heading = false;
    for (size_t i = 0; i < count; ++i)
    {
        found_unknown |= out[i].code == 2005 && out[i].from == unknown &&
                         out[i].to == unknown + strlen("\\nosuch{x}");
        found_heading |= out[i].code == 3321 && out[i].from == heading &&
                         out[i].to == heading + strlen("\\heading{H}");
    }
    if (count != 2 || !found_unknown || !found_heading)
        for (size_t i = 0; i < count; ++i)
            fprintf(stderr, "problem %zu: %zu %zu..%zu\n", i, out[i].code, out[i].from, out[i].to);
    CHECK(count == 2 && found_unknown && found_heading);
    /* Each stand-in is generated, inspected as a component on its page, and Show in Source selects
     * exactly its problem's bytes: the unknown command's first, then the heading's. */
    litryn_native_edit_view geometry;
    CHECK(litryn_native_edit_get(snapshot.interaction, &geometry) == LITRYN_OK);
    const size_t ranges[2][2] = {{unknown, unknown + strlen("\\nosuch{x}")},
                                 {heading, heading + strlen("\\heading{H}")}};
    for (size_t component = 0; component < 2; ++component)
    {
        litryn_editor_receipt receipt;
        const litryn_editor_command reveal = {
            .revision = snapshot.revision,
            .reveal_component = true,
            .target = {snapshot.epoch, snapshot.generation, snapshot.revision, snapshot.attempt,
                       snapshot.publication, geometry.identity.evaluation,
                       geometry.identity.resources, component, 0, 0}};
        CHECK(litryn_editor_session_reveal(s, &reveal, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK && receipt.has_selection &&
              receipt.selection_from == ranges[component][0] &&
              receipt.selection_to == ranges[component][1]);
    }
    /* Export refuses PDF, SVG and PDF/X-4 of a document with problems, and writes each as it
     * composes when asked to anyway: PDF/X-4 then answers its own checks. */
    litryn_vector file = {0};
    for (int format = 0; format < 3; ++format)
    {
        for (int anyway = 0; anyway < 2; ++anyway)
        {
            const litryn_result r =
                format == 2
                    ? litryn_editor_session_proof_pdfx(s, snapshot.revision, snapshot.publication,
                                                       0, SIZE_MAX, anyway, &file)
                    : litryn_editor_session_proof(s, snapshot.revision, snapshot.publication,
                                                  format == 0, format == 0 ? SIZE_MAX : 0, SIZE_MAX,
                                                  anyway, &file);
            CHECK(anyway ? r == LITRYN_OK && file.length > 8 &&
                               !memcmp(file.data,
                                       format == 0   ? "%PDF-1.7"
                                       : format == 1 ? "<svg xml"
                                                     : "LTXR1\0\0\0",
                                       8)
                         : r == LITRYN_ERROR_INVALID_ARGUMENT && !file.data);
            litryn_vector_destroy(&file);
            file = (litryn_vector){0};
        }
    }
    litryn_vector_destroy(&file);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* The editor's composition shortcuts (apps/editor/src/ui.ts) as the typed fields they write: 0
 * removes the record; 1 a book, 2 glyph scaling and letter spacing, 3 optical edges. */
static litryn_editor_command composition_record(unsigned which)
{
    static const litryn_composition_field fields[4][7] = {
        {0},
        {LITRYN_COMPOSITION_ALIGNMENT, LITRYN_COMPOSITION_HYPHENATION,
         LITRYN_COMPOSITION_GLYPH_SCALING_MIN, LITRYN_COMPOSITION_GLYPH_SCALING_MAX,
         LITRYN_COMPOSITION_PROTRUSION},
        {LITRYN_COMPOSITION_ALIGNMENT, LITRYN_COMPOSITION_WORD_SPACING_MIN,
         LITRYN_COMPOSITION_WORD_SPACING_MAX, LITRYN_COMPOSITION_GLYPH_SCALING_MIN,
         LITRYN_COMPOSITION_GLYPH_SCALING_MAX, LITRYN_COMPOSITION_LETTER_SPACING_MIN,
         LITRYN_COMPOSITION_LETTER_SPACING_MAX},
        {LITRYN_COMPOSITION_ALIGNMENT, LITRYN_COMPOSITION_PROTRUSION}};
    static const long values[4][7] = {
        {0}, {1, 1, 990000, 1010000, 1}, {1, 100, 100, 990000, 1010000, -40, 80}, {1, 1}};
    static const size_t counts[4] = {0, 5, 7, 2};
    return (litryn_editor_command){.kind = LITRYN_EDITOR_COMPOSITION_RECORD,
                                   .composition_fields = fields[which],
                                   .composition_values = values[which],
                                   .composition_count = counts[which]};
}

static bool settings_case_at(const char *before, const char *after, litryn_composition_field field,
                             long value, bool admitted)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 42, &policy, before,
                                                  strlen(before), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_editor_composition_state state;
    CHECK(litryn_editor_session_composition(s, 1, &state) == LITRYN_OK);
    litryn_editor_composition_state_destroy(&state);
    CHECK(litryn_editor_session_state(s).revision == 1 && !litryn_editor_session_history(s).steps);
    /* FIELD_COUNT: value names a composition shortcut; otherwise one field's signed value. */
    litryn_editor_command command =
        field == LITRYN_COMPOSITION_FIELD_COUNT
            ? composition_record((unsigned)value)
            : (litryn_editor_command){.kind = LITRYN_EDITOR_SET_COMPOSITION,
                                      .composition_field = field,
                                      .composition_amount = value};
    command.sequence = 1;
    command.revision = 1;
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK);
    if ((receipt.status == LITRYN_OK) != admitted)
        fprintf(stderr, "settings line %d: status %d, admitted expected %d\n", case_line,
                receipt.status, (int)admitted);
    CHECK((receipt.status == LITRYN_OK) == admitted);
    CHECK(bytes_are(s, after));
    if (admitted)
    {
        CHECK(receipt.update.committed && litryn_editor_session_history(s).steps == 1);
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.replayed);
        CHECK(bytes_are(s, after));
        command.sequence = 2;
        command.revision = 2;
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(!receipt.update.committed && litryn_editor_session_state(s).revision == 2);
        CHECK(litryn_editor_session_history(s).steps == 1);
        command = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(s, before));
        command = (litryn_editor_command){.sequence = 4, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(bytes_are(s, after));
        CHECK(litryn_editor_session_composition(s, 4, &state) == LITRYN_OK);
        litryn_editor_composition_state_destroy(&state);
        if (field == LITRYN_COMPOSITION_FIELD_COUNT)
            CHECK(state.spec.present == (value != 0));
        else
        {
            CHECK(state.spec.present);
            CHECK(state.specified & (1u << field));
            CHECK(state.revealable & (1u << field));
        }
    }
    else
        CHECK(!receipt.update.committed && !litryn_editor_session_history(s).steps);
    litryn_editor_session_destroy(s);
    if (memory.live_count)
        fprintf(stderr, "settings leak %zu: line %d\n", memory.live_count, case_line);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

#define settings_case(...) (case_line = __LINE__, settings_case_at(__VA_ARGS__))

/* Accepted no-op: the request succeeds without commitment or history. */
static bool settings_unchanged(const char *before, litryn_composition_field field, long value)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 42, &policy, before,
                                                  strlen(before), NULL, 0, NULL, &s) == LITRYN_OK);
    litryn_editor_command command = {.sequence = 1,
                                     .revision = 1,
                                     .kind = LITRYN_EDITOR_SET_COMPOSITION,
                                     .composition_field = field,
                                     .composition_amount = value};
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && !receipt.update.committed);
    CHECK(bytes_are(s, before) && !litryn_editor_session_history(s).steps &&
          litryn_editor_session_state(s).revision == 1);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A private-use tag of 438 bytes, every subtag within eight letters. */
#define TAG_EIGHT "abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-abcdefgh-"
#define LONG_TAG "da-x-" TAG_EIGHT TAG_EIGHT TAG_EIGHT TAG_EIGHT TAG_EIGHT TAG_EIGHT "z"

static bool language_settings(void)
{
    static const struct
    {
        const char *before, *after, *language;
        bool admitted;
    } cases[] = {
        {"\\paginate(s){Body}",
         "\\document(language: \"da\")\n"
         "\n"
         "\\paginate(s){Body}",
         "da", true},
        {"\357\273\277\\paginate(s){Body\r\n"
         "Tail\rEnd}",
         "\357\273\277\\document(language: \"en-us\")\r\n"
         "\r\n"
         "\\paginate(s){Body\r\n"
         "Tail\rEnd}",
         "EN-US", true},
        {"\\document(font-size:12pt)\n"
         "\\paginate(s){Body}",
         "\\document(language:\"da\",font-size:12pt)\n"
         "\\paginate(s){Body}",
         "da", true},
        {"\\paginate(s){Body}\n"
         "\n"
         "\\document(language:en-us)",
         "\\paginate(s){Body}\n"
         "\n"
         "\\document(language:\"da\")",
         "da", true},
        {"\\document(language:\"en-US\"\n"
         "-- keep\n"
         ")\n"
         "\\paginate(s){Body}",
         "\\document(language:\"da\"\n"
         "-- keep\n"
         ")\n"
         "\\paginate(s){Body}",
         "da", true},
        {"\\document\n"
         "\\paginate(s){Body}",
         "\\document(language: \"en-gb\")\n"
         "\\paginate(s){Body}",
         "en-gb", true},
        /* A tag of any length: 438 bytes. */
        {"\\document\n"
         "\\paginate(s){Body}",
         "\\document(language: \"" LONG_TAG "\")\n"
         "\\paginate(s){Body}",
         LONG_TAG, true},
        {"\\style(basic, font-size: 11pt)\n"
         "\\document(style: basic)\n"
         "\\paginate(s){Body}",
         "\\style(basic, font-size: 11pt)\n"
         "\\document(language: \"" LONG_TAG "\", style: basic)\n"
         "\\paginate(s){Body}",
         LONG_TAG, true},
        {"\\document(language:\"en-us\",language:\"en-us\")\n"
         "\\paginate(s){Body}",
         NULL, "da", false},
        {"\\document(language:\\lua{return 'en-us'})\n"
         "\\paginate(s){Body}",
         NULL, "da", false},
        /* An escaped spelling is one String literal, replaced whole. */
        {"\\document(language:\"en\\u{2d}us\")\n"
         "\\paginate(s){Body}",
         "\\document(language:\"da\")\n"
         "\\paginate(s){Body}",
         "da", true},
        /* A new option leads the list; the comment stays where it is. */
        {"\\document(font-size:12pt\n"
         "-- keep\n"
         ")\n"
         "\\paginate(s){Body}",
         "\\document(language:\"da\",font-size:12pt\n"
         "-- keep\n"
         ")\n"
         "\\paginate(s){Body}",
         "da", true},
        {"\\paginate(s){Body}", NULL, "bad_tag", false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 42, &policy,
                                                      cases[i].before, strlen(cases[i].before),
                                                      NULL, 0, NULL, &s) == LITRYN_OK);
        litryn_editor_command command = {.sequence = 1,
                                         .revision = 1,
                                         .kind = LITRYN_EDITOR_SET_LANGUAGE,
                                         .text = cases[i].language,
                                         .length = strlen(cases[i].language)};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK);
        if ((receipt.status == LITRYN_OK) != cases[i].admitted)
            fprintf(stderr, "language case %zu status %d\n", i, receipt.status);
        CHECK((receipt.status == LITRYN_OK) == cases[i].admitted);
        CHECK(bytes_are(s, cases[i].admitted ? cases[i].after : cases[i].before));
        if (cases[i].admitted)
        {
            CHECK(receipt.update.committed && litryn_editor_session_history(s).steps == 1);
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            command.sequence = 2;
            command.revision = 2;
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
                  !receipt.update.committed);
            litryn_editor_composition_state state;
            CHECK(litryn_editor_session_composition(s, 2, &state) == LITRYN_OK &&
                  state.language.present && !state.language.outcome && state.language_revealable);
            /* The state holds the tag whole, however long, normalized to lower case. */
            const char *tag = cases[i].language;
            bool same = state.language.length == strlen(tag);
            for (size_t k = 0; same && k < state.language.length; ++k)
            {
                const char c = tag[k] >= 'A' && tag[k] <= 'Z' ? (char)(tag[k] + 32) : tag[k];
                same = state.language.text[k] == (unsigned char)c;
            }
            CHECK(same);
            litryn_editor_composition_state_destroy(&state);
            command =
                (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
                  !receipt.status);
            CHECK(bytes_are(s, cases[i].before));
            command =
                (litryn_editor_command){.sequence = 4, .revision = 3, .kind = LITRYN_EDITOR_REDO};
            CHECK(litryn_editor_session_execute(s, &command, &receipt) == LITRYN_OK &&
                  !receipt.status);
            CHECK(bytes_are(s, cases[i].after));
        }
        else
        {
            CHECK(!litryn_editor_session_history(s).steps &&
                  litryn_editor_session_state(s).revision == 1);
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

static bool settings_allocation_case_at(const char *original, const char *expected,
                                        litryn_editor_command intention)
{
    size_t sites = 0;
    size_t refused = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 42, &policy,
                                                      original, strlen(original), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_command c = intention;
        c.sequence = 1;
        c.revision = 1;
        litryn_editor_receipt receipt = {0};
        litryn_result r = litryn_editor_session_execute(s, &c, &receipt);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(r == LITRYN_OK && receipt.status == LITRYN_OK && receipt.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            ++refused;
            CHECK(bytes_are(s, original) && !litryn_editor_session_history(s).steps);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
            CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
        }
        CHECK(bytes_are(s, expected) && litryn_editor_session_history(s).steps == 1);
        c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &receipt) == LITRYN_OK);
        CHECK(receipt.status == LITRYN_OK && bytes_are(s, original));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("settings: %zu allocation sites, %zu precommit refusals; exact retry/Undo\n", sites,
           refused);
    return true;
}

/* What is wrong in a \\document, or not written yet there or in the text, leaves the other settings
 * as they are written: they are shown, and each is changed in its place. */
static bool wrong_settings_leave_the_others(void)
{
    enum
    {
        START,
        JUSTIFY /* As litryn_composition_value has an alignment. */
    };

    /* What stands before and behind them, and how the text ends: in the last it does not. */
    static const char *const beside[][3] = {{"", ",tracking:0.03em,tracking:-0.02em)", "}"},
                                            {"", ",tracking:)", "}"},
                                            {"", ",nosuch:1)", "}"},
                                            {"0.03em,", ")", "}"},
                                            {"", ")\n\\document(font-size:11pt)", "}"},
                                            {"", ")", ""}};
    static const char *const set[][2] = {{"de", "start"}, {"da", "start"}, {"da", "justify"}};
    for (size_t i = 0; i < sizeof(beside) / sizeof(beside[0]); ++i)
    {
        char texts[3][256];
        for (size_t k = 0; k < 3; ++k)
        {
            CHECK((size_t)snprintf(texts[k], sizeof(texts[k]),
                                   "\\document(%slanguage:\"%s\",align:%s%s\n\\paginate(s){"
                                   "\\block(fill:black){\\block(fill:black){B.}}%s",
                                   beside[i][0], set[k][0], set[k][1], beside[i][1],
                                   beside[i][2]) < sizeof(texts[k]));
        }
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 42, &policy,
                                                      texts[0], strlen(texts[0]), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_editor_command change[2] = {
            {.kind = LITRYN_EDITOR_SET_LANGUAGE, .text = "da", .length = 2},
            {.kind = LITRYN_EDITOR_SET_COMPOSITION,
             .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
             .composition_amount = JUSTIFY}};
        for (size_t k = 0;; ++k)
        {
            litryn_editor_composition_state state;
            CHECK(litryn_editor_session_composition(s, k + 1, &state) == LITRYN_OK);
            const unsigned align = 1u << LITRYN_COMPOSITION_ALIGNMENT;
            const bool shown = state.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED &&
                               (state.specified & state.revealable & align) &&
                               state.language.present && state.language_revealable &&
                               state.language.length == 2 &&
                               !memcmp(state.language.text, set[k][0], 2);
            if (!shown)
            {
                fprintf(stderr, "after %zu changes of %s: outcome %d, language %d %.*s\n", k,
                        texts[0], (int)state.outcome, state.language_revealable,
                        (int)state.language.length, (const char *)state.language.text);
            }
            CHECK(shown);
            CHECK(litryn_composition_value(&state.spec, LITRYN_COMPOSITION_ALIGNMENT) ==
                  (k == 2 ? JUSTIFY : START));
            litryn_editor_composition_state_destroy(&state);
            if (k == 2)
            {
                break;
            }
            change[k].sequence = k + 1;
            change[k].revision = k + 1;
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(s, &change[k], &receipt) == LITRYN_OK);
            if (receipt.status != LITRYN_OK || !bytes_are(s, texts[k + 1]))
            {
                fprintf(stderr, "change %zu of %s: status %d\n", k, texts[0], receipt.status);
            }
            CHECK(receipt.status == LITRYN_OK && bytes_are(s, texts[k + 1]));
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS what is wrong in a \\document leaves its other settings shown and changeable");
    return true;
}

/* In *reads whether the \\document of a session at `revision` sets the language "da", or else
 * justifies. */
static bool setting_reads(litryn_editor_session *s, litryn_u64 revision, bool language, bool *reads)
{
    litryn_editor_composition_state state;
    CHECK(litryn_editor_session_composition(s, revision, &state) == LITRYN_OK);
    const bool tag = state.language.present && state.language.length == 2 &&
                     !memcmp(state.language.text, "da", 2);
    const bool justified = ((state.specified >> LITRYN_COMPOSITION_ALIGNMENT) & 1) &&
                           litryn_composition_value(&state.spec, LITRYN_COMPOSITION_ALIGNMENT) == 1;
    *reads = state.outcome == LITRYN_DOCUMENT_CONFIG_RESOLVED && (language ? tag : justified);
    litryn_editor_composition_state_destroy(&state);
    return true;
}

/* A \\document broken in its own syntax, or a mistake in the text behind it: the language, the
 * alignment and the record are each written so that they read back as set, here and in a session
 * opened at the text, with every other byte kept; or the command refuses and writes nothing. */
static bool settings_beside_broken_syntax(void)
{
    static const struct
    {
        const char *settings, *text;
        const char *after[3]; /* The settings then; NULL where the command refuses. */
    } cases[] = {
        {"\\document(font-size: 12pt", "\\paginate(s){Body}", {NULL}},
        {"\\document(language: \"de)", "\\paginate(s){Body}", {NULL}},
        /* The stray comma is the writer's: it stays. */
        {"\\document(font-size: 12pt,, align: start)",
         "\\paginate(s){Body}",
         {"\\document(language: \"da\", font-size: 12pt,, align: start)",
          "\\document(font-size: 12pt,, align: justify)",
          "\\document(align: justify, protrusion: true, font-size: 12pt,)"}},
        {"\\document(header: {One)",
         "\\paginate(s){Body}",
         {"\\document(language: \"da\", header: {One)", "\\document(align: justify, header: {One)",
          "\\document(align: justify, protrusion: true, header: {One)"}},
        {"\\document(font-size: 12pt)",
         "\\paginate(s){Body \\emph{open}",
         {"\\document(language: \"da\", font-size: 12pt)",
          "\\document(align: justify, font-size: 12pt)",
          "\\document(align: justify, protrusion: true, font-size: 12pt)"}},
        {"\\document(font-size: 12pt)",
         "\\paginate(s){Body \\emph(a:){x}}",
         {"\\document(language: \"da\", font-size: 12pt)",
          "\\document(align: justify, font-size: 12pt)",
          "\\document(align: justify, protrusion: true, font-size: 12pt)"}}};

    for (size_t i = 0; i < 3 * sizeof(cases) / sizeof(cases[0]); ++i)
    {
        const size_t k = i % 3;
        const char *const settings = cases[i / 3].settings;
        const char *const after = cases[i / 3].after[k];
        char before[128];
        char expected[128];
        CHECK((size_t)snprintf(before, sizeof(before), "%s\n%s", settings, cases[i / 3].text) <
              sizeof(before));
        CHECK((size_t)snprintf(expected, sizeof(expected), "%s\n%s", after ? after : settings,
                               cases[i / 3].text) < sizeof(expected));
        test_allocator_state memory = {0};
        const litryn_allocator allocator = test_allocator_make(&memory);
        litryn_editor_session *s = NULL;
        litryn_editor_session *opened = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(
                  allocator, 42, &policy, before, strlen(before), NULL, 0, NULL, &s) == LITRYN_OK);
        litryn_editor_command change[3] = {
            {.kind = LITRYN_EDITOR_SET_LANGUAGE, .text = "da", .length = 2},
            {.kind = LITRYN_EDITOR_SET_COMPOSITION,
             .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
             .composition_amount = 1},
            composition_record(3)};
        change[k].sequence = change[k].revision = 1;
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &change[k], &receipt) == LITRYN_OK);
        if ((receipt.status == LITRYN_OK) != (after != NULL) || !bytes_are(s, expected))
        {
            fprintf(stderr, "change %zu of %s: status %d\n", k, before, receipt.status);
        }
        CHECK((receipt.status == LITRYN_OK) == (after != NULL) && bytes_are(s, expected));
        CHECK(litryn_editor_session_history(s).steps == (after != NULL));
        if (after)
        {
            bool here = false;
            bool there = false;
            CHECK(litryn_editor_session_create_with_files(allocator, 42, &policy, expected,
                                                          strlen(expected), NULL, 0, NULL,
                                                          &opened) == LITRYN_OK);
            CHECK(setting_reads(s, 2, !k, &here) && setting_reads(opened, 1, !k, &there));
            CHECK(here && there);
        }
        litryn_editor_session_destroy(opened);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    puts("PASS settings are written beside broken syntax where they read back, or not at all");
    return true;
}

#define settings_allocation_case(...) \
    (case_line = __LINE__, settings_allocation_case_at(__VA_ARGS__))

static bool settings_allocations(void)
{
    CHECK(settings_allocation_case(
        "\\document(align:start)\n"
        "\\paginate(s){Body}",
        "\\document(scoring:(auto-hyphen-penalty:500),align:start)\n"
        "\\paginate(s){Body}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_COMPOSITION,
                                .composition_field = LITRYN_COMPOSITION_AUTOMATIC_PENALTY,
                                .composition_amount = 500}));

    CHECK(settings_allocation_case(
        "\\document(align:start)\n"
        "\\paginate(s){Hello.}",
        "\\document(align:justify)\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_COMPOSITION,
                                .composition_field = LITRYN_COMPOSITION_ALIGNMENT,
                                .composition_amount = 1}));
    CHECK(settings_allocation_case(
        "\\document(language:\"en-us\")\n"
        "\\paginate(s){Hello.}",
        "\\document(language:\"da\")\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_LANGUAGE, .text = "da", .length = 2}));
    /* A long tag replacing a long tag: both held, each failure leaving the source as it was. */
    CHECK(settings_allocation_case(
        "\\document(language:\"" LONG_TAG "\")\n"
        "\\paginate(s){Hello.}",
        "\\document(language:\"en-" TAG_EIGHT TAG_EIGHT TAG_EIGHT TAG_EIGHT "z\")\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_LANGUAGE,
                                .text = "en-" TAG_EIGHT TAG_EIGHT TAG_EIGHT TAG_EIGHT "z",
                                .length = 3 + 4 * 72 + 1}));
    CHECK(settings_allocation_case(
        "\\paginate(s){Hello.}",
        "\\document(language: \"da\")\n"
        "\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_LANGUAGE, .text = "da", .length = 2}));
    CHECK(settings_allocation_case("\\paginate(s){Hello.}",
                                   "\\document(align: justify, protrusion: true)\n"
                                   "\n"
                                   "\\paginate(s){Hello.}",
                                   composition_record(3)));
    /* A shortcut's record replaces a literal record whose limits are Ratios. */
    CHECK(settings_allocation_case("\\document(align:justify,word-spacing:(min:100%,max:150%))\n"
                                   "\\paginate(s){Hello.}",
                                   "\\document(align: justify, protrusion: true)\n"
                                   "\\paginate(s){Hello.}",
                                   composition_record(3)));
    CHECK(settings_allocation_case("\\document(language:\"da\", align:justify)\n"
                                   "\\paginate(s){Hello.}",
                                   "\\document(language:\"da\")\n"
                                   "\\paginate(s){Hello.}",
                                   composition_record(0)));
    CHECK(settings_allocation_case(
        "\\document(align:justify,letter-spacing:(max:0.4%))\n"
        "\\paginate(s){Hello.}",
        "\\document("
        "align:justify,letter-spacing:(min:-0.25%,max:0.4%))\n"
        "\\paginate(s){Hello.}",
        (litryn_editor_command){.kind = LITRYN_EDITOR_SET_COMPOSITION,
                                .composition_field = LITRYN_COMPOSITION_LETTER_SPACING_MIN,
                                .composition_amount = -25}));
    return true;
}

static bool settings(void)
{
    /* The document's own option overrides the style it is based on, which keeps its value. */
    CHECK(settings_case("\\style(basic, protrusion:true)\n"
                        "\\document(style: basic)\n"
                        "\\paginate(s){Body}\n",
                        "\\style(basic, protrusion:true)\n"
                        "\\document(protrusion: false, style: basic)\n"
                        "\\paginate(s){Body}\n",
                        LITRYN_COMPOSITION_PROTRUSION, 0, true));
    CHECK(settings_case("\\document(language:\"da\", protrusion:true,\n"
                        "-- retained\r\n"
                        "align:justify)\n"
                        "\\paginate(s){Body}\n",
                        "\\document(language:\"da\", protrusion:false,\n"
                        "-- retained\r\n"
                        "align:justify)\n"
                        "\\paginate(s){Body}\n",
                        LITRYN_COMPOSITION_PROTRUSION, 0, true));
    CHECK(settings_case("\357\273\277\\paginate(s){Body\r\n"
                        "Tail\rEnd}\n",
                        "\357\273\277\\document(hyphenate: true)\r\n"
                        "\r\n"
                        "\\paginate(s){Body\r\n"
                        "Tail\rEnd}\n",
                        LITRYN_COMPOSITION_HYPHENATION, 1, true));
    CHECK(settings_case("\\document\n"
                        "\\paginate(s){Body}",
                        "\\document\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_ALIGNMENT, 11, false));

    CHECK(settings_case("\\document(align:start)\n"
                        "\\paginate(s){Body}",
                        "\\document\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, true));
    CHECK(settings_case("\\document(language:\"da\", align:start)\n"
                        "\\paginate(s){Body}",
                        "\\document(language:\"da\")\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, true));
    CHECK(settings_case("\\document(language:\"da\", align:start)\n"
                        "\\paginate(s){Body}",
                        "\\document(language:\"da\")\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, true));
    CHECK(settings_case("\\document(language:\"da\", align:start, reading-order:[s])\r\n"
                        "\\paginate(s){Body}",
                        "\\document(language:\"da\", reading-order:[s])\r\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, true));
    CHECK(settings_case("\\document(align:start\n"
                        "-- keep\n"
                        ")\n"
                        "\\paginate(s){Body}",
                        "\\document(align:start\n"
                        "-- keep\n"
                        ")\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, false));
    CHECK(settings_case("\\document(nosuch: 1, align:start)\n"
                        "\\paginate(s){Body}",
                        "\\document(nosuch: 1)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 0, true));
    CHECK(settings_case("\\document(language:\"da\", align:start)\n"
                        "\\paginate(s){Body}",
                        "\\document(align: justify, protrusion: true, language:\"da\")\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 3, true));
    /* A shortcut writes what changes the engine's defaults, which the record stands on once it
     * replaces `\\document`'s own options: hyphenation on is theirs. */
    CHECK(settings_case("\\paginate(s){Body}",
                        "\\document(align: justify, "
                        "glyph-scaling: (min: 99%, max: 101%), protrusion: true)\n"
                        "\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 1, true));
    CHECK(settings_case("\\document(hyphenate: false)\n"
                        "\\paginate(s){Body}",
                        "\\document(align: justify, "
                        "glyph-scaling: (min: 99%, max: 101%), protrusion: true)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 1, true));
    /* Below the style `\\document` names: its hyphenation off makes hyphenation on a change, and
     * its optical edges are not. */
    CHECK(settings_case("\\style(house, hyphenate: false, protrusion: true)\n"
                        "\\document(style: house)\n"
                        "\\paginate(s){Body}",
                        "\\style(house, hyphenate: false, protrusion: true)\n"
                        "\\document(align: justify, hyphenate: true, "
                        "glyph-scaling: (min: 99%, max: 101%), style: house)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 1, true));

    CHECK(settings_case("\\paginate(s){Body}",
                        "\\document(align: justify, word-spacing: (min: "
                        "100%, max: 100%), glyph-scaling: (min: 99%, max: 101%), letter-spacing: "
                        "(min: -0.4%, max: 0.8%))\n"
                        "\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_FIELD_COUNT, 2, true));
    /* Each range part is written alone, in its record, as its absolute value. */
    CHECK(settings_case("\\document(align:justify)\n"
                        "\\paginate(s){Body}",
                        "\\document(glyph-scaling:(max:100.5%),"
                        "align:justify)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1005000, true));
    CHECK(settings_case("\\document(align:justify,glyph-scaling:(max:101%))\n"
                        "\\paginate(s){Body}",
                        "\\document(align:justify,glyph-scaling:(min:99.9999%,max:101%))\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_GLYPH_SCALING_MIN, 999999, true));
    CHECK(settings_case("\\document(align:justify,letter-spacing:(min:-1%))\n"
                        "\\paginate(s){Body}",
                        "\\document(align:justify,letter-spacing:(min:-2%))\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_LETTER_SPACING_MIN, -200, true));
    /* The same value is no edit; a value outside its part's range, or a record, refuses. */
    CHECK(settings_unchanged("\\document(align:justify,letter-spacing:(max:0.8%))\n"
                             "\\paginate(s){Body}",
                             LITRYN_COMPOSITION_LETTER_SPACING_MAX, 80));
    CHECK(settings_case("\\document(align:justify)\n"
                        "\\paginate(s){Body}",
                        "\\document(align:justify)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_LETTER_SPACING_MIN, 1, false));
    CHECK(settings_case("\\document(align:justify)\n"
                        "\\paginate(s){Body}",
                        "\\document(align:justify)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_WORD_SPACING_MAX, 201, false));
    CHECK(settings_case("\\document(align:justify)\n"
                        "\\paginate(s){Body}",
                        "\\document(align:justify)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_GLYPH_SCALING, 1000000, false));
    /* A range under start alignment is written and inert. */
    CHECK(settings_case("\\document(align:start)\n"
                        "\\paginate(s){Body}",
                        "\\document(letter-spacing:(max:2%),align:start)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_LETTER_SPACING_MAX, 200, true));
    CHECK(settings_case("\\document(align:justify,protrusion:true)\n"
                        "\\paginate(s){Body}",
                        "\\document(align:justify,protrusion:false)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_PROTRUSION, 0, true));
    /* A part in a commented record is written in place; the comment stays. */
    CHECK(settings_case("\\document(align:justify,glyph-scaling:(max:100.4%\n"
                        "-- keep\n"
                        "))\n"
                        "\\paginate(s){Body}",
                        "\\document(align:justify,glyph-scaling:(max:100.3%\n"
                        "-- keep\n"
                        "))\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_GLYPH_SCALING_MAX, 1003000, true));

    CHECK(settings_case("\\paginate(s){Hello}\n",
                        "\\document(align: justify)\n"
                        "\n"
                        "\\paginate(s){Hello}\n",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    /* A justified paragraph with its last line centred (LANGUAGE §6); nothing past it. */
    CHECK(settings_case("\\paginate(s){Hello}\n",
                        "\\document(align: center-justify)\n"
                        "\n"
                        "\\paginate(s){Hello}\n",
                        LITRYN_COMPOSITION_ALIGNMENT, 4, true));
    /* Every line justified, the last too. */
    CHECK(settings_case("\\paginate(s){Hello}\n",
                        "\\document(align: full-justify)\n"
                        "\n"
                        "\\paginate(s){Hello}\n",
                        LITRYN_COMPOSITION_ALIGNMENT, 5, true));
    /* Justified, the last line at the end. */
    CHECK(settings_case("\\paginate(s){Hello}\n",
                        "\\document(align: end-justify)\n"
                        "\n"
                        "\\paginate(s){Hello}\n",
                        LITRYN_COMPOSITION_ALIGNMENT, 6, true));
    /* The edge away from the binding, and at it; nothing past them. */
    CHECK(settings_case("\\document(binding: left)\n\\paginate(s){Hello}\n",
                        "\\document(align: inside, binding: left)\n\\paginate(s){Hello}\n",
                        LITRYN_COMPOSITION_ALIGNMENT, 8, true));
    CHECK(settings_case("\\paginate(s){Hello}\n", "\\paginate(s){Hello}\n",
                        LITRYN_COMPOSITION_ALIGNMENT, 11, false));
    CHECK(settings_case("\357\273\277\\paginate(s){Hello\r\n"
                        "Tail\rEnd}\n",
                        "\357\273\277\\document(align: justify)\r\n"
                        "\r\n"
                        "\\paginate(s){Hello\r\n"
                        "Tail\rEnd}\n",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    CHECK(settings_case("\\document(language:\"da\")\n"
                        "\\paginate(s){Body}",
                        "\\document(align:justify,language:\"da\")\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    CHECK(settings_case("\\document(align: start\n"
                        "-- retained\r\n"
                        ")\n"
                        "\\lua{error('not executed')}\n"
                        "\\paginate(s){Body}",
                        "\\document(align: justify\n"
                        "-- retained\r\n"
                        ")\n"
                        "\\lua{error('not executed')}\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    CHECK(settings_case("\\document(hyphenate:false,)\n"
                        "\\paginate(s){Body}",
                        "\\document(align:justify,hyphenate:false,)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    CHECK(settings_case("\\document(hyphenate:false)\n"
                        "\\paginate(s){Body}",
                        "\\document(word-spacing:(max:175%),hyphenate:false)\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_WORD_SPACING_MAX, 175, true));
    CHECK(settings_case("\\document(hyphenate:false,word-spacing:(min:75%))\n"
                        "\\paginate(s){Body}",
                        "\\document(hyphenate:false,word-spacing:(max:175%,min:75%))\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_WORD_SPACING_MAX, 175, true));
    /* A comment in the document stays: the new option leads its list. */
    CHECK(settings_case("\\document(hyphenate:false\n"
                        "-- keep\n"
                        ")\n"
                        "\\paginate(s){Body}",
                        "\\document(align:justify,hyphenate:false\n"
                        "-- keep\n"
                        ")\n"
                        "\\paginate(s){Body}",
                        LITRYN_COMPOSITION_ALIGNMENT, 1, true));
    const char *bad[] = {"\\document(align:lua{return 'start'})\n"
                         "\\paginate(s){Body}",
                         "\\document(align:unknown)\n"
                         "\\paginate(s){Body}",
                         "\\document(align:start,align:start)\n"
                         "\\paginate(s){Body}"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
        CHECK(settings_case(bad[i], bad[i], LITRYN_COMPOSITION_ALIGNMENT, 1, false));
    return true;
}

static const char frame_document[] =
    "\357\273\277-- project\r\n"
    "\\page(p,width:8in,height:10in,bleed:0in){\r\n"
    "  \\frame(f,x:1in,y:1in,width:3in,height:8in,inset:0in,gutter:0in,columns:1)\r\n"
    "}\r\n"
    "\\story(s,through:[f]){Exact \\emph{text}.}\r\n"
    "\r\n"
    "\\lua{error('no consent')}\r\n";

static litryn_editor_command frame_command(void)
{
    return (litryn_editor_command){
        .kind = LITRYN_EDITOR_FRAME_GEOMETRY,
        .sequence = 1,
        .revision = 1,
        .text = "f",
        .length = 1,
        /* Typed in inches (from bit 16), so written in them. */
        .frame_fields = 1u << LITRYN_PUBLISHING_WIDTH | LITRYN_PUBLISHING_UNIT_IN << 16,
        .frame_lengths = {
            [LITRYN_PUBLISHING_WIDTH] = {.absolute = {4, 1, false}, .em = {0, 1, false}}}};
}

static bool story_presentation_journal(bool named)
{
    char styled[4096];
    const char *point = strstr(frame_document, "\\page(");
    CHECK(point);
    CHECK(snprintf(styled, sizeof(styled), "%.*s\\style(body,font-size:12pt)\r\n%s",
                   (int)(point - frame_document), frame_document, point) > 0);
    const char *original = named ? styled : frame_document;
    size_t sites = 0;
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      original, strlen(original), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = named ? LITRYN_EDITOR_STORY_STYLE
                                                 : LITRYN_EDITOR_STORY_COMPOSITION,
                                   .style = "body",
                                   .text = "s",
                                   .length = 1,
                                   .composition_field = LITRYN_COMPOSITION_COMPOSER,
                                   .composition_amount = LITRYN_COMPOSER_LINE};
        litryn_editor_receipt r;
        const size_t before = memory.attempts;
        if (fail)
            memory.fail_on_attempt = before + fail;
        const litryn_result status = litryn_editor_session_execute(s, &c, &r);
        if (fail)
        {
            memory.fail_on_attempt = 0;
            if (litryn_editor_session_state(s).revision == 1)
            {
                CHECK(bytes_are(s, original) && !litryn_editor_session_history(s).steps);
                c.sequence = 2;
                CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
                      r.status == LITRYN_OK && r.update.committed);
            }
            else
            {
                CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
            }
            CHECK(litryn_editor_session_state(s).revision == 2 &&
                  litryn_editor_session_history(s).steps == 1);
            c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  bytes_are(s, original));
        }
        else
        {
            sites = memory.attempts - before;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed &&
                  r.update.revision == 2 && !litryn_editor_session_trusted(s));
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed);
            c.composition_amount = LITRYN_COMPOSER_PARAGRAPH;
            if (named)
                c.style = "";
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_ERROR_REVISION_MISMATCH);
            c.sequence = 3;
            c.revision = 2;
            c.composition_amount = LITRYN_COMPOSER_LINE;
            if (named)
                c.style = "body";
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  !r.update.committed);
            CHECK(litryn_editor_session_history(s).steps == 1);
            c = (litryn_editor_command){.sequence = 4, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  bytes_are(s, original));
            c = (litryn_editor_command){.sequence = 5, .revision = 3, .kind = LITRYN_EDITOR_REDO};
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.revision == 4);
            size_t length;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
            /* The style is the story's `text-style:`; a composer, a \\block round its text
             * (LANGUAGE §6). */
            char expected[4096];
            const char *text = strstr(original, named ? "\\story(s," : "{Exact \\emph{text}.}");
            CHECK(text &&
                  (named ? snprintf(expected, sizeof(expected), "%.*s\\story(s,text-style:body,%s",
                                    (int)(text - original), original, text + strlen("\\story(s,"))
                         : snprintf(expected, sizeof(expected),
                                    "%.*s{\\block(composer: line){Exact \\emph{text}.}}%s",
                                    (int)(text - original), original,
                                    text + strlen("{Exact \\emph{text}.}"))) > 0);
            CHECK(length == strlen(expected) && !memcmp(bytes, expected, length));
        }
        memory.fail_on_attempt = 0;
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("story %s journal: %zu allocation refusals preserve exact source\n",
           named ? "style" : "composer", sites);
    return true;
}

static bool style_declaration_journal(bool inherit, unsigned route)
{
    const bool property = route == 1;
    const bool composition = route == 2;
    const bool transition = route == 3;
    char original[4096], expected[4096];
    const char *point = strstr(frame_document, "\\page(");
    CHECK(point);
    const char *before =
        property ? (inherit ? "font-weight:400,\n-- gap\r\n font-size:12pt" : "font-size:12pt")
                 : (inherit ? "space-before:0pt,\n-- gap\r\n leading:12pt" : "leading:12pt");
    /* A size the editor works out is written in points; leading typed in inches in them. */
    const char *after = property ? (inherit ? "font-weight:400,\n-- gap\r\n " : "font-size:18pt")
                                 : (inherit ? "space-before:0pt,\n-- gap\r\n " : "leading:0.25in");
    if (composition)
    {
        before = inherit ? "protrusion:false,\n-- gap\r\n hyphenate:false" : "hyphenate:true";
        after = inherit ? "protrusion:false,\n-- gap\r\n " : "hyphenate:false";
    }
    if (transition)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n break-before:frame" : "break-before:none";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "break-before:page";
    }
    if (route == 4)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n keep-with-next:1" : "keep-with-next:0";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "keep-with-next:1";
    }
    if (route == 5)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n widows:2" : "widows:0";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "widows:2";
    }
    /* Lanes (LANGUAGE §4): a count from 2, and their gutter a length. */
    if (route == 6)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n split:2" : "split:2";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "split:3";
    }
    if (route == 7)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n split-gutter:6pt" : "split-gutter:6pt";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "split-gutter:0.25in";
    }
    /* A span (LANGUAGE §4): all its frame's columns, choice zero. */
    if (route == 8)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n span:2" : "span:2";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "span:all";
    }
    /* On the baseline grid (LANGUAGE §4): a Boolean, its choice 1. */
    if (route == 9)
    {
        before = inherit ? "space-before:0pt,\n-- gap\r\n baseline-grid-align:true"
                         : "baseline-grid-align:false";
        after = inherit ? "space-before:0pt,\n-- gap\r\n " : "baseline-grid-align:true";
    }
    /* A style's properties are its own flat options. */
    CHECK(snprintf(original, sizeof(original), "%.*s\\style(body,%s)\r\n%s",
                   (int)(point - frame_document), frame_document, before, point) > 0);
    CHECK(snprintf(expected, sizeof(expected), "%.*s\\style(body,%s)\r\n%s",
                   (int)(point - frame_document), frame_document, after, point) > 0);
    size_t sites = 0;
    for (size_t fail = 0; fail <= sites; ++fail)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      original, strlen(original), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_editor_command c = {
            .sequence = 1,
            .revision = 1,
            .kind = LITRYN_EDITOR_STYLE_PARAGRAPH,
            .text = "body",
            .length = 4,
            .paragraph_field = LITRYN_PUBLISHING_LEADING,
            .paragraph_inherit = inherit,
            .paragraph_choice = inherit ? 0u : LITRYN_PUBLISHING_UNIT_IN,
            .paragraph_length = {.absolute = {1, 4, false}, .em = {0, 1, false}}};
        if (transition)
        {
            c.paragraph_field = LITRYN_PUBLISHING_BREAK_BEFORE;
            c.paragraph_choice = 3;
        }
        if (route == 4 || route == 5)
        {
            c.paragraph_field =
                route == 4 ? LITRYN_PUBLISHING_KEEP_WITH_NEXT : LITRYN_PUBLISHING_WIDOWS;
            c.paragraph_choice = route == 4 ? 1u : 2u;
        }
        if (route == 6)
        {
            c.paragraph_field = LITRYN_PUBLISHING_SPLIT;
            c.paragraph_choice = inherit ? 0u : 3u;
        }
        if (route == 7)
        {
            c.paragraph_field = LITRYN_PUBLISHING_SPLIT_GUTTER;
        }
        if (route == 8)
        {
            c.paragraph_field = LITRYN_PUBLISHING_SPAN;
            c.paragraph_choice = 0;
        }
        if (route == 9)
        {
            c.paragraph_field = LITRYN_PUBLISHING_BASELINE_GRID_ALIGN;
            c.paragraph_choice = 1;
        }
        if (property)
        {
            c.kind = LITRYN_EDITOR_STYLE_PROPERTY;
            c.text = NULL;
            c.length = 0;
            c.style = "body";
            c.property = (litryn_publishing_property_change){
                .field = LITRYN_PRESENTATION_SIZE,
                .inherit = inherit,
                .size = {.absolute = {1, 4, false}, .em = {0, 1, false}}};
        }
        if (composition)
        {
            c.kind = LITRYN_EDITOR_STYLE_COMPOSITION;
            c.text = NULL;
            c.length = 0;
            c.style = "body";
            c.composition_field = LITRYN_COMPOSITION_HYPHENATION;
            c.composition_amount = 0;
            c.composition_inherit = inherit;
        }
        litryn_editor_receipt r = {0};
        const size_t initial = memory.attempts;
        if (fail)
            memory.fail_on_attempt = initial + fail;
        const litryn_result result = litryn_editor_session_execute(s, &c, &r);
        if (!fail)
        {
            sites = memory.attempts - initial;
            CHECK(result == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            CHECK(bytes_are(s, original) && !litryn_editor_session_history(s).steps);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed);
        }
        else
            CHECK(result == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        CHECK(bytes_are(s, expected) && litryn_editor_session_history(s).steps == 1 &&
              !litryn_editor_session_trusted(s) &&
              litryn_editor_session_projection(s).revision == 2);
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed &&
              bytes_are(s, expected));
        /* Every typed component is receipt identity, even when unused by a reset. */
        for (unsigned field = 0; field < (composition ? 4u : 9u); ++field)
        {
            litryn_editor_command changed = c;
            switch (field)
            {
                case 0:
                    changed.paragraph_field = LITRYN_PUBLISHING_SPACE_BEFORE;
                    break;
                case 1:
                    changed.paragraph_inherit = !c.paragraph_inherit;
                    break;
                case 2:
                    changed.paragraph_choice = !c.paragraph_choice;
                    break;
                case 3:
                    changed.paragraph_length.absolute.numerator++;
                    break;
                case 4:
                    changed.paragraph_length.absolute.denominator++;
                    break;
                case 5:
                    changed.paragraph_length.absolute.negative = true;
                    break;
                case 6:
                    changed.paragraph_length.em.numerator++;
                    break;
                case 7:
                    changed.paragraph_length.em.denominator++;
                    break;
                default:
                    changed.paragraph_length.em.negative = true;
                    break;
            }
            if (property)
            {
                changed = c;
                switch (field)
                {
                    case 0:
                        changed.property.field = LITRYN_PRESENTATION_STRONG;
                        break;
                    case 1:
                        changed.property.inherit = !c.property.inherit;
                        break;
                    case 2:
                        changed.property.boolean = true;
                        break;
                    case 3:
                        changed.property.size.absolute.numerator++;
                        break;
                    case 4:
                        changed.property.size.absolute.denominator++;
                        break;
                    case 5:
                        changed.property.size.absolute.negative = true;
                        break;
                    case 6:
                        changed.property.size.em.numerator++;
                        break;
                    case 7:
                        changed.property.size.em.denominator++;
                        break;
                    default:
                        changed.property.text = (const unsigned char *)"X";
                        changed.property.length = 1;
                        break;
                }
            }
            if (composition)
            {
                changed = c;
                if (field == 0)
                    changed.composition_field = LITRYN_COMPOSITION_PROTRUSION;
                else if (field == 1)
                    changed.composition_amount++;
                else if (field == 2)
                    changed.composition_inherit = !c.composition_inherit;
                else
                    changed.style = "other";
            }
            CHECK(litryn_editor_session_execute(s, &changed, &r) == LITRYN_ERROR_REVISION_MISMATCH);
        }
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
        c.sequence = 4;
        c.revision = 2;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              !r.update.committed && litryn_editor_session_history(s).steps == 1);
        c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, original));
        c = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, expected));
        CHECK(litryn_editor_session_history(s).steps == 1 &&
              litryn_editor_session_history(s).cursor == 1);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("%s declaration %s: %zu allocation sites, exact journal and replay\n",
           composition ? "composition"
           : property  ? "text"
                       : "paragraph",
           inherit ? "reset" : "set", sites);
    return true;
}

static bool frame_geometry(void)
{
    test_allocator_state memory = {0};
    litryn_editor_session *s = NULL;
    litryn_live_policy policy = session_policy();
    CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                  frame_document, sizeof(frame_document) - 1, NULL,
                                                  0, NULL, &s) == LITRYN_OK);
    litryn_publishing_report graph = {0};
    CHECK(litryn_editor_session_publishing(s, 1, &graph) == LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY);
    litryn_publishing_report_destroy(&graph);
    CHECK(!litryn_editor_session_trusted(s));
    litryn_editor_command c = frame_command();
    litryn_editor_receipt r = {0};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && r.update.revision == 2);
    size_t n;
    const unsigned char *bytes = litryn_editor_session_bytes(s, &n);
    const char *width = strstr(frame_document, "width:3in");
    CHECK(width);
    size_t at = (size_t)(width - frame_document) + 6;
    CHECK(n == sizeof(frame_document) - 1 && !memcmp(bytes, frame_document, at) &&
          !memcmp(bytes + at, "4in", 3) &&
          !memcmp(bytes + at + 3, frame_document + at + 3, sizeof(frame_document) - 1 - at - 3));
    CHECK(litryn_editor_session_history(s).steps == 1 && !litryn_editor_session_trusted(s));
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed);
    c.frame_lengths[LITRYN_PUBLISHING_WIDTH].absolute.numerator = 5;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
    c.sequence = 2;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
          r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
    c.sequence = 3;
    c.revision = 2;
    c.frame_lengths[LITRYN_PUBLISHING_WIDTH].absolute.numerator = 4;
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          !r.update.committed && litryn_editor_session_history(s).steps == 1);
    c = (litryn_editor_command){.sequence = 4, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && bytes_are(s, frame_document));
    c = (litryn_editor_command){.sequence = 5, .revision = 3, .kind = LITRYN_EDITOR_REDO};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
          r.update.committed && r.update.revision == 4);
    CHECK(litryn_editor_session_history(s).steps == 1 &&
          litryn_editor_session_history(s).cursor == 1);
    CHECK(litryn_editor_session_projection(s).revision == 4);
    c = (litryn_editor_command){.sequence = 6, .revision = 4, .kind = LITRYN_EDITOR_TRUST};
    CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK);
    litryn_live_report report;
    /* Its Lua fails now that it may run: a problem of its own, and no edit's. */
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    CHECK(litryn_editor_session_state(s).revision == 4 &&
          litryn_editor_session_history(s).steps == 1);
    litryn_editor_session_destroy(s);
    CHECK(!memory.live_count && !memory.metadata_error);
    return true;
}

/* A frame's columns and `column-balance` (LANGUAGE §5) as one checked edit each: on writes
 * `column-balance:true` after the subject, as a new option goes (with a new column count in one
 * insertion), off removes it with its comma, a written
 * false becomes true; an equal request changes nothing, a changed payload under the same sequence
 * is refused, and Undo restores the exact bytes. */
static bool frame_column_balance(void)
{
    static const struct
    {
        const char *before, *after;
        unsigned columns;
        bool balance;
    } cases[] = {
        {"\\frame(f,x:1in,y:1in,width:3in,height:8in,columns:2)",
         "\\frame(f,column-balance:true,x:1in,y:1in,width:3in,height:8in,columns:2)", 2, true},
        {"\\frame(f,x:1in,y:1in,width:3in,height:8in,columns:2,column-balance:true)",
         "\\frame(f,x:1in,y:1in,width:3in,height:8in,columns:2)", 2, false},
        {"\\frame(f,x:1in,y:1in,width:3in,height:8in,column-balance: false,columns:2)",
         "\\frame(f,x:1in,y:1in,width:3in,height:8in,column-balance: true,columns:3)", 3, true},
        {"\\frame(f,x:1in,y:1in,width:3in,height:8in)",
         "\\frame(f,columns:2,column-balance:true,x:1in,y:1in,width:3in,height:8in)", 2, true},
        {"\\frame(f,x:1in,y:1in,width:3in,height:8in)",
         "\\frame(f,column-balance:true,x:1in,y:1in,width:3in,height:8in)", 1, true},
    };

    for (size_t k = 0; k < sizeof(cases) / sizeof(*cases); ++k)
    {
        char before[512], after[512];
        const char *page = "\\page(p,width:8in,height:10in,bleed:0in){\n  ";
        const char *tail = "\n}\n\\story(s,through:[f]){Text.}\n";
        snprintf(before, sizeof(before), "%s%s%s", page, cases[k].before, tail);
        snprintf(after, sizeof(after), "%s%s%s", page, cases[k].after, tail);
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      before, strlen(before), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_FRAME_PROPERTIES,
                                   .text = (const unsigned char *)"f",
                                   .length = 1,
                                   .frame_columns = cases[k].columns,
                                   .frame_balance = cases[k].balance};
        litryn_editor_receipt r = {0};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed);
        if (!bytes_are(s, after))
        {
            size_t n;
            const unsigned char *bytes = litryn_editor_session_bytes(s, &n);
            fprintf(stderr, "column balance case %zu: %.*s\n", k, (int)n, bytes);
        }
        CHECK(bytes_are(s, after) && litryn_editor_session_history(s).steps == 1);
        litryn_publishing_report graph = {0};
        CHECK(litryn_editor_session_publishing(s, 2, &graph) == LITRYN_OK &&
              graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK &&
              litryn_publishing_frame_at(v.order, 0).definition->column_balance ==
                  cases[k].balance &&
              litryn_publishing_frame_at(v.order, 0).definition->columns == cases[k].columns);
        litryn_publishing_report_destroy(&graph);
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed);
        c.frame_balance = !c.frame_balance;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
        c = (litryn_editor_command){.sequence = 2,
                                    .revision = 2,
                                    .kind = LITRYN_EDITOR_FRAME_PROPERTIES,
                                    .text = (const unsigned char *)"f",
                                    .length = 1,
                                    .frame_columns = cases[k].columns,
                                    .frame_balance = cases[k].balance};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              !r.update.committed && litryn_editor_session_history(s).steps == 1);
        c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, before));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    return true;
}

static bool frame_allocation_failures(void)
{
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      frame_document, sizeof(frame_document) - 1,
                                                      NULL, 0, NULL, &s) == LITRYN_OK);
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_command c = frame_command();
        c.frame_fields |= 1u << LITRYN_PUBLISHING_X;
        c.frame_lengths[LITRYN_PUBLISHING_X] =
            (litryn_quantity_length){.absolute = {2, 1, false}, .em = {0, 1, false}};
        litryn_editor_receipt r = {0};
        litryn_result status = litryn_editor_session_execute(s, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            CHECK(bytes_are(s, frame_document) && litryn_editor_session_history(s).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed);
        }
        else
        {
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        CHECK(litryn_editor_session_state(s).revision == 2 &&
              litryn_editor_session_history(s).steps == 1);
        c = (litryn_editor_command){.sequence = 3, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              bytes_are(s, frame_document));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("frame geometry: %zu allocation sites, atomic source/history or no effect\n", sites);
    return true;
}

static const char threaded_document[] =
    "\357\273\277-- keep\r\n"
    "\\page(p,width:8in,height:10in,bleed:0in){\r\n"
    "  \\frame(first,\n"
    "-- link\r\n"
    "x:1in,y:1in,width:3in,height:8in,inset:0in,gutter:0in,columns:1)\r\n"
    "  \\frame(last,x:4in,y:1in,width:3in,height:8in,inset:0in,gutter:0in,columns:1)\r\n"
    "}\r\n"
    "\\story(s,through:[first,last]){Exact \\emph{text}.}\r\n"
    "\r\n"
    "\r\n"
    "\\lua{error('no consent')}\r\n";

static bool order_journal(bool pages)
{
    /* Each page declaration moves as a unit, its body and any comment in it with it; the gap
     * stays in place. */
    static const char moved_page[] = "\\page(p,width:8in,height:10in,bleed:0in){\r\n"
                                     "  -- moves with its page\r\n"
                                     "  \\frame(first,x:1in,y:1in,width:3in,height:8in)\r\n"
                                     "  \\frame(last,x:4in,y:1in,width:3in,height:8in)\r\n"
                                     "}";
    static const char added_page[] = "\\page(q,width:7in,height:9in,bleed:0in)";
    static const char gap[] = "\r\n-- fixed gap\r\n";
    char document[2048];
    char page_expected[2048];
    const char *page_start = strstr(threaded_document, "\\page(");
    const char *page_end = strstr(page_start, "}\r\n");
    CHECK(page_end != NULL);
    ++page_end;
    if (pages)
    {
        const int before = (int)(page_start - threaded_document);
        CHECK(snprintf(document, sizeof(document), "%.*s%s%s%s%s", before, threaded_document,
                       moved_page, gap, added_page, page_end) > 0);
        CHECK(snprintf(page_expected, sizeof(page_expected), "%.*s%s%s%s%s", before,
                       threaded_document, added_page, gap, moved_page, page_end) > 0);
    }
    else
    {
        strcpy(document, threaded_document);
    }
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        char first[16] = "last", second[16] = "first";
        const char *const order[] = {first, second};
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_FRAME_THREAD,
                                   .text = "s",
                                   .length = 1,
                                   .frame_order = order,
                                   .frame_count = 2};
        if (pages)
        {
            strcpy(first, "q");
            strcpy(second, "p");
            c.kind = LITRYN_EDITOR_PAGE_ORDER;
            c.text = NULL;
            c.length = 0;
            c.frame_order = NULL;
            c.frame_count = 0;
            c.page_order = order;
            c.page_count = 2;
        }
        const size_t initial = memory.attempts;
        if (failure)
        {
            memory.fail_on_attempt = initial + failure;
        }
        litryn_editor_receipt r = {0};
        litryn_result status = litryn_editor_session_execute(s, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            CHECK(bytes_are(s, document) && litryn_editor_session_history(s).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed);
        }
        else
        {
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        CHECK(litryn_editor_session_state(s).revision == 2 &&
              litryn_editor_session_history(s).steps == 1 && !litryn_editor_session_trusted(s));
        size_t length;
        const unsigned char *bytes = litryn_editor_session_bytes(s, &length);
        char expected[2048];
        /* The story's list, reordered in place. */
        const size_t list = (size_t)(strstr(threaded_document, "[first,last]") - threaded_document);
        strcpy(expected, threaded_document);
        memcpy(expected + list, "[last,first]", 12);
        if (pages)
        {
            strcpy(expected, page_expected);
        }
        CHECK(length == strlen(expected) && !memcmp(bytes, expected, length));
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed);
        /* A name changed under the same sequence is another request. */
        const size_t end = strlen(first);
        strcpy(first + end, "x");
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
        first[end] = 0;
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
        c.sequence = 4;
        c.revision = 2;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              !r.update.committed && litryn_editor_session_history(s).steps == 1);
        strcpy(first, pages ? "p" : "first");
        c.sequence = 5;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_INVALID_ARGUMENT && !r.update.committed &&
              bytes_are(s, expected));
        c = (litryn_editor_command){.sequence = 6, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, document));
        c = (litryn_editor_command){.sequence = 7, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, expected));
        CHECK(litryn_editor_session_history(s).steps == 1 &&
              litryn_editor_session_history(s).cursor == 1 &&
              litryn_editor_session_projection(s).revision == 4);
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("%s order: %zu allocation sites, exact source/history and receipt identity\n",
           pages ? "page" : "frame", sites);
    return true;
}

/* The session's one image as `#N` of its current revision: an image has no id (LANGUAGE §3). */
static bool image_node(litryn_editor_session *s, char key[KEY])
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.result && litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    memset(key, 0, KEY);
    for (size_t i = 0; i < view.node_count && !key[0]; ++i)
    {
        if (view.nodes[i].kind == LITRYN_PUBLISHING_NODE_IMAGE)
        {
            snprintf(key, KEY, "#%zu", i);
        }
    }
    litryn_publishing_report_destroy(&graph);
    return key[0] != 0;
}

/* Fit once, crop and fit reach the image's group through the image command: one Undo step each,
 * a refusal stated as a tree refusal, and the window, fit and content-align part of the receipt. */
static bool image_group_commands(void)
{
#if LITRYN_NATIVE_RASTER
    static const char document[] =
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  \\image(\"images/27f45f710ae1d156.png\",x:1in,y:1in,width:4in)\n"
        "}\n";
    static const char cropped[] =
        "\\page(p,width:8in,height:10in,bleed:0in){\n"
        "  \\group(x:2in,y:1.5in,width:2in,height:1in,clip:bounds){\n"
        "    \\image(\"images/27f45f710ae1d156.png\",x:-1in,y:-0.5in,width:4in)\n"
        "  }\n"
        "}\n";
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session = NULL;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 782, &policy, document,
                                                  strlen(document), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(session, "images/27f45f710ae1d156.png",
                                               test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    char image_key[KEY];
    litryn_publishing_image image = {.id = image_key, .page_id = ""};
    CHECK(image_node(session, image_key));
    for (size_t i = 0; i < 4; ++i)
    {
        image.lengths[i] = zero;
    }
    /* Nothing fits it: Fit once refuses with its reason, and nothing changes. */
    litryn_editor_command command = {.sequence = 1,
                                     .revision = 1,
                                     .compact_source = true,
                                     .kind = LITRYN_EDITOR_IMAGE,
                                     .image = &image,
                                     .image_operation = LITRYN_PUBLISHING_IMAGE_FIT_ONCE};
    for (size_t i = 0; i < 4; ++i)
    {
        command.image_window[i] = zero;
    }
    litryn_editor_receipt receipt;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_ERROR_INVALID_ARGUMENT &&
          receipt.tree_refusal == LITRYN_PUBLISHING_TREE_NO_FIT && !receipt.update.committed &&
          bytes_are(session, document));
    /* A crop wraps it: the window and the image's place, in its page's coordinates. */
    const litryn_u64 window[4][2] = {{2, 1}, {3, 2}, {2, 1}, {1, 1}};
    for (size_t i = 0; i < 4; ++i)
    {
        command.image_window[i] = (litryn_quantity_length){
            .absolute = {window[i][0], window[i][1], false}, .em = {0, 1, false}};
    }
    image.lengths[0] = image.lengths[1] =
        (litryn_quantity_length){.absolute = {1, 1, false}, .em = {0, 1, false}};
    image.lengths[2] = (litryn_quantity_length){.absolute = {4, 1, false}, .em = {0, 1, false}};
    command.sequence = 2;
    command.image_operation = LITRYN_PUBLISHING_IMAGE_CROP;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed && bytes_are(session, cropped) &&
          litryn_editor_session_history(session).steps == 1);
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.replayed);
    /* The window is the request's: another one under the same sequence is another request. */
    command.image_window[2].absolute.numerator = 3;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
          LITRYN_ERROR_REVISION_MISMATCH);
    /* Fit, on the image's own group now: its fit and content-align, one more step. The image
     * is the group's child, a node later. */
    CHECK(image_node(session, image_key));
    for (size_t i = 0; i < 4; ++i)
    {
        command.image_window[i] = zero;
        image.lengths[i] = zero;
    }
    command.sequence = 3;
    command.revision = 2;
    command.image_operation = LITRYN_PUBLISHING_IMAGE_FIT;
    command.image_fit = LITRYN_PUBLISHING_FIT_COVER;
    command.image_align = 0;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed &&
          litryn_editor_session_history(session).steps == 2);
    size_t length = 0;
    const unsigned char *bytes = litryn_editor_session_bytes(session, &length);
    char text[1024];
    CHECK(length < sizeof(text));
    memcpy(text, bytes, length);
    text[length] = 0;
    CHECK(session_holds(session, "fit:cover,content-align:top-left,x:2in"));
    /* The same fit again is no edit: accepted, nothing committed, no step. */
    command.sequence = 4;
    command.revision = 3;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && !receipt.update.committed &&
          litryn_editor_session_history(session).steps == 2 &&
          litryn_editor_session_state(session).revision == 3);
    /* And Fit once writes that fit back as the image's own placement. */
    command.sequence = 5;
    command.revision = 3;
    command.image_operation = LITRYN_PUBLISHING_IMAGE_FIT_ONCE;
    command.image_fit = LITRYN_PUBLISHING_FIT_NONE;
    command.image_align = 0;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    bytes = litryn_editor_session_bytes(session, &length);
    CHECK(length < sizeof(text));
    memcpy(text, bytes, length);
    text[length] = 0;
    CHECK(!strstr(text, "fit:") && !strstr(text, "content-align") &&
          session_holds(session, "\\image(\"images/27f45f710ae1d156.png\",x:0in,y:0in,width:2in)"));
    /* None, with nothing fitting it any more, changes nothing either. */
    command.sequence = 6;
    command.revision = 4;
    command.image_operation = LITRYN_PUBLISHING_IMAGE_FIT;
    command.image_fit = LITRYN_PUBLISHING_FIT_NONE;
    CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && !receipt.update.committed &&
          litryn_editor_session_history(session).steps == 3 &&
          litryn_editor_session_state(session).revision == 4);
    litryn_editor_session_destroy(session);
    puts("PASS image group commands: refusal reasons, one Undo step each, exact receipts");
#endif
    return true;
}

/* x and y default to 0 (LANGUAGE §12): the canvas's and the inspector's updates
 * of a frame, a rectangle and an image that state neither write the axis they change and leave an
 * unchanged one unstated, each one committed step. */
static bool unstated_positions_update(void)
{
    static const char document[] = "\\page(p,width:8in,height:10in,bleed:0in){\n"
                                   "  \\rectangle(width:2in,height:3in,fill:(r:1,g:2,b:3))\n"
                                   "  \\image(\"images/27f45f710ae1d156.png\",width:2in)\n"
                                   "  \\frame(f,width:3in,height:2in)\n"
                                   "}\n"
                                   "\\story(s,through:[f]){Text}\n";
    litryn_live_policy policy = session_policy();
    policy.editable = true;
    litryn_editor_session *session = NULL;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 783, &policy, document,
                                                  strlen(document), NULL, 0, NULL,
                                                  &session) == LITRYN_OK);
    CHECK(litryn_editor_session_library_supply(session, "images/27f45f710ae1d156.png",
                                               test_png_bytes,
                                               sizeof(test_png_bytes)) == LITRYN_OK);
    const litryn_quantity_length zero = {.absolute = {0, 1, false}, .em = {0, 1, false}};
    litryn_editor_receipt receipt;
    /* The frame moved right by its X field alone, typed in inches. */
    litryn_editor_command frame = {
        .kind = LITRYN_EDITOR_FRAME_GEOMETRY,
        .sequence = 1,
        .revision = 1,
        .compact_source = true,
        .text = "f",
        .length = 1,
        .frame_fields = 1u << LITRYN_PUBLISHING_X | LITRYN_PUBLISHING_UNIT_IN << 16,
        .frame_lengths = {
            [LITRYN_PUBLISHING_X] = {.absolute = {1, 1, false}, .em = {0, 1, false}}}};
    CHECK(litryn_editor_session_execute(session, &frame, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(strstr((const char *)litryn_editor_session_bytes(session, &(size_t){0}),
                 "\\frame(f,x:1in,width:3in,height:2in)"));
    /* The rectangle dragged down: y written first, as a shape's new geometry is, x left 0. */
    litryn_publishing_graphic g = {
        .id = "#0", .page_id = "p", .kind = LITRYN_PUBLISHING_RECTANGLE, .rgb = {1, 2, 3}};
    for (size_t j = 0; j < 5; ++j)
    {
        g.lengths[j] = zero;
    }
    g.lengths[1].absolute.numerator = 2;
    g.lengths[2].absolute.numerator = 2;
    g.lengths[3].absolute.numerator = 3;
    litryn_editor_command graphic = {.sequence = 2,
                                     .revision = 2,
                                     .compact_source = true,
                                     .kind = LITRYN_EDITOR_GRAPHIC,
                                     .graphic = &g,
                                     .graphic_operation = LITRYN_PUBLISHING_GRAPHIC_UPDATE};
    CHECK(litryn_editor_session_execute(session, &graphic, &receipt) == LITRYN_OK &&
          receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(strstr((const char *)litryn_editor_session_bytes(session, &(size_t){0}),
                 "\\rectangle(y:2in,width:2in,height:3in,"));
    /* The image moved right, its width kept: x written after its file, y left unstated. */
    litryn_publishing_image image = {
        .id = "#1", .page_id = "p", .specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET};
    memcpy(image.digest, test_png_digest, sizeof(image.digest));
    for (size_t i = 0; i < 4; ++i)
    {
        image.lengths[i] = zero;
    }
    image.lengths[0].absolute.numerator = 3;
    image.lengths[2].absolute.numerator = 2;
    litryn_editor_command placed = {.sequence = 3,
                                    .revision = 3,
                                    .compact_source = true,
                                    .kind = LITRYN_EDITOR_IMAGE,
                                    .image = &image,
                                    .image_operation = LITRYN_PUBLISHING_IMAGE_UPDATE};
    CHECK(litryn_editor_session_execute(session, &placed, &receipt) == LITRYN_OK);
#if LITRYN_NATIVE_RASTER
    CHECK(receipt.status == LITRYN_OK && receipt.update.committed);
    CHECK(strstr((const char *)litryn_editor_session_bytes(session, &(size_t){0}),
                 "\\image(\"images/27f45f710ae1d156.png\",x:3in,"));
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
#endif
    CHECK(litryn_editor_session_history(session).steps == (LITRYN_NATIVE_RASTER ? 3u : 2u));
    litryn_editor_session_destroy(session);
    puts("PASS unstated x and y: frame, shape and image updates write what they change");
    return true;
}

static bool image_journal(void)
{
    const char prefix[] = "\357\273\277-- exact\r\n"
                          "\\style(basic,align:start)\n"
                          "\\document(style:basic)\r\n"
                          "\\page(p,width:8in,height:10in,bleed:0in){\r\n"
                          "  \\frame(text,x:1in,y:1in,width:3in,height:2in)\r\n";
    const char suffix[] = "}\r\n"
                          "\\story(story,through:[text]){\\block(composer:line){Image story}}";
    /* Creation places the image last in its page's body, naming the path the editor gives the
     * bytes it acquired; an update keeps that file. */
#define ACQUIRED_PNG "images/27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019.png"
    const char record[] = "  \\image(\"images/boat.png\",x:1in,y:1in,"
                          "width:2in)\r\n";
    /* Created in points; an update keeps the unit of the length it replaces. */
    const char created[] = "  \\image(\"" ACQUIRED_PNG "\",x:72pt,y:72pt,"
                           "width:144pt)\r\n";
    const char changed[] = "  \\image(\"images/boat.png\",x:4in,y:1in,"
                           "width:2in)\r\n";
    for (unsigned operation = 0; operation < (LITRYN_NATIVE_RASTER ? 2u : 1u); ++operation)
    {
        char document[2048], expected[2048];
        CHECK(snprintf(document, sizeof(document), "%s%s%s\r\n", prefix, operation ? record : "",
                       suffix) > 0);
        CHECK(snprintf(expected, sizeof(expected), "%s%s%s\r\n", prefix,
                       operation == 0 ? created : changed, suffix) > 0);
        size_t sites = 0;
        for (size_t failure = 0; failure <= sites; ++failure)
        {
            test_allocator_state memory = {0};
            litryn_live_policy policy = session_policy();
            policy.editable = true;
            litryn_editor_session *session = NULL;
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 781,
                                                          &policy, document, strlen(document), NULL,
                                                          0, NULL, &session) == LITRYN_OK);
            /* An update's document already holds the file its image names. */
            CHECK(!operation ||
                  litryn_editor_session_library_supply(session, "images/boat.png", test_png_bytes,
                                                       sizeof(test_png_bytes)) == LITRYN_OK);
            /* An image has no id: a new one is asked for with none, and the written one is node
             * 1, after the frame. */
            litryn_publishing_image image = {.page_id = "p",
                                             .specified = LITRYN_PUBLISHING_IMAGE_WIDTH_SET};
            image.id = operation ? "#1" : "";
            memcpy(image.digest, test_png_digest, sizeof(image.digest));
            for (size_t i = 0; i < 4; ++i)
                image.lengths[i] = (litryn_quantity_length){.absolute = {i < 2 ? 1u : 2u, 1, false},
                                                            .em = {0, 1, false}};
            litryn_editor_receipt receipt;
            if (operation)
            {
                const litryn_editor_command acquire = {.sequence = 1,
                                                       .revision = 1,
                                                       .compact_source = true,
                                                       .kind = LITRYN_EDITOR_IMAGE,
                                                       .image = &image,
                                                       .image_operation =
                                                           LITRYN_PUBLISHING_IMAGE_UPDATE,
                                                       .text = test_png_bytes,
                                                       .length = sizeof(test_png_bytes)};
                CHECK(litryn_editor_session_execute(session, &acquire, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && !receipt.update.committed &&
                      !litryn_editor_session_history(session).steps &&
                      bytes_are(session, document));
                const size_t retained = litryn_editor_session_state(session).live_bytes;
                CHECK(litryn_editor_session_execute(session, &acquire, &receipt) == LITRYN_OK &&
                      receipt.replayed && !receipt.update.committed &&
                      litryn_editor_session_state(session).revision == 1 &&
                      litryn_editor_session_state(session).live_bytes == retained &&
                      !litryn_editor_session_history(session).steps);
            }
            if (operation == 1)
                image.lengths[0].absolute.numerator = 4;
            litryn_editor_command command = {.sequence = 2,
                                             .revision = 1,
                                             .compact_source = true,
                                             .kind = LITRYN_EDITOR_IMAGE,
                                             .image = &image,
                                             .image_operation =
                                                 (litryn_publishing_image_operation)operation,
                                             .text = operation ? NULL : test_png_bytes,
                                             .length = operation ? 0 : sizeof(test_png_bytes)};
            const size_t before = memory.attempts;
            memory.fail_on_attempt = failure ? before + failure : 0;
            const litryn_result status = litryn_editor_session_execute(session, &command, &receipt);
#if !LITRYN_NATIVE_RASTER
            CHECK(status == LITRYN_OK && receipt.status == LITRYN_ERROR_INVALID_ARGUMENT &&
                  !receipt.update.committed && bytes_are(session, document) &&
                  !litryn_editor_session_history(session).steps);
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            (void)before;
#else
            if (!failure)
            {
                sites = memory.attempts - before;
                CHECK(status == LITRYN_OK && receipt.status == LITRYN_OK &&
                      receipt.update.committed);
            }
            memory.fail_on_attempt = 0;
            if (litryn_editor_session_state(session).revision == 1)
            {
                CHECK(bytes_are(session, document) &&
                      !litryn_editor_session_history(session).steps);
                command.sequence = 3;
                CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && receipt.update.committed);
            }
            else
                CHECK(status == LITRYN_OK && receipt.status == LITRYN_OK &&
                      receipt.update.committed);
            CHECK(bytes_are(session, expected) &&
                  litryn_editor_session_history(session).steps == 1 &&
                  litryn_editor_session_state(session).revision == 2 &&
                  !litryn_editor_session_trusted(session));
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.replayed);
            const char *const asked = image.id;
            image.id = "#999";
            CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            image.id = asked;
            image.digest[0] ^= 1;
            CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
                  LITRYN_ERROR_REVISION_MISMATCH);
            image.digest[0] ^= 1;
            if (!operation)
            {
                unsigned char different[sizeof(test_png_bytes)];
                memcpy(different, test_png_bytes, sizeof(different));
                different[sizeof(different) - 1] ^= 1;
                command.text = different;
                CHECK(litryn_editor_session_execute(session, &command, &receipt) ==
                      LITRYN_ERROR_REVISION_MISMATCH);
                command.text = test_png_bytes;
            }
            command.sequence = 4;
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_ERROR_REVISION_MISMATCH && !receipt.update.committed);
            if (operation == 1)
            {
                command.sequence = 5;
                command.revision = 2;
                CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK && !receipt.update.committed &&
                      bytes_are(session, expected));
            }
            command =
                (litryn_editor_command){.sequence = 6, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && bytes_are(session, document));
            command =
                (litryn_editor_command){.sequence = 7, .revision = 3, .kind = LITRYN_EDITOR_REDO};
            CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK && bytes_are(session, expected) &&
                  litryn_editor_session_history(session).steps == 1 &&
                  litryn_editor_session_history(session).cursor == 1);
            if (!failure)
            {
                /* Successful rendering after real shared-journal traversal needs
                 * the resource bank, native scene and explicit trust together. */
                command = (litryn_editor_command){
                    .sequence = 8, .revision = 4, .kind = LITRYN_EDITOR_TRUST};
                CHECK(litryn_editor_session_execute(session, &command, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
                litryn_live_report report;
                CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY &&
                      report.revision == 4);
                /* Exact source and the acquired file, at the path the source names, into a fresh
                 * editor owner. No history, execution consent or old publication is imported. */
                CHECK(litryn_editor_session_resource_count(session) == 1);
                litryn_vector held = {0};
                litryn_live_resource file = {0};
                CHECK(litryn_editor_session_library_get(session, 0, &held, &file) == LITRYN_OK &&
                      file.length == sizeof(test_png_bytes) &&
                      !memcmp(file.bytes, test_png_bytes, file.length));
                litryn_editor_session *reopened = NULL;
                CHECK(litryn_editor_session_create_with_files(
                          litryn_allocator_system(), 782, &policy, expected, strlen(expected), NULL,
                          0, NULL, &reopened) == LITRYN_OK);
                CHECK(litryn_editor_session_library_supply(
                          reopened, operation ? "images/boat.png" : ACQUIRED_PNG, file.bytes,
                          file.length) == LITRYN_OK);
#undef ACQUIRED_PNG
                litryn_vector_destroy(&held);
                CHECK(bytes_are(reopened, expected) && !litryn_editor_session_trusted(reopened) &&
                      !litryn_editor_session_history(reopened).steps &&
                      litryn_editor_session_state(reopened).revision == 1 &&
                      !litryn_editor_session_state(reopened).publications);
                /* Reopen imports no trust; this source holds nothing to execute. */
                CHECK(litryn_editor_session_prepare(reopened, &report) == LITRYN_OK);
                command = (litryn_editor_command){
                    .sequence = 1, .revision = 1, .kind = LITRYN_EDITOR_TRUST};
                CHECK(litryn_editor_session_execute(reopened, &command, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK);
                CHECK(litryn_editor_session_prepare(reopened, &report) == LITRYN_OK &&
                      report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
                CHECK(!litryn_editor_session_history(reopened).steps &&
                      bytes_are(reopened, expected));
                litryn_editor_session_destroy(reopened);
            }
#endif
            litryn_editor_session_destroy(session);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
        printf(
            "image journal %u: %zu allocation sites, exact source/replay/history; PNG enabled=%u\n",
            operation, sites, LITRYN_NATIVE_RASTER);
    }
    return true;
}

static bool graphic_journal(unsigned operation)
{
    const char prefix[] = "\xef\xbb\xbf-- exact\r\n\\page(p,width:8in,height:10in,bleed:0in)";
    /* A page without a body gains one holding the new declaration; deleting keeps the braces. */
    const char record[] = "{\r\n  \\rectangle(x:1in,y:1in,width:2in,"
                          "height:3in,fill:(r:1,g:2,b:3))\r\n}";
    /* Created in points; an update keeps the unit of the length it replaces. */
    const char created[] = "{\r\n  \\rectangle(x:72pt,y:72pt,width:144pt,"
                           "height:216pt)\r\n}";
    const char changed[] = "{\r\n  \\rectangle(x:4in,y:1in,width:2in,"
                           "height:3in,fill:(r:1,g:2,b:3))\r\n}";
    char document[1024], expected[1024];
    CHECK(snprintf(document, sizeof(document), "%s%s\r\n", prefix, operation ? record : "") > 0);
    CHECK(snprintf(expected, sizeof(expected), "%s%s\r\n", prefix,
                   operation == 0 ? created : changed) > 0);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        /* A new rectangle has no id; the one to update is node 0, `#0`. */
        litryn_publishing_graphic g = {
            .id = "", .page_id = "p", .kind = LITRYN_PUBLISHING_RECTANGLE, .rgb = {1, 2, 3}};
        if (operation == 1)
            g.id = "#0";
        else
            memset(g.rgb, 0, sizeof(g.rgb)); /* Drawn unpainted, with its default outline. */
        for (size_t j = 0; j < 5; ++j)
            g.lengths[j] = (litryn_quantity_length){.absolute = {j < 2    ? 1
                                                                 : j == 4 ? 0
                                                                          : j,
                                                                 1, false},
                                                    .em = {0, 1, false}};
        if (operation == 1)
            g.lengths[0].absolute.numerator = 4;
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .compact_source = true,
                                   .kind = LITRYN_EDITOR_GRAPHIC,
                                   .graphic = &g,
                                   .graphic_operation =
                                       (litryn_publishing_graphic_operation)operation};
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_receipt r = {0};
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(session).revision == 1)
        {
            CHECK(bytes_are(session, document) &&
                  litryn_editor_session_history(session).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.update.committed);
        }
        else
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        CHECK(bytes_are(session, expected) && litryn_editor_session_state(session).revision == 2 &&
              litryn_editor_session_history(session).steps == 1 &&
              !litryn_editor_session_trusted(session));
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK && r.replayed);
        ++g.rgb[2];
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
        --g.rgb[2];
        const char *const asked = g.id;
        g.id = "#999";
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
        g.id = asked;
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
        if (operation == 1)
        {
            c.sequence = 4;
            c.revision = 2;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && !r.update.committed && bytes_are(session, expected));
        }
        c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && bytes_are(session, document));
        c = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && bytes_are(session, expected));
        CHECK(litryn_editor_session_history(session).steps == 1 &&
              litryn_editor_session_history(session).cursor == 1);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("graphic journal %u: %zu allocation sites, exact replay/source/history\n", operation,
           sites);
    return true;
}

/* The UTF-16 units of the first `length` bytes of `bytes` as the editor's projection counts them
 * (EDITOR_APP "Source projection"): a CRLF one, a scalar past the BMP two, an initial BOM none. */
static size_t projected_units(const char *bytes, size_t length)
{
    size_t units = 0;
    size_t at = length >= 3 && !memcmp(bytes, "\xef\xbb\xbf", 3) ? 3 : 0;
    while (at < length)
    {
        const unsigned char b = (unsigned char)bytes[at];
        const size_t n = b == '\r' && at + 1 < length && bytes[at + 1] == '\n' ? 2
                         : b < 0x80                                            ? 1
                         : b < 0xe0                                            ? 2
                         : b < 0xf0                                            ? 3
                                                                               : 4;
        units += n == 4 ? 2u : 1u;
        at += n;
    }
    return units;
}

/* A committed command that wrote an object in text names it in its receipt (EDITOR_APP "Objects in
 * text"): one more than where its call, which reads `call` from there, starts in `expected`, the
 * new revision's bytes, counted in UTF-16 units of that revision's projection. With `listed`, the
 * publication then composed from that revision lists exactly one object starting there. */
static bool names_written(litryn_editor_session *s, const litryn_editor_receipt *r,
                          const char *expected, const char *call, bool listed)
{
    const char *const at = strstr(expected, call);
    CHECK(at && r->status == LITRYN_OK && r->update.committed);
    const size_t units = projected_units(expected, (size_t)(at - expected));
    CHECK(r->written_object_start == units + 1);
    if (!listed)
        return true;
    litryn_live_report report;
    CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
          report.phase == LITRYN_LIVE_READY);
    litryn_vector json = {0};
    CHECK(litryn_editor_session_text_objects(s, r->update.revision, 1u << 20, &json) == LITRYN_OK);
    char listing[8192] = {0};
    const bool fits = json.length < sizeof(listing);
    if (fits)
        memcpy(listing, json.data, json.length);
    litryn_vector_destroy(&json);
    CHECK(fits);
    char source[48];
    snprintf(source, sizeof(source), "\"source\":[%zu,", units);
    const char *first = strstr(listing, source);
    CHECK(first && !strstr(first + 1, source));
    return true;
}

/* A shape drawn on a paginate's page is written free in its text (EDITOR_APP "Drawing on a
 * paginate's page"), one Undo step: at the start of the line under its top left, its `x` and `y`
 * from that line's column's left edge and top, to the nearest ruler step; on a line of its own
 * before its paragraph's first line, and in a text holding no line; in the text before any other. A
 * line drawn across, up or left is held at once in a group sized to it (LANGUAGE "Anchored
 * objects", 3310): level and drawn left, up and right, up and left, and straight up with a 2pt
 * stroke, each anchored by its box's top left over the first line, not where it was drawn from. Its
 * receipt names the shape by where its call starts, the same again when its answer is lost. A stale
 * revision refuses, and each allocation failure leaves the source and history as they were.
 */
static bool free_graphic_journal(unsigned operation)
{
    static const char *const documents[] = {
        "\\paginate(text,width:5in,height:4in,margin:1in){First words.\n\nSecond words.}\n",
        "\\paginate(text,width:5in,height:4in,margin:1in){First\\newline()second words.}\n",
        "\\paginate(text,width:5in,height:4in,margin:1in){}\n"};
    /* Both edges take the nearest half millimetre. The straight line keeps its 2pt stroke. */
    static const char *const expected[] = {
        "\\paginate(text,width:5in,height:4in,margin:1in){\n\\rectangle(anchor: free, x: 12.5mm, "
        "y: 0.5mm, width: 25.5mm, height: 12.5mm)\nFirst words.\n\nSecond "
        "words.}\n",
        "\\paginate(text,width:5in,height:4in,margin:1in){First\\newline()\\ellipse(anchor: free, "
        "x: 12.5mm, y: 2.5mm, width: 25.5mm, height: 12.5mm)second words.}\n",
        "\\paginate(text,width:5in,height:4in,margin:1in){\n\\line(anchor: free, x: 25.5mm, y: "
        "25.5mm, "
        "to: (x: 25.5mm, y: 12.5mm))\n}\n",
        "\\paginate(text,width:5in,height:4in,margin:1in){\n"
        "\\group(anchor: free, x: 12.5mm, y: 0mm, width: 25.5mm, height: 1mm)"
        "{\\line(x: 25.5mm, y: 0.5mm, to: (x: -25.5mm, y: 0mm))}\n"
        "First words.\n\nSecond words.}\n",
        "\\paginate(text,width:5in,height:4in,margin:1in){\n"
        "\\group(anchor: free, x: 12.5mm, y: 0.5mm, width: 25.5mm, height: 12.5mm)"
        "{\\line(x: 0mm, y: 12.5mm, to: (x: 25.5mm, y: -12.5mm))}\n"
        "First words.\n\nSecond words.}\n",
        "\\paginate(text,width:5in,height:4in,margin:1in){\n"
        "\\group(anchor: free, x: 12.5mm, y: 0.5mm, width: 25.5mm, height: 12.5mm)"
        "{\\line(x: 25.5mm, y: 12.5mm, to: (x: -25.5mm, y: -12.5mm))}\n"
        "First words.\n\nSecond words.}\n",
        "\\paginate(text,width:5in,height:4in,margin:1in){\n"
        "\\group(anchor: free, x: 12mm, y: 0.5mm, width: 1mm, height: 25.5mm)"
        "{\\line(stroke: (width: 2pt), x: 0.5mm, y: 25.5mm, to: (x: 0mm, y: -25.5mm))}\n"
        "First words.\n\nSecond words.}\n"};
    static const litryn_publishing_graphic_kind kinds[] = {
        LITRYN_PUBLISHING_RECTANGLE, LITRYN_PUBLISHING_ELLIPSE, LITRYN_PUBLISHING_LINE,
        LITRYN_PUBLISHING_LINE,      LITRYN_PUBLISHING_LINE,    LITRYN_PUBLISHING_LINE,
        LITRYN_PUBLISHING_LINE};
    /* The drawn top left: over the first line, over the second, and anywhere on an empty page. */
    static const litryn_u64 at[][4] = {{3, 2, 65, 64}, {3, 2, 83, 64}, {2, 1, 2, 1},
                                       {3, 2, 65, 64}, {3, 2, 65, 64}, {3, 2, 65, 64},
                                       {3, 2, 65, 64}};
    /* Its size, or a line's run from the corner it starts at, across and down; its stroke. */
    static const litryn_quantity_rational sizes[][2] = {
        {{1, 1, false}, {1, 2, false}}, {{1, 1, false}, {1, 2, false}},
        {{1, 1, false}, {1, 2, false}}, {{1, 1, true}, {0, 1, false}},
        {{1, 1, false}, {1, 2, true}},  {{1, 1, true}, {1, 2, true}},
        {{0, 1, false}, {1, 1, true}}};
    const litryn_quantity_rational stroke = {1, operation == 6 ? 36u : 72u, false};
    const char *const document = documents[operation < 3 ? operation : 0];
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        /* The paginate's generated page, by its id. */
        litryn_publishing_report graph = {0};
        litryn_publishing_view view;
        char page[64] = {0};
        CHECK(litryn_editor_session_publishing(session, 1, &graph) == LITRYN_OK &&
              graph.outcome == LITRYN_PUBLISHING_READY &&
              litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.page_count == 1 &&
              litryn_publishing_page_definition_at(view.order, 0)->sequence != SIZE_MAX &&
              strlen(litryn_publishing_page_at(view.order, 0).id) < sizeof(page));
        strcpy(page, litryn_publishing_page_at(view.order, 0).id);
        litryn_publishing_report_destroy(&graph);
        litryn_publishing_graphic g = {.id = "", .page_id = page, .kind = kinds[operation]};
        g.lengths[0] = (litryn_quantity_length){
            .absolute = {at[operation][0], at[operation][1], false}, .em = {0, 1, false}};
        g.lengths[1] = (litryn_quantity_length){
            .absolute = {at[operation][2], at[operation][3], false}, .em = {0, 1, false}};
        g.lengths[2] =
            (litryn_quantity_length){.absolute = sizes[operation][0], .em = {0, 1, false}};
        g.lengths[3] =
            (litryn_quantity_length){.absolute = sizes[operation][1], .em = {0, 1, false}};
        g.lengths[4] = (litryn_quantity_length){.absolute = stroke, .em = {0, 1, false}};
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_GRAPHIC,
                                   .given = LITRYN_FORM_DRAGGED,
                                   .graphic = &g,
                                   .graphic_operation = LITRYN_PUBLISHING_GRAPHIC_CREATE};
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_receipt r = {0};
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(session).revision == 1)
        {
            CHECK(bytes_are(session, document) &&
                  litryn_editor_session_history(session).steps == 0 && !r.written_object_start);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.update.committed);
        }
        CHECK(bytes_are(session, expected[operation]) &&
              litryn_editor_session_state(session).revision == 2 &&
              litryn_editor_session_history(session).steps == 1);
        static const char *const calls[] = {"\\rectangle(", "\\ellipse(", "\\line(", "\\group("};
        CHECK(names_written(session, &r, expected[operation], calls[operation < 3 ? operation : 3],
                            !failure));
        /* Its answer lost, the drawing asked again names the same shape, writing nothing. */
        const size_t start = r.written_object_start;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && r.replayed && r.update.committed &&
              r.written_object_start == start && bytes_are(session, expected[operation]) &&
              litryn_editor_session_state(session).revision == 2);
        /* At a stale revision it refuses, writing nothing. */
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed &&
              !r.written_object_start);
        c = (litryn_editor_command){.sequence = 4, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && bytes_are(session, document) && !r.written_object_start);
        c = (litryn_editor_command){.sequence = 5, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && bytes_are(session, expected[operation]));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("free graphic journal %u: %zu allocation sites, exact source/history\n", operation,
           sites);
    return true;
}

/* The id of the page a picture is placed on: the first page the document's paginate generated, or
 * `own`, a page of its own. */
static bool placing_page(litryn_editor_session *s, const char *own, char page[KEY])
{
    litryn_publishing_report graph = {0};
    litryn_publishing_view view;
    CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision, &graph) ==
              LITRYN_OK &&
          graph.outcome == LITRYN_PUBLISHING_READY &&
          litryn_publishing_get(graph.result, &view) == LITRYN_OK);
    memset(page, 0, KEY);
    for (size_t i = 0; i < view.page_count && !page[0]; ++i)
    {
        const char *const id = litryn_publishing_page_at(view.order, i).id;
        const bool generated =
            litryn_publishing_page_definition_at(view.order, i)->sequence != SIZE_MAX;
        if ((own ? !strcmp(id, own) : generated) && strlen(id) < KEY)
            strcpy(page, id);
    }
    litryn_publishing_report_destroy(&graph);
    return page[0] != 0;
}

/* A text and where a shape drawn over one of its lines goes in it (EDITING "Written source"): `!`
 * stands in `body` before the line drawn over, `@` in `written` for the shape's call. */
typedef struct drawn_over
{
    const char *body, *written;
} drawn_over;

/* `text` with `with` in place of its first `mark`, into `out`; the mark's place. */
static size_t marked(char *out, size_t capacity, const char *text, char mark, const char *with)
{
    const char *const at = strchr(text, mark);
    const size_t before = at ? (size_t)(at - text) : strlen(text);
    snprintf(out, capacity, "%.*s%s%s", (int)before, text, with, at ? at + 1 : "");
    return before;
}

/* `text` with `shape` for each `@`. */
static void with_shapes(char *out, size_t capacity, const char *text, const char *shape)
{
    size_t used = 0;
    for (; *text && used < capacity; ++text)
        used += (size_t)(*text == '@' ? snprintf(out + used, capacity - used, "%s", shape)
                                      : snprintf(out + used, capacity - used, "%c", *text));
}

/* Where each caret of the text stands, in the order of its places; how many there are. */
static size_t caret_places(litryn_editor_session *s, litryn_native_edit_stop *out, size_t room)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    if (litryn_editor_session_snapshot(s, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK)
        return SIZE_MAX;
    size_t count = 0;
    for (size_t i = 0; i < geometry.count * 2 && count < room; ++i)
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &out[count]) ==
            LITRYN_OK)
            ++count;
    return count;
}

/* A shape drawn over a line stands in the text where a person would write it: on a line of its own
 * before the paragraph the line opens, and in the text before any other line, or in a place that
 * holds no line of its own. No caret of the text moves, there is no new problem, and one Undo
 * restores the bytes. */
static bool drawn_over_text(void)
{
#define DRAWN_HEAD "\\paginate(text,columns:2,width:5in,height:6in,margin:0.8in){"
    static const drawn_over rows[] = {
        {"!First words.\n\nSecond words.", "\n@\nFirst words.\n\nSecond words."},
        {"First words.\n\n!Second words.", "First words.\n\n@\nSecond words."},
        {"\n!First words.\n", "\n@\nFirst words.\n"},
        {"\n  !First words.\n", "\n  @\n  First words.\n"},
        {"First\\newline()!second words.", "First\\newline()@second words."},
        {"First words.\r\n\r\n!Second words.", "First words.\r\n\r\n@\r\nSecond words."},
        {"\\strong{!Bold} words.", "\n@\n\\strong{Bold} words."},
        {"\\link(\"https://example.org\"){\\emph{!Here}} it is.",
         "\n@\n\\link(\"https://example.org\"){\\emph{Here}} it is."},
        {"\\heading{!Title}\n\nWords.", "\n@\n\\heading{Title}\n\nWords."},
        {"Words.\n\n\\heading{!Title}\n\nMore.", "Words.\n\n@\n\\heading{Title}\n\nMore."},
        {"\\heading{Title\\newline()!again}\n\nWords.",
         "\\heading{Title\\newline()@again}\n\nWords."},
        {"\\title{!Name}\n\nWords.", "\n@\n\\title{Name}\n\nWords."},
        {"\\quote{!Said.}\n\nWords.", "\n@\n\\quote{Said.}\n\nWords."},
        {"\\block(align: center){!Words.}", "\n@\n\\block(align: center){Words.}"},
        {"\\block(align: center){One.\n\n!Two.}", "\\block(align: center){One.\n\n@\nTwo.}"},
        {"\\block{\n  \\block(align: center){!Words.}\n}",
         "\n@\n\\block{\n  \\block(align: center){Words.}\n}"},
        {"\\list{\n  \\item{!One}\n  \\item{Two}\n}", "\\list{\n  \\item{@One}\n  \\item{Two}\n}"},
        {"\\list{\n  \\item{One}\n  \\item{\n    !Two\n  }\n}",
         "\\list{\n  \\item{One}\n  \\item{\n    @\n    Two\n  }\n}"},
        {"\\table{\n  \\row{!One | Two}\n}", "\\table{\n  \\row{@One | Two}\n}"},
        {"\\table{\n  \\row{\\cell{!One} | Two}\n}", "\\table{\n  \\row{\\cell{@One} | Two}\n}"},
        {"\\figure(numbering: none){\\rectangle(width: 1in, height: "
         "0.5in)\\caption{!Words}}\n\nMore.",
         "\\figure(numbering: none){\\rectangle(width: 1in, height: "
         "0.5in)\\caption{@Words}}\n\nMore."},
        {"\\verbatim{one\ntwo}\n\n!Words.", "\\verbatim{one\ntwo}\n\n@\nWords."},
        {"\\blankline\n\n!Words.", "\\blankline\n\n@\nWords."},
        {"One.\n\n\\block(span: all){!Across.}\n\nMore.",
         "One.\n\n@\n\\block(span: all){Across.}\n\nMore."},
        {"\\block(span: all){Across.\n\n!Again.}\n\nMore.",
         "\\block(span: all){Across.\n\n@\nAgain.}\n\nMore."},
        {"\\block(break-before: column){One.\n\n!Two.}",
         "\\block(break-before: column){One.\n\n@\nTwo.}"},
    };
    size_t wrong = 0;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        char body[512];
        char document[768];
        const size_t at = marked(body, sizeof(body), rows[row].body, '!', "");
        snprintf(document, sizeof(document), DRAWN_HEAD "%s}\n", body);
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 93, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_problem problem;
        const size_t problems = litryn_editor_session_problems_from(s, 0, &problem, 1);
        /* Half an inch right of the line's start, at its middle. */
        litryn_live_edit_target caret;
        litryn_live_snapshot snap;
        litryn_native_edit_view geometry;
        litryn_native_edit_stop stop = {0};
        if (!byte_stop(s, sizeof(DRAWN_HEAD) - 1 + at, &caret))
        {
            fprintf(stderr, "row %zu: no caret, %zu problems\n%s\n", row, problems, document);
            litryn_editor_session_destroy(s);
            ++wrong;
            continue;
        }
        CHECK(byte_stop(s, sizeof(DRAWN_HEAD) - 1 + at, &caret) &&
              litryn_editor_session_snapshot(s, &snap) == LITRYN_OK &&
              litryn_native_edit_get(snap.interaction, &geometry) == LITRYN_OK &&
              litryn_native_edit_stop_get(snap.interaction, geometry.identity, caret.anchor,
                                          &stop) == LITRYN_OK);
        static litryn_native_edit_stop before[2048];
        static litryn_native_edit_stop after[2048];
        const size_t stops = caret_places(s, before, 2048);
        CHECK(stops && stops < 2048);
        char page[KEY];
        CHECK(placing_page(s, NULL, page));
        litryn_publishing_graphic g = {
            .id = "", .page_id = page, .kind = LITRYN_PUBLISHING_RECTANGLE};
        const litryn_i64 place[2] = {stop.x + LITRYN_LAYOUT_ONE_INCH / 2,
                                     stop.top + (stop.bottom - stop.top) / 2};
        for (size_t k = 0; k < 4; ++k)
        {
            /* To the nearest sixty-fourth of an inch, an inch either way. */
            litryn_quantity_rational q = {
                k < 2 ? (litryn_u64)(place[k] / (LITRYN_LAYOUT_ONE_INCH / 64)) : 64, 64, false};
            for (; !(q.numerator % 2) && q.denominator > 1; q.numerator /= 2)
                q.denominator /= 2;
            g.lengths[k] = (litryn_quantity_length){.absolute = q, .em = {0, 1, false}};
        }
        g.lengths[4] = (litryn_quantity_length){.absolute = {1, 72, false}, .em = {0, 1, false}};
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_GRAPHIC,
                                   .given = LITRYN_FORM_DRAGGED,
                                   .graphic = &g,
                                   .graphic_operation = LITRYN_PUBLISHING_GRAPHIC_CREATE};
        litryn_editor_receipt r = {0};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed);
        size_t length = 0;
        const unsigned char *const bytes = litryn_editor_session_bytes(s, &length);
        char written[1024] = {0};
        CHECK(length < sizeof(written));
        memcpy(written, bytes, length);
        const char *const call = strstr(written, "\\rectangle(anchor: free, x: ");
        const char *const end = call ? strchr(call, ')') : NULL;
        CHECK(end);
        char shape[160];
        char expected[1024];
        char text[768];
        snprintf(shape, sizeof(shape), "%.*s", (int)(end + 1 - call), call);
        marked(text, sizeof(text), rows[row].written, '@', shape);
        snprintf(expected, sizeof(expected), DRAWN_HEAD "%s}\n", text);
        if (strcmp(written, expected))
        {
            fprintf(stderr, "row %zu\n  wrote    %s\n  expected %s\n", row, written, expected);
            ++wrong;
        }
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK);
        if (report.phase != LITRYN_LIVE_READY ||
            litryn_editor_session_problems_from(s, 0, &problem, 1) != problems)
        {
            fprintf(stderr, "row %zu: a problem\n", row);
            ++wrong;
        }
        else
        {
            /* An object in a line of text has carets of its own beside it. */
            const size_t now = caret_places(s, after, 2048);
            size_t kept = 0;
            for (size_t i = 0; i < now && kept < stops; ++i)
                kept += before[kept].page == after[i].page && before[kept].x == after[i].x &&
                        before[kept].top == after[i].top && before[kept].bottom == after[i].bottom;
            if (kept != stops)
            {
                fprintf(stderr, "row %zu: the %zuth of %zu carets moved\n", row, kept, stops);
                ++wrong;
            }
            CHECK(equals_cold(s, &report));
        }
        c = (litryn_editor_command){.sequence = 2, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              bytes_are(s, document));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
#undef DRAWN_HEAD
    CHECK(!wrong);
    printf(
        "PASS a shape drawn over a line goes on a line of its own before the paragraph it opens, "
        "and in the text elsewhere, in %zu texts\n",
        sizeof(rows) / sizeof(*rows));
    return true;
}

/* Keys beside an object standing free, which takes no room: they do in the text what they do
 * without it, and it stays by the text it stands with (EDITING "Objects standing free"). `!` is the
 * caret, `@` the shape's call, and `~` in what the key writes its caret, where the next letter
 * goes; `typed` is what that letter makes of an empty paragraph. */
static bool keys_beside_a_shape(void)
{
#define SHAPED_HEAD "\\paginate(text,width:5in,height:6in,margin:1in){"
#define SHAPED "\\rectangle(anchor: free, x: 36pt, y: 1pt, width: 72pt, height: 36pt)"

    static const struct
    {
        const char *body, *key, *written, *typed;
    } rows[] = {
        /* Typing in its paragraph, and in the one before it. */
        {"\n@\n!First words.", "X", "\n@\nX~First words.", NULL},
        {"\n@\n@\n!First words.", "X", "\n@\n@\nX~First words.", NULL},
        {"\n@\nFirst words!.", "X", "\n@\nFirst wordsX~.", NULL},
        {"One.\n\n@!Two.", "X", "One.\n\n@X~Two.", NULL},
        {"One!.\n\n@\nTwo.", "X", "OneX~.\n\n@\nTwo.", NULL},
        /* A join past it: no space comes between the words, and it stays between them. */
        {"One.\n\n@\n!Two.", "back", "One.~@Two.", NULL},
        {"One.\n\n@!Two.", "back", "One.~@Two.", NULL},
        {"One.!\n\n@\nTwo.", "delete", "One.~@Two.", NULL},
        {"One.\n\n@\n@\n!Two.", "back", "One.~@@Two.", NULL},
        {"One.\r\n\r\n@\r\n!Two.", "back", "One.~@Two.", NULL},
        {"One.\n\n@\n\\heading{!Title}\n\nWords.", "back", "One.~@Title\n\nWords.", NULL},
        {"One.\n\n\\block(align: center){@!Two.}", "back", "One.~@Two.", NULL},
        {"\\block(align: center){One.\n\n@\n!Two.}", "back", "\\block(align: center){One.~@Two.}",
         NULL},
        {"\\block(align: center){\n  One.\n}\n\n@\n!Two.", "back",
         "\\block(align: center){\n  One.~@Two.\n}", NULL},
        /* At the text's first word the key does nothing. */
        {"\n@\n!First words.", "back", "\n@\n~First words.", NULL},
        {"\n@\n\\heading{!Title}\n\nWords.", "back", "\n@\n\\heading{~Title}\n\nWords.", NULL},
        /* In a line the caret passes it by. */
        {"One@!two.", "back", "On~@two.", NULL},
        {"One !@two.", "back", "One~@two.", NULL},
        {"One @!two.", "back", "One~@two.", NULL},
        {"One!@two.", "delete", "One@~wo.", NULL},
        {"\\strong{One!}@two.", "delete", "\\strong{One}@~wo.", NULL},
        {"One@\\strong{!two}", "back", "On~@\\strong{two}", NULL},
        /* Enter at its paragraph's start writes an empty paragraph, which it stays by. */
        {"\n@\n!First words.", "enter", "\n@\n\\blankline\n\n~First words.", NULL},
        {"@!First words.", "enter", "@\\blankline\n\n~First words.", NULL},
        {"One.\n\n@\n\\heading{!Title}", "enter", "One.\n\n@\n\\blankline\n\n\\heading{~Title}",
         NULL},
        {"\\block(align: center){One.\n\n@\n!Two.}", "enter",
         "\\block(align: center){One.\n\n@\n\\blankline\n\n~Two.}", NULL},
        /* In it, and at the end of the paragraph before. */
        {"\n@\nFirst! words.", "enter", "\n@\nFirst\n\n ~words.", NULL},
        {"One!@two.", "enter", "One\n\n@~two.", NULL},
        {"One.!\n\n@\nTwo.", "enter", "One.\n\n\\blankline\n\n@\nTwo.", "One.\n\n~\n\n@\nTwo."},
        /* At its paragraph's end, after it. */
        {"One.!@", "enter", "One.@\n\n\\blankline", "One.@\n\n~"},
        {"\\strong{One!}@\n\nTwo.", "enter", "\\strong{One}@\n\n\\blankline\n\nTwo.",
         "\\strong{One}@\n\n~\n\nTwo."},
        /* The paragraph's last letter leaves its empty line. */
        {"One.\n\n@T!", "back", "One.\n\n@\\blankline", "One.\n\n@~"},
        {"\\block(align: center){@\nT!}", "back", "\\block(align: center){@\n\\blankline}",
         "\\block(align: center){@\n~}"},
        /* An empty one goes with the block it was all of. */
        {"\\block(align: center){@\n!\\blankline}", "back", "@", "@\n~\n"},
        /* An item with it leaves its list, and is split and joined as one without. */
        {"\\list{\n  \\item{@!One}\n}", "back", "@~One", NULL},
        {"\\list{\n  \\item{One}\n  \\item{\n    @\n    !Two\n  }\n}", "back",
         "\\list{\n  \\item{One}\n}\n\n@\n    ~Two", NULL},
        {"\\list{\n  \\item{One}\n}\n\n@\n!Two.", "back", "\\list{\n  \\item{One~@Two.}\n}", NULL},
        {"\\list{\n  \\item{One}\n  \\item{@!\\blankline}\n}", "back",
         "\\list{\n  \\item{One}\n}\n\n@\n\\blankline", "\\list{\n  \\item{One}\n}\n\n@\n~"},
        {"\\list{\n  \\item{One}\n  \\item{@!\\blankline}\n}", "enter",
         "\\list{\n  \\item{One}\n}\n\n@\n\\blankline", "\\list{\n  \\item{One}\n}\n\n@\n~"},
        {"\\list{\n  \\item{@!One}\n}", "enter",
         "\\list{\n  \\item{@\\blankline}\n  \\item{~One}\n}", NULL},
        {"\\list{\n  \\item{One!@}\n  \\item{Two}\n}", "enter",
         "\\list{\n  \\item{One@}\n  \\item{~}\n  \\item{Two}\n}", NULL},
        {"\\list{\n  \\item{\n    @\n    One! two\n  }\n}", "enter",
         "\\list{\n  \\item{\n    @\n    One\n  }\n  \\item{\n     ~two\n  }\n}", NULL},
        {"\\list{\n  \\item{\n    @\n    !Two\n  }\n}", "enter",
         "\\list{\n  \\item{\n    @\n    \\blankline\n  }\n  \\item{\n    ~Two\n  }\n}", NULL},
        {"\\list{\n  \\item{One!}\n  \\item{\n    @\n    Two\n  }\n}", "delete",
         "\\list{\n  \\item{One~@Two}\n}", NULL},
        {"\\table{\n  \\row{@!One | Two}\n}", "back", "\\table{\n  \\row{@~One | Two}\n}", NULL},
    };

    size_t wrong = 0;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        char text[1024];
        char document[1200];
        with_shapes(text, sizeof(text), rows[row].body, SHAPED);
        const char *const caret_mark = strchr(text, '!');
        CHECK(caret_mark);
        const size_t before = (size_t)(caret_mark - text);
        snprintf(document, sizeof(document), SHAPED_HEAD "%.*s%s}\n", (int)before, text,
                 caret_mark + 1);
        /* What the key writes, and what the letter after it does. */
        char expected[2][1200];
        for (size_t k = 0; k < 2; ++k)
        {
            const char *const of = k && rows[row].typed ? rows[row].typed : rows[row].written;
            char shown[1024];
            with_shapes(shown, sizeof(shown), of, SHAPED);
            char *const mark = k ? NULL : strchr(shown, '~');
            if (mark)
                memmove(mark, mark + 1, strlen(mark));
            snprintf(expected[k], sizeof(expected[k]), SHAPED_HEAD "%s}\n", shown);
        }
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 94, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target caret;
        if (!byte_stop(s, sizeof(SHAPED_HEAD) - 1 + before, &caret))
        {
            fprintf(stderr, "row %zu: no caret\n", row);
            litryn_editor_session_destroy(s);
            ++wrong;
            continue;
        }
        litryn_u64 revision = 1;
        for (size_t k = 0; k < 2; ++k)
        {
            const char *const key = k ? "~" : rows[row].key;
            const bool typed = !key[1];
            const litryn_editor_command c = {.sequence = k + 1,
                                             .revision = revision,
                                             .kind = LITRYN_EDITOR_VISUAL_EDIT,
                                             .target = caret,
                                             .action =
                                                 typed           ? LITRYN_LIVE_EDIT_REPLACE_RANGE
                                                 : key[0] == 'e' ? LITRYN_LIVE_EDIT_PARAGRAPH_BREAK
                                                 : key[0] == 'b' ? LITRYN_LIVE_EDIT_DELETE_BACKWARD
                                                                 : LITRYN_LIVE_EDIT_DELETE_FORWARD,
                                             .text = typed ? key : NULL,
                                             .length = typed ? 1 : 0};
            litryn_editor_receipt r = {0};
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK);
            size_t length = 0;
            const unsigned char *const bytes = litryn_editor_session_bytes(s, &length);
            if (r.status != LITRYN_OK || length != strlen(expected[k]) ||
                memcmp(bytes, expected[k], length))
            {
                fprintf(stderr, "row %zu %s: %d\n  wrote    %.*s\n  expected %s\n", row, key,
                        r.status, (int)length, (const char *)bytes, expected[k]);
                ++wrong;
            }
            if (!r.update.committed)
                continue;
            ++revision;
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(s, &report));
            if (!settled_selection(s, &caret))
            {
                fprintf(stderr, "row %zu %s: no caret left\n", row, key);
                ++wrong;
                break;
            }
        }
        /* The key and the letter may be one Undo step. */
        for (bool changed = revision > 1; changed; ++revision)
        {
            const litryn_editor_command c = {
                .sequence = 2 + revision, .revision = revision, .kind = LITRYN_EDITOR_UNDO};
            litryn_editor_receipt r = {0};
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed);
            size_t length = 0;
            const unsigned char *const bytes = litryn_editor_session_bytes(s, &length);
            changed = length != strlen(document) || memcmp(bytes, document, length);
        }
        CHECK(bytes_are(s, document));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
#undef SHAPED
#undef SHAPED_HEAD
    CHECK(!wrong);
    printf("PASS keys beside an object standing free do in the text what they do without it, in "
           "%zu places\n",
           sizeof(rows) / sizeof(*rows));
    return true;
}

/* A picture placed on a paginate's page is written free in its text where a shape drawn there goes
 * (EDITOR_APP "Drawing on a paginate's page"), one Undo step, naming the path the editor gives the
 * bytes it acquires or the file the document already names for them: over the first line of text,
 * in a text holding no line, a second time from the same bytes (one file, acquired once), and from
 * bytes another picture of the document names. Its receipt names it by where its call starts, the
 * same again when its answer is lost. On a page of its own, which no paginate generated, it stands
 * in that page's body as before, its receipt naming nothing. A stale revision refuses, and each
 * allocation failure leaves the source, history and files as they were. */
static bool free_image_journal(unsigned operation)
{
#define FREE_PNG "images/27f45f710ae1d156a4710b694c25f2774f8475b8817d9d690afe2716a81ab019.png"
#define FREE_TEXT "\\paginate(text,width:5in,height:4in,margin:1in){"
#define FREE_WORDS "First words.\n\nSecond words.}\n"
#define FREE_PLACED(file) "\\image(\"" file "\", anchor: free, x: 12.5mm, y: 0.5mm, width: 25.5mm)"
#define FREE_BOAT "\\image(\"images/boat.png\", anchor: free, x: 0pt, y: 0pt)"
    static const char *const documents[] = {
        FREE_TEXT FREE_WORDS, FREE_TEXT "}\n", FREE_TEXT FREE_WORDS, FREE_TEXT FREE_BOAT FREE_WORDS,
        FREE_TEXT FREE_WORDS "\\page(p,width:5in,height:4in){}\n"};
    /* What the placing writes, and the call it starts with there. */
    static const char *const expected[] = {
        FREE_TEXT "\n" FREE_PLACED(FREE_PNG) "\n" FREE_WORDS,
        FREE_TEXT "\n\\image(\"" FREE_PNG "\", anchor: free, x: 25.5mm, y: 25.5mm)\n}\n",
        FREE_TEXT "\n" FREE_PLACED(FREE_PNG) "\n" FREE_PLACED(FREE_PNG) "\n" FREE_WORDS,
        FREE_TEXT FREE_BOAT "\n" FREE_PLACED("images/boat.png") "\n" FREE_WORDS, NULL};
    static const char *const calls[] = {FREE_PLACED(FREE_PNG), "\\image(",
                                        FREE_PLACED(FREE_PNG) "\nFirst",
                                        FREE_PLACED("images/boat.png"), NULL};
    const char *const document = documents[operation];
    /* Its top left over the first line, or anywhere on a page holding none; a width given, or
     * its natural size. */
    const litryn_u64 at[2][2] = {{3, 2}, {65, 64}};
    const bool natural = operation == 1;
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 92, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        CHECK(operation != 3 ||
              litryn_editor_session_library_supply(session, "images/boat.png", test_png_bytes,
                                                   sizeof(test_png_bytes)) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        char page[KEY];
        CHECK(placing_page(session, operation == 4 ? "p" : NULL, page));
        litryn_publishing_image image = {.id = "",
                                         .page_id = page,
                                         .specified =
                                             natural ? 0 : LITRYN_PUBLISHING_IMAGE_WIDTH_SET};
        memcpy(image.digest, test_png_digest, sizeof(image.digest));
        for (size_t i = 0; i < 4; ++i)
            image.lengths[i] =
                (litryn_quantity_length){.absolute = {natural  ? (i < 2 ? 2u : 0u)
                                                      : i < 2  ? at[i][0]
                                                      : i == 2 ? 1u
                                                               : 0u,
                                                      natural || i >= 2 ? 1u : at[i][1], false},
                                         .em = {0, 1, false}};
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_IMAGE,
                                   .given = LITRYN_FORM_DRAGGED,
                                   .image = &image,
                                   .image_operation = LITRYN_PUBLISHING_IMAGE_CREATE,
                                   .text = test_png_bytes,
                                   .length = sizeof(test_png_bytes)};
        litryn_editor_receipt r = {0};
        if (operation == 2)
        {
            /* The same bytes placed once already, at the same place. */
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.update.committed &&
                  bytes_are(session, FREE_TEXT "\n" FREE_PLACED(FREE_PNG) "\n" FREE_WORDS));
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && report.revision == 2);
            c.sequence = 2;
            c.revision = 2;
        }
        const litryn_u64 revision = c.revision;
        size_t length = 0;
        const unsigned char *const held = litryn_editor_session_bytes(session, &length);
        char before[512] = {0};
        CHECK(length < sizeof(before));
        memcpy(before, held, length);
        const litryn_u64 files = litryn_editor_session_files_generation(session);
        const size_t resources = litryn_editor_session_resource_count(session);
        const size_t steps = litryn_editor_session_history(session).steps;
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        r = (litryn_editor_receipt){0};
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
#if !LITRYN_NATIVE_RASTER
        /* Without the raster provider no picture is read, so none is placed. */
        CHECK(status == LITRYN_OK && r.status == LITRYN_ERROR_INVALID_ARGUMENT &&
              !r.update.committed && !r.written_object_start && bytes_are(session, before));
        (void)at;
        (void)files;
        (void)resources;
        (void)steps;
        (void)revision;
        (void)expected;
        (void)calls;
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
        break;
#else
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(session).revision == revision)
        {
            CHECK(bytes_are(session, before) &&
                  litryn_editor_session_files_generation(session) == files &&
                  litryn_editor_session_resource_count(session) == resources &&
                  litryn_editor_session_history(session).steps == steps && !r.written_object_start);
            c.sequence += 10;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.update.committed);
        }
        const unsigned char *const written = litryn_editor_session_bytes(session, &length);
        char placed[1024] = {0};
        CHECK(length < sizeof(placed));
        memcpy(placed, written, length);
        CHECK(litryn_editor_session_state(session).revision == revision + 1 &&
              litryn_editor_session_history(session).steps == steps + 1);
        if (operation == 4)
        {
            /* On a page of its own: in that page's body, not in the text, and named by nothing. */
            const char *const own = strstr(placed, "\\page(p,");
            CHECK(own && strstr(own, "\\image(") && strstr(own, "\"" FREE_PNG "\"") &&
                  !strstr(placed, "anchor: free") && !r.written_object_start);
        }
        else
        {
            CHECK(!strcmp(placed, expected[operation]));
            CHECK(names_written(session, &r, expected[operation], calls[operation], !failure));
        }
        /* The same bytes again, or ones the document names, acquire no file. */
        CHECK((operation == 2 || operation == 3) ==
              (litryn_editor_session_files_generation(session) == files));
        CHECK(litryn_editor_session_resource_count(session) == 1);
        /* Its answer lost, the placing asked again names the same picture, placing nothing. */
        const size_t start = r.written_object_start;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && r.replayed && r.update.committed &&
              r.written_object_start == start && bytes_are(session, placed) &&
              litryn_editor_session_state(session).revision == revision + 1);
        /* At a stale revision it refuses, writing nothing. */
        c.sequence += 1;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed &&
              !r.written_object_start);
        c = (litryn_editor_command){
            .sequence = c.sequence + 1, .revision = revision + 1, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && bytes_are(session, before) && !r.written_object_start);
        c = (litryn_editor_command){
            .sequence = c.sequence + 1, .revision = revision + 2, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && bytes_are(session, placed));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
#endif
    }
#undef FREE_BOAT
#undef FREE_PLACED
#undef FREE_WORDS
#undef FREE_TEXT
#undef FREE_PNG
    printf("free image journal %u: %zu allocation sites, exact source/history\n", operation, sites);
    return true;
}

/* A free object's displacement, a FREE_MOVE's first two words. */
static void free_words(unsigned char text[16], int64_t across, int64_t down)
{
    const uint64_t words[2] = {(uint64_t)across, (uint64_t)down};
    for (size_t k = 0; k < 16; ++k)
    {
        text[k] = (unsigned char)(words[k / 8] >> (56 - 8 * (k % 8)));
    }
}

/* A free shape dragged or resized with Select (EDITOR_APP "Objects in text"): found by
 * its story and its index among the story's figures, its x and y, or its width and height,
 * displaced, each to the nearest step of the unit it is written in, one Undo step; moved out of
 * its paragraph (into the line above, or the line
 * below), its call goes to that line's start, as one drawn there does, its x and y from there, one
 * Undo step too, but not
 * when it stood nearest that line already; of two spelled alike, in lines
 * of text or written one after another with no text between, the one asked for. The receipt names
 * the object moved by where its call then starts, in UTF-16 units past a CRLF or a scalar beyond
 * the BMP before it, the same again when its answer is lost and the move asked again. Another
 * figure, a stale revision or a size that would vanish refuses, naming none, and each allocation
 * failure leaves the source and history as they were. */
static bool free_move_journal(unsigned operation)
{
#define FREE_SHAPE(x) \
    "\\rectangle(anchor: free, x: " x ", y: 0in, width: 1in, height: 0.5in, fill: (r: 1, g: 2, " \
    "b: 3))"
#define FREE_PAGE "\\paginate(text,width:5in,height:4in,margin:1in){"
#define FREE_ELLIPSE "\\ellipse(anchor: free, x: 2in, y: 0in, width: 1in, height: 1in, fill: red)"
    /* Before the text, a line in two scalars past the BMP and an e acute, ended by a CRLF. */
#define UNITS "-- \xf0\x9d\x94\xb8\xf0\x9d\x94\xb9 \xc3\xa9\r\n"
    /* The anchored-objects example's quay: a can standing free 2mm above its last line's top, or
     * moved to the start of the bollards' second line. */
#define QUAY(moved, can) \
    "\\artwork(can){\\rectangle(width: 3mm, height: 3mm, fill: red)}\n" \
    "\\artwork(mooring){\\ellipse(width: 18mm, height: 18mm, fill: blue)}\n" \
    "\\document(font-size: 10pt, leading: 13pt, space-after: 5pt, size: a5, margin: 18mm)\n" \
    "\\paginate(quay, columns: 2, gutter: 6mm){\n\\heading(level: 2, font-size: 15pt){The " \
    "quay}\n\n" \
    "\\mooring(anchor: top, align: end, wrap: bounds, wrap-gap: 2mm)\n\n" \
    "The quay runs north from the harbour office to the old crane, and the fishing boats lie " \
    "along it\ntwo and three deep in winter. The mooring buoy off its head is written in this " \
    "text, anchored at\nthe top of the column, and it takes no room of its own: these lines keep " \
    "to its left, and the\ntext goes on across the whole column once it has passed below the " \
    "buoy.\n\nThe bollards along the edge are " moved "cast iron, painted black each spring, and " \
    "the ladders between\nthem are numbered from the office end, so a pilot can say where a " \
    "boat should lie by its ladder.\n\n" can "\\post(anchor: free, x: 50mm, y: 6mm)The " \
    "harbourmaster keeps a can and a post standing free by this line.\n}\n"
    static const char *const documents[] = {
        FREE_PAGE FREE_SHAPE("36pt") "First words.\n\nSecond\\newline " FREE_SHAPE(
            "36pt") "words.}\n",
        FREE_PAGE FREE_SHAPE("36pt") "First words.\n\nSecond " FREE_SHAPE("36pt") "words.}\n",
        FREE_PAGE FREE_ELLIPSE FREE_SHAPE("36pt") FREE_SHAPE("36pt") "}\n",
        FREE_PAGE FREE_SHAPE("36pt") "First words.\n\nSecond " FREE_SHAPE("36pt") "words.}\n",
        FREE_PAGE FREE_SHAPE("36pt") "First words.\n\nSecond \\rectangle(anchor: free, x: 36pt, y: "
                                     "-12pt, width: 1in, height: 0.5in, fill: (r: 1, g: 2, b: "
                                     "3))words.}\n",
        FREE_PAGE "First words.\n\n" FREE_SHAPE("36pt") "Second words.}\n",
        QUAY("", "\\group(anchor: free, x: 50mm, y: -2mm){\\can}"),
        FREE_PAGE "First " FREE_SHAPE("36pt") "words.\n\nSecond words.}\n",
        UNITS FREE_PAGE FREE_SHAPE("36pt") "First words.\r\n\r\nSecond " FREE_SHAPE(
            "36pt") "words.}\r\n"};
    static const char *const expected[] = {
        FREE_PAGE FREE_SHAPE("36pt") "First words.\n\nSecond\\newline \\rectangle(anchor: free, "
                                     "x: 54pt, y: -0.13in, width: 1in, height: 0.5in, fill: (r: 1, "
                                     "g: 2, b: 3))words.}\n",
        FREE_PAGE FREE_SHAPE("36pt") "First words.\n\nSecond \\rectangle(anchor: free, x: 36pt, "
                                     "y: 0in, width: 1.25in, height: 0.38in, fill: (r: 1, g: 2, b: "
                                     "3))words.}\n",
        FREE_PAGE FREE_ELLIPSE FREE_SHAPE("36pt") "\\rectangle(anchor: free, x: 54pt, y: -0.13in, "
                                                  "width: 1in, height: 0.5in, fill: (r: 1, g: 2, "
                                                  "b: 3))}\n",
        FREE_PAGE FREE_SHAPE("36pt") "\n\\rectangle(anchor: free, x: 54pt, y: 0.16in, width: 1in, "
                                     "height: 0.5in, fill: (r: 1, g: 2, b: 3))\nFirst "
                                     "words.\n\nSecond words.}\n",
        FREE_PAGE FREE_SHAPE("36pt") "First words.\n\nSecond \\rectangle(anchor: free, x: 54pt, y: "
                                     "-21pt, width: 1in, height: 0.5in, fill: (r: 1, g: 2, b: "
                                     "3))words.}\n",
        FREE_PAGE
        "\n\\rectangle(anchor: free, x: 54pt, y: 0.16in, width: 1in, height: 0.5in, fill: "
        "(r: 1, g: 2, b: 3))\nFirst words.\n\nSecond words.}\n",
        QUAY("\\group(anchor: free, x: 50mm, y: 3.5mm){\\can}", ""),
        FREE_PAGE "First words.\n\n\\rectangle(anchor: free, x: 36pt, y: 0.09in, width: 1in, "
                  "height: 0.5in, fill: (r: 1, g: 2, b: 3))\nSecond words.}\n",
        UNITS FREE_PAGE FREE_SHAPE("36pt") "\r\n\\rectangle(anchor: free, x: 54pt, y: 0.16in, "
                                           "width: 1in, height: 0.5in, fill: (r: 1, g: 2, b: "
                                           "3))\r\nFirst words.\r\n\r\nSecond words.}\r\n"};
#undef QUAY
#undef UNITS
    /* Where the call moved starts as it then reads. */
    static const char *const moved[] = {"\\rectangle(anchor: free, x: 54pt",
                                        "\\rectangle(anchor: free, x: 36pt, y: 0in, width: 1.25in",
                                        "\\rectangle(anchor: free, x: 54pt",
                                        "\\rectangle(anchor: free, x: 54pt",
                                        "\\rectangle(anchor: free, x: 54pt",
                                        "\\rectangle(anchor: free, x: 54pt",
                                        "\\group(anchor: free, x: 50mm",
                                        "\\rectangle(anchor: free, x: 36pt, y: 0.09in",
                                        "\\rectangle(anchor: free, x: 54pt"};
    static const char corner[] = FREE_PAGE FREE_SHAPE(
        "36pt") "First words.\n\nSecond \\rectangle(anchor: free, x: 54pt, y: -0.13in, width: "
                "0.75in, height: 0.63in, fill: (r: 1, g: 2, b: 3))words.}\n";
#undef FREE_ELLIPSE
#undef FREE_PAGE
#undef FREE_SHAPE
    /* The second rectangle: the story's second figure, or its third after the ellipse; the first
     * when it stands alone. */
    const size_t figure = operation == 2 ? 2 : operation == 5 || operation == 7 ? 0 : 1;
    const bool quay = operation == 6;
    const bool down = operation == 7;
    const unsigned resize = operation == 1;
    const char *const document = documents[operation];
    unsigned char text[16 + 4];
    /* A quarter of an inch across and an eighth up. The quay's can is dragged up three quarters of
     * an inch, into the paragraph above; the lone rectangle down three eighths, into the paragraph
     * below. */
    const int64_t eighth = LITRYN_LIVE_STEPS / 8;
    free_words(text, quay || down ? 0 : 2 * eighth,
               quay   ? -6 * eighth
               : down ? 3 * eighth
                      : -eighth);
    memcpy(text + 16, quay ? "quay" : "text", 4);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_receipt r = {0};
        /* No figure after the last. */
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_FREE_MOVE,
                                   .given = LITRYN_FORM_DRAGGED,
                                   .from = figure + 1,
                                   .to = resize ? 10 : 0,
                                   .text = text,
                                   .length = sizeof(text)};
        if (!failure)
        {
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status != LITRYN_OK && !r.update.committed && !r.written_object_start &&
                  bytes_are(session, document));
        }
        c.sequence = 2;
        c.from = figure;
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(session).revision == 1)
        {
            CHECK(bytes_are(session, document) &&
                  litryn_editor_session_history(session).steps == 0 && !r.written_object_start);
            c.sequence = 3;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.update.committed);
        }
        CHECK(bytes_are(session, expected[operation]) &&
              litryn_editor_session_state(session).revision == 2 &&
              litryn_editor_session_history(session).steps == 1);
        CHECK(names_written(session, &r, expected[operation], moved[operation], !failure));
        /* Past the comment's scalars and CRLF its units are not its bytes. */
        CHECK(operation != 8 ||
              r.written_object_start - 1 <
                  (size_t)(strstr(expected[operation], moved[operation]) - expected[operation]));
        /* Its answer lost, the move asked again names the same object, moving nothing. */
        const size_t written = r.written_object_start;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && r.replayed && r.update.committed &&
              r.written_object_start == written && bytes_are(session, expected[operation]) &&
              litryn_editor_session_state(session).revision == 2);
        c.sequence = 4;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed &&
              !r.written_object_start);
        if (resize)
        {
            /* No width left: refused, nothing written. */
            unsigned char shrink[sizeof(text)];
            memcpy(shrink, text, sizeof(text));
            free_words(shrink, -10 * eighth, -eighth); /* Take away the full 1.25 inches. */
            c = (litryn_editor_command){.sequence = 5,
                                        .revision = 2,
                                        .kind = LITRYN_EDITOR_FREE_MOVE,
                                        .given = LITRYN_FORM_DRAGGED,
                                        .from = figure,
                                        .to = 10,
                                        .text = shrink,
                                        .length = sizeof(shrink)};
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status != LITRYN_OK && !r.update.committed && !r.written_object_start &&
                  bytes_are(session, expected[operation]));
        }
        c = (litryn_editor_command){.sequence = 6, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && bytes_are(session, document) && !r.written_object_start);
        if (resize && !failure)
        {
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY);
            /* The opposite corner moves both the origin and dimensions. Replaying a lost
             * answer keeps the one step. A different grip is a different command. */
            c = (litryn_editor_command){.sequence = 7,
                                        .revision = 3,
                                        .kind = LITRYN_EDITOR_FREE_MOVE,
                                        .given = LITRYN_FORM_DRAGGED,
                                        .from = figure,
                                        .to = 5,
                                        .text = text,
                                        .length = sizeof(text)};
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.update.committed && bytes_are(session, corner));
            const char *const cornered =
                "\\rectangle(anchor: free, x: 54pt, y: -0.13in, width: 0.75in";
            CHECK(names_written(session, &r, corner, cornered, false));
            const size_t resized = r.written_object_start;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.replayed && bytes_are(session, corner) &&
                  r.written_object_start == resized &&
                  litryn_editor_session_state(session).revision == 4);
            c.to = 10;
            CHECK(litryn_editor_session_execute(session, &c, &r) ==
                      LITRYN_ERROR_REVISION_MISMATCH &&
                  bytes_are(session, corner));
            c = (litryn_editor_command){.sequence = 8, .revision = 4, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && bytes_are(session, document));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("free move journal %u: %zu allocation sites, exact source/history\n", operation, sites);
    return true;
}

/* The session's source after its first `head` bytes, each `\rectangle(anchor: free, …)` as `@`. */
static void shapes_marked(litryn_editor_session *s, size_t head, char *out, size_t capacity)
{
    static const char call[] = "\\rectangle(anchor: free";
    size_t length = 0;
    const char *const bytes = (const char *)litryn_editor_session_bytes(s, &length);
    size_t used = 0;
    for (size_t i = head; i < length && used + 1 < capacity; ++i)
    {
        const bool shape =
            length - i >= sizeof(call) - 1 && !memcmp(bytes + i, call, sizeof(call) - 1);
        while (shape && i < length && bytes[i] != ')')
            ++i;
        out[used++] = '@';
        if (!shape)
            out[used - 1] = bytes[i];
    }
    out[used] = 0;
}

/* An object standing free on a line of its own takes that line with it (EDITING "Written source"):
 * dragged to another paragraph it stands on a line there, in the text's own form, dragged back the
 * place it left is as it was, and deleted its line goes with it. One Undo step each. */
static bool free_object_lines(void)
{
#define LINES_HEAD "\\paginate(text,width:5in,height:6in,margin:1in){"
#define LINES_SHAPE "\\rectangle(anchor: free, x: 36pt, y: 1pt, width: 72pt, height: 9pt)"

    static const struct
    {
        const char *body, *moved, *back, *deleted;
        unsigned figure;
        int eighths; /* How far down it is dragged. */
    } rows[] = {
        {"\n@\nFirst words.\n\nSecond words.\n", "\nFirst words.\n\n@\nSecond words.\n",
         "\n@\nFirst words.\n\nSecond words.\n", "\nFirst words.\n\nSecond words.\n", 0, 3},
        {"\r\n@\r\nFirst words.\r\n\r\nSecond words.\r\n",
         "\r\nFirst words.\r\n\r\n@\r\nSecond words.\r\n",
         "\r\n@\r\nFirst words.\r\n\r\nSecond words.\r\n",
         "\r\nFirst words.\r\n\r\nSecond words.\r\n", 0, 3},
        {"\nFirst words.\n\n@\nSecond words.\n", "\n@\nFirst words.\n\nSecond words.\n",
         "\nFirst words.\n\n@\nSecond words.\n", "\nFirst words.\n\nSecond words.\n", 0, -3},
        {"@First words.\n\nSecond words.", "First words.\n\n@\nSecond words.",
         "\n@\nFirst words.\n\nSecond words.", "First words.\n\nSecond words.", 0, 3},
        {"\n@\n@\nFirst words.\n\nSecond words.\n", "\n@\nFirst words.\n\n@\nSecond words.\n",
         "\n@\n@\nFirst words.\n\nSecond words.\n", "\n@\nFirst words.\n\nSecond words.\n", 0, 3},
        {"\n@\n@\nFirst words.\n\nSecond words.\n", "\n@\nFirst words.\n\n@\nSecond words.\n",
         "\n@\n@\nFirst words.\n\nSecond words.\n", "\n@\nFirst words.\n\nSecond words.\n", 1, 3},
        {"\n@\n\\heading{Title}\n\nWords.\n", "\n\\heading{Title}\n\n@\nWords.\n",
         "\n@\n\\heading{Title}\n\nWords.\n", "\n\\heading{Title}\n\nWords.\n", 0, 4},
        {"\n\\list{\n  \\item{\n    @\n    One\n  }\n  \\item{\n    Two\n  }\n}\n",
         "\n\\list{\n  \\item{\n    One\n  }\n  \\item{\n    @\n    Two\n  }\n}\n",
         "\n\\list{\n  \\item{\n    @\n    One\n  }\n  \\item{\n    Two\n  }\n}\n",
         "\n\\list{\n  \\item{\n    One\n  }\n  \\item{\n    Two\n  }\n}\n", 0, 2},
        {"\n@\nFirst words.\n\n\\list{\n  \\item{Item}\n}\n",
         "\nFirst words.\n\n\\list{\n  \\item{@Item}\n}\n",
         "\n@\nFirst words.\n\n\\list{\n  \\item{Item}\n}\n",
         "\nFirst words.\n\n\\list{\n  \\item{Item}\n}\n", 0, 3},
    };

    size_t wrong = 0;
    for (size_t row = 0; row < sizeof(rows) / sizeof(*rows); ++row)
    {
        for (unsigned deletes = 0; deletes < 2; ++deletes)
        {
            char body[1024];
            char document[sizeof(body) + sizeof(LINES_HEAD) + 2];
            with_shapes(body, sizeof(body), rows[row].body, LINES_SHAPE);
            snprintf(document, sizeof(document), LINES_HEAD "%s}\n", body);
            test_allocator_state memory = {0};
            litryn_editor_session *s = NULL;
            litryn_live_policy policy = session_policy();
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 95, &policy,
                                                          document, strlen(document), NULL, 0, NULL,
                                                          &s) == LITRYN_OK);
            litryn_u64 revision = 1;
            unsigned figure = rows[row].figure;
            for (unsigned step = 0; step < (deletes ? 1u : 2u); ++step)
            {
                litryn_live_report report;
                CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                      report.phase == LITRYN_LIVE_READY && equals_cold(s, &report));
                unsigned char text[16 + 4];
                free_words(text, 0,
                           rows[row].eighths * (step ? -1 : 1) * (int64_t)(LITRYN_LIVE_STEPS / 8));
                memcpy(text + 16, "text", 4);
                const litryn_editor_command c = {
                    .sequence = step + 1,
                    .revision = revision,
                    .kind = deletes ? LITRYN_EDITOR_TEXT_OBJECT_DELETE : LITRYN_EDITOR_FREE_MOVE,
                    .given = deletes ? LITRYN_FORM_EXACT : LITRYN_FORM_DRAGGED,
                    .target = {.publication = report.publication},
                    .from = figure,
                    .text = deletes ? text + 16 : text,
                    .length = deletes ? 4 : sizeof(text)};
                litryn_editor_receipt r = {0};
                CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK);
                char written[1024];
                char expected[1024];
                shapes_marked(s, sizeof(LINES_HEAD) - 1, written, sizeof(written));
                snprintf(expected, sizeof(expected), "%s}\n",
                         deletes ? rows[row].deleted
                         : step  ? rows[row].back
                                 : rows[row].moved);
                if (r.status != LITRYN_OK || strcmp(written, expected))
                {
                    fprintf(stderr, "row %zu %s: %d\n  wrote    %s\n  expected %s\n", row,
                            deletes ? "deleted"
                            : step  ? "back"
                                    : "moved",
                            r.status, written, expected);
                    ++wrong;
                }
                revision += r.update.committed;
                /* The story's figures are in the order of the text. */
                figure = 0;
                for (const char *c2 = expected; !deletes && *c2; ++c2)
                    figure += *c2 == '@' && strchr(c2 + 1, '@');
            }
            for (litryn_u64 at = revision; at > 1; --at, ++revision)
            {
                const litryn_editor_command c = {
                    .sequence = 2 + revision, .revision = revision, .kind = LITRYN_EDITOR_UNDO};
                litryn_editor_receipt r = {0};
                CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
                      r.status == LITRYN_OK && r.update.committed);
            }
            CHECK(bytes_are(s, document));
            litryn_editor_session_destroy(s);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
    }
#undef LINES_SHAPE
#undef LINES_HEAD
    CHECK(!wrong);
    printf("PASS an object standing free takes its own line with it, moved there and back and "
           "deleted, in %zu texts\n",
           sizeof(rows) / sizeof(*rows));
    return true;
}

/* A free group, artwork use and bare image moved or resized with Select (EDITOR_APP "Objects in
 * text"): its `x` and `y` displaced (an unwritten one from zero), a group's width and height (and
 * `fit: stretch` where it fits nothing, what it holds taking the box, a shape as an image) or an
 * image's or a use's one length (its width when it writes none, an unwritten one from its laid-out
 * box), to the nearest step of its call's unit, points where it writes no length, one Undo step.
 * Each allocation failure leaves the source and history as they were. */
static bool free_object_move_journal(unsigned operation)
{
#define FREE_PAGE "\\paginate(text,width:5in,height:4in,margin:1in){"
#define FREE_GROUP(options) \
    "\\group(anchor: free, " options "){\\rectangle(width: 1in, height: 1in, fill: red)}"
#define FREE_ART "\\artwork(mark){\\rectangle(width: 1in, height: 1in, fill: red)}\n"
#define FREE_IMAGE(options) "\\image(\"images/27f45f710ae1d156.png\", anchor: free, " options ")"
#define FREE_FRAMED(options) \
    "\\group(anchor: free, " options "){\\image(\"images/27f45f710ae1d156.png\")}"
    static const char *const documents[] = {
        FREE_PAGE FREE_GROUP("x: 1in, y: 0in, width: 1in, height: 1in") "Words.}\n",
        FREE_PAGE FREE_GROUP("x: 1in, y: 0in, width: 1in, height: 1in") "Words.}\n",
        FREE_ART FREE_PAGE "\\mark(anchor: free)Words.}\n",
        FREE_ART FREE_PAGE "\\mark(anchor: free)Words.}\n",
        FREE_PAGE FREE_IMAGE("width: 1in") "Words.}\n",
        FREE_PAGE FREE_FRAMED("width: 1in, height: 1in") "Words.}\n",
        FREE_PAGE FREE_FRAMED("width: 1in, height: 1in, fit: contain") "Words.}\n"};
    static const char *const expected[] = {
        FREE_PAGE FREE_GROUP("x: 1.25in, y: -0.13in, width: 1in, height: 1in") "Words.}\n",
        FREE_PAGE FREE_GROUP(
            "x: 1in, y: 0in, width: 1.25in, height: 0.88in, fit: stretch") "Words.}\n",
        FREE_ART FREE_PAGE "\\mark(anchor: free, x: 18pt, y: -9pt)Words.}\n",
        FREE_ART FREE_PAGE "\\mark(anchor: free, width: 90pt)Words.}\n",
        FREE_PAGE FREE_IMAGE("width: 1.25in") "Words.}\n",
        FREE_PAGE FREE_FRAMED("width: 1.25in, height: 0.88in, fit: stretch") "Words.}\n",
        FREE_PAGE FREE_FRAMED("width: 1.25in, height: 0.88in, fit: contain") "Words.}\n"};
#undef FREE_FRAMED
#undef FREE_IMAGE
#undef FREE_ART
#undef FREE_GROUP
#undef FREE_PAGE
#if !LITRYN_NATIVE_RASTER
    if (operation >= 4)
    {
        return true;
    }
#endif
    const unsigned resize = operation == 1 || operation >= 3;
    const char *const document = documents[operation];
    unsigned char text[16 + 4];
    free_words(text, LITRYN_LIVE_STEPS / 4, -LITRYN_LIVE_STEPS / 8);
    memcpy(text + 16, "text", 4);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
#if LITRYN_NATIVE_RASTER
        if (operation >= 4)
        {
            CHECK(litryn_editor_session_library_supply(session, "images/27f45f710ae1d156.png",
                                                       test_png_bytes,
                                                       sizeof(test_png_bytes)) == LITRYN_OK);
        }
#endif
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_FREE_MOVE,
                                   .given = LITRYN_FORM_DRAGGED,
                                   .from = 0,
                                   .to = resize ? 10 : 0,
                                   .text = text,
                                   .length = sizeof(text)};
        litryn_editor_receipt r = {0};
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK &&
                  (expected[operation] ? r.status == LITRYN_OK && r.update.committed
                                       : r.status != LITRYN_OK && !r.update.committed));
        }
        memory.fail_on_attempt = 0;
        if (!expected[operation])
        {
            CHECK(bytes_are(session, document) &&
                  litryn_editor_session_history(session).steps == 0);
        }
        else
        {
            if (litryn_editor_session_state(session).revision == 1)
            {
                CHECK(bytes_are(session, document) &&
                      litryn_editor_session_history(session).steps == 0);
                c.sequence = 2;
                CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                      r.status == LITRYN_OK && r.update.committed);
            }
            CHECK(bytes_are(session, expected[operation]) &&
                  litryn_editor_session_history(session).steps == 1);
            c = (litryn_editor_command){.sequence = 6, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && bytes_are(session, document));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("free object move journal %u: %zu allocation sites, exact source/history\n", operation,
           sites);
    return true;
}

/* Properties' options of an object in text (EDITOR_APP "Objects in text"): each written as
 * spelled, an anchor's change converting what the new anchor reads otherwise (to free: no align or
 * span, and with no x or y given its call carried to the start of the line nearest where it is
 * painted, its x and y from there to the nearest step of its call's unit, so that it stays put;
 * from free: no x or y; inline: no anchor and no wrap; above, top or bottom: a blank line parting
 * it from what stands before and after it, text or another object), a figure's picture taking its
 * own, a group with no box given one length taking both; one Undo step, its receipt naming the
 * object by where its call then starts; a value the language refuses writes nothing and names its
 * problem. Each allocation failure leaves the source and history as they were. */
static bool text_object_set_journal(unsigned operation)
{
#define SET_PAGE "\\paginate(text,width:5in,height:4in,margin:1in){"
#define SET_RED "fill: (r: 200, g: 0, b: 0)"
    static const char *const documents[] = {
        SET_PAGE "\\rectangle(anchor: free, x: 1in, y: 0in, width: 1in, height: 1in, " SET_RED
                 ")Words.}\n",
        SET_PAGE "\\rectangle(anchor: free, x: 1in, y: 0in, width: 1in, height: 1in, " SET_RED
                 ")Words.}\n",
        SET_PAGE "\\rectangle(anchor: above, align: end, width: 1in, height: 1in, " SET_RED
                 ")\n\nWords.}\n",
        SET_PAGE "Words \\rectangle(anchor: free, x: 1in, y: 2pt, wrap: bounds, width: 10pt, "
                 "height: 10pt, " SET_RED ") more.}\n",
        SET_PAGE "\\rectangle(anchor: free, x: 1in, y: 0in, width: 1in, height: 1in, " SET_RED
                 ")Words.}\n",
        SET_PAGE "Words \\rectangle(width: 10pt, height: 10pt, " SET_RED ") more.}\n",
        SET_PAGE "\\ellipse(anchor: free, x: 0in, y: 0in, width: 5pt, height: 5pt)"
                 "\\rectangle(anchor: free, x: 1in, y: 0in, width: 1in, height: 1in, " SET_RED
                 ")Words.}\n",
        SET_PAGE "Words\n\\rectangle(width: 10pt, height: 10pt, " SET_RED ")more.}\n",
        SET_PAGE "Words \\rectangle(width: 10pt, height: 10pt, " SET_RED ") more.}\n",
        SET_PAGE "\\rectangle(anchor: above, align: end, width: 1in, height: 1in, " SET_RED
                 ")\n\nWords.}\n",
        SET_PAGE "Words.\n\n\\figure{\\rectangle(width: 1in, height: 1in, " SET_RED ")}}\n",
        SET_PAGE "\\group(anchor: above){\\rectangle(width: 1in, height: 0.5in, " SET_RED
                 ")}\n\nWords.}\n"};
    /* Which figure of the story each operation names, and the call its receipt names. */
    static const unsigned figures[] = {0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0};
    static const char *const calls[] = {"\\rectangle(", "\\figure(", "\\group("};
    /* The story's id, then each option's name and spelling, NUL after each. */
#define SET_PAYLOAD(bytes) \
    { \
        bytes, sizeof(bytes) \
    }

    static const struct
    {
        const char *bytes;
        size_t length;
    } payloads[] = {SET_PAYLOAD("text\0x\0"
                                "2in\0fill\0(r: 0, g: 0, b: 200)"),
                    SET_PAYLOAD("text\0anchor\0above"),
                    SET_PAYLOAD("text\0anchor\0free\0x\0"
                                "0.5in"),
                    SET_PAYLOAD("text\0anchor\0inline"),
                    SET_PAYLOAD("text\0width\0"
                                "0in"),
                    SET_PAYLOAD("text\0anchor\0above"),
                    SET_PAYLOAD("text\0anchor\0above"),
                    SET_PAYLOAD("text\0anchor\0top"),
                    SET_PAYLOAD("text\0anchor\0free"),
                    SET_PAYLOAD("text\0anchor\0free"),
                    SET_PAYLOAD("text\0anchor\0top\0width\0"
                                "2in"),
                    SET_PAYLOAD("text\0width\0"
                                "2in")};

#undef SET_PAYLOAD
    static const char *const expected[] = {
        SET_PAGE "\\rectangle(anchor: free, x: 2in, y: 0in, width: 1in, height: 1in, fill: (r: 0, "
                 "g: 0, b: 200))Words.}\n",
        SET_PAGE "\\rectangle(anchor: above, width: 1in, height: 1in, " SET_RED ")\n\nWords.}\n",
        SET_PAGE "\\rectangle(anchor: free, width: 1in, height: 1in, " SET_RED
                 ", x: 0.5in)\n\nWords.}\n",
        SET_PAGE "Words \\rectangle(width: 10pt, height: 10pt, " SET_RED ") more.}\n",
        NULL,
        SET_PAGE "Words\n\n\\rectangle(width: 10pt, height: 10pt, " SET_RED
                 ", anchor: above)\n\nmore.}\n",
        SET_PAGE "\\ellipse(anchor: free, x: 0in, y: 0in, width: 5pt, height: 5pt)\n\n"
                 "\\rectangle(anchor: above, width: 1in, height: 1in, " SET_RED ")\n\nWords.}\n",
        SET_PAGE "Words\n\n\\rectangle(width: 10pt, height: 10pt, " SET_RED
                 ", anchor: top)\n\nmore.}\n",
        SET_PAGE "\n\\rectangle(width: 10pt, height: 10pt, " SET_RED
                 ", anchor: free, x: 34pt, y: 1pt)\nWords more.}\n",
        SET_PAGE "\n\\rectangle(anchor: free, width: 1in, height: 1in, " SET_RED
                 ", x: 2in, y: -1.08in)\nWords.}\n",
        SET_PAGE "Words.\n\n\\figure(anchor: top){\\rectangle(width: 2in, height: 1in, " SET_RED
                 ")}}\n",
        SET_PAGE "\\group(anchor: above, width: 2in, height: 1in, fit: stretch){\\rectangle(width: "
                 "1in, height: 0.5in, " SET_RED ")}\n\nWords.}\n"};
#undef SET_RED
#undef SET_PAGE
    const char *const document = documents[operation];
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_TEXT_OBJECT_SET,
                                   .from = figures[operation],
                                   .text = (const unsigned char *)payloads[operation].bytes,
                                   .length = payloads[operation].length};
        litryn_editor_receipt r = {0};
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK &&
                  (expected[operation]
                       ? r.status == LITRYN_OK && r.update.committed
                       : r.status != LITRYN_OK && !r.update.committed && r.refusal_problem));
        }
        memory.fail_on_attempt = 0;
        if (!expected[operation])
        {
            CHECK(bytes_are(session, document) &&
                  litryn_editor_session_history(session).steps == 0 && !r.written_object_start);
        }
        else
        {
            if (litryn_editor_session_state(session).revision == 1)
            {
                CHECK(bytes_are(session, document) &&
                      litryn_editor_session_history(session).steps == 0 && !r.written_object_start);
                c.sequence = 2;
                CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                      r.status == LITRYN_OK && r.update.committed);
            }
            CHECK(bytes_are(session, expected[operation]) &&
                  litryn_editor_session_history(session).steps == 1);
            /* The receipt names the object by where its call then starts: parted by a blank line
             * or carried to its line's start. */
            CHECK(names_written(session, &r, expected[operation],
                                calls[operation < 10 ? 0 : operation - 9], !failure));
            c = (litryn_editor_command){.sequence = 6, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && bytes_are(session, document));
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("text object set journal %u: %zu allocation sites, exact source/history\n", operation,
           sites);
    return true;
}

/* The current publication's collapsed visual target whose stop the session reveals at source byte
 * `at`, as the page's drop caret names one. */
static bool drop_at(litryn_editor_session *session, size_t at, litryn_live_edit_target *out)
{
    litryn_live_snapshot snap;
    litryn_native_edit_view geometry;
    if (litryn_editor_session_snapshot(session, &snap) != LITRYN_OK || !snap.interaction ||
        litryn_native_edit_get(snap.interaction, &geometry) != LITRYN_OK)
        return false;
    for (size_t i = 0; i < geometry.count * 2; ++i)
    {
        litryn_native_edit_stop stop;
        if (litryn_native_edit_stop_get(snap.interaction, geometry.identity, i, &stop) != LITRYN_OK)
            continue;
        const litryn_live_edit_target t = {.epoch = snap.epoch,
                                           .generation = snap.generation,
                                           .revision = snap.revision,
                                           .attempt = snap.attempt,
                                           .publication = snap.publication,
                                           .evaluation = geometry.identity.evaluation,
                                           .resources = geometry.identity.resources,
                                           .target = stop.target,
                                           .anchor = i,
                                           .focus = i};
        litryn_editor_command c = {.revision = snap.revision, .format_visual = true, .target = t};
        litryn_editor_receipt r = {0};
        if (litryn_editor_session_reveal(session, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
            r.selection_from == at && r.selection_to == at)
        {
            *out = t;
            return true;
        }
    }
    return false;
}

/* An object in text carried to the text position a drop names (EDITOR_APP "Objects in text"):
 * its whole call moves there, its anchor kept, one Undo step. An object in its line leaves the
 * space that would stand doubled; a free one goes into another paragraph as written; one on lines
 * of its own takes its blank line with it and stands parted from the text where it lands, the space
 * there going; one dropped in another story's text goes into that story. The receipt names it by
 * where its call starts there. A drop beside its own place refuses, source and history unchanged.
 * Under each allocation failure nothing changes. */
static bool text_object_move_journal(unsigned operation)
{
#define MOVE_PAGE "\\paginate(text,width:5in,height:4in,margin:1in){"
#define MOVE_BOX "\\rectangle(width: 10pt, height: 10pt, fill: red)"
#define MOVE_FREE "\\rectangle(anchor: free, x: 9pt, width: 10pt, height: 10pt, fill: red)"
#define MOVE_ABOVE "\\rectangle(anchor: above, width: 10pt, height: 10pt, fill: red)"
#define MOVE_NOTE \
    "\\page(width:5in,height:4in){\\frame(note,x:1in,y:1in,width:3in,height:1in)}\n" \
    "\\story(notes,through:note){Note "
    static const char *const documents[] = {
        MOVE_PAGE "Words " MOVE_BOX " more text.}\n",
        MOVE_PAGE MOVE_FREE "First words.\n\nSecond words.}\n",
        MOVE_PAGE MOVE_ABOVE "\n\nFirst words.\n\nSecond words.}\n",
        MOVE_PAGE "Words " MOVE_BOX " more text.}\n",
        MOVE_PAGE "Words " MOVE_BOX " more text.}\n" MOVE_NOTE "words.}\n"};
    static const char *const expected[] = {
        MOVE_PAGE "Words more " MOVE_BOX "text.}\n",
        MOVE_PAGE "First words.\n\nSecond " MOVE_FREE "words.}\n",
        MOVE_PAGE "First words.\n\nSecond\n\n" MOVE_ABOVE "\n\nwords.}\n", NULL,
        MOVE_PAGE "Words more text.}\n" MOVE_NOTE MOVE_BOX "words.}\n"};
    /* What it moves, as it then reads. */
    static const char *const moved[] = {MOVE_BOX, MOVE_FREE, MOVE_ABOVE, NULL, MOVE_BOX};
    /* Where each drop lands: before "text", before the second "words", or just after the box. */
    const char *const document = documents[operation];
    const char *const landing = operation == 0   ? strstr(document, "text.")
                                : operation == 3 ? strstr(document, " more")
                                                 : strstr(document, "words.}");
    const size_t at = (size_t)(landing - document);
#undef MOVE_NOTE
#undef MOVE_ABOVE
#undef MOVE_FREE
#undef MOVE_BOX
#undef MOVE_PAGE
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_live_edit_target drop;
        CHECK(drop_at(session, at, &drop));
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_TEXT_OBJECT_MOVE,
                                   .from = 0,
                                   .target = drop,
                                   .text = (const unsigned char *)"text",
                                   .length = 4};
        litryn_editor_receipt r = {0};
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK &&
                  (expected[operation] ? r.status == LITRYN_OK && r.update.committed
                                       : r.status != LITRYN_OK && !r.update.committed));
        }
        memory.fail_on_attempt = 0;
        if (!expected[operation] || litryn_editor_session_state(session).revision == 1)
        {
            CHECK(bytes_are(session, document) &&
                  litryn_editor_session_history(session).steps == 0 && !r.written_object_start);
        }
        if (expected[operation])
        {
            if (litryn_editor_session_state(session).revision == 1)
            {
                c.sequence = 2;
                CHECK(drop_at(session, at, &c.target));
                CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                      r.status == LITRYN_OK && r.update.committed);
            }
            CHECK(bytes_are(session, expected[operation]) &&
                  litryn_editor_session_history(session).steps == 1);
            /* The receipt names the object by where its call starts there, in another story's
             * text too. */
            CHECK(names_written(session, &r, expected[operation], moved[operation], !failure));
            /* Undo of an object's step says so, its interval in the object's call. */
            c = (litryn_editor_command){.sequence = 6, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && bytes_are(session, document) && r.history_object &&
                  r.has_selection);
            if (!failure)
            {
                c = (litryn_editor_command){
                    .sequence = 7, .revision = 3, .kind = LITRYN_EDITOR_REDO};
                CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                      r.status == LITRYN_OK && bytes_are(session, expected[operation]) &&
                      r.history_object && r.has_selection && r.selection_from <= r.selection_to &&
                      r.selection_to <= strlen(expected[operation]));
            }
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("text object move journal %u: %zu allocation sites, exact source/history\n", operation,
           sites);
    return true;
}

/* The objects written in text as Layers and Properties read them (EDITOR_APP "Objects in text"):
 * each object with its story, figure index, page, command name, anchor kind, whether its own
 * options size it and whether it draws its default outline (one with no fill, its style's counted,
 * and no stroke written), whole source and the options Properties writes, as written; a \figure is
 * none of them. Each allocation failure refuses whole, leaking nothing. */
static bool text_objects_listed(void)
{
    static const char document[] =
        "\\artwork(mark){\\rectangle(width: 1in, height: 1in, fill: (r: 0, g: 0, b: 200))}\n"
        "\\paginate(text,width:5in,height:4in,margin:1in){\\rectangle(anchor: free, x: 1in, "
        "width: 1in, height: 1in, fill: (r: 200, g: 0, b: 0))\\mark(anchor: free, y: 2pt)Words "
        "\\group(width: 10pt, height: 10pt, alt: \"Can\"){\\mark} more.\n\n"
        "\\figure{\\mark}\n"
        "\\rectangle(anchor: free, width: 1in, height: 1in)"
        "\\rectangle(anchor: free, width: 1in, height: 1in, style: solid)"
        "\\ellipse(anchor: free, width: 1in, height: 1in, stroke: none)End.\n}\n"
        "\\style(solid, fill: black)\n";
    static const char expected[] =
        "{\"objects\":[{\"story\":\"text\",\"figure\":0,\"page\":0,\"command\":\"rectangle\","
        "\"free\":true,\"inLine\":false,\"align\":\"center\",\"sized\":true,\"outlined\":false,"
        "\"source\":[128,213],\"options\":[[\"anchor\",\"free\",147],[\"x\",\"1in\",156],["
        "\"width\",\"1in\",168],[\"height\",\"1in\",181],[\"fill\",\"(r: 200, g: 0, b: "
        "0)\",192]]},{\"story\":\"text\",\"figure\":1,\"page\":0,\"command\":\"mark\",\"free\":"
        "true,\"inLine\":false,\"align\":\"center\",\"sized\":true,\"outlined\":false,\"source\":["
        "213,240],\"options\":[[\"anchor\",\"free\",227],[\"y\",\"2pt\",236]]},{\"story\":\"text\","
        "\"figure\":2,\"page\":0,\"command\":\"group\",\"free\":false,\"inLine\":true,\"align\":"
        "\"center\",\"sized\":true,\"outlined\":false,\"source\":[246,298],\"options\":[[\"width\","
        "\"10pt\",260],[\"height\",\"10pt\",274],[\"alt\",\"\\\"Can\\\"\",285]]},{\"story\":"
        "\"text\",\"figure\":3,\"page\":0,\"command\":\"figure\",\"free\":false,\"inLine\":false,"
        "\"align\":\"center\",\"sized\":true,\"outlined\":false,\"source\":[306,320],\"options\":[]"
        ",\"picture\":{\"command\":\"mark\",\"options\":[]}},{\"story\":\"text\",\"figure\":4,"
        "\"page\":0,\"command\":\"rectangle\",\"free\":true,\"inLine\":false,\"align\":\"center\","
        "\"sized\":true,\"outlined\":true,\"source\":[321,370],\"options\":[[\"anchor\",\"free\","
        "340],[\"width\",\"1in\",353],[\"height\",\"1in\",366]]},{\"story\":\"text\",\"figure\":5,"
        "\"page\":0,\"command\":\"rectangle\",\"free\":true,\"inLine\":false,\"align\":\"center\","
        "\"sized\":true,\"outlined\":false,\"source\":[370,433],\"options\":[[\"anchor\",\"free\","
        "389],[\"width\",\"1in\",402],[\"height\",\"1in\",415]]},{\"story\":\"text\",\"figure\":6,"
        "\"page\":0,\"command\":\"ellipse\",\"free\":true,\"inLine\":false,\"align\":\"center\","
        "\"sized\":true,\"outlined\":false,\"source\":[433,494],\"options\":[[\"anchor\",\"free\","
        "450],[\"width\",\"1in\",463],[\"height\",\"1in\",476],[\"stroke\",\"none\",489]]}]}";
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_vector json = {0};
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        const litryn_result r = litryn_editor_session_text_objects(session, 1, 1u << 20, &json);
        memory.fail_on_attempt = 0;
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(r == LITRYN_OK && json.length == strlen(expected) &&
                  !memcmp(json.data, expected, json.length));
        }
        CHECK(r == LITRYN_OK || !json.data);
        litryn_vector_destroy(&json);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("text objects: %zu allocation sites, exact JSON\n", sites);
    return true;
}

/* Each object is listed by its call's own bytes and its command's name wherever it stands: in a
 * line of text, on a line of its own, indented or not, or apart from the text; a shape writing no
 * paint, a figure's too, by its default line, a figure by its picture's command and options. */
static bool objects_listed_by_their_calls(void)
{
    static const struct
    {
        const char *call, *command, *says;
        bool apart; /* It stands apart from the text around it. */
    } calls[] = {{"\\rectangle(anchor: free, width: 9pt, height: 9pt)", "rectangle",
                  "\"outlined\":true", false},
                 {"\\ellipse(width: 9pt, height: 9pt)", "ellipse", "\"outlined\":true", false},
                 {"\\rectangle(anchor: above, width: 9pt, height: 9pt)", "rectangle",
                  "\"outlined\":true", true},
                 {"\\group(anchor: above, width: 9pt, height: 9pt){\n  \\rectangle(width: 9pt, "
                  "height: 9pt)\n}",
                  "group", "\"outlined\":false", true},
                 {"\\figure(anchor: top){\\rectangle(width: 9pt, height: 9pt)}", "figure",
                  "\"outlined\":true", true},
                 {"\\figure{\\group(width: 9pt, height: 9pt){\\rectangle(width: 9pt, height: "
                  "9pt)}\\caption{C.}}",
                  "figure", "\"picture\":{\"command\":\"group\",\"options\":[[\"width\",\"9pt\",",
                  true}};

    static const char *const bodies[] = {"@Words",
                                         "\n@\nWords\n",
                                         "\n  One\n\n  @\n  Words\n",
                                         "One @ two",
                                         "\nOne\n\n@\n\nTwo\n",
                                         ("\n  \\list{\n    \\item{\n      One\n\n      @\n\n      "
                                          "Two\n    }\n  }\n")};
    size_t read = 0;
    for (size_t k = 0; k < sizeof(calls) / sizeof(*calls); ++k)
    {
        for (size_t b = 0; b < 2 * (sizeof(bodies) / sizeof(*bodies)); ++b)
        {
            if (calls[k].apart && b / 2 < 4)
                continue;
            char body[512];
            char lines[640];
            char document[1400];
            with_shapes(body, sizeof(body), bodies[b / 2], calls[k].call);
            snprintf(lines, sizeof(lines), "\\paginate(text,width:5in,height:4in,margin:1in){%s}\n",
                     body);
            size_t used = 0;
            for (const char *c = lines; *c; ++c)
            {
                if (*c == '\n' && b % 2)
                    document[used++] = '\r';
                document[used++] = *c;
            }
            document[used] = 0;
            test_allocator_state memory = {0};
            litryn_editor_session *s = NULL;
            litryn_live_policy policy = session_policy();
            CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 97, &policy,
                                                          document, used, NULL, 0, NULL,
                                                          &s) == LITRYN_OK);
            CHECK(ready(s));
            litryn_vector json = {0};
            CHECK(litryn_editor_session_text_objects(s, 1, 1u << 20, &json) == LITRYN_OK);
            char listing[4096] = {0};
            CHECK(json.length < sizeof(listing));
            memcpy(listing, json.data, json.length);
            litryn_vector_destroy(&json);
            /* The call as the document spells it, to its last brace or parenthesis. */
            const char *const at = strchr(strstr(document, "margin:1in){") + 11, '\\');
            const char *start = at;
            while (strncmp(start + 1, calls[k].command, strlen(calls[k].command)))
                start = strchr(start + 1, '\\');
            /* Places count a line ending once, however it is written. */
            char source[64];
            char command[64];
            const size_t before = projected_units(document, (size_t)(start - document));
            snprintf(source, sizeof(source), "\"source\":[%zu,%zu]", before,
                     before + strlen(calls[k].call));
            snprintf(command, sizeof(command), "\"command\":\"%s\"", calls[k].command);
            if (!strstr(listing, source) || !strstr(listing, command) ||
                !strstr(listing, calls[k].says))
            {
                fprintf(stderr, "%s\n  listed %s\n  wanted %s %s %s\n", document, listing, source,
                        command, calls[k].says);
                CHECK(false);
            }
            ++read;
            litryn_editor_session_destroy(s);
            CHECK(!memory.live_count && !memory.metadata_error);
        }
    }
    printf("PASS objects listed by their calls' own bytes in %zu texts\n", read);
    return true;
}

/* An object in text deleted (EDITOR_APP "Objects in text"), a figure included: one in a line of
 * text goes as its selection does, with one space and a format it stood alone in, one standing
 * apart leaves its paragraph empty, `\blankline`, as Word leaves a picture's, and a free one
 * standing apart, which takes no room, goes with the blank lines parting it from what follows. One
 * Undo step restores every byte; under each allocation failure nothing changes. */
static bool text_object_delete_journal(unsigned operation)
{
#define DELETE_PAGE "\\paginate(text,width:5in,height:4in,margin:1in){"
#define DELETE_BOX "\\rectangle(width: 10pt, height: 10pt, fill: red)"
#define DELETE_FREE "\\rectangle(anchor: free, x: 9pt, width: 10pt, height: 10pt, fill: red)"
#define DELETE_ABOVE "\\rectangle(anchor: above, width: 10pt, height: 10pt, fill: red)"
#define DELETE_FIGURE "\\figure{\\rectangle(width: 1in, height: 0.5in, fill: red)}"
    static const char *const documents[] = {
        DELETE_PAGE "Words " DELETE_BOX " more text.}\n",
        DELETE_PAGE "Words more text " DELETE_BOX "}\n",
        DELETE_PAGE DELETE_ABOVE "\n\nFirst words.}\n",
        DELETE_PAGE "First words.\n\n" DELETE_FIGURE "\n\nSecond words.}\n",
        DELETE_PAGE "First words.\n\n" DELETE_FREE "\n\nSecond words.}\n",
        DELETE_PAGE DELETE_FREE "First words.}\n",
        DELETE_PAGE "One." DELETE_BOX " Two.}\n",
        DELETE_PAGE "One. " DELETE_BOX "Two.}\n",
        DELETE_PAGE "One.\r\r" DELETE_FIGURE "\r\rTwo.}\n",
        DELETE_PAGE "One.\r\n\r\n\\figure \r\n{\\caption{A caption}\r\n" DELETE_BOX
                    "}\r\n\r\nTwo.}\n",
        DELETE_PAGE "One.\n\n\\figure{" DELETE_BOX "\n\\caption{After}}\n\nTwo.}\n",
        DELETE_PAGE "One.\n\n\\contents\n\nTwo.}\n",
        DELETE_PAGE "One.\\endnote{Keep.}\n\n\\endnotes\n\nTwo.}\n",
        DELETE_PAGE "Words " DELETE_BOX ", more text.}\n",
        DELETE_PAGE "Words \\strong{" DELETE_BOX "} more text.}\n",
        DELETE_PAGE "\\list{\\item{\\emph{" DELETE_BOX "} Words}}}\n",
        DELETE_PAGE "\\today" DELETE_BOX "Words.}\n"};
    static const char *const expected[] = {
        DELETE_PAGE "Words more text.}\n",
        DELETE_PAGE "Words more text}\n",
        DELETE_PAGE "\\blankline\n\nFirst words.}\n",
        DELETE_PAGE "First words.\n\n\\blankline\n\nSecond words.}\n",
        DELETE_PAGE "First words.\n\nSecond words.}\n",
        DELETE_PAGE "First words.}\n",
        DELETE_PAGE "One. Two.}\n",
        DELETE_PAGE "One. Two.}\n",
        DELETE_PAGE "One.\r\r\\blankline\r\rTwo.}\n",
        DELETE_PAGE "One.\r\n\r\n\\blankline\r\n\r\nTwo.}\n",
        DELETE_PAGE "One.\n\n\\blankline\n\nTwo.}\n",
        DELETE_PAGE "One.\n\n\\blankline\n\nTwo.}\n",
        DELETE_PAGE "One.\\endnote{Keep.}\n\n\\blankline\n\nTwo.}\n",
        DELETE_PAGE "Words, more text.}\n",
        DELETE_PAGE "Words more text.}\n",
        DELETE_PAGE "\\list{\\item{Words}}}\n",
        DELETE_PAGE "\\today()Words.}\n"};
#undef DELETE_FIGURE
#undef DELETE_ABOVE
#undef DELETE_FREE
#undef DELETE_BOX
#undef DELETE_PAGE
    const char *const document = documents[operation];
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY);
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_TEXT_OBJECT_DELETE,
                                   .target = {.publication = report.publication},
                                   .text = (const unsigned char *)"text",
                                   .length = 4};
        litryn_editor_receipt r = {0};
        if (operation == 11 || operation == 12)
        {
            litryn_vector json = {0};
            CHECK(litryn_editor_session_text_objects(session, c.revision, 1u << 20, &json) ==
                  LITRYN_OK);
            char reading[1024] = {0};
            CHECK(json.length < sizeof(reading));
            memcpy(reading, json.data, json.length);
            litryn_vector_destroy(&json);
            const char *id = strstr(reading, "\"figure\":");
            CHECK(id && sscanf(id, "\"figure\":%zu", &c.from) == 1);
            CHECK(strstr(reading, operation == 11 ? "\"page\":-1,\"command\":\"contents\""
                                                  : "\"page\":0,\"command\":\"endnotes\""));
        }
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            if (!(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed))
            {
                fprintf(stderr, "text object delete %u: %d %d\n", operation, (int)status,
                        (int)r.status);
                return false;
            }
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(session).revision == 1)
        {
            CHECK(bytes_are(session, document) &&
                  litryn_editor_session_history(session).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.update.committed);
        }
        if (!bytes_are(session, expected[operation]))
        {
            size_t length;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            fprintf(stderr, "text object delete %u: %.*s\n", operation, (int)length, bytes);
            return false;
        }
        CHECK(litryn_editor_session_history(session).steps == 1);
        c = (litryn_editor_command){.sequence = 6, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && bytes_are(session, document));
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("text object delete journal %u: %zu allocation sites, exact source/history\n", operation,
           sites);
    return true;
}

static bool decorations_journal(unsigned operation)
{
    const char *prefix = "\xef\xbb\xbf-- exact\r\n";
    const char *suffix = "\r\n\\artwork(base){\\frame(header,x:1in,y:0in,width:3in,"
                         "height:1in){Header}}\r\n\\artwork(other){\\frame(footer,x:1in,"
                         "y:9in,width:3in,height:1in){Footer}}";
    const char *before[] = {"\\page(p,width:8in,height:10in,bleed:0in)",
                            "\\page(p,width:8in,height:10in,bleed:0in,decorations:[base])",
                            "\\page(p,width:8in,height:10in,bleed:0in,decorations:[base])"};
    const char *after[] = {"\\page(p,width:8in,height:10in,bleed:0in, decorations: base)",
                           "\\page(p,width:8in,height:10in,bleed:0in,decorations:[base, other])",
                           "\\page(p,width:8in,height:10in,bleed:0in,decorations:none)"};
    static const char *const lists[3][2] = {{"base"}, {"base", "other"}, {""}};
    static const size_t counts[] = {1, 2, 0};
    char document[1024];
    char expected[1024];
    CHECK(operation < 3 &&
          snprintf(document, sizeof(document), "%s%s%s", prefix, before[operation], suffix) > 0 &&
          snprintf(expected, sizeof(expected), "%s%s%s", prefix, after[operation], suffix) > 0);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      document, strlen(document), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        const char *list[2];
        memcpy(list, lists[operation], sizeof(list));
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .kind = LITRYN_EDITOR_OWNER_DECORATIONS,
                                   .text = "p",
                                   .length = 1,
                                   .decorations = list,
                                   .decoration_count = counts[operation]};
        const size_t initial = memory.attempts;
        if (failure)
            memory.fail_on_attempt = initial + failure;
        litryn_editor_receipt r = {0};
        const litryn_result status = litryn_editor_session_execute(session, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(session).revision == 1)
        {
            CHECK(bytes_are(session, document) &&
                  litryn_editor_session_history(session).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
                  r.status == LITRYN_OK && r.update.committed);
        }
        else
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        CHECK(bytes_are(session, expected) && litryn_editor_session_state(session).revision == 2 &&
              litryn_editor_session_history(session).steps == 1 &&
              !litryn_editor_session_trusted(session));
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK && r.replayed);
        /* The same sequence with a changed payload: another artwork, or another count. */
        if (counts[operation])
        {
            list[0] = "basex";
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
            list[0] = lists[operation][0];
        }
        if (counts[operation])
        {
            c.decoration_count = counts[operation] - 1;
            CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
            c.decoration_count = counts[operation];
        }
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
        c.sequence = 4;
        c.revision = 2;
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && !r.update.committed && bytes_are(session, expected));
        c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && r.update.committed && bytes_are(session, document));
        c = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_OK && r.update.committed && bytes_are(session, expected));
        CHECK(litryn_editor_session_history(session).steps == 1 &&
              litryn_editor_session_history(session).cursor == 1);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    if (operation == 0)
    {
        /* Decorations by page are edited in source: refused, and nothing changes. */
        char keyed[1024];
        CHECK(snprintf(keyed, sizeof(keyed), "%s%s%s", prefix,
                       "\\page(p,width:8in,height:10in,decorations:(rest:[base]))", suffix) > 0);
        litryn_editor_session *session = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 91, &policy, keyed,
                                                      strlen(keyed), NULL, 0, NULL,
                                                      &session) == LITRYN_OK);
        const char *const list[1] = {"other"};
        const litryn_editor_command c = {.sequence = 1,
                                         .revision = 1,
                                         .kind = LITRYN_EDITOR_OWNER_DECORATIONS,
                                         .text = "p",
                                         .length = 1,
                                         .decorations = list,
                                         .decoration_count = 1};
        litryn_editor_receipt r = {0};
        CHECK(litryn_editor_session_execute(session, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_INVALID_ARGUMENT && !r.update.committed &&
              bytes_are(session, keyed) && litryn_editor_session_history(session).steps == 0);
        litryn_editor_session_destroy(session);
    }
    printf("decorations journal %u: %zu allocation sites, exact replay/no-op/Undo/Redo\n",
           operation, sites);
    return true;
}

static bool frame_record_journal(bool create)
{
    char expected[2048];
    /* The frame line including its indent and preceding line ending; creation makes the new
     * record the last child of the page's body. */
    const size_t record = (size_t)(strstr(frame_document, "\\frame(f,") - frame_document) - 4;
    const size_t end = (size_t)(strstr(frame_document, "columns:1)") - frame_document) + 10;
    if (create)
    {
        /* One column is the default and stays absent; the story's list names the copy after
         * f. */
        const char added[] = "  \\frame(copy,x:2in,y:1in,width:3in,height:8in)\r\n";
        const size_t close = (size_t)(strstr(frame_document, "}\r\n") - frame_document);
        char placed[2048];
        memcpy(placed, frame_document, close);
        strcpy(placed + close, added);
        strcat(placed, frame_document + close);
        const size_t list = (size_t)(strstr(placed, "through:[f]") - placed) + 10;
        memcpy(expected, placed, list);
        strcpy(expected + list, ",copy");
        strcat(expected, placed + list);
    }
    else
    {
        /* Deleting the frame also drops it from its story's list. */
        char removed[2048];
        memcpy(removed, frame_document, record);
        strcpy(removed + record, frame_document + end);
        const size_t list = (size_t)(strstr(removed, "through:[f]") - removed) + 9;
        memcpy(expected, removed, list);
        strcpy(expected + list, removed + list + 1);
    }
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *s = NULL;
        litryn_live_policy policy = session_policy();
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 91, &policy,
                                                      frame_document, sizeof(frame_document) - 1,
                                                      NULL, 0, NULL, &s) == LITRYN_OK);
        /* Typed in inches, so written in them. */
        litryn_publishing_frame_create spec = {.id = "copy",
                                               .page = "p",
                                               .story = "s",
                                               .after = "f",
                                               .columns = 1,
                                               .unit = LITRYN_PUBLISHING_UNIT_IN};
        const litryn_u64 numerators[LITRYN_PUBLISHING_FRAME_LENGTHS] = {2, 1, 3, 8};
        for (size_t i = 0; i < LITRYN_PUBLISHING_FRAME_LENGTHS; ++i)
        {
            spec.lengths[i] = (litryn_quantity_length){.absolute = {numerators[i], 1, false},
                                                       .em = {0, 1, false}};
        }
        spec.lengths[LITRYN_PUBLISHING_GUTTER].absolute =
            (litryn_quantity_rational){20, 127, false};
        const char *subject = "f";
        litryn_publishing_tree_request removal = {
            .action = LITRYN_PUBLISHING_TREE_DELETE, .ids = &subject, .count = 1};
        litryn_editor_command c = {.sequence = 1,
                                   .revision = 1,
                                   .compact_source = true,
                                   .kind = create ? LITRYN_EDITOR_FRAME_CREATE
                                                  : LITRYN_EDITOR_PAGE_TREE,
                                   .frame_create = create ? &spec : NULL,
                                   .tree = create ? NULL : &removal};
        const size_t initial = memory.attempts;
        if (failure)
        {
            memory.fail_on_attempt = initial + failure;
        }
        litryn_editor_receipt r = {0};
        litryn_result status = litryn_editor_session_execute(s, &c, &r);
        if (!failure)
        {
            sites = memory.attempts - initial;
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        memory.fail_on_attempt = 0;
        if (litryn_editor_session_state(s).revision == 1)
        {
            CHECK(bytes_are(s, frame_document) && litryn_editor_session_history(s).steps == 0);
            c.sequence = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed);
        }
        else
        {
            CHECK(status == LITRYN_OK && r.status == LITRYN_OK && r.update.committed);
        }
        CHECK(bytes_are(s, expected) && litryn_editor_session_history(s).steps == 1 &&
              !litryn_editor_session_trusted(s));
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.replayed);
        if (create)
        {
            spec.columns = 2;
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
            spec.columns = 1;
        }
        else
        {
            subject = "x";
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_ERROR_REVISION_MISMATCH);
            subject = "f";
        }
        c.sequence = 3;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_REVISION_MISMATCH && !r.update.committed);
        c.sequence = 4;
        c.revision = 2;
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK &&
              r.status == LITRYN_ERROR_INVALID_ARGUMENT && !r.update.committed &&
              bytes_are(s, expected)); /* Existing new ID or already deleted ID. */
        litryn_publishing_report graph;
        litryn_publishing_view view;
        CHECK(litryn_editor_session_publishing(s, 2, &graph) == LITRYN_OK && graph.result);
        CHECK(litryn_publishing_get(graph.result, &view) == LITRYN_OK && view.story_count == 1);
        CHECK(view.frame_count == (create ? 2u : 0u) &&
              view.stories[0].first_frame == (create ? 0u : SIZE_MAX));
        litryn_publishing_report_destroy(&graph);
        c = (litryn_editor_command){.sequence = 5, .revision = 2, .kind = LITRYN_EDITOR_UNDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, frame_document));
        c = (litryn_editor_command){.sequence = 6, .revision = 3, .kind = LITRYN_EDITOR_REDO};
        CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
              r.update.committed && bytes_are(s, expected));
        CHECK(litryn_editor_session_history(s).steps == 1 &&
              litryn_editor_session_history(s).cursor == 1 &&
              litryn_editor_session_projection(s).revision == 4);
        if (create)
        {
            const char *copy = "copy";
            litryn_publishing_tree_request remove_copy = {
                .action = LITRYN_PUBLISHING_TREE_DELETE, .ids = &copy, .count = 1};
            c = (litryn_editor_command){.sequence = 7,
                                        .revision = 4,
                                        .kind = LITRYN_EDITOR_PAGE_TREE,
                                        .tree = &remove_copy};
            /* The list left with one frame names it alone, as the editor writes a list of one. */
            char alone[sizeof(frame_document)];
            const size_t list = (size_t)(strstr(frame_document, "[f]") - frame_document);
            memcpy(alone, frame_document, list);
            alone[list] = 'f';
            strcpy(alone + list + 1, frame_document + list + 3);
            CHECK(litryn_editor_session_execute(s, &c, &r) == LITRYN_OK && r.status == LITRYN_OK &&
                  r.update.committed && bytes_are(s, alone) &&
                  litryn_editor_session_history(s).steps == 2);
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
    }
    printf("frame %s: %zu allocation sites, exact source/journal and independent trust\n",
           create ? "create" : "delete", sites);
    return true;
}

/* Open runs nothing and keeps the old owner on any failure; the project's files follow it. */
static bool open_failures(void)
{
    const char source[] = "\xef\xbb\xbf-- exact\r\n\\lua{error('must not execute on open')}\r\n";
    litryn_live_policy policy = session_policy();
    litryn_editor_session *old = NULL;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 900, &policy, "Old.",
                                                  4, NULL, 0, NULL, &old) == LITRYN_OK);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_editor_session *next = old;
        const litryn_result r = litryn_editor_session_create_with_files(
            test_allocator_make(&memory), 901, &policy, source, sizeof(source) - 1, NULL, 0, NULL,
            &next);
        if (!failure)
        {
            sites = memory.attempts;
            CHECK(r == LITRYN_OK && next != old && bytes_are(next, source) &&
                  !litryn_editor_session_trusted(next) &&
                  !litryn_editor_session_history(next).steps);
#if LITRYN_NATIVE_RASTER
            CHECK(litryn_editor_session_library_supply(next, "images/27f45f710ae1d156.png",
                                                       test_png_bytes,
                                                       sizeof(test_png_bytes)) == LITRYN_OK);
            CHECK(litryn_editor_session_resource_count(next) == 1 &&
                  litryn_editor_session_files_generation(next) == 1);
#endif
            CHECK(!litryn_editor_session_state(next).attempts);
            litryn_editor_session_destroy(next);
        }
        else
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && next == old);
        }
        CHECK(!memory.live_count && !memory.metadata_error && bytes_are(old, "Old."));
    }
    litryn_editor_session_destroy(old);
    printf("PASS editor open: %zu allocation sites; old owner preserved, files by path\n", sites);
    return true;
}

/* Open with files builds the new owner whole: an allocation failure anywhere, a refused file or
 * the storage quota leaves the caller's session alone and names the file; a success holds what
 * Open followed by each supply holds. */
static bool open_with_files(void)
{
    const char source[] = "\\paginate(p){Text}\n";
    static const char library[] = "\\style(note, font-size: 9pt)\n";
    static const unsigned char font[65536] = {0};
    const litryn_live_file files[] = {
        {"styles/house.litryn", 19, library, sizeof(library) - 1},
#if LITRYN_NATIVE_RASTER
        {"images/27f45f710ae1d156.png", 27, test_png_bytes, sizeof(test_png_bytes)},
#endif
    };
    const size_t count = sizeof(files) / sizeof(files[0]);
    litryn_live_policy policy = session_policy();
    litryn_editor_session *old = NULL;
    CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 900, &policy, "Old.",
                                                  4, NULL, 0, NULL, &old) == LITRYN_OK);
    size_t sites = 0;
    for (size_t failure = 0; failure <= sites; ++failure)
    {
        test_allocator_state memory = {.fail_on_attempt = failure};
        litryn_editor_session *next = old;
        size_t refused = 7;
        const litryn_result r = litryn_editor_session_create_with_files(
            test_allocator_make(&memory), 901, &policy, source, sizeof(source) - 1, files, count,
            &refused, &next);
        if (!failure)
        {
            sites = memory.attempts;
            CHECK(r == LITRYN_OK && next != old && refused == SIZE_MAX && bytes_are(next, source) &&
                  !litryn_editor_session_trusted(next) &&
                  !litryn_editor_session_history(next).steps &&
                  !litryn_editor_session_state(next).attempts &&
                  litryn_editor_session_files_generation(next) == count &&
                  litryn_editor_session_resource_count(next) == count - 1);
            litryn_editor_session *supplied = NULL;
            CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 902, &policy,
                                                          source, sizeof(source) - 1, NULL, 0, NULL,
                                                          &supplied) == LITRYN_OK);
            for (size_t i = 0; i < count; ++i)
            {
                CHECK(litryn_editor_session_library_supply(supplied, files[i].path, files[i].bytes,
                                                           files[i].length) == LITRYN_OK);
            }
            CHECK(litryn_editor_session_files_generation(supplied) ==
                      litryn_editor_session_files_generation(next) &&
                  litryn_editor_session_resource_count(supplied) ==
                      litryn_editor_session_resource_count(next));
            for (size_t i = 0; i < count; ++i)
            {
                litryn_vector a = {0}, b = {0};
                litryn_live_resource fa = {0}, fb = {0};
                CHECK(litryn_editor_session_library_get(next, i, &a, &fa) == LITRYN_OK &&
                      litryn_editor_session_library_get(supplied, i, &b, &fb) == LITRYN_OK &&
                      fa.length == files[i].length && fb.length == fa.length &&
                      !memcmp(fa.bytes, files[i].bytes, fa.length) &&
                      !memcmp(fa.digest, fb.digest, sizeof(fa.digest)));
                litryn_vector_destroy(&a);
                litryn_vector_destroy(&b);
            }
            litryn_editor_session_destroy(supplied);
            litryn_editor_session_destroy(next);
        }
        else
        {
            CHECK(r == LITRYN_ERROR_OUT_OF_MEMORY && next == old);
        }
        CHECK(!memory.live_count && !memory.metadata_error && bytes_are(old, "Old."));
    }

    /* Each refusal names its file and leaves *out alone; path refusals allocate nothing. */
    const struct
    {
        litryn_live_file files[2];
        size_t count, refused;
        litryn_result result;
        bool allocates;
    } refusals[] = {
        {{files[0], {"styles/house.litryn", 19, library, 3}},
         2,
         1,
         LITRYN_ERROR_INVALID_ARGUMENT,
         false},
        {{{"notes.txt", 9, library, 3}}, 1, 0, LITRYN_ERROR_INVALID_ARGUMENT, false},
        {{{"images/a\0b.png", 13, test_png_bytes, sizeof(test_png_bytes)}},
         1,
         0,
         LITRYN_ERROR_INVALID_ARGUMENT,
         false},
        {{files[0], {"../house.litryn", 15, library, 3}},
         2,
         1,
         LITRYN_ERROR_INVALID_ARGUMENT,
         false},
#if LITRYN_NATIVE_RASTER
        {{files[0], {"images/a.png", 12, "no PNG", 6}}, 2, 1, LITRYN_ERROR_INVALID_ARGUMENT, true},
#endif
    };
    for (size_t i = 0; i < sizeof(refusals) / sizeof(refusals[0]); ++i)
    {
        test_allocator_state memory = {0};
        litryn_editor_session *next = old;
        size_t refused = 7;
        const litryn_result r = litryn_editor_session_create_with_files(
            test_allocator_make(&memory), 903, &policy, source, sizeof(source) - 1,
            refusals[i].files, refusals[i].count, &refused, &next);
        CHECK(r != LITRYN_OK && (r == refusals[i].result || refusals[i].allocates) && next == old &&
              refused == refusals[i].refused && !memory.live_count &&
              (memory.attempts != 0) == refusals[i].allocates);
    }
    /* A font file is read when it arrives: bytes that are no usable font are held with their
     * problem, and each face naming them stands in (LANGUAGE "Problems and their stand-ins"). */
    {
        const litryn_live_file held[] = {files[0], {"fonts/bad.ttf", 13, library, 3}};
        litryn_editor_session *next = old;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 903, &policy,
                                                      source, sizeof(source) - 1, held, 2, NULL,
                                                      &next) == LITRYN_OK &&
              next != old);
        litryn_editor_session_destroy(next);
    }
    /* The storage quota: a font past it refuses before anything is allocated; a library, whose
     * module may be shared, refuses when the session cannot hold it. */
    {
        litryn_live_policy tight = policy;
        tight.storage_bytes = sizeof(font);
        const litryn_live_file big[] = {files[0], {"fonts/big.ttf", 13, font, sizeof(font)}};
        test_allocator_state memory = {0};
        litryn_editor_session *next = old;
        size_t refused = 7;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 904, &tight,
                                                      source, sizeof(source) - 1, big, 2, &refused,
                                                      &next) == LITRYN_ERROR_LIMIT &&
              next == old && refused == 1 && !memory.attempts);
        litryn_editor_session *probe = NULL;
        CHECK(litryn_editor_session_create_with_files(litryn_allocator_system(), 905, &policy,
                                                      source, sizeof(source) - 1, NULL, 0, NULL,
                                                      &probe) == LITRYN_OK);
        tight.storage_bytes = litryn_editor_session_state(probe).live_bytes + 1024;
        litryn_editor_session_destroy(probe);
        const litryn_live_file large[] = {{"styles/large.litryn", 19, font, sizeof(font)}};
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 906, &tight,
                                                      source, sizeof(source) - 1, large, 1,
                                                      &refused, &next) == LITRYN_ERROR_LIMIT &&
              next == old && refused == 0 && !memory.live_count && !memory.metadata_error);
    }
    /* Its problem names why, as composition would at its \font; a usable font has none. */
    CHECK(
        litryn_live_file_problem(litryn_allocator_system(), "fonts/bad.ttf", library, 3) ==
            LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_FONT_REFUSED &&
        litryn_live_file_problem(litryn_allocator_system(), "fonts/bad.otf", font, sizeof(font)) ==
            LITRYN_PUBLISHING_HINT_PROBLEM_BASE + LITRYN_PUBLISHING_HINT_FONT_REFUSED);
    {
        litryn_vector serif = {0};
        CHECK(read_fixture(LITRYN_TEST_ROOT "/tests/fonts/source-serif/SourceSerif4-Regular.otf",
                           &serif));
        CHECK(!litryn_live_file_problem(litryn_allocator_system(), "fonts/serif.otf", serif.data,
                                        serif.length));
        /* Cut in half: its outline tables start inside the file and end past it. */
        CHECK(litryn_editor_session_library_supply(old, "fonts/serif.otf", serif.data,
                                                   serif.length / 2) ==
                  LITRYN_ERROR_INVALID_ARGUMENT &&
              !litryn_editor_session_files_generation(old));
        litryn_vector_destroy(&serif);
    }
    CHECK(bytes_are(old, "Old.") && !litryn_editor_session_history(old).steps);
    litryn_editor_session_destroy(old);
    printf("PASS editor open with files: %zu allocation sites; refused file named (a font that is "
           "no usable font too), quota before allocation, old owner preserved, equal to Open then "
           "supply\n",
           sites);
    return true;
}

/* A command where it has no place (a heading, \\block, \\contents or \\endnotes inside a formatting
 * command, LANGUAGE §12) is the editor's problem at that command's bytes, not at the paginate or
 * story holding it: its range in UTF-16 units, past a two-byte letter. The document publishes, the
 * command standing in as its bytes, marked (LANGUAGE "Problems and their stand-ins"). */
static bool lowering_problem_at_command(void)
{
    static const struct
    {
        const char *source, *command;
    } cases[] = {
        {"\\paginate(s){Some t\xc3\xa9xt.\n\nA \\emph{\\block{x}} B.}\n", "\\block{x}"},
        {"\\paginate(s){Some t\xc3\xa9xt.\n\nA \\strong{\\heading{x}}}\n", "\\heading{x}"},
        {"\\paginate(s){\\block{\xc3\x89 \\emph{\\heading{x}}}}\n", "\\heading{x}"},
        {"\\paginate(s){Some t\xc3\xa9xt.\n\nA \\emph{\\contents}}\n", "\\contents"},
        {"\\paginate(s){Some t\xc3\xa9xt.\n\nA\\footnote{n} \\emph{\\endnotes}}\n", "\\endnotes"},
        {"\\page(p,width:8in,height:10in){\\frame(f,x:1in,y:1in,width:6in,height:8in)}\n"
         "\\story(s,through:[f]){Some t\xc3\xa9xt \\emph{\\block{x}}}\n",
         "\\block{x}"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i)
    {
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2230, &policy,
                                                      cases[i].source, strlen(cases[i].source),
                                                      NULL, 0, NULL, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        const bool blank = !strcmp(cases[i].command, "\n\n");
        const size_t at =
            (size_t)(strstr(cases[i].source, cases[i].command) - cases[i].source) + blank;
        const size_t from = at - (strstr(cases[i].source, "\xc3") < cases[i].source + at);
        litryn_editor_problem problems[8];
        const size_t n = litryn_editor_session_problems_from(session, 0, problems, 8);
        bool located = false;
        for (size_t k = 0; k < n; ++k)
        {
            located |= problems[k].code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                               LITRYN_PUBLISHING_HINT_COMMAND_PLACE &&
                       problems[k].from == from &&
                       problems[k].to == from + strlen(cases[i].command) - blank;
        }
        if (!located)
            fprintf(stderr, "not at the command (%zu+%zu): %s\n", report.native_origin_start,
                    report.native_origin_length, cases[i].source);
        CHECK(located);
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    /* Reached by a Source edit on a live session (the emphasis closed after the \\block instead of
     * before it), then a letter typed before it, as the session's default and as the worker runs
     * it: the problem follows the command's bytes. */
    for (int mode = 0; mode < 2; ++mode)
    {
        static const char composing[] =
            "\\paginate(s){Some t\xc3\xa9xt.\n\n\\emph{e}\\block{x}\n\nAfter.}\n";
        litryn_live_native_policy worker = worker_policy(true);
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        if (mode)
            policy.native = &worker;
        test_allocator_state memory = {0};
        litryn_editor_session *session;
        litryn_live_report report;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2230, &policy,
                                                      composing, sizeof(composing) - 1, NULL, 0,
                                                      NULL, &session) == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
              report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
        /* In UTF-16 units: the emphasis's closer less the é's second byte. */
        const size_t closer = (size_t)(strstr(composing, "}\\block") - composing) - 1;

        static const struct
        {
            size_t at, length;
            const char *text;
        } edits[] = {{0, 10, "\\block{x}}"}, {13, 0, "Q"}};

        for (size_t e = 0; e < 2; ++e)
        {
            const size_t at = e ? edits[e].at : closer;
            const litryn_editor_source_change change = {at, at + edits[e].length, edits[e].text,
                                                        strlen(edits[e].text)};
            litryn_editor_command edit = {.sequence = e + 1,
                                          .revision = litryn_editor_session_state(session).revision,
                                          .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                          .changes = &change,
                                          .count = 1};
            litryn_editor_receipt receipt;
            CHECK(litryn_editor_session_execute(session, &edit, &receipt) == LITRYN_OK &&
                  receipt.status == LITRYN_OK);
            CHECK(litryn_editor_session_prepare(session, &report) == LITRYN_OK &&
                  report.status == LITRYN_OK && report.phase == LITRYN_LIVE_READY);
            /* The \\block's UTF-16 offset: its bytes less the é's second byte. */
            size_t length = 0;
            const char *bytes = (const char *)litryn_editor_session_bytes(session, &length);
            const size_t command = (size_t)(strstr(bytes, "\\block{x}") - bytes) - 1;
            litryn_editor_problem problems[8];
            const size_t n = litryn_editor_session_problems_from(session, 0, problems, 8);
            bool located = false;
            for (size_t k = 0; k < n; ++k)
            {
                located |= problems[k].code == LITRYN_PUBLISHING_HINT_PROBLEM_BASE +
                                                   LITRYN_PUBLISHING_HINT_COMMAND_PLACE &&
                           problems[k].from == command && problems[k].to == command + 9;
            }
            if (!located)
                fprintf(stderr, "edited %zu mode %d: not at the command (%zu+%zu)\n", e, mode,
                        report.native_origin_start, report.native_origin_length);
            CHECK(located);
        }
        litryn_editor_session_destroy(session);
        CHECK(!memory.live_count);
    }
    printf("PASS a heading, \\block, \\contents or \\endnotes in a formatting command is the "
           "editor's problem at its own bytes, in a paginate's or a story's text, cold and reached "
           "by Source edits, as the session's default and as the worker runs it\n");
    return true;
}

/* Ids and names of any length (LANGUAGE §12 "Limits", DEVELOPMENT "No artificial limits"): a
 * heading's, a frame's, a story's, a page's, a style's, a `\let`'s and an artwork's name of 1, 63,
 * 64, 65, 300 and 5000 bytes is held whole. The `\ref` to the heading resolves, the outline and the
 * graph Layers reads name each whole, and typing in the story composes as a cold session over the
 * same bytes does. */
static bool long_ids_held_whole(void)
{
    static const size_t lengths[] = {1, 63, 64, 65, 300, 5000};
    static const char stems[] = "hftpsva";
    for (size_t k = 0; k < sizeof(lengths) / sizeof(*lengths); ++k)
    {
        const size_t n = lengths[k];
        char *names[7];
        for (size_t j = 0; j < 7; ++j)
        {
            names[j] = malloc(n + 1);
            CHECK(names[j]);
            memset(names[j], 'x', n);
            names[j][0] = stems[j];
            names[j][n] = 0;
        }
        const char *heading = names[0], *frame = names[1], *story = names[2], *page = names[3],
                   *style = names[4], *value = names[5], *artwork = names[6];
        const size_t capacity = 12 * n + 1024;
        char *source = malloc(capacity);
        char *expected = malloc(n + 64);
        CHECK(source && expected);
        const int written = snprintf(
            source, capacity,
            "\\style(%s, font-size: 12pt)\n"
            "\\let(%s: 0.25in)\n"
            "\\artwork(%s){\\rectangle(x: 0in, y: 0in, width: 1in, height: 1in, fill: black)}\n"
            "\\page(%s, width: 8in, height: 10in){\n"
            "  \\frame(%s, x: 1in, y: 1in, width: 3in, height: 5in, inset: %s)\n"
            "  \\%s(x: 5in, y: 1in)\n"
            "}\n"
            "\\story(%s, through: [%s]){\\heading(%s){Title}\n\n\\block(%s){See \\ref(%s).}}\n",
            style, value, artwork, page, frame, value, artwork, story, frame, heading, style,
            heading);
        CHECK(written > 0 && (size_t)written < capacity);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2301, &policy,
                                                      source, (size_t)written, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        /* The outline's heading and the reference to it, resolved, by the whole id. */
        litryn_vector json = {0};
        CHECK(litryn_editor_session_outline(s, litryn_editor_session_state(s).revision, 1u << 20,
                                            &json) == LITRYN_OK &&
              litryn_vector_append(&json, "", 1) == LITRYN_OK);
        snprintf(expected, n + 64, "\"label\":\"%s\"", heading);
        const char *entry = strstr(json.data, expected);
        CHECK(entry && strstr(entry + 1, expected));
        snprintf(expected, n + 64, "{\"kind\":\"ref\",\"label\":\"%s\"", heading);
        CHECK(strstr(json.data, expected) && !strstr(json.data, "\"target\":[0,0]"));
        litryn_vector_destroy(&json);
        /* The graph Layers reads: the page, its story and frame, the style, the value, the
         * artwork's owner row and the frame's node, each by its whole name. */
        litryn_publishing_report graph = {0};
        CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision,
                                               &graph) == LITRYN_OK &&
              graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK);
        CHECK(v.page_count == 1 && !strcmp(litryn_publishing_page_at(v.order, 0).id, page) &&
              v.single_story_count == 1 && !strcmp(v.stories[0].id, story) &&
              !strcmp(litryn_publishing_frame_at(v.order, 0).id, frame));
        bool found[4] = {false, false, false, false};
        for (size_t i = 0; i < v.style_count; ++i)
        {
            found[0] |= !strcmp(v.styles[i].id, style);
        }
        for (size_t i = 0; i < v.value_count; ++i)
        {
            found[1] |= !strcmp(v.values[i].id, value);
        }
        for (size_t i = 0; i < v.owner_count; ++i)
        {
            found[2] |= v.owners[i].kind == LITRYN_PUBLISHING_OWNER_ARTWORK &&
                        !strcmp(v.owners[i].id, artwork);
        }
        for (size_t i = 0; i < v.node_count; ++i)
        {
            found[3] |= !strcmp(v.nodes[i].id, frame);
        }
        CHECK(found[0] && found[1] && found[2] && found[3]);
        litryn_publishing_report_destroy(&graph);
        /* Typing in the story composes as cold. */
        const size_t at = (size_t)(strstr(source, "Title") - source) + 5;
        const litryn_editor_source_change change = {at, at, "s", 1};
        litryn_editor_command edit = {.sequence = 1,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &change,
                                      .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(s, &report));
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
        for (size_t j = 0; j < 7; ++j)
        {
            free(names[j]);
        }
        free(source);
        free(expected);
    }
    puts("PASS ids and names of 1, 63, 64, 65, 300 and 5000 bytes are held whole: the outline, "
         "the graph and typing as cold");
    return true;
}

/* A numbering format of any length (LANGUAGE §12 "Limits", DEVELOPMENT "No artificial limits"):
 * a `for:` style's and a paginate's format of 47, 48, 49 and 300 bytes number the heading and
 * label the page whole, as the outline and the graph read them back; the counter style and page
 * numbering operations write a 300- and a 302-byte format whole, one Undo step each; and typing
 * composes as a cold session over the same bytes does. */
static bool long_numbering_formats_held_whole(void)
{
    static const size_t lengths[] = {44, 45, 46, 297};
    for (size_t k = 0; k < sizeof(lengths) / sizeof(*lengths); ++k)
    {
        const size_t n = lengths[k];
        char *prefix = malloc(n + 1);
        CHECK(prefix);
        for (size_t i = 0; i < n; ++i)
        {
            prefix[i] = (char)('a' + i % 26);
        }
        prefix[n] = 0;
        const size_t capacity = 2 * n + 512;
        char *source = malloc(capacity);
        char *expected = malloc(n + 64);
        CHECK(source && expected);
        const int written =
            snprintf(source, capacity,
                     "\\style(for: \\heading(level: 1), numbering: \"%s{n}\")\n"
                     "\\paginate(body, width: 4in, height: 4in, numbering: \"%s{n:i}\"){"
                     "\\heading(h){Title}\n\nText.}\n",
                     prefix, prefix);
        CHECK(written > 0 && (size_t)written < capacity);
        test_allocator_state memory = {0};
        litryn_live_policy policy = session_policy();
        policy.editable = true;
        litryn_editor_session *s = NULL;
        CHECK(litryn_editor_session_create_with_files(test_allocator_make(&memory), 2302, &policy,
                                                      source, (size_t)written, NULL, 0, NULL,
                                                      &s) == LITRYN_OK);
        litryn_live_report report;
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && report.status == LITRYN_OK);
        /* The outline's heading, numbered by the style's whole format. */
        litryn_vector json = {0};
        CHECK(litryn_editor_session_outline(s, litryn_editor_session_state(s).revision, 1u << 20,
                                            &json) == LITRYN_OK &&
              litryn_vector_append(&json, "", 1) == LITRYN_OK);
        snprintf(expected, n + 64, "\"number\":\"%s1\"", prefix);
        CHECK(strstr(json.data, expected));
        litryn_vector_destroy(&json);
        /* The graph's page, labelled by the paginate's whole format. */
        litryn_publishing_report graph = {0};
        CHECK(litryn_editor_session_publishing(s, litryn_editor_session_state(s).revision,
                                               &graph) == LITRYN_OK &&
              graph.outcome == LITRYN_PUBLISHING_READY);
        litryn_publishing_view v;
        CHECK(litryn_publishing_get(graph.result, &v) == LITRYN_OK && v.page_count == 1 &&
              v.sequence_count == 1);
        snprintf(expected, n + 64, "%si", prefix);
        CHECK(!strcmp(litryn_publishing_page_at(v.order, 0).label, expected) &&
              litryn_publishing_page_definition_at(v.order, 0)->label_prefix == n &&
              v.sequences[0].numbering.prefix_length == n &&
              !memcmp(v.sequences[0].numbering.prefix, prefix, n));
        litryn_publishing_report_destroy(&graph);
        /* Typing in the heading composes as cold. */
        const size_t at = (size_t)(strstr(source, "Title") - source) + 5;
        const litryn_editor_source_change change = {at, at, "s", 1};
        litryn_editor_command edit = {.sequence = 1,
                                      .revision = litryn_editor_session_state(s).revision,
                                      .kind = LITRYN_EDITOR_SOURCE_EDIT,
                                      .changes = &change,
                                      .count = 1};
        litryn_editor_receipt receipt;
        CHECK(litryn_editor_session_execute(s, &edit, &receipt) == LITRYN_OK &&
              receipt.status == LITRYN_OK);
        CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
              report.phase == LITRYN_LIVE_READY && equals_cold(s, &report));
        if (n == 297)
        {
            /* The operations write a 300-byte format whole: a level-2 heading's in its `for:`
             * style, the paginate's own. */
            char value[310];
            for (unsigned op = 0; op < 2; ++op)
            {
                snprintf(value, sizeof(value), "%s%s", prefix, op ? "{n:a}" : "{n}");
                litryn_editor_command set = {.sequence = 2 + op,
                                             .revision = litryn_editor_session_state(s).revision,
                                             .kind = op ? LITRYN_EDITOR_PAGE_NUMBERING
                                                        : LITRYN_EDITOR_COUNTER_STYLE,
                                             .furniture_field = op ? 0 : 1,
                                             .frame_columns = op ? 0 : 2,
                                             .text = value,
                                             .length = strlen(value)};
                set.style = op ? "body" : "";
                const size_t steps = litryn_editor_session_history(s).steps;
                CHECK(litryn_editor_session_execute(s, &set, &receipt) == LITRYN_OK &&
                      receipt.status == LITRYN_OK &&
                      litryn_editor_session_history(s).steps == steps + 1);
                size_t length = 0;
                const unsigned char *now = litryn_editor_session_bytes(s, &length);
                char *spelled = malloc(sizeof(value) + 64);
                CHECK(spelled);
                snprintf(spelled, sizeof(value) + 64,
                         op ? "numbering: \"%s\""
                            : "\\style(for: \\heading(level: 2), "
                              "numbering: \"%s\")",
                         value);
                char *text = malloc(length + 1);
                CHECK(text);
                memcpy(text, now, length);
                text[length] = 0;
                CHECK(strstr(text, spelled));
                free(text);
                free(spelled);
            }
            CHECK(strlen(value) == 302); /* The counter style's was 300 bytes. */
            CHECK(litryn_editor_session_prepare(s, &report) == LITRYN_OK &&
                  report.phase == LITRYN_LIVE_READY && equals_cold(s, &report));
        }
        litryn_editor_session_destroy(s);
        CHECK(!memory.live_count && !memory.metadata_error);
        free(expected);
        free(source);
        free(prefix);
    }
    puts("PASS numbering formats of 47, 48, 49 and 300 bytes are held whole: the outline, the "
         "graph, the counter style and page numbering operations and typing as cold");
    return true;
}

static bool session_cases(case_selection *selection)
{
    bool passed = true;
    SESSION_CASE(story_presentation_journal(false));
    SESSION_CASE(story_presentation_journal(true));
    SESSION_CASE(frame_record_journal(true));
    SESSION_CASE(frame_record_journal(false));
    SESSION_CASE(order_journal(false));
    SESSION_CASE(order_journal(true));
    SESSION_CASE(open_failures());
    SESSION_CASE(open_with_files());
    SESSION_CASE(unstated_positions_update());
    SESSION_CASE(image_journal());
    SESSION_CASE(image_group_commands());
    SESSION_CASE(graphic_journal(0));
    SESSION_CASE(graphic_journal(1));
    SESSION_CASE(free_graphic_journal(0));
    SESSION_CASE(free_graphic_journal(1));
    SESSION_CASE(free_graphic_journal(2));
    SESSION_CASE(free_graphic_journal(3));
    SESSION_CASE(free_graphic_journal(4));
    SESSION_CASE(free_graphic_journal(5));
    SESSION_CASE(free_graphic_journal(6));
    SESSION_CASE(drawn_over_text());
    SESSION_CASE(keys_beside_a_shape());
    SESSION_CASE(free_object_lines());
    SESSION_CASE(objects_listed_by_their_calls());
    SESSION_CASE(free_image_journal(0));
    SESSION_CASE(free_image_journal(1));
    SESSION_CASE(free_image_journal(2));
    SESSION_CASE(free_image_journal(3));
    SESSION_CASE(free_image_journal(4));
    SESSION_CASE(free_move_journal(0));
    SESSION_CASE(free_move_journal(1));
    SESSION_CASE(free_move_journal(2));
    SESSION_CASE(free_move_journal(3));
    SESSION_CASE(free_move_journal(4));
    SESSION_CASE(free_move_journal(5));
    SESSION_CASE(free_move_journal(6));
    SESSION_CASE(free_move_journal(7));
    SESSION_CASE(free_move_journal(8));
    SESSION_CASE(free_object_move_journal(0));
    SESSION_CASE(free_object_move_journal(1));
    SESSION_CASE(free_object_move_journal(2));
    SESSION_CASE(free_object_move_journal(3));
    SESSION_CASE(free_object_move_journal(4));
    SESSION_CASE(free_object_move_journal(5));
    SESSION_CASE(free_object_move_journal(6));
    SESSION_CASE(text_object_set_journal(0));
    SESSION_CASE(text_object_set_journal(1));
    SESSION_CASE(text_object_set_journal(2));
    SESSION_CASE(text_object_set_journal(3));
    SESSION_CASE(text_object_set_journal(4));
    SESSION_CASE(text_object_set_journal(5));
    SESSION_CASE(text_object_set_journal(6));
    SESSION_CASE(text_object_set_journal(7));
    SESSION_CASE(text_object_set_journal(8));
    SESSION_CASE(text_object_set_journal(9));
    SESSION_CASE(text_object_set_journal(10));
    SESSION_CASE(text_object_set_journal(11));
    SESSION_CASE(text_object_move_journal(0));
    SESSION_CASE(text_object_move_journal(1));
    SESSION_CASE(text_object_move_journal(2));
    SESSION_CASE(text_object_move_journal(3));
    SESSION_CASE(text_object_move_journal(4));
    SESSION_CASE(text_objects_listed());
    SESSION_CASE(text_object_delete_journal(0));
    SESSION_CASE(text_object_delete_journal(1));
    SESSION_CASE(text_object_delete_journal(2));
    SESSION_CASE(text_object_delete_journal(3));
    SESSION_CASE(text_object_delete_journal(4));
    SESSION_CASE(text_object_delete_journal(5));
    SESSION_CASE(text_object_delete_journal(6));
    SESSION_CASE(text_object_delete_journal(7));
    SESSION_CASE(text_object_delete_journal(8));
    SESSION_CASE(text_object_delete_journal(9));
    SESSION_CASE(text_object_delete_journal(10));
    SESSION_CASE(text_object_delete_journal(11));
    SESSION_CASE(text_object_delete_journal(12));
    SESSION_CASE(text_object_delete_journal(13));
    SESSION_CASE(text_object_delete_journal(14));
    SESSION_CASE(text_object_delete_journal(15));
    SESSION_CASE(text_object_delete_journal(16));
    SESSION_CASE(decorations_journal(0));
    SESSION_CASE(decorations_journal(1));
    SESSION_CASE(decorations_journal(2));
    SESSION_CASE(style_declaration_journal(false, false));
    SESSION_CASE(style_declaration_journal(true, false));
    SESSION_CASE(style_declaration_journal(false, true));
    SESSION_CASE(style_declaration_journal(true, true));
    SESSION_CASE(style_declaration_journal(false, 2));
    SESSION_CASE(style_declaration_journal(true, 2));
    SESSION_CASE(style_declaration_journal(false, 3));
    SESSION_CASE(style_declaration_journal(true, 3));
    SESSION_CASE(style_declaration_journal(false, 4));
    SESSION_CASE(style_declaration_journal(true, 4));
    SESSION_CASE(style_declaration_journal(false, 5));
    SESSION_CASE(style_declaration_journal(true, 5));
    SESSION_CASE(style_declaration_journal(false, 6));
    SESSION_CASE(style_declaration_journal(true, 6));
    SESSION_CASE(style_declaration_journal(false, 7));
    SESSION_CASE(style_declaration_journal(true, 7));
    SESSION_CASE(style_declaration_journal(false, 8));
    SESSION_CASE(style_declaration_journal(true, 8));
    SESSION_CASE(lowering_problem_at_command());
    SESSION_CASE(style_declaration_journal(false, 9));
    SESSION_CASE(style_declaration_journal(true, 9));
    SESSION_CASE(frame_geometry());
    SESSION_CASE(frame_column_balance());
    SESSION_CASE(frame_allocation_failures());
    SESSION_CASE(language_settings());
    SESSION_CASE(wrong_settings_leave_the_others());
    SESSION_CASE(settings_beside_broken_syntax());
    SESSION_CASE(settings_allocations());
    SESSION_CASE(settings());
    SESSION_CASE(lifecycle());
    SESSION_CASE(large_commands_replay());
    SESSION_CASE(each_field_tells_a_command());
    SESSION_CASE(flow_ids_whole());
    SESSION_CASE(problems());
    SESSION_CASE(problems_outlast_an_edit());
    SESSION_CASE(problem_notes());
    SESSION_CASE(problems_stand_in());
    SESSION_CASE(unknown_in_artwork_listed());
    SESSION_CASE(checkpoints());
    SESSION_CASE(allocation_failures());
    SESSION_CASE(construction_and_replay_failures());
    SESSION_CASE(long_ids_held_whole());
    SESSION_CASE(long_numbering_formats_held_whole());
    return passed;
}

#undef SESSION_CASE

int main(int argc, char **argv)
{
    test_allocator_state fonts = {0};
    if (!session_fonts(&fonts))
        return 1;
    if (argc == 2 && !strcmp(argv[1], "--lowering-problem"))
    {
        const bool passed = lowering_problem_at_command();
        litryn_font_opentype_destroy(session_native.fonts);
        return passed ? 0 : 1;
    }
    return run_case_lists(argc, argv, session_cases, NULL, &fonts);
}
