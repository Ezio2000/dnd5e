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
static const char ORIGINS[] = {
#embed <srd521/origins.grim>
};
static const char FEATS[] = {
#embed <srd521/feats.grim>
};
static const char CLASSES_COMMON[] = {
#embed <srd521/classes_common.grim>
};
static const char CLASS_BARBARIAN[] = {
#embed <srd521/class_barbarian.grim>
};
static const char CLASS_BARD[] = {
#embed <srd521/class_bard.grim>
};
static const char CLASS_CLERIC[] = {
#embed <srd521/class_cleric.grim>
};
static const char CLASS_DRUID[] = {
#embed <srd521/class_druid.grim>
};
static const char CLASS_FIGHTER[] = {
#embed <srd521/class_fighter.grim>
};
static const char CLASS_MONK[] = {
#embed <srd521/class_monk.grim>
};
static const char CLASS_PALADIN[] = {
#embed <srd521/class_paladin.grim>
};
static const char CLASS_RANGER[] = {
#embed <srd521/class_ranger.grim>
};
static const char CLASS_ROGUE[] = {
#embed <srd521/class_rogue.grim>
};
static const char CLASS_SORCERER[] = {
#embed <srd521/class_sorcerer.grim>
};
static const char CLASS_WARLOCK[] = {
#embed <srd521/class_warlock.grim>
};
static const char CLASS_WIZARD[] = {
#embed <srd521/class_wizard.grim>
};
static const char SPELLS_A_C[] = {
#embed <srd521/spells_a_c.grim>
};
static const char SPELLS_D_F[] = {
#embed <srd521/spells_d_f.grim>
};
static const char SPELLS_G_L[] = {
#embed <srd521/spells_g_l.grim>
};
static const char SPELLS_M_R[] = {
#embed <srd521/spells_m_r.grim>
};
static const char SPELLS_S_Z[] = {
#embed <srd521/spells_s_z.grim>
};
static const char MONSTER_TRAITS[] = {
#embed <srd521/monster_traits.grim>
};
static const char MONSTERS_A_C[] = {
#embed <srd521/monsters_a_c.grim>
};
static const char MONSTERS_D_G[] = {
#embed <srd521/monsters_d_g.grim>
};
static const char MONSTERS_H_O[] = {
#embed <srd521/monsters_h_o.grim>
};
static const char MONSTERS_P_Z[] = {
#embed <srd521/monsters_p_z.grim>
};
static const char ANIMALS[] = {
#embed <srd521/animals.grim>
};
static const char MAGIC_COMMON[] = {
#embed <srd521/magic_common.grim>
};
static const char MAGIC_ITEMS_A_D[] = {
#embed <srd521/magic_items_a_d.grim>
};
static const char MAGIC_ITEMS_E_M[] = {
#embed <srd521/magic_items_e_m.grim>
};
static const char MAGIC_ITEMS_N_R[] = {
#embed <srd521/magic_items_n_r.grim>
};
static const char MAGIC_ITEMS_S_Z[] = {
#embed <srd521/magic_items_s_z.grim>
};
static const char TOOLBOX[] = {
#embed <srd521/toolbox.grim>
};

#define PACK(file, text) {"srd521/" file ".grim", text, sizeof text}
static const struct {
    const char *name;
    const char *text;
    usize len;
} PACKS[] = {
    PACK("core", CORE),
    PACK("equipment", EQUIPMENT),
    PACK("origins", ORIGINS),
    PACK("feats", FEATS),
    PACK("classes_common", CLASSES_COMMON),
    PACK("class_barbarian", CLASS_BARBARIAN),
    PACK("class_bard", CLASS_BARD),
    PACK("class_cleric", CLASS_CLERIC),
    PACK("class_druid", CLASS_DRUID),
    PACK("class_fighter", CLASS_FIGHTER),
    PACK("class_monk", CLASS_MONK),
    PACK("class_paladin", CLASS_PALADIN),
    PACK("class_ranger", CLASS_RANGER),
    PACK("class_rogue", CLASS_ROGUE),
    PACK("class_sorcerer", CLASS_SORCERER),
    PACK("class_warlock", CLASS_WARLOCK),
    PACK("class_wizard", CLASS_WIZARD),
    PACK("spells_a_c", SPELLS_A_C),
    PACK("spells_d_f", SPELLS_D_F),
    PACK("spells_g_l", SPELLS_G_L),
    PACK("spells_m_r", SPELLS_M_R),
    PACK("spells_s_z", SPELLS_S_Z),
    PACK("monster_traits", MONSTER_TRAITS),
    PACK("monsters_a_c", MONSTERS_A_C),
    PACK("monsters_d_g", MONSTERS_D_G),
    PACK("monsters_h_o", MONSTERS_H_O),
    PACK("monsters_p_z", MONSTERS_P_Z),
    PACK("animals", ANIMALS),
    PACK("magic_common", MAGIC_COMMON),
    PACK("magic_items_a_d", MAGIC_ITEMS_A_D),
    PACK("magic_items_e_m", MAGIC_ITEMS_E_M),
    PACK("magic_items_n_r", MAGIC_ITEMS_N_R),
    PACK("magic_items_s_z", MAGIC_ITEMS_S_Z),
    PACK("toolbox", TOOLBOX),
};
#undef PACK

dnd_status dnd_content_add_srd(dnd_content *c)
{
    for (u32 i = 0; i < countof(PACKS); i++)
        TRY(dnd_content_add(c, PACKS[i].name, PACKS[i].text, PACKS[i].len));
    return DND_OK;
}
