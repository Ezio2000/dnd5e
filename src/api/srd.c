// The SRD 5.2.1 content packs, embedded at compile time.
//
// This work includes material from the System Reference Document 5.2.1 ("SRD 5.2.1") by Wizards of
// the Coast LLC, available at https://www.dndbeyond.com/srd. The SRD 5.2.1 is licensed under the
// Creative Commons Attribution 4.0 International License, available at
// https://creativecommons.org/licenses/by/4.0/legalcode.
#include "base/base.h"

static const char CORE[] = {
#embed <srd521/core.grim>
};
static const char EQUIPMENT[] = {
#embed <srd521/equipment.grim>
};

static const struct {
    const char *name;
    const char *text;
    usize len;
} PACKS[] = {
    {"srd521/core.grim", CORE, sizeof CORE},
    {"srd521/equipment.grim", EQUIPMENT, sizeof EQUIPMENT},
};

dnd_status dnd_content_add_srd(dnd_content *c)
{
    for (u32 i = 0; i < countof(PACKS); i++)
        TRY(dnd_content_add(c, PACKS[i].name, PACKS[i].text, PACKS[i].len));
    return DND_OK;
}
