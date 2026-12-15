/* Offline Deathmatch bots on supported maps for the verified Steam x86 build. */
#include <math.h>
#include <wchar.h>

typedef struct { float x, y, z, w; } BotVector;
typedef struct { BotVector right, up, forward, origin; } BotShotTransform;
typedef struct { DWORD type, object; BotVector position; DWORD extra[9]; } BotRayHit;
typedef void (__attribute__((thiscall)) *ControllerTick)(void *);
typedef void (__attribute__((thiscall)) *LobbyDraw)(void *);
typedef void (__cdecl *DrawTextLine)(DWORD, const wchar_t *, const SHORT *, int, DWORD, int, int, int);
typedef void (__attribute__((thiscall)) *WeaponFire)(void *, const BotShotTransform *, DWORD);
typedef void (__attribute__((thiscall)) *WeaponReload)(void *);
typedef void (__stdcall *GrenadeLaunch)(void *, const BotShotTransform *);
typedef void (__attribute__((thiscall)) *KillFeed)(void *, const wchar_t *, const wchar_t *, const DWORD *, int);
typedef unsigned char (__attribute__((thiscall)) *RosterEligible)(void *);

static ControllerTick bot_original_tick = (ControllerTick)0x0046b770;
static KillFeed bot_original_kill_feed = (KillFeed)0x0046aae0;
static LobbyDraw bot_original_lobby_draw = (LobbyDraw)0x004f7e60;
#define BOT_COUNT 7
#define BOT_TRAIL_LENGTH 48
#define BOT_HOST_ROUTE_LENGTH 96
#define BOT_DETOUR_HISTORY 8
#define BOT_BLOCKED_MOVES 6
#define BOT_NAV_ROUTE_LENGTH 96
typedef enum {
    BOT_MAP_UNSUPPORTED, BOT_MAP_DIVIDED, BOT_MAP_ASSAULT, BOT_MAP_INTERVENTION,
    BOT_MAP_REDEMPTION, BOT_MAP_TEAM_PRISONERS, BOT_MAP_TEAM_OPPRESSION,
    BOT_MAP_TEAM_DECEPTION, BOT_MAP_TEAM_BALLISTIC,
} BotMap;
typedef enum {
    BOT_DIFFICULTY_EASY, BOT_DIFFICULTY_NORMAL, BOT_DIFFICULTY_HARD, BOT_DIFFICULTY_COUNT
} BotDifficulty;

typedef struct {
    const char *name;
    const wchar_t *label;
    DWORD reaction_ms;
    float spread_at_30;
} BotDifficultyProfile;

static const BotDifficultyProfile bot_difficulties[BOT_DIFFICULTY_COUNT] = {
    [BOT_DIFFICULTY_EASY] = {"Easy", L"Easy", 1100, 3.2f},
    [BOT_DIFFICULTY_NORMAL] = {"Normal", L"Normal", 350, 0.95f},
    [BOT_DIFFICULTY_HARD] = {"Hard", L"Hard", 0, 0.0f},
};

static unsigned char *bot_participants[BOT_COUNT + 1];
static const unsigned char *bot_mission;
static unsigned bot_lobby_count = 2, bot_match_count;
static BotDifficulty bot_lobby_difficulty = BOT_DIFFICULTY_NORMAL, bot_match_difficulty;
static BotDifficultyProfile bot_match_profile;
static BOOL bot_team_match, bot_ctf_match, bot_use_detour_history;
static BOOL bot_oppression_match;
static DWORD bot_teams[BOT_COUNT + 1];
static unsigned bot_ctf_escorts[2];
static BotVector bot_host_route[BOT_HOST_ROUTE_LENGTH];
static unsigned bot_host_route_count, bot_host_route_total;
static DWORD bot_host_last_moved;
static BOOL bot_lobby_key_down, bot_difficulty_key_down, bot_end_key_down, bot_match_ending;
static BOOL bot_add_key_down, bot_remove_key_down;
static char bot_stall_log_path[MAX_PATH];
static char bot_match_map[8];
static const wchar_t *const bot_names[BOT_COUNT + 1] = {
    L"", L"Bot 1", L"Bot 2", L"Bot 3", L"Bot 4", L"Bot 5", L"Bot 6", L"Bot 7",
};
__attribute__((used)) static const DWORD bot_damage_apply = 0x0045d8d2;
__attribute__((used)) static const DWORD bot_damage_default = 0x0045d8de;
__attribute__((used)) static const DWORD bot_receive_apply = 0x004dda2e;
__attribute__((used)) static const DWORD bot_receive_skip = 0x004ddae2;
__attribute__((used)) static const DWORD bot_death_apply = 0x0045da03;
__attribute__((used)) static const DWORD bot_death_skip = 0x0045da72;
typedef struct {
    BotVector origin;
    float dx, dz;
    DWORD time;
} BotBlockedMove;

typedef struct {
    BotVector origin;
    DWORD started, last_intent;
    BOOL reported;
} BotStall;

typedef struct {
    WORD nodes[BOT_NAV_ROUTE_LENGTH];
    WORD last_goal;
    unsigned next, count, pickup, passed_pickup;
    DWORD step_progress_at, retry_at, random;
    float best_step_distance;
    BotVector objective;
    BOOL has_objective;
} BotRoam;

typedef struct {
    BotVector trail[BOT_TRAIL_LENGTH], goal, progress_position;
    BotVector detour_history[BOT_DETOUR_HISTORY];
    BotBlockedMove blocked_moves[BOT_BLOCKED_MOVES];
    BotStall stall;
    BotRoam roam;
    unsigned trail_next, trail_count, target_slot, last_enemy;
    unsigned detour_next, detour_count;
    unsigned blocked_next;
    unsigned host_route_step, host_route_goal_step;
    unsigned burst_rounds;
    unsigned ramp;
    int ramp_step, ramp_direction;
    DWORD started, last_update, last_shot, last_plan, died, reload_started, last_switch;
    DWORD detour_started, progress_checked, last_health, last_weapon_vtable;
    DWORD last_enemy_seen;
    DWORD strafe_started, next_strafe;
    DWORD clear_since, aim_random, last_grenade, last_jump;
    BotVector enemy_position, jump_landing;
    const BotVector *last_respawn;
    BOOL has_goal, following_trail, spawn_failed, shot_blocked, ramp_entered;
    BOOL following_host_route, roaming;
} Bot;

static Bot bots[BOT_COUNT + 1];

static unsigned char *bot_pointer(const void *object, unsigned offset) {
    return *(unsigned char *const *)((const unsigned char *)object + offset);
}

static DWORD bot_word(const void *object, unsigned offset) {
    return *(const DWORD *)((const unsigned char *)object + offset);
}

static BOOL bot_alive(const unsigned char *actor) {
    return actor && bot_word(actor, 0x1a8) != 0;
}

static BotMap bot_map(const unsigned char *descriptor) {
    if (!descriptor || bot_word(descriptor, 4) != 0x10) return BOT_MAP_UNSUPPORTED;
    const unsigned char *id = descriptor + 0x10;
    if (!memcmp(id, "M_DM1", sizeof("M_DM1"))) return BOT_MAP_DIVIDED;
    if (!memcmp(id, "M_DM2", sizeof("M_DM2"))) return BOT_MAP_ASSAULT;
    if (!memcmp(id, "M_DM3", sizeof("M_DM3"))) return BOT_MAP_INTERVENTION;
    if (!memcmp(id, "M_DM4", sizeof("M_DM4"))) return BOT_MAP_REDEMPTION;
    if (!memcmp(id, "M_TDM1", sizeof("M_TDM1")) || !memcmp(id, "M_CTF1", sizeof("M_CTF1")))
        return BOT_MAP_TEAM_PRISONERS;
    if (!memcmp(id, "M_TDM2", sizeof("M_TDM2")) || !memcmp(id, "M_CTF2", sizeof("M_CTF2")))
        return BOT_MAP_TEAM_OPPRESSION;
    if (!memcmp(id, "M_TDM3", sizeof("M_TDM3")) || !memcmp(id, "M_CTF3", sizeof("M_CTF3")))
        return BOT_MAP_TEAM_DECEPTION;
    if (!memcmp(id, "M_TDM4", sizeof("M_TDM4")) || !memcmp(id, "M_CTF4", sizeof("M_CTF4")))
        return BOT_MAP_TEAM_BALLISTIC;
    return BOT_MAP_UNSUPPORTED;
}

static BOOL bot_match_active(void) {
    return bot_mission && *(const DWORD *)0x007be7f8 == 4 &&
           *(const unsigned char *const *)0x007be7e0 == bot_mission;
}

static void __stdcall bot_dispatch_taunt(void *taunt, unsigned key_index) {
    /* The native table starts at F1. Reserve F7 through F9 in offline bot matches. */
    if (bot_match_active() && key_index >= 6 && key_index <= 8) return;
    ((void (__stdcall *)(void *, unsigned))0x004c1c10)(taunt, key_index);
}

/* The game's HUD message queue takes its context in ESI and pops six arguments. */
__attribute__((naked, noinline)) static void bot_queue_status(void *queue, const wchar_t *message) {
    __asm__(".intel_syntax noprefix\n"
            "push esi\n"
            "mov esi, dword ptr [esp+8]\n"
            "mov eax, dword ptr [esp+12]\n"
            "push 0\n"
            "push 0x3f800000\n"
            "push dword ptr [0x00675d30]\n"
            "push dword ptr [0x00675d2c]\n"
            "push dword ptr [0x00675d28]\n"
            "push eax\n"
            "mov eax, 0x00419ce0\n"
            "call eax\n"
            "pop esi\n"
            "ret\n"
            ".att_syntax prefix\n");
}

static void bot_show_status(unsigned slot, const wchar_t *action) {
    const unsigned char *controller = bot_pointer(bot_participants[0], 0x16c);
    unsigned char *hud = controller ? bot_pointer(controller, 0x94) : NULL;
    if (!hud) return;
    wchar_t message[32];
    if (swprintf(message, sizeof(message) / sizeof(*message), L"%ls %ls", bot_names[slot], action) >= 0)
        bot_queue_status(hud + 0x104, message);
}

static BOOL bot_pressed(int key, BOOL *was_down) {
    SHORT state = GetAsyncKeyState(key);
    BOOL held = (state & 0x8000) != 0;
    BOOL pressed = !*was_down && (held || (state & 1));
    *was_down = held;
    if (!pressed) return FALSE;
    DWORD foreground_process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &foreground_process);
    return foreground_process == GetCurrentProcessId();
}

static float bot_ini_number(const char *path, const char *section, const char *key,
                            float fallback, float maximum) {
    char value[64];
    DWORD length = GetPrivateProfileStringA(section, key, "", value, sizeof(value), path);
    if (!length || length >= sizeof(value) - 1) return fallback;
    char *end;
    float number = strtof(value, &end);
    if (end == value) return fallback;
    while (*end == ' ' || *end == '\t') ++end;
    return !*end && number >= 0.0f && number <= maximum ? number : fallback;
}

static BOOL bot_game_file_path(char path[MAX_PATH], const char *filename) {
    DWORD length = GetModuleFileNameA(NULL, path, MAX_PATH);
    if (!length || length >= MAX_PATH) return FALSE;
    char *separator = strrchr(path, '\\');
    size_t filename_length = strlen(filename) + 1;
    if (!separator || (size_t)(separator + 1 - path) + filename_length > MAX_PATH) return FALSE;
    memcpy(separator + 1, filename, filename_length);
    return TRUE;
}

static void __attribute__((thiscall)) bot_linear_mouse_update(void *input) {
    ((ControllerTick)0x0048d670)(input);
    if (!bot_match_active()) return;

    const unsigned char *bindings = bot_pointer(input, 0x84);
    const unsigned char *motion = bot_pointer(bot_participants[0], 0x170);
    const LONG *counts = *(const LONG *const *)0x007bed9c;
    float *axes = (float *)bot_pointer(input, 0x54);
    /* Only the mouse look binding and the verified squared local motion path. */
    if (!bindings || bot_word(bindings, 0x3c) != 1 || !motion || bot_word(motion, 0) != 0x0067e7e4 ||
        bot_word(motion, 0x7c) != 1 || !counts || !axes) return;

    float dt = *(const float *)0x0069d644;
    float gain = 0.033f * *(const float *)0x0069fc60;
    if (!(dt > 0.0f && dt <= 1.0f && gain > 0.0f && gain <= 0.1f)) return;
    /* Match the stock turn at 10 counts per frame at 60 FPS. The signed
     * square root cancels the later curve and retains stock axis inversion.
     * Bound extreme input by angle per frame instead of by input speed. */
    float scale = 600.0f * gain * gain / dt;
    for (unsigned axis = 0; axis < 2; ++axis) {
        if (counts[axis] && axes[axis + 2] != 0.0f) {
            float magnitude = fminf(fabsf((float)counts[axis]) * scale, 1.0f / dt);
            axes[axis + 2] = copysignf(sqrtf(magnitude), axes[axis + 2]);
        }
    }
}

static void bot_install_linear_mouse(void) {
    char path[MAX_PATH];
    if (!bot_game_file_path(path, "Engine.INI") ||
        GetPrivateProfileIntA("Settings", "LinearMouseLook", 0, path) != 1) return;
    ControllerTick *entry = (ControllerTick *)0x0067e580;
    DWORD protection;
    if (*entry != (ControllerTick)0x0048d670 || !VirtualProtect(entry, sizeof(*entry), PAGE_READWRITE, &protection)) {
        logf_("bot: linear mouse look unavailable for this input build");
        return;
    }
    *entry = bot_linear_mouse_update;
    VirtualProtect(entry, sizeof(*entry), protection, &protection);
    logf_("bot: linear mouse look enabled");
}

static void bot_load_difficulty(void) {
    bot_match_profile = bot_difficulties[bot_match_difficulty];
    char path[MAX_PATH];
    if (!bot_game_file_path(path, "fw_bots.ini")) return;
    const char *section = bot_match_profile.name;
    bot_match_profile.reaction_ms = (DWORD)bot_ini_number(path, section, "ReactionMs",
                                                          (float)bot_match_profile.reaction_ms, 5000.0f);
    bot_match_profile.spread_at_30 = bot_ini_number(path, section, "SpreadAt30",
                                                    bot_match_profile.spread_at_30, 10.0f);
}

static void __attribute__((thiscall)) bot_draw_lobby(void *screen) {
    bot_original_lobby_draw(screen);
    if (*(const DWORD *)0x007be7f8 == 4) return;
    bot_mission = NULL;

    if (bot_pressed(VK_F6, &bot_lobby_key_down) && !((const unsigned char *)screen)[0xf4]) {
        bot_lobby_count = (bot_lobby_count + 1) % (BOT_COUNT + 1);
        logf_("bot: lobby selected %u", bot_lobby_count);
    }
    if (bot_pressed(VK_F5, &bot_difficulty_key_down) && !((const unsigned char *)screen)[0xf4]) {
        bot_lobby_difficulty = (bot_lobby_difficulty + 1) % BOT_DIFFICULTY_COUNT;
        logf_("bot: lobby difficulty %s", bot_difficulties[bot_lobby_difficulty].name);
    }
    DWORD font = *(const DWORD *)0x007bea30;
    SHORT width = *(const SHORT *)0x0069d704;
    SHORT height = *(const SHORT *)0x0069d708;
    if (font && width >= 480 && height >= 320) {
        const wchar_t count[] = {L'0' + bot_lobby_count, L'\0'};
        const wchar_t *const rows[][3] = {
            {L"Bot skill:", bot_difficulties[bot_lobby_difficulty].label, L"F5"},
            {L"Bot count:", count, L"F6"},
        };
        const SHORT columns[] = {width - 200, width - 108, width - 42, width - 16};
        const SHORT end_position[] = {width - 401, height - 34};
        DrawTextLine draw = (DrawTextLine)0x005d4650;
        for (int row = 0; row < 2; ++row) {
            for (int column = 0; column < 3; ++column) {
                const SHORT position[] = {columns[column], height - 56 + 22 * row};
                draw(font, rows[row][column], position, columns[column + 1] - columns[column],
                     0x80e0e0e0, 0, 0, 1);
            }
        }
        if (width >= 640) draw(font, L"F7 End Match", end_position, 163, 0x807f7f7f, 1, 0, 1);
    }
}

static void bot_request_end(void) {
    unsigned char *statistics = *(unsigned char *const *)0x007be83c;
    if (!statistics) return;
    /* Let the game's Deathmatch timer dispatch its own completion event. */
    *(float *)(statistics + 0x2c0) = 0.0f;
    statistics[0x2bc] = 1;
    statistics[0x2c4] = 0;
    bot_match_ending = TRUE;
    logf_("bot: requested native match completion");
}

/* Only the scoreboard's ranking pass should count the offline slot. */
static DWORD bot_roster_slots(void) {
    DWORD slots = ((DWORD (*)(void))0x004fb780)();
    if (bot_match_active()) {
        for (unsigned slot = 1; slot <= BOT_COUNT; ++slot) {
            if (bot_participants[slot]) slots |= 1u << slot;
        }
    }
    return slots;
}

static unsigned char __attribute__((thiscall)) bot_roster_eligible(void *controller) {
    if (bot_match_active()) {
        for (unsigned slot = 1; slot <= BOT_COUNT; ++slot) {
            if (bot_participants[slot] && controller == bot_pointer(bot_participants[slot], 0x16c)) return 1;
        }
    }
    const unsigned char *vtable = bot_pointer(controller, 0);
    return ((RosterEligible)bot_word(vtable, 0xe0))(controller);
}

static void __attribute__((thiscall)) bot_kill_feed(void *controller, const wchar_t *victim,
                                                   const wchar_t *killer, const DWORD *damage, int weapon) {
    const unsigned char *session = *(const unsigned char *const *)0x007be840;
    if (session && bot_match_active()) {
        for (unsigned slot = 1; slot <= BOT_COUNT; ++slot) {
            const wchar_t *name = (const wchar_t *)(session + 0x40 * slot);
            if (bot_participants[slot] && (victim == name || killer == name)) {
                logf_("bot: kill feed victim=%ls killer=%ls damage=%lu weapon=0x%02x",
                      victim, killer, *damage, (unsigned)weapon);
                break;
            }
        }
    }
    bot_original_kill_feed(controller, victim, killer, damage, weapon);
}

__attribute__((noinline, used)) static BOOL bot_local_hit(const void *attacker, const void *victim) {
    if (!attacker || !victim || attacker == victim || !bot_match_active()) return FALSE;
    BOOL attacker_known = FALSE;
    BOOL victim_known = FALSE;
    for (unsigned slot = 0; slot <= BOT_COUNT; ++slot) {
        attacker_known |= attacker == bot_participants[slot];
        victim_known |= victim == bot_participants[slot];
    }
    return attacker_known && victim_known;
}

__attribute__((noinline, used)) static BOOL bot_owns_victim(const void *victim, unsigned attacker_slot) {
    return attacker_slot <= BOT_COUNT && victim != bot_participants[0] &&
           bot_local_hit(bot_participants[attacker_slot], victim);
}

/* At this point the game has already built a damage event. EDI is the
 * attacker and EBP is the victim. The local delivery branch is normally
 * used in mode 3, while mode 4 expects a network-owned attacker to send it. */
__attribute__((naked, noinline, used)) static void bot_route_damage(void) {
    __asm__(".intel_syntax noprefix\n"
            "cmp dword ptr [0x007be7f8], 3\n"
            "je 1f\n"
            "cmp dword ptr [0x007be7f8], 4\n"
            "jne 2f\n"
            "pushad\n"
            "push ebp\n"
            "push edi\n"
            "call _bot_local_hit\n"
            "add esp, 8\n"
            "test eax, eax\n"
            "popad\n"
            "jz 2f\n"
            "1: jmp dword ptr [_bot_damage_apply]\n"
            "2: jmp dword ptr [_bot_damage_default]\n"
            ".att_syntax prefix\n");
}

/* Admit shots on offline slots through the engine's normal
 * timestamp and damage checks. EDI is the victim and BP is the source ID. */
__attribute__((naked, noinline, used)) static void bot_receive_damage(void) {
    __asm__(".intel_syntax noprefix\n"
            "test al, al\n"
            "jnz 1f\n"
            "pushad\n"
            "movzx eax, bp\n"
            "push eax\n"
            "push edi\n"
            "call _bot_owns_victim\n"
            "add esp, 8\n"
            "test eax, eax\n"
            "popad\n"
            "jz 2f\n"
            "1: jmp dword ptr [_bot_receive_apply]\n"
            "2: jmp dword ptr [_bot_receive_skip]\n"
            ".att_syntax prefix\n");
}

/* A fatal hit uses the normal death event, including its score update.
 * At this branch EDI is the victim and stack slot +0x44 is the source ID. */
__attribute__((naked, noinline, used)) static void bot_confirm_death(void) {
    __asm__(".intel_syntax noprefix\n"
            "test al, al\n"
            "jnz 1f\n"
            "pushad\n"
            "movzx eax, word ptr [esp+0x64]\n"
            "push eax\n"
            "push edi\n"
            "call _bot_owns_victim\n"
            "add esp, 8\n"
            "test eax, eax\n"
            "popad\n"
            "jz 2f\n"
            "1: mov ecx, dword ptr [esp+0x48]\n"
            "jmp dword ptr [_bot_death_apply]\n"
            "2: jmp dword ptr [_bot_death_skip]\n"
            ".att_syntax prefix\n");
}

/* The engine's respawn routine takes actor in ECX, character in EAX, and
 * pointers to the position and rotation on the stack. It pops both pointers. */
__attribute__((naked, noinline)) static void bot_spawn_actor(
    void *actor, DWORD character, const BotVector *position, const BotVector *rotation
) {
    __asm__(".intel_syntax noprefix\n"
            "mov ecx, dword ptr [esp+4]\n"
            "mov eax, dword ptr [esp+8]\n"
            "push dword ptr [esp+16]\n"
            "push dword ptr [esp+16]\n"
            "mov edx, 0x0045e7c0\n"
            "call edx\n"
            "ret\n"
            ".att_syntax prefix\n");
}

/* Engine collision query. EAX holds the unit direction and the callee pops
 * its eight stack arguments. The ignore and result objects are transforms. */
__attribute__((naked, noinline)) static const void *bot_trace_native(
    const BotVector *direction, const void *world, DWORD flags, const BotVector *origin,
    float distance, const void *ignore, BotRayHit *hit
) {
    __asm__(".intel_syntax noprefix\n"
            "push ebp\n"
            "mov ebp, esp\n"
            "mov eax, dword ptr [ebp+8]\n"
            "push 4\n"
            "push dword ptr [ebp+28]\n"
            "push dword ptr [ebp+32]\n"
            "push 0x34\n"
            "push dword ptr [ebp+24]\n"
            "push dword ptr [ebp+20]\n"
            "push dword ptr [ebp+16]\n"
            "push dword ptr [ebp+12]\n"
            "mov edx, 0x004026e0\n"
            "call edx\n"
            "pop ebp\n"
            "ret\n"
            ".att_syntax prefix\n");
}

static BOOL bot_visible(const void *world, const BotVector *from, const BotVector *to,
                        const void *ignore, const void *intended_target) {
    float x = to->x - from->x;
    float y = to->y - from->y;
    float z = to->z - from->z;
    float distance = sqrtf(x * x + y * y + z * z);
    if (!(distance > 0.01f)) return FALSE;
    BotVector direction = {x / distance, y / distance, z / distance, 0.0f};
    const void *hit = bot_trace_native(&direction, world, 7, from, distance, ignore, NULL);
    return !hit || hit == intended_target;
}

static float bot_ground_distance(const BotVector *a, const BotVector *b) {
    return hypotf(a->x - b->x, a->z - b->z);
}

static void bot_log_stall(const Bot *bot, unsigned slot, const BotVector *position,
                          DWORD now, const char *event) {
    if (!bot_stall_log_path[0]) return;
    FILE *log = fopen(bot_stall_log_path, "a");
    if (!log) {
        logf_("bot %u: could not append to fw_bot_stalls.log", slot);
        return;
    }
    SYSTEMTIME time;
    GetLocalTime(&time);
    const BotVector *origin = &bot->stall.origin;
    const char *mode = bot->roam.has_objective ? "flag" : bot->roaming ? "roam" : bot->strafe_started ? "strafe" :
                       bot->following_host_route ? "follow" : "pursuit";
    char goal[96] = "";
    if (bot->has_goal)
        snprintf(goal, sizeof(goal), " goal=(%.2f,%.2f,%.2f)", bot->goal.x, bot->goal.y, bot->goal.z);
    fprintf(log, "%04d-%02d-%02d %02d:%02d:%02d map=%s bot=%u %s duration_ms=%lu mode=%s"
                 " origin=(%.2f,%.2f,%.2f) position=(%.2f,%.2f,%.2f)%s waypoint=%u/%u target_slot=%u\n",
            time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond,
            bot_match_map, slot, event, now - bot->stall.started, mode,
            origin->x, origin->y, origin->z, position->x, position->y, position->z, goal,
            bot->roam.next, bot->roam.count, bot->target_slot);
    fclose(log);
}

static void bot_check_stall(Bot *bot, unsigned slot, const BotVector *position, DWORD now, BOOL wants_move) {
    BotStall *stall = &bot->stall;
    /* A brief pause to choose a new route still belongs to the same attempt. */
    if (stall->started && now - stall->last_intent > 750) *stall = (BotStall){0};
    if (stall->started && (bot_ground_distance(position, &stall->origin) > 1.25f ||
                           fabsf(position->y - stall->origin.y) > 0.85f)) {
        if (stall->reported) bot_log_stall(bot, slot, position, now, "recovered");
        *stall = (BotStall){0};
    }
    if (!wants_move) return;
    if (!stall->started) {
        stall->origin = *position;
        stall->started = now;
    }
    stall->last_intent = now;
    if (!stall->reported && now - stall->started >= 3000) {
        bot_log_stall(bot, slot, position, now, "stalled");
        stall->reported = TRUE;
    }
}

static void bot_record_trail(Bot *bot, const BotVector *player) {
    const BotVector *last = &bot->trail[(bot->trail_next + BOT_TRAIL_LENGTH - 1) % BOT_TRAIL_LENGTH];
    if (bot->trail_count && bot_ground_distance(player, last) < 0.9f && fabsf(player->y - last->y) < 0.4f) return;
    bot->trail[bot->trail_next] = *player;
    bot->trail_next = (bot->trail_next + 1) % BOT_TRAIL_LENGTH;
    if (bot->trail_count < BOT_TRAIL_LENGTH) ++bot->trail_count;
}

static void bot_record_host_route(const unsigned char *host, DWORD now) {
    if (!bot_alive(host)) {
        bot_host_route_count = 0;
        bot_host_last_moved = 0;
        return;
    }
    const BotVector *position = (const BotVector *)bot_pointer(host, 0x44);
    if (!position) return;
    if (bot_host_route_count) {
        const BotVector *last = &bot_host_route[(bot_host_route_total - 1) % BOT_HOST_ROUTE_LENGTH];
        if (bot_ground_distance(position, last) < 0.9f && fabsf(position->y - last->y) < 0.4f) return;
        bot_host_last_moved = now;
    }
    bot_host_route[bot_host_route_total % BOT_HOST_ROUTE_LENGTH] = *position;
    ++bot_host_route_total;
    if (bot_host_route_count < BOT_HOST_ROUTE_LENGTH) ++bot_host_route_count;
}

static BOOL bot_on_oppression_ledge(const BotVector *point) {
    /* The raised collision trim beside the central corridors catches actors.
     * The adjacent corridor floor is at y=-3 and remains available. */
    return bot_oppression_match && fabsf(point->x) >= 21.0f && fabsf(point->x) < 28.0f &&
           fabsf(point->z) < 22.0f && point->y > -2.85f && point->y < -1.7f;
}

static BOOL bot_on_intervention_ledge(const BotVector *point) {
    /* The sloped trim beside the north corridor can catch a bot above
     * the walkable floor. Keep the floor and the upper level available. */
    return !strcmp(bot_match_map, "M_DM3") &&
           point->x >= 7.1f && point->x <= 10.6f &&
           point->z >= -45.4f && point->z <= -40.55f &&
           point->y > -1.6f && point->y < 0.25f;
}

/* Intervention's low obstruction clears the side rays at waist height, but
 * the actor catches on it before reaching the edge visible to a low ray. */
static const float intervention_min_x = 3.25f, intervention_max_x = 7.8f;
static const float intervention_min_z = -0.85f, intervention_max_z = 2.3f;

static BOOL bot_on_intervention_lower_floor(const BotVector *point) {
    return fabsf(point->y + 4.03f) <= 0.55f;
}

static BOOL bot_in_intervention_obstruction(const BotVector *point) {
    return bot_on_intervention_lower_floor(point) &&
           point->x >= intervention_min_x && point->x <= intervention_max_x &&
           point->z >= intervention_min_z && point->z <= intervention_max_z;
}

static BOOL bot_crosses_rectangle(const BotVector *from, const BotVector *to,
                                  float min_x, float max_x, float min_z, float max_z) {
    if (fmaxf(from->z, to->z) < min_z || fminf(from->z, to->z) > max_z) return FALSE;
    float enter = 0.0f, leave = 1.0f;
    float dz = to->z - from->z;
    if (dz != 0.0f) {
        float at_min = (min_z - from->z) / dz;
        float at_max = (max_z - from->z) / dz;
        enter = fmaxf(0.0f, fminf(at_min, at_max));
        leave = fminf(1.0f, fmaxf(at_min, at_max));
    }
    float dx = to->x - from->x;
    float enter_x = from->x + enter * dx, leave_x = from->x + leave * dx;
    return fmaxf(enter_x, leave_x) >= min_x && fminf(enter_x, leave_x) <= max_x;
}

static BOOL bot_crosses_intervention_obstruction(const BotVector *from, const BotVector *to) {
    if (strcmp(bot_match_map, "M_DM3") || !bot_on_intervention_lower_floor(from) ||
        !bot_on_intervention_lower_floor(to)) return FALSE;
    /* Leave room for an actor's body around the narrow west-side prop.
     * An actor already on its east edge can still back away. */
    if (!(from->x >= -12.02f && to->x > -11.50f) &&
        bot_crosses_rectangle(from, to, -12.86f, -11.50f, -0.99f, 0.34f)) return TRUE;
    /* A bot already in the strip can back away from the obstruction. */
    if (bot_in_intervention_obstruction(from) &&
        ((from->z >= 1.15f && to->z > intervention_max_z) ||
         (from->z <= 0.0f && to->z < intervention_min_z))) return FALSE;
    return bot_crosses_rectangle(from, to, intervention_min_x, intervention_max_x,
                                 intervention_min_z, intervention_max_z);
}

static BOOL bot_cuts_divided_passage(const BotVector *from, const BotVector *to) {
    if (strcmp(bot_match_map, "M_DM1") || fabsf(from->y + 1.43f) > 0.50f ||
        fabsf(to->y + 1.43f) > 0.50f) return FALSE;
    /* The sloped ceiling and the adjacent crate both catch actors along
     * the lower passage. Keep the middle of the passage and retreats open. */
    if (!(from->z >= 83.88f && to->z > 84.28f) &&
        bot_crosses_rectangle(from, to, -33.55f, -28.80f, 82.75f, 84.28f)) return TRUE;
    return !(from->x <= -29.22f && to->x < -29.53f && to->z <= 85.10f) &&
           bot_crosses_rectangle(from, to, -29.53f, -27.82f, 84.85f, 85.95f);
}

static BOOL bot_unsafe_nav_floor(const BotVector *point) {
    /* Prisoners has a thin collision lip above the lower spiral under the
     * red flag. Keep the lower floor and the adjacent walkway in the graph. */
    return bot_on_oppression_ledge(point) || bot_on_intervention_ledge(point) ||
           (!strcmp(bot_match_map, "M_DM3") && bot_in_intervention_obstruction(point)) ||
           (bot_ctf_match && !strcmp(bot_match_map, "M_CTF1") &&
            point->x >= 17.0f && point->x <= 27.5f && point->z >= 3.25f && point->z <= 8.25f &&
            point->y > -5.94f && point->y < -5.75f);
}

static BOOL bot_crosses_prisoners_corner(const BotVector *from, const BotVector *to) {
    /* Trim and angled walls pinch these lower passages. Keep the approaches
     * usable so a bot already at a corner can turn back. */
    if (!bot_ctf_match || strcmp(bot_match_map, "M_CTF1") ||
        fabsf(from->y + 6.02f) > 0.55f || fabsf(to->y + 6.02f) > 0.55f) return FALSE;
    static const struct { float z, min_x, max_x; } crossings[] = {
        {10.08f, 3.35f, 5.35f},
        {35.05f, 70.75f, 72.85f},
        {55.35f, 61.65f, 63.45f},
    };
    for (unsigned i = 0; i < sizeof(crossings) / sizeof(*crossings); ++i) {
        float z = crossings[i].z;
        if ((from->z < z) == (to->z < z)) continue;
        float fraction = (z - from->z) / (to->z - from->z);
        float x = from->x + (to->x - from->x) * fraction;
        if (x >= crossings[i].min_x && x <= crossings[i].max_x) return TRUE;
    }
    return FALSE;
}

static BOOL bot_cuts_prisoners_spiral(const BotVector *from, const BotVector *to) {
    /* On two turns of the east spiral, a diagonal can hit a stair riser
     * near the inner edge. The ramp waypoints along z=12 clear both turns. */
    const float riser_x = 83.55f;
    if (!bot_ctf_match || strcmp(bot_match_map, "M_CTF1") ||
        (from->x < riser_x) == (to->x < riser_x)) return FALSE;
    float fraction = (riser_x - from->x) / (to->x - from->x);
    float z = from->z + (to->z - from->z) * fraction;
    if (z < 12.78f || z > 14.2f) return FALSE;
    float y = from->y + (to->y - from->y) * fraction;
    return fabsf(y + 18.34f) <= 0.65f || fabsf(y + 10.26f) <= 0.65f;
}

/* Check both sides of the route and sample its floor so a line through
 * open air, a railing or a ledge does not count as a walkable segment. */
static BOOL bot_walkable_segment(const void *world, const void *ignore,
                                 const BotVector *from, const BotVector *to, BOOL host_route) {
    float distance = bot_ground_distance(from, to);
    float rise = to->y - from->y;
    float max_rise = host_route ? fminf(5.0f, distance * 0.72f) : fminf(2.0f, distance * 0.4f);
    if (distance < 0.65f || distance > 12.0f || fabsf(rise) > max_rise) return FALSE;
    if (bot_crosses_intervention_obstruction(from, to) || bot_cuts_divided_passage(from, to) ||
        bot_crosses_prisoners_corner(from, to) ||
        bot_cuts_prisoners_spiral(from, to)) return FALSE;
    float dx = (to->x - from->x) / distance;
    float dz = (to->z - from->z) / distance;
    float length = hypotf(distance, rise);
    BotVector direction = {dx * distance / length, rise / length, dz * distance / length, 0.0f};
    float clearance = 0.34f;
    /* At the upper bend on Prisoners II, the angled wall clears the usual
     * probes but catches the side of the actor on the diagonal shortcut. */
    if (bot_ctf_match && !strcmp(bot_match_map, "M_CTF1") &&
        fabsf(from->y - 0.35f) <= 0.35f && fabsf(to->y - 0.35f) <= 0.35f &&
        bot_crosses_rectangle(from, to, 56.10f, 57.50f, 52.10f, 53.20f)) clearance = 0.60f;
    for (int side = -1; side <= 1; side += 2) {
        float offset = clearance * side;
        BotVector ray = {from->x + dz * offset, from->y + 0.7f, from->z - dx * offset, 1.0f};
        if (bot_trace_native(&direction, world, 7, &ray, length, ignore, NULL)) return FALSE;
    }
    const BotVector down = {0.0f, -1.0f, 0.0f, 0.0f};
    unsigned samples = (unsigned)ceilf(distance / (host_route ? 0.8f : 1.4f));
    for (unsigned i = 1; i <= samples; ++i) {
        float fraction = (float)i / (float)samples;
        BotVector ray = {from->x + (to->x - from->x) * fraction, from->y + rise * fraction + 0.8f,
                         from->z + (to->z - from->z) * fraction, 1.0f};
        BotRayHit floor;
        if (!bot_trace_native(&down, world, 5, &ray, 1.45f, ignore, &floor) ||
            bot_unsafe_nav_floor(&floor.position)) return FALSE;
    }
    return TRUE;
}

static BOOL bot_walkable(const void *world, const void *ignore, const BotVector *from, const BotVector *to) {
    return bot_walkable_segment(world, ignore, from, to, FALSE);
}

/* Bot jumps rise about 0.34 units. Leave room for the actor to clear a low
 * lip while descending, with supported floor across the landing width. */
static BOOL bot_can_jump_obstacle(const void *world, const void *ignore,
                                  const BotVector *position, float dx, float dz, BotVector *landing) {
    const BotVector forward = {dx, 0.0f, dz, 0.0f};
    const BotVector up = {0.0f, 1.0f, 0.0f, 0.0f};
    const BotVector down = {0.0f, -1.0f, 0.0f, 0.0f};
    BotVector ray = *position;
    ray.y += 0.11f;
    if (!bot_trace_native(&forward, world, 7, &ray, 0.85f, ignore, NULL)) return FALSE;

    const float clearance = 0.22f, reach = 1.35f;
    const BotVector end = {position->x + dx * reach, position->y, position->z + dz * reach, 1.0f};
    for (int side = -1; side <= 1; ++side) {
        ray = (BotVector){position->x + 0.34f * side * dz, position->y + clearance,
                          position->z - 0.34f * side * dx, 1.0f};
        if (bot_trace_native(&forward, world, 7, &ray, reach + 0.34f, ignore, NULL)) return FALSE;
        for (int i = 0; i <= 2; ++i) {
            BotVector headroom = {ray.x + dx * reach * 0.5f * i, ray.y,
                                  ray.z + dz * reach * 0.5f * i, 1.0f};
            if (bot_trace_native(&up, world, 7, &headroom, 1.4f, ignore, NULL)) return FALSE;
        }
        ray.x += dx * reach;
        ray.z += dz * reach;
        BotRayHit floor;
        if (!bot_trace_native(&down, world, 5, &ray, 0.4f, ignore, &floor) ||
            fabsf(floor.position.y - position->y) > 0.15f || bot_unsafe_nav_floor(&floor.position)) return FALSE;
    }
    *landing = end;
    return TRUE;
}

static float bot_detour_revisit_cost(const Bot *bot, const BotVector *candidate) {
    float cost = 0.0f;
    for (unsigned i = 0; i < bot->detour_count; ++i) {
        const BotVector *previous = &bot->detour_history[i];
        if (fabsf(candidate->y - previous->y) >= 1.0f) continue;
        float distance = bot_ground_distance(candidate, previous);
        cost += fmaxf(0.0f, 2.2f - distance) * 2.0f;
    }
    return cost;
}

static BOOL bot_recently_blocked(const Bot *bot, const BotVector *position,
                                 const BotVector *goal, DWORD now) {
    float distance = bot_ground_distance(position, goal);
    if (!bot_use_detour_history || distance < 0.01f) return FALSE;
    for (unsigned i = 0; i < BOT_BLOCKED_MOVES; ++i) {
        const BotBlockedMove *move = &bot->blocked_moves[i];
        if (!move->time || now - move->time > 8000 ||
            fabsf(position->y - move->origin.y) > 0.8f ||
            bot_ground_distance(position, &move->origin) > 1.75f) continue;
        float alignment = (goal->x - position->x) * move->dx + (goal->z - position->z) * move->dz;
        if (alignment > distance * 0.89f) return TRUE;
    }
    return FALSE;
}

static const BotVector *bot_host_route_goal(Bot *bot, const void *world, const void *ignore,
                                          const BotVector *position, DWORD now) {
    unsigned previous_goal = bot->host_route_goal_step;
    if (previous_goal && bot_host_route_total - previous_goal < bot_host_route_count) {
        const BotVector *point = &bot_host_route[(previous_goal - 1) % BOT_HOST_ROUTE_LENGTH];
        if (bot_ground_distance(position, point) <= 0.85f && fabsf(position->y - point->y) <= 0.65f)
            bot->host_route_step = previous_goal;
    }
    for (unsigned offset = 0; offset < bot_host_route_count; ++offset) {
        unsigned step = bot_host_route_total - offset;
        if (step <= bot->host_route_step) break;
        const BotVector *point = &bot_host_route[(step - 1) % BOT_HOST_ROUTE_LENGTH];
        if (bot_ground_distance(position, point) <= 0.85f && fabsf(position->y - point->y) <= 0.65f) {
            bot->host_route_step = step;
            break;
        }
        /* Known host footsteps can lead down slopes steeper than a free detour. */
        if (!bot_recently_blocked(bot, position, point, now) &&
            bot_walkable_segment(world, ignore, position, point, TRUE)) {
            bot->host_route_goal_step = step;
            return point;
        }
    }
    bot->host_route_goal_step = 0;
    return NULL;
}

static BOOL bot_find_detour(Bot *bot, const void *world, const void *ignore,
                            const BotVector *position, const BotVector *objective, DWORD now) {
    static const float turns[] = {
        0.52f, -0.52f, 0.96f, -0.96f, 1.4f, -1.4f, 1.9f, -1.9f,
        0.0f, 2.35f, -2.35f, 2.75f, -2.75f, 3.14159265f,
    };
    float heading = atan2f(objective->x - position->x, objective->z - position->z);
    float best = bot_use_detour_history ? HUGE_VALF : bot_ground_distance(position, objective) + 1.0f;
    unsigned turn_count = bot_use_detour_history ? sizeof(turns) / sizeof(*turns) : 8;
    BOOL found = FALSE;
    const BotVector down = {0.0f, -1.0f, 0.0f, 0.0f};
    const float strides[] = {1.8f, 1.0f};
    for (unsigned stride = 0; stride < (bot_use_detour_history ? 2u : 1u) && !found; ++stride) {
        float length = strides[stride];
        for (unsigned i = 0; i < turn_count; ++i) {
            float angle = heading + turns[i];
            BotVector probe = {position->x + length * sinf(angle), position->y + 0.85f,
                               position->z + length * cosf(angle), 1.0f};
            if (bot_recently_blocked(bot, position, &probe, now)) continue;
            BotRayHit floor;
            if (!bot_trace_native(&down, world, 5, &probe, 1.45f, ignore, &floor)) continue;
            BotVector candidate = floor.position;
            candidate.w = 1.0f;
            if (!bot_walkable(world, ignore, position, &candidate)) continue;
            float cost = bot_ground_distance(&candidate, objective);
            if (bot_walkable(world, ignore, &candidate, objective)) {
                cost -= 1.8f;
            } else if (bot_use_detour_history) {
                /* A corridor may run away from the target before turning toward it. */
                cost = hypotf(cost, (candidate.y - objective->y) * 2.0f);
                cost += bot_detour_revisit_cost(bot, &candidate);
            }
            if (cost >= best) continue;
            best = cost;
            bot->goal = candidate;
            found = TRUE;
        }
    }
    if (found && bot_use_detour_history) {
        unsigned last = (bot->detour_next + BOT_DETOUR_HISTORY - 1) % BOT_DETOUR_HISTORY;
        const BotVector *previous = &bot->detour_history[last];
        if (!bot->detour_count || bot_ground_distance(position, previous) >= 0.9f ||
            fabsf(position->y - previous->y) >= 0.7f) {
            bot->detour_history[bot->detour_next] = *position;
            bot->detour_next = (bot->detour_next + 1) % BOT_DETOUR_HISTORY;
            if (bot->detour_count < BOT_DETOUR_HISTORY) ++bot->detour_count;
        }
    }
    return found;
}

typedef struct {
    const BotVector *points;
    int count, upper_floor;
    const char *name;
} BotRamp;

/* These are bidirectional floor links sampled against Prisoners' collision. */
static const BotVector bot_west_upper[] = {
    {-9, 0.26f, 30, 1}, {-9, -0.53f, 27, 1}, {-6, -1.75f, 24, 1}, {-6, -2.74f, 21, 1},
    {-6, -3.61f, 18, 1}, {-3, -4.23f, 15, 1}, {0, -5.16f, 12, 1}, {0, -5.64f, 9, 1},
};
static const BotVector bot_east_upper[] = {
    {75, 0.30f, 36, 1}, {75, -0.72f, 39, 1}, {75, -1.74f, 42, 1}, {72, -2.90f, 45, 1},
    {72, -3.60f, 48, 1}, {69, -4.42f, 51, 1}, {66, -5.35f, 54, 1},
};
static const BotVector bot_west_lower[] = {
    {-18, -6.08f, 45, 1}, {-19.5f, -6.66f, 46.5f, 1}, {-21, -7.26f, 48, 1},
    {-21, -7.56f, 49.5f, 1}, {-21, -8.16f, 51, 1}, {-21, -8.76f, 52.5f, 1},
    {-19.5f, -9.06f, 52.5f, 1}, {-18, -9.66f, 52.5f, 1}, {-16.5f, -10.26f, 54, 1},
    {-15, -10.86f, 52.5f, 1}, {-15, -11.46f, 51, 1}, {-15, -12.05f, 49.5f, 1},
    {-15, -12.65f, 48, 1}, {-15, -13.25f, 46.5f, 1}, {-16.5f, -13.55f, 46.5f, 1},
    {-18, -14.15f, 46.5f, 1}, {-19.5f, -14.75f, 48, 1}, {-21, -15.35f, 48, 1},
    {-21, -15.65f, 49.5f, 1}, {-21, -16.25f, 51, 1}, {-21, -16.55f, 52.5f, 1},
    {-19.5f, -17.14f, 52.5f, 1}, {-18, -17.74f, 54, 1}, {-16.5f, -18.34f, 52.5f, 1},
    {-15, -18.94f, 52.5f, 1}, {-15, -19.54f, 51, 1}, {-15, -20.14f, 49.5f, 1},
    {-15, -20.74f, 48, 1}, {-15, -21.04f, 46.5f, 1}, {-16.5f, -21.63f, 46.5f, 1},
    {-18, -21.93f, 46.5f, 1},
};
static const BotVector bot_east_lower[] = {
    {84, -6.07f, 18, 1}, {87, -6.96f, 18, 1}, {87, -8.16f, 15, 1}, {87, -9.06f, 12, 1},
    {84, -9.96f, 12, 1}, {81, -10.86f, 12, 1}, {81, -11.75f, 15, 1}, {81, -12.65f, 18, 1},
    {84, -13.85f, 18, 1}, {87, -15.05f, 18, 1}, {87, -15.95f, 15, 1}, {87, -17.14f, 12, 1},
    {84, -18.04f, 12, 1}, {81, -18.94f, 12, 1}, {81, -19.84f, 15, 1}, {81, -20.74f, 18, 1},
    {84, -21.93f, 18, 1},
};
static const BotRamp bot_ramps[] = {
    {bot_west_upper, sizeof(bot_west_upper) / sizeof(*bot_west_upper), 2, "west upper"},
    {bot_east_upper, sizeof(bot_east_upper) / sizeof(*bot_east_upper), 2, "east upper"},
    {bot_west_lower, sizeof(bot_west_lower) / sizeof(*bot_west_lower), 1, "west lower"},
    {bot_east_lower, sizeof(bot_east_lower) / sizeof(*bot_east_lower), 1, "east lower"},
};

static int bot_prisoners_floor(float height) {
    if (height > -3.0f) return 2;
    return height > -14.0f ? 1 : 0;
}

static const BotVector *bot_ramp_goal(Bot *bot, unsigned slot, const BotVector *position,
                                     const BotVector *target) {
    int floor = bot_prisoners_floor(position->y);
    int target_floor = bot_prisoners_floor(target->y);
    int direction = floor > target_floor ? 1 : -1;
    if (bot->ramp && !bot->ramp_entered && (floor == target_floor || direction != bot->ramp_direction)) {
        const BotRamp *ramp = &bot_ramps[bot->ramp - 1];
        logf_("bot %u: abandoned %s ramp approach after target changed floors", slot, ramp->name);
        bot->ramp = 0;
        bot->detour_started = bot->progress_checked = 0;
        bot->has_goal = bot->following_trail = FALSE;
    }

    if (bot->ramp) {
        const BotRamp *ramp = &bot_ramps[bot->ramp - 1];
        const BotVector *point = &ramp->points[bot->ramp_step];
        if (bot_ground_distance(position, point) > 0.85f || fabsf(position->y - point->y) > 0.65f) return point;
        bot->ramp_entered = TRUE;
        bot->ramp_step += bot->ramp_direction;
        bot->detour_started = 0;
        bot->progress_checked = 0;
        if (bot->ramp_step >= 0 && bot->ramp_step < ramp->count) return &ramp->points[bot->ramp_step];
        logf_("bot %u: cleared %s ramp %s at %.2f %.2f %.2f", slot, ramp->name,
              bot->ramp_direction < 0 ? "up" : "down", position->x, position->y, position->z);
        bot->ramp = 0;
        bot->ramp_entered = FALSE;
    }

    if (floor == target_floor || fabsf(position->y - target->y) < 2.0f) return NULL;
    int upper_floor = floor + (direction == -1);
    float best_cost = HUGE_VALF;
    for (unsigned index = 0; index < sizeof(bot_ramps) / sizeof(*bot_ramps); ++index) {
        const BotRamp *ramp = &bot_ramps[index];
        if (ramp->upper_floor != upper_floor) continue;
        int entrance = direction > 0 ? 0 : ramp->count - 1;
        int exit = ramp->count - entrance - 1;
        /* When already on the slope, join it at a nearby point on the same height. */
        for (int step = 0; step < ramp->count; ++step) {
            const BotVector *point = &ramp->points[step];
            float approach = bot_ground_distance(position, point);
            float rise = fabsf(position->y - point->y);
            if (step != entrance && (approach > 5.0f || rise > 0.9f)) continue;
            float cost = approach + rise * 3.0f + 0.6f * bot_ground_distance(&ramp->points[exit], target);
            if (cost >= best_cost) continue;
            best_cost = cost;
            bot->ramp = index + 1;
            bot->ramp_step = step;
        }
    }
    if (!bot->ramp) return NULL;
    bot->ramp_direction = direction;
    bot->detour_started = 0;
    bot->progress_checked = 0;
    const BotRamp *ramp = &bot_ramps[bot->ramp - 1];
    logf_("bot %u: taking %s ramp %s", slot, ramp->name, direction < 0 ? "up" : "down");
    return &ramp->points[bot->ramp_step];
}

static void bot_plan_pursuit(Bot *bot, unsigned slot, const void *world, const void *ignore, const BotVector *position,
                             const BotVector *player, BOOL visible, BOOL waypoint, DWORD now) {
    BOOL stalled = FALSE;
    if (!bot->progress_checked || now - bot->progress_checked >= 800) {
        stalled = bot->has_goal && bot->progress_checked && bot_ground_distance(position, &bot->goal) > 0.45f &&
                  bot_ground_distance(position, &bot->progress_position) < 0.27f;
        bot->progress_position = *position;
        bot->progress_checked = now;
    }
    if (bot->detour_started && !stalled && now - bot->detour_started < 1800 &&
        bot_ground_distance(position, &bot->goal) > 0.38f) return;
    BotVector previous_goal = bot->goal;
    bot->detour_started = 0;
    BOOL followed_trail = bot->following_trail;
    bot->has_goal = bot->following_trail = FALSE;
    float distance = bot_ground_distance(position, player);
    if (!waypoint && visible && distance <= 5.6f) {
        if (followed_trail) logf_("bot %u: reached firing range after following trail", slot);
        return;
    }
    if (stalled && bot_use_detour_history) {
        float length = bot_ground_distance(position, &previous_goal);
        bot->blocked_moves[bot->blocked_next] = (BotBlockedMove){
            *position, (previous_goal.x - position->x) / length, (previous_goal.z - position->z) / length, now,
        };
        bot->blocked_next = (bot->blocked_next + 1) % BOT_BLOCKED_MOVES;
        logf_("bot %u: blocked at %.2f %.2f %.2f toward %.2f %.2f %.2f", slot,
              position->x, position->y, position->z, previous_goal.x, previous_goal.y, previous_goal.z);
    }
    if (bot->following_host_route && !bot_recently_blocked(bot, position, player, now)) {
        bot->goal = *player;
        bot->has_goal = TRUE;
        return;
    }
    if (stalled && bot_find_detour(bot, world, ignore, position, bot_use_detour_history ? player : &previous_goal, now)) {
        bot->has_goal = bot->following_trail = TRUE;
        bot->detour_started = now;
        logf_("bot %u: steering around obstruction toward %.2f %.2f %.2f", slot, bot->goal.x, bot->goal.y, bot->goal.z);
        return;
    }
    if ((visible || waypoint) && distance >= 0.65f) {
        float extent = fminf(distance - (waypoint ? 0.0f : 4.5f), 10.0f) / distance;
        BotVector direct = {position->x + (player->x - position->x) * extent,
                            position->y + (player->y - position->y) * extent,
                            position->z + (player->z - position->z) * extent, 1.0f};
        if (!bot_recently_blocked(bot, position, &direct, now) &&
            bot_walkable_segment(world, ignore, position, &direct, waypoint && bot->roaming)) {
            bot->goal = direct;
            bot->has_goal = TRUE;
            if (followed_trail) logf_("bot %u: resumed direct pursuit", slot);
            return;
        }
    }
    for (unsigned i = 0; !waypoint && i < bot->trail_count; ++i) {
        const BotVector *point = &bot->trail[(bot->trail_next + BOT_TRAIL_LENGTH - i - 1) % BOT_TRAIL_LENGTH];
        if (bot_recently_blocked(bot, position, point, now) || !bot_walkable(world, ignore, position, point)) continue;
        bot->goal = *point;
        bot->has_goal = bot->following_trail = TRUE;
        if (!followed_trail) logf_("bot %u: following trail toward %.2f %.2f %.2f", slot, point->x, point->y, point->z);
        return;
    }
    float detour_range = bot_team_match ? 55.0f : 14.0f;
    if ((waypoint || distance <= detour_range) && (bot_use_detour_history || fabsf(player->y - position->y) < 1.5f) &&
        bot_find_detour(bot, world, ignore, position, player, now)) {
        bot->has_goal = bot->following_trail = TRUE;
        bot->detour_started = now;
        logf_("bot %u: taking a detour toward %.2f %.2f %.2f", slot, bot->goal.x, bot->goal.y, bot->goal.z);
        return;
    }
    if (followed_trail) logf_("bot %u: no walkable trail segment", slot);
}

static BOOL bot_strafe_path(const void *world, const void *ignore, const BotVector *from, const BotVector *to) {
    if (!bot_walkable_segment(world, ignore, from, to, TRUE)) return FALSE;
    float length = bot_ground_distance(from, to);
    float right_x = (to->z - from->z) * 0.34f / length;
    float right_z = (from->x - to->x) * 0.34f / length;
    const BotVector down = {0.0f, -1.0f, 0.0f, 0.0f};
    unsigned samples = (unsigned)ceilf(length / 0.8f);
    for (unsigned sample = 1; sample <= samples; ++sample) {
        float fraction = (float)sample / (float)samples;
        for (int side = -1; side <= 1; side += 2) {
            BotVector start = {
                from->x + (to->x - from->x) * fraction + side * right_x,
                from->y + 0.55f,
                from->z + (to->z - from->z) * fraction + side * right_z, 1.0f
            };
            if (!bot_trace_native(&down, world, 5, &start, 1.05f, ignore, NULL)) return FALSE;
        }
    }
    return TRUE;
}

static BOOL bot_plan_strafe(Bot *bot, unsigned slot, const void *world, const void *ignore,
                            const BotVector *position, const BotVector *enemy, DWORD now, BOOL start) {
    float range = bot_ground_distance(position, enemy);
    if (range < 2.0f || range > 22.0f || fabsf(enemy->y - position->y) > 1.15f) {
        bot->strafe_started = 0;
        return FALSE;
    }
    if (bot->strafe_started) {
        if (now - bot->strafe_started < 900 &&
            bot_strafe_path(world, ignore, position, &bot->goal)) return TRUE;
        bot->strafe_started = 0;
        return FALSE;
    }
    if (!start || (bot->next_strafe && (LONG)(now - bot->next_strafe) < 0)) return FALSE;

    bot->next_strafe = now + 600 + (now + 317 * slot) % 450;
    float side = ((now >> 4) + slot) % 2 ? 1.0f : -1.0f;
    for (unsigned attempt = 0; attempt < 2; ++attempt, side = -side) {
        float side_x = (enemy->z - position->z) * side / range;
        float side_z = (position->x - enemy->x) * side / range;
        BotVector goal = *position;
        goal.x += 2.8f * side_x;
        goal.z += 2.8f * side_z;
        /* Reserve enough floor beyond the goal for the bot to come to a stop. */
        BotVector clearance = goal;
        clearance.x += 0.45f * side_x;
        clearance.z += 0.45f * side_z;
        if (!bot_strafe_path(world, ignore, position, &clearance)) {
            goal.x -= 1.5f * side_x;
            goal.z -= 1.5f * side_z;
            clearance.x -= 1.5f * side_x;
            clearance.z -= 1.5f * side_z;
            if (!bot_strafe_path(world, ignore, position, &clearance)) continue;
        }
        bot->goal = goal;
        bot->has_goal = TRUE;
        bot->following_trail = FALSE;
        bot->detour_started = bot->progress_checked = 0;
        bot->strafe_started = now;
        logf_("bot %u: strafing %s at %.2f %.2f %.2f", slot, side > 0.0f ? "right" : "left",
              position->x, position->y, position->z);
        return TRUE;
    }
    return FALSE;
}

enum { BOT_FLAG_DROPPED = 2, BOT_FLAG_HOME = 4, BOT_FLAG_CARRIED = 5 };

static unsigned char *bot_ctf_flag(unsigned team) {
    const unsigned char *stats = *(const unsigned char *const *)0x007be83c;
    unsigned char *flag = stats ? bot_pointer(stats, 0x2a8 + 0xc * team) : NULL;
    return flag && bot_word(flag, 0) == 0x0068183c ? flag : NULL;
}

static BotVector bot_ctf_floor(const void *world, const unsigned char *flag, const BotVector *point) {
    BotVector start = *point;
    start.y += 0.3f;
    const BotVector down = {0.0f, -1.0f, 0.0f, 0.0f};
    BotRayHit ground;
    if (bot_trace_native(&down, world, 5, &start, 4.0f, flag + 4, &ground)) return ground.position;
    return *point;
}

#include "fw_bot_roam.inc"

/* The native host pickup handler takes the flag in EBX and the actor in EDX. */
__attribute__((naked, noinline)) static void bot_ctf_touch(void *flag, void *actor, DWORD action) {
    __asm__(".intel_syntax noprefix\n"
            "push ebx\n"
            "mov ebx, dword ptr [esp+8]\n"
            "mov edx, dword ptr [esp+12]\n"
            "mov ecx, dword ptr [esp+16]\n"
            "mov eax, 0x004c7570\n"
            "call eax\n"
            "pop ebx\n"
            "ret\n"
            ".att_syntax prefix\n");
}

static void bot_ctf_drop(unsigned slot, unsigned char *actor) {
    if (!bot_ctf_match || !actor) return;
    unsigned char *flag = bot_ctf_flag(1 - bot_teams[slot]);
    if (flag && bot_word(flag, 0x124) == BOT_FLAG_CARRIED && bot_pointer(flag, 0x15c) == actor) {
        /* This is the same immediate drop action the host uses when a carrier leaves. */
        ((BotCollectPickup)0x004c7d90)(flag, actor, 4);
        logf_("bot %u: dropped the flag", slot);
    }
}

static unsigned bot_ctf_choose_escort(unsigned team, const unsigned char *carrier) {
    const BotVector *point = bot_alive(carrier) ? (const BotVector *)bot_pointer(carrier, 0x44) : NULL;
    if (!point) return 0;
    unsigned available = 0, nearest = 0;
    float best = HUGE_VALF;
    for (unsigned slot = 1; slot <= bot_match_count; ++slot) {
        const unsigned char *actor = bot_participants[slot];
        if (bot_teams[slot] != team || actor == carrier || !bot_alive(actor)) continue;
        const BotVector *position = (const BotVector *)bot_pointer(actor, 0x44);
        if (!position) continue;
        ++available;
        float cost = bot_ground_distance(position, point) + 2.0f * fabsf(position->y - point->y);
        /* Keep the same escort unless another bot is substantially closer. */
        if (slot == bot_ctf_escorts[team]) cost -= 8.0f;
        if (cost >= best) continue;
        nearest = slot;
        best = cost;
    }
    return available >= 2 ? nearest : 0;
}

static void bot_ctf_update_escorts(void) {
    const unsigned char *flags[2] = {bot_ctf_flag(0), bot_ctf_flag(1)};
    BOOL both_carried = flags[0] && flags[1] &&
                        bot_word(flags[0], 0x124) == BOT_FLAG_CARRIED && bot_word(flags[1], 0x124) == BOT_FLAG_CARRIED;
    for (unsigned team = 0; team < 2; ++team) {
        const unsigned char *carrier = both_carried ? bot_pointer(flags[1 - team], 0x15c) : NULL;
        unsigned escort = bot_ctf_choose_escort(team, carrier);
        if (escort && escort != bot_ctf_escorts[team])
            logf_("bot %u: escorting flag carrier in slot %lu", escort, bot_word(carrier, 0x120));
        bot_ctf_escorts[team] = escort;
    }
}

static BOOL bot_ctf_objective(unsigned slot, unsigned char *actor, const BotVector *position,
                              const void *world, BotVector *goal) {
    unsigned team = bot_teams[slot];
    unsigned char *home = bot_ctf_flag(team), *enemy = bot_ctf_flag(1 - team);
    if (!home || !enemy) return FALSE;
    DWORD home_state = bot_word(home, 0x124), enemy_state = bot_word(enemy, 0x124);
    const unsigned char *friendly_carrier = enemy_state == BOT_FLAG_CARRIED ? bot_pointer(enemy, 0x15c) : NULL;
    BOOL carrying = friendly_carrier == actor;
    if (!carrying && home_state == BOT_FLAG_CARRIED && slot == bot_ctf_escorts[team] && bot_alive(friendly_carrier)) {
        const BotVector *point = (const BotVector *)bot_pointer(friendly_carrier, 0x44);
        if (point) {
            BotVector eyes = {position->x, position->y + 0.8f, position->z, 1};
            BotVector carrier_eyes = {point->x, point->y + 0.8f, point->z, 1};
            BOOL nearby = bot_ground_distance(position, point) < 4.5f && fabsf(position->y - point->y) < 1.0f &&
                          bot_visible(world, &eyes, &carrier_eyes, actor + 4, friendly_carrier + 4);
            *goal = nearby ? *position : *point;
            return TRUE;
        }
    }
    unsigned char *target = carrying || home_state == BOT_FLAG_DROPPED || enemy_state == BOT_FLAG_CARRIED ? home : enemy;
    DWORD state = bot_word(target, 0x124);
    if (target == home && state == BOT_FLAG_CARRIED && !carrying) {
        const unsigned char *carrier = bot_pointer(home, 0x15c);
        const BotVector *point = bot_alive(carrier) ? (const BotVector *)bot_pointer(carrier, 0x44) : NULL;
        if (point) {
            *goal = *point;
            return TRUE;
        }
    }
    const BotVector *point = state == BOT_FLAG_CARRIED ?
                             (const BotVector *)(target + 0x160) : (const BotVector *)bot_pointer(target, 0x44);
    if (!point) return FALSE;
    *goal = bot_ctf_floor(world, target, point);

    BotVector eyes = {position->x, position->y + 0.8f, position->z, 1};
    BotVector contact = {goal->x, goal->y + 0.8f, goal->z, 1};
    if ((state == BOT_FLAG_HOME || state == BOT_FLAG_DROPPED) &&
        bot_ground_distance(position, goal) < 1.35f && fabsf(position->y - goal->y) < 0.9f &&
        (bot_ground_distance(position, goal) < 0.1f || bot_visible(world, &eyes, &contact, actor + 4, target + 4))) {
        unsigned char action = ((unsigned char (__attribute__((thiscall)) *)(void *, unsigned))0x004c7ce0)(target, slot);
        if (action != 1) {
            bot_ctf_touch(target, actor, action);
            if (bot_word(enemy, 0x124) == BOT_FLAG_CARRIED && bot_pointer(enemy, 0x15c) == actor && !carrying)
                logf_("bot %u: took the enemy flag", slot);
            else if (carrying && bot_word(enemy, 0x124) == BOT_FLAG_HOME)
                logf_("bot %u: captured the enemy flag", slot);
            else if (target == home && state == BOT_FLAG_DROPPED && bot_word(home, 0x124) == BOT_FLAG_HOME)
                logf_("bot %u: returned its team's flag", slot);
        }
    }
    return TRUE;
}

static BOOL bot_spawn_occupied(const BotVector *position, unsigned slot) {
    for (unsigned other = 0; other <= bot_match_count; ++other) {
        const unsigned char *actor = bot_participants[other];
        if (other == slot || !bot_alive(actor)) continue;
        const BotVector *point = (const BotVector *)bot_pointer(actor, 0x44);
        if (point && (!bot_team_match || fabsf(position->y - point->y) < 1.5f) &&
            bot_ground_distance(position, point) < 3.5f) return TRUE;
    }
    return FALSE;
}

static const BotVector *bot_spawn_marker(const unsigned char *point, DWORD team) {
    if (!point || bot_word(point, 0) != 0x00681734) return NULL;
    const unsigned char *record = bot_pointer(point, 0xa0);
    if (!record || bot_word(record, 0) != 0xbd || bot_word(record, 0xc) != team) return NULL;
    return (const BotVector *)(record + 0x10);
}

static const BotVector *bot_choose_separated_spawn(const unsigned char *mission, BotMap map, unsigned slot, DWORD team) {
    const unsigned char *const *points = (const unsigned char *const *)bot_pointer(mission, 0xc8);
    const void *world = bot_pointer(mission, 0x14);
    DWORD count = bot_word(mission, 0x90);
    if (!points || !world || count > 64) return NULL;

    const BotVector *best = NULL;
    float best_score = -HUGE_VALF;
    for (DWORD i = 0; i < count; ++i) {
        const BotVector *position = bot_spawn_marker(points[i], team);
        if (!position || bot_spawn_occupied(position, slot)) continue;
        const BotVector chest = {position->x, position->y + 1.15f, position->z, 1};
        float distance = HUGE_VALF, host_distance = HUGE_VALF;
        BOOL exposed = FALSE;
        for (unsigned other = 0; other <= bot_match_count; ++other) {
            const unsigned char *actor = bot_participants[other];
            if (other == slot || (bot_team_match && bot_teams[other] == team) || !bot_alive(actor)) continue;
            const BotVector *opponent = (const BotVector *)bot_pointer(actor, 0x44);
            if (!opponent) continue;
            float range = hypotf(bot_ground_distance(position, opponent), position->y - opponent->y);
            distance = fminf(distance, range);
            if (!other) host_distance = range;
            if (!exposed && range < 35.0f) {
                BotVector eyes = {opponent->x, opponent->y + 1.15f, opponent->z, 1};
                exposed = bot_visible(world, &eyes, &chest, actor + 4, NULL);
            }
        }
        if (!isfinite(distance)) distance = 48.0f;
        /* Stock Deathmatch markers can be spread across a much larger area. */
        float separation = bot_team_match ? fminf(distance, 48.0f) :
                           fminf(distance, 26.0f) - fmaxf(0.0f, distance - 32.0f) * 0.5f;
        float score = separation - (exposed ? (bot_team_match ? 16.0f : 8.0f) : 0.0f) -
                      (position == bots[slot].last_respawn ? 6.0f : 0.0f);
        BOOL divided_start = map == BOT_MAP_DIVIDED && !bots[slot].died;
        if (divided_start) {
            /* Leave the host room clear when the round starts or a bot joins. */
            score += 0.5f * fminf(host_distance, 48.0f);
            if (host_distance < 16.0f) score -= 70.0f;
        }
        if ((map != BOT_MAP_DIVIDED || divided_start) && bot_nav_count &&
            !bot_nav_nearest(world, NULL, position, bot_nav_count))
            score -= 80.0f; /* Prefer a marker from which the bot can rejoin play. */
        if (score <= best_score) continue;
        best_score = score;
        best = position;
    }
    return best;
}

static const BotVector *bot_choose_spawn(const unsigned char *mission, const BotVector *player,
                                         const void *player_transform, unsigned slot,
                                         DWORD team, BOOL require_visible) {
    unsigned char *const *points = (unsigned char *const *)bot_pointer(mission, 0xc8);
    const void *world = bot_pointer(mission, 0x14);
    const BotVector *closest = NULL;
    float best_cost = 1.0e12f;
    BOOL team_spawn = team != (DWORD)-1;
    DWORD count = bot_word(mission, 0x90);
    if (!points || !world || !count || count > 64) return NULL;

    BotVector player_chest = {player->x, player->y + 1.15f, player->z, 1.0f};

    for (DWORD i = 0; i < count; ++i) {
        const BotVector *position = bot_spawn_marker(points[i], team);
        if (!position) continue;
        float dx = position->x - player->x;
        float dy = position->y - player->y;
        float dz = position->z - player->z;
        float distance = dx * dx + dy * dy + dz * dz;
        /* Nearby team points on the same level make it easier to regroup. */
        float cost = distance + (team_spawn ? 4.0f * dy * dy : 0.0f);
        if (!(distance > (team_spawn ? 12.25f : 36.0f) && cost < best_cost)) continue;
        if (bot_spawn_occupied(position, slot)) continue;
        BotVector spawn_chest = {position->x, position->y + 1.15f, position->z, 1.0f};
        if (require_visible && (distance >= 35.0f * 35.0f ||
            !bot_visible(world, &spawn_chest, &player_chest, NULL, player_transform))) continue;
        best_cost = cost;
        closest = position;
    }
    return closest;
}

/* Look for clear floor in the anchor's room, leaving room between bots. */
static BOOL bot_choose_nearby_floor(const void *world, const BotVector *player,
                                    const void *player_transform,
                                    unsigned slot, BotVector *spawn) {
    const BotVector *facing = (const BotVector *)((const unsigned char *)player_transform + 0x20);
    float heading = atan2f(facing->x, facing->z);
    BotVector eyes = {player->x, player->y + 1.15f, player->z, 1.0f};
    const BotVector down = {0.0f, -1.0f, 0.0f, 0.0f};
    for (unsigned side = 0; side < 8; ++side) {
        float angle = heading + (float)(side + 2 * (slot - 1)) * 0.7853981634f;
        BotVector candidate = {eyes.x + 6.0f * sinf(angle), eyes.y, eyes.z + 6.0f * cosf(angle), 1.0f};
        if (bot_spawn_occupied(&candidate, slot)) continue;
        if (!bot_visible(world, &eyes, &candidate, player_transform, NULL)) continue;
        BotRayHit floor;
        if (!bot_trace_native(&down, world, 5, &candidate, 2.4f, player_transform, &floor)) continue;
        if (fabsf(floor.position.y - player->y) > 0.45f) continue;
        *spawn = floor.position;
        spawn->w = 1.0f;
        return TRUE;
    }
    return FALSE;
}

static float bot_aim_sample(Bot *bot) {
    bot->aim_random = bot->aim_random * 1664525u + 1013904223u;
    return (bot->aim_random >> 8) * (1.0f / 16777216.0f);
}

static BOOL bot_try_grenade(Bot *bot, unsigned slot, unsigned char *actor, const unsigned char *motion,
                            const unsigned char *weapon, const void *world, const BotVector *position,
                            const unsigned char *opponent, const BotVector *chest, DWORD now) {
    if (bot_team_match || !bot_word(actor, 0x1b8) || (bot->last_grenade && now - bot->last_grenade < 9000))
        return FALSE;
    /* A Pulse Carbine takes the native launcher path, which uses its own aim. */
    if (bot_weapon_kind(weapon) == 0x66 || !bot_pointer(motion, 0x598)) return FALSE;
    unsigned char *grenades = bot_pointer(actor, 0x18c);
    if (!grenades || bot_pointer(grenades, 8) != actor ||
        bot_word(grenades, 0xd98) || *(const float *)(grenades + 4) > 0.0f) return FALSE;

    BotVector origin = {position->x, position->y + 1.35f, position->z, 1.0f};
    float dx = chest->x - origin.x, dz = chest->z - origin.z;
    float distance = hypotf(dx, dz), height = chest->y - origin.y;
    float tick = *(const float *)0x0069d644;
    if (distance < 10.0f || distance > 18.0f || fabsf(height) > 2.25f ||
        !(tick >= 0.004f && tick <= 0.06f)) return FALSE;

    /* The engine launches at about 25 units per second and subtracts 0.3
     * vertical velocity per update. Allow for drag when estimating travel time. */
    float flight = distance / 23.0f;
    float drop = 0.15f / tick * flight * flight;
    float rise = height + drop;
    if (rise > distance * 0.5f) return FALSE;
    BotVector previous = origin;
    for (unsigned step = 1; step <= 5; ++step) {
        float fraction = step * 0.2f;
        BotVector point = {origin.x + dx * fraction, origin.y + (rise - drop * fraction) * fraction,
                           origin.z + dz * fraction, 1.0f};
        if (!bot_visible(world, &previous, &point, actor + 4, step == 5 ? opponent + 4 : NULL)) return FALSE;
        previous = point;
    }

    float inverse_length = 1.0f / hypotf(distance, rise);
    BotVector forward = {dx * inverse_length, rise * inverse_length, dz * inverse_length, 0.0f};
    BotVector right = {dz / distance, 0.0f, -dx / distance, 0.0f};
    BotVector up = {right.z * forward.y, right.x * forward.z - right.z * forward.x,
                    -right.x * forward.y, 0.0f};
    _Alignas(16) BotShotTransform transform = {right, up, forward, origin};
    ((GrenadeLaunch)0x0049f4a0)(grenades, &transform);
    if (!bot_word(grenades, 0xd98)) return FALSE;
    /* The projectile routine is shared with replicated throws and leaves ammo to its caller. */
    DWORD ammo = bot_word(actor, 0x1b8) - 1;
    *(DWORD *)(actor + 0x1b8) = ammo;
    bot->last_grenade = bot->last_shot = now;
    bot->burst_rounds = 0;
    logf_("bot %u: threw grenade at %.2f %.2f %.2f, %lu remaining", slot, chest->x, chest->y, chest->z, ammo);
    return TRUE;
}

static BOOL bot_rocket_clear(unsigned slot, const void *world, const void *ignore,
                             const BotVector *origin, const BotVector *forward, const BotVector *impact) {
    const float clearance = 12.0f;
    BotVector clear_point = {origin->x + clearance * forward->x, origin->y + clearance * forward->y,
                             origin->z + clearance * forward->z, 1.0f};
    if (!bot_visible(world, origin, &clear_point, ignore, NULL)) return FALSE;
    if (!bot_team_match) return TRUE;

    for (unsigned ally = 0; ally <= BOT_COUNT; ++ally) {
        if (ally == slot || bot_teams[ally] != bot_teams[slot] || !bot_alive(bot_participants[ally])) continue;
        const BotVector *point = (const BotVector *)bot_pointer(bot_participants[ally], 0x44);
        if (point && hypotf(bot_ground_distance(impact, point), impact->y - point->y - 1.15f) < clearance)
            return FALSE;
    }
    return TRUE;
}

static void bot_engage(Bot *bot, unsigned slot, unsigned char *actor, unsigned char *motion, const BotVector *position,
                       const unsigned char *opponent, const void *world, DWORD now, BOOL moving) {
    const BotVector *player = opponent ? (const BotVector *)bot_pointer(opponent, 0x44) : NULL;
    DWORD weapon_slot = bot_word(actor, 0x188);
    unsigned char *weapon = weapon_slot < 5 ? bot_pointer(actor, 0x174 + 4 * weapon_slot) : NULL;
    if (!weapon || bot_pointer(weapon, 0x124) != actor) return;
    DWORD vtable = bot_word(weapon, 0);
    /* A pending switch uses a real slot. The engine clears it to -1 once equipped. */
    if (vtable == 0x00681014) {
        DWORD pending_slot = bot_word(actor, 0x184);
        if (pending_slot < 5 && pending_slot != weapon_slot) return;
    }
    BOOL shotgun = vtable == 0x006804bc;
    BOOL bolter = vtable == 0x0067f794;
    BOOL rocket = vtable == 0x006802dc;
    BOOL single_round = shotgun || bolter || rocket || vtable == 0x00680694 || vtable == 0x00681014;
    DWORD fire = 0;
    unsigned primary_interval_offset = 0x80;
    const char *weapon_name;
    switch (vtable) {
        case 0x00680c44:
            fire = 0x004afbe0;
            weapon_name = "Pulse Carbine";
            break;
        case 0x00680e3c:
            fire = 0x004b12d0;
            weapon_name = "Pulse Rifle";
            break;
        case 0x0067f96c:
            fire = 0x004a4f50;
            weapon_name = "Lasgun";
            primary_interval_offset = 0x78;
            break;
        case 0x006804bc:
            fire = 0x004ab9e0;
            weapon_name = "Shotgun";
            primary_interval_offset = 0x40;
            break;
        case 0x0067f794:
            fire = 0x004a3d20;
            weapon_name = "Bolter";
            break;
        case 0x006802dc:
            fire = 0x004aa930;
            weapon_name = "Rocket Launcher";
            primary_interval_offset = 0x88;
            break;
        case 0x00680694:
            fire = 0x004acdb0;
            weapon_name = "Sniper Rifle";
            break;
        case 0x00681014:
            fire = 0x004b29e0;
            weapon_name = "Rail Rifle";
            primary_interval_offset = 0x40;
            break;
        case 0x0067f5a4:
            fire = 0x004a2b40;
            weapon_name = "Autogun";
            primary_interval_offset = 0x50;
            break;
        default:
            weapon_name = NULL;
            break;
    }
    if (vtable != bot->last_weapon_vtable) {
        logf_("bot %u: weapon vtable=%08lx fire=%08lx", slot, vtable, fire);
        bot->last_weapon_vtable = vtable;
        bot->burst_rounds = 0;
    }
    if (!fire || bot_word((const void *)vtable, 0x34) != fire) return;
    DWORD state = bot_word(weapon, 0x138);
    /* Finish any queued alternate shot before firing again. */
    if ((shotgun || bolter) && (weapon[0x278] || weapon[0x279])) return;
    if (shotgun && (state == 3 || state >= 0x100)) return;
    if (bolter && *(const float *)(weapon + 0x148) > 0.0f) return;
    DWORD ammo = bot_word(weapon, 0x144);
    if (!ammo) {
        bot->burst_rounds = 0;
        if (bot_switch_empty_weapon(bot, slot, actor, weapon, weapon_slot, now)) return;
        if (state != 3 && (!bot->reload_started || now - bot->reload_started >= 4000)) {
            bot->reload_started = now;
            ((WeaponReload)0x0049aed0)(weapon);
            logf_("bot %u: requested reload for empty magazine, state=%lu", slot, bot_word(weapon, 0x138));
        }
        return;
    }
    if (bot->reload_started) {
        logf_("bot %u: reload complete, magazine=%lu", slot, ammo);
        bot->reload_started = 0;
    }
    if (!player || !bot_word(opponent, 0x1a8)) {
        bot->burst_rounds = 0;
        bot->clear_since = 0;
        return;
    }

    DWORD shot_interval = 850;
    if (bot->burst_rounds || single_round) {
        const unsigned char *properties = bot_pointer(weapon, 0x1b8);
        float primary_interval = properties ? *(const float *)(properties + primary_interval_offset) : 0.0f;
        if (single_round) {
            if (primary_interval > 0.85f && primary_interval <= 8.0f)
                shot_interval = (DWORD)ceilf(primary_interval * 1000.0f);
        } else {
            shot_interval = primary_interval >= 0.025f && primary_interval <= 0.85f ?
                            (DWORD)ceilf(primary_interval * 1000.0f) : 120;
        }
    }
    if (now - bot->last_shot < shot_interval) return;

    float dx = player->x - position->x;
    float dy = player->y - position->y;
    float dz = player->z - position->z;
    float ground_distance_squared = dx * dx + dz * dz;
    float range_squared = ground_distance_squared + dy * dy;
    if (!(ground_distance_squared > 0.25f && range_squared < 35.0f * 35.0f)) {
        bot->burst_rounds = 0;
        bot->clear_since = 0;
        return;
    }

    BotVector origin = *(const BotVector *)(weapon + 0xcc);
    float mx = origin.x - position->x;
    float my = origin.y - position->y;
    float mz = origin.z - position->z;
    if (!(mx * mx + mz * mz < 2.25f && my > 0.65f && my < 1.8f)) {
        origin = (BotVector){position->x, position->y + 1.15f, position->z, 1.0f};
    }
    origin.w = 1.0f;
    BotVector chest = {player->x, player->y + 1.15f, player->z, 1.0f};
    if (!bot_visible(world, &origin, &chest, actor + 4, opponent + 4)) {
        bot->last_shot = now;
        bot->burst_rounds = 0;
        bot->clear_since = 0;
        if (!bot->shot_blocked) logf_("bot %u: holding fire without a clear line of sight", slot);
        bot->shot_blocked = TRUE;
        return;
    }
    if (bot->shot_blocked) logf_("bot %u: reacquired firing line", slot);
    bot->shot_blocked = FALSE;
    if (bot_switch_for_range(bot, slot, actor, weapon, weapon_slot, range_squared, now)) return;
    const BotDifficultyProfile *difficulty = &bot_match_profile;
    if (!bot->clear_since) bot->clear_since = now;
    if (now - bot->clear_since < difficulty->reaction_ms) return;
    if (bot_try_grenade(bot, slot, actor, motion, weapon, world, position, opponent, &chest, now)) return;
    if (shotgun && range_squared > bot_shotgun_max_range * bot_shotgun_max_range) return;
    if (rocket && range_squared < bot_rocket_min_range * bot_rocket_min_range) return;
    if (!moving && !bot->roaming && !bot->burst_rounds && !bot->strafe_started &&
        bot_plan_strafe(bot, slot, world, actor + 4, position, player, now, TRUE)) return;
    if (bot->strafe_started && now - bot->strafe_started < 100) return;
    if (!moving) {
        *(float *)(motion + 0x59c) = atan2f(dx, dz);
        *(float *)(motion + 0x5a0) = -atan2f(dy, sqrtf(ground_distance_squared));
    }
    dx = player->x - origin.x;
    dy = player->y + 1.15f - origin.y;
    dz = player->z - origin.z;
    float horizontal = sqrtf(dx * dx + dz * dz);
    if (!(horizontal > 0.1f)) return;
    if (difficulty->spread_at_30 > 0.0f) {
        float angle = bot_aim_sample(bot) * 6.28318531f;
        float spread = difficulty->spread_at_30 * (horizontal / 30.0f) * sqrtf(bot_aim_sample(bot));
        float lateral = spread * cosf(angle);
        float scale = lateral / horizontal;
        float base_dx = dx;
        dx += dz * scale;
        dz -= base_dx * scale;
        dy += spread * sinf(angle) * 0.6f;
        horizontal = sqrtf(dx * dx + dz * dz);
    }
    float inverse_length = 1.0f / sqrtf(horizontal * horizontal + dy * dy);
    BotVector forward = {dx * inverse_length, dy * inverse_length, dz * inverse_length, 0.0f};
    BotVector right = {dz / horizontal, 0.0f, -dx / horizontal, 0.0f};
    BotVector up = {right.z * forward.y, right.x * forward.z - right.z * forward.x,
                    -right.x * forward.y, 0.0f};
    _Alignas(16) BotShotTransform transform = {right, up, forward, origin};

    if (rocket && !bot_rocket_clear(slot, world, actor + 4, &origin, &forward, &chest)) return;
    bot->last_shot = now;
    BOOL alternate_fire = ammo >= 2 && ((shotgun && range_squared <= 8.0f * 8.0f) ||
                          (bolter && !bot->burst_rounds && range_squared >= 18.0f * 18.0f));
    /* Native follow-up shots and shotgun pellets use the stored transform. */
    if (shotgun || alternate_fire) memcpy(weapon + 0x9c, &transform, sizeof(transform));
    ((WeaponFire)fire)(weapon, &transform, 0);
    DWORD remaining_ammo = bot_word(weapon, 0x144);
    if (remaining_ammo < ammo) {
        if (alternate_fire && remaining_ammo) {
            weapon[0x278] = 1;
            *(float *)(weapon + 0x27c) = 0.2f;
            logf_("bot %u: queued %s alternate-fire %s", slot,
                  shotgun ? "shotgun" : weapon_name, shotgun ? "shell" : "round");
        } else if (shotgun) {
            *(DWORD *)(weapon + 0x138) = 0x101;
            *(float *)(weapon + 0x188) = 0.0f;
        } else if (!single_round) {
            if (!bot->burst_rounds) {
                float sample = bot_aim_sample(bot);
                unsigned rounds;
                if (range_squared <= 11.0f * 11.0f) rounds = 5 + (unsigned)(sample * 4);
                else if (range_squared < 22.0f * 22.0f) rounds = 2 + (unsigned)(sample * 3);
                else rounds = 1 + (unsigned)(sample * 2);
                bot->burst_rounds = rounds < ammo ? rounds : ammo;
                logf_("bot %u: %s burst, %u rounds at %.2f units", slot, weapon_name, bot->burst_rounds, sqrtf(range_squared));
            }
            --bot->burst_rounds;
        }
    }
    logf_("bot %u: fired at slot %u at %.2f %.2f %.2f, ammo %lu -> %lu", slot,
          bot->target_slot, player->x, player->y + 1.15f, player->z, ammo, remaining_ammo);
}

static BOOL bot_is_opponent(unsigned slot, unsigned other) {
    return slot != other && (!bot_team_match || bot_teams[slot] != bot_teams[other]);
}

static unsigned bot_choose_target(const Bot *bot, unsigned slot, const BotVector *position,
                                  const void *world, BOOL prefer_visible, BOOL *visible) {
    unsigned best_slot = slot;
    float best_cost = 1.0e12f;
    const BotVector eyes = {position->x, position->y + 1.15f, position->z, 1.0f};
    *visible = FALSE;
    for (unsigned candidate = 0; candidate <= BOT_COUNT; ++candidate) {
        const unsigned char *opponent = bot_participants[candidate];
        if (!bot_is_opponent(slot, candidate) || !bot_alive(opponent)) continue;
        const BotVector *point = (const BotVector *)bot_pointer(opponent, 0x44);
        if (!point) continue;
        BotVector chest = {point->x, point->y + 1.15f, point->z, 1.0f};
        float cost = hypotf(bot_ground_distance(&eyes, &chest), eyes.y - chest.y);
        if (cost > (bot_team_match ? 55.0f : 35.0f)) continue;
        BOOL clear = bot_visible(world, &eyes, &chest, bot_participants[slot] + 4, opponent + 4);
        if (!clear) cost += 6.0f;
        if (candidate == bot->target_slot) cost -= 2.0f;
        if (prefer_visible && best_slot != slot && clear != *visible) {
            if (!clear) continue;
        } else if (cost >= best_cost) continue;
        best_cost = cost;
        best_slot = candidate;
        *visible = clear;
    }
    if ((best_slot == slot || !*visible) && bot_team_match && bot_teams[slot] == bot_teams[0] &&
        bot_alive(bot_participants[0])) {
        const unsigned char *host = bot_participants[0];
        const BotVector *point = (const BotVector *)bot_pointer(host, 0x44);
        if (point) {
            BotVector chest = {point->x, point->y + 1.15f, point->z, 1.0f};
            *visible = bot_visible(world, &eyes, &chest, bot_participants[slot] + 4, host + 4);
            return 0;
        }
    }
    return best_slot;
}

static void bot_tick_slot(unsigned slot, unsigned char *actor, unsigned char *session,
                          const unsigned char *mission, const void *world, BotMap map, DWORD now) {
    Bot *bot = &bots[slot];
    if (!actor || bot->spawn_failed || bot_word(actor, 0x120) != slot) return;
    unsigned char *controller = bot_pointer(actor, 0x16c);
    unsigned char *motion = bot_pointer(actor, 0x170);
    if (!controller || bot_word(controller, 0) != 0x0067d174 ||
        !motion || bot_word(motion, 0) != 0x0067e774) return;

    if (bot_participants[slot]) {
        DWORD health = bot_word(actor, 0x1a8);
        if (health != bot->last_health) {
            logf_("bot %u: health %lu -> %lu", slot, bot->last_health, health);
            bot->last_health = health;
        }
        if (!health && !bot->died) {
            bot_ctf_drop(slot, actor);
            bot->died = now;
            logf_("bot %u: killed, respawn pending", slot);
        }
        if (bot->died && now - bot->died < 3000) return;
    }
    if (!bot_participants[slot] || bot->died) {
        /* Remote controllers can stay active while their actor is dead. */
        if ((!bot->died && controller[0x118]) || now - bot->last_update < 250) return;
        bot->last_update = now;
        const unsigned char *host = bot_participants[0];
        const unsigned char *anchor = host;
        if (!bot_alive(host)) {
            for (unsigned other = 1; other <= bot_match_count; ++other) {
                if (other != slot && bot_alive(bot_participants[other])) {
                    anchor = bot_participants[other];
                    break;
                }
            }
        }
        const BotVector *position = (const BotVector *)bot_pointer(anchor, 0x44);
        if (!position) return;
        BotVector spawn_position;
        const BotVector *spawn = NULL;
        DWORD team = bot_team_match ? bot_teams[slot] : (DWORD)-1;
        BOOL nearby = FALSE;
        if (bot->died || (!bot_team_match && bot_nav_count)) {
            spawn = bot_choose_separated_spawn(mission, map, slot, team);
        }
        if (!bot->died && !spawn) {
            if (map != BOT_MAP_DIVIDED) spawn = bot_choose_spawn(mission, position, anchor + 4, slot, team, TRUE);
            nearby = !bot_team_match && map != BOT_MAP_DIVIDED && !spawn &&
                     bot_choose_nearby_floor(world, position, anchor + 4, slot, &spawn_position);
            if (!nearby && !spawn) spawn = bot_choose_spawn(mission, position, anchor + 4, slot, team, FALSE);
        }
        if (!nearby) {
            if (!spawn) return;
            spawn_position = *spawn;
        }
        float yaw = atan2f(position->x - spawn_position.x, position->z - spawn_position.z);
        BotVector rotation = {0.0f, yaw * 57.29577951f, 0.0f, 1.0f};
        bot_participants[slot] = actor;
        wcscpy((wchar_t *)(session + 0x40 * slot), bot_names[slot]);
        logf_("bot %u: %s at %.2f %.2f %.2f (%s)", slot, bot->died ? "respawning" : "spawning",
              spawn_position.x, spawn_position.y, spawn_position.z,
              bot_team_match ? (team == 0 ? "Red spawn" : "Blue spawn") : (nearby ? "clear floor" : "map spawn"));
        /* Stock Deathmatch models: Tau, Guardsman, Storm Trooper, Space Marine,
         * Chaos Marine, then alternate Tau and Guardsman appearances. */
        static const DWORD deathmatch_characters[BOT_COUNT] = {1, 4, 6, 9, 8, 2, 5};
        /* In team modes the engine selects the assigned team's model. */
        DWORD character = bot_team_match ? bot_word(host, 0x140) : deathmatch_characters[slot - 1];
        bot_spawn_actor(actor, character, &spawn_position, &rotation);
        *bot = (Bot){.started = now, .last_update = now, .last_plan = now, .target_slot = slot,
                     .aim_random = (now ^ (slot * 0x9e3779b9u)) | 1,
                     .last_respawn = spawn,
                     .last_health = bot_word(actor, 0x1a8)};
        bot->spawn_failed = controller[0x118] != 1 || !bot->last_health;
        if (bot->spawn_failed) bot_participants[slot] = NULL;
        logf_("bot %u: activation=%u health=%lu", slot, (unsigned)controller[0x118], bot->last_health);
        return;
    }

    if (!controller[0x118] || now - bot->last_update < 50) return;
    bot->last_update = now;
    BotVector *target = (BotVector *)bot_pointer(motion, 0x5e4);
    const BotVector *position = (const BotVector *)bot_pointer(actor, 0x44);
    const unsigned char *simulation = *(unsigned char *const *)0x007be838;
    if (!target || !position || !simulation) return;
    BotVector *target_velocity = (BotVector *)(motion + 0x5e8);
    *target = *position;
    *target_velocity = (BotVector){0};
    /* A jump shares the remote player's native movement simulation. Finish
     * steering to the checked landing before resuming the route. */
    enum { jump_input = 0x40c, grounded = 0x608 };
    motion[jump_input] = 0;
    BOOL jumping = bot->last_jump && now - bot->last_jump < 650;
    if (!jumping && now - bot->last_plan >= 200) {
        BOOL tracks_enemy = bot_nav_supported(map);
        BOOL visible;
        unsigned selected = bot_choose_target(bot, slot, position, world, tracks_enemy, &visible);
        BOOL sees_enemy = visible && bot_is_opponent(slot, selected);
        if (tracks_enemy && sees_enemy) {
            const BotVector *enemy_position = (const BotVector *)bot_pointer(bot_participants[selected], 0x44);
            bot->last_enemy = selected;
            bot->last_enemy_seen = now;
            bot->enemy_position = *enemy_position;
        }
        BOOL looking_for_enemy = tracks_enemy && !sees_enemy && bot->last_enemy_seen &&
                                 now - bot->last_enemy_seen < 3500 && bot_alive(bot_participants[bot->last_enemy]);
        if (looking_for_enemy) {
            selected = bot->last_enemy;
            visible = FALSE;
        }
        BOOL follows_host = selected == 0 && !bot_is_opponent(slot, selected) && bot_host_last_moved &&
                            now - bot_host_last_moved < 20000;
        BotVector objective;
        BOOL flag_run = bot_ctf_match && bot_ctf_objective(slot, actor, position, world, &objective);
        BOOL roaming = bot_nav_count && (flag_run || (!follows_host && !sees_enemy && !looking_for_enemy));
        if (roaming && !flag_run) selected = slot;
        if (roaming != bot->roaming) {
            bot->roaming = roaming;
            bot->has_goal = bot->following_trail = bot->following_host_route = FALSE;
            bot->detour_started = bot->progress_checked = 0;
            bot->roam.pickup = bot->roam.count = bot->roam.next = 0;
            if (roaming) {
                bot->ramp = 0;
                bot->ramp_entered = FALSE;
            }
        }
        if (selected != bot->target_slot) {
            bot->target_slot = selected;
            bot->strafe_started = 0;
            bot->trail_next = bot->trail_count = 0;
            bot->burst_rounds = 0;
            bot->clear_since = 0;
            if (!flag_run) {
                bot->detour_started = bot->progress_checked = 0;
                bot->has_goal = bot->following_trail = FALSE;
            }
            bot->shot_blocked = FALSE;
            if (selected != slot) logf_("bot %u: %s slot %u", slot,
                                       bot_is_opponent(slot, selected) ? "targeting" : "following teammate in", selected);
        }
        const unsigned char *opponent = selected == slot ? NULL : bot_participants[selected];
        const BotVector *point = looking_for_enemy ? &bot->enemy_position :
                                 opponent ? (const BotVector *)bot_pointer(opponent, 0x44) : NULL;
        if (!sees_enemy) bot->strafe_started = 0;
        if (roaming) {
            bot_plan_roam(bot, slot, world, actor, position, flag_run ? &objective : NULL, now);
        } else if (point) {
            bot_record_trail(bot, point);
            const BotVector *waypoint = NULL;
            if (bot_team_match && selected == 0 && !bot_is_opponent(slot, selected) && !bot->ramp_entered &&
                (!visible || fabsf(position->y - point->y) >= 1.6f)) {
                waypoint = bot_host_route_goal(bot, world, actor + 4, position, now);
            }
            if ((waypoint != NULL) != bot->following_host_route) {
                bot->following_host_route = waypoint != NULL;
                bot->detour_started = bot->progress_checked = 0;
                bot->has_goal = bot->following_trail = FALSE;
                if (waypoint) {
                    bot->ramp = 0;
                    logf_("bot %u: following host route toward %.2f %.2f %.2f", slot, waypoint->x, waypoint->y, waypoint->z);
                }
            }
            if (!waypoint && map == BOT_MAP_TEAM_PRISONERS) waypoint = bot_ramp_goal(bot, slot, position, point);
            if (waypoint) bot->strafe_started = 0;
            if (waypoint || !sees_enemy || !bot_plan_strafe(bot, slot, world, actor + 4, position, point, now, FALSE))
                bot_plan_pursuit(bot, slot, world, actor + 4, position,
                                 waypoint ? waypoint : point, visible, waypoint != NULL, now);
        }
        bot->last_plan = now;
    }

    const unsigned char *opponent = bot->target_slot == slot ? NULL : bot_participants[bot->target_slot];
    BOOL alive = bot_alive(opponent);
    const BotVector *enemy_position = alive ? (const BotVector *)bot_pointer(opponent, 0x44) : NULL;
    if (enemy_position) bot_record_trail(bot, enemy_position);
    float distance = bot_ground_distance(position, &bot->goal);
    BOOL moving = (alive || bot->roaming) && bot->has_goal && distance > 0.28f;
    BOOL waiting_at_flag = bot->roam.has_objective && bot_ground_distance(position, &bot->roam.objective) < 1.35f &&
                           fabsf(position->y - bot->roam.objective.y) < 0.9f;
    bot_check_stall(bot, slot, position, now, moving || (bot->roaming && !bot->has_goal && !waiting_at_flag));
    float forward = 0.0f, sideways = 0.0f;
    if (moving && !jumping && !bot_team_match && bot->roaming && !bot->strafe_started &&
        distance >= 1.5f && motion[grounded] && bot->stall.started && now - bot->stall.started >= 750 &&
        (!bot->last_jump || now - bot->last_jump >= 2000)) {
        float dx = (bot->goal.x - position->x) / distance;
        float dz = (bot->goal.z - position->z) / distance;
        if (bot_can_jump_obstacle(world, actor + 4, position, dx, dz, &bot->jump_landing)) {
            motion[jump_input] = 1;
            bot->last_jump = now;
            jumping = TRUE;
            logf_("bot %u: jumping from %.2f %.2f %.2f toward %.2f %.2f %.2f", slot,
                  position->x, position->y, position->z, bot->jump_landing.x, bot->jump_landing.y,
                  bot->jump_landing.z);
        }
    }
    const BotVector *move_goal = jumping ? &bot->jump_landing : &bot->goal;
    if (jumping) {
        distance = bot_ground_distance(position, move_goal);
        moving = distance > 0.28f;
    }
    if (moving) {
        float speed = jumping ? 0.5f : bot->strafe_started ? 0.65f : 1.0f;
        float dx = (move_goal->x - position->x) / distance;
        float dz = (move_goal->z - position->z) / distance;
        float lookahead = fminf(distance, jumping ? 0.15f : 0.42f);
        target->x += lookahead * dx;
        target->z += lookahead * dz;
        if (!jumping) target->y += (move_goal->y - position->y) * lookahead / distance;
        *target_velocity = (BotVector){2.8f * speed * dx, 0.0f, 2.8f * speed * dz, 0.0f};
        forward = 0.55f * speed;
        float yaw = atan2f(dx, dz), pitch = 0.0f;
        if (bot->strafe_started && enemy_position) {
            float ex = enemy_position->x - position->x, ez = enemy_position->z - position->z;
            yaw = atan2f(ex, ez);
            pitch = -atan2f(enemy_position->y - position->y, hypotf(ex, ez));
            forward = 0.55f * speed * (dx * sinf(yaw) + dz * cosf(yaw));
            sideways = 0.55f * speed * (dx * cosf(yaw) - dz * sinf(yaw));
        }
        *(float *)(motion + 0x59c) = yaw;
        *(float *)(motion + 0x5a0) = pitch;
    }
    if (now - bot->started >= 1800 + 200 * slot) {
        const unsigned char *enemy = bot_is_opponent(slot, bot->target_slot) ? opponent : NULL;
        bot_engage(bot, slot, actor, motion, position, enemy, world, now, moving);
    }
    *(float *)(motion + 0x420) = forward;
    *(float *)(motion + 0x424) = sideways;
    *(float *)(motion + 0x70c) = *(const float *)(simulation + 0x120) + 0.15f;
}

static void bot_add_to_match(unsigned char *session, BotMap map, const unsigned char *mission,
                             const void *world) {
    if (bot_match_count >= BOT_COUNT) return;
    unsigned char *statistics = *(unsigned char *const *)0x007be83c;
    if (!statistics) return;
    unsigned slot = bot_match_count + 1;
    unsigned char *record = statistics + 0x50 * slot;
    /* Reset this slot's individual stats. Team totals are outside the slot records. */
    memset(record, 0, 0x50);
    *(DWORD *)(record + 0x44) = (DWORD)-1;
    if (bot_team_match) {
        bot_teams[slot] = (slot % 2) ? 1 - bot_teams[0] : bot_teams[0];
        *(DWORD *)(session + 0x38 + 0x40 * slot) = bot_teams[slot];
        *(DWORD *)(record + 0x48) = bot_teams[slot];
    }
    if (!bot_nav_count && bot_nav_supported(map))
        bot_nav_build(map, mission, world, bot_participants[0] + 4);
    bot_match_count = slot;
    bot_show_status(slot, L"added");
    logf_("bot: added slot %u (%u bots in match)", slot, bot_match_count);
}

static void bot_remove_from_match(unsigned char *session, unsigned char *actor, DWORD now) {
    if (!bot_match_count) return;
    unsigned slot = bot_match_count;
    if (actor && bot_word(actor, 0x120) == slot) {
        bot_ctf_drop(slot, actor);
        unsigned char *controller = bot_pointer(actor, 0x16c);
        if (controller && bot_word(controller, 0) == 0x0067d174) {
            /* Match the controller state used by the native player-leave handler. */
            *(float *)(controller + 0x114) = 0.001f;
            controller[0x118] = controller[0x128] = 0;
        }
    }
    *(wchar_t *)(session + 0x40 * slot) = L'\0';
    bot_participants[slot] = NULL;
    bots[slot] = (Bot){0};
    --bot_match_count;
    for (unsigned other = 1; other <= bot_match_count; ++other) {
        Bot *bot = &bots[other];
        if (bot->last_enemy == slot) bot->last_enemy_seen = 0;
        if (bot->target_slot == slot) bot->last_plan = now - 200;
    }
    void *statistics = *(void *const *)0x007be83c;
    if (statistics) ((void (__stdcall *)(void *))0x004207a0)(statistics);
    bot_show_status(slot, L"removed");
    logf_("bot: removed slot %u (%u bots in match)", slot, bot_match_count);
}

static void bot_demo_tick(void *driver) {
    if (*(const DWORD *)0x007be7f8 != 4) {
        bot_mission = NULL;
        return;
    }
    unsigned char *session = *(unsigned char *const *)0x007be840;
    const unsigned char *mission = *(unsigned char *const *)0x007be7e0;
    const unsigned char *level = *(unsigned char *const *)0x007be7e4;
    if (!session || bot_word(session, 0x200) != 0 || !mission || !level) return;
    const unsigned char *level_data = bot_pointer(level, 4);
    const unsigned char *descriptor = level_data ? bot_pointer(level_data, 0) : NULL;
    BotMap map = bot_map(descriptor);
    if (map == BOT_MAP_UNSUPPORTED) return;
    unsigned char *const *actors = (unsigned char *const *)bot_pointer(mission, 0x9c);
    const void *world = bot_pointer(mission, 0x14);
    if (!world || !actors || !actors[0]) return;
    unsigned char *host_controller = bot_pointer(actors[0], 0x16c);
    if (!host_controller) return;
    if (driver != host_controller) {
        if (host_controller[0x118] || !bot_match_active()) return;
        BOOL bot_driver = FALSE;
        for (unsigned slot = 1; slot <= BOT_COUNT; ++slot) {
            if (bot_participants[slot] && driver == bot_pointer(bot_participants[slot], 0x16c)) bot_driver = TRUE;
        }
        if (!bot_driver) return;
    }
    if (bot_mission != mission || bot_participants[0] != actors[0]) {
        if (!host_controller[0x118]) return;
        bot_ctf_match = !memcmp(descriptor + 0x10, "M_CTF", 5);
        memset(bot_ctf_escorts, 0, sizeof(bot_ctf_escorts));
        bot_oppression_match = map == BOT_MAP_TEAM_OPPRESSION;
        bot_team_match = map == BOT_MAP_TEAM_PRISONERS || map == BOT_MAP_TEAM_OPPRESSION ||
                         map == BOT_MAP_TEAM_DECEPTION || map == BOT_MAP_TEAM_BALLISTIC || bot_ctf_match;
        bot_use_detour_history = bot_nav_supported(map);
        if (bot_team_match) {
            const unsigned char *settings = *(const unsigned char *const *)0x007be838;
            unsigned char *statistics = *(unsigned char *const *)0x007be83c;
            DWORD host_team = bot_word(session, 0x38);
            if (!settings || !statistics || bot_word(settings, 0x14) != (bot_ctf_match ? 2 : 1) ||
                host_team > 1) return;
            bot_teams[0] = host_team;
            for (unsigned slot = 1; slot <= bot_lobby_count; ++slot) {
                bot_teams[slot] = (slot % 2) ? 1 - host_team : host_team;
                /* The game's join and score paths keep separate copies of the team. */
                *(DWORD *)(session + 0x38 + 0x40 * slot) = bot_teams[slot];
                *(DWORD *)(statistics + 0x48 + 0x50 * slot) = bot_teams[slot];
            }
            logf_("bot: %s host, Red model=%lu Blue model=%lu", host_team == 0 ? "Red" : "Blue",
                  bot_word(settings, 4), bot_word(settings, 8));
        }
        memset(bots, 0, sizeof(bots));
        memset(bot_participants, 0, sizeof(bot_participants));
        bot_host_route_count = bot_host_route_total = 0;
        bot_host_last_moved = 0;
        bot_participants[0] = actors[0];
        bot_mission = mission;
        snprintf(bot_match_map, sizeof(bot_match_map), "%.7s", descriptor + 0x10);
        bot_match_count = bot_lobby_count;
        bot_match_difficulty = bot_lobby_difficulty;
        bot_load_difficulty();
        if (bot_match_count && bot_nav_supported(map))
            bot_nav_build(map, mission, world, actors[0] + 4);
        else bot_nav_count = 0;
        bot_match_ending = FALSE;
        bot_end_key_down = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
        bot_add_key_down = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
        bot_remove_key_down = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
        logf_("bot: starting match with %u on %s (%lu map spawns), difficulty=%s", bot_match_count,
              descriptor + 0x10, bot_word(mission, 0x90), bot_difficulties[bot_match_difficulty].name);
        logf_("bot: reaction %lu ms, aim spread at 30 units %.2f",
              bot_match_profile.reaction_ms, bot_match_profile.spread_at_30);
    }
    if (driver == host_controller && !bot_match_ending && bot_pressed(VK_F7, &bot_end_key_down)) bot_request_end();
    if (bot_match_ending) return;
    DWORD now = GetTickCount();
    if (driver == host_controller) {
        BOOL add = bot_pressed(VK_F8, &bot_add_key_down);
        BOOL remove = bot_pressed(VK_F9, &bot_remove_key_down);
        if (add && !remove) bot_add_to_match(session, map, mission, world);
        if (remove && !add) bot_remove_from_match(session, actors[bot_match_count], now);
        if (bot_team_match) bot_record_host_route(actors[0], now);
    }
    if (bot_ctf_match) bot_ctf_update_escorts();
    for (unsigned slot = 1; slot <= bot_match_count; ++slot) {
        if (bot_participants[slot] && bot_participants[slot] != actors[slot]) {
            bot_participants[slot] = NULL;
            bots[slot] = (Bot){0};
        }
        bot_tick_slot(slot, actors[slot], session, mission, world, map, now);
    }
}

static void __attribute__((thiscall)) bot_controller_tick(void *controller) {
    bot_original_tick(controller);
    bot_demo_tick(controller);
}

static void bot_write_branch(unsigned char *address, unsigned length, unsigned char opcode, UINT_PTR target) {
    DWORD offset = (DWORD)target - (DWORD)(UINT_PTR)address - 5;
    address[0] = opcode;
    memcpy(address + 1, &offset, sizeof(offset));
    memset(address + 5, 0x90, length - 5);
    FlushInstructionCache(GetCurrentProcess(), address, length);
}

static BOOL bot_install(void) {
    ControllerTick *tick_entry = (ControllerTick *)0x0067d180;
    KillFeed *kill_feed_entry = (KillFeed *)0x0067d1e4;
    LobbyDraw *lobby_draw_entry = (LobbyDraw *)0x00685b00;
    unsigned char *damage_branch = (unsigned char *)0x0045d8c9;
    unsigned char *receive_branch = (unsigned char *)0x004dda26;
    unsigned char *death_branch = (unsigned char *)0x0045d9fb;
    unsigned char *roster_slots_call = (unsigned char *)0x004207cc;
    unsigned char *roster_eligible_call = (unsigned char *)0x00420871;
    unsigned char *taunt_call = (unsigned char *)0x004c1e76;
    const unsigned char spawn_prefix[] = {0x83, 0xec, 0x40, 0x53, 0x55, 0x8b, 0x6c, 0x24, 0x4c};
    const unsigned char motion_prefix[] = {0x83, 0xec, 0x18, 0x56, 0x8b, 0xf1};
    const unsigned char ray_prefix[] = {0x81, 0xec, 0xd0, 0x00, 0x00, 0x00, 0x8b, 0x10};
    const unsigned char reload_prefix[] = {0x83, 0xec, 0x24, 0xa1, 0x88, 0xe1, 0x69, 0x00};
    const unsigned char damage_original[] = {0x83, 0x3d, 0xf8, 0xe7, 0x7b, 0x00, 0x03, 0x75, 0x0c};
    const unsigned char receive_original[] = {0x84, 0xc0, 0x0f, 0x84, 0xb4, 0, 0, 0};
    const unsigned char death_original[] = {0x84, 0xc0, 0x74, 0x73, 0x8b, 0x4c, 0x24, 0x48};
    const unsigned char roster_slots_original[] = {0xe8, 0xaf, 0xaf, 0x0d, 0x00};
    const unsigned char roster_eligible_original[] = {0xff, 0x92, 0xe0, 0x00, 0x00, 0x00};
    const unsigned char taunt_original[] = {0xe8, 0x95, 0xfd, 0xff, 0xff};
    const unsigned char hud_queue_prefix[] = {0x8b, 0x86, 0xd8, 0x0d, 0x00, 0x00};
    if (*tick_entry != bot_original_tick || *kill_feed_entry != bot_original_kill_feed ||
        *lobby_draw_entry != bot_original_lobby_draw ||
        memcmp((const void *)0x0045e7c0, spawn_prefix, sizeof(spawn_prefix)) ||
        memcmp((const void *)0x00491270, motion_prefix, sizeof(motion_prefix)) ||
        memcmp((const void *)0x004026e0, ray_prefix, sizeof(ray_prefix)) ||
        memcmp((const void *)0x0049aed0, reload_prefix, sizeof(reload_prefix)) ||
        memcmp(damage_branch, damage_original, sizeof(damage_original)) ||
        memcmp(receive_branch, receive_original, sizeof(receive_original)) ||
        memcmp(death_branch, death_original, sizeof(death_original)) ||
        memcmp(roster_slots_call, roster_slots_original, sizeof(roster_slots_original)) ||
        memcmp(roster_eligible_call, roster_eligible_original, sizeof(roster_eligible_original)) ||
        memcmp(taunt_call, taunt_original, sizeof(taunt_original)) ||
        memcmp((const void *)0x00419ce0, hud_queue_prefix, sizeof(hud_queue_prefix))) {
        logf_("bot: unsupported executable, prototype inactive");
        return FALSE;
    }

    DWORD protection;
    SIZE_T vtable_range = (UINT_PTR)kill_feed_entry + sizeof(*kill_feed_entry) - (UINT_PTR)tick_entry;
    if (!VirtualProtect(tick_entry, vtable_range, PAGE_READWRITE, &protection)) return FALSE;
    DWORD damage_protection, receive_protection, roster_protection, lobby_protection;
    SIZE_T damage_range = (UINT_PTR)death_branch + sizeof(death_original) - (UINT_PTR)damage_branch;
    if (!VirtualProtect(damage_branch, damage_range, PAGE_EXECUTE_READWRITE, &damage_protection)) {
        VirtualProtect(tick_entry, vtable_range, protection, &protection);
        return FALSE;
    }
    if (!VirtualProtect(receive_branch, sizeof(receive_original), PAGE_EXECUTE_READWRITE, &receive_protection)) {
        VirtualProtect(damage_branch, damage_range, damage_protection, &damage_protection);
        VirtualProtect(tick_entry, vtable_range, protection, &protection);
        return FALSE;
    }
    SIZE_T roster_range = (UINT_PTR)roster_eligible_call + sizeof(roster_eligible_original) - (UINT_PTR)roster_slots_call;
    if (!VirtualProtect(roster_slots_call, roster_range, PAGE_EXECUTE_READWRITE, &roster_protection)) {
        VirtualProtect(receive_branch, sizeof(receive_original), receive_protection, &receive_protection);
        VirtualProtect(damage_branch, damage_range, damage_protection, &damage_protection);
        VirtualProtect(tick_entry, vtable_range, protection, &protection);
        return FALSE;
    }
    if (!VirtualProtect(lobby_draw_entry, sizeof(*lobby_draw_entry), PAGE_READWRITE, &lobby_protection)) {
        VirtualProtect(roster_slots_call, roster_range, roster_protection, &roster_protection);
        VirtualProtect(receive_branch, sizeof(receive_original), receive_protection, &receive_protection);
        VirtualProtect(damage_branch, damage_range, damage_protection, &damage_protection);
        VirtualProtect(tick_entry, vtable_range, protection, &protection);
        return FALSE;
    }
    DWORD taunt_protection;
    if (!VirtualProtect(taunt_call, sizeof(taunt_original), PAGE_EXECUTE_READWRITE, &taunt_protection)) {
        VirtualProtect(lobby_draw_entry, sizeof(*lobby_draw_entry), lobby_protection, &lobby_protection);
        VirtualProtect(roster_slots_call, roster_range, roster_protection, &roster_protection);
        VirtualProtect(receive_branch, sizeof(receive_original), receive_protection, &receive_protection);
        VirtualProtect(damage_branch, damage_range, damage_protection, &damage_protection);
        VirtualProtect(tick_entry, vtable_range, protection, &protection);
        return FALSE;
    }

    bot_write_branch(damage_branch, sizeof(damage_original), 0xe9, (UINT_PTR)bot_route_damage);
    bot_write_branch(receive_branch, sizeof(receive_original), 0xe9, (UINT_PTR)bot_receive_damage);
    bot_write_branch(death_branch, sizeof(death_original), 0xe9, (UINT_PTR)bot_confirm_death);
    bot_write_branch(roster_slots_call, sizeof(roster_slots_original), 0xe8, (UINT_PTR)bot_roster_slots);
    bot_write_branch(roster_eligible_call, sizeof(roster_eligible_original), 0xe8, (UINT_PTR)bot_roster_eligible);
    bot_write_branch(taunt_call, sizeof(taunt_original), 0xe8, (UINT_PTR)bot_dispatch_taunt);
    VirtualProtect(taunt_call, sizeof(taunt_original), taunt_protection, &taunt_protection);
    VirtualProtect(roster_slots_call, roster_range, roster_protection, &roster_protection);
    VirtualProtect(receive_branch, sizeof(receive_original), receive_protection, &receive_protection);
    VirtualProtect(damage_branch, damage_range, damage_protection, &damage_protection);
    *tick_entry = bot_controller_tick;
    *kill_feed_entry = bot_kill_feed;
    VirtualProtect(tick_entry, vtable_range, protection, &protection);
    *lobby_draw_entry = bot_draw_lobby;
    VirtualProtect(lobby_draw_entry, sizeof(*lobby_draw_entry), lobby_protection, &lobby_protection);
    if (!bot_game_file_path(bot_stall_log_path, "fw_bot_stalls.log")) bot_stall_log_path[0] = '\0';
    bot_install_linear_mouse();
    logf_("bot: prototype installed for supported offline multiplayer maps");
    return TRUE;
}
