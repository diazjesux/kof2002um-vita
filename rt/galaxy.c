/* galaxy.c - GOG Galaxy falso "sin conexion" para la version GOG de KOF 2002 UM (Galaxy.dll).
 * El juego funciona sin cuenta: aqui GetLastError() siempre devuelve un error, asi que el juego
 * marca Galaxy como no disponible. Solo se definen los metodos que el .exe usa, con el numero
 * exacto de argumentos (thiscall: 'this' va en ecx, el metodo saca sus argumentos de la pila).
 * El indice de cada metodo es su desplazamiento en la vtable / 4 (sacado del .exe). */
#include "host.h"

enum { K0, KSTR_NAME, KSTR_EMPTY, KSID, KIFACE, KERR };
typedef struct { int slot; const char *name; int nargs; int kind; int arg; } GM;
enum { I_GALAXY, I_ERRMAN, I_REG, I_USER, I_STATS, I_FRIENDS, I_MATCH, I_NET, I_ERROR, I_N };

static const GM GALAXY[] = {
    {0x08/4,"Init",3,K0},{0x10/4,"Shutdown",0,K0},{0x14/4,"User",0,KIFACE,I_USER},{0x18/4,"Friends",0,KIFACE,I_FRIENDS},
    {0x20/4,"Matchmaking",0,KIFACE,I_MATCH},{0x24/4,"Networking",0,KIFACE,I_NET},{0x2c/4,"Stats",0,KIFACE,I_STATS},
    {0x40/4,"ListenerRegistrar",0,KIFACE,I_REG},{0x48/4,"ProcessData",0,K0},{-1}
};
static const GM ERRMAN[] = { {1,"GetLastError",0,KERR},{-1} };
static const GM REG[] = { {1,"Register",2,K0},{2,"Unregister",2,K0},{-1} };
static const GM USER[] = { {0x08/4,"GetGalaxyID",1,KSID},{0x18/4,"SignIn",1,K0},{-1} };
static const GM STATS[] = {
    {0x04/4,"RequestUserStatsAndAchievements",2,K0},{0x08/4,"GetStatInt",3,K0},{0x10/4,"SetStatInt",2,K0},
    {0x1c/4,"GetAchievement",5,K0},{0x20/4,"SetAchievement",1,K0},{0x28/4,"StoreStatsAndAchievements",0,K0},
    {0x44/4,"RequestLeaderboards",0,K0},{0x58/4,"RequestLeaderboardEntriesGlobal",3,K0},
    {0x5c/4,"RequestLeaderboardEntriesAroundUser",5,K0},{0x60/4,"RequestLeaderboardEntriesForUsers",3,K0},
    {0x68/4,"GetRequestedLeaderboardEntryWithDetails",7,K0},{0x6c/4,"SetLeaderboardScore",3,K0},
    {0x70/4,"SetLeaderboardScoreWithDetails",5,K0},{-1}
};
static const GM FRIENDS[] = {
    {0x14/4,"GetPersonaName",0,KSTR_NAME},{0x20/4,"GetFriendPersonaName",2,KSTR_NAME},{0x40/4,"RequestFriendList",0,K0},
    {0x48/4,"GetFriendCount",0,K0},{0x4c/4,"GetFriendByIndex",2,KSID},{0x8c/4,"ShowOverlayInviteDialog",1,K0},{-1}
};
static const GM MATCH[] = {
    {0x04/4,"CreateLobby",4,K0},{0x08/4,"RequestLobbyList",1,K0},{0x10/4,"AddRequestLobbyListFilter",3,K0},
    {0x18/4,"GetLobbyByIndex",2,KSID},{0x1c/4,"JoinLobby",2,K0},{0x20/4,"LeaveLobby",2,K0},
    {0x2c/4,"GetNumLobbyMembers",2,K0},{0x30/4,"GetLobbyMemberByIndex",4,KSID},{0x34/4,"SetLobbyType",3,K0},
    {0x3c/4,"SetLobbyJoinable",3,K0},{0x44/4,"RequestLobbyData",2,K0},{0x48/4,"GetLobbyData",3,KSTR_EMPTY},
    {0x50/4,"SetLobbyData",4,K0},{-1}
};
static const GM NET[] = { {0x04/4,"SendP2PPacket",6,K0},{0x0c/4,"IsP2PPacketAvailable",2,K0},{0x10/4,"ReadP2PPacket",5,K0},{-1} };
static const GM ERROR_[] = { {1,"GetName",0,KSTR_EMPTY},{2,"GetMsg",0,KSTR_EMPTY},{-1} };

static const struct { const char *name; const GM *tab; } IF[I_N] = {
    {"IGalaxy",GALAXY},{"IErrorManager",ERRMAN},{"IListenerRegistrar",REG},{"IUser",USER},{"IStats",STATS},
    {"IFriends",FRIENDS},{"IMatchmaking",MATCH},{"INetworking",NET},{"IError",ERROR_}
};
#define VT_SLOTS 40
static u32 OBJ[I_N], str_name, str_empty;
static int base_host = -1;

static void galaxy_method(void){
    int i = HOST_CUR - base_host, itf = i / VT_SLOTS, slot = i % VT_SLOTS;
    const GM *m = NULL;
    if (i >= 0 && itf < I_N) for (const GM *t = IF[itf].tab; t->slot >= 0; t++) if (t->slot == slot){ m = t; break; }
    if (!m){ host_log("[galaxy] metodo no previsto: %s vtable+0x%x (llamado desde %08x)\n", i >= 0 && itf < I_N ? IF[itf].name : "?", slot * 4, RD32(R.esp)); exit(12); }
    if (LOG_API) host_log("  [galaxy] %s::%s\n", IF[itf].name, m->name);
    u32 ret = 0;
    switch (m->kind){
        case KSTR_NAME:  ret = str_name; break;
        case KSTR_EMPTY: ret = str_empty; break;
        case KSID: { u32 p = ARG(0); WR32(p, 0); WR32(p + 4, 0); ret = p; break; }   /* id de 64 bits por puntero oculto */
        case KIFACE: ret = OBJ[m->arg]; break;
        case KERR: ret = OBJ[I_ERROR]; break;
    }
    RET(ret, m->nargs);
}
static void setup(void){
    if (base_host >= 0) return;
    str_name = gstrdup("Player");
    str_empty = gstrdup("");
    for (int k = 0; k < I_N; k++){
        u32 vt = galloc(4 * VT_SLOTS);
        for (int s = 0; s < VT_SLOTS; s++){
            u32 a = host_register(IF[k].name, galaxy_method);
            if (base_host < 0) base_host = (int)((a - 0xF0000000u) / 16u);
            WR32(vt + 4 * s, a);
        }
        OBJ[k] = galloc(8);
        WR32(OBJ[k], vt);
    }
    host_log("[KOF] Galaxy falso (sin conexion)\n");
}

/* exportadas de Galaxy.dll (cdecl) */
static void CreateInstance(void){ setup(); RETC(OBJ[I_GALAXY]); }
static void GetInstance(void){ setup(); RETC(OBJ[I_GALAXY]); }
static void GetErrorManager(void){ setup(); RETC(OBJ[I_ERRMAN]); }
static void ResetInstance(void){ RETC(0); }

gfn galaxy_lookup(const char *n){
    if (strncmp(n, "Galaxy.dll!?", 12)) return NULL;
    n += 12;
    if (!strncmp(n, "CreateInstance@", 15)) return CreateInstance;
    if (!strncmp(n, "GetInstance@", 12)) return GetInstance;
    if (!strncmp(n, "GetErrorManager@", 16)) return GetErrorManager;
    if (!strncmp(n, "ResetInstance@", 14)) return ResetInstance;
    return NULL;
}
