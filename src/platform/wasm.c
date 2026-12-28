// WebAssembly without a C library: the mem* functions, a heap on linear memory, and a few entry points that
// spare JavaScript from laying out C structures. Everything else goes through dnd_call().
#include "base/json.h"

#ifndef __wasm__
#error "src/platform/wasm.c is for wasm32 targets"
#endif

constexpr usize PAGE = 65'536;
constexpr usize ALIGN = 16;

// --- memory functions ------------------------------------------------------------------------------------------------
// With bulk memory enabled the builtins become single instructions, not calls to these very functions.
void *memcpy(void *restrict dst, const void *restrict src, size_t n)
{
    __builtin_memcpy(dst, src, n);
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    __builtin_memmove(dst, src, n);
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    __builtin_memset(dst, c, n);
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const u8 *x = a, *y = b;
    for (usize i = 0; i < n; i++)
        if (x[i] != y[i])
            return x[i] < y[i] ? -1 : 1;
    return 0;
}

// --- heap ------------------------------------------------------------------------------------------------------------
// Size classes in steps of a quarter power of two, one free list each. Callers know the size of what they
// free, so blocks carry no headers. The block at the very top grows and shrinks in place.
extern u8 __heap_base; // set by the linker: end of the stack and of static data

typedef struct free_block {
    struct free_block *next;
} free_block;

static struct {
    usize top;
    free_block *bins[120];
} heap;

typedef struct size_class {
    u32 bin;
    usize bytes;
} size_class;

static size_class class_of(usize n)
{
    if (n <= 64)
        return (size_class){(u32)((n - 1) / 16), (n + 15) / 16 * 16};
    const u32 k = 31 - (u32)__builtin_clz((u32)(n - 1)); // 2^k < n <= 2^(k + 1)
    const u32 quarter = (u32)((n - 1) >> (k - 2));       // 4..7
    return (size_class){4 + (k - 6) * 4 + quarter - 4, (usize)(quarter + 1) << (k - 2)};
}

static bool reserve(usize end) // makes sure that memory reaches up to `end`
{
    const usize have = __builtin_wasm_memory_size(0) * PAGE;
    if (end <= have)
        return true;
    const usize least = (end - have + PAGE - 1) / PAGE, generous = have / 8 / PAGE;
    return __builtin_wasm_memory_grow(0, least > generous ? least : generous) != (usize)-1 ||
           __builtin_wasm_memory_grow(0, least) != (usize)-1;
}

static void *heap_new(usize n)
{
    if (n > (usize)INT32_MAX)
        return nullptr;
    const size_class c = class_of(n);
    if (heap.bins[c.bin] != nullptr) {
        free_block *b = heap.bins[c.bin];
        heap.bins[c.bin] = b->next;
        return b;
    }
    if (heap.top == 0)
        heap.top = ((usize)&__heap_base + ALIGN - 1) / ALIGN * ALIGN;
    if (c.bytes > (usize)-1 - heap.top - PAGE || !reserve(heap.top + c.bytes))
        return nullptr;
    void *p = (void *)heap.top;
    heap.top += c.bytes;
    return p;
}

static void heap_free(void *p, usize n)
{
    const size_class c = class_of(n);
    if ((usize)p + c.bytes == heap.top) {
        heap.top = (usize)p;
        return;
    }
    free_block *b = p;
    b->next = heap.bins[c.bin];
    heap.bins[c.bin] = b;
}

static void *heap_realloc(void *, void *p, size_t old_size, size_t new_size)
{
    if (p == nullptr || old_size == 0)
        return new_size > 0 ? heap_new(new_size) : nullptr;
    if (new_size == 0) {
        heap_free(p, old_size);
        return nullptr;
    }
    const size_class was = class_of(old_size), now = class_of(new_size);
    if (new_size <= (usize)INT32_MAX && was.bin == now.bin)
        return p;
    if ((usize)p + was.bytes == heap.top && new_size <= (usize)INT32_MAX && reserve((usize)p + now.bytes)) {
        heap.top = (usize)p + now.bytes;
        return p;
    }
    void *q = heap_new(new_size);
    if (q == nullptr)
        return nullptr;
    memcpy(q, p, old_size < new_size ? old_size : new_size);
    heap_free(p, old_size);
    return q;
}

const dnd_allocator *dnd_platform_allocator(void);
const dnd_allocator *dnd_platform_allocator(void)
{
    static const dnd_allocator a = {.realloc = heap_realloc};
    return &a;
}

// --- entry points for JavaScript -------------------------------------------------------------------------------------
#define EXPORT(name) __attribute__((export_name(name)))

// Calls the JavaScript function registered under `id`; arguments and result are 64-bit integers.
__attribute__((import_module("dnd5e"), import_name("host_call")))
extern dnd_status host_call(u32 id, const i64 *args, u32 count, i64 *result);

static dnd_status call_host(void *user, const int64_t *args, uint32_t count, int64_t *result)
{
    return host_call((u32)(usize)user, args, count, result);
}

EXPORT("alloc") void *js_alloc(usize n) { return n > 0 ? heap_new(n) : nullptr; }
EXPORT("free") void js_free(void *p, usize n)
{
    if (p != nullptr && n > 0)
        heap_free(p, n);
}

EXPORT("content_create") dnd_content *js_content_create(void)
{
    dnd_content *c = nullptr;
    return dnd_content_create(nullptr, &c) == DND_OK ? c : nullptr;
}

EXPORT("content_add_function")
dnd_status js_content_add_function(dnd_content *c, const char *name, const char *signature, u32 id)
{
    return dnd_content_add_function(c, name, signature, call_host, (void *)(usize)id);
}

// The diagnostics as JSON text, or as text for people. Valid until the next call.
EXPORT("content_diagnostics") const char *js_content_diagnostics(const dnd_content *c)
{
    static jw w;
    w.alloc = dnd_platform_allocator();
    w.len = 0;
    w.comma = false;
    jw_open(&w, '[');
    for (u32 i = 0; i < dnd_content_diagnostic_count(c); i++) {
        const dnd_diagnostic d = dnd_content_diagnostic(c, i);
        jw_open(&w, '{');
        JW_STR(&w, "file", d.file);
        JW_INT(&w, "line", d.line);
        JW_INT(&w, "column", d.column);
        JW_BOOL(&w, "warning", d.warning);
        JW_STR(&w, "message", d.message);
        jw_close(&w, '}');
    }
    jw_close(&w, ']');
    jw_raw(&w, "", 1); // the terminating NUL
    return w.oom ? "[]" : w.out;
}

EXPORT("session_create") dnd_session *js_session_create(const dnd_content *c, i64 seed)
{
    const dnd_config cfg = {.seed = (u64)seed};
    dnd_session *s = nullptr;
    return dnd_session_create(c, &cfg, &s) == DND_OK ? s : nullptr;
}
