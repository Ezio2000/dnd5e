// Hosted platforms: the default allocator is the C library's.
#include <stdlib.h>

#include "dnd5e/dnd5e.h"

const dnd_allocator *dnd_platform_allocator(void);

static void *libc_realloc(void *, void *ptr, size_t, size_t new_size)
{
    if (new_size == 0) {
        free(ptr);
        return nullptr;
    }
    return realloc(ptr, new_size);
}

const dnd_allocator *dnd_platform_allocator(void)
{
    static const dnd_allocator a = {.realloc = libc_realloc};
    return &a;
}
