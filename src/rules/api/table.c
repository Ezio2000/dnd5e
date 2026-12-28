// All script functions; a function's id is its table times 1024 plus its position.
#include "rules/api/api.h"

extern const builtin_table API_CHOOSE, API_QUERY, API_TESTS, API_EFFECTS, API_SPACE, API_MAGIC, API_MISC;

static const builtin_table *const TABLES[] = {&API_CHOOSE, &API_QUERY, &API_TESTS, &API_EFFECTS,
                                              &API_SPACE, &API_MAGIC, &API_MISC};

const builtin *builtin_get(u32 id)
{
    const u32 t = id / BUILTINS_PER_TABLE, i = id % BUILTINS_PER_TABLE;
    return t < countof(TABLES) && i < TABLES[t]->n ? &TABLES[t]->at[i] : nullptr;
}

u32 builtin_next(u32 id) // first id when called with UINT32_MAX; UINT32_MAX after the last
{
    id = id == UINT32_MAX ? 0 : id + 1;
    while (id / BUILTINS_PER_TABLE < countof(TABLES)) {
        if (builtin_get(id) != nullptr)
            return id;
        id = (id / BUILTINS_PER_TABLE + 1) * BUILTINS_PER_TABLE;
    }
    return UINT32_MAX;
}
