#include "math_parse.h"
#include "close_name.h"
#include "litryn/vector.h"
#include <string.h>

/* The closed TeX subset of LANGUAGE §12. Names are looked up in fixed tables; nothing is
 * defined, expanded or executed. */

typedef enum command_kind
{
    CMD_SYMBOL, /* codepoint, class */
    CMD_LOWER,  /* a lowercase Greek letter: codepoint is its math italic */
    CMD_UPPER,  /* an uppercase Greek letter, upright */
    CMD_LARGE,  /* a large operator; limits says whether it takes limits */
    CMD_NAMED,  /* an operator written as its name in upright letters */
    CMD_FRAC,
    CMD_BINOM,
    CMD_SQRT,
    CMD_TEXT,
    CMD_OPERATORNAME,
    CMD_MATHRM,
    CMD_MATHBF,
    CMD_ACCENT,
    CMD_LEFT,
    CMD_RIGHT,
    CMD_BEGIN,
    CMD_END,
    CMD_SPACE, /* mu */
    CMD_LIMITS,
    CMD_NOLIMITS
} command_kind;

typedef struct command
{
    const char *name;
    command_kind kind;
    litryn_u32 codepoint;
    litryn_math_class atom;
    int value; /* CMD_SPACE: mu; CMD_LARGE and CMD_NAMED: limits. */
} command;

#define SYM(n, c, k) {n, CMD_SYMBOL, c, LITRYN_MATH_##k, 0}
#define LOW(n, c) {n, CMD_LOWER, c, LITRYN_MATH_ORD, 0}
#define UP(n, c) {n, CMD_UPPER, c, LITRYN_MATH_ORD, 0}
#define LARGE(n, c, l) {n, CMD_LARGE, c, LITRYN_MATH_OP, l}
#define NAMED(n, l) {n, CMD_NAMED, 0, LITRYN_MATH_OP, l}
#define FORM(n, k) {n, k, 0, LITRYN_MATH_ORD, 0}
#define ACCENT(n, c) {n, CMD_ACCENT, c, LITRYN_MATH_ORD, 0}
#define SPACE(n, mu) {n, CMD_SPACE, 0, LITRYN_MATH_ORD, mu}

static const command commands[] = {
    /* Greek: lowercase in math italic (U+1D6FC…), uppercase upright, as TeX sets them. */
    LOW("alpha", 0x1D6FC), LOW("beta", 0x1D6FD), LOW("gamma", 0x1D6FE), LOW("delta", 0x1D6FF),
    LOW("epsilon", 0x1D716), LOW("varepsilon", 0x1D700), LOW("zeta", 0x1D701), LOW("eta", 0x1D702),
    LOW("theta", 0x1D703), LOW("vartheta", 0x1D717), LOW("iota", 0x1D704), LOW("kappa", 0x1D705),
    LOW("lambda", 0x1D706), LOW("mu", 0x1D707 + 0), LOW("nu", 0x1D708), LOW("xi", 0x1D709),
    LOW("pi", 0x1D70B), LOW("varpi", 0x1D71B), LOW("rho", 0x1D70C), LOW("varrho", 0x1D71A),
    LOW("sigma", 0x1D70E), LOW("varsigma", 0x1D70D), LOW("tau", 0x1D70F), LOW("upsilon", 0x1D710),
    LOW("phi", 0x1D719), LOW("varphi", 0x1D711), LOW("chi", 0x1D712), LOW("psi", 0x1D713),
    LOW("omega", 0x1D714), UP("Gamma", 0x0393), UP("Delta", 0x0394), UP("Theta", 0x0398),
    UP("Lambda", 0x039B), UP("Xi", 0x039E), UP("Pi", 0x03A0), UP("Sigma", 0x03A3),
    UP("Upsilon", 0x03A5), UP("Phi", 0x03A6), UP("Psi", 0x03A8), UP("Omega", 0x03A9),
    /* Binary operators. */
    SYM("pm", 0x00B1, BIN), SYM("mp", 0x2213, BIN), SYM("times", 0x00D7, BIN),
    SYM("div", 0x00F7, BIN), SYM("cdot", 0x22C5, BIN), SYM("ast", 0x2217, BIN),
    SYM("star", 0x22C6, BIN), SYM("circ", 0x2218, BIN), SYM("bullet", 0x2219, BIN),
    SYM("cap", 0x2229, BIN), SYM("cup", 0x222A, BIN), SYM("wedge", 0x2227, BIN),
    SYM("land", 0x2227, BIN), SYM("vee", 0x2228, BIN), SYM("lor", 0x2228, BIN),
    SYM("setminus", 0x2216, BIN), SYM("oplus", 0x2295, BIN), SYM("ominus", 0x2296, BIN),
    SYM("otimes", 0x2297, BIN), SYM("odot", 0x2299, BIN),
    /* Relations. */
    SYM("leq", 0x2264, REL), SYM("le", 0x2264, REL), SYM("geq", 0x2265, REL),
    SYM("ge", 0x2265, REL), SYM("neq", 0x2260, REL), SYM("ne", 0x2260, REL),
    SYM("equiv", 0x2261, REL), SYM("approx", 0x2248, REL), SYM("sim", 0x223C, REL),
    SYM("simeq", 0x2243, REL), SYM("cong", 0x2245, REL), SYM("propto", 0x221D, REL),
    SYM("subset", 0x2282, REL), SYM("supset", 0x2283, REL), SYM("subseteq", 0x2286, REL),
    SYM("supseteq", 0x2287, REL), SYM("in", 0x2208, REL), SYM("notin", 0x2209, REL),
    SYM("ni", 0x220B, REL), SYM("to", 0x2192, REL), SYM("rightarrow", 0x2192, REL),
    SYM("leftarrow", 0x2190, REL), SYM("gets", 0x2190, REL), SYM("leftrightarrow", 0x2194, REL),
    SYM("Rightarrow", 0x21D2, REL), SYM("Leftarrow", 0x21D0, REL),
    SYM("Leftrightarrow", 0x21D4, REL), SYM("implies", 0x27F9, REL), SYM("iff", 0x27FA, REL),
    SYM("mapsto", 0x21A6, REL), SYM("longrightarrow", 0x27F6, REL), SYM("uparrow", 0x2191, REL),
    SYM("downarrow", 0x2193, REL), SYM("ll", 0x226A, REL), SYM("gg", 0x226B, REL),
    SYM("perp", 0x27C2, REL), SYM("parallel", 0x2225, REL), SYM("mid", 0x2223, REL),
    SYM("prec", 0x227A, REL), SYM("succ", 0x227B, REL), SYM("models", 0x22A8, REL),
    SYM("vdash", 0x22A2, REL),
    /* Ordinary symbols. */
    SYM("infty", 0x221E, ORD), SYM("partial", 0x1D715, ORD), SYM("nabla", 0x2207, ORD),
    SYM("forall", 0x2200, ORD), SYM("exists", 0x2203, ORD), SYM("emptyset", 0x2205, ORD),
    SYM("varnothing", 0x2300, ORD), SYM("hbar", 0x210F, ORD), SYM("ell", 0x2113, ORD),
    SYM("prime", 0x2032, ORD), SYM("angle", 0x2220, ORD), SYM("neg", 0x00AC, ORD),
    SYM("lnot", 0x00AC, ORD), SYM("top", 0x22A4, ORD), SYM("bot", 0x22A5, ORD),
    SYM("Re", 0x211C, ORD), SYM("Im", 0x2111, ORD), SYM("aleph", 0x2135, ORD),
    SYM("triangle", 0x25B3, ORD), SYM("ldots", 0x2026, INNER), SYM("dots", 0x2026, INNER),
    SYM("cdots", 0x22EF, INNER), SYM("vdots", 0x22EE, ORD), SYM("ddots", 0x22F1, INNER),
    SYM("backslash", 0x005C, ORD), SYM("vert", 0x007C, ORD), SYM("Vert", 0x2016, ORD),
    SYM("colon", 0x003A, PUNCT),
    /* Delimiters. */
    SYM("langle", 0x27E8, OPEN), SYM("rangle", 0x27E9, CLOSE), SYM("lfloor", 0x230A, OPEN),
    SYM("rfloor", 0x230B, CLOSE), SYM("lceil", 0x2308, OPEN), SYM("rceil", 0x2309, CLOSE),
    SYM("lvert", 0x007C, OPEN), SYM("rvert", 0x007C, CLOSE), SYM("lVert", 0x2016, OPEN),
    SYM("rVert", 0x2016, CLOSE),
    /* Sums, products and integrals. */
    LARGE("sum", 0x2211, 1), LARGE("prod", 0x220F, 1), LARGE("coprod", 0x2210, 1),
    LARGE("bigcup", 0x22C3, 1), LARGE("bigcap", 0x22C2, 1), LARGE("int", 0x222B, 0),
    LARGE("iint", 0x222C, 0), LARGE("iiint", 0x222D, 0), LARGE("oint", 0x222E, 0),
    /* Named operators, upright: with limits in display style, or beside. */
    NAMED("lim", 1), NAMED("max", 1), NAMED("min", 1), NAMED("sup", 1), NAMED("inf", 1),
    NAMED("det", 1), NAMED("gcd", 1), NAMED("Pr", 1), NAMED("sin", 0), NAMED("cos", 0),
    NAMED("tan", 0), NAMED("cot", 0), NAMED("sec", 0), NAMED("csc", 0), NAMED("arcsin", 0),
    NAMED("arccos", 0), NAMED("arctan", 0), NAMED("sinh", 0), NAMED("cosh", 0), NAMED("tanh", 0),
    NAMED("log", 0), NAMED("ln", 0), NAMED("lg", 0), NAMED("exp", 0), NAMED("deg", 0),
    NAMED("arg", 0), NAMED("dim", 0), NAMED("ker", 0), NAMED("hom", 0),
    /* Forms. */
    FORM("frac", CMD_FRAC), FORM("binom", CMD_BINOM), FORM("sqrt", CMD_SQRT),
    FORM("text", CMD_TEXT), FORM("operatorname", CMD_OPERATORNAME), FORM("mathrm", CMD_MATHRM),
    FORM("mathbf", CMD_MATHBF), FORM("left", CMD_LEFT), FORM("right", CMD_RIGHT),
    FORM("begin", CMD_BEGIN), FORM("end", CMD_END), FORM("limits", CMD_LIMITS),
    FORM("nolimits", CMD_NOLIMITS), ACCENT("hat", 0x0302), ACCENT("bar", 0x0304),
    ACCENT("vec", 0x20D7), ACCENT("dot", 0x0307), ACCENT("tilde", 0x0303), SPACE("quad", 18),
    SPACE("qquad", 36)};

typedef enum stop
{
    STOP_END,     /* the payload's end */
    STOP_BRACE,   /* `}` */
    STOP_BRACKET, /* `]`: a radical's degree */
    STOP_RIGHT,   /* `\right` */
    STOP_CELL     /* `&`, `\\` or `\end`: a matrix cell */
} stop;

typedef struct parser
{
    litryn_allocator allocator;
    const unsigned char *p;
    size_t n, at;
    bool display;
    litryn_vector nodes, items, stack;
    unsigned depth;
    litryn_math_parse_report *report;
    bool refused;
    /* Why a list stopped: the byte where its terminator starts and which it was. */
    size_t stopped_at;
    int stopped; /* '}', ']', 'R' (\right), '&', '\\', 'E' (\end), 0 the end. */
} parser;

#define TRY(x) \
    do \
    { \
        const litryn_result try_ = (x); \
        if (try_ != LITRYN_OK) \
        { \
            return try_; \
        } \
    } while (0)

static litryn_result refuse(parser *p, litryn_math_problem problem, size_t start, size_t length,
                            const char *message)
{
    if (!p->refused)
    {
        p->refused = true;
        *p->report = (litryn_math_parse_report){problem, start, length, message};
    }
    return LITRYN_OK;
}

static litryn_math_node *at(parser *p, size_t i)
{
    return (litryn_math_node *)p->nodes.data + i;
}

static litryn_result add(parser *p, litryn_math_node node, size_t *out)
{
    *out = p->nodes.length;
    return litryn_vector_append(&p->nodes, &node, 1);
}

static litryn_math_node blank(litryn_math_kind kind, size_t start, size_t length)
{
    return (litryn_math_node){.kind = kind,
                              .start = start,
                              .length = length,
                              .a = {LITRYN_MATH_NONE, LITRYN_MATH_NONE},
                              .sup = LITRYN_MATH_NONE,
                              .sub = LITRYN_MATH_NONE,
                              .first = 0,
                              .count = 0};
}

static bool letter(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static void skip_space(parser *p)
{
    while (p->at < p->n && (p->p[p->at] == ' ' || p->p[p->at] == '\t' || p->p[p->at] == '\n' ||
                            p->p[p->at] == '\r'))
    {
        ++p->at;
    }
}

/* A control word's letters at p->at (after its backslash). */
static size_t word_length(const parser *p)
{
    size_t k = 0;
    while (p->at + k < p->n && letter(p->p[p->at + k]))
    {
        ++k;
    }
    return k;
}

static const command *lookup(const unsigned char *name, size_t length)
{
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i)
    {
        if (strlen(commands[i].name) == length && !memcmp(commands[i].name, name, length))
        {
            return &commands[i];
        }
    }
    return NULL;
}

/* One UTF-8 scalar at p->at; zero length for a malformed sequence. */
static size_t scalar(const parser *p, litryn_u32 *out)
{
    const unsigned char *s = p->p + p->at;
    const size_t left = p->n - p->at;
    const unsigned c = s[0];
    size_t k = c < 0x80                ? 1
               : c >= 0xC2 && c < 0xE0 ? 2
               : c >= 0xE0 && c < 0xF0 ? 3
               : c >= 0xF0 && c < 0xF5 ? 4
                                       : 0;
    if (!k || k > left)
    {
        return 0;
    }
    litryn_u32 v = k == 1 ? c : k == 2 ? c & 0x1F : k == 3 ? c & 0x0F : c & 0x07;
    for (size_t i = 1; i < k; ++i)
    {
        if ((s[i] & 0xC0) != 0x80)
        {
            return 0;
        }
        v = v << 6 | (s[i] & 0x3F);
    }
    if ((k == 3 && v < 0x800) || (k == 4 && (v < 0x10000 || v > 0x10FFFF)) ||
        (v >= 0xD800 && v <= 0xDFFF))
    {
        return 0;
    }
    *out = v;
    return k;
}

/* Variants a `\mathrm` or `\mathbf` sets on the letters and digits inside it. */
enum
{
    VARIANT_ITALIC = 0,
    VARIANT_UPRIGHT,
    VARIANT_BOLD
};

static litryn_u32 latin(int c, unsigned variant)
{
    const bool upper = c >= 'A' && c <= 'Z';
    const unsigned i = (unsigned)(upper ? c - 'A' : c - 'a');
    if (variant == VARIANT_UPRIGHT)
    {
        return (litryn_u32)c;
    }
    if (variant == VARIANT_BOLD)
    {
        return (upper ? 0x1D400u : 0x1D41Au) + i;
    }
    if (c == 'h')
    {
        return 0x210E; /* Planck's constant: the italic h is outside the alphanumeric block. */
    }
    return (upper ? 0x1D434u : 0x1D44Eu) + i;
}

/* A lowercase Greek letter's upright form, for `\mathrm`: alpha to omega, then the symbol forms. */
static litryn_u32 upright_greek(litryn_u32 italic)
{
    static const litryn_u32 symbols[] = {0x3F5, 0x3D1, 0x3F0, 0x3D5, 0x3F1, 0x3D6};
    return italic <= 0x1D714u ? 0x3B1u + (italic - 0x1D6FCu) : symbols[italic - 0x1D716u];
}

static litryn_result parse_list(parser *p, stop until, unsigned variant, size_t *out);

static litryn_result enter(parser *p, size_t start)
{
    if (++p->depth > LITRYN_MATH_DEPTH)
    {
        return refuse(p, LITRYN_MATH_MALFORMED, start, 1,
                      "maths nests too deeply here: at most 48 groups, scripts or arguments");
    }
    return LITRYN_OK;
}

/* A `{…}` group at p->at, as a LIST. */
static litryn_result group(parser *p, unsigned variant, size_t *out)
{
    const size_t start = p->at;
    TRY(enter(p, start));
    if (p->refused)
    {
        return LITRYN_OK;
    }
    ++p->at;
    TRY(parse_list(p, STOP_BRACE, variant, out));
    --p->depth;
    if (p->refused)
    {
        return LITRYN_OK;
    }
    if (p->stopped != '}')
    {
        return refuse(p, LITRYN_MATH_MALFORMED, start, 1, "this { is never closed in the maths");
    }
    ++p->at;
    at(p, *out)->start = start;
    at(p, *out)->length = p->at - start;
    return LITRYN_OK;
}

static litryn_result atom(parser *p, unsigned variant, size_t *out);

/* An argument: a `{…}` group or one atom. `what` names it for a refusal at `owner`. */
static litryn_result argument(parser *p, size_t owner_start, size_t owner_length, unsigned variant,
                              size_t *out)
{
    skip_space(p);
    *out = LITRYN_MATH_NONE;
    if (p->at >= p->n || p->p[p->at] == '}' || p->p[p->at] == '&' || p->p[p->at] == '^' ||
        p->p[p->at] == '_' || (p->p[p->at] == '\\' && p->at + 1 < p->n && p->p[p->at + 1] == '\\'))
    {
        return refuse(p, LITRYN_MATH_MALFORMED, owner_start, owner_length,
                      "an argument is missing here: write it as {…} or one character");
    }
    if (p->p[p->at] == '{')
    {
        return group(p, variant, out);
    }
    TRY(enter(p, p->at));
    if (p->refused)
    {
        return LITRYN_OK;
    }
    TRY(atom(p, variant, out));
    --p->depth;
    if (!p->refused && *out == LITRYN_MATH_NONE)
    {
        return refuse(p, LITRYN_MATH_MALFORMED, owner_start, owner_length,
                      "an argument is missing here: write it as {…} or one character");
    }
    return LITRYN_OK;
}

/* A text argument `{…}` read as upright characters with its spaces; braces only nest. */
static litryn_result text_argument(parser *p, size_t owner_start, size_t owner_length,
                                   size_t *text_start, size_t *text_length)
{
    skip_space(p);
    if (p->at >= p->n || p->p[p->at] != '{')
    {
        return refuse(p, LITRYN_MATH_MALFORMED, owner_start, owner_length,
                      "this takes its text in braces: \\text{…}");
    }
    const size_t open = p->at++;
    size_t depth = 0;
    *text_start = p->at;
    while (p->at < p->n && (p->p[p->at] != '}' || depth))
    {
        if (p->p[p->at] == '\\' && p->at + 1 < p->n)
        {
            ++p->at;
        }
        else
        {
            depth += p->p[p->at] == '{';
            depth -= p->p[p->at] == '}';
        }
        ++p->at;
    }
    if (p->at >= p->n)
    {
        return refuse(p, LITRYN_MATH_MALFORMED, open, 1, "this { is never closed in the maths");
    }
    *text_length = p->at - *text_start;
    ++p->at;
    return LITRYN_OK;
}

/* A delimiter after `\left` or `\right`: its code point, zero for `.`. */
static litryn_result delimiter(parser *p, size_t owner_start, size_t owner_length, litryn_u32 *out)
{
    skip_space(p);
    *out = 0;
    if (p->at < p->n)
    {
        const int c = p->p[p->at];
        static const char plain[] = "()[]|/.<>";
        static const litryn_u32 plain_cp[] = {'(', ')', '[', ']', '|', '/', 0, 0x27E8, 0x27E9};
        const char *found = c ? strchr(plain, c) : NULL;
        if (found)
        {
            ++p->at;
            *out = plain_cp[found - plain];
            return LITRYN_OK;
        }
        if (c == '\\' && p->at + 1 < p->n)
        {
            const int d = p->p[p->at + 1];
            if (d == '{' || d == '}' || d == '|')
            {
                p->at += 2;
                *out = d == '{' ? 0x7B : d == '}' ? 0x7D : 0x2016;
                return LITRYN_OK;
            }
            ++p->at;
            const size_t k = word_length(p);
            const command *cmd = lookup(p->p + p->at, k);
            if (cmd && cmd->kind == CMD_SYMBOL &&
                (cmd->atom == LITRYN_MATH_OPEN || cmd->atom == LITRYN_MATH_CLOSE ||
                 cmd->codepoint == 0x7C || cmd->codepoint == 0x2016 || cmd->codepoint == 0x5C))
            {
                p->at += k;
                *out = cmd->codepoint;
                return LITRYN_OK;
            }
            return refuse(p, cmd ? LITRYN_MATH_MALFORMED : LITRYN_MATH_UNKNOWN_NAME, p->at - 1,
                          k + 1,
                          cmd ? "\\left and \\right take a delimiter: ( ) [ ] \\{ \\} | \\| "
                                "\\langle \\rangle \\lfloor \\rfloor \\lceil \\rceil or ."
                              : "maths has no name like this");
        }
    }
    return refuse(p, LITRYN_MATH_MALFORMED, owner_start, owner_length,
                  "\\left and \\right take a delimiter: ( ) [ ] \\{ \\} | \\| \\langle \\rangle "
                  "\\lfloor \\rfloor \\lceil \\rceil or .");
}

/* `\begin{name}` … `\end{name}`: pmatrix or bmatrix, rows of cells. */
static litryn_result environment(parser *p, size_t start, size_t *out)
{
    skip_space(p);
    size_t name_start = 0;
    size_t name_length = 0;
    TRY(text_argument(p, start, p->at - start, &name_start, &name_length));
    if (p->refused)
    {
        return LITRYN_OK;
    }
    const unsigned char *name = p->p + name_start;
    const bool paren = name_length == 7 && !memcmp(name, "pmatrix", 7);
    const bool bracket = name_length == 7 && !memcmp(name, "bmatrix", 7);
    if (!paren && !bracket)
    {
        return refuse(p, LITRYN_MATH_UNKNOWN_NAME, name_start, name_length,
                      "maths has the environments pmatrix and bmatrix only");
    }
    TRY(enter(p, start));
    if (p->refused)
    {
        return LITRYN_OK;
    }
    /* Rows on the stack as LISTs of cells, each cell a LIST. */
    const size_t rows_base = p->stack.length;
    size_t cells_base = p->stack.length;
    const size_t body_start = p->at;
    size_t row_start = p->at;
    for (;;)
    {
        size_t cell = LITRYN_MATH_NONE;
        TRY(parse_list(p, STOP_CELL, VARIANT_ITALIC, &cell));
        if (p->refused)
        {
            return LITRYN_OK;
        }
        TRY(litryn_vector_append(&p->stack, &cell, 1));
        const int why = p->stopped;
        if (why == 0)
        {
            return refuse(p, LITRYN_MATH_MALFORMED, start, name_start + name_length + 1 - start,
                          "this \\begin has no \\end");
        }
        if (why == '&')
        {
            ++p->at;
            continue;
        }
        /* A row ends: its cells become one LIST on the rows' part of the stack. */
        const size_t *cells = (const size_t *)p->stack.data + cells_base;
        const size_t count = p->stack.length - cells_base;
        litryn_math_node row = blank(LITRYN_MATH_LIST, row_start, p->at - row_start);
        row.first = p->items.length;
        row.count = count;
        TRY(litryn_vector_append(&p->items, cells, count));
        p->stack.length = cells_base;
        size_t row_index;
        TRY(add(p, row, &row_index));
        TRY(litryn_vector_append(&p->stack, &row_index, 1));
        cells_base = p->stack.length;
        if (why == '\\')
        {
            p->at += 2;
            row_start = p->at;
            continue;
        }
        break; /* \end */
    }
    /* At `\end`: its name must match. */
    const size_t end_start = p->at;
    p->at += 4;
    size_t end_name = 0;
    size_t end_length = 0;
    TRY(text_argument(p, end_start, 4, &end_name, &end_length));
    if (p->refused)
    {
        return LITRYN_OK;
    }
    if (end_length != name_length || memcmp(p->p + end_name, name, name_length))
    {
        return refuse(p, LITRYN_MATH_MALFORMED, end_start, p->at - end_start,
                      "this \\end does not close the \\begin before it");
    }
    --p->depth;
    /* A trailing `\\` before `\end` leaves one empty row: dropped, as TeX does. */
    size_t row_count = p->stack.length - rows_base;
    const size_t *rows = (const size_t *)p->stack.data + rows_base;
    if (row_count > 1)
    {
        const litryn_math_node *last = at(p, rows[row_count - 1]);
        if (last->count == 1 && at(p, ((const size_t *)p->items.data)[last->first])->count == 0)
        {
            --row_count;
        }
    }
    litryn_math_node list = blank(LITRYN_MATH_LIST, body_start, end_start - body_start);
    list.first = p->items.length;
    list.count = row_count;
    TRY(litryn_vector_append(&p->items, rows, row_count));
    p->stack.length = rows_base;
    size_t rows_index;
    TRY(add(p, list, &rows_index));
    litryn_math_node m = blank(LITRYN_MATH_MATRIX, start, p->at - start);
    m.a[0] = rows_index;
    m.codepoint = paren ? '(' : '[';
    m.right = paren ? ')' : ']';
    m.atom = LITRYN_MATH_INNER;
    return add(p, m, out);
}

static litryn_result character(parser *p, litryn_u32 cp, litryn_math_class atom_class, size_t start,
                               size_t *out)
{
    litryn_math_node c = blank(LITRYN_MATH_CHAR, start, p->at - start);
    c.codepoint = cp;
    c.atom = atom_class;
    return add(p, c, out);
}

/* A control sequence at p->at (its backslash). */
static litryn_result control(parser *p, unsigned variant, size_t *out)
{
    const size_t start = p->at++;
    *out = LITRYN_MATH_NONE;
    if (p->at >= p->n)
    {
        return refuse(p, LITRYN_MATH_MALFORMED, start, 1, "a backslash ends the maths");
    }
    const int c = p->p[p->at];
    if (!letter(c))
    {
        ++p->at;
        litryn_math_node space = blank(LITRYN_MATH_SPACE, start, 2);
        switch (c)
        {
            case ',':
                space.mu = 3;
                return add(p, space, out);
            case ':':
            case '>':
                space.mu = 4;
                return add(p, space, out);
            case ';':
                space.mu = 5;
                return add(p, space, out);
            case '!':
                space.mu = -3;
                return add(p, space, out);
            case ' ':
                return add(p, space, out);
            case '{':
                return character(p, 0x7B, LITRYN_MATH_OPEN, start, out);
            case '}':
                return character(p, 0x7D, LITRYN_MATH_CLOSE, start, out);
            case '|':
                return character(p, 0x2016, LITRYN_MATH_ORD, start, out);
            case '#':
            case '$':
            case '%':
            case '&':
            case '_':
                return character(p, (litryn_u32)c, LITRYN_MATH_ORD, start, out);
            default:
                break;
        }
        return refuse(p, LITRYN_MATH_UNKNOWN_NAME, start, 2, "maths has no name like this");
    }
    const size_t k = word_length(p);
    const command *cmd = lookup(p->p + p->at, k);
    p->at += k;
    const size_t length = p->at - start;
    if (!cmd)
    {
        return refuse(p, LITRYN_MATH_UNKNOWN_NAME, start, length,
                      "maths has no name like this: Litryn commands do not apply inside maths");
    }
    switch (cmd->kind)
    {
        case CMD_SYMBOL:
            return character(p, cmd->codepoint, cmd->atom, start, out);
        case CMD_LOWER:
            return character(
                p, variant == VARIANT_UPRIGHT ? upright_greek(cmd->codepoint) : cmd->codepoint,
                LITRYN_MATH_ORD, start, out);
        case CMD_UPPER:
            return character(
                p, variant == VARIANT_BOLD ? 0x1D6A8u + (cmd->codepoint - 0x391u) : cmd->codepoint,
                LITRYN_MATH_ORD, start, out);
        case CMD_LARGE:
        {
            litryn_math_node l = blank(LITRYN_MATH_LARGE, start, length);
            l.codepoint = cmd->codepoint;
            l.atom = LITRYN_MATH_OP;
            l.limits = cmd->value != 0;
            return add(p, l, out);
        }
        case CMD_NAMED:
        {
            litryn_math_node t = blank(LITRYN_MATH_TEXT, start, length);
            t.text_start = start + 1;
            t.text_length = k;
            t.atom = LITRYN_MATH_OP;
            t.limits = cmd->value != 0;
            return add(p, t, out);
        }
        case CMD_TEXT:
        case CMD_OPERATORNAME:
        {
            litryn_math_node t = blank(LITRYN_MATH_TEXT, start, 0);
            TRY(text_argument(p, start, length, &t.text_start, &t.text_length));
            t.length = p->at - start;
            t.atom = cmd->kind == CMD_TEXT ? LITRYN_MATH_ORD : LITRYN_MATH_OP;
            return p->refused ? LITRYN_OK : add(p, t, out);
        }
        case CMD_FRAC:
        case CMD_BINOM:
        {
            litryn_math_node f = blank(LITRYN_MATH_FRACTION, start, 0);
            TRY(argument(p, start, length, variant, &f.a[0]));
            if (!p->refused)
            {
                TRY(argument(p, start, length, variant, &f.a[1]));
            }
            f.length = p->at - start;
            f.binom = cmd->kind == CMD_BINOM;
            f.atom = f.binom ? LITRYN_MATH_INNER : LITRYN_MATH_ORD;
            return p->refused ? LITRYN_OK : add(p, f, out);
        }
        case CMD_SQRT:
        {
            litryn_math_node r = blank(LITRYN_MATH_RADICAL, start, 0);
            skip_space(p);
            if (p->at < p->n && p->p[p->at] == '[')
            {
                const size_t open = p->at++;
                TRY(enter(p, open));
                if (p->refused)
                {
                    return LITRYN_OK;
                }
                TRY(parse_list(p, STOP_BRACKET, variant, &r.a[1]));
                --p->depth;
                if (p->refused)
                {
                    return LITRYN_OK;
                }
                if (p->stopped != ']')
                {
                    return refuse(p, LITRYN_MATH_MALFORMED, open, 1,
                                  "this [ is never closed in the maths");
                }
                ++p->at;
            }
            TRY(argument(p, start, length, variant, &r.a[0]));
            r.length = p->at - start;
            return p->refused ? LITRYN_OK : add(p, r, out);
        }
        case CMD_MATHRM:
        case CMD_MATHBF:
        {
            skip_space(p);
            if (p->at >= p->n || p->p[p->at] != '{')
            {
                return refuse(p, LITRYN_MATH_MALFORMED, start, length,
                              "this takes its maths in braces: \\mathrm{…}");
            }
            return group(p, cmd->kind == CMD_MATHRM ? VARIANT_UPRIGHT : VARIANT_BOLD, out);
        }
        case CMD_ACCENT:
        {
            litryn_math_node a = blank(LITRYN_MATH_ACCENT, start, 0);
            a.codepoint = cmd->codepoint;
            TRY(argument(p, start, length, variant, &a.a[0]));
            a.length = p->at - start;
            return p->refused ? LITRYN_OK : add(p, a, out);
        }
        case CMD_LEFT:
        {
            litryn_math_node f = blank(LITRYN_MATH_FENCED, start, 0);
            TRY(delimiter(p, start, length, &f.codepoint));
            if (p->refused)
            {
                return LITRYN_OK;
            }
            TRY(enter(p, start));
            if (p->refused)
            {
                return LITRYN_OK;
            }
            TRY(parse_list(p, STOP_RIGHT, variant, &f.a[0]));
            --p->depth;
            if (p->refused)
            {
                return LITRYN_OK;
            }
            if (p->stopped != 'R')
            {
                return refuse(p, LITRYN_MATH_MALFORMED, start, length,
                              "this \\left has no \\right after it");
            }
            const size_t right = p->at;
            p->at += 6;
            TRY(delimiter(p, right, 6, &f.right));
            f.length = p->at - start;
            f.atom = LITRYN_MATH_INNER;
            return p->refused ? LITRYN_OK : add(p, f, out);
        }
        case CMD_RIGHT:
            return refuse(p, LITRYN_MATH_MALFORMED, start, length,
                          "this \\right has no \\left before it");
        case CMD_END:
            return refuse(p, LITRYN_MATH_MALFORMED, start, length,
                          "this \\end has no \\begin before it");
        case CMD_BEGIN:
            return environment(p, start, out);
        case CMD_SPACE:
        {
            litryn_math_node s = blank(LITRYN_MATH_SPACE, start, length);
            s.mu = cmd->value;
            return add(p, s, out);
        }
        case CMD_LIMITS:
        case CMD_NOLIMITS:
            return refuse(p, LITRYN_MATH_MALFORMED, start, length,
                          "\\limits and \\nolimits follow a large operator");
    }
    return LITRYN_ERROR_INVALID_ARGUMENT;
}

/* One atom at p->at, or NONE at a terminator (left for the list to read). */
static litryn_result atom(parser *p, unsigned variant, size_t *out)
{
    *out = LITRYN_MATH_NONE;
    const size_t start = p->at;
    const int c = p->p[p->at];
    if (c == '{')
    {
        return group(p, variant, out);
    }
    if (c == '\\')
    {
        return control(p, variant, out);
    }
    if (letter(c))
    {
        ++p->at;
        return character(p, latin(c, variant), LITRYN_MATH_ORD, start, out);
    }
    if (c >= '0' && c <= '9')
    {
        ++p->at;
        return character(p, variant == VARIANT_BOLD ? 0x1D7CEu + (unsigned)(c - '0') : (unsigned)c,
                         LITRYN_MATH_ORD, start, out);
    }
    static const char ascii[] = "+-*/=<>:,;.!?()[]|@";
    static const litryn_u32 ascii_cp[] = {'+', 0x2212, 0x2217, '/', '=', '<', '>', ':', ',', ';',
                                          '.', '!',    '?',    '(', ')', '[', ']', '|', '@'};
    static const litryn_math_class ascii_class[] = {
        LITRYN_MATH_BIN,   LITRYN_MATH_BIN,   LITRYN_MATH_BIN,   LITRYN_MATH_ORD,
        LITRYN_MATH_REL,   LITRYN_MATH_REL,   LITRYN_MATH_REL,   LITRYN_MATH_REL,
        LITRYN_MATH_PUNCT, LITRYN_MATH_PUNCT, LITRYN_MATH_ORD,   LITRYN_MATH_CLOSE,
        LITRYN_MATH_CLOSE, LITRYN_MATH_OPEN,  LITRYN_MATH_CLOSE, LITRYN_MATH_OPEN,
        LITRYN_MATH_CLOSE, LITRYN_MATH_ORD,   LITRYN_MATH_ORD};
    const char *found = c ? strchr(ascii, c) : NULL;
    if (found)
    {
        ++p->at;
        const size_t i = (size_t)(found - ascii);
        return character(p, ascii_cp[i], ascii_class[i], start, out);
    }
    if (c == '~')
    {
        ++p->at;
        litryn_math_node space = blank(LITRYN_MATH_SPACE, start, 1);
        return add(p, space, out);
    }
    if (c >= 0x80)
    {
        litryn_u32 cp = 0;
        const size_t k = scalar(p, &cp);
        if (!k)
        {
            return refuse(p, LITRYN_MATH_MALFORMED, start, 1,
                          "this byte is not UTF-8 text the maths can set");
        }
        p->at += k;
        return character(p, cp, LITRYN_MATH_ORD, start, out);
    }
    return refuse(p, LITRYN_MATH_MALFORMED, start, 1,
                  "maths does not set this character: escape it, or write it in \\text{…}");
}

/* A script after an atom: `^` or `_`, then its argument. Primes are a superscript. */
static litryn_result scripts(parser *p, size_t nucleus, unsigned variant, size_t *out)
{
    *out = nucleus;
    size_t sup = LITRYN_MATH_NONE;
    size_t sub = LITRYN_MATH_NONE;
    size_t primes = LITRYN_MATH_NONE;
    const size_t start = nucleus == LITRYN_MATH_NONE ? p->at : at(p, nucleus)->start;
    for (;;)
    {
        const size_t before = p->at;
        skip_space(p);
        if (p->at >= p->n)
        {
            p->at = before;
            break;
        }
        const int c = p->p[p->at];
        if (c == '\'' && sup == LITRYN_MATH_NONE)
        {
            const size_t prime_start = p->at;
            size_t n = 0;
            while (p->at < p->n && p->p[p->at] == '\'')
            {
                ++p->at;
                ++n;
            }
            static const litryn_u32 prime_cp[] = {0x2032, 0x2033, 0x2034, 0x2057};
            if (n > 4)
            {
                return refuse(p, LITRYN_MATH_MALFORMED, prime_start, n,
                              "at most four primes stand together");
            }
            TRY(character(p, prime_cp[n - 1], LITRYN_MATH_ORD, prime_start, &primes));
            continue;
        }
        if (c != '^' && c != '_')
        {
            p->at = before;
            break;
        }
        const size_t mark = p->at++;
        size_t *slot = c == '^' ? &sup : &sub;
        if (*slot != LITRYN_MATH_NONE)
        {
            return refuse(p, LITRYN_MATH_MALFORMED, mark, 1,
                          c == '^' ? "this atom already has a superscript: group them"
                                   : "this atom already has a subscript: group them");
        }
        TRY(enter(p, mark));
        if (p->refused)
        {
            return LITRYN_OK;
        }
        TRY(argument(p, mark, 1, variant, slot));
        --p->depth;
        if (p->refused)
        {
            return LITRYN_OK;
        }
    }
    if (primes != LITRYN_MATH_NONE)
    {
        /* f'^2 is f^{′2}: the primes first, then what ^ adds. */
        litryn_math_node list = blank(LITRYN_MATH_LIST, at(p, primes)->start, 0);
        list.first = p->items.length;
        TRY(litryn_vector_append(&p->items, &primes, 1));
        if (sup != LITRYN_MATH_NONE)
        {
            TRY(litryn_vector_append(&p->items, &sup, 1));
        }
        list.count = p->items.length - list.first;
        list.length = p->at - list.start;
        TRY(add(p, list, &sup));
    }
    if (sup == LITRYN_MATH_NONE && sub == LITRYN_MATH_NONE)
    {
        return LITRYN_OK;
    }
    litryn_math_node s = blank(LITRYN_MATH_SCRIPTS, start, p->at - start);
    s.a[0] = nucleus;
    s.sup = sup;
    s.sub = sub;
    s.atom = nucleus == LITRYN_MATH_NONE ? LITRYN_MATH_ORD : at(p, nucleus)->atom;
    return add(p, s, out);
}

static litryn_result parse_list(parser *p, stop until, unsigned variant, size_t *out)
{
    const size_t base = p->stack.length;
    const size_t start = p->at;
    p->stopped = 0;
    for (;;)
    {
        skip_space(p);
        if (p->at >= p->n)
        {
            p->stopped = 0;
            break;
        }
        const int c = p->p[p->at];
        const bool backslash_pair = c == '\\' && p->at + 1 < p->n && p->p[p->at + 1] == '\\';
        if (c == '}')
        {
            if (until == STOP_BRACE)
            {
                p->stopped = '}';
                break;
            }
            return refuse(p, LITRYN_MATH_MALFORMED, p->at, 1, "this } closes no { in the maths");
        }
        if (c == ']' && until == STOP_BRACKET)
        {
            p->stopped = ']';
            break;
        }
        if (c == '^' || c == '_')
        {
            size_t s = LITRYN_MATH_NONE;
            TRY(scripts(p, LITRYN_MATH_NONE, variant, &s));
            if (p->refused)
            {
                return LITRYN_OK;
            }
            TRY(litryn_vector_append(&p->stack, &s, 1));
            continue;
        }
        if (c == '&' || backslash_pair)
        {
            if (until == STOP_CELL)
            {
                p->stopped = c == '&' ? '&' : '\\';
                break;
            }
            if (until != STOP_END || !p->display)
            {
                return refuse(p, LITRYN_MATH_ALIGNMENT, p->at, c == '&' ? 1 : 2,
                              p->display ? "& and \\\\ stand at an equation's top level, or in a "
                                           "matrix"
                                         : "& and \\\\ align and break the lines of an "
                                           "\\equation, not inline maths");
            }
            litryn_math_node mark =
                blank(c == '&' ? LITRYN_MATH_ALIGN : LITRYN_MATH_NEWLINE, p->at, c == '&' ? 1 : 2);
            p->at += c == '&' ? 1 : 2;
            size_t index;
            TRY(add(p, mark, &index));
            TRY(litryn_vector_append(&p->stack, &index, 1));
            continue;
        }
        if (c == '\\' && p->at + 1 < p->n && letter(p->p[p->at + 1]))
        {
            const size_t saved = p->at;
            ++p->at;
            const size_t k = word_length(p);
            const command *cmd = lookup(p->p + p->at, k);
            p->at = saved;
            if (cmd && cmd->kind == CMD_RIGHT && until == STOP_RIGHT)
            {
                p->stopped = 'R';
                break;
            }
            if (cmd && cmd->kind == CMD_END && until == STOP_CELL)
            {
                p->stopped = 'E';
                break;
            }
        }
        size_t a = LITRYN_MATH_NONE;
        TRY(atom(p, variant, &a));
        if (p->refused)
        {
            return LITRYN_OK;
        }
        /* \limits and \nolimits after a large operator or a named one. */
        for (;;)
        {
            const size_t before = p->at;
            skip_space(p);
            if (p->at + 7 <= p->n && !memcmp(p->p + p->at, "\\limits", 7) &&
                (p->at + 7 == p->n || !letter(p->p[p->at + 7])))
            {
                if (at(p, a)->atom != LITRYN_MATH_OP)
                {
                    return refuse(p, LITRYN_MATH_MALFORMED, p->at, 7,
                                  "\\limits and \\nolimits follow a large operator");
                }
                at(p, a)->limits = at(p, a)->always_limits = true;
                p->at += 7;
                continue;
            }
            if (p->at + 9 <= p->n && !memcmp(p->p + p->at, "\\nolimits", 9) &&
                (p->at + 9 == p->n || !letter(p->p[p->at + 9])))
            {
                if (at(p, a)->atom != LITRYN_MATH_OP)
                {
                    return refuse(p, LITRYN_MATH_MALFORMED, p->at, 9,
                                  "\\limits and \\nolimits follow a large operator");
                }
                at(p, a)->limits = at(p, a)->always_limits = false;
                p->at += 9;
                continue;
            }
            p->at = before;
            break;
        }
        TRY(scripts(p, a, variant, &a));
        if (p->refused)
        {
            return LITRYN_OK;
        }
        TRY(litryn_vector_append(&p->stack, &a, 1));
    }
    litryn_math_node list = blank(LITRYN_MATH_LIST, start, p->at - start);
    list.first = p->items.length;
    list.count = p->stack.length - base;
    TRY(litryn_vector_append(&p->items, (const size_t *)p->stack.data + base, list.count));
    p->stack.length = base;
    return add(p, list, out);
}

void litryn_math_tree_destroy(litryn_math_tree *t)
{
    if (!t)
    {
        return;
    }
    if (t->nodes)
    {
        litryn_deallocate(t->allocator, t->nodes, t->node_count * sizeof(*t->nodes),
                          _Alignof(litryn_math_node));
    }
    if (t->items)
    {
        litryn_deallocate(t->allocator, t->items, t->item_count * sizeof(*t->items),
                          _Alignof(size_t));
    }
    *t = (litryn_math_tree){0};
}

litryn_result litryn_math_parse(litryn_allocator allocator, const unsigned char *payload,
                                size_t length, bool display, litryn_math_tree *out,
                                litryn_math_parse_report *report)
{
    if (!out || !report || (!payload && length) || !litryn_allocator_is_valid(allocator))
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *out = (litryn_math_tree){0};
    *report = (litryn_math_parse_report){0};
    parser p = {
        .allocator = allocator, .p = payload, .n = length, .display = display, .report = report};
    litryn_result s = litryn_vector_init(&p.nodes, allocator, sizeof(litryn_math_node),
                                         _Alignof(litryn_math_node));
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&p.items, allocator, sizeof(size_t), _Alignof(size_t));
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&p.stack, allocator, sizeof(size_t), _Alignof(size_t));
    }
    size_t root = LITRYN_MATH_NONE;
    if (s == LITRYN_OK)
    {
        s = parse_list(&p, STOP_END, VARIANT_ITALIC, &root);
    }
    /* Exactly sized copies, so the tree's storage is its own and destroy knows its sizes. */
    if (s == LITRYN_OK && !p.refused)
    {
        out->allocator = allocator;
        out->root = root;
        out->node_count = p.nodes.length;
        out->item_count = p.items.length;
        s = litryn_allocate(allocator, out->node_count * sizeof(litryn_math_node),
                            _Alignof(litryn_math_node), (void **)&out->nodes);
        if (s == LITRYN_OK && out->item_count)
        {
            s = litryn_allocate(allocator, out->item_count * sizeof(size_t), _Alignof(size_t),
                                (void **)&out->items);
        }
        if (s == LITRYN_OK)
        {
            memcpy(out->nodes, p.nodes.data, out->node_count * sizeof(litryn_math_node));
            if (out->item_count)
            {
                memcpy(out->items, p.items.data, out->item_count * sizeof(size_t));
            }
        }
        else
        {
            litryn_math_tree_destroy(out);
        }
    }
    litryn_vector_destroy(&p.nodes);
    litryn_vector_destroy(&p.items);
    litryn_vector_destroy(&p.stack);
    if (s != LITRYN_OK)
    {
        *report = (litryn_math_parse_report){0};
    }
    return s;
}

void litryn_math_classes(const litryn_math_tree *tree, const size_t *items, size_t count, bool lead,
                         litryn_math_class *out)
{
    litryn_math_class previous = lead ? LITRYN_MATH_ORD : LITRYN_MATH_OP;
    bool any = lead;
    size_t previous_index = SIZE_MAX;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_math_node *n = &tree->nodes[items[i]];
        if (n->kind == LITRYN_MATH_SPACE)
        {
            continue;
        }
        out[i] = n->atom;
        if (out[i] == LITRYN_MATH_BIN &&
            (!any || previous == LITRYN_MATH_BIN || previous == LITRYN_MATH_OP ||
             previous == LITRYN_MATH_REL || previous == LITRYN_MATH_OPEN ||
             previous == LITRYN_MATH_PUNCT))
        {
            out[i] = LITRYN_MATH_ORD;
        }
        if (previous_index != SIZE_MAX && out[previous_index] == LITRYN_MATH_BIN &&
            (out[i] == LITRYN_MATH_REL || out[i] == LITRYN_MATH_CLOSE ||
             out[i] == LITRYN_MATH_PUNCT))
        {
            out[previous_index] = LITRYN_MATH_ORD;
        }
        previous = out[i];
        previous_index = i;
        any = true;
    }
    if (previous_index != SIZE_MAX && out[previous_index] == LITRYN_MATH_BIN)
    {
        out[previous_index] = LITRYN_MATH_ORD;
    }
}

litryn_result litryn_math_breaks(litryn_allocator allocator, const litryn_math_tree *tree,
                                 bool display, litryn_math_break *out, size_t *count)
{
    if (!tree || !tree->nodes || !count || tree->root >= tree->node_count)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    *count = 0;
    const litryn_math_node *root = &tree->nodes[tree->root];
    if (display || root->kind != LITRYN_MATH_LIST || root->count < 2)
    {
        return LITRYN_OK;
    }
    if (root->count > SIZE_MAX / sizeof(litryn_math_class))
    {
        return LITRYN_ERROR_LIMIT;
    }
    litryn_math_class *classes = NULL;
    TRY(litryn_allocate(allocator, root->count * sizeof(litryn_math_class),
                        _Alignof(litryn_math_class), (void **)&classes));
    const size_t *items = tree->items + root->first;
    litryn_math_classes(tree, items, root->count, false, classes);
    /* The last atom: nothing breaks after it, nor after anything only spaces follow. */
    size_t last = root->count;
    while (last > 0 && tree->nodes[items[last - 1]].kind == LITRYN_MATH_SPACE)
    {
        --last;
    }
    size_t n = 0;
    for (size_t i = 0; i + 1 < last; ++i)
    {
        const litryn_math_node *q = &tree->nodes[items[i]];
        const litryn_math_node *next = &tree->nodes[items[i + 1]];
        if (q->kind == LITRYN_MATH_SPACE ||
            (classes[i] != LITRYN_MATH_BIN && classes[i] != LITRYN_MATH_REL) ||
            (next->kind != LITRYN_MATH_SPACE && classes[i + 1] == LITRYN_MATH_REL))
        {
            continue;
        }
        if (out)
        {
            out[n] = (litryn_math_break){.item = i,
                                         .penalty = classes[i] == LITRYN_MATH_REL
                                                        ? LITRYN_MATH_REL_PENALTY
                                                        : LITRYN_MATH_BIN_PENALTY};
        }
        ++n;
    }
    litryn_deallocate(allocator, classes, root->count * sizeof(litryn_math_class),
                      _Alignof(litryn_math_class));
    *count = n;
    return LITRYN_OK;
}

const char *litryn_math_close_name(const unsigned char *name, size_t length)
{
    /* No maths name is long: one written longer than any by more than two edits is close to
     * none, and a shorter one's search needs no allocation. */
    size_t longest = 0;
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i)
    {
        const size_t n = strlen(commands[i].name);
        longest = n > longest ? n : longest;
    }
    litryn_close_name search;
    if (length > longest + 2 ||
        litryn_close_name_start(&search, (litryn_allocator){0}, name, length) != LITRYN_OK)
    {
        return NULL;
    }
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i)
    {
        litryn_close_name_offer(&search, commands[i].name, strlen(commands[i].name));
    }
    const char *found = litryn_close_name_found(&search, NULL);
    litryn_close_name_finish(&search);
    return found;
}
