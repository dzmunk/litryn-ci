/* The language server (cli/language_server.h) as its client meets it: what it answers and tells, on
 * texts small enough to work the answers out by hand, and what it says of a text after many edits
 * against what it says of one opened as it then is.
 *
 *   litryn_language_server_tests [--lists FILE...]
 *
 * With --lists it prints what it finds wrong with each document, as a line of JSON. */
#include "file_uri.h"
#include "json.h"
#include "language_files.h"
#include "language_project.h"
#include "language_server.h"
#include "litryn/types.h"
#include "platform.h"
#include "test.h"

#include <stdarg.h>
#include <stdint.h>

/* A client. It says each thing once the server has nothing left to do for the one before, or
 * sooner, and keeps what it hears. */
typedef struct client
{
    litryn_vector input;  /* What it says, framed, */
    litryn_vector ends;   /* and where each message of it ends (size_t). */
    size_t read, message; /* How far the server has read, and how many messages. */
    unsigned hurry;       /* Of 256 times the server looks, how often the next one waits already, */
    size_t at_once;       /* and it does each time until this many are read. */
    unsigned seed;        /* For which of them. */
    litryn_vector heard;  /* Framed. */
    size_t deaf;          /* It hears no more after so many bytes; zero for never. */
    const size_t *counted; /* A count, */
    size_t watched;        /* and what it was when the server had read so many messages. */
    size_t then;
} client;

static unsigned roll(unsigned *seed)
{
    *seed = (unsigned)((uint64_t)*seed * 1664525u + 1013904223u);
    return *seed >> 8;
}

static client client_make(void)
{
    const litryn_allocator allocator = litryn_allocator_system();
    client c = {.seed = 20261225u};
    CHECK(litryn_vector_init(&c.input, allocator, 1, 1) == LITRYN_OK);
    CHECK(litryn_vector_init(&c.ends, allocator, sizeof(size_t), _Alignof(size_t)) == LITRYN_OK);
    CHECK(litryn_vector_init(&c.heard, allocator, 1, 1) == LITRYN_OK);
    return c;
}

static void client_destroy(client *c)
{
    litryn_vector_destroy(&c->input);
    litryn_vector_destroy(&c->ends);
    litryn_vector_destroy(&c->heard);
}

/* Says these bytes as they are. */
static void send_raw(client *c, const void *bytes, size_t length)
{
    CHECK(litryn_vector_append(&c->input, bytes, length) == LITRYN_OK);
    CHECK(litryn_vector_append(&c->ends, &c->input.length, 1) == LITRYN_OK);
}

static void send_body(client *c, const void *body, size_t length)
{
    char header[64];
    const int n = snprintf(header, sizeof(header), "Content-Length: %zu\r\n\r\n", length);
    CHECK(litryn_vector_append(&c->input, header, (size_t)n) == LITRYN_OK);
    send_raw(c, body, length);
}

static void quotes(char *text)
{
    for (; *text; ++text)
    {
        *text = *text == '\'' ? '"' : *text;
    }
}

/* Says the message with these members, each ' standing for a quote. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void say(client *c, const char *format, ...)
{
    char body[4096] = "{'jsonrpc':'2.0',";
    const size_t start = strlen(body);
    va_list arguments;
    va_start(arguments, format);
    const int n = vsnprintf(body + start, sizeof(body) - start - 1, format, arguments);
    va_end(arguments);
    CHECK(n > 0 && (size_t)n < sizeof(body) - start - 1);
    body[start + (size_t)n] = '}';
    body[start + (size_t)n + 1] = 0;
    quotes(body);
    send_body(c, body, strlen(body));
}

/* The start of a session in the folder `root` (NULL for none), `encoding` what it offers to count
 * characters in. */
static void say_start(client *c, const char *root, const char *encoding)
{
    say(c,
        "'id':'start','method':'initialize','params':{'rootUri':%s%s%s,'capabilities':{'general':"
        "{'positionEncodings':['%s']},'textDocument':{'documentSymbol':"
        "{'hierarchicalDocumentSymbolSupport':true}}}}",
        root ? "'" FILE_URI : "null", root ? root : "", root ? "'" : "", encoding);
    say(c, "'method':'initialized','params':{}");
}

static void say_end(client *c)
{
    say(c, "'id':'end','method':'shutdown'");
    say(c, "'method':'exit'");
}

static litryn_json_writer writer_of(litryn_vector *body)
{
    CHECK(litryn_vector_init(body, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    return (litryn_json_writer){.out = body, .limit = SIZE_MAX};
}

static void say_open(client *c, const char *uri, const void *text, size_t length)
{
    litryn_vector body;
    litryn_json_writer w = writer_of(&body);
    (void)litryn_json_put(&w, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\","
                              "\"params\":{\"textDocument\":{\"uri\":");
    (void)litryn_json_quoted(&w, uri);
    (void)litryn_json_put(&w, ",\"languageId\":\"litryn\",\"version\":1,\"text\":");
    (void)litryn_json_string(&w, text, length);
    CHECK(litryn_json_put(&w, "}}}") == LITRYN_OK);
    send_body(c, body.data, body.length);
    litryn_vector_destroy(&body);
}

typedef struct place
{
    size_t line, character;
} place;

/* A change of the text its client has: what stands between two places becomes `text`. */
typedef struct change
{
    place from, to;
    const char *text;
    size_t length;
} change;

static void say_change(client *c, const char *uri, size_t version, const change *changes,
                       size_t count)
{
    litryn_vector body;
    litryn_json_writer w = writer_of(&body);
    (void)litryn_json_put(&w, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\","
                              "\"params\":{\"textDocument\":{\"uri\":");
    (void)litryn_json_quoted(&w, uri);
    (void)litryn_json_put(&w, ",\"version\":%zu},\"contentChanges\":[", version);
    for (size_t i = 0; i < count; ++i)
    {
        (void)litryn_json_put(&w,
                              "%s{\"range\":{\"start\":{\"line\":%zu,\"character\":%zu},"
                              "\"end\":{\"line\":%zu,\"character\":%zu}},\"text\":",
                              i ? "," : "", changes[i].from.line, changes[i].from.character,
                              changes[i].to.line, changes[i].to.character);
        (void)litryn_json_string(&w, changes[i].text, changes[i].length);
        (void)litryn_json_put(&w, "}");
    }
    CHECK(litryn_json_put(&w, "]}}") == LITRYN_OK);
    send_body(c, body.data, body.length);
    litryn_vector_destroy(&body);
}

/* Asks for an outline or for what folds. */
static void ask(client *c, const char *id, const char *what, const char *uri)
{
    say(c, "'id':'%s','method':'textDocument/%s','params':{'textDocument':{'uri':'%s'}}", id, what,
        uri);
}

/* Asks about a place in a text. */
static void ask_at(client *c, const char *id, const char *what, const char *uri, place at)
{
    say(c,
        "'id':'%s','method':'textDocument/%s','params':{'textDocument':{'uri':'%s'},"
        "'position':{'line':%zu,'character':%zu}}",
        id, what, uri, at.line, at.character);
}

/* Asks what mends problems, a list of the protocol's Diagnostic, of the `kinds` listed or, for "",
 * of any. */
static void ask_fixes(client *c, const char *id, const char *uri, const char *problems,
                      const char *kinds)
{
    say(c,
        "'id':'%s','method':'textDocument/codeAction','params':{'textDocument':{'uri':'%s'},"
        "'range':{'start':{'line':0,'character':0},'end':{'line':0,'character':0}},"
        "'context':{'diagnostics':[%s]%s%s%s}}",
        id, uri, problems, *kinds ? ",'only':[" : "", kinds, *kinds ? "]" : "");
}

static bool client_read(void *user, void *bytes, size_t length)
{
    client *c = user;
    if (length > c->input.length - c->read)
    {
        return false;
    }
    if (length)
    {
        memcpy(bytes, (const char *)c->input.data + c->read, length);
    }
    c->read += length;
    while (c->message < c->ends.length && ((const size_t *)c->ends.data)[c->message] <= c->read)
    {
        ++c->message;
        c->then = c->counted && c->message == c->watched ? *c->counted : c->then;
    }
    return true;
}

static bool client_waits(void *user)
{
    client *c = user;
    /* It takes its time before it ends the session, whose last two messages do that. */
    return c->message + 2 < c->ends.length &&
           (c->message < c->at_once || roll(&c->seed) % 256 < c->hurry);
}

static bool client_hears(void *user, const void *bytes, size_t length)
{
    client *c = user;
    CHECK(litryn_vector_append(&c->heard, bytes, length) == LITRYN_OK);
    return !c->deaf || c->heard.length < c->deaf;
}

/* Runs the server for all the client has to say: its exit status. */
static int run(client *c, litryn_allocator allocator)
{
    const litryn_language_streams streams = {c, client_read, client_waits, client_hears};
    c->read = c->message = 0;
    litryn_vector_clear(&c->heard);
    return litryn_language_server_run(allocator, &streams);
}

/* The next message heard from *at on; NULL after the last. */
static const char *next_heard(const client *c, size_t *at, size_t *length)
{
    static const char field[] = "Content-Length: ";
    const char *heard = c->heard.data;
    if (*at >= c->heard.length)
    {
        return NULL;
    }
    CHECK(c->heard.length - *at > sizeof(field) && !memcmp(heard + *at, field, sizeof(field) - 1));
    char *end = NULL;
    *length = (size_t)strtoull(heard + *at + sizeof(field) - 1, &end, 10);
    CHECK(!memcmp(end, "\r\n\r\n", 4));
    const size_t start = (size_t)(end + 4 - heard);
    CHECK(*length <= c->heard.length - start);
    *at = start + *length;
    return heard + start;
}

static char *copy_of(const void *bytes, size_t length)
{
    char *copy = malloc(length + 1);
    CHECK(copy);
    if (length)
    {
        memcpy(copy, bytes, length);
    }
    copy[length] = 0;
    return copy;
}

/* What the members `path` lead to in a message, each in the one before, as it is written, for the
 * caller to free; NULL when it is not there. */
static char *member_in(const char *body, size_t length, const char *const *path)
{
    litryn_json json;
    CHECK(litryn_json_read(litryn_allocator_system(), body, length, &json) == LITRYN_OK);
    size_t value = 0;
    for (; *path; ++path)
    {
        value = litryn_json_member(&json, value, *path);
    }
    const litryn_json_value *v = json.values.data;
    char *out = value == LITRYN_JSON_NONE ? NULL : copy_of(body + v[value].start, v[value].length);
    litryn_json_destroy(&json);
    return out;
}

/* Whether that is `wanted`, as it is written. */
static bool member_is(const char *body, size_t length, const char *const *path, const char *wanted)
{
    char *said = member_in(body, length, path);
    const bool is = said && !strcmp(said, wanted);
    free(said);
    return is;
}

static const char *const id_path[] = {"id", NULL}, *const result_path[] = {"result", NULL},
                         *const error_path[] = {"error", NULL},
                         *const uri_path[] = {"params", "uri", NULL},
                         *const list_path[] = {"params", "diagnostics", NULL};

/* What the answer to the request `id` holds at `path`; NULL when it holds nothing there. */
static char *answer_of(const client *c, const char *id, const char *const *path)
{
    char quoted[64];
    size_t length = 0;
    (void)snprintf(quoted, sizeof(quoted), "\"%s\"", id);
    for (size_t at = 0;;)
    {
        const char *body = next_heard(c, &at, &length);
        if (!body || member_is(body, length, id_path, quoted))
        {
            return body ? member_in(body, length, path) : NULL;
        }
    }
}

static char *result_of(const client *c, const char *id)
{
    return answer_of(c, id, result_path);
}

/* Whether two URIs name one file, however each is spelled: the server writes the colon of a
 * Windows drive as %3A. */
static bool same_file(const char *a, const char *b)
{
    const char *const uris[2] = {a, b};
    litryn_spelling paths[2];
    bool files = true;
    for (size_t i = 0; i < 2; ++i)
    {
        litryn_result r;
        litryn_spelling_init(&paths[i], litryn_allocator_system());
        files = litryn_language_uri_path(uris[i], &paths[i], &r) && files;
        CHECK(r == LITRYN_OK);
    }
    const bool same = files ? !strcmp(paths[0].bytes, paths[1].bytes) : !strcmp(a, b);
    litryn_spelling_destroy(&paths[0]);
    litryn_spelling_destroy(&paths[1]);
    return same;
}

/* The last list of what is wrong with `uri` that the client was sent, before the answer to `id` or
 * (NULL) at all; NULL for none. */
static char *list_of(const client *c, const char *uri, const char *id)
{
    char quoted[64];
    char *found = NULL;
    size_t length = 0;
    (void)snprintf(quoted, sizeof(quoted), "\"%s\"", id ? id : "");
    const char *body;
    for (size_t at = 0; (body = next_heard(c, &at, &length)) != NULL;)
    {
        if (id && member_is(body, length, id_path, quoted))
        {
            break;
        }
        char *told = member_in(body, length, uri_path); /* With its quotes. */
        if (told)
        {
            told[strlen(told) - 1] = 0;
        }
        if (told && same_file(told + 1, uri))
        {
            free(found);
            found = member_in(body, length, list_path);
        }
        free(told);
    }
    return found;
}

/* Checks a text heard, which it frees; in `wanted` each ' stands for a quote. */
static void expect(const char *what, char *said, const char *wanted)
{
    char *spelled = copy_of(wanted, strlen(wanted));
    quotes(spelled);
    if (!said || strcmp(said, spelled) != 0)
    {
        fprintf(stderr, "%s\n  heard  %s\n  wanted %s\n", what, said ? said : "nothing", spelled);
        exit(EXIT_FAILURE);
    }
    free(spelled);
    free(said);
}

/* Checks every message heard, in order. */
static void expect_heard(const char *what, const client *c, const char *const *wanted, size_t count)
{
    size_t length = 0;
    size_t at = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const char *body = next_heard(c, &at, &length);
        expect(what, body ? copy_of(body, length) : NULL, wanted[i]);
    }
    const char *more = next_heard(c, &at, &length);
    if (more)
    {
        fprintf(stderr, "%s\n  heard more: %.*s\n", what, (int)length, more);
        exit(EXIT_FAILURE);
    }
}

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))
#define ANSWER(id, result) "{'jsonrpc':'2.0','id':" id ",'result':" result "}"
#define REFUSAL(id, code, message) \
    "{'jsonrpc':'2.0','id':" id ",'error':{'code':" #code ",'message':'" message "'}}"
#define INITIALIZED(encoding) INITIALIZED_WITH(encoding, "")
#define INITIALIZED_WITH(encoding, fixes) \
    ANSWER("'start'", "{'capabilities':{'positionEncoding':'" encoding \
                      "','textDocumentSync':{'openClose':true,'change':2,'save':true}," \
                      "'documentSymbolProvider':true,'foldingRangeProvider':true," \
                      "'hoverProvider':true,'definitionProvider':true," fixes \
                      "'signatureHelpProvider':{'triggerCharacters':" \
                      "['(',',',':']},'completionProvider':{'triggerCharacters':" \
                      "['\\\\','(',',',':','\\\"','.','/']}," \
                      "'workspace':{'workspaceFolders':{'supported':true," \
                      "'changeNotifications':true}}}," \
                      "'serverInfo':{'name':'litryn','version':'0.1.0'}}")
#define LIST(uri, problems) \
    "{'jsonrpc':'2.0','method':'textDocument/publishDiagnostics','params':{'uri':'" uri \
    "','diagnostics':[" problems "]}}"
#define RANGE(l0, c0, l1, c1) \
    "{'start':{'line':" #l0 ",'character':" #c0 "},'end':{'line':" #l1 ",'character':" #c1 "}}"
#define PROBLEM(range, code, message) \
    "{'range':" range ",'severity':1,'code':" #code ",'source':'litryn','message':'" message "'}"
/* What is said of \strng. */
#define NO_STRNG(range) \
    PROBLEM(range, 2005, \
            "no command has this name: declare it with \\\\command, or \\\\use the library that " \
            "does (\\\\strng); did you mean `\\\\strong`?")

/* One text from its opening to its closing: every message of the server, in order. */
static void session(void)
{
    static const char text[] = "\\paginate(main){Hello \\strng{you}.}\n";
    static const char *const wanted[] = {INITIALIZED("utf-16"),
                                         LIST("untitled:a", NO_STRNG(RANGE(0, 22, 0, 33))),
                                         LIST("untitled:a", ""),
                                         ANSWER("'folds'", "[]"),
                                         LIST("untitled:a", NO_STRNG(RANGE(0, 22, 0, 33))),
                                         LIST("untitled:a", ""),
                                         ANSWER("'end'", "null")};
    client c = client_make();
    say_start(&c, NULL, "utf-16");
    say_open(&c, "untitled:a", text, sizeof(text) - 1);
    say_change(&c, "untitled:a", 2, &(change){{0, 26}, {0, 26}, "o", 1}, 1);
    ask(&c, "folds", "foldingRange", "untitled:a");
    say_change(&c, "untitled:a", 3, &(change){{0, 26}, {0, 27}, "", 0}, 1);
    say(&c, "'method':'textDocument/didClose','params':{'textDocument':{'uri':'untitled:a'}}");
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    expect_heard("a session", &c, wanted, COUNT(wanted));
    client_destroy(&c);
    puts("PASS language server: a text opened, edited and closed, every message in order");
}

/* What is no message, comes out of its order or asks for what is not there is answered as the
 * protocol has it, and what needs no answer gets none. */
static void faults(void)
{
#define NOT_JSON REFUSAL("null", -32700, "the message is not JSON")
#define NO_PARAMETERS(id) REFUSAL(id, -32602, "the parameters are not what this method takes")
    static const char *const wanted[] = {
        NOT_JSON,
        NOT_JSON,
        NOT_JSON,
        REFUSAL("null", -32600, "the message is no request"),
        REFUSAL("7", -32600, "the message is no request"),
        REFUSAL("8", -32600, "the message is no request"),
        REFUSAL("'early'", -32002, "the first request is `initialize`"),
        INITIALIZED("utf-16"),
        REFUSAL("'again'", -32600, "the server is initialized already"),
        REFUSAL("-3.5e1", -32601, "the server has no such method"),
        NO_PARAMETERS("'none'"),
        NO_PARAMETERS("'closed'"),
        "{'jsonrpc':'2.0','method':'window/logMessage','params':{'type':3,'message':"
        "'textDocument/didChange: the message could not be read'}}",
        ANSWER("'end'", "null"),
        REFUSAL("'late'", -32600, "the server was shut down")};
    static const char broken[] = "Content-Length: 5\r\n\r\n{'a':";
    static const char unmeasured[] = "Content-Type: text\r\n\r\n";
    static const char empty[] = "content-length:0\n\n";
    static const char odd[] = "CONTENT-TYPE: x\r\nContent-length:\t27\r\n\r\n"
                              "{\"id\": 8, \"method\": \"exit\"}";
    client c = client_make();
    send_raw(&c, broken, sizeof(broken) - 1);
    send_raw(&c, unmeasured, sizeof(unmeasured) - 1);
    send_raw(&c, empty, sizeof(empty) - 1);
    send_body(&c, "[]", 2);
    say(&c, "'id':7");
    send_raw(&c, odd, sizeof(odd) - 1);
    ask(&c, "early", "foldingRange", "untitled:a");
    say_open(&c, "untitled:a", "x", 1); /* Before the start: as if never said. */
    say_start(&c, NULL, "utf-32");
    say(&c, "'id':'again','method':'initialize','params':{}");
    say(&c, "'id':-3.5e1,'method':'textDocument/sing'");
    say(&c, "'method':'textDocument/sing'");
    say(&c, "'id':'watch','result':null");
    say(&c, "'method':'$/cancelRequest','params':{'id':'nobody'}");
    say(&c, "'id':'none','method':'textDocument/foldingRange'");
    ask(&c, "closed", "documentSymbol", "untitled:a");
    say_change(&c, "untitled:a", 2, &(change){{0, 0}, {0, 0}, "x", 1}, 1);
    say(&c, "'id':'end','method':'shutdown'");
    ask(&c, "late", "foldingRange", "untitled:a");
    say_open(&c, "untitled:a", "x", 1);
    say(&c, "'method':'exit'");
    CHECK(run(&c, litryn_allocator_system()) == 0);
    expect_heard("faults", &c, wanted, COUNT(wanted));

    /* The input ends, between two messages and within one; the client leaves without a word, or
     * does not listen any more. */
    client_destroy(&c);
    c = client_make();
    CHECK(run(&c, litryn_allocator_system()) == 1);
    say_start(&c, NULL, "utf-16");
    CHECK(run(&c, litryn_allocator_system()) == 1);
    const size_t whole = c.input.length;
    say_open(&c, "untitled:a", "\\paginate(a){x}", 15);
    const size_t all = c.input.length;
    for (c.input.length = whole + 1; c.input.length <= all; ++c.input.length)
    {
        CHECK(run(&c, litryn_allocator_system()) == 1);
    }
    c.input.length = all;
    c.deaf = 1;
    CHECK(run(&c, litryn_allocator_system()) == 1);
    c.deaf = 0;
    say(&c, "'method':'exit'");
    CHECK(run(&c, litryn_allocator_system()) == 1);
    client_destroy(&c);
    puts("PASS language server: faults answered as the protocol has it, and every way to leave");
}

/* What can be written at a caret and what stands there, whole as the protocol has it: for a client
 * that reads the least, and for one that reads all of it. */
#define LINE(from, to) RANGE(2, from, 2, to)
#define ONE_EDIT(from, at, to, text) "'textEdit':{'range':" LINE(from, to) ",'newText':'" text "'}"
#define TWO_EDITS(from, at, to, text) \
    "'textEdit':{'insert':" LINE(from, at) ",'replace':" LINE(from, to) ",'newText':'" text "'}"
#define OFFER(name, kind, order, rest) \
    "{'label':'" name "','kind':" #kind ",'sortText':'" order "'," rest "}"
#define SAID(kind, text) "{'kind':'" kind "','value':'" text "'}"
#define MORE "\xe2\x80\xa6"
#define CARET(kind, tick, described, EDIT) \
    {"{'isIncomplete':false,'items':[" OFFER( \
         "true", 20, "000000", \
         EDIT(48, 49, 50, "true")) "," OFFER("false", 20, "000001", \
                                             EDIT(48, 49, 50, "false")) "]}", \
     "{'isIncomplete':false,'items':[" OFFER("s", 7, "000000", \
                                             described EDIT(59, 60, 60, "s")) "]}", \
     "{'isIncomplete':false,'items':[" OFFER( \
         "indent-after", 10, "000000", \
         "'detail':'Whether the first line of the paragraph after it keeps its indent.'," \
         "'documentation':" SAID(kind, \
                                 "Takes a Boolean: false where the paragraph directly after " \
                                 "it takes no first indent it inherits; never inherited." \
                                 "\\n\\nDefault: " tick "true" tick \
                                 ".") "," EDIT(62, 62, 62, "indent-after: ")) "]}", \
     "{'contents':" SAID(kind, \
                         tick "depth" tick "\\n\\nThe deepest level of heading it lists." \
                              "\\n\\nTakes a whole number from 1 to 6: the deepest level of " \
                              "heading it lists.\\n\\nDefault: " tick "6" tick \
                              ".") ",'range':" LINE(24, 29) "}", \
     "{'contents':" SAID(kind, tick "s" tick ": style") ",'range':" LINE(59, 60) "}", \
     "{'signatures':[{'label':'\\\\contents(of: " MORE ", style: " MORE ", depth: " MORE \
     ", page-numbers: " MORE ", " MORE ")','documentation':" SAID( \
         kind, "A table of contents, or a list of figures or tables, made for " \
               "you.") ",'parameters':[{'label':'page-numbers: " MORE \
                       "','documentation':" SAID( \
                           kind, "Whether each entry ends with its page " \
                                 "number.\\n\\nTakes a Boolean: whether each " \
                                 "entry ends with its page.\\n\\nDefault: " tick "true" tick \
                                 ".") "}]}],'activeSignature':0,'activeParameter':0}"}

static void caret(void)
{
    static const char *const say_all =
        "'id':'start','method':'initialize','params':{'capabilities':{'textDocument':{"
        "'completion':{'completionItem':{'insertReplaceSupport':true,'labelDetailsSupport':true,"
        "'documentationFormat':['markdown']}},"
        "'hover':{'contentFormat':['markdown','plaintext']},'signatureHelp':{"
        "'signatureInformation':{'documentationFormat':['markdown']}}}}}";
    static const char text[] =
        "\\style(s, italic: true)\n\\paginate(a){\n"
        "\\contents(of: \\heading, depth: 2, page-numbers: tr, style: s, )\n}";
    static const char *const wanted[2][6] = {
        CARET("plaintext", "", "", ONE_EDIT),
        CARET("markdown", "`", "'labelDetails':{'description':'style'},", TWO_EDITS)};

    static const struct
    {
        const char *id, *method;
        size_t character;
    } asked[] = {{"a word", "completion", 49},    {"a name", "completion", 60},
                 {"an option", "completion", 62}, {"of an option", "hover", 26},
                 {"of a name", "hover", 60},      {"a call", "signatureHelp", 50}};

    for (size_t k = 0; k < 2; ++k)
    {
        client c = client_make();
        k ? say(&c, "%s", say_all) : say_start(&c, NULL, "utf-16");
        say_open(&c, "untitled:a", text, sizeof(text) - 1);
        for (size_t i = 0; i < COUNT(asked); ++i)
        {
            ask_at(&c, asked[i].id, asked[i].method, "untitled:a", (place){2, asked[i].character});
        }
        say_end(&c);
        CHECK(run(&c, litryn_allocator_system()) == 0);
        for (size_t i = 0; i < COUNT(asked); ++i)
        {
            expect(asked[i].id, result_of(&c, asked[i].id), wanted[k][i]);
        }
        client_destroy(&c);
    }
    puts("PASS language server: what can be written at a caret and what stands there");
}

#define EDIT(range, text) "{'range':" range ",'newText':'" text "'}"
#define FIX(title, kind, problem, preferred, edits) \
    "{'title':'" title "','kind':'quickfix." kind "','diagnostics':[" problem "]," preferred \
    "'edit':{'changes':{'untitled:a':[" edits "]}}}"

/* What mends the problems a client sends back, of the kinds it asks for; a problem that is not one
 * of this server's gets no answer. A client that cannot take a fix as an edit is told of none. */
static void mending(void)
{
    static const char text[] = "\\paginate(a){\nHello \\strng{you}.\n}\n";
    static const char problem[] = NO_STRNG(RANGE(1, 6, 1, 17));
    static const char *const say_fixes =
        "'id':'start','method':'initialize','params':{'capabilities':{'textDocument':{"
        "'codeAction':{'codeActionLiteralSupport':{'codeActionKind':{'valueSet':['quickfix']}}}}}}";
#define REMOVED \
    FIX("Remove the command and keep its text", "remove-command", NO_STRNG(RANGE(1, 6, 1, 17)), \
        "", EDIT(RANGE(1, 6, 1, 13), "") "," EDIT(RANGE(1, 16, 1, 17), ""))
#define RENAMED \
    FIX("Use \\\\strong", "rename", NO_STRNG(RANGE(1, 6, 1, 17)), "'isPreferred':true,", \
        EDIT(RANGE(1, 7, 1, 12), "strong"))

    static const struct
    {
        const char *id, *kinds, *wanted;
        const char *problems; /* NULL: the one there is. */
    } asked[] = {
        {"any", "", "[" REMOVED "," RENAMED "]", NULL},
        {"every", "''", "[" REMOVED "," RENAMED "]", NULL},
        {"quick fixes", "'refactor','quickfix'", "[" REMOVED "," RENAMED "]", NULL},
        {"one kind", "'quickfix.rename'", "[" RENAMED "]", NULL},
        {"another", "'quickfix.re','refactor'", "[]", NULL},
        {"of nothing", "", "[]", ""},
        {"of others", "", "[]",
         "{'range':" RANGE(
             1, 6, 1, 17) ",'code':2005,'source':'spelling','message':''},"
                          "{'range':" RANGE(
                              1, 6, 1, 17) ",'message':''},"
                                           "{'range':" RANGE(
                                               1, 6, 1, 17) ",'code':'2005','message':''},"
                                                            "{'range':" RANGE(
                                                                9, 6, 9,
                                                                17) ",'code':2005,'message':''},"
                                                                    "{'code':2005,'message':''},7"},
    };

    client c = client_make();
    say(&c, "%s", say_fixes);
    say_open(&c, "untitled:a", text, sizeof(text) - 1);
    for (size_t i = 0; i < COUNT(asked); ++i)
    {
        ask_fixes(&c, asked[i].id, "untitled:a", asked[i].problems ? asked[i].problems : problem,
                  asked[i].kinds);
    }
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    for (size_t i = 0; i < COUNT(asked); ++i)
    {
        expect(asked[i].id, result_of(&c, asked[i].id), asked[i].wanted);
    }
    size_t at = 0;
    size_t length = 0;
    const char *first = next_heard(&c, &at, &length);
    expect("the start of a client that takes fixes", first ? copy_of(first, length) : NULL,
           INITIALIZED_WITH("utf-16", "'codeActionProvider':{'codeActionKinds':['quickfix']},"));
    client_destroy(&c);
    puts("PASS language server: what mends a problem");
}

/* A request that is cancelled while it waits is not answered but with that. */
static void cancelled(void)
{
    client c = client_make();
    c.hurry = 256;
    say_start(&c, NULL, "utf-16");
    say_open(&c, "untitled:a", "\\paginate(a){x}", 15);
    ask(&c, "one", "foldingRange", "untitled:a");
    ask(&c, "two", "foldingRange", "untitled:a");
    say(&c, "'method':'$/cancelRequest','params':{'id':'one'}");
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    static const char *const wanted[] = {
        INITIALIZED("utf-16"), REFUSAL("'one'", -32800, "the request was cancelled"),
        ANSWER("'two'", "[]"), LIST("untitled:a", ""), ANSWER("'end'", "null")};
    expect_heard("a cancelled request", &c, wanted, COUNT(wanted));
    client_destroy(&c);
    puts("PASS language server: a request cancelled while it waits");
}

/* A symbol an outline is to have, and how many others hold it. */
typedef struct symbol
{
    size_t depth;
    const char *name, *detail;
    unsigned kind;
    unsigned whole[4], named[4]; /* Line and character of its start and of its end. */
} symbol;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void add_text(litryn_vector *out, const char *format, ...)
{
    char text[256];
    va_list values;
    va_start(values, format);
    const int length = vsnprintf(text, sizeof(text), format, values);
    va_end(values);
    CHECK(length >= 0 && (size_t)length < sizeof(text));
    CHECK(litryn_vector_append(out, text, (size_t)length) == LITRYN_OK);
}

static void add_range(litryn_vector *out, const unsigned *at)
{
    add_text(out, "{'start':{'line':%u,'character':%u},'end':{'line':%u,'character':%u}}", at[0],
             at[1], at[2], at[3]);
}

/* The answer these symbols make: one within the other, or each by itself. */
static char *symbols_as(const symbol *symbols, size_t count, bool flat)
{
    litryn_vector out;
    CHECK(litryn_vector_init(&out, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    add_text(&out, "[");
    for (size_t i = 0; i < count; ++i)
    {
        const symbol *s = symbols + i;
        const size_t next = i + 1 < count ? symbols[i + 1].depth : 0;
        if (flat)
        {
            add_text(&out,
                     "{'name':'%s','kind':%u,'location':{'uri':'untitled:a','range':", s->name,
                     s->kind);
            add_range(&out, s->whole);
            add_text(&out, "}}%s", i + 1 < count ? "," : "");
            continue;
        }
        add_text(&out, "{'name':'%s','detail':'%s','kind':%u,'range':", s->name, s->detail,
                 s->kind);
        add_range(&out, s->whole);
        add_text(&out, ",'selectionRange':");
        add_range(&out, s->named);
        add_text(&out, ",'children':[");
        for (size_t open = s->depth + 1; open > next; --open)
        {
            add_text(&out, "]}");
        }
        add_text(&out, i + 1 < count && next <= s->depth ? "," : "");
    }
    add_text(&out, "]");
    char *text = copy_of(out.data, out.length);
    litryn_vector_destroy(&out);
    return text;
}

/* The outline and what folds, of a text small enough to count its lines. */
static void outline(void)
{
    static const char text[] =
        "-- A letter,\n"                                               /* 0 */
        "-- short.\n"                                                  /* 1 */
        "\\document(title: \"T\")\n"                                   /* 2 */
        "\\let(gap: 4pt,\n"                                            /* 3 */
        "  deep: black)\n"                                             /* 4 */
        "\\paginate(main){\n"                                          /* 5 */
        "\\heading(one){The \\emph{first}\\footnote{A note.}  part}\n" /* 6 */
        "\n"                                                           /* 7 */
        "\\figure{\\image(\"a.png\")\\caption{A \\{map\\}}}\n"         /* 8 */
        "\n"                                                           /* 9 */
        "\\heading(level: 2){Within}\n"                                /* 10 */
        "\n"                                                           /* 11 */
        "\\table(prices){\\row{\\cell{One}}}\n"                        /* 12 */
        "\n"                                                           /* 13 */
        "\\heading{Re\\-sult \\(x^2\\)}\n"                             /* 14 */
        "}\n"                                                          /* 15 */
        "\\artwork(head){\n"                                           /* 16 */
        "  \\frame(chapter, width: 4mm){\\image(\"a.png\")}\n"         /* 17 */
        "}\n"                                                          /* 18 */
        "\\include(\"two.litryn\")";                                   /* 19 */
    static const symbol symbols[] = {
        {0, "\\\\document", "", 1, {2, 0, 2, 21}, {2, 0, 2, 9}},
        {0, "gap", "\\\\let", 14, {3, 5, 3, 13}, {3, 5, 3, 8}},
        {0, "deep", "\\\\let", 14, {4, 2, 4, 13}, {4, 2, 4, 6}},
        {0, "main", "\\\\paginate", 3, {5, 0, 15, 1}, {5, 10, 5, 14}},
        {1, "The first part", "one", 15, {6, 0, 14, 0}, {6, 0, 6, 55}},
        {2, "A {map}", "", 19, {8, 0, 8, 43}, {8, 0, 8, 43}},
        {2, "Within", "", 15, {10, 0, 14, 0}, {10, 0, 10, 26}},
        {3, "prices", "\\\\table", 18, {12, 0, 12, 32}, {12, 7, 12, 13}},
        {1, "Result x^2", "", 15, {14, 0, 15, 0}, {14, 0, 14, 26}},
        {0, "head", "\\\\artwork", 23, {16, 0, 18, 1}, {16, 9, 16, 13}},
        {1, "chapter", "\\\\frame", 8, {17, 2, 17, 46}, {17, 9, 17, 16}},
        {0, "two.litryn", "\\\\include", 4, {19, 0, 19, 22}, {19, 10, 19, 20}},
    };
    for (int flat = 0; flat < 2; ++flat)
    {
        client c = client_make();
        if (flat)
        {
            say(&c, "'id':'start','method':'initialize','params':{'rootUri':null,"
                    "'capabilities':{}}");
        }
        else
        {
            say_start(&c, NULL, "utf-16");
        }
        say_open(&c, "untitled:a", text, sizeof(text) - 1);
        ask(&c, "outline", "documentSymbol", "untitled:a");
        ask(&c, "folds", "foldingRange", "untitled:a");
        say_end(&c);
        CHECK(run(&c, litryn_allocator_system()) == 0);
        char *wanted = symbols_as(symbols, COUNT(symbols), flat);
        expect(flat ? "an outline of single symbols" : "an outline", result_of(&c, "outline"),
               wanted);
        free(wanted);
        expect("what folds", result_of(&c, "folds"),
               "[{'startLine':0,'endLine':1,'kind':'comment'},{'startLine':5,'endLine':14},"
               "{'startLine':6,'endLine':13},{'startLine':10,'endLine':13},"
               "{'startLine':16,'endLine':17}]");
        client_destroy(&c);
    }
    puts("PASS language server: an outline and what folds, worked out by hand");
}

/* Where characters are counted: past two of more than one unit, after each kind of line end. */
static void places(void)
{
    static const char text[] =
        "\\paginate(m){\r\xc3\xa9\xf0\x9f\x98\x80 \\strng{a}\r\n\\strng{b}\n}";
    static const char *const wanted[2][4] = {
        {INITIALIZED("utf-16"),
         LIST("untitled:a", NO_STRNG(RANGE(1, 4, 1, 13)) "," NO_STRNG(RANGE(2, 0, 2, 9))),
         LIST("untitled:a", NO_STRNG(RANGE(2, 0, 2, 9))), ANSWER("'end'", "null")},
        {INITIALIZED("utf-8"),
         LIST("untitled:a", NO_STRNG(RANGE(1, 7, 1, 16)) "," NO_STRNG(RANGE(2, 0, 2, 9))),
         LIST("untitled:a", NO_STRNG(RANGE(2, 0, 2, 9))), ANSWER("'end'", "null")}};
    for (size_t k = 0; k < 2; ++k)
    {
        client c = client_make();
        const size_t start = k ? 7 : 4;
        say_start(&c, NULL, k ? "utf-8" : "utf-16");
        say_open(&c, "untitled:a", text, sizeof(text) - 1);
        /* The range starts within the pair of units, or of bytes, that make one character, and
         * so before that. */
        say_change(&c, "untitled:a", 2, &(change){{1, start - 2}, {1, start + 9}, "", 0}, 1);
        say_end(&c);
        CHECK(run(&c, litryn_allocator_system()) == 0);
        expect_heard("places", &c, wanted[k], COUNT(wanted[k]));
        client_destroy(&c);
    }
    puts("PASS language server: places counted in UTF-16 and in bytes, after LF, CRLF and CR");
}

/* A call that is still being written: only that is told of it, as syntax finds it, and nothing once
 * it is whole. */
static void unfinished(void)
{
    static const struct
    {
        const char *before, *rest, *after;
    } texts[] = {
        {"\\style(quiet, font-size: 9pt)\n\\paginate(a){\\block(style: ", "quiet", "){x}}\n"},
        {"\\style(quiet, font-size: 9pt)\n\\paginate(a, text-style: ", "quiet", "){x}\n"},
        {"\\paginate(a){\\color(r: 9, g: ", "80", ", b: 7){x}}\n"},
        {"\\page(p){\\frame(", "f", ", x: 1in, y: 1in, width: 1in, height: 1in){x}}\n"},
        {"\\page(p){\\rectangle(x: 1in", ", y: 1in, width: 1in, height: 1in, fill: black)}", ""},
        {"\\page(p){\\rectangle(x: 1in, y: 1in, width: 1in, height: 1in, stroke: (top: (paint: "
         "black, ",
         "width", ": 2pt)))}\n"},
        {"\\let(", "rule", ": \\tint(black, amount: 9%))\n"},
        {"\\let(rule: \\tint(", "black", ", amount: 9%))\n"}};

    for (size_t i = 0; i < 2 * COUNT(texts); ++i)
    {
        char text[512];
        size_t told = 0;
        client c = client_make();
        (void)snprintf(text, sizeof(text), "%s%s%s", texts[i / 2].before,
                       i % 2 ? texts[i / 2].rest : "", texts[i / 2].after);
        say_start(&c, NULL, "utf-8");
        say_open(&c, "untitled:a", text, strlen(text));
        say_end(&c);
        CHECK(run(&c, litryn_allocator_system()) == 0);
        char *list = list_of(&c, "untitled:a", NULL);
        size_t others = 0;
        for (const char *at = list; at && (at = strstr(at, "\"code\":"));)
        {
            at += strlen("\"code\":");
            const unsigned long code = strtoul(at, NULL, 10);
            told += code < 1000;
            others += code >= 1000 && code < 4000; /* A style nothing uses yet is a warning. */
        }
        if (others || (i % 2 ? told : !told))
        {
            fprintf(stderr, "%s: %s\n", text, list ? list : "nothing");
            exit(EXIT_FAILURE);
        }
        free(list);
        client_destroy(&c);
    }
    puts("PASS language server: of a call that is not finished only that is told");
}

/* The name of the first call of the outline `id`, for the caller to free. */
static char *name_in(const client *c, const char *id)
{
    static const char field[] = "[{\"name\":\"";
    char *outline = result_of(c, id);
    CHECK(outline && !strncmp(outline, field, sizeof(field) - 1));
    const char *name = outline + sizeof(field) - 1;
    char *out = copy_of(name, strcspn(name, "\""));
    free(outline);
    return out;
}

/* Changes as clients write them, read from the name of a story. */
static void changes(void)
{
    static const struct
    {
        const char *name; /* What it is after them. */
        change changes[3];
        size_t count;
    } rows[] = {{"abXc", {{{0, 9}, {0, 9}, "X", 1}}, 1},
                /* Each is of the text the one before it left. */
                {"Yabc", {{{0, 7}, {0, 7}, "XY", 2}, {{0, 7}, {0, 8}, "", 0}}, 2},
                /* Three carets, the last one first; and two at one place. */
                {"XaXbXc",
                 {{{0, 9}, {0, 9}, "X", 1}, {{0, 8}, {0, 8}, "X", 1}, {{0, 7}, {0, 7}, "X", 1}},
                 3},
                {"YXabc", {{{0, 7}, {0, 7}, "X", 1}, {{0, 7}, {0, 7}, "Y", 1}}, 2},
                /* The second lies where the first has moved the text. */
                {"aZc", {{{0, 8}, {0, 9}, "XY", 2}, {{0, 8}, {0, 10}, "Z", 1}}, 2},
                /* Past the end of a line is its end, and past the last line the end of the text. */
                {"abc", {{{0, 99}, {0, 99}, "\n\\story(d){}", 12}, {{0, 14}, {7, 3}, "", 0}}, 2}};

    client c = client_make();
    say_start(&c, NULL, "utf-16");
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        char id[16];
        (void)snprintf(id, sizeof(id), "%zu", i);
        say_open(&c, "untitled:a", "\\story(abc){x}", 14);
        say_change(&c, "untitled:a", 2, rows[i].changes, rows[i].count);
        ask(&c, id, "documentSymbol", "untitled:a");
    }
    say(&c, "'method':'textDocument/didChange','params':{'textDocument':{'uri':'untitled:a'},"
            "'contentChanges':[{'text':'\\\\story(whole){}'}]}");
    ask(&c, "whole", "documentSymbol", "untitled:a");
    /* One that begins after its end cannot be made: the text is not followed any more. */
    say_change(&c, "untitled:a", 3, &(change){{0, 5}, {0, 4}, "", 0}, 1);
    ask(&c, "closed", "documentSymbol", "untitled:a");
    say_open(&c, "untitled:a", "\\story(new){}", 13);
    ask(&c, "new", "documentSymbol", "untitled:a");
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        char id[16];
        (void)snprintf(id, sizeof(id), "%zu", i);
        expect("a change", name_in(&c, id), rows[i].name);
    }
    expect("a whole text", name_in(&c, "whole"), "whole");
    CHECK(!result_of(&c, "closed"));
    expect("a text opened again", name_in(&c, "new"), "new");
    client_destroy(&c);
    puts("PASS language server: changes as clients write them, worked out by hand");
}

/* The place of a byte of a text as its client counts it, read from the start of the text. */
static place place_of(const char *text, size_t at, bool utf8)
{
    place p = {0};
    for (size_t i = 0; i < at; ++i)
    {
        const unsigned char c = (unsigned char)text[i];
        if (c == '\n' || (c == '\r' && text[i + 1] != '\n'))
        {
            p = (place){.line = p.line + 1};
        }
        else if (utf8 || (c & 0xc0) != 0x80)
        {
            p.character += !utf8 && c >= 0xf0 ? 2 : 1;
        }
    }
    return p;
}

/* A byte of a text where a client can have its caret, at or before `at`. */
static size_t caret_at(const litryn_vector *text, size_t at)
{
    const char *bytes = text->data;
    while (
        at && at < text->length &&
        (((unsigned char)bytes[at] & 0xc0) == 0x80 || (bytes[at] == '\n' && bytes[at - 1] == '\r')))
    {
        --at;
    }
    return at;
}

/* A file a client has open in a test of many edits: its text as it goes, and at each round. */
typedef struct edited
{
    const char *uri;
    litryn_vector text;
    litryn_vector rounds; /* char * */
} edited;

static void replace(litryn_vector *text, size_t at, size_t gone, const char *with, size_t length)
{
    const size_t rest = text->length - at - gone;
    CHECK(litryn_vector_reserve(text, text->length + length + 1) == LITRYN_OK);
    char *bytes = text->data;
    memmove(bytes + at + length, bytes + at + gone, rest);
    if (length)
    {
        memcpy(bytes + at, with, length);
    }
    text->length = at + length + rest;
    bytes[text->length] = 0;
}

/* One or more random changes of a file, said and made. */
static void edit_at_random(client *c, edited *file, unsigned *seed, bool utf8, size_t version)
{
    static const char *const pieces[] = {"a",
                                         " ",
                                         "\n",
                                         "\n\n",
                                         "\r\n",
                                         "\r",
                                         "{",
                                         "}",
                                         "(",
                                         ")",
                                         "\\",
                                         "\"",
                                         ",",
                                         ":",
                                         "[[",
                                         "]]",
                                         "--",
                                         "\xc3\xa9",
                                         "\xf0\x9f\x98\x80",
                                         "\\strong{x}",
                                         "\\strng{x}",
                                         "\\format(font-weight: bold){y}",
                                         "\\format(font-weigt: bold, font-family: \"Tines\"){w}",
                                         "\\figure{\\captoin{c}",
                                         "\\rwo{",
                                         "\\caption{d}",
                                         "\n\\heading{New}\n",
                                         "\\paginate(p){",
                                         "\\style(s, italic: true)\n",
                                         "\\ref(s)",
                                         "\\include(\"a.litryn\")\n",
                                         "\\let(q: 3pt)\n",
                                         "\\footnote{z}",
                                         "\\verb{",
                                         "\\document(size: a5)\n",
                                         "\xef\xbf\xbd"};
    change made[3];
    char *copies[3] = {0};
    const size_t count = 1 + roll(seed) % COUNT(made);
    const char *bytes = file->text.data;
    for (size_t i = 0; i < count; ++i)
    {
        size_t start = caret_at(&file->text, roll(seed) % (file->text.length + 1));
        const size_t most = roll(seed) % 4 ? 3 : 90;
        const size_t end = caret_at(
            &file->text,
            start + (roll(seed) % 2 ? 0 : roll(seed) % most % (file->text.length - start + 1)));
        start = end < start ? end : start;
        const char *with = pieces[roll(seed) % COUNT(pieces)];
        size_t length = strlen(with);
        if (roll(seed) % 5 == 0)
        {
            /* Some of the text itself. */
            const size_t from = caret_at(&file->text, roll(seed) % (file->text.length + 1));
            const size_t to =
                caret_at(&file->text, from + roll(seed) % (file->text.length - from + 1) % 200);
            with = bytes + from;
            length = to > from ? to - from : 0;
        }
        length = roll(seed) % 4 ? length : 0;
        copies[i] = copy_of(with, length);
        made[i] =
            (change){place_of(bytes, start, utf8), place_of(bytes, end, utf8), copies[i], length};
        replace(&file->text, start, end - start, copies[i], length);
        bytes = file->text.data;
    }
    say_change(c, file->uri, version, made, count);
    for (size_t i = 0; i < count; ++i)
    {
        free(copies[i]);
    }
}

/* Where a client has its caret in a text it asks about: after a mark a name can follow. */
static place caret_in(const char *text, size_t f, size_t round, bool utf8)
{
    unsigned dice = (unsigned)(round * 64 + f);
    size_t at = roll(&dice) % (strlen(text) + 1);
    at += strcspn(text + at, "\\(,:");
    at += text[at] != 0;
    for (unsigned more = roll(&dice) % 4; more && text[at] >= 'a' && text[at] <= 'z'; --more)
    {
        ++at;
    }
    return place_of(text, at, utf8);
}

/* What is asked of a text, as the protocol calls it, and what each answer is compared by. */
static const struct question
{
    const char *method, *id;
} questions[] = {{"documentSymbol", "outline"}, {"foldingRange", "folds"},
                 {"completion", "offers"},      {"hover", "name"},
                 {"definition", "declared"},    {"signatureHelp", "call"}};

/* Asks everything of file `f` at a round, whose text is `text`. */
static void ask_all(client *c, const char *uri, const char *text, size_t f, size_t round, bool utf8)
{
    char id[48];
    for (size_t k = 0; k < COUNT(questions); ++k)
    {
        (void)snprintf(id, sizeof(id), "%s-%zu-%zu", questions[k].id, f, round);
        ask_at(c, id, questions[k].method, uri, caret_in(text, f, round, utf8));
    }
}

/* Reads a list of offers, their places in its order taken out. */
static size_t read_offers(char *result, litryn_json *out)
{
    static const char order[] = "\"sortText\":\"";
    for (char *at = result; (at = strstr(at, order)) != NULL;)
    {
        at += sizeof(order) - 1;
        memset(at, '0', strspn(at, "0123456789"));
    }
    CHECK(litryn_json_read(litryn_allocator_system(), result, strlen(result), out) == LITRYN_OK);
    return litryn_json_member(out, 0, "items");
}

/* Whether each of the offers `wanted` is among those `said`, or is a command where these have
 * others: the body of one that is known from before may take fewer. Both are changed. */
static bool offers_hold(char *said, char *wanted)
{
    const size_t command_kind = 3; /* The protocol's CompletionItemKind.Function. */
    litryn_json all;
    litryn_json few;
    const size_t in = read_offers(said, &all);
    const size_t these = read_offers(wanted, &few);
    const litryn_json_value *a = all.values.data;
    const litryn_json_value *w = few.values.data;
    size_t found = 0;
    bool hold = true;
    for (size_t i = litryn_json_first(&few, these); hold && i != LITRYN_JSON_NONE;
         i = litryn_json_next(&few, these, i))
    {
        size_t at = litryn_json_first(&all, in);
        while (at != LITRYN_JSON_NONE &&
               (a[at].length != w[i].length ||
                memcmp(said + a[at].start, wanted + w[i].start, w[i].length) != 0))
        {
            at = litryn_json_next(&all, in, at);
        }
        size_t kind = 0;
        found += at != LITRYN_JSON_NONE;
        hold = at != LITRYN_JSON_NONE ||
               (litryn_json_whole(&few, litryn_json_member(&few, i, "kind"), &kind) &&
                kind == command_kind);
    }
    hold = hold && (found == w[these].count || a[in].count > found);
    litryn_json_destroy(&all);
    litryn_json_destroy(&few);
    return hold;
}

/* Whether a session that knows names from before, while a text cannot be read whole, may have said
 * this where one that opens the text says what is `wanted`: it offers that and more, or what the
 * body of a command takes that the other does not know, says what a word names where the other says
 * what may stand there, or nothing, and where that is declared where the other knows no option to
 * look for it by. Both are changed. */
static bool knows_more(const char *what, char *said, char *wanted)
{
    if (!strcmp(what, "offers"))
    {
        return offers_hold(said, wanted);
    }
    if (!strcmp(what, "declared"))
    {
        return !strcmp(wanted, "null");
    }
    const char *word = strstr(said, "\"range\":");
    const char *same = strstr(wanted, "\"range\":");
    return (!strcmp(what, "name") || !strcmp(what, "call")) &&
           (!strcmp(wanted, "null") || (word && same && !strcmp(word, same)));
}

/* What a session of many edits said of its files at a round, against one that opens them all as
 * they then were: the answers to all that is asked, and, unless `before` is NULL, what is wrong as
 * last heard before the answer to that. */
static void compare_round(const client *c, const char *root, bool utf8, const edited *files,
                          size_t count, size_t round, const char *before)
{
    char id[48];
    client fresh = client_make();
    bool whole = true;
    say_start(&fresh, root, utf8 ? "utf-8" : "utf-16");
    for (size_t f = 0; f < count; ++f)
    {
        const char *text = ((char *const *)files[f].rounds.data)[round];
        say_open(&fresh, files[f].uri, text, strlen(text));
    }
    fresh.at_once = fresh.ends.length; /* None is read beside another as its file has that. */
    for (size_t f = 0; f < count; ++f)
    {
        ask_all(&fresh, files[f].uri, ((char *const *)files[f].rounds.data)[round], f, round, utf8);
    }
    say_end(&fresh);
    CHECK(run(&fresh, litryn_allocator_system()) == 0);
    for (size_t f = 0; f < count; ++f)
    {
        char *wrong = list_of(&fresh, files[f].uri, NULL);
        whole = whole && wrong && !strcmp(wrong, "[]");
        free(wrong);
    }
    for (size_t f = 0; f < count; ++f)
    {
        for (size_t k = 0; k < COUNT(questions) + (before ? 1 : 0); ++k)
        {
            const bool list = k == COUNT(questions);
            const char *what = list ? "list" : questions[k].id;
            (void)snprintf(id, sizeof(id), "%s-%zu-%zu", what, f, round);
            char *wanted = list ? list_of(&fresh, files[f].uri, NULL) : result_of(&fresh, id);
            char *said = list ? list_of(c, files[f].uri, before) : result_of(c, id);
            bool same = wanted && said && !strcmp(wanted, said);
            same = same || (!whole && wanted && said && knows_more(what, said, wanted));
            if (!same)
            {
                fprintf(stderr, "%s: %s after round %zu, a hurry of %u\n", files[f].uri, what,
                        round, c->hurry);
                char *refused = said ? NULL : answer_of(c, id, error_path);
                fprintf(stderr, "  edited %s\n  opened %s\n%s\n",
                        said      ? said
                        : refused ? refused
                                  : "nothing",
                        wanted ? wanted : "nothing", ((char *const *)files[f].rounds.data)[round]);
                exit(EXIT_FAILURE);
            }
            free(said);
            free(wanted);
        }
    }
    client_destroy(&fresh);
}

/* Files of the examples in one session, edited at random, by a client that waits until the server
 * has nothing left to do, and by one that does not. What the server gives back it gets again at
 * once, so that what is new stands where what it takes the place of stood. */
static void edited_as_opened(const char *root, const char *const *paths, size_t count,
                             size_t rounds, unsigned seed)
{
    static test_allocation freed[1 << 10];
    test_recycler recycler = {
        .under = litryn_allocator_system(), .held = freed, .room = COUNT(freed)};
    edited files[2];
    char uris[2][4200];
    CHECK(count <= COUNT(files));
    for (unsigned hurry = 0; hurry <= 160; hurry += 80)
    {
        const bool utf8 = seed % 2;
        client c = client_make();
        c.hurry = hurry;
        c.seed = seed;
        unsigned dice = seed;
        say_start(&c, root, utf8 ? "utf-8" : "utf-16");
        for (size_t f = 0; f < count; ++f)
        {
            (void)snprintf(uris[f], sizeof(uris[f]), FILE_URI "%s", paths[f]);
            files[f].uri = uris[f];
            CHECK(litryn_platform_read_file(litryn_allocator_system(), paths[f], SIZE_MAX,
                                            &files[f].text, NULL) == LITRYN_OK);
            replace(&files[f].text, files[f].text.length, 0, "", 0);
            CHECK(litryn_vector_init(&files[f].rounds, litryn_allocator_system(), sizeof(char *),
                                     _Alignof(char *)) == LITRYN_OK);
            say_open(&c, files[f].uri, files[f].text.data, files[f].text.length);
        }
        for (size_t round = 0; round < rounds; ++round)
        {
            for (size_t f = 0; f < count; ++f)
            {
                if (count == 1 || roll(&dice) % 2)
                {
                    edit_at_random(&c, files + f, &dice, utf8, round + 2);
                }
                char *copy = copy_of(files[f].text.data, files[f].text.length);
                CHECK(litryn_vector_append(&files[f].rounds, &copy, 1) == LITRYN_OK);
            }
            for (size_t f = 0; f < count; ++f)
            {
                ask_all(&c, files[f].uri, files[f].text.data, f, round, utf8);
            }
        }
        say_end(&c);
        CHECK(run(&c, test_recycler_make(&recycler)) == 0);
        test_recycler_release(&recycler);
        for (size_t round = 0; round < rounds; ++round)
        {
            char id[48];
            (void)snprintf(id, sizeof(id), "outline-0-%zu", round);
            compare_round(&c, root, utf8, files, count, round,
                          !hurry                ? id
                          : round + 1 == rounds ? "end"
                                                : NULL);
        }
        for (size_t f = 0; f < count; ++f)
        {
            for (size_t i = 0; i < files[f].rounds.length; ++i)
            {
                free(((char **)files[f].rounds.data)[i]);
            }
            litryn_vector_destroy(&files[f].rounds);
            litryn_vector_destroy(&files[f].text);
        }
        client_destroy(&c);
    }
}

#define EXAMPLES LITRYN_TEST_ROOT "/examples"

static void many_edits(void)
{
    static const struct
    {
        const char *root;
        const char *paths[2];
        size_t count;
    } sessions[] = {
        {EXAMPLES "/book", {EXAMPLES "/book/chapters/one.litryn"}, 1},
        {EXAMPLES "/book",
         {EXAMPLES "/book/chapters/one.litryn", EXAMPLES "/book/chapters/two.litryn"},
         2},
        {EXAMPLES "/book", {EXAMPLES "/book/book.litryn", EXAMPLES "/book/chapters/two.litryn"}, 2},
        {EXAMPLES "/house-style",
         {EXAMPLES "/house-style/report.litryn", EXAMPLES "/house-style/styles/house.litryn"},
         2},
        {EXAMPLES, {EXAMPLES "/tables.litryn"}, 1},
        {EXAMPLES, {EXAMPLES "/running-heads.litryn"}, 1},
        {EXAMPLES, {EXAMPLES "/declared-commands.litryn"}, 1},
        {EXAMPLES, {EXAMPLES "/footnotes.litryn"}, 1},
        {EXAMPLES, {EXAMPLES "/multilingual.litryn"}, 1},
        {EXAMPLES, {EXAMPLES "/line-endings.litryn"}, 1},
        {EXAMPLES, {EXAMPLES "/maths.litryn"}, 1}};

    const size_t rounds = test_size_reduced() ? 6 : 40;
    for (size_t i = 0; i < COUNT(sessions); ++i)
    {
        edited_as_opened(sessions[i].root, sessions[i].paths, sessions[i].count, rounds,
                         20261225u + (unsigned)i);
    }
    puts("PASS language server: after every edit what a session that opens the text then says");
}

/* A chapter opened by itself is part of the book beside it: what is wrong between its files is told
 * where it is, of the texts the client has and the files it has not, and again of the disk's once
 * a text is closed. */
static void book(void)
{
#define BOOK EXAMPLES "/book/book.litryn"
#define ONE EXAMPLES "/book/chapters/one.litryn"
#define TWO EXAMPLES "/book/chapters/two.litryn"
#define NO_TARGET(name, range) \
    PROBLEM(range, 2001, \
            "nothing has this id: give " \
            "the target this id, or name an existing one (" name ")")
    static const char one[] = "\\paginate(river){\n\\heading(weir){Weir}\n\n\\ref(tide)\n}\n";
    static const char two[] = "\\paginate(estuary){\n\\heading(tide){Tide}\n\n\\ref(weir)\n}\n";
    static const char main[] = "\\include(\"chapters/one.litryn\")\n";
    client c = client_make();
    say_start(&c, EXAMPLES "/book", "utf-16");
    say_open(&c, FILE_URI ONE, one, sizeof(one) - 1);
    ask(&c, "alone", "foldingRange", FILE_URI ONE);
    say_open(&c, FILE_URI TWO, two, sizeof(two) - 1);
    ask(&c, "both", "foldingRange", FILE_URI ONE);
    /* The tide is called ebb: nothing of the book is called tide. */
    say_change(&c, FILE_URI TWO, 2, &(change){{1, 9}, {1, 13}, "ebb", 3}, 1);
    ask(&c, "ebb", "foldingRange", FILE_URI ONE);
    say_change(&c, FILE_URI ONE, 2, &(change){{3, 5}, {3, 9}, "ebb", 3}, 1);
    ask(&c, "both ebb", "foldingRange", FILE_URI ONE);
    say(&c, "'method':'textDocument/didClose','params':{'textDocument':{'uri':'" FILE_URI "%s'}}",
        TWO);
    ask(&c, "closed", "foldingRange", FILE_URI ONE);
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);

    static const struct
    {
        const char *when, *one, *two, *book; /* What is wrong; NULL while nothing was told. */
    } rows[] = {{"alone", "[]", NULL, NULL},
                {"both", "[]", "[]", NULL},
                {"ebb", "[" NO_TARGET("tide", RANGE(3, 0, 3, 10)) "]", "[]",
                 "[" NO_TARGET("tide", RANGE(12, 78, 12, 88)) "]"},
                {"both ebb", "[]", "[]", "[" NO_TARGET("tide", RANGE(12, 78, 12, 88)) "]"},
                {"closed", "[" NO_TARGET("ebb", RANGE(3, 0, 3, 9)) "]", "[]", "[]"}};

    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        const char *const files[] = {FILE_URI ONE, FILE_URI TWO, FILE_URI BOOK};
        const char *const wanted[] = {rows[i].one, rows[i].two, rows[i].book};
        for (size_t f = 0; f < COUNT(files); ++f)
        {
            char *said = list_of(&c, files[f], rows[i].when);
            if (wanted[f] || said)
            {
                expect(rows[i].when, said, wanted[f] ? wanted[f] : "");
            }
        }
    }
    client_destroy(&c);

    /* With no folder open only the chapter's own is looked in, where no main file is: the names it
     * takes from the book are told as declared nowhere, and once why; a setting names the file. */
    static const char *const why =
        "{'jsonrpc':'2.0','method':'window/showMessage','params':{'type':3,'message':'" ONE
        " uses names it does not declare: if it is part of a larger document, open the main file "
        "of that one too, or name it in the setting `litryn.main`'}}";
    const char *const heard[] = {INITIALIZED("utf-16"),
                                 LIST(FILE_URI ONE, NO_TARGET("tide", RANGE(3, 0, 3, 10))),
                                 why,
                                 LIST(FILE_URI ONE, ""),
                                 LIST(FILE_URI ONE, NO_TARGET("tide", RANGE(3, 0, 3, 10))),
                                 ANSWER("'end'", "null")};
    c = client_make();
    say_start(&c, NULL, "utf-16");
    say_open(&c, FILE_URI ONE, one, sizeof(one) - 1);
    say(&c,
        "'method':'workspace/didChangeConfiguration','params':{'settings':{'litryn':"
        "{'main':'%s'}}}",
        BOOK);
    say(&c, "'method':'workspace/didChangeConfiguration','params':{'settings':{}}");
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    expect_heard("a chapter by itself", &c, heard, COUNT(heard));
    client_destroy(&c);

    /* What a question had read first, the text and which document it is part of, is told too. */
    c = client_make();
    c.hurry = 256;
    say_start(&c, EXAMPLES "/book", "utf-16");
    say_open(&c, FILE_URI BOOK, main, sizeof(main) - 1);
    say_open(&c, FILE_URI ONE, one, sizeof(one) - 1);
    ask_at(&c, "offers", "completion", FILE_URI ONE, (place){3, 5});
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    expect("told once asked", list_of(&c, FILE_URI ONE, NULL),
           "[" NO_TARGET("tide", RANGE(3, 0, 3, 10)) "]");
    client_destroy(&c);

    /* What is wrong with an \\include is the same whichever file was written in last. */
    static const char astray[] =
        "\\include(\"chapters/two.litryn\")\n\\include(\"../one.litryn\")\n";
    static const char no_path[] =
        "[" PROBLEM(RANGE(1, 0, 1, 25), 3001,
                    "a library path is relative, inside the project, with no `..` or backslash, "
                    "and ends in .litryn: put the library inside the project and name its path "
                    "from there") "]";
    c = client_make();
    say_start(&c, EXAMPLES "/book", "utf-16");
    say_open(&c, FILE_URI BOOK, astray, sizeof(astray) - 1);
    say_open(&c, FILE_URI TWO, two, sizeof(two) - 1);
    ask(&c, "none written in", "foldingRange", FILE_URI BOOK);
    say_change(&c, FILE_URI TWO, 2, &(change){{1, 9}, {1, 13}, "ebb", 3}, 1);
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    expect("none written in", list_of(&c, FILE_URI BOOK, "none written in"), no_path);
    expect("the other written in", list_of(&c, FILE_URI BOOK, NULL), no_path);
    client_destroy(&c);

    /* A name leads into the book's other files, whether the client has them or the disk does. */
    static const struct
    {
        const char *name, *uri, *range;
    } places[] = {{"own", FILE_URI ONE, RANGE(1, 9, 1, 13)},
                  {"open", FILE_URI TWO, RANGE(1, 9, 1, 13)},
                  {"on the disk", FILE_URI BOOK, RANGE(9, 9, 9, 17)}};

    static const char asking[] = "\\paginate(river){\n\\heading(weir){Weir}\n\n"
                                 "\\ref(weir) \\ref(tide) \\ref(contents) \\ref(ebb)\n}\n";
    c = client_make();
    say_start(&c, EXAMPLES "/book", "utf-16");
    say_open(&c, FILE_URI ONE, asking, sizeof(asking) - 1);
    say_open(&c, FILE_URI TWO, two, sizeof(two) - 1);
    ask_at(&c, "own", "definition", FILE_URI ONE, (place){3, 5});
    ask_at(&c, "open", "definition", FILE_URI ONE, (place){3, 18});
    ask_at(&c, "on the disk", "definition", FILE_URI ONE, (place){3, 28});
    ask_at(&c, "nowhere", "definition", FILE_URI ONE, (place){3, 43});
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    for (size_t i = 0; i < COUNT(places); ++i)
    {
        char uri[4200];
        char wanted[4400];
        char *said = result_of(&c, places[i].name);
        const char *told = said ? strstr(said, "file:") : NULL;
        const size_t length = told ? strcspn(told, "\"") : 0;
        CHECK((size_t)snprintf(uri, sizeof(uri), "%.*s", (int)length, told ? told : "") <
              sizeof(uri));
        CHECK(same_file(uri, places[i].uri));
        (void)snprintf(wanted, sizeof(wanted), "[{'uri':'%s','range':%s}]", uri, places[i].range);
        expect(places[i].name, said, wanted);
    }
    expect("nowhere", result_of(&c, "nowhere"), "null");
    client_destroy(&c);
    puts("PASS language server: a book's files, open and on the disk, and a chapter by itself");
}

/* Whether the client heard these bytes. */
static bool heard(const client *c, const char *bytes)
{
    const size_t length = strlen(bytes);
    const char *all = c->heard.data;
    for (size_t at = 0; at + length <= c->heard.length; ++at)
    {
        if (!memcmp(all + at, bytes, length))
        {
            return true;
        }
    }
    return false;
}

/* A family that a `font-family` names and there is not is told at that name, whether text uses it
 * or not; one the document declares, the default one and the catalogue's are there. */
static void families(void)
{
#define HERE FILE_URI EXAMPLES "/mixed-publication/families.litryn"
#define PART FILE_URI EXAMPLES "/mixed-publication/families-part.litryn"
#define NO_FAMILY(range, close) \
    PROBLEM(range, 3421, \
            "missing font: no font here has this family, this weight or style of it, or this " \
            "character: declare one with \\\\font, or name a family of the catalogue" close)
    static const char text[] =
        "\\font(\"Own\", file: \"fonts/Tinos-Regular.ttf\")\n"
        "\\style(quiet, font-family: [\"Owm\", \"Own\", \"Tinos\"])\n"
        "\\paginate(a, text-style: quiet){\\format(font-family: \"Inter\"){A} "
        "\\format(font-family: \"Intre\"){B}}\n";

    static const struct
    {
        const char *when, *wanted;
        change made; /* What is written then. */
    } rows[] = {
        {"opened",
         "[" NO_FAMILY(RANGE(1, 28, 1, 33), "; did you mean `Own`?") "," NO_FAMILY(
             RANGE(2, 86, 2, 93), "; did you mean `Inter`?") "]",
         {{1, 31}, {1, 32}, "n", 1}},
        {"declared",
         "[" NO_FAMILY(RANGE(2, 86, 2, 93), "; did you mean `Inter`?") "]",
         {{2, 90}, {2, 92}, "er", 2}},
        {"mended", "[]", {{0, 7}, {0, 10}, "Mine", 4}},
        {"renamed",
         "[" NO_FAMILY(RANGE(1, 28, 1, 33), "") "," NO_FAMILY(RANGE(1, 35, 1, 40), "") "]",
         {{0}, {0}, "", 0}},
    };

    client c = client_make();
    say_start(&c, NULL, "utf-16");
    say_open(&c, HERE, text, sizeof(text) - 1);
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        ask(&c, rows[i].when, "foldingRange", HERE);
        if (i + 1 < COUNT(rows))
        {
            say_change(&c, HERE, i + 2, &rows[i].made, 1);
        }
    }
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    for (size_t i = 0; i < COUNT(rows); ++i)
    {
        expect(rows[i].when, list_of(&c, HERE, rows[i].when), rows[i].wanted);
    }
    client_destroy(&c);

    /* One that another file of the book names is told in that file. */
    static const char main[] = "\\font(\"Own\", file: \"fonts/Tinos-Regular.ttf\")\n"
                               "\\include(\"families-part.litryn\")\n";
    static const char part[] = "\\paginate(a){\\format(font-family: [\"Own\", \"Intre\"]){A}}\n";
    c = client_make();
    say_start(&c, NULL, "utf-16");
    say_open(&c, HERE, main, sizeof(main) - 1);
    say_open(&c, PART, part, sizeof(part) - 1);
    ask(&c, "opened", "foldingRange", PART);
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    expect("part", list_of(&c, PART, "opened"),
           "[" NO_FAMILY(RANGE(0, 42, 0, 49), "; did you mean `Inter`?") "]");
    client_destroy(&c);
#undef HERE
#undef PART
#undef NO_FAMILY
    puts("PASS language server: a font family there is not, where it is named");
}

/* A text by itself, open in no client: its file and the document it is, or is part of. It stays
 * where it is. */
typedef struct opened
{
    litryn_language_files files;
    litryn_language_file *file;
    litryn_language_project *project;
} opened;

/* As part of the document whose main file is at `main`, NULL for itself. */
static void open_in(opened *o, litryn_allocator allocator, const char *uri, const char *main,
                    const litryn_vector *text)
{
    CHECK(litryn_language_files_init(&o->files, allocator) == LITRYN_OK);
    CHECK(litryn_language_file_named(&o->files, uri, &o->file) == LITRYN_OK &&
          litryn_language_file_open(&o->files, o->file, uri, text->data, text->length) ==
              LITRYN_OK);
    litryn_language_file *whole = o->file;
    CHECK(!main || litryn_language_file_at(&o->files, main, &whole) == LITRYN_OK);
    CHECK(litryn_language_project_create(allocator, &o->files, whole, &o->project) == LITRYN_OK);
}

static void open_text(opened *o, litryn_allocator allocator, const litryn_vector *text)
{
    open_in(o, allocator, "untitled:a", NULL, text);
}

static void close_text(opened *o)
{
    litryn_language_project_destroy(o->project);
    litryn_language_files_destroy(&o->files);
}

/* What is wrong in it once there is nothing left to do. */
static char *wrong_in(const opened *o)
{
    litryn_vector list;
    bool news = false;
    CHECK(litryn_language_project_read(o->project) == LITRYN_OK);
    while (litryn_language_project_waiting(o->project))
    {
        CHECK(litryn_language_project_go_on(o->project, &news) == LITRYN_OK);
    }
    CHECK(litryn_vector_init(&list, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    litryn_json_writer writer = {.out = &list, .limit = SIZE_MAX};
    CHECK(litryn_language_project_tell(o->project, o->file, LITRYN_LINE_UTF8, &writer) ==
          LITRYN_OK);
    char *said = copy_of(list.data, list.length);
    litryn_vector_destroy(&list);
    return said;
}

/* An edit made in a text that is open and in its copy. */
static void edit_text(opened *o, litryn_vector *text, const litryn_source_edit *edits, size_t count)
{
    bool made = false;
    CHECK(litryn_language_file_edit(o->file, edits, count, &made) == LITRYN_OK);
    if (made)
    {
        litryn_language_project_touch(o->project, o->file, &o->file->text.edited);
    }
    for (size_t i = count; i-- > 0;)
    {
        replace(text, edits[i].start, edits[i].delete_length, edits[i].insert,
                edits[i].insert_length);
    }
}

/* What is wrong in it, which is what is wrong in the same text just opened. */
static char *wrong_as_opened(const opened *o, const litryn_vector *text, const char *what)
{
    opened afresh;
    const litryn_language_file *main = litryn_language_project_main(o->project);
    open_in(&afresh, litryn_allocator_system(), o->file->uri, main == o->file ? NULL : main->path,
            text);
    char *said = wrong_in(o);
    char *wanted = wrong_in(&afresh);
    if (strcmp(said, wanted) != 0)
    {
        fprintf(stderr, "%s\n  edited %s\n  opened %s\n%s\n", what, said, wanted,
                (const char *)text->data);
        exit(EXIT_FAILURE);
    }
    free(wanted);
    close_text(&afresh);
    return said;
}

/* How much was done for a text so far. */
typedef struct done
{
    size_t looked, graphs, evaluated, whole;
} done;

static done done_for(const opened *o)
{
    done d = {.looked = litryn_language_project_looked(o->project),
              .graphs = litryn_language_project_graphs(o->project)};
    d.evaluated = litryn_language_project_evaluated(o->project, &d.whole);
    return d;
}

/* The place of a problem is looked at once for what it may mean, not at every letter: again where
 * its paragraph is written in, and all of them where a name changes. The document is read whole for
 * its graph only where what it declares changes, and then alone is a text evaluated whole; one that
 * is not written in is not evaluated. */
static void written_in(void)
{
    enum
    {
        PARAGRAPHS = 40,
        PLACES = 3, /* A paragraph's. */
        ALL = PARAGRAPHS * PLACES + 3
    };

    static const struct
    {
        const char *what, *before, *written; /* Behind the first `before` this is written, */
        size_t looked, graphs; /* so many places are looked at, documents read whole for a graph, */
        size_t evaluated, whole; /* and texts evaluated, and evaluated whole. */
        const char *says;        /* Which is among what is said from then on, */
        bool before_too;         /* as it was before. */
    } steps[] = {
        {"a letter in words", "Paragraph 20 has w", "o", PLACES, 0, 1, 0, "did you mean `Tinos`?",
         true},
        {"a letter in a paragraph of words", "Nothing here is wro", "o", 0, 0, 1, 0,
         "did you mean `\\\\strong`?", true},
        {"a paragraph parted", "Nothing here is wroo", "\n\n", 0, 0, 1, 0,
         "did you mean `\\\\strong`?", true},
        {"a letter in the other text", "Another te", "e", 1, 0, 1, 0, "did you mean `Tinos`?",
         true},
        {"a line before the texts", "\\style(lou)\n", "\n", 0, 0, 0, 0, "did you mean `Tinos`?",
         true},
        {"a name", "\\style(lou", "d", ALL, 1, 2, 2, "did you mean `loud`?", false},
        {"a letter of a name", "Paragraph 9 has words, \\format(font-family: \"Tine", "e", PLACES,
         0, 1, 0, "did you mean `loud`?", true},
        {"a heading", "\\heading(one){On", "e", 0, 0, 1, 0, "did you mean `font-weight`?", true},
        {"a caption beside what may be meant as one", "-- Below.\n", "\\caption{Two}\n", 0, 0, 1, 0,
         "(\\\\captins); did you mean `\\\\captions`?", true},
        {"the name of a text", "\\paginate(b", "c", ALL, 1, 1, 1, "did you mean `Tinos`?", true}};

    litryn_vector text;
    CHECK(litryn_vector_init(&text, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    add_text(&text, "\\style(lou)\n\\artwork(captions){\\rectangle(width: 1cm, height: 1cm)}\n"
                    "\\paginate(a){\\heading(one){On}\n\n");
    for (unsigned i = 0; i < PARAGRAPHS; ++i)
    {
        add_text(&text,
                 "Paragraph %u has words, \\format(font-family: \"Tines\"){made}, \\strng{so} and "
                 "\\format(font-weigt: bold){on}.\n\nNothing here is wrong.\n\n",
                 i);
    }
    add_text(&text, "\\figure(f){\n\\captins{One}\n\n\\captions\n-- Below.\n}\n\n\\block(style: "
                    "loudd){Loud.}}\n\\paginate(b){Another text, \\strng{apart}.}\n");
    replace(&text, text.length, 0, "", 0);
    opened o;
    open_text(&o, litryn_allocator_system(), &text);
    char *said = wrong_in(&o);
    done so_far = done_for(&o);
    CHECK(so_far.looked == ALL && so_far.graphs && so_far.evaluated == 2 && so_far.whole == 2);
    for (size_t i = 0; i < COUNT(steps); ++i)
    {
        const char *at = strstr(text.data, steps[i].before);
        CHECK(at && !strstr(said, steps[i].says) == !steps[i].before_too);
        const litryn_source_edit edit = {(size_t)(at - (const char *)text.data) +
                                             strlen(steps[i].before),
                                         0, steps[i].written, strlen(steps[i].written)};
        free(said);
        edit_text(&o, &text, &edit, 1);
        said = wrong_as_opened(&o, &text, steps[i].what);
        const done now = done_for(&o);
        const done more = {now.looked - so_far.looked, now.graphs - so_far.graphs,
                           now.evaluated - so_far.evaluated, now.whole - so_far.whole};
        if (more.looked != steps[i].looked || more.graphs != steps[i].graphs ||
            more.evaluated != steps[i].evaluated || more.whole != steps[i].whole)
        {
            fprintf(stderr,
                    "%s: %zu places looked at, the document read %zu times, %zu texts evaluated, "
                    "%zu of them whole\n",
                    steps[i].what, more.looked, more.graphs, more.evaluated, more.whole);
            exit(EXIT_FAILURE);
        }
        so_far = now;
        CHECK(strstr(said, steps[i].says));
    }
    free(said);
    close_text(&o);
    litryn_vector_destroy(&text);
    puts("PASS language server: what is not written in is not read again");
}

/* Names close to one another, each written in place of another, where they are declared and where
 * they are used: what a use may mean follows them. */
/* A book is read whole for its graph when another of its files is written in than before, and not
 * at the words written there after that. A chapter that is a document by itself too is read as
 * both.
 */
static void chapter_written_in(void)
{
    static const struct
    {
        const char *before, *written; /* Behind the first `before` this is written, */
        size_t graphs;                /* the book read so many times for a graph, */
        bool told;                    /* and nothing has the id `tid`. */
    } steps[] = {{"Below", "s", 1, true},
                 {"widens", "s", 0, true},
                 {"so.", "\n\nIt slows.", 0, true},
                 {"\\ref(tid", "e", 0, false}, /* No style has that name. */
                 {"It slow", "l", 0, false}};

    litryn_vector text;
    CHECK(litryn_vector_init(&text, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    add_text(&text, "\\paginate(river){\n\\heading(weir){Weir}\n\nBelow the weir it widens, as "
                    "\\ref(tid) says it does, or so.\n}\n");
    replace(&text, text.length, 0, "", 0);
    opened book;
    open_in(&book, litryn_allocator_system(), FILE_URI EXAMPLES "/book/chapters/one.litryn",
            EXAMPLES "/book/book.litryn", &text);
    free(wrong_in(&book));
    /* By itself it is read from the second round on, before the book in every other step. */
    opened alone = {.file = book.file};
    for (size_t round = 0; round < 2; ++round)
    {
        for (size_t i = 0; i < COUNT(steps); ++i)
        {
            const char *at = strstr(text.data, steps[i].before);
            CHECK(at);
            const litryn_source_edit edit = {(size_t)(at - (const char *)text.data) +
                                                 strlen(steps[i].before),
                                             0, steps[i].written, strlen(steps[i].written)};
            const size_t graphs = litryn_language_project_graphs(book.project);
            edit_text(&book, &text, &edit, 1);
            if (alone.project)
            {
                litryn_language_project_touch(alone.project, alone.file, &alone.file->text.edited);
            }
            for (size_t k = 0; k < 3; ++k)
            {
                const opened *of = (i + k) % 2 ? &alone : &book;
                if (of->project && litryn_language_project_stale(of->project))
                {
                    char *said = wrong_as_opened(of, &text, steps[i].before);
                    CHECK(of == &alone || round || !strstr(said, "(tid)") == !steps[i].told);
                    free(said);
                }
            }
            CHECK(!litryn_language_project_stale(book.project) &&
                  (!alone.project || !litryn_language_project_stale(alone.project)));
            const size_t made = litryn_language_project_graphs(book.project) - graphs;
            if (!round && made != steps[i].graphs)
            {
                fprintf(stderr, "`%s` behind `%s`: the book read %zu times\n", steps[i].written,
                        steps[i].before, made);
                exit(EXIT_FAILURE);
            }
        }
        if (!round)
        {
            CHECK(litryn_language_project_create(litryn_allocator_system(), &book.files, book.file,
                                                 &alone.project) == LITRYN_OK);
        }
    }
    litryn_language_project_destroy(alone.project);
    close_text(&book);
    litryn_vector_destroy(&text);
    puts("PASS language server: a book is not read again where one of its files is written in");
}

/* A text closed and opened again is another one, though it be as long, as old and at the place of
 * the one before it: nothing that one declared is left. */
static void opened_again(void)
{
    enum
    {
        OFTEN = 16
    };

    static const char *const texts[] = {
        "\\style(loud)\n\\paginate(a){\\block(style: loud){So.}}\n",
        "\\style(lout)\n\\paginate(a){\\block(style: loud){So.}}\n"};
    static test_allocation freed[1 << 14];
    test_recycler recycler = {
        .under = litryn_allocator_system(), .held = freed, .room = COUNT(freed)};
    litryn_vector text;
    CHECK(litryn_vector_init(&text, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    add_text(&text, "%s", texts[0]);
    replace(&text, text.length, 0, "", 0);
    opened o;
    open_text(&o, test_recycler_make(&recycler), &text);
    char *said = wrong_in(&o);
    CHECK(!strcmp(said, "[]"));
    free(said);

    const uintptr_t source = (uintptr_t)o.file->text.source;
    const uintptr_t authored = (uintptr_t)o.file->text.authored;
    CHECK(strlen(texts[1]) == text.length);
    memcpy(text.data, texts[1], text.length);
    size_t opened_so = 0;
    do
    {
        CHECK(++opened_so < OFTEN);
        litryn_language_file_close(o.file);
        litryn_language_project_touch(o.project, o.file, NULL);
        CHECK(litryn_language_file_open(&o.files, o.file, "untitled:a", text.data, text.length) ==
              LITRYN_OK);
        litryn_language_project_touch(o.project, o.file, NULL);
    } while ((uintptr_t)o.file->text.source != source ||
             (uintptr_t)o.file->text.authored != authored);
    CHECK(recycler.count < recycler.room);
    said = wrong_as_opened(&o, &text, "opened again");
    CHECK(strstr(said, "did you mean `lout`?"));
    free(said);
    close_text(&o);
    test_recycler_release(&recycler);
    litryn_vector_destroy(&text);
    puts("PASS language server: a text opened again is read as a new one");
}

static void names_for_names(void)
{
    static const char *const names[] = {"tone",  "tones", "tune",   "tunes", "note",
                                        "notes", "noted", "stones", "stone", "tonne"};
    static const char letters[] = "abcdefghijklmnopqrstuvwxyz";
    static const char start[] =
        "\\style(tone, font-size: 9pt)\n"
        "\\let(tune: 3pt, notes: 5mm)\n"
        "\\command(stone, inputs: (tones: 1, note: 2), value: 3mm * tones)\n"
        "\\artwork(noted, inputs: (tunes: 1mm)){\n\\rectangle(width: tunes, height: tonne)\n}\n";
    static const char *const uses[] = {"\\block(style: tones){One.}\n\n",
                                       "Of \\format(tonne){two} and \\ref(notes).\n\n",
                                       "\\block(space-before: notes){Three.}\n\n",
                                       "\\block(space-before: \\stone(tone: 4)){Four.}\n\n",
                                       "\\heading(note){Five}\n\n",
                                       "Six is \\noted(tunes: 2mm) or \\stones{so}.\n\n",
                                       "\\table{\\row{\\tones{a} | b}\n\\note{c}}\n\n"};
    const size_t steps = test_size_reduced() ? 60 : 600;
    unsigned dice = 7;
    litryn_vector text;
    CHECK(litryn_vector_init(&text, litryn_allocator_system(), 1, 1) == LITRYN_OK);
    add_text(&text, "%s\\paginate(a){\n", start);
    for (size_t i = 0; i < 3 * COUNT(uses); ++i)
    {
        add_text(&text, "%s", uses[i % COUNT(uses)]);
    }
    add_text(&text, "}\n");
    replace(&text, text.length, 0, "", 0);
    opened o;
    open_text(&o, litryn_allocator_system(), &text);
    for (size_t step = 0; step < steps; ++step)
    {
        const char *bytes = text.data;
        litryn_source_edit edits[2];
        size_t count = 0;
        size_t behind = roll(&dice) % (roll(&dice) % 4 ? text.length : sizeof(start));
        while (count < 1 + roll(&dice) % COUNT(edits) && behind < text.length)
        {
            behind += strcspn(bytes + behind, letters);
            const size_t length = strspn(bytes + behind, letters);
            for (size_t i = 0; i < COUNT(names); ++i)
            {
                if (strlen(names[i]) == length && !memcmp(names[i], bytes + behind, length))
                {
                    const char *with = names[roll(&dice) % COUNT(names)];
                    edits[count++] = (litryn_source_edit){behind, length, with, strlen(with)};
                    break;
                }
            }
            behind += length;
        }
        if (count)
        {
            edit_text(&o, &text, edits, count);
            free(wrong_as_opened(&o, &text, "a name in place of a name"));
        }
    }
    close_text(&o);
    litryn_vector_destroy(&text);
    puts("PASS language server: what a name may mean follows the names there are");
}

/* Any allocation may fail, of which each of the first `each` is tried and some of the others: every
 * request is answered, nothing is left, and unless the client was told that memory was short, what
 * it hears in the end is what it hears without. */
static void failing(const char *uri, const char *text, const char *said_of_it, const char *problem,
                    size_t each)
{
    static const char *const answered[] = {"start", "outline",  "folds", "offers", "option",
                                           "name",  "declared", "call",  "mended", "end"};
    char *wanted = NULL;
    size_t runs = 0;
    size_t recovered = 0;
    for (size_t fail = SIZE_MAX;; fail += fail < each ? 1 : 61)
    {
        test_allocator_state state = {.fail_on_attempt = fail == SIZE_MAX ? 0 : fail};
        client c = client_make();
        say_start(&c, EXAMPLES "/book", "utf-16");
        say_open(&c, uri, text, strlen(text));
        ask(&c, "outline", "documentSymbol", uri);
        say_change(&c, uri, 2, &(change){{3, 5}, {3, 8}, "tied", 4}, 1);
        ask(&c, "folds", "foldingRange", uri);
        ask_at(&c, "offers", "completion", uri, (place){3, 5});
        ask_at(&c, "option", "completion", uri, (place){1, 9});
        ask_at(&c, "name", "hover", uri, (place){3, 2});
        ask_at(&c, "declared", "definition", uri, (place){3, 7});
        ask_at(&c, "call", "signatureHelp", uri, (place){3, 5});
        ask_fixes(&c, "mended", uri, problem, "");
        c.counted = &state.attempts;
        c.watched = c.ends.length;
        say_end(&c);
        const int status = run(&c, test_allocator_make(&state));
        CHECK(state.live_count == 0);
        const bool short_of = heard(&c, "out of memory") || heard(&c, "is not followed");
        CHECK(status == 0 || short_of || !c.heard.length);
        for (size_t i = 0; status == 0 && i < COUNT(answered); ++i)
        {
            char id[32];
            (void)snprintf(id, sizeof(id), "\"id\":\"%s\"", answered[i]);
            CHECK(heard(&c, id) || heard(&c, "\"id\":null"));
        }
        char *said = list_of(&c, uri, NULL);
        if (!wanted)
        {
            wanted = said;
            CHECK(wanted && strstr(wanted, said_of_it));
            fail = 0;
            client_destroy(&c);
            continue;
        }
        /* What failed after the last thing said was read has nothing after it to try again. */
        if (!short_of && fail <= c.then)
        {
            CHECK(said && !strcmp(said, wanted));
            ++recovered;
        }
        free(said);
        client_destroy(&c);
        ++runs;
        if (state.attempts < fail)
        {
            break;
        }
    }
    free(wanted);
    CHECK(runs > 300 && recovered > 100);
}

static void allocation_failure(void)
{
    failing(FILE_URI ONE, "\\paginate(river){\n\\heading(weir){Weir}\n\n\\ref(tid)\n}\n", "(tied)",
            "{'range':" RANGE(3, 0, 3, 10) ",'code':2001,'message':''}", 300);
    /* What is wrong with a text's syntax is found before what takes memory to say. */
    failing("untitled:a", "\\page(p, widht: 3in){\n\n\n\\ref(tid)", "did you mean `width`?",
            "{'range':" RANGE(0, 9, 0, 14) ",'code':3018,'message':''}", SIZE_MAX);
    puts("PASS language server: every allocation failure tried leaves nothing, and is made good");
}

/* Prints what is found wrong with a document on the disk, opened by itself: the last list of each
 * file, its characters counted in bytes. */
static void print_lists(const char *path)
{
    litryn_vector text;
    char uri[4096];
    char folder[4096];
    CHECK(litryn_platform_read_file(litryn_allocator_system(), path, SIZE_MAX, &text, NULL) ==
          LITRYN_OK);
    (void)snprintf(uri, sizeof(uri), FILE_URI "%s", path);
    (void)snprintf(folder, sizeof(folder), "%s", path);
    *strrchr(folder, '/') = 0;
    client c = client_make();
    say_start(&c, folder, "utf-8");
    say_open(&c, uri, text.data, text.length);
    say_end(&c);
    CHECK(run(&c, litryn_allocator_system()) == 0);
    printf("{");
    const char *body;
    size_t length = 0;
    bool more = false;
    for (size_t at = 0; (body = next_heard(&c, &at, &length)) != NULL;)
    {
        char *file = member_in(body, length, uri_path);
        if (file)
        {
            /* The reader of the line keeps the last of a file told of twice. */
            char *list = member_in(body, length, list_path);
            printf("%s%s:%s", more ? "," : "", file, list);
            free(list);
            more = true;
        }
        free(file);
    }
    puts("}");
    client_destroy(&c);
    litryn_vector_destroy(&text);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--lists"))
    {
        for (int i = 2; i < argc; ++i)
        {
            print_lists(argv[i]);
        }
        return 0;
    }
    session();
    faults();
    cancelled();
    caret();
    mending();
    outline();
    places();
    unfinished();
    changes();
    book();
    families();
    written_in();
    chapter_written_in();
    opened_again();
    names_for_names();
    many_edits();
    allocation_failure();
    return 0;
}
