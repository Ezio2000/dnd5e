// Reads a whole file into memory; the caller frees the result.
#pragma once

#include <stdio.h>
#include <stdlib.h>

[[maybe_unused]] static char *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (f == nullptr)
        return nullptr;
    size_t cap = 1 << 16, n = 0;
    char *text = malloc(cap);
    while (text != nullptr) {
        n += fread(text + n, 1, cap - n, f);
        if (n < cap)
            break;
        char *more = realloc(text, cap *= 2);
        if (more == nullptr)
            free(text);
        text = more;
    }
    fclose(f);
    *len = n;
    return text;
}
