/* Navigation sampled from the loaded map's collision. Node 0 is unused. */
enum {
    BOT_NAV_SIDE = 64, BOT_NAV_STANDARD_SIDE = 43, BOT_NAV_LAYERS = 4,
    BOT_NAV_CAPACITY = 3300, BOT_NAV_LINKS = 16, BOT_NAV_PICKUPS = 96,
};

typedef struct {
    BotVector point;
    WORD links[BOT_NAV_LINKS];
    unsigned link_count;
    BOOL interest;
} BotNavNode;

typedef struct {
    const char *name;
    float origin_x, origin_z, ceiling, floor, spacing;
    BotVector encounter;
} BotNavLayout;

static const BotNavLayout bot_nav_layouts[] = {
    [BOT_MAP_DIVIDED] = {"Divided", -111, -12, 12, -8, 3, {-16, 3.7f, 76, 1}},
    [BOT_MAP_ASSAULT] = {"Assault", -88, -37, 22, -7, 2.5f, {-40, 0.6f, -20, 1}},
    [BOT_MAP_INTERVENTION] = {"Intervention", -75, -65, 12, -14, 2.75f, {-23.67f, -3.96f, -35.31f, 1}},
    [BOT_MAP_REDEMPTION] = {"Redemption", -100, -45, -67, -84, 2.75f, {-46.78f, -75.86f, 3.6f, 1}},
    [BOT_MAP_TEAM_PRISONERS] = {"Prisoners", -30, -30, 6, -26, 3, {33, -22, 33, 1}},
    [BOT_MAP_TEAM_OPPRESSION] = {"Oppression", -63, -63, 6, -26, 3, {0, -3, 0, 1}},
    [BOT_MAP_TEAM_DECEPTION] = {"Deception", -69, -63, 40, 17, 3, {-7.5f, 30, 0, 1}},
    [BOT_MAP_TEAM_BALLISTIC] = {"Ballistic", -105, -57, -67, -84, 3, {-39, -76, 4, 1}},
};

static BOOL bot_nav_supported(BotMap map) {
    return bot_nav_layouts[map].name != NULL;
}

static BotNavNode bot_nav_nodes[BOT_NAV_CAPACITY];
static WORD bot_nav_grid[BOT_NAV_SIDE][BOT_NAV_SIDE][BOT_NAV_LAYERS];
static unsigned bot_nav_count;
static BotVector bot_nav_encounter_area;

enum { BOT_PICKUP_HEALTH, BOT_PICKUP_GRENADE };

typedef struct {
    unsigned char *object;
    BotVector point;
    WORD node;
    DWORD kind;
} BotNavPickup;

typedef void (__attribute__((thiscall)) *BotCollectPickup)(void *, void *, DWORD);
typedef DWORD (__attribute__((thiscall)) *BotMagazineCapacity)(const void *);

static BotNavPickup bot_nav_pickups[BOT_NAV_PICKUPS];
static unsigned bot_nav_pickup_count;
static const float bot_shotgun_max_range = 14.0f;
static const float bot_rocket_min_range = 13.0f;

static DWORD bot_weapon_kind(const unsigned char *weapon) {
    if (!weapon) return 0;
    switch (bot_word(weapon, 0)) {
        case 0x0067f5a4: return 0x6b; /* Autogun */
        case 0x0067f96c: return 0x69; /* Imperial Lasgun */
        case 0x006804bc: return 0x6c; /* Shotgun */
        case 0x0067f794: return 0x6d; /* Imperial Bolter */
        case 0x006802dc: return 0x71; /* Rocket Launcher */
        case 0x00680694: return 0x6a; /* Imperial Sniper Rifle */
        case 0x00681014: return 0x67; /* Tau Rail Rifle */
        case 0x00680c44: return 0x66; /* Pulse Carbine */
        case 0x00680e3c: return 0x65; /* Pulse Rifle */
        default: return 0;
    }
}

static DWORD bot_ammo_reserve(const unsigned char *actor, DWORD weapon) {
    const unsigned char *inventory = bot_pointer(actor, 0x1b4);
    return inventory && ((weapon >= 0x65 && weapon <= 0x6d) || weapon == 0x71) ?
           bot_word(inventory, 4 * weapon - 0x190) : 0;
}

/* The native two-weapon toggle takes the actor in ECX and a zero flag in AL. */
__attribute__((naked, noinline)) static void bot_toggle_weapon(void *actor) {
    __asm__(".intel_syntax noprefix\n"
            "mov ecx, dword ptr [esp+4]\n"
            "xor eax, eax\n"
            "mov edx, 0x0045b6e0\n"
            "jmp edx\n"
            ".att_syntax prefix\n");
}

static BOOL bot_try_weapon_switch(Bot *bot, unsigned slot, unsigned char *actor,
                                  DWORD equipped, DWORD backup_kind, DWORD now) {
    if (bot->last_switch && now - bot->last_switch < 2500) return FALSE;
    bot_toggle_weapon(actor);
    bot->last_switch = now;
    if (bot_word(actor, 0x184) != 1 - equipped) return FALSE;
    bot->reload_started = 0;
    bot->burst_rounds = 0;
    logf_("bot %u: switching to weapon 0x%02lx", slot, backup_kind);
    return TRUE;
}

static BOOL bot_switch_empty_weapon(Bot *bot, unsigned slot, unsigned char *actor,
                                    const unsigned char *weapon, DWORD equipped, DWORD now) {
    if (equipped > 1 || bot_ammo_reserve(actor, bot_weapon_kind(weapon))) return FALSE;
    const unsigned char *backup = bot_pointer(actor, 0x174 + 4 * (1 - equipped));
    DWORD backup_kind = bot_weapon_kind(backup);
    if (!backup_kind || (!bot_word(backup, 0x144) && !bot_ammo_reserve(actor, backup_kind))) return FALSE;
    bot_try_weapon_switch(bot, slot, actor, equipped, backup_kind, now);
    return TRUE;
}

static BOOL bot_switch_for_range(Bot *bot, unsigned slot, unsigned char *actor,
                                 const unsigned char *weapon, DWORD equipped, float range_squared, DWORD now) {
    if (equipped > 1) return FALSE;
    DWORD state = bot_word(weapon, 0x138);
    if (state == 3 || state == 4) return FALSE;
    const unsigned char *backup = bot_pointer(actor, 0x174 + 4 * (1 - equipped));
    DWORD current = bot_weapon_kind(weapon), alternate = bot_weapon_kind(backup);
    if (!alternate || !bot_word(backup, 0x144)) return FALSE;
    BOOL current_precision_rifle = current == 0x6a || current == 0x67;
    BOOL alternate_precision_rifle = alternate == 0x6a || alternate == 0x67;
    if (current == 0x71) {
        if (range_squared >= bot_rocket_min_range * bot_rocket_min_range) return FALSE;
    } else if (alternate == 0x71) {
        if (range_squared < 18.0f * 18.0f) return FALSE;
    } else if (current == 0x6c) {
        if (range_squared <= bot_shotgun_max_range * bot_shotgun_max_range) return FALSE;
    } else if (alternate == 0x6c) {
        if (range_squared > 9.0f * 9.0f) return FALSE;
    } else if (current_precision_rifle) {
        if (alternate_precision_rifle || range_squared >= 15.0f * 15.0f) return FALSE;
    } else if (alternate_precision_rifle) {
        if (range_squared < 22.0f * 22.0f) return FALSE;
    } else if (current == 0x6d || alternate == 0x6d) {
        /* Prefer a loaded Bolter over the general-purpose backup. */
        if (alternate != 0x6d) return FALSE;
    } else {
        if (range_squared > 11.0f * 11.0f && range_squared < 22.0f * 22.0f) return FALSE;
        /* Rifle, Carbine, Lasgun and Autogun are ordered from long to short range. */
        if (range_squared <= 11.0f * 11.0f ? alternate <= current : alternate >= current) return FALSE;
    }
    return bot_try_weapon_switch(bot, slot, actor, equipped, alternate, now);
}

static WORD bot_nav_add(const BotVector *point) {
    if (bot_unsafe_nav_floor(point) || bot_nav_count + 1 >= BOT_NAV_CAPACITY) return 0;
    WORD index = ++bot_nav_count;
    bot_nav_nodes[index] = (BotNavNode){.point = *point};
    bot_nav_nodes[index].point.w = 1.0f;
    return index;
}

static void bot_nav_link(WORD a, WORD b) {
    if (!a || !b || a == b) return;
    BotNavNode *first = &bot_nav_nodes[a];
    BotNavNode *second = &bot_nav_nodes[b];
    if (first->link_count >= BOT_NAV_LINKS || second->link_count >= BOT_NAV_LINKS) return;
    for (unsigned i = 0; i < first->link_count; ++i) if (first->links[i] == b) return;
    first->links[first->link_count++] = b;
    second->links[second->link_count++] = a;
}

static BOOL bot_nav_walkable(const void *world, const void *ignore, const BotVector *from, const BotVector *to) {
    return bot_walkable_segment(world, ignore, from, to, TRUE);
}

static WORD bot_nav_nearest(const void *world, const void *ignore, const BotVector *point, unsigned limit) {
    WORD best = 0;
    float best_cost = 10.0f;
    for (unsigned i = 1; i <= limit; ++i) {
        const BotNavNode *node = &bot_nav_nodes[i];
        if (!node->link_count) continue;
        float distance = bot_ground_distance(point, &node->point);
        float height = fabsf(point->y - node->point.y);
        float cost = distance + 2.0f * height;
        if (cost >= best_cost) continue;
        if (!(distance < 0.9f && height < 0.55f) && !bot_nav_walkable(world, ignore, point, &node->point)) continue;
        best = i;
        best_cost = cost;
    }
    return best;
}

/* Test a short step down separately from continuous slopes. Casting along the
 * slope of the step can hit the lip itself, even when the landing is clear. */
static BOOL bot_nav_step_down(const void *world, const void *ignore, const BotVector *from, const BotVector *to,
                              float distance, float drop) {
    float dx = (to->x - from->x) / distance, dz = (to->z - from->z) / distance;
    const BotVector forward = {dx, 0, dz, 0}, down = {0, -1, 0, 0};
    for (float side = -0.34f; side <= 0.35f; side += 0.68f) {
        BotVector ray = {from->x + dz * side, from->y + 0.7f, from->z - dx * side, 1};
        if (bot_trace_native(&forward, world, 7, &ray, distance, ignore, NULL)) return FALSE;
    }

    unsigned samples = (unsigned)ceilf(distance / 0.4f);
    for (unsigned i = 1; i <= samples; ++i) {
        float offset = distance * i / samples;
        BotVector probe = {from->x + dx * offset, from->y + 0.55f, from->z + dz * offset, 1};
        BotRayHit ground;
        if (!bot_trace_native(&down, world, 5, &probe, drop + 0.9f, ignore, &ground)) return FALSE;
        if (ground.position.y > from->y + 0.3f) return FALSE;
        if (i == samples && fabsf(ground.position.y - to->y) > 0.3f) return FALSE;
    }
    return TRUE;
}

static const BotVector *bot_nav_lower_landing(const void *world, const void *ignore, const BotVector *position) {
    const BotVector *landing = NULL;
    float best = 6.0f;
    for (unsigned i = 1; i <= bot_nav_count; ++i) {
        const BotNavNode *node = &bot_nav_nodes[i];
        if (!node->link_count) continue;
        float drop = position->y - node->point.y;
        if (drop < 0.25f || drop > 2.25f) continue;
        float distance = bot_ground_distance(position, &node->point);
        float cost = distance + drop * 0.5f;
        if (distance < 0.65f || distance > 4.5f || cost >= best) continue;
        if (!bot_nav_step_down(world, ignore, position, &node->point, distance, drop)) continue;
        best = cost;
        landing = &node->point;
    }
    return landing;
}

static BOOL bot_supported_pickup_weapon(DWORD kind) {
    return (kind >= 0x65 && kind <= 0x67) || (kind >= 0x69 && kind <= 0x6d) || kind == 0x71;
}

static DWORD bot_pickup_kind(const BotNavPickup *item) {
    /* A native trade can change the weapon at this map pickup until it respawns. */
    return item->kind <= BOT_PICKUP_GRENADE ? item->kind : bot_word(item->object, 0x158);
}

static void bot_nav_find_pickups(const void *world, const void *ignore) {
    bot_nav_pickup_count = 0;
    const unsigned char *list = *(const unsigned char *const *)0x007d3010;
    if (!list) return;
    const unsigned char *entry = bot_pointer(list, 0);
    for (unsigned i = 0; entry && entry != list && i < 160; ++i, entry = bot_pointer(entry, 0)) {
        unsigned char *object = bot_pointer(entry, 8);
        if (!object || bot_word(object, 0x124) != 2) continue;
        DWORD vtable = bot_word(object, 0), kind = BOT_PICKUP_HEALTH;
        if (vtable == 0x00681c94) {
            if (object[0x128]) continue; /* Temporary dropped weapons can be freed. */
            kind = bot_word(object, 0x158);
            if (!bot_supported_pickup_weapon(kind)) continue;
        } else if (vtable == 0x00681994 && !bot_team_match) {
            kind = BOT_PICKUP_GRENADE;
        } else if (vtable != 0x00681b04) continue;
        const BotVector *point = (const BotVector *)bot_pointer(object, 0x44);
        if (!point) continue;
        WORD node = bot_nav_nearest(world, ignore, point, bot_nav_count);
        if (!node) continue;
        bot_nav_nodes[node].interest = TRUE;
        bot_nav_pickups[bot_nav_pickup_count++] = (BotNavPickup){object, *point, node, kind};
        if (bot_nav_pickup_count == BOT_NAV_PICKUPS) break;
    }
}

static float bot_nav_pickup_need(const BotNavPickup *item, const unsigned char *actor) {
    if (bot_word(item->object, 0x124) != 2) return 0.0f;
    if (item->kind == BOT_PICKUP_HEALTH) {
        DWORD health = bot_word(actor, 0x1a8);
        return health && health <= 340 ? 100.0f + (400.0f - health) * 0.14f : 0.0f;
    }
    if (item->kind == BOT_PICKUP_GRENADE) return bot_word(actor, 0x1b8) == 0 ? 58.0f : 0.0f;
    DWORD kind = bot_pickup_kind(item);
    DWORD supply = bot_word(item->object, 0x12c);
    if (!bot_supported_pickup_weapon(kind) || !supply) return 0.0f;
    const unsigned char *primary = bot_pointer(actor, 0x174), *secondary = bot_pointer(actor, 0x178);
    DWORD secondary_kind = bot_weapon_kind(secondary);
    if (kind == bot_weapon_kind(primary) || kind == secondary_kind) {
        DWORD reserve = bot_ammo_reserve(actor, kind);
        DWORD reserve_threshold = kind == 0x71 ? 4 :
                                  kind == 0x67 || kind == 0x6a || kind == 0x6c ? 12 : 40;
        return reserve < reserve_threshold ? 83.0f - reserve * 0.3f : 0.0f;
    }
    if (!primary) return 0.0f;
    if (!secondary) return 70.0f;
    if (!secondary_kind || item->object[0x162]) return 0.0f;
    DWORD remaining = bot_word(secondary, 0x144) + bot_ammo_reserve(actor, secondary_kind);
    const unsigned char *vtable = bot_pointer(secondary, 0);
    DWORD capacity = ((BotMagazineCapacity)bot_word(vtable, 0x3c))(secondary);
    return capacity && remaining <= capacity / 4 && supply > remaining ? 62.0f : 0.0f;
}

static void bot_nav_prisoners_links(const void *world, const void *ignore) {
    /* Preserve the measured waypoints where the regular grid is too coarse. */
    unsigned grid_count = bot_nav_count;
    for (unsigned index = 0; index < sizeof(bot_ramps) / sizeof(*bot_ramps); ++index) {
        const BotRamp *ramp = &bot_ramps[index];
        WORD previous = 0;
        for (int i = 0; i < ramp->count; ++i) {
            const BotVector *point = &ramp->points[i];
            WORD current = bot_nav_add(point);
            bot_nav_link(previous, current);
            bot_nav_link(current, bot_nav_nearest(world, ignore, point, grid_count));
            previous = current;
        }
        if (ramp->points == bot_west_lower) {
            /* The three-unit grid misses the tight turn out of the west spiral. */
            const BotVector turn = {-19.5f, -22.23f, 46.5f, 1};
            const BotVector landing = {-21.0f, -22.23f, 48.0f, 1};
            WORD corner = bot_nav_add(&turn);
            bot_nav_link(previous, corner);
            bot_nav_link(corner, bot_nav_nearest(world, ignore, &landing, grid_count));
        }
    }
}

static void bot_nav_flag_links(const void *world, const void *ignore) {
    const BotVector down = {0, -1, 0, 0};
    for (unsigned team = 0; team < 2; ++team) {
        const unsigned char *flag = bot_ctf_flag(team);
        if (!flag) continue;
        const BotVector home = bot_ctf_floor(world, flag, (const BotVector *)(flag + 0x160));
        unsigned old_count = bot_nav_count;
        /* Touch the flag from beside its stand, where the actor can fit. */
        for (unsigned side = 0; side < 8; ++side) {
            float angle = 0.7853981634f * side;
            BotVector start = {home.x + 1.1f * sinf(angle), home.y + 0.7f,
                               home.z + 1.1f * cosf(angle), 1};
            BotRayHit ground;
            if (bot_trace_native(&down, world, 5, &start, 1.6f, flag + 4, &ground))
                bot_nav_add(&ground.position);
        }
        /* Small platforms and their approaches can fall between coarse grid points. */
        for (int x = -6; x <= 6; ++x) {
            for (int z = -6; z <= 6; ++z) {
                BotVector sample = {home.x + 1.5f * x, home.y + 2.5f, home.z + 1.5f * z, 1};
                for (unsigned layer = 0; layer < 2; ++layer) {
                    BotRayHit floor;
                    if (!bot_trace_native(&down, world, 5, &sample, sample.y - home.y + 6.0f, ignore, &floor)) break;
                    bot_nav_add(&floor.position);
                    sample.y = floor.position.y - 0.65f;
                    if (sample.y < home.y - 5.9f) break;
                }
            }
        }
        for (unsigned i = old_count + 1; i <= bot_nav_count; ++i) {
            const BotVector *a = &bot_nav_nodes[i].point;
            for (unsigned j = 1; j < i; ++j) {
                const BotVector *b = &bot_nav_nodes[j].point;
                float distance = bot_ground_distance(a, b);
                if (distance < 0.65f || distance > (j <= old_count ? 4.5f : 2.2f) ||
                    fabsf(a->y - b->y) > 2.0f) continue;
                if (bot_nav_walkable(world, ignore, a, b) && bot_nav_walkable(world, ignore, b, a))
                    bot_nav_link(i, j);
            }
        }
    }
}

static void bot_nav_build(BotMap map, const unsigned char *mission, const void *world, const void *ignore) {
    DWORD started = GetTickCount();
    const BotNavLayout *layout = &bot_nav_layouts[map];
    int side = map == BOT_MAP_DIVIDED ? BOT_NAV_SIDE : BOT_NAV_STANDARD_SIDE;
    bot_nav_encounter_area = layout->encounter;
    bot_nav_count = 0;
    memset(bot_nav_grid, 0, sizeof(bot_nav_grid));
    const BotVector down = {0, -1, 0, 0};
    for (int x = 0; x < side; ++x) {
        for (int z = 0; z < side; ++z) {
            BotVector start = {layout->origin_x + layout->spacing * x, layout->ceiling,
                               layout->origin_z + layout->spacing * z, 1};
            unsigned accepted = 0;
            for (unsigned layer = 0; layer < BOT_NAV_LAYERS; ++layer) {
                BotRayHit floor;
                if (!bot_trace_native(&down, world, 5, &start, start.y - layout->floor, ignore, &floor)) break;
                WORD node = bot_nav_add(&floor.position);
                if (node) bot_nav_grid[x][z][accepted++] = node;
                start.y = floor.position.y - 0.65f;
                if (start.y < layout->floor + 0.1f) break;
            }
        }
    }

    static const int neighbors[][2] = {{0, 1}, {1, -1}, {1, 0}, {1, 1}};
    for (int x = 0; x < side; ++x) {
        for (int z = 0; z < side; ++z) {
            for (unsigned direction = 0; direction < sizeof(neighbors) / sizeof(*neighbors); ++direction) {
                int next_x = x + neighbors[direction][0], next_z = z + neighbors[direction][1];
                if (next_x >= side || next_z < 0 || next_z >= side) continue;
                for (unsigned from_layer = 0; from_layer < BOT_NAV_LAYERS; ++from_layer) {
                    WORD from = bot_nav_grid[x][z][from_layer];
                    if (!from) break;
                    for (unsigned to_layer = 0; to_layer < BOT_NAV_LAYERS; ++to_layer) {
                        WORD to = bot_nav_grid[next_x][next_z][to_layer];
                        if (!to) break;
                        const BotVector *a = &bot_nav_nodes[from].point, *b = &bot_nav_nodes[to].point;
                        if (bot_nav_walkable(world, ignore, a, b) && bot_nav_walkable(world, ignore, b, a))
                            bot_nav_link(from, to);
                    }
                }
            }
        }
    }

    if (map == BOT_MAP_TEAM_PRISONERS) bot_nav_prisoners_links(world, ignore);
    if (bot_ctf_match) bot_nav_flag_links(world, ignore);

    const unsigned char *const *markers = (const unsigned char *const *)bot_pointer(mission, 0xc8);
    DWORD count = bot_word(mission, 0x90);
    if (markers && count <= 64) {
        for (DWORD i = 0; i < count; ++i) {
            if (!markers[i] || bot_word(markers[i], 0) != 0x00681734) continue;
            const unsigned char *record = bot_pointer(markers[i], 0xa0);
            if (!record || bot_word(record, 0) != 0xbd) continue;
            WORD node = bot_nav_nearest(world, ignore, (const BotVector *)(record + 0x10), bot_nav_count);
            if (node) bot_nav_nodes[node].interest = TRUE;
        }
    }
    bot_nav_find_pickups(world, ignore);
    logf_("bot: %s navigation sampled %u points and %u pickups in %lu ms",
          layout->name, bot_nav_count, bot_nav_pickup_count, GetTickCount() - started);
}

static void bot_nav_begin_step(BotRoam *roam, DWORD now) {
    roam->step_progress_at = now;
    roam->best_step_distance = HUGE_VALF;
}

static BOOL bot_nav_route(Bot *bot, unsigned slot, const void *world, unsigned char *actor,
                          const BotVector *position, const BotVector *objective, DWORD now) {
    BotRoam *roam = &bot->roam;
    WORD start = bot_nav_nearest(world, actor + 4, position, bot_nav_count);
    if (!start) return FALSE;
    WORD parent[BOT_NAV_CAPACITY] = {0};
    WORD queue[BOT_NAV_CAPACITY] = {start};
    WORD depth[BOT_NAV_CAPACITY] = {0};
    parent[start] = start;
    unsigned queued = 1;
    WORD goal = 0, local_goal = 0;
    float best = objective ? HUGE_VALF : -1.0f;
    BOOL away_from_encounter = bot_ground_distance(position, &bot_nav_encounter_area) > 18.0f ||
                               fabsf(position->y - bot_nav_encounter_area.y) > 4.0f;
    if (!roam->random) roam->random = (now ^ (slot * 0x9e3779b9u)) | 1;
    for (unsigned read = 0; read < queued; ++read) {
        WORD current = queue[read];
        const BotNavNode *node = &bot_nav_nodes[current];
        unsigned steps = depth[current];
        if (steps > depth[local_goal]) local_goal = current;
        if (objective) {
            float distance = bot_ground_distance(&node->point, objective);
            float height = fabsf(node->point.y - objective->y);
            float clearance = distance + 2.0f * height;
            float cost = clearance + 0.06f * steps;
            if (clearance < 10.0f && cost < best && ((distance <= 1.2f && height < 0.8f) ||
                                bot_nav_walkable(world, actor + 4, &node->point, objective))) {
                best = cost;
                goal = current;
            }
        } else if (steps >= 5 && current != roam->last_goal) {
            roam->random = roam->random * 1664525u + 1013904223u;
            float cost = (roam->random >> 28) + fminf(steps, 20.0f) -
                         fabsf(20.0f - steps) * 0.6f;
            if (node->interest) cost += 20.0f;
            if (away_from_encounter && fabsf(node->point.y - bot_nav_encounter_area.y) < 2.0f &&
                bot_ground_distance(&node->point, &bot_nav_encounter_area) < 18.0f) cost += 40.0f;
            if (cost > best) {
                goal = current;
                best = cost;
            }
        }
        if (!objective && steps >= BOT_NAV_ROUTE_LENGTH - 1) continue;
        for (unsigned i = 0; i < node->link_count; ++i) {
            WORD next = node->links[i];
            if (parent[next]) continue;
            if (current == start && bot_ground_distance(position, &node->point) < 1.75f &&
                bot_recently_blocked(bot, position, &bot_nav_nodes[next].point, now)) continue;
            parent[next] = current;
            depth[next] = steps + 1;
            queue[queued++] = next;
        }
    }
    roam->pickup = 0;
    float best_pickup = 0.0f;
    for (unsigned i = 0; !objective && i < bot_nav_pickup_count; ++i) {
        const BotNavPickup *item = &bot_nav_pickups[i];
        if (i + 1 == roam->passed_pickup || !parent[item->node]) continue;
        float need = bot_nav_pickup_need(item, actor);
        float value = need - depth[item->node] * 1.65f;
        if (value <= best_pickup) continue;
        best_pickup = value;
        roam->pickup = i + 1;
        goal = item->node;
    }
    roam->passed_pickup = 0;
    /* A small connected area may only have room for a short patrol. */
    if (!goal && !objective) goal = local_goal;
    if (!goal) return FALSE;
    roam->last_goal = goal;
    /* A flag route may span the whole map. Follow the first leg and replan there. */
    while (depth[goal] >= BOT_NAV_ROUTE_LENGTH) goal = parent[goal];
    roam->next = 0;
    roam->count = depth[goal] + 1;
    for (unsigned i = roam->count; i > 0; --i) {
        roam->nodes[i - 1] = goal;
        goal = parent[goal];
    }
    bot_nav_begin_step(roam, now);
    const BotVector *dest = &bot_nav_nodes[roam->last_goal].point;
    logf_("bot %u: %s toward %.2f %.2f %.2f via %u points", slot,
          objective ? "routing for flag" : roam->pickup ? "seeking pickup" : "roaming",
          dest->x, dest->y, dest->z, roam->count);
    return TRUE;
}

static DWORD bot_pickup_supply(DWORD kind, const unsigned char *actor) {
    if (kind == BOT_PICKUP_HEALTH) return bot_word(actor, 0x1a8);
    if (kind == BOT_PICKUP_GRENADE) return bot_word(actor, 0x1b8);
    return bot_ammo_reserve(actor, kind);
}

static void bot_nav_collect(const BotNavPickup *item, unsigned slot, unsigned char *actor) {
    DWORD kind = bot_pickup_kind(item);
    DWORD before = bot_pickup_supply(kind, actor);
    DWORD old_secondary = bot_weapon_kind(bot_pointer(actor, 0x178));
    const DWORD method = kind == BOT_PICKUP_HEALTH ? 0x004c8e60 :
                         kind == BOT_PICKUP_GRENADE ? 0x004c8590 : 0x004cad00;
    const unsigned char *vtable = bot_pointer(item->object, 0);
    if (bot_word(vtable, 0x80) != method) return;
    ((BotCollectPickup)method)(item->object, actor, 0);
    if (old_secondary && old_secondary != kind && bot_weapon_kind(bot_pointer(actor, 0x178)) == kind) {
        logf_("bot %u: traded secondary weapon 0x%02lx for 0x%02lx", slot, old_secondary, kind);
    } else if (bot_word(item->object, 0x124) != 2) {
        DWORD after = bot_pickup_supply(kind, actor);
        logf_("bot %u: collected %s pickup 0x%02lx, %lu -> %lu", slot,
              kind == BOT_PICKUP_HEALTH ? "health" : kind == BOT_PICKUP_GRENADE ? "grenade" : "weapon",
              kind, before, after);
    }
}

static BOOL bot_nav_rejoin(Bot *bot, unsigned slot, const void *world, const void *ignore,
                          const BotVector *position, DWORD now) {
    const BotVector *landing = bot_nav_lower_landing(world, ignore, position);
    if (!landing) return FALSE;
    bot->goal = *landing;
    bot->has_goal = TRUE;
    bot->roam.count = bot->roam.next = 0;
    bot->detour_started = bot->progress_checked = 0;
    bot->roam.retry_at = now + 800;
    logf_("bot %u: stepping down to rejoin navigation at %.2f %.2f %.2f",
          slot, landing->x, landing->y, landing->z);
    return TRUE;
}

static BOOL bot_nav_step_stalled(BotRoam *roam, const BotVector *position, const BotVector *goal,
                                 BOOL has_move, DWORD now) {
    float distance = hypotf(bot_ground_distance(position, goal), position->y - goal->y);
    if (distance + 0.4f < roam->best_step_distance) {
        roam->best_step_distance = distance;
        roam->step_progress_at = now;
    }
    /* A bot with a detour gets time to go around the obstacle. A bot with
     * no movement goal can try another route sooner. */
    return now - roam->step_progress_at >= (has_move ? 5000u : 1600u);
}

static void bot_plan_roam(Bot *bot, unsigned slot, const void *world, unsigned char *actor,
                          const BotVector *position, const BotVector *objective, DWORD now) {
    BotRoam *roam = &bot->roam;
    const void *ignore = actor + 4;
    if (!!objective != roam->has_objective ||
        (objective && (bot_ground_distance(objective, &roam->objective) > 1.5f ||
                       fabsf(objective->y - roam->objective.y) > 0.9f))) {
        roam->has_objective = objective != NULL;
        if (objective) roam->objective = *objective;
        roam->count = roam->next = roam->pickup = 0;
        roam->retry_at = 0;
        bot->detour_started = bot->progress_checked = 0;
        bot->has_goal = bot->following_trail = FALSE;
    }
    if (bot_on_oppression_ledge(position) || bot_on_intervention_ledge(position)) {
        if (bot->has_goal && roam->retry_at && (LONG)(now - roam->retry_at) < 0) return;
        if (bot_nav_rejoin(bot, slot, world, ignore, position, now)) return;
    }
    if (objective && bot_ground_distance(position, objective) < 0.65f &&
        fabsf(position->y - objective->y) < 0.75f) {
        roam->objective = *objective;
        bot->has_goal = FALSE;
        return;
    }
    const BotNavPickup *item = roam->pickup ? &bot_nav_pickups[roam->pickup - 1] : NULL;
    const BotVector *step = roam->next < roam->count ? &bot_nav_nodes[roam->nodes[roam->next]].point :
                            item ? &item->point : objective;
    BOOL stalled_step = roam->count && step &&
                        bot_nav_step_stalled(roam, position, step, bot->has_goal, now);
    if (stalled_step || (item && !bot_nav_pickup_need(item, actor))) {
        if (stalled_step)
            logf_("bot %u: replanning after %lu ms without progress toward %.2f %.2f %.2f", slot,
                  now - roam->step_progress_at, step->x, step->y, step->z);
        roam->passed_pickup = roam->pickup;
        roam->pickup = 0;
        item = NULL;
        roam->count = 0;
        roam->next = 0;
        bot->detour_started = bot->progress_checked = 0;
        bot->has_goal = bot->following_trail = FALSE;
        if (stalled_step && bot_nav_rejoin(bot, slot, world, ignore, position, now)) return;
    }
    if (roam->next >= roam->count && !item &&
        !(objective && bot_nav_walkable(world, ignore, position, objective))) {
        if (roam->retry_at && (LONG)(now - roam->retry_at) < 0) return;
        if (!bot_nav_route(bot, slot, world, actor, position, objective, now) &&
            !(objective && bot_nav_route(bot, slot, world, actor, position, NULL, now))) {
            if (!bot_nav_rejoin(bot, slot, world, ignore, position, now)) {
                bot->has_goal = FALSE;
                roam->retry_at = now + 1400;
            }
            return;
        }
        roam->retry_at = 0;
        item = roam->pickup ? &bot_nav_pickups[roam->pickup - 1] : NULL;
    }

    while (roam->next < roam->count) {
        const BotVector *point = &bot_nav_nodes[roam->nodes[roam->next]].point;
        if (bot_ground_distance(position, point) >= 1.0f || fabsf(position->y - point->y) >= 0.7f) break;
        bot->detour_started = bot->progress_checked = 0;
        bot_nav_begin_step(roam, now);
        ++roam->next;
    }
    if (roam->next < roam->count) {
        unsigned furthest = roam->next + 3;
        if (furthest >= roam->count) furthest = roam->count - 1;
        for (unsigned next = furthest; next > roam->next; --next) {
            const BotVector *point = &bot_nav_nodes[roam->nodes[next]].point;
            if (bot_recently_blocked(bot, position, point, now) || !bot_nav_walkable(world, ignore, position, point))
                continue;
            roam->next = next;
            bot_nav_begin_step(roam, now);
            bot->detour_started = bot->progress_checked = 0;
            break;
        }
    }
    const BotVector *goal = NULL;
    if (roam->next < roam->count) goal = &bot_nav_nodes[roam->nodes[roam->next]].point;
    else if (item) goal = &item->point;
    else if (objective) goal = objective;
    if (!goal) {
        bot->has_goal = FALSE;
        return;
    }
    if (item && bot_ground_distance(position, &item->point) <= 1.0f && fabsf(position->y - item->point.y) <= 0.9f) {
        BotVector eyes = {position->x, position->y + 0.7f, position->z, 1};
        BotVector center = {item->point.x, item->point.y + 0.45f, item->point.z, 1};
        if (bot_visible(world, &eyes, &center, ignore, item->object + 4)) {
            bot_nav_collect(item, slot, actor);
            roam->passed_pickup = roam->pickup;
            roam->pickup = roam->count = roam->next = 0;
            bot->has_goal = FALSE;
            return;
        }
    }
    bot_plan_pursuit(bot, slot, world, ignore, position, goal, FALSE, TRUE, now);
}
