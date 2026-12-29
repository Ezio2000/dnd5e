// grimc — checks Grimoire content packs.
//
//   grimc file.grim ...          check packs on top of the bundled SRD
//   grimc --bg3_house file.grim ...   ... and of the bundled house rules
//   grimc --bare file.grim ...   check packs on their own
//   grimc --list KIND            list the definitions of a kind in the bundled SRD
#include <string.h>

#include "dnd5e/dnd5e.h"
#include "read_file.h"

int main(int argc, char **argv)
{
    static const char *const kinds[] = {"spell", "monster", "item", "effect", "action",
                                        "zone", "class", "subclass", "species", "background"};
    bool bare = false, bg3_house = false;
    const char *list = nullptr;
    char **texts = calloc((size_t)argc + 1, sizeof *texts);
    int n_texts = 0, exit_code = 0;
    dnd_content *c = nullptr;
    if (texts == nullptr || dnd_content_create(nullptr, &c) != DND_OK) {
        fprintf(stderr, "out of memory\n");
        return 2;
    }
    for (int i = 1; i < argc; i++)
        bare |= strcmp(argv[i], "--bare") == 0;
    for (int i = 1; i < argc; i++)
        bg3_house |= strcmp(argv[i], "--bg3_house") == 0;
    if (!bare && (dnd_content_add_srd(c) != DND_OK || (bg3_house && dnd_content_add_bg3_house(c) != DND_OK)))
        exit_code = 2;
    for (int i = 1; i < argc && exit_code == 0; i++) {
        if (strcmp(argv[i], "--bare") == 0 || strcmp(argv[i], "--bg3_house") == 0)
            continue;
        if (strcmp(argv[i], "--list") == 0 && i + 1 < argc) {
            list = argv[++i];
            continue;
        }
        size_t len = 0;
        char *text = read_file(argv[i], &len);
        if (text == nullptr) {
            fprintf(stderr, "%s: cannot read\n", argv[i]);
            exit_code = 2;
            break;
        }
        texts[n_texts++] = text;
        const dnd_status st = dnd_content_add(c, argv[i], text, len);
        if (st != DND_OK) {
            fprintf(stderr, "%s: %s\n", argv[i], dnd_status_name(st));
            exit_code = 2;
        }
    }
    if (exit_code == 0 && dnd_content_link(c) != DND_OK)
        exit_code = 1;
    for (uint32_t i = 0; i < dnd_content_diagnostic_count(c); i++) {
        const dnd_diagnostic d = dnd_content_diagnostic(c, i);
        fprintf(stderr, "%s:%u:%u: %s: %s\n", d.file, d.line, d.column, d.warning ? "warning" : "error",
                d.message);
    }
    if (list != nullptr) {
        for (uint32_t i = 0; i < dnd_content_count(c, list); i++) {
            const dnd_def d = dnd_content_at(c, list, i);
            printf("%s\t%s\n", dnd_def_id(c, d), dnd_def_name(c, d));
        }
    } else {
        for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++)
            printf("%s%s %u", k == 0 ? "" : ", ", kinds[k], dnd_content_count(c, kinds[k]));
        printf("\n");
    }
    dnd_content_destroy(c);
    for (int i = 0; i < n_texts; i++)
        free(texts[i]);
    free(texts);
    return exit_code;
}
