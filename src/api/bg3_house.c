// The house rules for a faster game that come with the library, embedded at compile time. They build on the SRD packs;
// see docs/bg3_house.md and NOTICE.md.
#include "base/base.h"

static const char RULES[] = {
#embed <bg3_house/rules.grim>
};
static const char SURFACES[] = {
#embed <bg3_house/surfaces.grim>
};
static const char OBJECTS[] = {
#embed <bg3_house/objects.grim>
};
static const char ACTIONS[] = {
#embed <bg3_house/actions.grim>
};
static const char WEAPONS[] = {
#embed <bg3_house/weapons.grim>
};
static const char SPELLS[] = {
#embed <bg3_house/spells.grim>
};

#define PACK(file, text) {"bg3_house/" file ".grim", text, sizeof text}
static const struct {
    const char *name;
    const char *text;
    usize len;
} PACKS[] = {
    PACK("rules", RULES),
    PACK("surfaces", SURFACES),
    PACK("objects", OBJECTS),
    PACK("actions", ACTIONS),
    PACK("weapons", WEAPONS),
    PACK("spells", SPELLS),
};
#undef PACK

dnd_status dnd_content_add_bg3_house(dnd_content *c)
{
    for (u32 i = 0; i < countof(PACKS); i++)
        TRY(dnd_content_add(c, PACKS[i].name, PACKS[i].text, PACKS[i].len));
    return DND_OK;
}
