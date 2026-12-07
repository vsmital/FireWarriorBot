/* Steam side of fw_mp: game packets between Steam users travel through Steam's
   networking (ISteamNetworkingMessages, relayed, no port forwarding), and a hosted game
   is advertised on the friends list with a Join Game button.

   Each remote Steam user gets a made-up address 10.77.0.N on this machine. The game is told
   to talk to that address; sendto/recvfrom/select on the game socket are redirected.
     host:   sets rich presence "connect" = "-client 10.77.0.1 -port 3658 -fwsteam <host id>"
     joiner: Steam starts the game with that line; -client is the game's own direct join,
             -fwsteam maps 10.77.0.1 to the host's Steam id. */
typedef unsigned long long u64;
#define ST_CHANNEL 0
#define ST_MAXPEER 16
#define ST_QN 256
#define ST_QSZ 1500

static HMODULE st_dll;
static void *st_friends, *st_user, *st_msgs;
static int st_ok;                       /* interfaces found */
static u64 st_me;
static u64 st_peer[ST_MAXPEER]; static int st_npeer;
static UINT_PTR st_gamesock = (UINT_PTR)-1;
static struct { int len; int peer; unsigned char d[ST_QSZ]; } *st_q; static int st_qh, st_qt;
static int st_hosting_shown;

static void *(__cdecl *f_Friends)(void), *(__cdecl *f_User)(void), *(__cdecl *f_Msgs)(void);
static u64 (__cdecl *f_GetSteamID)(void*);
static int (__cdecl *f_SetRP)(void*, const char*, const char*);
static void (__cdecl *f_ClearRP)(void*);
static int (__cdecl *f_Send)(void*, const void *ident, const void *data, unsigned n, int flags, int chan);
static int (__cdecl *f_Recv)(void*, int chan, void **out, int max);
static int (__cdecl *f_Accept)(void*, const void *ident);
static void (__cdecl *f_IdClear)(void*);
static void (__cdecl *f_IdSet)(void*, u64);
static u64 (__cdecl *f_IdGet)(void*);
static void (__cdecl *f_MsgRelease)(void*);
static void (__cdecl *f_RunCallbacks)(void);
static void (__cdecl *f_Register)(void*, int);
static int (__cdecl *f_GetHUser)(void);
static int (__cdecl *f_Init)(void);

static int st_peer_of(u64 id, int add) {
    int i; for (i = 0; i < st_npeer; i++) if (st_peer[i] == id) return i;
    if (!add || st_npeer >= ST_MAXPEER) return -1;
    st_peer[st_npeer] = id; logf_("steam: peer %d = %llu (address 10.77.0.%d)", st_npeer, id, st_npeer + 1);
    return st_npeer++;
}
static int st_is_fake(const struct sa_in *a) { return a && a->ip[0] == 10 && a->ip[1] == 77 && a->ip[2] == 0 && a->ip[3] >= 1 && a->ip[3] <= ST_MAXPEER; }

/* ---- callbacks (CCallbackBase as MSVC lays it out: vptr, flags byte, callback id) ---- */
struct st_cb { void **vt; unsigned char flags; int id; };
static void __attribute__((thiscall)) st_cb_run2(struct st_cb *c, void *pv, int iofail, u64 call);
static void __attribute__((thiscall)) st_cb_run1(struct st_cb *c, void *pv);
static int  __attribute__((thiscall)) st_cb_size(struct st_cb *c);
static void *st_vt[3] = { (void*)st_cb_run2, (void*)st_cb_run1, (void*)st_cb_size };
static struct st_cb st_cb_sess = { st_vt, 0, 1251 };   /* SteamNetworkingMessagesSessionRequest_t */
static struct st_cb st_cb_join = { st_vt, 0, 337 };    /* GameRichPresenceJoinRequested_t */

static void st_relaunch(const char *args) {
    char exe[MAX_PATH], cmd[MAX_PATH + 600]; STARTUPINFOA si; PROCESS_INFORMATION pi;
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    snprintf(cmd, sizeof cmd, "\"%s\" -mpsecond %s", exe, args);
    memset(&si, 0, sizeof si); si.cb = sizeof si;
    logf_("steam: join requested while running, restarting as: %s", cmd);
    if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) TerminateProcess(GetCurrentProcess(), 0);
}
static void __attribute__((thiscall)) st_cb_run1(struct st_cb *c, void *pv) {
    if (c->id == 1251) {            /* someone wants to talk to us: accept while we host or know them */
        u64 id = f_IdGet(pv);
        int r = f_Accept(st_msgs, pv);
        logf_("steam: session request from %llu -> accept %d", id, r);
    } else if (c->id == 337) {      /* friend clicked Join Game while our game is running */
        const char *conn = (const char*)pv + 8;
        if (strstr(conn, "-fwsteam")) st_relaunch(conn);
    }
}
static void __attribute__((thiscall)) st_cb_run2(struct st_cb *c, void *pv, int iofail, u64 call) { st_cb_run1(c, pv); }
static int  __attribute__((thiscall)) st_cb_size(struct st_cb *c) { return c->id == 1251 ? 136 : 264; }

static void st_init(const char *cl) {
    const char *p;
    st_dll = GetModuleHandleA("steam_api.dll");
    if (!st_dll) { logf_("steam: steam_api.dll not loaded, Steam features off"); return; }
#define G(v, n) v = (void*)GetProcAddress(st_dll, n); if (!v) { logf_("steam: %s missing, Steam features off", n); return; }
    G(f_Friends, "SteamAPI_SteamFriends_v018") G(f_User, "SteamAPI_SteamUser_v023") G(f_Msgs, "SteamAPI_SteamNetworkingMessages_SteamAPI_v002")
    G(f_GetSteamID, "SteamAPI_ISteamUser_GetSteamID") G(f_SetRP, "SteamAPI_ISteamFriends_SetRichPresence") G(f_ClearRP, "SteamAPI_ISteamFriends_ClearRichPresence")
    G(f_Send, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser") G(f_Recv, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel")
    G(f_Accept, "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser")
    G(f_IdClear, "SteamAPI_SteamNetworkingIdentity_Clear") G(f_IdSet, "SteamAPI_SteamNetworkingIdentity_SetSteamID64") G(f_IdGet, "SteamAPI_SteamNetworkingIdentity_GetSteamID64")
    G(f_MsgRelease, "SteamAPI_SteamNetworkingMessage_t_Release") G(f_RunCallbacks, "SteamAPI_RunCallbacks") G(f_Register, "SteamAPI_RegisterCallback")
    G(f_GetHUser, "SteamAPI_GetHSteamUser") G(f_Init, "SteamAPI_Init")
#undef G
    st_q = VirtualAlloc(NULL, sizeof(*st_q) * ST_QN, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if ((p = strstr(cl, "-fwsteam "))) {        /* joining a Steam host: 10.77.0.1 is that user */
        u64 id = _strtoui64(p + 9, NULL, 10);
        if (id) st_peer_of(id, 1);
    }
    st_ok = 1;      /* the Steam interfaces themselves are fetched lazily: the game may start Steam after us */
}
/* called on the game thread (select hook); returns 1 once Steam is usable */
static int st_ready(void) {
    static DWORD last; static int tried, up; DWORD now;
    if (!st_ok) return 0;
    if (up) return 1;
    now = GetTickCount(); if (now - last < 1000) return 0; last = now;
    if (!f_GetHUser()) {                        /* nobody started Steam yet */
        if (++tried < 5) return 0;              /* give the game five seconds to do it */
        if (!f_Init()) { if (tried == 5) logf_("steam: SteamAPI_Init failed (is Steam running?)"); return 0; }
        logf_("steam: started the Steam API ourselves");
    }
    st_friends = f_Friends(); st_user = f_User(); st_msgs = f_Msgs();
    if (!st_friends || !st_user || !st_msgs) { logf_("steam: interfaces not available (%p %p %p)", st_friends, st_user, st_msgs); st_ok = 0; return 0; }
    st_me = f_GetSteamID(st_user);
    f_Register(&st_cb_sess, 1251); f_Register(&st_cb_join, 337);
    logf_("steam: ready, my id %llu", st_me);
    up = 1; return 1;
}
static void st_pump(void) {
    static DWORD lastcb, lastrp; DWORD now = GetTickCount(); void *m[32]; int n, i;
    if (!st_ready()) return;
    if (now - lastcb >= 30) { lastcb = now; f_RunCallbacks(); }
    while ((n = f_Recv(st_msgs, ST_CHANNEL, m, 32)) > 0) {
        for (i = 0; i < n; i++) {
            unsigned char *msg = m[i]; void *data = *(void**)msg; int len = *(int*)(msg + 4);
            u64 from = f_IdGet(msg + 12); int pi = st_peer_of(from, 1);
            int nx = (st_qt + 1) % ST_QN;
            if (pi >= 0 && len > 0 && len <= ST_QSZ && nx != st_qh) {
                st_q[st_qt].len = len; st_q[st_qt].peer = pi; memcpy(st_q[st_qt].d, data, len); st_qt = nx;
            }
            f_MsgRelease(msg);
        }
        if (n < 32) break;
    }
    if (now - lastrp >= 1000) {                 /* advertise a hosted game on the friends list */
        DWORD *obj = (DWORD*)0x6a1a48; int hosting = obj[0xf4/4] && obj[0x26b0/4] && obj[0x26b0/4] == obj[0x26b4/4];
        lastrp = now;
        if (hosting != st_hosting_shown) {
            if (hosting) {
                char c[128]; snprintf(c, sizeof c, "-client 10.77.0.1 -port 3658 -fwsteam %llu", st_me);
                f_SetRP(st_friends, "connect", c); f_SetRP(st_friends, "status", "Hosting a multiplayer game");
                logf_("steam: hosting, friends can join (%s)", c);
            } else { f_ClearRP(st_friends); logf_("steam: no longer hosting"); }
            st_hosting_shown = hosting;
        }
    }
}
/* returns 1 if the packet was sent through Steam */
static int st_sendto(const char *b, int n, const struct sa_in *to) {
    unsigned char ident[136]; int r, pi;
    if (!st_is_fake(to) || !st_ready()) return 0;
    pi = to->ip[3] - 1; if (pi >= st_npeer) return 1;      /* unknown peer: drop */
    f_IdClear(ident); f_IdSet(ident, st_peer[pi]);
    r = f_Send(st_msgs, ident, b, (unsigned)n, 32 /* unreliable, restart broken session */, ST_CHANNEL);
    if (r != 1) { static int e; if (e++ < 20) logf_("steam: send to %llu failed, result %d", st_peer[pi], r); }
    return 1;
}
/* returns length (>0) if a Steam packet was delivered */
static int st_recvfrom(UINT_PTR s, char *b, int n, struct sa_in *from, int *fl) {
    int len;
    if (s != st_gamesock || !st_q) return 0;
    st_pump();
    if (st_qh == st_qt) return 0;
    len = st_q[st_qh].len; if (len > n) len = n;
    memcpy(b, st_q[st_qh].d, len);
    if (from) { memset(from, 0, 16); from->fam = 2; from->port = sw16(3658); from->ip[0] = 10; from->ip[1] = 77; from->ip[2] = 0; from->ip[3] = (unsigned char)(st_q[st_qh].peer + 1); if (fl) *fl = 16; }
    st_qh = (st_qh + 1) % ST_QN;
    return len;
}
struct st_fdset { unsigned count; UINT_PTR s[64]; };
typedef int (WINAPI *select_t)(int, struct st_fdset*, struct st_fdset*, struct st_fdset*, void*);
static select_t o_select;
static int WINAPI my_select(int nf, struct st_fdset *r, struct st_fdset *w, struct st_fdset *e, void *tv) {
    int had = 0, res; unsigned i;
    if (r) for (i = 0; i < r->count && i < 64; i++) if (r->s[i] == st_gamesock) had = 1;
    if (had && st_q) st_pump();
    res = o_select(nf, r, w, e, tv);
    if (had && st_q && st_qh != st_qt) {
        int in = 0; if (res < 0) { res = 0; r->count = 0; }
        for (i = 0; i < r->count && i < 64; i++) if (r->s[i] == st_gamesock) in = 1;
        if (!in && r->count < 64) { r->s[r->count++] = st_gamesock; res++; }
    }
    return res;
}
