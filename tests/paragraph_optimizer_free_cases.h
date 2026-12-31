/* Paragraphs set free where they stand so and beside what their lines meet where they do not
 * (PARAGRAPH_OPTIMIZATION "Free and beside"), in a flow whose blocks, regions and text change at
 * random, one in four with footnotes, whose own text changes too, one in three with drop caps,
 * first lines that end where they are told and split paragraphs instead of blocks and shapes, which
 * no flow has beside them, and one in three with tables instead of those, and in one in four its
 * regions the columns of frames that balance, some of its paragraphs across them in every third
 * such: the reference build, the interactive one and the
 * complete traversal set the same lines and rows, a store's kept plans too at every change, and a
 * walk over the last generation that is told which paragraphs changed, in one place or several, and
 * each paragraph stands as the rule states it. */

enum
{
    FREE_REGIONS = 6, /* The most of a random flow's, but of a wide one's. */
    FREE_ROOMS = 9,   /* The most of a wide one's and of one made by hand. */
    FREE_WIDE =
        1000000, /* The first seed of a wide one, in which three frames of three columns stand. */
    FREE_BANDS = 200, /* Of a frame's regions where paragraphs stand across its columns. */
    FREE_BLOCKS = 5,
    FREE_PARAGRAPHS = 24,
    FREE_NOTES = 8,
    FREE_ALL = FREE_PARAGRAPHS + FREE_NOTES,
    FREE_KINDS = 6,
    FREE_LETTERS = 11, /* With the kinds whose paragraphs are objects (objects_in_text). */
    FREE_STEPS = 12,
    FREE_EDITS = 4, /* The most of a step. */
    FREE_TEXT = 6000,
    FREE_WHOLE = FREE_TEXT + 200 * FREE_NOTES,
    /* What its words hold: tall ones, which no certificate of lines alike allows (free_certify),
     * footnote marks, 'Y' and the digit of the note's body, and text of other sizes. */
    FREE_TALL = 1,
    FREE_NOTED = 2,
    FREE_SIZED = 4
};

/* Heights are whole steps, a shape's edges leaning one unit a step. */
#define FREE_UNIT LITRYN_PARAGRAPH_ROOM_STEP

/* What a paragraph's first letter gives it, 'A' the first kind's. */
typedef struct free_kind
{
    litryn_paragraph_block_space space;
    litryn_paragraph_keep keep;
    litryn_layout_unit indent, first;
    bool line_oriented;
    /* In a dressed flow: its drop cap's lines and width, after how many of its words its first line
     * must end, and its lanes; zero for none. */
    litryn_paragraph_flow_cap cap;
    size_t first_words;
    unsigned lanes;
    /* In a flow with tables, a cell's paragraph: the cell's alignment, one more than it, zero for
     * no cell's; whether it goes on in the cell before it; and of the cell it opens the rows and,
     * quarter-turned, the measure, of the row it closes the least height, and the space above the
     * table it opens and below the one it closes. */
    unsigned char align;
    bool goes_on;
    unsigned rows;
    litryn_layout_unit turned, least, beside[2];
    /* In a flow whose regions are frames' columns: across how many of them, the last ones where
     * `right`; zero for its own alone. */
    unsigned across;
    bool right;
    unsigned char turns; /* Its own litryn_paragraph_scoring.across, where the flow has one. */
} free_kind;

/* A paragraph's place in a table, zero for none. */
typedef struct free_cell
{
    litryn_layout_unit least, turned, beside[2];
    unsigned rows;
    unsigned char cell, role;
    bool kept; /* Its row with the next one. */
} free_cell;

typedef struct free_flow
{
    litryn_paragraph_region regions[FREE_ROOMS];
    litryn_u64 shaped[FREE_ROOMS];
    litryn_paragraph_wrap wraps[FREE_BLOCKS];
    size_t region_count, wrap_count;
    free_kind kinds[FREE_LETTERS];
    bool keeps, indents, composers, shapes, certified, noted;
    bool sized; /* Words of other sizes, whose leading their lines take (free_part). */
    bool bare;  /* Without blocks and shapes. */
    bool dressed, split, tabled;
    /* How many of its regions are one frame's columns, alike, zero for none, and what the flow
     * gives each (litryn_paragraph_flow.region_starts, .balance). */
    size_t frame;
    unsigned char starts[FREE_ROOMS], balance[FREE_ROOMS];
    bool spanned; /* Some of its paragraphs stand across a frame's columns. */
    /* Its paragraphs have litryn_paragraph_scoring.across, each its kind's: a hyphen may end no
     * column, or no right page, the regions or frames being left and right ones in turn. */
    bool turns;
    unsigned char rules[FREE_ALL];
    litryn_paragraph_scoring scoring;    /* The request's, but for the rule, */
    litryn_justification_settings lines; /* and how it sets lines. */
    /* A row's cells and a table's rows, at the most, and its header and footer rows. */
    size_t columns, rows, headers, footers;
    litryn_layout_unit note_measure;
    size_t more[FREE_NOTES]; /* A note's words beside those its digit gives it. */
    free_kind body;
    /* As the text's paragraphs have them, its notes' bodies the last. */
    litryn_paragraph_block_space spaces[FREE_ALL];
    litryn_paragraph_keep keep[FREE_ALL];
    litryn_layout_unit indent[FREE_ALL], line_indents[2 * FREE_ALL];
    bool oriented[FREE_ALL];
    litryn_u64 identity[3 * FREE_ALL];
    unsigned char cap_lines[FREE_ALL];
    litryn_layout_unit cap_widths[FREE_ALL], cap_pitches[FREE_ALL];
    size_t cap_ends[FREE_ALL], first_ends[FREE_ALL];
    unsigned lanes[FREE_ALL], across[FREE_ALL];
    bool right[FREE_ALL];
    litryn_layout_unit lane_measures[FREE_ALL], across_measures[FREE_ALL];
    free_cell table[FREE_ALL];
    unsigned char cells[FREE_ALL], roles[FREE_ALL];
    unsigned row_spans[FREE_ALL];
    litryn_layout_unit row_heights[FREE_ALL], cell_measures[FREE_ALL], table_spaces[2 * FREE_ALL];
    litryn_text_notes notes; /* free_marks makes them, and the flow's owner destroys them. */
    size_t note_count;
} free_flow;

/* A line's extents of `above` and `below` steps, its strut where `strut`. */
static litryn_paragraph_vertical free_extents(litryn_layout_unit above, litryn_layout_unit below,
                                              bool strut)
{
    return (litryn_paragraph_vertical){.above = above * FREE_UNIT,
                                       .below = below * FREE_UNIT,
                                       .ascent = strut ? 0 : above * FREE_UNIT,
                                       .leading = strut ? (above + below) * FREE_UNIT : 0};
}

/* Of the fixtures' text, one layout unit high, `steps`, in text of the key's size as many more or
 * fewer, whole. */
static litryn_layout_unit free_steps(const litryn_typesetting_key *key, litryn_u64 steps)
{
    const litryn_quantity_rational size = key->size.absolute;
    return (litryn_layout_unit)(size.numerator * steps * (UINT64_C(1) << 32) / size.denominator);
}

/* What text of a key gives its line in a flow of sizes: the leading of its size, or in italic none,
 * which stands a little above the strut of a line without text that leads. */
static litryn_paragraph_vertical_certificate free_part(const litryn_typesetting_key *key)
{
    const bool leads = key->style == LITRYN_TYPOGRAPHY_NORMAL_STYLE;
    return (litryn_paragraph_vertical_certificate){
        .certified = true,
        .leads = leads,
        .vertical =
            free_extents(free_steps(key, leads ? 12 : 14), free_steps(key, leads ? 8 : 6), leads)};
}

static void free_join(litryn_paragraph_vertical *into, litryn_paragraph_vertical v)
{
    into->above = v.above > into->above ? v.above : into->above;
    into->below = v.below > into->below ? v.below : into->below;
    into->ascent = v.ascent > into->ascent ? v.ascent : into->ascent;
    into->leading = v.leading > into->leading ? v.leading : into->leading;
}

static litryn_result free_height(void *user, const litryn_line_compose_view *v, size_t line,
                                 litryn_paragraph_vertical *out)
{
    const free_flow *f = user;
    if (!f->sized)
    {
        const litryn_result status = region_height(NULL, v, line, out);
        out->above *= FREE_UNIT;
        out->below *= FREE_UNIT;
        return status;
    }
    *out = (litryn_paragraph_vertical){0};
    bool leads = false;
    const litryn_line_compose_line l = litryn_line_compose_line_at(v, line);
    for (size_t i = l.first_run; i < l.first_run + l.run_count; ++i)
    {
        const litryn_paragraph_vertical_certificate part =
            free_part(&litryn_line_compose_run_at(v, i).record->key);
        free_join(out, part.vertical);
        leads = leads || part.leads;
    }
    if (!leads)
        free_join(out, free_extents(12, 8, true));
    return LITRYN_OK;
}

static litryn_result free_certify(void *user, const litryn_paragraph_vertical_intrinsic_request *q,
                                  litryn_paragraph_vertical_certificate *out)
{
    const free_flow *f = user;
    if (f->sized && q->fragment)
        *out = free_part(&q->fragment->key);
    else if (f->sized)
        *out = (litryn_paragraph_vertical_certificate){.certified = true,
                                                       .unled = free_extents(12, 8, true)};
    else
        *out = (litryn_paragraph_vertical_certificate){
            .certified = true, .vertical = {.above = 12 * FREE_UNIT, .below = 8 * FREE_UNIT}};
    return LITRYN_OK;
}

/* A shaped region's room: whole (1), its left edge leaning in (2), or a pillar in its middle that
 * begins a third of the way down (3). */
static litryn_result free_room(void *user, size_t region, litryn_layout_unit top,
                               litryn_layout_unit height,
                               litryn_layout_unit out[2 * LITRYN_PARAGRAPH_STRETCHES],
                               size_t *count)
{
    const free_flow *f = user;
    const litryn_layout_unit full = f->regions[region].measure;
    const litryn_layout_unit end = (top + height) / FREE_UNIT;
    const unsigned kind = (unsigned)(f->shaped[region] % 4);
    *count = 1;
    out[0] = kind == 2 ? end / 2 : 0;
    out[1] = full;
    if (kind == 3 && top + height > f->regions[region].extent / 3)
    {
        *count = 2;
        out[1] = full * 2 / 5;
        out[2] = full * 3 / 5;
        out[3] = full;
    }
    if (out[1] - out[0] < full / 4 + (full % 4 != 0))
        *count = 0;
    return LITRYN_OK;
}

static litryn_paragraph_wrap free_block(uint64_t *r, const free_flow *f)
{
    litryn_paragraph_wrap w;
    w.region = draw(r, f->region_count);
    const litryn_paragraph_region at = f->regions[w.region];
    const size_t measure = (size_t)at.measure;
    w.top = (litryn_layout_unit)draw(r, (size_t)(at.extent / FREE_UNIT)) * FREE_UNIT;
    w.bottom = w.top + (litryn_layout_unit)(1 + draw(r, 70)) * FREE_UNIT;
    const size_t left = draw(r, 3) ? 0 : draw(r, measure);
    w.left = (litryn_layout_unit)left;
    w.right = w.left + 1 + (litryn_layout_unit)draw(r, measure - left);
    w.column = draw(r, 8) == 0;
    return w;
}

static void free_add(free_flow *f, litryn_paragraph_wrap w)
{
    size_t at = f->wrap_count++;
    for (; at && f->wraps[at - 1].region > w.region; --at)
        f->wraps[at] = f->wraps[at - 1];
    f->wraps[at] = w;
}

static void free_take(free_flow *f, size_t at)
{
    --f->wrap_count;
    for (; at < f->wrap_count; ++at)
        f->wraps[at] = f->wraps[at + 1];
}

static void free_region(uint64_t *r, free_flow *f, size_t at, bool alike)
{
    static const int64_t measures[] = {60, 90, 140, 200, 300};
    f->regions[at].measure = alike && at ? f->regions[at - 1].measure : measures[draw(r, 5)];
    f->regions[at].extent = (litryn_layout_unit)(20 + draw(r, 260)) * FREE_UNIT;
}

/* Blocks past a changed region's measure keep within it. */
static void free_clip(free_flow *f)
{
    for (size_t i = f->wrap_count; i-- > 0;)
    {
        const litryn_layout_unit measure = f->regions[f->wraps[i].region].measure;
        if (f->wraps[i].right > measure)
            f->wraps[i].right = measure;
        if (f->wraps[i].left >= f->wraps[i].right)
            free_take(f, i);
    }
}

static size_t free_words(uint64_t *r, char *text, size_t words, unsigned with)
{
    static const char *const kinds[] = {"a", "of", "nets", "gulls", "harbour"};
    static const char *const formats[] = {"font-size:2em", "font-size:0.5em", "italic:true"};
    size_t n = 0;
    for (size_t i = 0; i < words; ++i)
    {
        /* A tall one now and then. */
        const char *word = !(with & FREE_TALL) || draw(r, 40) ? kinds[draw(r, 5)] : "Q";
        if ((with & FREE_SIZED) && draw(r, 3) == 0)
            n += (size_t)snprintf(text + n, 40, " \\format(%s){%s}", formats[draw(r, 3)], word);
        else
            n += (size_t)snprintf(text + n, 16, " %s", word);
        if ((with & FREE_NOTED) && !draw(r, 12))
            n += (size_t)snprintf(text + n, 4, "Y%zu", draw(r, 10));
    }
    return n;
}

/* The notes' digits, in order. */
static void free_digits(const char *text, char digits[FREE_NOTES + 1])
{
    size_t n = 0;
    for (; n < FREE_NOTES && (text = strchr(text, 'Y')) != NULL; ++text)
        digits[n++] = text[1];
    digits[n] = 0;
}

/* The text and the bodies of its first FREE_NOTES notes, of kind 'Z', twice its digit in words and
 * its own more. */
static size_t free_whole(const free_flow *f, const char *text, size_t paragraphs,
                         char whole[FREE_WHOLE])
{
    static const char *const words[] = {" gulls", " of", " a", " harbour", " nets"};
    char digits[FREE_NOTES + 1] = {0};
    size_t n = (size_t)snprintf(whole, FREE_WHOLE, "%s", text);
    if (f->noted)
        free_digits(text, digits);
    for (size_t k = 0; digits[k]; ++k)
    {
        n += (size_t)snprintf(whole + n, 4, "\n\nZ");
        for (size_t i = 0; i < 2 * (size_t)(digits[k] - '0') + f->more[k]; ++i)
            n += (size_t)snprintf(whole + n, 16, "%s", words[(i + k) % 5]);
    }
    return paragraphs + strlen(digits);
}

/* The paragraph after the first of `text`. */
static const char *free_next(const char *text)
{
    text = strstr(text, "\n\n");
    return text ? text + 2 : "";
}

/* What is other in the bodies of `now`, which start at its paragraph `text`, than in those of the
 * last step's `was`, told after what `changed` tells of the text: each where there are as many,
 * and the one `also` as if it were, else all from the first other one on. */
static bool free_bodies(const char *was, size_t was_text, size_t was_all, const char *now,
                        size_t text, size_t all, size_t also, litryn_vector *changed)
{
    for (size_t i = 0; i < was_text; ++i)
        was = free_next(was);
    for (size_t i = 0; i < text; ++i)
        now = free_next(now);
    const size_t before = was_all - was_text;
    const size_t count = all - text;
    for (size_t k = 0; k < before || k < count; ++k)
    {
        const size_t length = strcspn(was, "\n");
        const bool same =
            k < before && k < count && length == strcspn(now, "\n") && !memcmp(was, now, length);
        was = free_next(was);
        now = free_next(now);
        if (same && !(k == also && before == count))
            continue;
        const litryn_edit_range one = {was_text + k, before == count ? was_text + k + 1 : was_all,
                                       before == count ? 1 : count - k};
        litryn_edit_range *last = (litryn_edit_range *)changed->data + changed->length;
        if (changed->length && last[-1].end == one.start)
        {
            last[-1].end = one.end;
            last[-1].length += one.length;
        }
        else
            CHECK(litryn_vector_append(changed, &one, 1) == LITRYN_OK);
        if (before != count)
            break;
    }
    return true;
}

static const free_kind *free_kind_of(const free_flow *f, const char *paragraph)
{
    return paragraph[0] == 'Z' ? &f->body : &f->kinds[paragraph[0] - 'A'];
}

/* The tables of a text: paragraphs in a row of kinds that are cells' set theirs in rows of
 * `columns`, `rows` of them at the most in a table, after which another begins. */
static void free_tables(free_flow *f, const char *text, size_t count)
{
    const free_kind *kinds[FREE_ALL];
    for (size_t i = 0; i < count; ++i, text = free_next(text))
        kinds[i] = free_kind_of(f, text);
    memset(f->table, 0, sizeof(f->table));
    for (size_t first = 0, end; f->tabled && first < count; first = end)
    {
        end = first + 1;
        if (!kinds[first]->align)
            continue;
        size_t cell[FREE_ALL];
        cell[first] = 0;
        for (; end < count && kinds[end]->align; ++end)
        {
            cell[end] = cell[end - 1] + !kinds[end]->goes_on;
            if (cell[end] == f->columns * f->rows)
                break;
        }
        const size_t rows = cell[end - 1] / f->columns + 1;
        const size_t headers = f->headers < rows ? f->headers : rows;
        const size_t footers = f->footers < rows - headers ? f->footers : rows - headers;
        const free_kind *opened = kinds[first];
        size_t spanned = 0; /* The row past the last one a cell spans. */
        for (size_t i = first; i < end; ++i)
        {
            const size_t row = cell[i] / f->columns;
            const bool cell_opens = i == first || cell[i] != cell[i - 1];
            const bool cell_closes = i + 1 == end || cell[i] != cell[i + 1];
            const bool row_closes = i + 1 == end || row != cell[i + 1] / f->columns;
            const bool row_opens = i == first || row != cell[i - 1] / f->columns;
            const size_t part = row < headers          ? headers
                                : row < rows - footers ? rows - footers
                                                       : rows;
            opened = cell_opens ? kinds[i] : opened;
            free_cell *c = &f->table[i];
            c->cell = (unsigned char)((cell_opens ? LITRYN_FLOW_CELL_OPENS : 0) |
                                      (row_opens ? LITRYN_FLOW_ROW_OPENS : 0) |
                                      (cell_closes ? LITRYN_FLOW_CELL_CLOSES : 0) |
                                      (row_closes ? LITRYN_FLOW_ROW_CLOSES : 0) |
                                      (i == first ? LITRYN_FLOW_TABLE_OPENS : 0) |
                                      (i + 1 == end ? LITRYN_FLOW_TABLE_CLOSES : 0) |
                                      opened->align << LITRYN_FLOW_CELL_ALIGN_SHIFT);
            c->role = row < headers           ? LITRYN_FLOW_ROW_HEADER
                      : row >= rows - footers ? LITRYN_FLOW_ROW_FOOTER
                                              : LITRYN_FLOW_ROW_BODY;
            c->rows = opened->rows < part - row ? opened->rows : (unsigned)(part - row);
            spanned = c->rows > 1 && row + c->rows > spanned ? row + c->rows : spanned;
            c->turned = opened->turned;
            c->least = row_closes ? kinds[i]->least : 0;
            c->beside[0] = i == first ? kinds[i]->beside[0] : 0;
            c->beside[1] = i + 1 == end ? kinds[i]->beside[1] : 0;
            c->kept =
                !row_closes ||
                (i + 1 < end && (row < headers || row + 1 >= rows - footers || row + 1 < spanned));
        }
    }
}

/* What `changed` tells of the text, and with it the paragraphs whose place in a table is another
 * than it was. */
static bool free_table_changes(const free_cell *was, const free_flow *f, size_t count,
                               litryn_vector *changed)
{
    size_t moved[FREE_ALL];
    size_t n = 0;
    litryn_edit_walk edits = litryn_edit_walk_of(changed->data, changed->length);
    for (size_t i = 0; f->tabled && i < count; ++i)
    {
        const size_t from = litryn_edit_walk_from(&edits, i);
        const free_cell *a = from == SIZE_MAX ? &f->table[i] : &was[from];
        const free_cell *b = &f->table[i];
        if (a->least != b->least || a->turned != b->turned || a->beside[0] != b->beside[0] ||
            a->beside[1] != b->beside[1] || a->rows != b->rows || a->cell != b->cell ||
            a->role != b->role || a->kept != b->kept)
            moved[n++] = i;
    }
    for (size_t k = 0; k < n; ++k)
        CHECK(litryn_edit_ranges_follow(changed, &(litryn_edit_range){moved[k], moved[k] + 1, 1},
                                        1) == LITRYN_OK);
    return true;
}

/* So does it tell of the paragraphs across columns that are no longer `measure` wide each. */
static bool free_across_changes(const free_flow *f, const char *text, size_t count,
                                litryn_layout_unit measure, litryn_vector *changed)
{
    for (size_t i = 0; f->regions[0].measure != measure && i < count; ++i, text = free_next(text))
        CHECK(!free_kind_of(f, text)->across ||
              litryn_edit_ranges_follow(changed, &(litryn_edit_range){i, i + 1, 1}, 1) ==
                  LITRYN_OK);
    return true;
}

/* Its notes, their marks where the text's own paragraphs hold them. */
static bool free_marks(free_flow *f, const char *text, const litryn_typesetting_view *v,
                       size_t paragraphs)
{
    size_t marks[FREE_NOTES];
    litryn_text_notes_destroy(&f->notes);
    f->note_count = 0;
    for (size_t i = 0; f->noted && i < paragraphs; ++i)
    {
        const litryn_typesetting_paragraph p = litryn_typesetting_paragraph_at(v, i);
        const char *c = text;
        for (size_t at = 0; at < p.logical_length && f->note_count < FREE_NOTES; ++c)
        {
            /* A \format call and its end are no text, a forced line end is a byte of it. */
            if (!strncmp(c, "\\newline()", 10))
            {
                c += 9;
                ++at;
            }
            else if (*c == '\\')
                c = strchr(c, '{');
            else if (*c != '}')
            {
                if (*c == 'Y')
                    marks[f->note_count++] = p.logical_start + at;
                ++at;
            }
        }
        text = free_next(text);
    }
    return footnotes(&f->notes, v, marks, f->note_count);
}

/* The text with a paragraph put, one of `letters` kinds, changed (cut from a byte of it on and
 * grown, or to another kind) or taken out. */
static size_t free_edit(uint64_t *r, char *text, size_t paragraphs, size_t letters, unsigned with,
                        litryn_edit_range *changed)
{
    const size_t at = draw(r, paragraphs);
    const unsigned what = (unsigned)draw(r, 7);
    char *from = text;
    for (size_t i = 0; i < at; ++i)
        from = strstr(from, "\n\n") + 2;
    char *end = strstr(from, "\n\n");
    end = end ? end : from + strlen(from);
    char rest[FREE_TEXT];
    char grown[600];
    size_t n = 0;
    *changed = (litryn_edit_range){at, at + 1, 1};
    if (what == 0 && paragraphs < FREE_PARAGRAPHS - 1)
    {
        /* A paragraph before it. */
        n = (size_t)snprintf(grown, sizeof(grown), "%c", (int)('A' + draw(r, letters)));
        n += grown[0] < 'A' + FREE_KINDS ? free_words(r, grown + n, draw(r, 14), with) : 0;
        n += (size_t)snprintf(grown + n, 3, "\n\n");
        end = from;
        *changed = (litryn_edit_range){at, at, 1};
        ++paragraphs;
    }
    else if (what == 1 && at + 1 < paragraphs)
    {
        end += 2;
        *changed = (litryn_edit_range){at, at + 1, 0};
        --paragraphs;
    }
    else if (what == 2)
    {
        /* Another kind, of the text's or of an object's: its settings are others. */
        const bool object = from[0] >= 'A' + FREE_KINDS;
        end = from + 1;
        n = 1;
        grown[0] = (char)((object ? 'A' + FREE_KINDS : 'A') +
                          draw(r, object ? letters - FREE_KINDS : FREE_KINDS));
    }
    else
    {
        /* Some words of it, from a space on. */
        const size_t length = (size_t)(end - from);
        size_t cut = 1 + draw(r, length);
        while (cut < length && from[cut] != ' ')
            ++cut;
        from += cut;
        size_t gone = draw(r, 3) ? 0 : draw(r, (size_t)(end - from) + 1);
        while (from + gone < end && from[gone] != ' ')
            ++gone;
        end = from + gone;
        n = free_words(r, grown, draw(r, 5) + (gone ? 0 : 1), with);
    }
    const size_t tail = strlen(end);
    memcpy(rest, end, tail + 1);
    memcpy(from, grown, n);
    memcpy(from + n, rest, tail + 1);
    return paragraphs;
}

/* Where paragraph i's first line must end, after `words` of its words, from its start: SIZE_MAX
 * where it has no more. */
static size_t free_first_end(const litryn_typesetting_view *v, size_t i, size_t words)
{
    if (!words || words >= test_records_in(v, LITRYN_PARAGRAPH_BREAKS, i))
        return SIZE_MAX;
    return test_break_in(v, i, words - 1).logical_boundary -
           litryn_typesetting_paragraph_at(v, i).logical_start;
}

static void free_paragraphs(free_flow *f, const char *text, const litryn_typesetting_view *v,
                            size_t count)
{
    for (size_t i = 0; i < count; ++i)
    {
        const free_kind *k = free_kind_of(f, text);
        const free_cell *c = &f->table[i];
        f->spaces[i] = k->space;
        f->keep[i] = k->keep;
        if (c->cell && !(c->cell & LITRYN_FLOW_TABLE_CLOSES))
            f->keep[i].with_next = c->kept;
        f->cells[i] = c->cell;
        f->roles[i] = c->role;
        f->row_spans[i] = c->rows > 1 ? c->rows : 0;
        f->row_heights[i] = c->least;
        f->cell_measures[i] = c->turned;
        f->table_spaces[2 * i] = c->beside[0];
        f->table_spaces[2 * i + 1] = c->beside[1];
        f->indent[i] = k->indent;
        f->line_indents[2 * i] = k->first;
        f->line_indents[2 * i + 1] = 0;
        f->oriented[i] = k->line_oriented;
        f->cap_lines[i] = (unsigned char)k->cap.lines;
        f->cap_widths[i] = k->cap.width;
        f->cap_pitches[i] = k->cap.pitch;
        f->cap_ends[i] = k->cap.end;
        /* A turned cell's lines end at their own ends alone. */
        f->first_ends[i] = c->turned ? SIZE_MAX : free_first_end(v, i, k->first_words);
        f->lanes[i] = c->turned || k->across ? 0 : k->lanes;
        f->lane_measures[i] = f->lanes[i] ? f->regions[0].measure / f->lanes[i] : 0;
        f->across[i] = k->across;
        f->right[i] = k->right;
        /* The columns, 10 apart. */
        f->across_measures[i] =
            k->across ? (f->regions[0].measure + 10) * (litryn_layout_unit)k->across - 10 : 0;
        f->identity[3 * i] = (litryn_u64)(text[0] - 'A') + 1;
        f->identity[3 * i + 1] = (litryn_u64)c->turned;
        f->identity[3 * i + 2] = (litryn_u64)f->across_measures[i];
        text = free_next(text);
    }
}

static litryn_result free_scoring(void *user, size_t i, litryn_paragraph_scoring *out)
{
    const free_flow *f = user;
    *out = f->scoring;
    out->across = f->rules[i];
    return LITRYN_OK;
}

static litryn_justification_settings free_lines(void *user, size_t i)
{
    (void)i;
    return ((const free_flow *)user)->lines;
}

/* A request's settings, for each of `count` paragraphs with the rule of its kind for hyphens at a
 * column's end. */
static void free_turns(free_flow *f, const char *text, size_t count,
                       litryn_paragraph_optimizer_request *q)
{
    for (size_t i = 0; f->turns && i < count; ++i, text = free_next(text))
    {
        f->rules[i] = free_kind_of(f, text)->turns;
    }
    f->scoring = q->scoring;
    f->lines =
        (litryn_justification_settings){q->start_aligned, q->justify_last, q->fitting != NULL};
    q->own_scoring = f->turns ? free_scoring : NULL;
    q->own_lines = f->turns ? free_lines : NULL;
    q->own_user = f;
}

/* Now and then a kind gets another such rule: so do its paragraphs change. */
static bool free_turns_change(uint64_t *r, free_flow *f, const char *text, size_t count,
                              litryn_vector *changed)
{
    if (!f->turns || draw(r, 4))
        return true;
    free_kind *k = &f->kinds[draw(r, FREE_KINDS)];
    const unsigned char was = k->turns;
    k->turns = (unsigned char)draw(r, 3);
    for (size_t i = 0; k->turns != was && i < count; ++i, text = free_next(text))
        CHECK(free_kind_of(f, text) != k ||
              litryn_edit_ranges_follow(changed, &(litryn_edit_range){i, i + 1, 1}, 1) ==
                  LITRYN_OK);
    return true;
}

static litryn_paragraph_flow free_request(free_flow *f, size_t count)
{
    return (litryn_paragraph_flow){.regions = f->regions,
                                   .region_count = f->region_count,
                                   .region_starts = f->frame || f->turns ? f->starts : NULL,
                                   .balance = f->frame ? f->balance : NULL,
                                   .vertical = free_height,
                                   .vertical_user = f,
                                   .vertical_intrinsic = f->certified ? free_certify : NULL,
                                   .spacing = f->spaces,
                                   .spacing_count = count,
                                   .keeps = f->keeps ? f->keep : NULL,
                                   .keep_count = f->keeps ? count : 0,
                                   .indents = f->indents ? f->indent : NULL,
                                   .indent_count = f->indents ? count : 0,
                                   .line_indents = f->indents ? f->line_indents : NULL,
                                   .line_oriented = f->composers ? f->oriented : NULL,
                                   .composer_count = f->composers ? count : 0,
                                   .paragraph_identity = f->identity,
                                   .identity_count = count,
                                   .identity_words = 3,
                                   .cap_lines = f->dressed ? f->cap_lines : NULL,
                                   .cap_widths = f->dressed ? f->cap_widths : NULL,
                                   .cap_pitches = f->dressed ? f->cap_pitches : NULL,
                                   .cap_ends = f->dressed ? f->cap_ends : NULL,
                                   .cap_count = f->dressed ? count : 0,
                                   .first_line_ends = f->dressed ? f->first_ends : NULL,
                                   .first_line_count = f->dressed ? count : 0,
                                   .split_lanes = f->split ? f->lanes : NULL,
                                   .split_measures = f->split ? f->lane_measures : NULL,
                                   .split_count = f->split ? count : 0,
                                   .span_columns = f->spanned ? f->across : NULL,
                                   .span_right = f->spanned ? f->right : NULL,
                                   .span_measures = f->spanned ? f->across_measures : NULL,
                                   .span_count = f->spanned ? count : 0,
                                   .cells = f->tabled ? f->cells : NULL,
                                   .row_heights = f->tabled ? f->row_heights : NULL,
                                   .row_roles = f->tabled ? f->roles : NULL,
                                   .row_spans = f->tabled ? f->row_spans : NULL,
                                   .cell_measures = f->tabled ? f->cell_measures : NULL,
                                   .table_spaces = f->tabled ? f->table_spaces : NULL,
                                   .cell_count = f->tabled ? count : 0,
                                   .notes = f->note_count ? &f->notes : NULL,
                                   .note_count = f->note_count,
                                   .note_gap = f->note_count ? 5 * FREE_UNIT : 0,
                                   .note_measure = f->note_count ? f->note_measure : 0,
                                   .wraps = f->wrap_count ? f->wraps : NULL,
                                   .wrap_count = f->wrap_count,
                                   .shaped = f->shapes ? f->shaped : NULL,
                                   .room = f->shapes ? free_room : NULL,
                                   .room_user = f};
}

/* Whether a line of `height` at `top` of the region stands free at `measure` there. */
static bool free_stands(const free_flow *f, size_t region, litryn_layout_unit top,
                        litryn_layout_unit height, litryn_layout_unit measure)
{
    const size_t at = region < f->region_count ? region : f->region_count - 1;
    if (f->regions[at].measure != measure)
        return false;
    if (region == f->region_count || !height)
        return true;
    for (size_t i = 0; i < f->wrap_count; ++i)
        if (f->wraps[i].region == region && (f->wraps[i].column || top < f->wraps[i].bottom) &&
            top + height > f->wraps[i].top)
        {
            /* Only a block that leaves the line all of the region but nothing is met; none is. */
            return false;
        }
    if (f->shapes && f->shaped[region])
    {
        litryn_layout_unit room[2 * LITRYN_PARAGRAPH_STRETCHES];
        size_t count;
        (void)free_room((void *)f, region, top, height, room, &count);
        return count == 1 && !room[0] && room[1] == measure;
    }
    return true;
}

/* Whether a region after `region` is `height` high. */
static bool free_later(const free_flow *f, size_t region, litryn_layout_unit height)
{
    while (++region < f->region_count)
        if (f->regions[region].extent >= height)
            return true;
    return false;
}

/* The stretches of a region that a line of `height` at `top` may stand in, unit by unit: neither in
 * a block it meets nor out of a shape's room, a quarter of the region wide at least. None where a
 * block ends the column there. */
static size_t free_band(const free_flow *f, size_t region, litryn_layout_unit top,
                        litryn_layout_unit height,
                        litryn_layout_unit out[2 * LITRYN_PARAGRAPH_STRETCHES], bool *column)
{
    const litryn_layout_unit measure = f->regions[region].measure;
    const bool shaped = f->shapes && f->shaped[region];
    litryn_layout_unit room[2 * LITRYN_PARAGRAPH_STRETCHES] = {0, measure};
    size_t rooms = 1;
    if (shaped)
        (void)free_room((void *)f, region, top, height, room, &rooms);
    size_t count = 0;
    litryn_layout_unit from = 0;
    for (litryn_layout_unit x = 0; x <= measure; ++x)
    {
        bool open = false;
        for (size_t i = 0; x < measure && i < rooms; ++i)
            open |= x >= room[2 * i] && x < room[2 * i + 1];
        for (size_t i = 0; i < f->wrap_count; ++i)
        {
            const litryn_paragraph_wrap *w = &f->wraps[i];
            const bool met =
                w->region == region && (w->column || top < w->bottom) && top + height > w->top;
            open &= !met || x < w->left || x >= w->right;
            *column |= met && w->column;
        }
        if (open)
            continue;
        if (4 * (x - from) >= measure && count < LITRYN_PARAGRAPH_STRETCHES)
        {
            out[2 * count] = from;
            out[2 * count++ + 1] = x;
        }
        from = x + 1;
    }
    return *column ? 0 : count;
}

/* Whether a line of `height` finds a stretch anywhere in a region from `region` on, one higher than
 * the region at its top. */
static bool free_open(const free_flow *f, size_t region, litryn_layout_unit height)
{
    for (; region < f->region_count; ++region)
    {
        bool column = false;
        litryn_layout_unit room[2 * LITRYN_PARAGRAPH_STRETCHES];
        for (litryn_layout_unit top = 0;
             !column && (!top || top + height <= f->regions[region].extent); top += FREE_UNIT)
            if (free_band(f, region, top, height, room, &column))
                return true;
    }
    return false;
}

/* Every line stands in the stretch it is as wide as, its indents counted: within its region, in no
 * block it meets and in the room a shape leaves; one that tells no stretch, over the region, and
 * over what stands there where no region from its own on leaves it any. */
static bool free_stretches(const free_flow *f, const litryn_paragraph_optimizer_view *v,
                           size_t *over)
{
    litryn_blocks_place near = {0};
    for (size_t p = 0, i = 0; p < v->paragraph_count; ++p)
    {
        const litryn_paragraph_optimizer_paragraph set =
            litryn_paragraph_optimizer_paragraph_at(v->result, p);
        for (size_t n = 0; n < set.line_count; ++n, ++i)
        {
            const litryn_paragraph_optimizer_line line =
                litryn_paragraph_optimizer_line_at(v->result, i);
            const litryn_paragraph_flow_line at = line.flow;
            if (at.region >= (v->bands ? v->region_count : f->region_count) || at.area ||
                (f->note_count && litryn_text_notes_of(&f->notes, p, &near)))
            {
                CHECK(!at.left && !at.right);
                continue;
            }
            const bool split = f->split && f->lanes[p];
            const litryn_layout_unit turned = f->tabled ? f->cell_measures[p] : 0;
            litryn_layout_unit whole = (v->bands ? v->regions : f->regions)[at.region].measure;
            /* A cell's lines have the narrowest region's measure in every region. */
            for (size_t k = 0; f->tabled && f->cells[p] && !f->across[p] && k < f->region_count;
                 ++k)
                whole = f->regions[k].measure < whole ? f->regions[k].measure : whole;
            whole = turned  ? turned + (f->indents ? f->indent[p] : 0)
                    : split ? f->lane_measures[p]
                            : whole;
            const bool part = at.left || at.right;
            const litryn_layout_unit right = part ? at.right : whole;
            const litryn_layout_unit bottom = at.block_start + at.above + at.below;
            litryn_layout_unit measure = right - at.left;
            if (f->indents)
                measure -= f->indent[p] + f->line_indents[2 * p + (n != 0)];
            if (f->dressed && n && n < f->cap_lines[p])
                measure -= f->cap_widths[p];
            CHECK(at.left >= 0 && at.left < right && right <= whole &&
                  (!part || right - at.left < whole) &&
                  line.selected.measure == (measure > 0 ? measure : 1));
            if (bottom == at.block_start)
                continue; /* A line of no extent meets nothing. */
            if (!part && !free_open(f, at.region, bottom - at.block_start))
            {
                ++*over;
                continue;
            }
            for (size_t k = 0; k < f->wrap_count; ++k)
            {
                const litryn_paragraph_wrap *w = &f->wraps[k];
                CHECK(w->region != at.region || bottom <= w->top ||
                      (!w->column &&
                       (at.block_start >= w->bottom || right <= w->left || at.left >= w->right)));
            }
            if (f->shapes && f->shaped[at.region])
            {
                litryn_layout_unit room[2 * LITRYN_PARAGRAPH_STRETCHES];
                size_t count;
                (void)free_room((void *)f, at.region, at.block_start, bottom - at.block_start, room,
                                &count);
                bool within = false;
                for (size_t k = 0; k < count; ++k)
                    within |= at.left >= room[2 * k] && right <= room[2 * k + 1];
                CHECK(within);
            }
        }
    }
    return true;
}

typedef struct free_place
{
    size_t region;
    litryn_layout_unit used;
} free_place;

static void free_space(const free_flow *f, free_place *at, litryn_layout_unit space)
{
    const litryn_layout_unit left =
        at->region < f->region_count ? f->regions[at->region].extent - at->used : INT64_MAX;
    at->used += space < left ? space : left;
}

static void free_full(const free_flow *f, free_place *at)
{
    if (at->region < f->region_count && at->used == f->regions[at->region].extent)
        *at = (free_place){.region = at->region + 1};
}

/* Where a text's next line is set from: its region and how far that is filled, and the row it goes
 * on in, of the stretches from `next` on, none for zero. */
typedef struct free_seat
{
    free_place at;
    litryn_layout_unit top, above, below;
    size_t next;
} free_seat;

/* The next line's place, `v` its extents, `least` wide with its indents: in its row's next
 * stretch that holds it, or in the first of those from the seat down, or in the next region. A
 * region's first line that none of it holds stands in the first one; one too high for the region
 * and all after it, at its top; and one that no region from there on leaves any, as if nothing
 * stood there. */
static litryn_paragraph_flow_line free_seated(const free_flow *f, free_seat *s,
                                              litryn_paragraph_vertical v, litryn_layout_unit least)
{
    const litryn_layout_unit height = v.above + v.below;
    litryn_layout_unit room[2 * LITRYN_PARAGRAPH_STRETCHES];
    bool column = false;
    const size_t row = s->next && v.above <= s->above && v.below <= s->below
                           ? free_band(f, s->at.region, s->top, s->above + s->below, room, &column)
                           : 0;
    for (size_t k = s->next; k < row; ++k)
        if (room[2 * k + 1] - room[2 * k] >= least)
        {
            s->next = k + 1 < row ? k + 1 : 0;
            return (litryn_paragraph_flow_line){.region = s->at.region,
                                                .block_start = s->top + s->above - v.above,
                                                .left = room[2 * k],
                                                .right = room[2 * k + 1]};
        }
    s->next = 0;
    for (; s->at.region < f->region_count; s->at = (free_place){.region = s->at.region + 1})
    {
        litryn_paragraph_region at = f->regions[s->at.region];
        if (!s->at.used && height > at.extent && !free_later(f, s->at.region, height))
            at.extent = height;
        if (height && s->at.used + height <= at.extent && !free_open(f, s->at.region, height))
        {
            s->at.used += height;
            return (litryn_paragraph_flow_line){.region = s->at.region,
                                                .block_start = s->at.used - height};
        }
        for (unsigned way = 0; way < (s->at.used ? 1 : 2); ++way)
        {
            const litryn_layout_unit needs = way                  ? INT64_MIN
                                             : least < at.measure ? least
                                                                  : at.measure;
            column = false;
            for (litryn_layout_unit top = s->at.used; !column && top + height <= at.extent;
                 top += FREE_UNIT - top % FREE_UNIT)
            {
                const size_t count = free_band(f, s->at.region, top, height, room, &column);
                for (size_t k = 0; k < count; ++k)
                {
                    if (room[2 * k + 1] - room[2 * k] < needs)
                        continue;
                    const bool whole = room[2 * k + 1] - room[2 * k] == at.measure;
                    s->at.used = top + height;
                    s->top = top;
                    s->above = v.above;
                    s->below = v.below;
                    s->next = k + 1 < count ? k + 1 : 0;
                    return (litryn_paragraph_flow_line){.region = s->at.region,
                                                        .block_start = top,
                                                        .left = whole ? 0 : room[2 * k],
                                                        .right = whole ? 0 : room[2 * k + 1]};
                }
            }
        }
    }
    s->at.used += height;
    return (litryn_paragraph_flow_line){.region = s->at.region, .block_start = s->at.used - height};
}

/* How wide the least line from byte `at` of a paragraph is: its word up to where it ends or, every
 * `every` letters of it (none for zero), a hyphen may part it, unless only one is left. */
static litryn_layout_unit free_least(const char *paragraph, size_t at, size_t every)
{
    size_t from = at;
    while (from && paragraph[from - 1] != ' ')
        --from;
    const size_t end = from + strcspn(paragraph + from, " \n");
    for (size_t k = from + every; every && k + 1 < end; k += every)
        if (k > at)
            return 10 * (litryn_layout_unit)(k - at) + 5;
    return 10 * (litryn_layout_unit)(end - at);
}

/* A paragraph of a few words, a hyphen parting them every so many letters (none for zero). */
typedef struct few_words
{
    const char *text;
    size_t every;
} few_words;

static litryn_result few_words_height(void *user, const litryn_line_compose_view *v, size_t line,
                                      litryn_paragraph_vertical *out)
{
    (void)user;
    (void)v;
    (void)line;
    *out = free_extents(1, 1, false);
    return LITRYN_OK;
}

static bool path_beside(const litryn_paragraph_optimizer_request *q, litryn_line_plan_line *lines,
                        size_t count, litryn_paragraph_flow_line *positions)
{
    const litryn_paragraph_flow *flow = q->flow;
    const few_words *words = flow->vertical_user;
    const litryn_u32 limit = q->scoring.hyphenate_limit;
    free_flow f = {.region_count = flow->region_count, .wrap_count = flow->wrap_count};
    CHECK(f.region_count <= FREE_REGIONS && f.wrap_count <= FREE_BLOCKS);
    memcpy(f.regions, flow->regions, f.region_count * sizeof(*f.regions));
    memcpy(f.wraps, flow->wraps, f.wrap_count * sizeof(*f.wraps));
    free_seat s = {{0}, 0, 0, 0, 0};
    size_t hyphens = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const litryn_layout_unit least = free_least(words->text, lines[i].logical_start,
                                                    limit && hyphens >= limit ? 0 : words->every);
        const litryn_paragraph_vertical v = free_extents(1, 1, false);
        const litryn_paragraph_flow_line at = free_seated(&f, &s, v, least);
        const size_t region = at.region < f.region_count ? at.region : f.region_count - 1;
        lines[i].measure = at.right ? at.right - at.left : f.regions[region].measure;
        if (positions)
        {
            positions[i] = at;
            positions[i].above = v.above;
            positions[i].below = v.below;
        }
        hyphens = lines[i].source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION ? hyphens + 1 : 0;
    }
    return true;
}

/* Beside a block or two a paragraph of a few words is broken as the best of every way to break it
 * is, each of whose lines stands where free_seated puts it (`--few-words FROM COUNT` others). */
static bool few_words_from(uint64_t first, uint64_t count, size_t *beside, size_t *passed)
{
    for (uint64_t seed = first; seed < first + count; ++seed)
    {
        uint64_t r = seed * 0x9e3779b97f4a7c15u + 1;
        few_words words = {.every = draw(&r, 4) ? 2 + draw(&r, 3) : 0};
        char text[64];
        size_t n = 0;
        size_t breaks = 0; /* exhaustive_from takes fewer than twelve. */
        for (size_t w = 0, most = 2 + draw(&r, 4); w < most; ++w)
        {
            const size_t letters = 1 + draw(&r, 12);
            const size_t more = 1 + (words.every ? (letters - 1) / words.every : 0);
            if (breaks + more > 11)
                break;
            breaks += more;
            if (w)
                text[n++] = ' ';
            memset(text + n, (int)('a' + w), letters);
            n += letters;
        }
        text[n] = 0;
        words.text = text;
        free_flow f = {.region_count = 1 + draw(&r, 2)};
        for (size_t i = 0; i < f.region_count; ++i)
        {
            f.regions[i].measure = i && draw(&r, 4) == 0 ? 80 : 100;
            f.regions[i].extent = (litryn_layout_unit)(6 + draw(&r, 8)) * FREE_UNIT;
        }
        for (size_t left = 1 + draw(&r, 2); left; --left)
        {
            const litryn_layout_unit top = (litryn_layout_unit)draw(&r, 6) * FREE_UNIT;
            const litryn_layout_unit from = 10 * (litryn_layout_unit)draw(&r, 8);
            const litryn_layout_unit high = (litryn_layout_unit)(1 + draw(&r, 6)) * FREE_UNIT;
            const size_t region = draw(&r, f.region_count);
            const litryn_layout_unit wide = 5 * (litryn_layout_unit)(1 + draw(&r, 6));
            free_add(&f, (litryn_paragraph_wrap){.region = region,
                                                 .top = top,
                                                 .bottom = top + high,
                                                 .left = from,
                                                 .right = from + wide});
        }
        free_clip(&f);
        const litryn_paragraph_flow flow = {.regions = f.regions,
                                            .region_count = f.region_count,
                                            .vertical = few_words_height,
                                            .vertical_user = &words,
                                            .wraps = f.wrap_count ? f.wraps : NULL,
                                            .wrap_count = f.wrap_count};
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        spacing p = {.stretch = 5 * (int64_t)draw(&r, 3)};
        p.shrink = 5 * (int64_t)draw(&r, 2);
        CHECK(prepare(&s, text, 0, &b, LITRYN_TYPESETTING_LTR));
        CHECK(discover(&s, provide_every, &words.every));
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 100);
        q.flow = &flow;
        q.scoring.hyphenate_limit = (litryn_u32)draw(&r, 3);
        q.start_aligned = draw(&r, 4) == 0;
        q.spacing_policy = q.start_aligned ? NULL : q.spacing_policy;
        litryn_paragraph_optimizer_report best;
        litryn_paragraph_optimizer_view v;
        CHECK(optimize(&q, &best, &v));
        CHECK(exhaustive(&s, &q, &v) && differential(&q, true, false, NULL));
        *beside += best.work.unfree_paragraphs;
        litryn_line_plan_line any = {0};
        litryn_paragraph_flow_line to = {0};
        CHECK(path_beside(&q, &any, 1, &to));
        *passed += to.block_start != 0 || to.left != 0;
        litryn_paragraph_optimizer_destroy(best.result);
        cleanup(&s);
    }
    return true;
}

static bool few_words_beside(void)
{
    size_t beside = 0;
    size_t passed = 0;
    /* In 3506 two ways to one line differ in the hyphens before it alone, and so in its place. */
    CHECK(few_words_from(3401, 240, &beside, &passed));
    printf("PASS a few words beside blocks, the best of every way to break them: %zu beside, %zu "
           "begun further on\n",
           beside, passed);
    CHECK(beside > 60 && passed > 20);
    return true;
}

/* Without keeps and notes, in text of one size, every line stands in the first place from the end
 * of the last one on that holds the least line that can begin with its first word, or in all the
 * width of its region. */
static bool free_places(const free_flow *f, const char *text, size_t every, size_t limit,
                        const litryn_paragraph_optimizer_view *v, size_t *gone_on)
{
    free_seat s = {{0}, 0, 0, 0, 0};
    for (size_t p = 0; p < v->paragraph_count; ++p, text = free_next(text))
    {
        const litryn_paragraph_optimizer_paragraph set =
            litryn_paragraph_optimizer_paragraph_at(v->result, p);
        size_t start = 0;
        size_t hyphens = 0; /* The lines in a row before this one that end in one. */
        s.next = 0;
        free_full(f, &s.at);
        if (s.at.used || s.at.region == f->region_count)
            free_space(f, &s.at, f->spaces[p].before);
        free_full(f, &s.at);
        for (size_t n = 0; n < set.line_count; ++n)
        {
            const litryn_paragraph_optimizer_line line =
                litryn_paragraph_optimizer_line_at(v->result, set.first_line + n);
            const litryn_paragraph_flow_line at = line.flow;
            start = n ? start : line.selected.logical_start;
            const litryn_layout_unit least = free_least(text, line.selected.logical_start - start,
                                                        limit && hyphens >= limit ? 0 : every);
            hyphens =
                line.selected.source == LITRYN_LINE_PLAN_AUTOMATIC_HYPHENATION ? hyphens + 1 : 0;
            const litryn_layout_unit indents =
                f->indents ? f->indent[p] + f->line_indents[2 * p + (n != 0)] : 0;
            const litryn_paragraph_vertical extents = {.above = at.above, .below = at.below};
            free_seat first = s;
            const litryn_paragraph_flow_line one = free_seated(f, &first, extents, 1);
            const litryn_paragraph_flow_line to = free_seated(f, &s, extents, least + indents);
            const bool same = at.region == to.region && at.block_start == to.block_start &&
                              at.left == to.left && at.right == to.right;
            if (!same)
                fprintf(stderr,
                        "paragraph %zu, line %zu stands in region %zu at %lld from %lld to %lld, "
                        "not %zu at %lld from %lld to %lld\n",
                        p, n, at.region, (long long)(at.block_start / FREE_UNIT),
                        (long long)at.left, (long long)at.right, to.region,
                        (long long)(to.block_start / FREE_UNIT), (long long)to.left,
                        (long long)to.right);
            CHECK(same);
            *gone_on +=
                one.region != to.region || one.block_start != to.block_start || one.left != to.left;
        }
        s.next = 0;
        free_space(f, &s.at, f->spaces[p].after);
    }
    return true;
}

/* The rule, without keeps: each paragraph, from where the one before it ended, stacks its lines as
 * a flow of one endless region of its measure breaks them, one that no region from there on holds
 * past its region's end; where they all stand free there they are its lines, at the measure of its
 * first region, then at that of its first line's; else some line of it stands beside a block, a
 * shape or in a region of another measure. */
static bool free_rule(const free_flow *f, const litryn_paragraph_optimizer_request *q,
                      const litryn_paragraph_optimizer_view *v, size_t *free_count,
                      size_t *beside_count)
{
    litryn_paragraph_optimizer_report endless[FREE_ROOMS];
    litryn_paragraph_optimizer_view views[FREE_ROOMS];
    for (size_t r = 0; r < f->region_count; ++r)
    {
        const litryn_paragraph_region region = {f->regions[r].measure, INT64_MAX / 4};
        litryn_paragraph_flow flow = *q->flow;
        flow.regions = &region;
        flow.region_count = 1;
        flow.wraps = NULL;
        flow.wrap_count = 0;
        flow.shaped = NULL;
        litryn_paragraph_optimizer_request alone = *q;
        alone.flow = &flow;
        CHECK(optimize(&alone, &endless[r], &views[r]));
    }
    free_place at = {0};
    for (size_t p = 0; p < v->paragraph_count; ++p)
    {
        const litryn_paragraph_optimizer_paragraph set =
            litryn_paragraph_optimizer_paragraph_at(v->result, p);
        free_full(f, &at);
        if (at.used || at.region == f->region_count)
            free_space(f, &at, f->spaces[p].before);
        free_full(f, &at);
        bool held = false;
        size_t r = at.region < f->region_count ? at.region : f->region_count - 1;
        for (unsigned k = 0; k < 2 && !held; ++k)
        {
            const litryn_paragraph_optimizer_paragraph alone =
                litryn_paragraph_optimizer_paragraph_at(views[r].result, p);
            free_place to = at;
            size_t opening = 0;
            held = true;
            for (size_t i = 0; i < alone.line_count; ++i)
            {
                const litryn_paragraph_optimizer_line line =
                    litryn_paragraph_optimizer_line_at(views[r].result, alone.first_line + i);
                const litryn_layout_unit height = line.flow.above + line.flow.below;
                while (to.region < f->region_count &&
                       height > f->regions[to.region].extent - to.used &&
                       (to.used || free_later(f, to.region, height)))
                    to = (free_place){.region = to.region + 1};
                opening = i ? opening : to.region;
                held = held && free_stands(f, to.region, to.used, height, f->regions[r].measure);
                to.used += height;
            }
            if (held)
            {
                CHECK(alone.line_count == set.line_count);
                for (size_t i = 0; i < set.line_count; ++i)
                {
                    const litryn_paragraph_optimizer_line x =
                        litryn_paragraph_optimizer_line_at(v->result, set.first_line + i);
                    const litryn_paragraph_optimizer_line y =
                        litryn_paragraph_optimizer_line_at(views[r].result, alone.first_line + i);
                    CHECK(x.selected.consumed_boundary == y.selected.consumed_boundary &&
                          x.selected.measure == y.selected.measure);
                }
                CHECK(!set.line_count ||
                      litryn_paragraph_optimizer_line_at(v->result, set.first_line).flow.region ==
                          opening);
            }
            const size_t next = opening < f->region_count ? opening : f->region_count - 1;
            if (f->regions[next].measure == f->regions[r].measure)
                break;
            r = next;
        }
        ++*(held ? free_count : beside_count);
        for (size_t i = 0; i < set.line_count; ++i)
        {
            const litryn_paragraph_flow_line line =
                litryn_paragraph_optimizer_line_at(v->result, set.first_line + i).flow;
            const litryn_layout_unit end = line.block_start + line.above + line.below;
            /* A line in its row's next stretch may end above the row's first one. */
            at = (free_place){line.region,
                              i && line.region == at.region && at.used > end ? at.used : end};
        }
        free_space(f, &at, f->spaces[p].after);
    }
    for (size_t r = 0; r < f->region_count; ++r)
        litryn_paragraph_optimizer_destroy(endless[r].result);
    return true;
}

typedef struct free_counts
{
    size_t free, beside, kept, retried, walked, walks, several, again, apart, sized, bodies;
    size_t parted, reached, dressed, tabled, gone_on;
    size_t balanced, stood; /* Walks to a last frame that balances, and those that hold it so. */
    size_t restacked;       /* Plans whose lines were placed alone in a flow with some across. */
    size_t gave, bare; /* Paragraphs that gave way, and parts of tables without repeated rows. */
    size_t over, left; /* Lines set over the blocks, and texts longer than their regions. */
} free_counts;

/* The stamp of a held result's composition, zero without one. */
static litryn_u64 free_stamp(const litryn_paragraph_optimizer_result *held)
{
    litryn_paragraph_optimizer_view v;
    litryn_line_compose_patch p;
    return held && litryn_paragraph_optimizer_get(held, &v) == LITRYN_OK &&
                   litryn_line_compose_patch_get(v.composition, &p) == LITRYN_OK
               ? p.stamp
               : 0;
}

/* How a step's text stood, for the next one: its paragraphs, and where their lines stand. */
typedef struct free_stood
{
    litryn_vector paragraphs; /* litryn_paragraph_optimizer_paragraph. */
    litryn_vector lines;      /* litryn_paragraph_flow_line. */
} free_stood;

static bool free_stood_init(free_stood *x)
{
    return litryn_vector_init(&x->paragraphs, litryn_allocator_system(),
                              sizeof(litryn_paragraph_optimizer_paragraph),
                              _Alignof(litryn_paragraph_optimizer_paragraph)) == LITRYN_OK &&
           litryn_vector_init(&x->lines, litryn_allocator_system(),
                              sizeof(litryn_paragraph_flow_line),
                              _Alignof(litryn_paragraph_flow_line)) == LITRYN_OK;
}

static void free_stood_destroy(free_stood *x)
{
    litryn_vector_destroy(&x->paragraphs);
    litryn_vector_destroy(&x->lines);
}

static bool free_stood_take(free_stood *x, const litryn_paragraph_optimizer_view *v)
{
    litryn_vector_clear(&x->paragraphs);
    litryn_vector_clear(&x->lines);
    for (size_t i = 0; i < v->paragraph_count; ++i)
    {
        const litryn_paragraph_optimizer_paragraph p =
            litryn_paragraph_optimizer_paragraph_at(v->result, i);
        CHECK(litryn_vector_append(&x->paragraphs, &p, 1) == LITRYN_OK);
    }
    for (size_t i = 0; i < v->line_count; ++i)
    {
        const litryn_paragraph_flow_line line =
            litryn_paragraph_optimizer_line_at(v->result, i).flow;
        CHECK(litryn_vector_append(&x->lines, &line, 1) == LITRYN_OK);
    }
    return true;
}

/* A walk tells what it left: each of the text's `count` paragraphs outside its stretches has the
 * floor and the lines it had, and they stand where they stood. The notes' areas tell where their
 * lines do. */
static bool free_left(const free_stood *was, const litryn_paragraph_optimizer_view *v, size_t count,
                      const litryn_paragraph_stretches *made)
{
    const litryn_paragraph_optimizer_paragraph *paragraphs = was->paragraphs.data;
    const litryn_paragraph_flow_line *lines = was->lines.data;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t last = litryn_edit_index_last(&made->paragraphs, i, NULL);
        if (last == SIZE_MAX)
            continue;
        const litryn_paragraph_optimizer_paragraph a = paragraphs[last];
        const litryn_paragraph_optimizer_paragraph z =
            litryn_paragraph_optimizer_paragraph_at(v->result, i);
        CHECK(a.line_count == z.line_count && a.start_region_floor == z.start_region_floor);
        for (size_t k = 0; k < a.line_count; ++k)
        {
            const litryn_paragraph_flow_line x = lines[a.first_line + k];
            const litryn_paragraph_flow_line y =
                litryn_paragraph_optimizer_line_at(v->result, z.first_line + k).flow;
            CHECK(x.region == y.region && x.block_start == y.block_start && x.above == y.above &&
                  x.below == y.below && x.lane == y.lane && x.area == y.area && x.left == y.left &&
                  x.right == y.right);
        }
    }
    return true;
}

/* The composition tells what it kept of the last step's and of the one its request reached for;
 * where the text, of `paragraphs`, was walked it makes no paragraph that stands. */
static bool free_told(const litryn_paragraph_optimizer_result *last,
                      const litryn_paragraph_optimizer_result *reached,
                      const litryn_paragraph_optimizer_report *report, const free_stood *stood,
                      const litryn_paragraph_optimizer_view *v, size_t paragraphs,
                      free_counts *counts)
{
    litryn_paragraph_optimizer_view was;
    litryn_line_compose_patch p;
    CHECK(litryn_line_compose_patch_get(v->composition, &p) == LITRYN_OK);
    CHECK(!p.from || p.from == free_stamp(last));
    CHECK(litryn_paragraph_optimizer_get(last, &was) == LITRYN_OK);
    const bool walked = report->splice == LITRYN_PARAGRAPH_SPLICE_TAKEN;
    CHECK(!walked || free_left(stood, v, paragraphs, &report->stretches));
    if (p.from)
    {
        CHECK(patch_tells(was.composition, v->composition, &p));
        counts->parted += p.made.paragraphs.count > 1;
    }
    else if (walked)
    {
        /* Nothing stands. */
        CHECK(litryn_edit_index_replaced(&report->stretches.paragraphs) == was.paragraph_count);
    }
    for (size_t k = 0; walked && k < p.made.paragraphs.count; ++k)
    {
        const litryn_edit_range *run = &p.made.paragraphs.range[k];
        const size_t from = run->start + p.made.paragraphs.moved[k];
        for (size_t i = from; i < from + run->length; ++i)
            CHECK(litryn_edit_index_last(&report->stretches.paragraphs, i, NULL) == SIZE_MAX);
    }
    const litryn_u64 stamp = free_stamp(reached);
    const litryn_line_compose_patch *from = litryn_line_compose_patch_from(v->composition, stamp);
    CHECK(!litryn_line_compose_patch_from(v->composition, 0) &&
          !litryn_line_compose_patch_from(v->composition, p.stamp));
    CHECK(reached != last || (from != NULL) == (p.from != 0));
    if (from)
    {
        CHECK(stamp && from->from == stamp &&
              litryn_paragraph_optimizer_get(reached, &was) == LITRYN_OK &&
              patch_tells(was.composition, v->composition, from));
        counts->reached += reached != last;
    }
    return true;
}

/* One to FREE_EDITS edits of the text, each of any paragraph, as changes of the text before them
 * all, whose paragraphs are returned. */
static size_t free_edits(uint64_t *r, char *text, size_t paragraphs, size_t letters, unsigned with,
                         litryn_vector *changed)
{
    for (size_t n = 1 + draw(r, FREE_EDITS); n && strlen(text) < FREE_TEXT - 700; --n)
    {
        litryn_edit_range one;
        paragraphs = free_edit(r, text, paragraphs, letters, with, &one);
        if (litryn_edit_ranges_follow(changed, &one, 1) != LITRYN_OK)
            return SIZE_MAX;
    }
    return paragraphs;
}

static void free_kinds_draw(uint64_t *r, free_flow *f)
{
    for (size_t i = 0; i < FREE_KINDS; ++i)
    {
        free_kind *k = &f->kinds[i];
        k->space.before = (litryn_layout_unit)draw(r, 3) * FREE_UNIT;
        k->space.before *= (litryn_layout_unit)draw(r, 12);
        k->space.after = (litryn_layout_unit)draw(r, 3) * FREE_UNIT;
        k->space.after *= (litryn_layout_unit)draw(r, 12);
        k->keep.minimum_before = (unsigned char)draw(r, 4);
        k->keep.minimum_after = (unsigned char)draw(r, 4);
        k->keep.with_next = (unsigned)(draw(r, 4) ? 0 : 1 + draw(r, 3));
        k->keep.together = draw(r, 6) == 0;
        k->indent = (litryn_layout_unit)draw(r, 2);
        k->indent *= (litryn_layout_unit)draw(r, 30);
        k->first = (litryn_layout_unit)draw(r, 20) - (k->indent < 10 ? k->indent : 10);
        k->line_oriented = draw(r, 2) != 0;
    }
}

/* A flow without blocks and shapes whose paragraphs have drop caps, told first lines and, where all
 * its regions are alike, lanes. */
static void free_dress(uint64_t *r, free_flow *f, bool alike)
{
    f->bare = f->dressed = true;
    f->keeps = true; /* A cap's lines are kept as orphans are. */
    f->shapes = false;
    f->wrap_count = 0;
    f->split = alike && draw(r, 2);
    for (size_t i = 0; i < FREE_KINDS; ++i)
    {
        free_kind *k = &f->kinds[i];
        const size_t what = draw(r, 5);
        if (what < 2)
        {
            k->cap = (litryn_paragraph_flow_cap){
                .lines = (unsigned char)(2 + draw(r, 3)), .pitch = 20 * FREE_UNIT, .end = 1};
            k->cap.width = 1 + (litryn_layout_unit)draw(r, 40);
            k->first = 0; /* Such a paragraph takes no first indent. */
        }
        k->first_words = what == 1 || what == 2 ? 1 + draw(r, 6) : 0;
        k->lanes = f->split && what == 3 ? 2 + (unsigned)draw(r, 2) : 0;
    }
}

/* One without blocks and shapes with tables, all but the first of its kinds their cells'. */
static void free_set_tables(uint64_t *r, free_flow *f)
{
    f->bare = f->tabled = true;
    f->keeps = true;
    f->shapes = false;
    f->wrap_count = 0;
    f->columns = 1 + draw(r, 3);
    f->rows = 2 + draw(r, 9);
    f->headers = draw(r, 3);
    f->footers = draw(r, 3);
    for (size_t i = 1; i < FREE_KINDS; ++i)
    {
        free_kind *k = &f->kinds[i];
        k->align = (unsigned char)(1 + draw(r, 3));
        k->goes_on = draw(r, 4) == 0;
        k->rows = draw(r, 4) ? 0 : 2 + (unsigned)draw(r, 2);
        /* As wide as its words in half of them, as deep as other cells in the others. */
        k->turned = !f->noted && draw(r, 5) == 0 ? 20 + (litryn_layout_unit)draw(r, 100) : 0;
        k->turned *= draw(r, 2) ? FREE_UNIT : 1;
        k->least = draw(r, 3) ? 0 : (litryn_layout_unit)draw(r, 70) * FREE_UNIT;
        for (size_t side = 0; side < 2; ++side)
            k->beside[side] = draw(r, 3) ? 0 : (litryn_layout_unit)draw(r, 20) * FREE_UNIT;
    }
}

/* What the first region of the flow's frame or page `n` starts
 * (litryn_paragraph_flow_region_start): where a hyphen may not end a column, a left or right page.
 */
static unsigned char free_opens(const free_flow *f, size_t n)
{
    return (unsigned char)(!f->turns ? 1 : n % 2 ? 11 : 7);
}

/* The columns of the frame that region `at` is in are as it is, and balance or do not. */
static void free_columns(free_flow *f, size_t at, bool balance)
{
    const size_t first = at - at % f->frame;
    for (size_t i = first; i < first + f->frame && i < FREE_ROOMS; ++i)
    {
        f->regions[i] = f->regions[at];
        f->starts[i] = i == first ? free_opens(f, first / f->frame) : 0;
        f->balance[i] = (unsigned char)(!balance ? 0 : i == first ? 3 : 1);
    }
}

/* Of a flow whose regions are frames' columns, one in three with paragraphs across them, every
 * frame then of as many: a table's all the same way. */
static void free_set_spans(uint64_t *r, free_flow *f)
{
    f->spanned = draw(r, 3) == 0;
    if (!f->spanned)
        return;
    const size_t frames = f->region_count / f->frame;
    f->region_count = (frames ? frames : 1) * f->frame;
    for (size_t i = 0; i < FREE_KINDS; ++i)
    {
        free_kind *k = &f->kinds[i];
        const free_kind *before = &f->kinds[i ? i - 1 : 0];
        const bool cell = f->tabled && i > 1;
        k->across = cell              ? before->across
                    : draw(r, 3) == 0 ? 2 + (unsigned)draw(r, f->frame - 1)
                                      : 0;
        k->right = cell ? before->right : k->across && draw(r, 2) && k->across < f->frame;
    }
}

/* One without blocks and shapes whose regions are the columns of frames, most of which balance. */
static void free_set_frames(uint64_t *r, uint64_t *across, free_flow *f)
{
    f->bare = true;
    f->shapes = false;
    f->wrap_count = 0;
    f->frame = 2 + draw(r, 2);
    free_set_spans(across, f);
    for (size_t i = 0; i < f->region_count; i += f->frame)
        free_columns(f, i, draw(r, 4) != 0);
}

/* A view's regions keep for notes what another's do. */
static bool free_areas(const litryn_paragraph_optimizer_view *x,
                       const litryn_paragraph_optimizer_view *y)
{
    return x->area_count == y->area_count && !x->areas == !y->areas &&
           (!x->areas || litryn_note_areas_equal(x->areas, y->areas));
}

/* Where every row of a view ended is where another's did. */
static bool free_rows(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *x,
                      const litryn_paragraph_optimizer_view *y)
{
    litryn_paragraph_line_reader a = {.result = x->result};
    litryn_paragraph_line_reader b = {.result = y->result};
    for (size_t pi = 0; pi < flow->cell_count; ++pi)
    {
        if (!(litryn_paragraph_flow_cell(flow, pi) & LITRYN_FLOW_ROW_CLOSES))
            continue;
        const litryn_paragraph_row_foot p = litryn_paragraph_row_read(&a, flow, pi);
        const litryn_paragraph_row_foot q = litryn_paragraph_row_read(&b, flow, pi);
        CHECK(p.region == q.region && p.used == q.used && p.repeated == q.repeated &&
              p.reserved == q.reserved);
    }
    return true;
}

/* The header rows of a table that stand again where it goes on in another region, and the footer
 * rows that do below a part of it, stand in one region themselves: they are painted from there. */
static bool free_repeats(const litryn_paragraph_flow *flow,
                         const litryn_paragraph_optimizer_view *v)
{
    litryn_paragraph_line_reader reader = {.result = v->result};
    litryn_paragraph_row_foot above = {0};
    bool parted[3] = {0}, again[3] = {0};
    for (size_t pi = 0, first = 0; pi < flow->cell_count; ++pi)
    {
        const unsigned char cell = litryn_paragraph_flow_cell(flow, pi);
        first = cell & LITRYN_FLOW_ROW_OPENS ? pi : first;
        if (!(cell & LITRYN_FLOW_ROW_CLOSES))
            continue;
        const litryn_paragraph_row_foot foot = litryn_paragraph_row_read(&reader, flow, pi);
        const unsigned char role = litryn_paragraph_flow_row_role(flow, pi);
        if (litryn_paragraph_flow_cell(flow, first) & LITRYN_FLOW_TABLE_OPENS)
            memset(parted, 0, sizeof(parted)), memset(again, 0, sizeof(again));
        else if (foot.region != above.region && foot.region < flow->region_count &&
                 role == litryn_paragraph_flow_row_role(flow, first - 1))
        {
            parted[role] = true;
            again[LITRYN_FLOW_ROW_HEADER] |=
                !role && !(litryn_paragraph_optimizer_paragraph_at(v->result, first).gave &
                           LITRYN_PARAGRAPH_GAVE_ROWS);
        }
        again[LITRYN_FLOW_ROW_FOOTER] |= foot.repeated != 0;
        above = foot;
        CHECK(!(cell & LITRYN_FLOW_TABLE_CLOSES) ||
              (!(parted[1] && again[1]) && !(parted[2] && again[2])));
    }
    return true;
}

/* The lowest end of each region's lines, its drop caps, each of the lines it asks as deep as its
 * pitch below its paragraph's last, and its rows, with the footer rows that stand again there or
 * would, had the table a region to go on in. */
static void free_feet(const litryn_paragraph_flow *flow, const litryn_paragraph_optimizer_view *v,
                      litryn_layout_unit *feet)
{
    const size_t regions = area_regions(flow, v);
    line_feet(flow, v, feet);
    for (size_t p = 0; p < v->paragraph_count; ++p)
    {
        const litryn_paragraph_flow_cap cap = litryn_paragraph_flow_cap_at(flow, p);
        const litryn_paragraph_optimizer_paragraph set =
            litryn_paragraph_optimizer_paragraph_at(v->result, p);
        if (cap.lines <= set.line_count)
            continue;
        const litryn_paragraph_flow_line last =
            litryn_paragraph_optimizer_line_at(v->result, set.first_line + set.line_count - 1).flow;
        const litryn_layout_unit end = last.block_start + last.above + last.below +
                                       (litryn_layout_unit)(cap.lines - set.line_count) * cap.pitch;
        if (last.region < regions && end > feet[last.region])
            feet[last.region] = end;
    }
    litryn_paragraph_line_reader reader = {.result = v->result};
    for (size_t pi = 0; pi < flow->cell_count; ++pi)
    {
        if (!(litryn_paragraph_flow_cell(flow, pi) & LITRYN_FLOW_ROW_CLOSES))
            continue;
        const litryn_paragraph_row_foot row = litryn_paragraph_row_read(&reader, flow, pi);
        const bool cut =
            pi + 1 < flow->cell_count && litryn_optimizer_row_parts(flow, pi + 1, false) &&
            litryn_paragraph_optimizer_line_at(
                v->result, litryn_paragraph_optimizer_paragraph_at(v->result, pi + 1).first_line)
                    .flow.region >= regions;
        const litryn_layout_unit foot = row.used + (cut ? row.reserved : row.repeated);
        if (row.region < regions && foot > feet[row.region])
            feet[row.region] = foot;
    }
}

/* The ways a step's flow is built, each with a store of its own from the third on. */
enum
{
    FREE_WAYS = 6,
    FREE_KEPT = 2, /* The first with a store. */
    FREE_WALKED = 4
};

static const char *const free_way_names[FREE_WAYS] = {
    "interactive", "complete", "kept", "verified", "walked", "walked and verified"};

/* The request for a step's flow in one of them, with the plans of `store`. */
static litryn_paragraph_optimizer_request free_way(litryn_paragraph_optimizer_request q,
                                                   unsigned way, litryn_paragraph_reuse *store,
                                                   const litryn_typesetting_report *shaped,
                                                   litryn_u64 reach)
{
    static const unsigned char identity[] = {11};
    if (way >= FREE_KEPT)
    {
        q.reuse = store;
        q.reuse_identity = identity;
        q.reuse_identity_length = sizeof(identity);
        q.reuse_verify = way % 2;
        q.shaped = shaped;
        q.reuse_reach = reach;
        q.local_edit = way >= FREE_WALKED;
    }
    return q;
}

/* The same paragraphs gave way in both, and the reader finds them all, those of `made` counted. */
static bool free_gave(const litryn_paragraph_optimizer_view *made,
                      const litryn_paragraph_optimizer_view *expected, size_t *ways, size_t *rows)
{
    size_t next = litryn_paragraph_gave_next(made->result, 0);
    for (size_t i = 0; i < made->paragraph_count; ++i)
    {
        const unsigned gave = litryn_paragraph_optimizer_paragraph_at(made->result, i).gave;
        if (gave != litryn_paragraph_optimizer_paragraph_at(expected->result, i).gave ||
            (gave != 0) != (next == i))
            return false;
        *ways += (gave & (LITRYN_PARAGRAPH_GAVE_WAY | LITRYN_PARAGRAPH_GAVE_ROOM)) != 0;
        *rows += (gave & LITRYN_PARAGRAPH_GAVE_ROWS) != 0;
        next = gave ? litryn_paragraph_gave_next(made->result, i + 1) : next;
    }
    return next == made->paragraph_count;
}

/* The region of the flow that its region `region` is, or is again where the last frame, or without
 * frames the last region, goes on. */
static size_t free_region_on(const free_flow *f, size_t region)
{
    if (region < f->region_count)
        return region;
    const size_t columns = f->frame ? f->frame : 1;
    const size_t last = f->region_count - 1;
    const size_t at = last - last % columns + region % columns;
    return at < last ? at : last; /* The last frame may want columns, which are all alike. */
}

/* free_room there. */
static litryn_result free_room_on(void *user, size_t region, litryn_layout_unit top,
                                  litryn_layout_unit height,
                                  litryn_layout_unit out[2 * LITRYN_PARAGRAPH_STRETCHES],
                                  size_t *count)
{
    return free_room(user, free_region_on(user, region), top, height, out, count);
}

/* Where the last region goes on as often as the text can have lines, a stretch an eighth of its
 * width at the least, none is left out. */
static bool free_all_set(const free_flow *f, const litryn_paragraph_optimizer_request *q,
                         const litryn_paragraph_optimizer_view *v)
{
    const size_t columns = f->frame ? f->frame : 1;
    const size_t count = f->region_count + 16 * columns * (v->line_count + 1);
    litryn_paragraph_region *regions = malloc(count * sizeof(*regions));
    litryn_u64 *shaped = malloc(count * sizeof(*shaped));
    unsigned char *starts = malloc(2 * count);
    litryn_paragraph_wrap *wraps = malloc((f->wrap_count + 1) * count * sizeof(*wraps));
    CHECK(regions && shaped && starts && wraps);
    unsigned char *balance = starts + count;
    size_t blocks = f->wrap_count;
    memcpy(wraps, f->wraps, blocks * sizeof(*wraps));
    for (size_t r = 0; r < count; ++r)
    {
        const size_t at = free_region_on(f, r);
        regions[r] = f->regions[at];
        shaped[r] = f->shaped[at];
        starts[r] = r % columns ? 0 : free_opens(f, r / columns);
        balance[r] = (unsigned char)(!f->balance[at] ? 0 : r % columns ? 1 : 3);
        for (size_t i = 0; r != at && i < f->wrap_count; ++i)
            if (f->wraps[i].region == at)
            {
                wraps[blocks] = f->wraps[i];
                wraps[blocks++].region = r;
            }
    }
    litryn_paragraph_flow flow = *q->flow;
    flow.regions = regions;
    flow.region_count = count;
    flow.shaped = f->shapes ? shaped : NULL;
    flow.room = f->shapes ? free_room_on : NULL;
    flow.region_starts = q->flow->region_starts ? starts : NULL;
    flow.balance = q->flow->balance ? balance : NULL;
    flow.wraps = blocks ? wraps : NULL;
    flow.wrap_count = blocks;
    litryn_paragraph_optimizer_request on = *q;
    on.flow = &flow;
    litryn_paragraph_optimizer_report report;
    litryn_paragraph_optimizer_view all;
    CHECK(optimize(&on, &report, &all));
    size_t placed = 0;
    while (placed < all.line_count &&
           litryn_paragraph_optimizer_line_at(all.result, placed).flow.region < count)
        ++placed;
    const bool set = placed == all.line_count;
    if (!set)
        fprintf(stderr, "  line %zu of %zu is left out of %zu regions, the text's own %zu\n",
                placed, all.line_count, count, f->region_count);
    litryn_paragraph_optimizer_destroy(report.result);
    free(wraps);
    free(starts);
    free(shaped);
    free(regions);
    return set;
}

/* Of two layouts of a step, the first line that is another: what each has for it. */
static void free_tell(const litryn_paragraph_optimizer_view *made,
                      const litryn_paragraph_optimizer_view *expected)
{
    const litryn_paragraph_optimizer_view *const views[2] = {made, expected};
    size_t p = 0; /* The paragraph whose lines are read, and its own first. */
    for (size_t i = 0; i < made->line_count && i < expected->line_count; ++i)
    {
        litryn_paragraph_optimizer_line l[2];
        for (size_t k = 0; k < 2; ++k)
            l[k] = litryn_paragraph_optimizer_line_at(views[k]->result, i);
        while (p + 1 < made->paragraph_count &&
               litryn_paragraph_optimizer_paragraph_at(made->result, p + 1).first_line <= i)
            ++p;
        if (l[0].flow.region == l[1].flow.region &&
            l[0].flow.block_start == l[1].flow.block_start &&
            l[0].selected.consumed_boundary == l[1].selected.consumed_boundary &&
            l[0].selected.measure == l[1].selected.measure)
            continue;
        for (size_t k = 0; k < 2; ++k)
            fprintf(stderr, "  paragraph %zu, line %zu %s: text %zu to %zu of %lld, r%zu at %lld\n",
                    p, i, k ? "for" : "is", l[k].selected.logical_start,
                    l[k].selected.consumed_boundary, (long long)l[k].selected.measure,
                    l[k].flow.region, (long long)l[k].flow.block_start);
        return;
    }
    fprintf(stderr, "  %zu lines for %zu\n", made->line_count, expected->line_count);
}

static bool free_flow_edits(uint64_t seed, free_counts *counts)
{
    uint64_t r = (seed + 1) * 0x9e3779b97f4a7c15u;
    spacing p = {0};
    p.stretch = (int64_t)draw(&r, 3) * 8;
    p.shrink = (int64_t)draw(&r, 3) * 5;
    size_t every = draw(&r, 2) ? 3 + draw(&r, 2) : 0;
    free_flow f = {0};
    f.region_count = 1 + draw(&r, seed < FREE_WIDE ? FREE_REGIONS : FREE_ROOMS);
    f.keeps = draw(&r, 3) == 0;
    f.indents = draw(&r, 3) == 0;
    f.composers = draw(&r, 4) == 0;
    f.shapes = draw(&r, 3) == 0;
    f.certified = draw(&r, 2) != 0;
    f.noted = seed % 4 == 3;
    f.note_measure = 60 + 40 * (litryn_layout_unit)(seed / 4 % 5);
    uint64_t own = (seed + 1) * 0xbf58476d1ce4e5b9u; /* What is drawn for the bodies. */
    if (f.noted)
    {
        f.body.keep.minimum_before = (unsigned char)draw(&own, 3);
        f.body.keep.minimum_after = (unsigned char)draw(&own, 3);
        f.body.keep.together = draw(&own, 4) == 0;
    }
    f.sized = f.certified && seed / 4 % 2;
    const unsigned with = (f.certified ? 0u : (unsigned)FREE_TALL) |
                          (f.noted ? (unsigned)FREE_NOTED : 0u) |
                          (f.sized ? (unsigned)FREE_SIZED : 0u);
    const bool alike = draw(&r, 2) != 0;
    for (size_t i = 0; i < f.region_count; ++i)
    {
        free_region(&r, &f, i, alike || draw(&r, 2));
        f.shaped[i] = f.shapes ? draw(&r, 4) : 0;
        f.shaped[i] += f.shaped[i] ? 4 * (1 + i) : 0;
    }
    free_kinds_draw(&r, &f);
    for (size_t n = draw(&r, FREE_BLOCKS); n; --n)
        free_add(&f, free_block(&r, &f));
    free_clip(&f);
    uint64_t more = (seed + 1) * 0x94d049bb133111ebu; /* What is drawn for a dressed flow. */
    const size_t bare = draw(&more, 3);
    if (!bare || (bare == 1 && draw(&more, 4) == 0))
        free_dress(&more, &f, alike);
    if (bare == 1)
        free_set_tables(&more, &f);
    /* Of lines in a row, how many may end in an automatic hyphen. */
    const unsigned limit = draw(&more, 3) ? 0 : 1 + (unsigned)draw(&more, 2);
    uint64_t turns = (seed + 1) * 0xa0761d6478bd642fu; /* What is drawn for hyphens' columns. */
    f.turns = draw(&turns, 8) == 0;
    const unsigned char turning = (unsigned char)(1 + draw(&turns, 2));
    for (size_t i = 0; i < FREE_KINDS; ++i)
        f.kinds[i].turns = draw(&turns, 4) ? turning : (unsigned char)draw(&turns, 3);
    for (size_t i = 0; i < FREE_ROOMS; ++i)
        f.starts[i] = free_opens(&f, i);
    uint64_t frames = (seed + 1) * 0xd6e8feb86659fd93u; /* What is drawn for frames of columns. */
    if (draw(&frames, 4) == 0)
    {
        uint64_t across = (seed + 1) * 0x880355f21e6d1965u;
        free_set_frames(&frames, &across, &f);
    }
    char text[FREE_TEXT];
    size_t n = 0;
    size_t paragraphs = 0;
    for (size_t i = 0, most = 1 + draw(&r, draw(&r, 2) ? 6 : FREE_PARAGRAPHS - 4);
         i < most && n < FREE_TEXT - 700; ++i, ++paragraphs)
    {
        n += (size_t)snprintf(text + n, 4, "%s%c", i ? "\n\n" : "",
                              (int)('A' + draw(&r, FREE_KINDS)));
        n += free_words(&r, text + n, draw(&r, 16), with);
    }
    char whole[FREE_WHOLE];
    size_t all = free_whole(&f, text, paragraphs, whole);
    free_tables(&f, whole, all);
    /* In half of the runs every step's results stay, to be read against the later ones'. */
    const bool stay = seed % 2;
    litryn_paragraph_optimizer_result *made[FREE_STEPS][FREE_WAYS] = {{NULL}};
    litryn_paragraph_reuse *reuse[FREE_WAYS] = {NULL};
    for (unsigned way = FREE_KEPT; way < FREE_WAYS; ++way)
        CHECK(litryn_paragraph_reuse_create(litryn_allocator_system(), &reuse[way]) == LITRYN_OK);
    litryn_typesetting_result *shaping = NULL;
    litryn_vector changed; /* What a step changes of the text. */
    CHECK(litryn_vector_init(&changed, litryn_allocator_system(), sizeof(litryn_edit_range),
                             _Alignof(litryn_edit_range)) == LITRYN_OK);
    free_stood stood;
    CHECK(free_stood_init(&stood));
    for (size_t e = 0; e < FREE_STEPS; ++e)
    {
        changed.length = 0;
        size_t what = e ? draw(&r, 6) : 6;
        const size_t text_was = paragraphs;
        if (what < 2)
        {
            paragraphs = free_edits(&r, text, paragraphs, FREE_KINDS, with, &changed);
            CHECK(paragraphs != SIZE_MAX);
            /* The flow now and then with it. */
            what = draw(&r, 3) ? 6 : 2 + draw(&r, 4);
        }
        const size_t bodies_from = changed.length;
        if (f.noted && e)
        {
            /* A note's own words now and then, and one told of that is as it was. */
            if (draw(&own, 2))
            {
                const size_t note = draw(&own, FREE_NOTES);
                f.more[note] = draw(&own, 7);
            }
            char last[FREE_WHOLE];
            memcpy(last, whole, sizeof(last));
            const size_t before = all;
            all = free_whole(&f, text, paragraphs, whole);
            CHECK(free_bodies(last, text_was, before, whole, paragraphs, all,
                              draw(&own, 3) ? SIZE_MAX : draw(&own, FREE_NOTES), &changed));
        }
        else
            all = free_whole(&f, text, paragraphs, whole);
        const bool bodies = changed.length > bodies_from;
        free_cell tables[FREE_ALL];
        memcpy(tables, f.table, sizeof(tables));
        free_tables(&f, whole, all);
        CHECK(!e || free_table_changes(tables, &f, all, &changed));
        const litryn_layout_unit columns = f.regions[0].measure;
        counts->several += changed.length > 1;
        switch (what)
        {
            case 2:
            case 3:
                /* A block moved a little, or anywhere. */
                if (f.wrap_count)
                {
                    const size_t at = draw(&r, f.wrap_count);
                    litryn_paragraph_wrap w = f.wraps[at];
                    free_take(&f, at);
                    if (draw(&r, 4))
                    {
                        const litryn_layout_unit down =
                            ((litryn_layout_unit)draw(&r, 21) - 10) * FREE_UNIT;
                        w.top += down;
                        w.bottom += down;
                    }
                    else
                        w = free_block(&r, &f);
                    free_add(&f, w);
                }
                break;
            case 4:
                if (f.wrap_count && (f.wrap_count == FREE_BLOCKS || draw(&r, 2)))
                    free_take(&f, draw(&r, f.wrap_count));
                else if (!f.bare)
                    free_add(&f, free_block(&r, &f));
                break;
            case 5:
            {
                const bool wide = !f.split && alike && draw(&r, 4);
                const size_t at = draw(&r, f.region_count);
                if (f.split)
                    f.regions[at].extent = (litryn_layout_unit)(20 + draw(&r, 260)) * FREE_UNIT;
                else
                    free_region(&r, &f, at, wide);
                free_clip(&f);
                if (f.frame)
                    free_columns(&f, at, draw(&frames, 4) != 0);
                break;
            }
            default:
                break;
        }
        CHECK(!e || (free_across_changes(&f, whole, all, columns, &changed) &&
                     free_turns_change(&turns, &f, whole, all, &changed)));
        setup s = {0};
        backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
        const litryn_edit_source source = {.stamp = e + 1,
                                           .from = e,
                                           .ranges = changed.data,
                                           .count = changed.length,
                                           .change = fixture_change};
        CHECK(create(&s.f, whole, 0) && resolve(&s.f, &s.typography));
        CHECK(finish_shaping(&s, &b, LITRYN_TYPESETTING_AUTO, source, shaping));
        shaping = NULL;
        CHECK(s.tv.paragraph_count == all);
        CHECK(free_marks(&f, text, &s.tv, paragraphs));
        CHECK(discover(&s, provide_every, &every));
        free_paragraphs(&f, whole, &s.tv, all);
        const litryn_paragraph_flow flow = free_request(&f, all);
        litryn_paragraph_optimizer_request q = request(&s, &b, &p, 140);
        q.flow = &flow;
        q.scoring.hyphenate_limit = limit;
        free_turns(&f, whole, all, &q);
        litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                  .spacing_intrinsic_user = &p,
                                                  .discretionary_intrinsic = certify_bounded,
                                                  .discretionary_intrinsic_user = &b};
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&q, &cold, &expected));
        counts->retried += cold.work.unfree_paragraphs;
        counts->sized += f.sized;
        bool good = f.keeps || f.note_count || f.frame || f.turns ||
                    free_rule(&f, &q, &expected, &counts->free, &counts->beside);
        good = good && (f.keeps || f.note_count || f.sized || f.frame || f.turns ||
                        free_places(&f, whole, every, limit, &expected, &counts->gone_on));
        if (f.note_count)
        {
            litryn_layout_unit feet[FREE_BANDS];
            CHECK(area_regions(&flow, &expected) <= FREE_BANDS);
            free_feet(&flow, &expected, feet);
            good = areas_below(&flow, &expected, feet, false);
        }
        good = good && free_stretches(&f, &expected, &counts->over);
        /* What is left over goes on where the regions do. */
        const size_t end = expected.line_count;
        if (good && end &&
            litryn_paragraph_optimizer_line_at(expected.result, end - 1).flow.region >=
                f.region_count)
        {
            ++counts->left;
            good = free_all_set(&f, &q, &expected);
        }
        /* The last pass of a paragraph whose overflow no path avoids is searched in the window of
         * lines (PARAGRAPH_OPTIMIZATION "Window of lines"), in the reference in full: a kept plan
         * is then the interactive build's. */
        const bool overflows = expected.totals->overflow != 0;
        litryn_paragraph_optimizer_report reports[FREE_WAYS] = {{0}};
        for (unsigned way = 0; way < FREE_WAYS; ++way)
        {
            const litryn_paragraph_optimizer_request w = free_way(
                q, way, reuse[way], &s.shaped, free_stamp(made[e ? (e - 1) / 4 * 4 : 0][way]));
            o.complete_traversal = way == 1;
            litryn_paragraph_optimizer_view v;
            const litryn_result status = litryn_paragraph_optimizer_build_interactive(
                litryn_allocator_system(), &w, &o, &reports[way]);
            bool same = status == LITRYN_OK && reports[way].result &&
                        litryn_paragraph_optimizer_get(reports[way].result, &v) == LITRYN_OK &&
                        totals_match(&v);
            if (same && !way && overflows)
                expected = v;
            size_t other[2] = {0};
            counts->again += way ? 0 : reports[way].interactive.looked_again;
            counts->apart += way ? 0 : reports[way].interactive.kept_apart;
            same = same && ((way == 1 && overflows) ||
                            (v.line_count == expected.line_count &&
                             value_fingerprint(&v) == value_fingerprint(&expected) &&
                             same_placement(&v, &expected) && free_areas(&v, &expected) &&
                             free_rows(&flow, &v, &expected) && (way || free_repeats(&flow, &v)) &&
                             free_gave(&v, &expected, way ? &other[0] : &counts->gave,
                                       way ? &other[1] : &counts->bare)));
            if (same && stay && way >= FREE_KEPT && e)
                same = free_told(made[e - 1][way], made[(e - 1) / 4 * 4][way], &reports[way],
                                 &stood, &v, paragraphs, counts);
            counts->kept += way == FREE_KEPT ? reports[way].reuse_hits : 0;
            counts->restacked += way == FREE_KEPT && f.spanned ? reports[way].reuse_restacked : 0;
            if (way == FREE_WALKED && e)
            {
                ++counts->walks;
                counts->walked += reports[way].splice == LITRYN_PARAGRAPH_SPLICE_TAKEN;
                counts->dressed +=
                    f.dressed && reports[way].splice == LITRYN_PARAGRAPH_SPLICE_TAKEN;
                counts->tabled += f.tabled && reports[way].splice == LITRYN_PARAGRAPH_SPLICE_TAKEN;
                counts->bodies += bodies && reports[way].splice == LITRYN_PARAGRAPH_SPLICE_TAKEN;
                const bool balanced =
                    reports[way].splice == LITRYN_PARAGRAPH_SPLICE_TAKEN && v.balance.extent;
                counts->balanced += balanced;
                counts->stood += balanced && !reports[way].balance_trials;
            }
            if (!same)
            {
                fprintf(stderr,
                        "free and beside %llu, step %zu: %s differs (status %d, outcome %d)\n",
                        (unsigned long long)seed, e, free_way_names[way], (int)status,
                        (int)reports[way].outcome);
                if (status == LITRYN_OK && reports[way].result)
                    free_tell(&v, &expected);
            }
            good = good && same;
        }
        for (unsigned way = 0; way < FREE_WAYS; ++way)
        {
            if (stay)
                made[e][way] = reports[way].result;
            else
                litryn_paragraph_optimizer_destroy(reports[way].result);
        }
        good = good && (!stay || free_stood_take(&stood, &expected));
        litryn_paragraph_optimizer_destroy(cold.result);
        if (!good)
            fprintf(stderr, "free and beside %llu, step %zu fails\n", (unsigned long long)seed, e);
        CHECK(good);
        /* The next step's is patched from this one. */
        shaping = s.shaped.result;
        litryn_text_itemization_destroy(s.input.result);
        litryn_typography_destroy(s.typography);
        destroy(&s.f);
    }
    for (size_t e = 0; e < FREE_STEPS; ++e)
        for (unsigned way = 0; way < FREE_WAYS; ++way)
            litryn_paragraph_optimizer_destroy(made[e][way]);
    litryn_vector_destroy(&changed);
    free_stood_destroy(&stood);
    litryn_text_notes_destroy(&f.notes);
    litryn_typesetting_destroy(shaping);
    for (unsigned way = FREE_KEPT; way < FREE_WAYS; ++way)
        litryn_paragraph_reuse_destroy(reuse[way]);
    return true;
}

/* A short text as a step of a store's, shaped from the last step's. */
typedef struct free_step
{
    setup s;
    backend b;
    spacing p;
    size_t every;
    litryn_paragraph_optimizer_request q;
    litryn_paragraph_interactive_options with;
    /* How it is walked where it is not the first: taken. With NONE each paragraph is keyed. */
    litryn_paragraph_splice splice;
    bool fails; /* Every allocation of its build fails in turn. */
} free_step;

static free_step free_step_of(size_t every)
{
    return (free_step){.b = {.concat = true, .patch_advance = 10, .mark_advance = 5},
                       .every = every,
                       .splice = LITRYN_PARAGRAPH_SPLICE_TAKEN,
                       .fails = true};
}

/* Its text shaped, told of the edits from the last step's, and what is asked of it. */
static bool free_step_shape(free_step *t, size_t e, const litryn_edit_range *changed, size_t count,
                            litryn_typesetting_result *shaping)
{
    const litryn_edit_source source = {
        .stamp = e + 1, .from = e, .ranges = changed, .count = count, .change = fixture_change};
    CHECK(shape_text(&t->s, &t->b, LITRYN_TYPESETTING_AUTO, source, shaping));
    CHECK(discover(&t->s, provide_every, &t->every));
    t->q = request(&t->s, &t->b, &t->p, 140);
    t->with = (litryn_paragraph_interactive_options){.spacing_intrinsic = intrinsic,
                                                     .spacing_intrinsic_user = &t->p,
                                                     .discretionary_intrinsic = certify_bounded,
                                                     .discretionary_intrinsic_user = &t->b};
    return true;
}

/* A word may break after every `every` letters, zero for nowhere. The changes are told as edits of
 * the last step's text, and may name paragraphs that are as they were. */
static bool free_step_open(free_step *t, const char *text, size_t e, size_t every,
                           const litryn_edit_range *changed, size_t count,
                           litryn_typesetting_result *shaping)
{
    *t = free_step_of(every);
    CHECK(create(&t->s.f, text, 0) && resolve(&t->s.f, &t->s.typography) &&
          itemize(&t->s.f, t->s.typography, &t->s.input, &t->s.text));
    return free_step_shape(t, e, changed, count, shaping);
}

/* It is set with the plans of the store, which `memory` holds, walked where it is not the first.
 * An allocation that fails leaves the store as it was. */
static bool free_step_walk(free_step *t, test_allocator_state *memory,
                           litryn_paragraph_reuse *store, size_t e,
                           litryn_paragraph_optimizer_report *walked,
                           litryn_paragraph_optimizer_view *v)
{
    static const unsigned char identity[] = {11};
    t->q.reuse = store;
    t->q.reuse_identity = identity;
    t->q.reuse_identity_length = sizeof(identity);
    t->q.shaped = &t->s.shaped;
    t->q.local_edit = e && t->splice != LITRYN_PARAGRAPH_SPLICE_NONE;
    litryn_result status = LITRYN_ERROR_OUT_OF_MEMORY;
    for (size_t fail = t->fails ? 1 : SIZE_MAX; status != LITRYN_OK; ++fail)
    {
        const size_t live = memory->live_count;
        const size_t began = memory->attempts;
        memory->fail_on_attempt = t->fails ? began + fail : 0;
        *walked = (litryn_paragraph_optimizer_report){0};
        status = litryn_paragraph_optimizer_build_interactive(test_allocator_make(memory), &t->q,
                                                              &t->with, walked);
        memory->fail_on_attempt = 0;
        CHECK(status == (memory->attempts - began < fail ? LITRYN_OK : LITRYN_ERROR_OUT_OF_MEMORY));
        CHECK(status == LITRYN_OK || (!walked->result && memory->live_count == live));
        CHECK(!memory->metadata_error);
    }
    CHECK(walked->result && litryn_paragraph_optimizer_get(walked->result, v) == LITRYN_OK);
    CHECK(!e || walked->splice == t->splice);
    return true;
}

/* The shaping, which the next step's takes. */
static litryn_typesetting_result *free_step_close(free_step *t)
{
    litryn_text_itemization_destroy(t->s.input.result);
    litryn_typography_destroy(t->s.typography);
    destroy(&t->s.f);
    return t->s.shaped.result;
}

/* A paragraph kept whole is broken where the one above is kept with it and both fit in no region.
 * It is whole again when the one above, the only one changed, no longer goes with it, though it
 * starts where it did. */
static bool keep_released(void)
{
    static const char rest[] = "\n\nBaaaaa bbbbbb cccccc dddddd eeeeee ffffff gggggg hhhhhh iiiiii "
                               "jjjjjj\n\nC";
    free_flow f = {.region_count = 3, .keeps = true};
    for (size_t i = 0; i < f.region_count; ++i)
        f.regions[i] = (litryn_paragraph_region){140, 100 * FREE_UNIT};
    f.kinds[0].keep.with_next = 1;
    f.kinds[1].keep.together = true;
    test_allocator_state memory = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &store) == LITRYN_OK);
    litryn_typesetting_result *shaping = NULL;
    const litryn_edit_range changed = {0, 1, 1};
    for (size_t e = 0; e < 2; ++e)
    {
        char text[FREE_TEXT];
        (void)snprintf(text, sizeof(text), "%c%s", e ? 'C' : 'A', rest);
        free_step t;
        CHECK(free_step_open(&t, text, e, 0, &changed, e, shaping));
        free_paragraphs(&f, text, NULL, 3);
        const litryn_paragraph_flow flow = free_request(&f, 3);
        t.q.flow = &flow;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&t.q, &cold, &expected));
        litryn_paragraph_optimizer_report walked;
        litryn_paragraph_optimizer_view v;
        CHECK(free_step_walk(&t, &memory, store, e, &walked, &v));
        const litryn_paragraph_optimizer_paragraph second =
            litryn_paragraph_optimizer_paragraph_at(v.result, 1);
        const litryn_paragraph_flow_line first =
            litryn_paragraph_optimizer_line_at(v.result, second.first_line).flow;
        const litryn_paragraph_flow_line last =
            litryn_paragraph_optimizer_line_at(v.result, second.first_line + second.line_count - 1)
                .flow;
        CHECK(second.line_count == 5 && first.region == e && last.region == 1);
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected) &&
              same_placement(&v, &expected));
        litryn_paragraph_optimizer_destroy(walked.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        shaping = free_step_close(&t);
    }
    litryn_typesetting_destroy(shaping);
    litryn_paragraph_reuse_destroy(store);
    CHECK(!memory.live_count);
    printf("PASS a paragraph kept whole once the one above lets it go\n");
    return true;
}

/* The words of a footnote change, those of the text with them or not: its lines are as many and as
 * high, or one more, or two fewer. */
static bool note_edited(void)
{
    static const struct
    {
        const char *first, *second; /* The words in the text, and in the second note. */
        litryn_edit_range changed[2];
        size_t count, lines;
    } steps[] = {{"harbour", "nets gull crab", {{0}}, 0, 2},
                 {"harbour", "gull crab nets", {{4, 5, 1}}, 1, 2},
                 {"a gull", "crab nets gull", {{0, 1, 1}, {4, 5, 1}}, 2, 2},
                 {"a gull", "crab nets gull", {{4, 5, 1}}, 1, 2},
                 {"a gull", "crab nets gull seal", {{4, 5, 1}}, 1, 3},
                 {"harbour", "nets gull crab seal", {{0, 1, 1}, {4, 5, 1}}, 2, 3},
                 {"harbour", "nets", {{4, 5, 1}}, 1, 1}};

    free_flow f = {.region_count = 3, .noted = true, .note_measure = 100};
    for (size_t i = 0; i < f.region_count; ++i)
        f.regions[i] = (litryn_paragraph_region){140, 130 * FREE_UNIT};
    test_allocator_state memory = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &store) == LITRYN_OK);
    litryn_typesetting_result *shaping = NULL;
    for (size_t e = 0; e < sizeof(steps) / sizeof(*steps); ++e)
    {
        char text[FREE_TEXT];
        const size_t body = (size_t)snprintf(
            text, sizeof(text),
            "A %s nets\n\nB gulls Y1 of nets\n\nC nets Y2 of gulls nets of gulls", steps[e].first);
        (void)snprintf(text + body, sizeof(text) - body, "\n\nZ of gulls\n\nZ %s", steps[e].second);
        free_step t;
        CHECK(free_step_open(&t, text, e, 0, steps[e].changed, steps[e].count, shaping));
        CHECK(free_marks(&f, text, &t.s.tv, 3));
        free_paragraphs(&f, text, NULL, 5);
        const litryn_paragraph_flow flow = free_request(&f, 5);
        CHECK(flow.note_count == 2);
        t.q.flow = &flow;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&t.q, &cold, &expected));
        litryn_paragraph_optimizer_report walked;
        litryn_paragraph_optimizer_view v;
        CHECK(free_step_walk(&t, &memory, store, e, &walked, &v));
        CHECK(litryn_paragraph_optimizer_paragraph_at(v.result, 4).line_count == steps[e].lines);
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected) &&
              same_placement(&v, &expected));
        litryn_paragraph_optimizer_destroy(walked.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        shaping = free_step_close(&t);
    }
    litryn_text_notes_destroy(&f.notes);
    litryn_typesetting_destroy(shaping);
    litryn_paragraph_reuse_destroy(store);
    CHECK(!memory.live_count);
    printf("PASS a footnote's words edited\n");
    return true;
}

/* A long paragraph, the first edited, and a short one, in the one typography that `f` has, so that
 * shaping keeps the rows an edit leaves. */
static bool long_step_open(free_step *t, const fixture *f,
                           const litryn_typography_result *typography, const char *text,
                           size_t length, size_t e, litryn_typesetting_result *shaping)
{
    static const unsigned char rest[] = "nets harbour";
    static const litryn_edit_range changed = {0, 1, 1};
    const unsigned char *words = (const unsigned char *)text;
    litryn_typography_fragment style;
    litryn_text_flow_builder b = {.source = f->source};
    CHECK(litryn_typography_get_fragment(typography, 0, &style) == LITRYN_OK &&
          litryn_text_flow_init(&b, litryn_allocator_system(), typography) == LITRYN_OK &&
          litryn_text_flow_generated(&b, &style, words, length) == LITRYN_OK &&
          litryn_text_flow_boundary(&b) == LITRYN_OK &&
          litryn_text_flow_generated(&b, &style, rest, sizeof(rest) - 1) == LITRYN_OK &&
          litryn_text_flow_finish(&b) == LITRYN_OK &&
          litryn_text_itemization_seal(b.result) == LITRYN_OK);
    litryn_text_flow_release(&b);
    *t = free_step_of(0);
    t->s.input.result = b.result;
    CHECK(litryn_text_itemization_get(b.result, &t->s.text) == LITRYN_OK);
    return free_step_shape(t, e, &changed, e, shaping);
}

/* A long paragraph's words change their script, so that it has many runs. A letter in its middle
 * asks for the glyph scaling of the runs near it, as many in any length, and finds the lines of a
 * search that keeps nothing. */
static bool scaling_asked_near_an_edit(void)
{
    static const size_t lengths[] = {240, 960};
    static const char words[] = "nets harbour \u03b1\u03b2\u03b3 \u03b4\u03b5 ";
    static char text[960 * sizeof(words)];
    fixture f;
    litryn_typography_result *typography;
    CHECK(create(&f, "nets", 0) && resolve(&f, &typography));
    for (size_t k = 0; k < sizeof(lengths) / sizeof(*lengths); ++k)
    {
        size_t n = 0;
        for (size_t i = 0; i < lengths[k]; ++i, n += sizeof(words) - 1)
            memcpy(text + n, words, sizeof(words) - 1);
        litryn_paragraph_reuse *store = NULL;
        test_allocator_state memory = {0};
        CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &store) == LITRYN_OK);
        litryn_typesetting_result *shaping = NULL;
        for (size_t e = 0; e < 2; ++e)
        {
            text[lengths[k] / 2 * (sizeof(words) - 1)] = e ? 'p' : 'n';
            free_step t;
            CHECK(long_step_open(&t, &f, typography, text, n - 1, e, shaping));
            CHECK(t.s.tv.paragraph_count == 2 && t.s.tv.run_count == 2 * lengths[k] + 1);
            expansion_policy scales = {.stretch = 20000, .shrink = 20000};
            t.p = (spacing){.stretch = 20, .shrink = 5};
            t.fails = false;
            t.q.expansion_policy = expand_policy;
            t.q.expansion_user = &scales;
            t.with.expansion_intrinsic = expand_intrinsic;
            t.with.expansion_intrinsic_user = &scales;
            litryn_paragraph_optimizer_report cold;
            litryn_paragraph_optimizer_view expected;
            CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &t.q,
                                                               &t.with, &cold) == LITRYN_OK &&
                  cold.result &&
                  litryn_paragraph_optimizer_get(cold.result, &expected) == LITRYN_OK);
            CHECK(cold.interactive.expansion_intrinsic_calls == t.s.tv.run_count);
            litryn_paragraph_optimizer_report walked;
            litryn_paragraph_optimizer_view v;
            CHECK(free_step_walk(&t, &memory, store, e, &walked, &v));
            CHECK(value_fingerprint(&v) == value_fingerprint(&expected) &&
                  same_placement(&v, &expected));
            const size_t asked = walked.interactive.expansion_intrinsic_calls;
            printf("%zu runs, step %zu: glyph scaling asked of %zu\n", t.s.tv.run_count, e, asked);
            /* Four rows' runs at most. */
            CHECK(e ? asked && asked <= 210 : asked == t.s.tv.run_count);
            litryn_paragraph_optimizer_destroy(walked.result);
            litryn_paragraph_optimizer_destroy(cold.result);
            shaping = free_step_close(&t);
        }
        litryn_typesetting_destroy(shaping);
        litryn_paragraph_reuse_destroy(store);
        CHECK(!memory.live_count);
    }
    litryn_typography_destroy(typography);
    destroy(&f);
    puts("PASS the glyph scaling of a long paragraph's runs is asked for near an edit");
    return true;
}

/* A footnote's body is told of as an edit's, with a paragraph more above the text and with it gone
 * again: the other bodies are as they were measured, wherever they began then, and no plan of
 * theirs is looked for. */
static bool note_bodies_stay(void)
{
    static const struct
    {
        size_t above; /* Paragraphs before the rest of the text. */
        litryn_edit_range changed;
    } steps[] = {{0, {0}}, {1, {0, 0, 1}}, {1, {3, 4, 1}}, {0, {0, 1, 0}}, {0, {2, 3, 1}}};

    free_flow f = {.region_count = 3, .noted = true, .note_measure = 100};
    for (size_t i = 0; i < f.region_count; ++i)
        f.regions[i] = (litryn_paragraph_region){140, 200 * FREE_UNIT};
    test_allocator_state memory = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &store) == LITRYN_OK);
    litryn_typesetting_result *shaping = NULL;
    for (size_t e = 0; e < sizeof(steps) / sizeof(*steps); ++e)
    {
        char text[FREE_TEXT];
        (void)snprintf(text, sizeof(text), "%s%s", steps[e].above ? "A nets\n\n" : "",
                       "B gulls Y1 of nets\n\nC nets Y2 of gulls\n\nZ of gulls\n\nZ nets gull");
        const size_t paragraphs = steps[e].above + 2;
        free_step t;
        CHECK(free_step_open(&t, text, e, 0, &steps[e].changed, e != 0, shaping));
        CHECK(free_marks(&f, text, &t.s.tv, paragraphs));
        free_paragraphs(&f, text, NULL, paragraphs + 2);
        const litryn_paragraph_flow flow = free_request(&f, paragraphs + 2);
        CHECK(flow.note_count == 2);
        t.q.flow = &flow;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&t.q, &cold, &expected));
        litryn_paragraph_optimizer_report walked;
        litryn_paragraph_optimizer_view v;
        CHECK(free_step_walk(&t, &memory, store, e, &walked, &v));
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected) &&
              same_placement(&v, &expected));
        /* That body by itself, for its lines' heights, then every paragraph where it stands. */
        CHECK(e % 2 || walked.work.paragraphs == paragraphs + 2 + (e ? 1 : 2));
        litryn_paragraph_optimizer_destroy(walked.result);
        litryn_paragraph_optimizer_destroy(cold.result);
        shaping = free_step_close(&t);
    }
    litryn_text_notes_destroy(&f.notes);
    litryn_typesetting_destroy(shaping);
    litryn_paragraph_reuse_destroy(store);
    CHECK(!memory.live_count);
    printf("PASS footnotes' bodies stay as measured\n");
    return true;
}

/* Paragraphs again and in another order, their plans found and not walked to: the composition
 * tells of each earlier one it takes once, in the order they stood in, and of every other
 * paragraph as made. */
static bool paragraphs_again(void)
{
    static const char *const words[] = {"A gulls over the harbour", "B nets",
                                        "C crab and seal in the nets", "D seal of the harbour"};

    static const struct
    {
        const char *order;
        litryn_edit_range changed, made[2];
        size_t made_count;
    } steps[] = {{"ABCD", {0}, {{0}}, 0},
                 {"ABBCD", {2, 2, 1}, {{2, 2, 1}}, 1},
                 {"ACBBD", {1, 4, 3}, {{1, 3, 0}, {4, 4, 2}}, 2},
                 {"DCBBA", {0, 5, 5}, {{0, 4, 0}, {5, 5, 4}}, 2}};

    free_flow f = {.region_count = 2};
    for (size_t i = 0; i < f.region_count; ++i)
        f.regions[i] = (litryn_paragraph_region){140, 100 * FREE_UNIT};
    test_allocator_state memory = {0};
    litryn_paragraph_reuse *store = NULL;
    CHECK(litryn_paragraph_reuse_create(test_allocator_make(&memory), &store) == LITRYN_OK);
    litryn_typesetting_result *shaping = NULL;
    litryn_paragraph_optimizer_result *last = NULL;
    for (size_t e = 0; e < sizeof(steps) / sizeof(*steps); ++e)
    {
        char text[FREE_TEXT];
        const size_t count = strlen(steps[e].order);
        size_t n = 0;
        for (size_t i = 0; i < count; ++i)
            n += (size_t)snprintf(text + n, sizeof(text) - n, "%s%s", i ? "\n\n" : "",
                                  words[steps[e].order[i] - 'A']);
        free_step t;
        CHECK(free_step_open(&t, text, e, 0, &steps[e].changed, e != 0, shaping));
        free_paragraphs(&f, text, NULL, count);
        const litryn_paragraph_flow flow = free_request(&f, count);
        t.q.flow = &flow;
        t.splice = LITRYN_PARAGRAPH_SPLICE_NONE;
        litryn_paragraph_optimizer_report cold;
        litryn_paragraph_optimizer_view expected;
        CHECK(optimize(&t.q, &cold, &expected));
        litryn_paragraph_optimizer_report found;
        litryn_paragraph_optimizer_view v;
        CHECK(free_step_walk(&t, &memory, store, e, &found, &v));
        CHECK(value_fingerprint(&v) == value_fingerprint(&expected) &&
              same_placement(&v, &expected));
        litryn_line_compose_patch p;
        CHECK(litryn_line_compose_patch_get(v.composition, &p) == LITRYN_OK &&
              p.from == free_stamp(last) && p.made.paragraphs.count == steps[e].made_count);
        if (last)
        {
            litryn_paragraph_optimizer_view was;
            CHECK(litryn_paragraph_optimizer_get(last, &was) == LITRYN_OK &&
                  patch_tells(was.composition, v.composition, &p));
        }
        for (size_t k = 0; k < p.made.paragraphs.count; ++k)
        {
            const litryn_edit_range *run = &p.made.paragraphs.range[k];
            const litryn_edit_range *is = &steps[e].made[k];
            CHECK(run->start == is->start && run->end == is->end && run->length == is->length);
        }
        litryn_paragraph_optimizer_destroy(last);
        last = found.result;
        litryn_paragraph_optimizer_destroy(cold.result);
        shaping = free_step_close(&t);
    }
    litryn_paragraph_optimizer_destroy(last);
    litryn_typesetting_destroy(shaping);
    litryn_paragraph_reuse_destroy(store);
    CHECK(!memory.live_count);
    printf("PASS paragraphs again and in another order\n");
    return true;
}

/* What composing `text` takes, a paragraph of words of several sizes and some notes' marks, beside
 * an object down the upper half of each of its regions, `extent` steps high; whether a line
 * overflows. */
static bool sizes_beside(const char *text, litryn_layout_unit extent,
                         litryn_paragraph_optimizer_report *report, bool *overflow)
{
    free_flow f = {.region_count = FREE_REGIONS,
                   .wrap_count = 4,
                   .certified = true,
                   .noted = true,
                   .sized = true,
                   .note_measure = 140};
    for (size_t i = 0; i < FREE_REGIONS; ++i)
        f.regions[i] = (litryn_paragraph_region){140, extent * FREE_UNIT};
    for (size_t i = 0; i < f.wrap_count; ++i)
        f.wraps[i] = (litryn_paragraph_wrap){
            .region = i, .bottom = extent / 2 * FREE_UNIT, .left = 60, .right = 75};
    char whole[FREE_WHOLE];
    const size_t all = free_whole(&f, text, 1, whole);
    setup s = {0};
    backend b = {.concat = true, .patch_advance = 10, .mark_advance = 5};
    language l = {0};
    spacing p = {0};
    CHECK(prepare(&s, whole, 0, &b, LITRYN_TYPESETTING_LTR) && s.tv.paragraph_count == all);
    CHECK(hyphenate(&s, &l));
    CHECK(free_marks(&f, text, &s.tv, 1));
    free_paragraphs(&f, whole, &s.tv, all);
    const litryn_paragraph_flow flow = free_request(&f, all);
    litryn_paragraph_optimizer_request q = request(&s, &b, &p, 140);
    q.flow = &flow;
    const litryn_paragraph_interactive_options o = {.spacing_intrinsic = intrinsic,
                                                    .spacing_intrinsic_user = &p,
                                                    .discretionary_intrinsic = certify_bounded,
                                                    .discretionary_intrinsic_user = &b};
    litryn_paragraph_optimizer_view v;
    CHECK(litryn_paragraph_optimizer_build_interactive(litryn_allocator_system(), &q, &o, report) ==
              LITRYN_OK &&
          report->result && litryn_paragraph_optimizer_get(report->result, &v) == LITRYN_OK);
    *overflow = v.totals->overflow != 0;
    litryn_paragraph_optimizer_destroy(report->result);
    report->result = NULL;
    litryn_text_notes_destroy(&f.notes);
    cleanup(&s);
    return true;
}

/* Beside an object a search keeps paths apart by where they stand. Where every path overflows, a
 * word being wider than any room, and notes hide where a merged path stands (kept_apart), a relaxed
 * search's best path bounds them all the same; and of paths that differ in nothing but where in one
 * region they stand, as lines of thirteen sizes make them, a break holds a few. */
static bool placements_are_bounded(void)
{
    static const char *const words[] = {" nets", " \\format(font-size:2em){gulls}", " of",
                                        " harbour", " \\format(font-size:0.5em){a}"};
    char wide[FREE_TEXT] = "A";
    char sizes[FREE_TEXT] = "A";
    for (size_t i = 0, n = 1; i < 48; ++i)
        n += (size_t)snprintf(wide + n, 48, "%s%s",
                              i == 24 ? " harbourharbourharbour" : words[i % 5],
                              i % 12 == 4 ? "Y2" : "");
    for (size_t i = 0, n = 1; i < 96; ++i)
    {
        const size_t size = 10 + i * 7 % 13;
        n += (size_t)snprintf(sizes + n, 48, " \\format(font-size:%zu.%zuem){%s}%s", size / 10,
                              size % 10, i % 3 ? "ship" : "of", i % 24 == 4 ? "Y2" : "");
    }
    litryn_paragraph_optimizer_report r;
    bool overflow;
    CHECK(sizes_beside(wide, 180, &r, &overflow) && overflow && r.interactive.kept_apart == 1 &&
          r.interactive.bounded_paragraphs == 1);
    CHECK(r.work.edges < 100000); /* Without the bound 343,216. */
    CHECK(sizes_beside(sizes, 720, &r, &overflow) && r.interactive.placements_dropped);
    CHECK(r.work.edges < 400000); /* With every place kept 2,164,422. */
    printf("PASS placements beside an object bounded\n");
    return true;
}

static void free_counts_tell(const free_counts *c)
{
    printf("free and beside: %zu paragraphs free, %zu beside, %zu set again, %zu plans kept, "
           "%zu of %zu changes walked, %zu with a note's own; %zu in several places; %zu searches "
           "looked further, %zu kept paths apart; %zu texts of several sizes; %zu compositions "
           "kept lines in several gaps, %zu of one before the last; %zu walks in dressed "
           "flows, %zu in flows with tables; %zu lines past a place too narrow for them; %zu walks "
           "to a balanced frame, %zu that hold it; %zu plans restacked below text across columns; "
           "%zu paragraphs gave way, %zu parts of tables without their repeated rows, %zu lines "
           "over the blocks; %zu texts longer than their regions\n",
           c->free, c->beside, c->retried, c->kept, c->walked, c->walks, c->bodies, c->several,
           c->again, c->apart, c->sized, c->parted, c->reached, c->dressed, c->tabled, c->gone_on,
           c->balanced, c->stood, c->restacked, c->gave, c->bare, c->over, c->left);
}

/* The flows of `count` seeds from `from` on. */
static bool free_and_beside(uint64_t from, uint64_t count)
{
    free_counts counts = {0};
    for (uint64_t seed = from; seed < from + count; ++seed)
        CHECK(free_flow_edits(seed, &counts));
    free_counts_tell(&counts);
    printf("PASS free and beside\n");
    return true;
}

/* Flows that hold every kind of case between them, chosen for the faults planted in the composer
 * that they notice and the cases worked out by hand do not. */
static bool free_and_beside_every(void)
{
    static const uint64_t seeds[] = {7,   31,   44,   69,   75,   120,  204,  225,   231,  291, 300,
                                     370, 399,  405,  411,  448,  453,  478,  511,   524,  543, 638,
                                     825, 1610, 3199, 3839, 4577, 7382, 7741, 70475, 93368};
    free_counts c = {0};
    for (size_t i = 0; i < sizeof(seeds) / sizeof(*seeds); ++i)
        CHECK(free_flow_edits(seeds[i], &c));
    free_counts_tell(&c);
    CHECK(c.free && c.beside && c.kept && c.retried && c.walked && c.bodies && c.several &&
          c.again && c.apart && c.sized && c.parted && c.reached && c.dressed && c.tabled &&
          c.gone_on && c.balanced && c.stood && c.restacked && c.gave && c.bare && c.over &&
          c.left);
    printf("PASS free and beside, every kind of case\n");
    return true;
}
