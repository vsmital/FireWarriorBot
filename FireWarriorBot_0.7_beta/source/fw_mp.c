/* fw_mp: Fire Warrior multiplayer add-on (loaded by dxwrapper as an .asi plugin).
   v6: all fixes are applied in memory, so the game's exe stays untouched:
     - host: a failed GameSpy registration is ignored (error jump table 0x4dfa34)
     - "-client <ip> -port 3658": connect straight to the address, no NAT negotiation (0x5011b1)
     - "-mpsecond": allow a second running copy (0x401851); "-gameport <n>": own game port (0x423297)
     - while a network session exists the game keeps running without focus (0x401186)
     - logging only with "-mplog" on the command line or a file fw_mp_log.txt next to the exe
   v4: keeps the game running in the background while a network session exists; diagnostics - logs UDP traffic and join errors to fw_mp_<exe>.log */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

static FILE *lg; static CRITICAL_SECTION cs; static int lines;
static BOOL bot_test;
static void logf_(const char *f, ...) {
    if (!lg || lines > 20000) return;
    EnterCriticalSection(&cs);
    va_list a; va_start(a, f);
    fprintf(lg, "[%lu] ", GetTickCount()); vfprintf(lg, f, a); fputc('\n', lg); fflush(lg);
    va_end(a); lines++;
    LeaveCriticalSection(&cs);
}
struct sa_in { short fam; unsigned short port; unsigned char ip[4]; char z[8]; };
typedef int (WINAPI *sendto_t)(UINT_PTR, const char*, int, int, const void*, int);
typedef int (WINAPI *recvfrom_t)(UINT_PTR, char*, int, int, void*, int*);
static sendto_t o_sendto; static recvfrom_t o_recvfrom;
static DWORD rf_n, rf_block;

static void dump(const char *tag, UINT_PTR s, const unsigned char *b, int n, const struct sa_in *a) {
    static unsigned char last[12]; static int lastn, rep; unsigned char key[12];
    char hex[3*40+1]; int i, m = n < 40 ? n : 40; hex[0] = 0;
    memset(key, 0, 12); key[0] = tag[0]; key[1] = tag[1]; memcpy(key + 2, b, n < 10 ? n : 10);
    if (n == lastn && !memcmp(key, last, 12)) { rep++; if (rep > 3 && rep % 200) return; }
    else { rep = 0; lastn = n; memcpy(last, key, 12); }
    for (i = 0; i < m; i++) sprintf(hex + i*3, "%02x ", b[i]);
    if (a) logf_("%s sock %u %d.%d.%d.%d:%d len %d: %s", tag, (unsigned)s, a->ip[0], a->ip[1], a->ip[2], a->ip[3],
                 (a->port >> 8) | ((a->port & 255) << 8), n, hex);
    else logf_("%s sock %u len %d: %s", tag, (unsigned)s, n, hex);
}
/* Same-PC testing: a copy whose game port (imm at 0x423297) is not 3658 assumes the host
   uses its own port. Send those packets to 3658 instead and present replies as coming
   from the port the game expects. Does nothing in a normal copy. */
#define MYPORT (*(DWORD*)0x423297)
static unsigned short sw16(unsigned v) { return (unsigned short)(((v & 255) << 8) | ((v >> 8) & 255)); }
#include "steam.inc"
static int WINAPI my_sendto(UINT_PTR s, const char *b, int n, int fl, const void *to, int tl) {
    struct sa_in t2; int r;
    if (bot_test && to && tl >= (int)sizeof(t2) && ((const struct sa_in*)to)->fam == 2 &&
        ((const struct sa_in*)to)->ip[0] != 127) return n;
    if (to && MYPORT != 3658 && ((const struct sa_in*)to)->port == sw16(MYPORT)) {
        t2 = *(const struct sa_in*)to; t2.port = sw16(3658); to = &t2;
    }
    if (n > 0 && st_sendto(b, n, (const struct sa_in*)to)) return n;
    r = o_sendto(s, b, n, fl, to, tl);
    if (n > 0) dump(r < 0 ? "SEND-FAIL" : "send", s, (const unsigned char*)b, n, (const struct sa_in*)to);
    if (r < 0) logf_("  sendto error %lu", GetLastError());
    return r;
}
static int WINAPI my_recvfrom(UINT_PTR s, char *b, int n, int fl, void *from, int *fll) {
    int r = st_recvfrom(s, b, n, (struct sa_in*)from, fll);
    if (r > 0) { dump("recv-steam", s, (const unsigned char*)b, r, (const struct sa_in*)from); return r; }
    r = o_recvfrom(s, b, n, fl, from, fll);
    rf_n++;
    if (r > 0 && from && MYPORT != 3658 && ((struct sa_in*)from)->port == sw16(3658)) ((struct sa_in*)from)->port = sw16(MYPORT);
    if (r > 0) dump("recv", s, (const unsigned char*)b, r, (const struct sa_in*)from);
    else if (r < 0) { DWORD e = GetLastError(); if (e != 10035) logf_("recvfrom error %lu", e); else rf_block++; }
    return r;
}
static void iat(DWORD va, void *fn, void **old) {
    DWORD op; void **p = (void**)va;
    VirtualProtect(p, 4, PAGE_READWRITE, &op); *old = *p; *p = fn; VirtualProtect(p, 4, op, &op);
}

/* join error raise: 0x4fe470, ecx = code, edx = net object */
__attribute__((used)) unsigned char tramp[16];
__attribute__((used)) void __stdcall log_err(DWORD code, DWORD ret) { logf_("JOIN ERROR raised: code %lu (caller %08lx)", code, ret); }
__attribute__((naked)) static void err_stub(void) {
    __asm__(".intel_syntax noprefix\n"
            "push eax\n push ecx\n push edx\n"
            "push dword ptr [esp+12]\n push ecx\n call _log_err@8\n"
            "pop edx\n pop ecx\n pop eax\n"
            "jmp _tramp\n"
            ".att_syntax\n");
}

/* net update 0x4fd550 (thiscall, ecx = net object): count calls, report state every 3 s */
__attribute__((used)) unsigned char tramp2[16];
static DWORD upd_n, upd_t;
__attribute__((used)) void __stdcall log_upd(DWORD *obj) {
    DWORD now = GetTickCount(); upd_n++;
    if (now - upd_t > 3000) {
        DWORD *sock = (DWORD*)obj[0xf4/4];
        logf_("update: %lu calls, obj %p, gt2 socket %p (os socket %lu, +0x18 flag %lu), ids %lu/%lu, joining %lu; recvfrom calls %lu (would-block %lu)",
              upd_n, obj, sock, sock ? sock[0] : 0, sock ? sock[0x18/4] : 0, obj[0x26b0/4], obj[0x26b4/4], obj[0x26b8/4], rf_n, rf_block);
        upd_t = now; upd_n = 0; rf_n = 0; rf_block = 0;
    }
}
__attribute__((naked)) static void upd_stub(void) {
    __asm__(".intel_syntax noprefix\n"
            "push eax\n push ecx\n push edx\n"
            "push ecx\n call _log_upd@4\n"
            "pop edx\n pop ecx\n pop eax\n"
            "jmp _tramp2\n"
            ".att_syntax\n");
}
typedef int (WINAPI *bind_t)(UINT_PTR, const void*, int);
typedef int (WINAPI *close_t)(UINT_PTR);
static bind_t o_bind; static close_t o_close;
static int WINAPI my_bind(UINT_PTR s, const void *a, int l) {
    const struct sa_in *n = a;
    struct sa_in loopback;
    if (bot_test && n && l >= (int)sizeof(loopback) && n->fam == 2) {
        loopback = *n;
        memcpy(loopback.ip, (const unsigned char[]){127, 0, 0, 1}, sizeof(loopback.ip));
        n = &loopback;
    }
    int r = o_bind(s, n, l);
    if (!r && n->port == sw16(MYPORT)) st_gamesock = s;
    logf_("bind sock %u to %d.%d.%d.%d:%d -> %d (err %lu)", (unsigned)s, n->ip[0], n->ip[1], n->ip[2], n->ip[3],
          (n->port >> 8) | ((n->port & 255) << 8), r, r ? GetLastError() : 0);
    return r;
}
static int WINAPI my_closesocket(UINT_PTR s) { logf_("closesocket %u", (unsigned)s); return o_close(s); }

/* The main loop (0x401180) only runs the game's update callbacks while the window is active
   (flag 0x69d71c) or 0x7be788 is set. A host that stops updating never reads its socket, so
   while the net object has a GT2 socket the check at 0x401186 (jne) is made unconditional. */
static DWORD WINAPI bg_thread(LPVOID p) {
    unsigned char *op = (unsigned char*)0x401186; DWORD old; int on = -1;
    VirtualProtect(op, 1, PAGE_EXECUTE_READWRITE, &old);
    for (;;) {
        int want = *(DWORD*)(0x6a1a48 + 0xf4) != 0;
        if (want != on) { *op = want ? 0xEB : 0x75; on = want; logf_("background running %s", want ? "on (network session)" : "off"); }
        Sleep(200);
    }
    return 0;
}
typedef void* (WINAPI *ghbn_t)(const char*);
typedef int (WINAPI *connect_t)(UINT_PTR, const void*, int);
static ghbn_t o_ghbn; static connect_t o_connect;
static void* WINAPI my_ghbn(const char *n) { static char seen[8][64]; static int ns; int i; void *r = o_ghbn(n);
    for (i = 0; i < ns; i++) if (n && !strcmp(seen[i], n)) return r;
    if (n && ns < 8) { strncpy(seen[ns], n, 63); ns++; } else if (n) return r;
    logf_("gethostbyname \"%s\" -> %s", n ? n : "(null)", r ? "found" : "not found"); return r; }
static int WINAPI my_connect(UINT_PTR s, const void *a, int l) {
    const struct sa_in *n = a; int r = o_connect(s, a, l);
    logf_("connect (tcp) sock %u to %d.%d.%d.%d:%d -> %d", (unsigned)s, n->ip[0], n->ip[1], n->ip[2], n->ip[3], (n->port >> 8) | ((n->port & 255) << 8), r);
    return r;
}
static void detour_t(DWORD at, void *to, int n, unsigned char *tramp) {
    DWORD op; unsigned char *p = (unsigned char*)at;
    VirtualProtect(tramp, 16, PAGE_EXECUTE_READWRITE, &op);
    memcpy(tramp, p, n); tramp[n] = 0xE9; *(DWORD*)(tramp + n + 1) = (DWORD)(p + n) - (DWORD)(tramp + n + 5);
    VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &op);
    p[0] = 0xE9; *(DWORD*)(p + 1) = (DWORD)to - (DWORD)(p + 5); memset(p + 5, 0x90, n - 5);
    VirtualProtect(p, n, op, &op);
}


static void poke(DWORD at, const void *src, int n) {
    DWORD op; VirtualProtect((void*)at, n, PAGE_EXECUTE_READWRITE, &op); memcpy((void*)at, src, n); VirtualProtect((void*)at, n, op, &op);
}
static const unsigned char join_new[63] = {0xa3,0x04,0x1f,0x7e,0x00,0xc7,0x05,0x00,0x1f,0x7e,0x00,0x02,0x00,0x00,0x00,0x0f,0xb7,0x05,0x74,0xfc,0x69,0x00,0xa3,0x08,0x1f,0x7e,0x00,0x68,0x00,0x1f,0x7e,0x00,0x55,0xe8,0xa9,0xf4,0xff,0xff,0x83,0xec,0x0c,0x8b,0xbd,0xec,0x00,0x00,0x00,0xeb,0x0e,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90,0x90};
static const unsigned char join_old[8] = {0x8b,0xbd,0xec,0x00,0x00,0x00,0x8b,0xd8};
static void apply_patches(const char *cl) {
    const char *p;
    /* host: error code 5 (master registration failed) -> ignored like codes 0-2 */
    if (*(DWORD*)0x4dfa34 == 0x4df988) { DWORD v = 0x4df9d3; poke(0x4dfa34, &v, 4); logf_("patch: host ignores failed GameSpy registration"); }
    /* -client path: build the address struct and call 0x500680 directly */
    if (!memcmp((void*)0x5011b1, join_old, 8)) { poke(0x5011b1, join_new, 63); logf_("patch: direct connect for -client"); }
    if (strstr(cl, "-mpsecond") && *(unsigned char*)0x401851 == 0x74) { unsigned char b = 0xEB; poke(0x401851, &b, 1); logf_("patch: second copy allowed"); }
    if ((p = strstr(cl, "-gameport ")) && *(DWORD*)0x423297 == 0xe4a) {
        DWORD v = (DWORD)atoi(p + 10); if (v > 1024 && v < 65536) { poke(0x423297, &v, 4); logf_("patch: game port %lu", v); }
    }
}

#include "fw_bot.inc"

static BOOL command_has_flag(const char *command, const char *flag) {
    size_t flag_length = strlen(flag);
    while (*command) {
        while (*command == ' ' || *command == '\t') ++command;
        const char *start = command;
        BOOL quoted = FALSE;
        unsigned backslashes = 0;
        while (*command && (quoted || (*command != ' ' && *command != '\t'))) {
            if (*command == '"' && !(backslashes & 1)) quoted = !quoted;
            backslashes = *command == '\\' ? backslashes + 1 : 0;
            ++command;
        }
        size_t length = command - start;
        if (length >= 2 && start[0] == '"' && command[-1] == '"') {
            ++start;
            length -= 2;
        }
        if (length == flag_length && !memcmp(start, flag, length)) return TRUE;
    }
    return FALSE;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID r) {
    if (why == DLL_PROCESS_ATTACH) {
        char exe[MAX_PATH], path[MAX_PATH], *b, *d;
        DisableThreadLibraryCalls(h);
        /* only in the game itself, and only the build these addresses belong to */
        if (*(DWORD*)0x4fe470 != 0xa118ec83) return TRUE;
        InitializeCriticalSection(&cs);
        GetModuleFileNameA(NULL, exe, MAX_PATH);
        b = strrchr(exe, '\\'); b = b ? b + 1 : exe; d = strrchr(b, '.'); if (d) *d = 0;
        strcpy(path, exe); /* exe now ends at the name without extension */
        { char name[64]; snprintf(name, sizeof name, "%s", b); *b = 0; snprintf(path, sizeof path, "%sfw_mp_%s.log", exe, name); }
        { char flag[MAX_PATH]; snprintf(flag, sizeof flag, "%sfw_mp_log.txt", exe);
          if (strstr(GetCommandLineA(), "-mplog") || GetFileAttributesA(flag) != INVALID_FILE_ATTRIBUTES) lg = fopen(path, "w"); }
        const char *command = GetCommandLineA();
        logf_("fw_mp v7 loaded, command line: %s", command);
        apply_patches(command);
        if ((command_has_flag(command, "-fwbot") || command_has_flag(command, "-fwbot-test")) &&
            command_has_flag(command, "-host") && !command_has_flag(command, "-client")) bot_test = bot_install();
        iat(0x650348, my_sendto, (void**)&o_sendto);
        iat(0x650340, my_recvfrom, (void**)&o_recvfrom);
        if (*(unsigned short*)0x401186 == 0x0875 || *(unsigned short*)0x401186 == 0x08EB)
            CreateThread(NULL, 0, bg_thread, NULL, 0, NULL);
        iat(0x650344, my_bind, (void**)&o_bind);
        iat(0x65030c, my_select, (void**)&o_select);
        if (!bot_test) st_init(GetCommandLineA());
        if (lg) {   /* diagnostics */
            iat(0x650300, my_ghbn, (void**)&o_ghbn);
            iat(0x65033c, my_connect, (void**)&o_connect);
            detour_t(0x4fe470, err_stub, 8, tramp);
            detour_t(0x4fd550, upd_stub, 6, tramp2);
            iat(0x650324, my_closesocket, (void**)&o_close);
        }
    }
    return TRUE;
}
