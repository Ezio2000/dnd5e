// Weather that rules a whole map: strong wind and heavy rain.
#include "engine/session.h"

static bool stormy(session *s, u32 map)
{
    const map_rec *m = map_info(&s->w, map);
    return m->strong_wind || m->heavy_rain;
}

bool in_heavy_rain(session *s, const ent *e)
{
    return e->pos.map != 0 && e->pos.map != MAP_ELSEWHERE && map_info(&s->w, e->pos.map)->heavy_rain;
}

bool flame_goes_out(session *s, const ent *e, def_id what)
{
    return e != nullptr && e->pos.map != 0 && e->pos.map != MAP_ELSEWHERE && stormy(s, e->pos.map) &&
           db_has_tag(s->db, what, str_find(&s->db->strings, SV("open_flame")));
}

// Wind and rain put out open flames, and wind disperses fog. Runs when the weather turns and when somebody arrives.
status weather_sweep(session *s, u32 map)
{
    if (map == 0 || map >= MAX_MAPS || !stormy(s, map))
        return DND_OK;
    const area_inst everywhere = {.shape = AREA_MAP, .origin.map = (u8)map};
    if (map_info(&s->w, map)->heavy_rain)
        TRY(expose_area(s, &everywhere, str_find(&s->db->strings, SV("water")), 0));
    if (map_info(&s->w, map)->strong_wind)
        TRY(expose_area(s, &everywhere, str_find(&s->db->strings, SV("wind")), 0));
    const str_id flame = str_find(&s->db->strings, SV("open_flame"));
    const str_id fog = map_info(&s->w, map)->strong_wind ? str_find(&s->db->strings, SV("wind_disperses")) : 0;
    FOR_ROWS(&s->w, TB_ITEM, item, i) {
        const ent *e = E(s, i->owner);
        if (i->lit && (e != nullptr ? e->pos.map : i->pos.map) == map && db_has_tag(s->db, i->def, flame))
            TRY(put_out(s, i->h.id));
    }
    FOR_ROWS(&s->w, TB_ZONE, zone, z)
        if (zone_area(s, z).origin.map == map &&
            (db_has_tag(s->db, z->def, flame) || (fog != 0 && db_has_tag(s->db, z->def, fog))))
            TRY(z->cast != 0 ? cast_end(s, z->cast) : zone_remove(s, z->h.id));
    FOR_ROWS(&s->w, TB_EFFECT, effect, f) {
        const ent *e = E(s, f->owner);
        if (e != nullptr && e->pos.map == map && db_has_tag(s->db, f->def, flame))
            TRY(eff_remove(s, f->h.id));
    }
    return DND_OK;
}

// "A flying creature in a strong wind must land at the end of its turn or fall."
status wind_brings_down(session *s, ent_id who)
{
    ent *e = E(s, who);
    if (e == nullptr || !e->flying || e->pos.map == 0 || e->pos.map == MAP_ELSEWHERE ||
        !map_info(&s->w, e->pos.map)->strong_wind)
        return DND_OK;
    e->flying = false;
    return settle(s, who);
}
