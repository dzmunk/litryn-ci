#ifndef LITRYN_TEST_PARAGRAPH_OPTIMIZER_SHARDS_H
#define LITRYN_TEST_PARAGRAPH_OPTIMIZER_SHARDS_H

/* Long oracle modes run as units, which ctest runs in shards (shard K of M takes every M-th unit
 * from the K-th, so the long ones spread), each its own process; shard 0 takes them all. With
 * taken set nothing runs: each selected unit is counted there, and shard_partition proves the M
 * shards together take every unit exactly once. */
typedef struct shard_selection
{
    size_t shard, shards;
    size_t *taken;
    size_t taken_count;
    size_t count; /* Units seen, selected or not. */
} shard_selection;

enum
{
    SHARD_UNITS_MAX = 128
};

static bool shard_selected(shard_selection *selection)
{
    const size_t index = selection->count++;
    if (selection->shard && index % selection->shards != selection->shard - 1)
        return false;
    if (selection->taken)
    {
        if (index < selection->taken_count)
            ++selection->taken[index];
        return false;
    }
    return true;
}

/* The M shards of a sharded mode together take each of its units exactly once. */
static bool shard_partition(size_t shards, size_t units, bool (*mode)(shard_selection *),
                            const char *name)
{
    size_t taken[SHARD_UNITS_MAX] = {0};
    CHECK(shards > 0 && units <= SHARD_UNITS_MAX);
    for (size_t k = 1; k <= shards; ++k)
    {
        shard_selection selection = {
            .shard = k, .shards = shards, .taken = taken, .taken_count = units};
        CHECK(mode(&selection));
    }
    for (size_t i = 0; i < units; ++i)
        CHECK(taken[i] == 1);
    printf("PASS %s shards: %zu shards take each of %zu units once\n", name, shards, units);
    return true;
}
#endif
