// grimdoc — writes the reference of the content language as Markdown, straight from the tables the compiler uses.
//
//   grimdoc > docs/language-reference.md
#include "engine/session.h"
#include "lang/compile.h"

#include <stdio.h>
#include <string.h>

// What the word means; whatever is missing here explains itself.
typedef struct gloss {
    const char *word, *text;
} gloss;

static const gloss FIELD_NOTES[] = {
    {"self", "脚本为谁运行：行动者，或效果的承受者"}, {"source", "造成该效果或区域的生物"},
    {"it", "筛选条件正在检视的候选者"}, {"effect", "正在运行的效果实例"}, {"zone", "正在运行的区域"},
    {"item", "来源物品"}, {"thing", "借出该动作的物件"}, {"slot", "施法所用环阶；`expose` 时为给定的等级"},
    {"up", "升环数：所用环阶减法术本身环阶"}, {"tier", "戏法随角色等级提升的档次：1 至 4"}, {"dc", "豁免 DC"},
    {"spell_mod", "施法属性调整值"}, {"pb", "熟练加值"}, {"level", "角色等级"}, {"class_level", "该特性所属职业的等级"},
    {"round", "当前轮数"}, {"now", "战役开始以来的秒数"}, {"in_combat", "正在战斗"}, {"my_turn", "正是自己的回合"},
    {"in_lair", "所在地图是巢穴"}, {"actor", "执行动作或施法的生物"}, {"targets", "选定的目标"}, {"target", "其中第一个"},
    {"point", "选定的位置"}, {"cast_by", "被回应的法术由谁施放"}, {"cast_spell", "被回应的法术"},
    {"cast_slot", "被回应的法术的环阶"}, {"targets_only_me", "该法术只以自己为目标"},
    {"by_area", "被回应的法术或动作影响一片区域"},
    {"slot_expended", "消耗的法术位环阶；戏法与免费施放为 0"}, {"charges_spent", "消耗的充能"},
    {"spell_seconds", "法术持续的秒数"}, {"d20", "生效的那枚 d20"}, {"total", "骰值加上加值"}, {"target_number", "DC 或 AC"},
    {"vs_magic", "对抗任何魔法"}, {"vs_concentration", "为维持专注而做的豁免"}, {"relies_on_sight", "依赖视觉的检定"},
    {"relies_on_hearing", "依赖听觉的检定"},
    {"social", "对某生物做的魅力检定"}, {"task", "检定的目的，是 climb 之类的标签"}, {"weapon", "所用武器"},
    {"ammo", "射出的弹药"}, {"attack_number", "本回合已做的攻击次数"}, {"attack_die", "攻击时的 d20，掷伤害时也可读"},
    {"amount", "当前的伤害或治疗量"}, {"overkill", "超出 0 点生命值的伤害"}, {"who", "回合或区域事件所指的生物"},
    {"that", "正在施加或失去的效果"}, {"form", "正在考虑的数据卡"}, {"forced", "生物正被推动或拉动"},
    {"distance_fallen", "坠落的尺数"},
};

static const char *note_for(const gloss *list, u32 n, const char *word)
{
    for (u32 i = 0; i < n; i++)
        if (strcmp(list[i].word, word) == 0)
            return list[i].text;
    return "";
}

static const char *context_name(u32 cx)
{
    static const struct {
        u32 bit;
        const char *name;
    } names[] = {{CX_USE, "use"}, {CX_TEST, "d20 test"}, {CX_ATK, "attack"}, {CX_DMG, "damage"}, {CX_HEAL, "healing"},
                 {CX_WHO, "who"}, {CX_THAT, "that"}, {CX_MOVE, "movement"}, {CX_EFF, "effect"}, {CX_ZONE, "zone"},
                 {CX_IT, "filter"}, {CX_FORM, "form choice"}};
    static char text[160];
    text[0] = '\0';
    for (u32 i = 0; i < countof(names); i++)
        if (cx & names[i].bit) {
            if (text[0] != '\0')
                strcat(text, ", ");
            strcat(text, names[i].name);
        }
    return text;
}

static void functions(void)
{
    static const char *const titles[] = {"选择", "查询", "检定、伤害与治疗", "效果", "空间、区域与召唤", "法术", "其他"};
    printf("## 函数\n\n参数写作 `名称:类型`，`=` 后是默认值；调用时可以用 `名称: 值` 指定。\n");
    u32 table = UINT32_MAX;
    for (u32 id = builtin_next(UINT32_MAX); id != UINT32_MAX; id = builtin_next(id)) {
        const builtin *b = builtin_get(id);
        if (strncmp(b->doc, "internal", 8) == 0)
            continue;
        if (id / BUILTINS_PER_TABLE != table) {
            table = id / BUILTINS_PER_TABLE;
            printf("\n### %s\n\n| 函数 | 说明 |\n|---|---|\n", table < countof(titles) ? titles[table] : "");
        }
        const char *arrow = strstr(b->sig, "->");
        const u32 n = arrow != nullptr ? (u32)(arrow - b->sig) : (u32)strlen(b->sig);
        u32 end = n;
        while (end > 0 && b->sig[end - 1] == ' ')
            end--;
        printf("| `%s(%.*s)%s%s` | ", b->name, (int)end, b->sig, arrow != nullptr ? " " : "", arrow != nullptr ? arrow
               : "");
        for (const char *p = b->doc; *p != '\0'; p++)
            printf(*p == '|' ? "\\|" : "%c", *p);
        printf(b->cx != 0 ? "（需要上下文：%s） |\n" : "%s |\n", context_name(b->cx));
    }
}

int main(void)
{
    printf("# 内容语言参考\n\n"
           "由 `grimdoc` 根据编译器自己的词汇表生成，请勿手工修改。语法与教程见 "
           "[content-authoring.md](content-authoring.md)。\n\n");
    printf("## 事件\n\n`on 事件 [as 角色]` 中不写 `as` 时取第一个角色；`observer` 指在场的其他生物。\n\n"
           "| 事件 | 角色 | 可用的上下文 | 可作 `trigger` |\n|---|---|---|---|\n");
    static const struct {
        const char *name;
        u32 cx;
        const char *role[3];
    } events[] = {
#define X(n, s, c, a, b, d) {s, c, {a, b, d}},
        EVENT_LIST(X)
#undef X
    };
    for (u32 i = 0; i < countof(events); i++) {
        printf("| `%s` | ", events[i].name);
        for (u32 k = 0; k < 3; k++)
            if (events[i].role[k][0] != '\0')
                printf("%s`%s`", k > 0 ? " " : "", events[i].role[k]);
        printf(" | %s | %s |\n", context_name(events[i].cx), events[i].cx & CX_ANSWER ? "✓" : "");
    }

    printf("\n## 字段\n\n上下文为空的字段随处可用。\n\n| 字段 | 类型 | 上下文 | 说明 |\n|---|---|---|---|\n");
    static const struct {
        const char *name;
        vtype type;
        u32 cx;
    } fields[] = {
#define X(n, s, t, c, w) {s, t, c},
        FIELD_LIST(X)
#undef X
    };
    for (u32 i = 0; i < countof(fields); i++)
        printf("| `%s` | %s | %s | %s |\n", fields[i].name, vt_name(fields[i].type), context_name(fields[i].cx),
               note_for(FIELD_NOTES, countof(FIELD_NOTES), fields[i].name));

    printf("\n## 属性\n\n写作 `对象.属性`，例如 `target.hp`、`weapon.bonus`、`spell.level`。\n\n"
           "| 属于 | 属性 |\n|---|---|\n");
    static const struct {
        const char *name;
        vtype of, type;
    } props[] = {
#define X(n, s, r, t) {s, r, t},
        PROP_LIST(X)
#undef X
    };
    for (u32 i = 0; i < countof(props); i++) {
        if (i == 0 || props[i].of != props[i - 1].of)
            printf("%s| %s | ", i > 0 ? " |\n" : "", vt_name(props[i].of));
        else
            printf(", ");
        printf("`%s`: %s", props[i].name, vt_name(props[i].type));
    }
    printf(" |\n");

    printf("\n## 可修正的数值\n\n用于 `bonus`、`penalty`、`set`、`floor`、`cap`、`mult`、`advantage`、`disadvantage` 等。\n\n");
    static const char *const stats[] = {
#define X(n, s, k) s,
        STAT_LIST(X)
#undef X
    };
    for (u32 i = 0; i < countof(stats); i++)
        printf("%s`%s`", i > 0 ? " " : "", stats[i]);
    printf("\n\n## 标志\n\n用于 `flag x` 或 `flags [x y]`。\n\n");
    static const char *const flags[] = {
#define X(n, s) s,
        FLAG_LIST(X)
#undef X
    };
    for (u32 i = 0; i < countof(flags); i++)
        printf("%s`%s`", i > 0 ? " " : "", flags[i]);
    printf("\n\n## 武器属性\n\n");
    static const char *const wprops[] = {
#define X(n, s) s,
        WPROP_LIST(X)
#undef X
    };
    for (u32 i = 0; i < countof(wprops); i++)
        printf("%s`%s`", i > 0 ? " " : "", wprops[i]);
    printf("\n\n");
    functions();
    return 0;
}
