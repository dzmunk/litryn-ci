#ifndef LITRYN_NEUTRAL_DELETION_FACTS_H
#define LITRYN_NEUTRAL_DELETION_FACTS_H

/* Cold test observation only. Enumerates old records, unlike the production indexed
 * admission. Never builds or publishes optimized syntax. Both witness TUs use it. */
typedef struct neutral_deletion_facts
{
    size_t raw_start, raw_length;
    unsigned int ending;
    bool proof, diagnostic_free;
} neutral_deletion_facts;

static neutral_deletion_facts observe_neutral(const litryn_syntax_tree *tree, size_t position)
{
    neutral_deletion_facts facts = {.diagnostic_free = tree->records.total[2] == 0};
    size_t offset = 0;
    for (size_t i = 0; i < tree->records.count; ++i)
    {
        const litryn_syntax_record *r = litryn_syntax_record_at(tree, i);
        if (r->type != LITRYN_SYNTAX_RECORD_NODE || !r->as.node.owns_bytes)
        {
            continue;
        }
        if (position >= offset && position - offset < r->as.node.length &&
            r->as.node.kind == LITRYN_SYNTAX_RAW_CONTENT)
        {
            facts.raw_start = offset;
            facts.raw_length = r->as.node.length;
            if (i >= 2 && r->as.node.depth == 2)
            {
                const litryn_syntax_record *cp = litryn_syntax_record_at(tree, i - 1);
                if (cp->type == LITRYN_SYNTAX_RECORD_CHECKPOINT)
                {
                    facts.proof = cp->as.checkpoint.neutral_raw;
                    facts.ending = cp->as.checkpoint.neutral_ending;
                }
            }
            return facts;
        }
        offset += r->as.node.length; /* Cold walk of a validated canonical store. */
    }
    return facts;
}

#endif
