// dnd5e — drives a session over standard input and output: one JSON request per line in, one JSON
// response per line out. Any frontend that can start a process can use the engine this way.
//
//   dnd5e [--seed N] [--bg3_house] [--pack file.grim]... [--bare] [--load save.bin] [--echo]
//
// --bg3_house adds the bundled house rules, --bare leaves out all that is bundled.
#include <string.h>

#include "dnd5e/dnd5e.h"
#include "read_file.h"

static int fail(const char *what, const char *why)
{
    fprintf(stderr, "dnd5e: %s: %s\n", what, why);
    return 2;
}

static void print_diagnostics(const dnd_content *c)
{
    for (uint32_t i = 0; i < dnd_content_diagnostic_count(c); i++) {
        const dnd_diagnostic d = dnd_content_diagnostic(c, i);
        fprintf(stderr, "%s:%u:%u: %s: %s\n", d.file, d.line, d.column, d.warning ? "warning" : "error",
                d.message);
    }
}

// Reads one line of any length without its terminator; nullptr at the end of the input.
static char *read_line(FILE *in, char **buf, size_t *cap, size_t *len)
{
    *len = 0;
    for (;;) {
        if (*len + 2 > *cap) {
            char *more = realloc(*buf, *cap = *cap * 2 + 4096);
            if (more == nullptr)
                return nullptr;
            *buf = more;
        }
        const int ch = fgetc(in);
        if (ch == EOF && *len == 0)
            return nullptr;
        if (ch == EOF || ch == '\n')
            break;
        (*buf)[(*len)++] = (char)ch;
    }
    (*buf)[*len] = '\0';
    return *buf;
}

int main(int argc, char **argv)
{
    dnd_config cfg = {.seed = 1};
    bool bare = false, bg3_house = false, echo = false;
    const char *load = nullptr;
    char *texts[64] = {};
    int n_texts = 0, exit_code = 0;
    dnd_content *content = nullptr;
    dnd_session *session = nullptr;
    if (dnd_content_create(nullptr, &content) != DND_OK)
        return fail("content", "out of memory");
    for (int i = 1; i < argc; i++)
        bare |= strcmp(argv[i], "--bare") == 0;
    for (int i = 1; i < argc; i++)
        bg3_house |= strcmp(argv[i], "--bg3_house") == 0;
    if (!bare && (dnd_content_add_srd(content) != DND_OK ||
                  (bg3_house && dnd_content_add_bg3_house(content) != DND_OK)))
        exit_code = fail("srd", "cannot load the bundled content");
    for (int i = 1; i < argc && exit_code == 0; i++) {
        const char *next = i + 1 < argc ? argv[i + 1] : "";
        if (strcmp(argv[i], "--bare") == 0 || strcmp(argv[i], "--bg3_house") == 0) {
        } else if (strcmp(argv[i], "--echo") == 0) {
            echo = true;
        } else if (strcmp(argv[i], "--seed") == 0) {
            cfg.seed = strtoull(next, nullptr, 0);
            i++;
        } else if (strcmp(argv[i], "--load") == 0) {
            load = next;
            i++;
        } else if (strcmp(argv[i], "--pack") == 0 && n_texts < 64) {
            size_t len = 0;
            char *text = read_file(next, &len);
            i++;
            if (text == nullptr) {
                exit_code = fail(next, "cannot read");
                break;
            }
            texts[n_texts++] = text;
            const dnd_status st = dnd_content_add(content, next, text, len);
            if (st != DND_OK)
                exit_code = fail(next, dnd_status_name(st));
        } else {
            exit_code = fail(argv[i], "unknown option");
        }
    }
    if (exit_code == 0) {
        const dnd_status st = dnd_content_link(content);
        print_diagnostics(content);
        if (st != DND_OK)
            exit_code = fail("content", dnd_status_name(st));
    }
    if (exit_code == 0 && dnd_session_create(content, &cfg, &session) != DND_OK)
        exit_code = fail("session", "out of memory");
    if (exit_code == 0 && load != nullptr) {
        size_t len = 0;
        char *data = read_file(load, &len);
        const dnd_status st = data != nullptr ? dnd_load(session, data, len) : DND_E_NOT_FOUND;
        free(data);
        if (st != DND_OK)
            exit_code = fail(load, dnd_status_name(st));
    }
    char *line = nullptr;
    size_t cap = 0, len = 0;
    while (exit_code == 0 && read_line(stdin, &line, &cap, &len) != nullptr) {
        if (len == 0 || line[0] == '#')
            continue;
        if (echo)
            printf("> %s\n", line);
        printf("%s\n", dnd_call(session, line, len));
        fflush(stdout);
    }
    free(line);
    dnd_session_destroy(session);
    dnd_content_destroy(content);
    for (int i = 0; i < n_texts; i++)
        free(texts[i]);
    return exit_code;
}
