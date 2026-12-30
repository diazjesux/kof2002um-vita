/* steam.c - Steam falso "fuera de linea" para KOF 2002 UM.
 * Interfaces ISteamUser017, ISteamFriends014, ISteamUtils007, ISteamUserStats011,
 * ISteamMatchmaking009, ISteamNetworking005 con el numero exacto de argumentos por metodo
 * (thiscall: 'this' va en ecx, el metodo saca sus argumentos de la pila).
 */
#include "host.h"

enum { K0, KSTR_NAME, KSTR_LANG, KSID, KU64, KONE, KAPPID, KSTR_EMPTY };
typedef struct { const char *name; int nargs; int kind; } SM;

static const SM USER[] = {
    {"GetHSteamUser",0,KONE},{"BLoggedOn",0,K0},{"GetSteamID",1,KSID},{"InitiateGameConnection",7,K0},
    {"TerminateGameConnection",2,K0},{"TrackAppUsageEvent",4,K0},{"GetUserDataFolder",2,K0},{"StartVoiceRecording",0,K0},
    {"StopVoiceRecording",0,K0},{"GetAvailableVoice",3,K0},{"GetVoice",9,K0},{"DecompressVoice",6,K0},
    {"GetVoiceOptimalSampleRate",0,K0},{"GetAuthSessionTicket",3,K0},{"BeginAuthSession",4,K0},{"EndAuthSession",2,K0},
    {"CancelAuthTicket",1,K0},{"UserHasLicenseForApp",3,K0},{"BIsBehindNAT",0,K0},{"AdvertiseGame",4,K0},
    {"RequestEncryptedAppTicket",2,KU64},{"GetEncryptedAppTicket",3,K0},{"GetGameBadgeLevel",2,K0},{"GetPlayerSteamLevel",0,K0},
};
static const SM FRIENDS[] = {
    {"GetPersonaName",0,KSTR_NAME},{"SetPersonaName",1,KU64},{"GetPersonaState",0,KONE},{"GetFriendCount",1,K0},
    {"GetFriendByIndex",3,KSID},{"GetFriendRelationship",2,K0},{"GetFriendPersonaState",2,K0},{"GetFriendPersonaName",2,KSTR_NAME},
    {"GetFriendGamePlayed",3,K0},{"GetFriendPersonaNameHistory",3,KSTR_EMPTY},{"HasFriend",3,K0},{"GetClanCount",0,K0},
    {"GetClanByIndex",2,KSID},{"GetClanName",2,KSTR_EMPTY},{"GetClanTag",2,KSTR_EMPTY},{"GetClanActivityCounts",5,K0},
    {"DownloadClanActivityCounts",2,KU64},{"GetFriendCountFromSource",2,K0},{"GetFriendFromSourceByIndex",4,KSID},{"IsUserInSource",4,K0},
    {"SetInGameVoiceSpeaking",3,K0},{"ActivateGameOverlay",1,K0},{"ActivateGameOverlayToUser",3,K0},{"ActivateGameOverlayToWebPage",1,K0},
    {"ActivateGameOverlayToStore",2,K0},{"SetPlayedWith",2,K0},{"ActivateGameOverlayInviteDialog",2,K0},{"GetSmallFriendAvatar",2,K0},
    {"GetMediumFriendAvatar",2,K0},{"GetLargeFriendAvatar",2,K0},{"RequestUserInformation",3,K0},{"RequestClanOfficerList",2,KU64},
    {"GetClanOwner",3,KSID},{"GetClanOfficerCount",2,K0},{"GetClanOfficerByIndex",4,KSID},{"GetUserRestrictions",0,K0},
    {"SetRichPresence",2,K0},{"ClearRichPresence",0,K0},{"GetFriendRichPresence",3,KSTR_EMPTY},{"GetFriendRichPresenceKeyCount",2,K0},
    {"GetFriendRichPresenceKeyByIndex",3,KSTR_EMPTY},{"RequestFriendRichPresence",2,K0},{"InviteUserToGame",3,K0},{"GetCoplayFriendCount",0,K0},
    {"GetCoplayFriend",2,KSID},{"GetFriendCoplayTime",2,K0},{"GetFriendCoplayGame",2,K0},{"JoinClanChatRoom",2,KU64},
    {"LeaveClanChatRoom",2,K0},{"GetClanChatMemberCount",2,K0},{"GetChatMemberByIndex",4,KSID},{"SendClanChatMessage",3,K0},
    {"GetClanChatMessage",7,K0},{"IsClanChatAdmin",4,K0},{"IsClanChatWindowOpenInSteam",2,K0},{"OpenClanChatWindowInSteam",2,K0},
    {"CloseClanChatWindowInSteam",2,K0},{"SetListenForFriendsMessages",1,K0},{"ReplyToFriendMessage",3,K0},{"GetFriendMessage",6,K0},
    {"GetFollowerCount",2,KU64},{"IsFollowing",2,KU64},{"EnumerateFollowingList",1,KU64},
};
static const SM UTILS[] = {
    {"GetSecondsSinceAppActive",0,K0},{"GetSecondsSinceComputerActive",0,K0},{"GetConnectedUniverse",0,KONE},{"GetServerRealTime",0,K0},
    {"GetIPCountry",0,KSTR_EMPTY},{"GetImageSize",3,K0},{"GetImageRGBA",3,K0},{"GetCSERIPPort",2,K0},
    {"GetCurrentBatteryPower",0,K0},{"GetAppID",0,KAPPID},{"SetOverlayNotificationPosition",1,K0},{"IsAPICallCompleted",3,K0},
    {"GetAPICallFailureReason",2,K0},{"GetAPICallResult",6,K0},{"RunFrame",0,K0},{"GetIPCCallCount",0,K0},
    {"SetWarningMessageHook",1,K0},{"IsOverlayEnabled",0,K0},{"BOverlayNeedsPresent",0,K0},{"CheckFileSignature",1,KU64},
    {"ShowGamepadTextInput",5,K0},{"GetEnteredGamepadTextLength",0,K0},{"GetEnteredGamepadTextInput",2,K0},{"GetSteamUILanguage",0,KSTR_LANG},
    {"IsSteamRunningInVR",0,K0},
};
static const SM STATS[] = {
    {"RequestCurrentStats",0,KONE},{"GetStat",2,K0},{"GetStat",2,K0},{"SetStat",2,K0},
    {"SetStat",2,K0},{"UpdateAvgRateStat",4,K0},{"GetAchievement",2,K0},{"SetAchievement",1,K0},
    {"ClearAchievement",1,K0},{"GetAchievementAndUnlockTime",3,K0},{"StoreStats",0,K0},{"GetAchievementIcon",1,K0},
    {"GetAchievementDisplayAttribute",2,KSTR_EMPTY},{"IndicateAchievementProgress",3,K0},{"GetNumAchievements",0,K0},{"GetAchievementName",1,KSTR_EMPTY},
    {"RequestUserStats",2,KU64},{"GetUserStat",4,K0},{"GetUserStat",4,K0},{"GetUserAchievement",4,K0},
    {"GetUserAchievementAndUnlockTime",5,K0},{"ResetAllStats",1,K0},{"FindOrCreateLeaderboard",3,KU64},{"FindLeaderboard",1,KU64},
    {"GetLeaderboardName",2,KSTR_EMPTY},{"GetLeaderboardEntryCount",2,K0},{"GetLeaderboardSortMethod",2,K0},{"GetLeaderboardDisplayType",2,K0},
    {"DownloadLeaderboardEntries",5,KU64},{"DownloadLeaderboardEntriesForUsers",4,KU64},{"GetDownloadedLeaderboardEntry",6,K0},{"UploadLeaderboardScore",6,KU64},
    {"AttachLeaderboardUGC",4,KU64},{"GetNumberOfCurrentPlayers",0,KU64},{"RequestGlobalAchievementPercentages",0,KU64},{"GetMostAchievedAchievementInfo",4,K0},
    {"GetNextMostAchievedAchievementInfo",5,K0},{"GetAchievementAchievedPercent",2,K0},{"RequestGlobalStats",1,KU64},{"GetGlobalStat",2,K0},
    {"GetGlobalStat",2,K0},{"GetGlobalStatHistory",3,K0},{"GetGlobalStatHistory",3,K0},
};
static const SM MATCH[] = {
    {"GetFavoriteGameCount",0,K0},{"GetFavoriteGame",7,K0},{"AddFavoriteGame",6,K0},{"RemoveFavoriteGame",5,K0},
    {"RequestLobbyList",0,KU64},{"AddRequestLobbyListStringFilter",3,K0},{"AddRequestLobbyListNumericalFilter",3,K0},{"AddRequestLobbyListNearValueFilter",2,K0},
    {"AddRequestLobbyListFilterSlotsAvailable",1,K0},{"AddRequestLobbyListDistanceFilter",1,K0},{"AddRequestLobbyListResultCountFilter",1,K0},{"AddRequestLobbyListCompatibleMembersFilter",2,K0},
    {"GetLobbyByIndex",2,KSID},{"CreateLobby",2,KU64},{"JoinLobby",2,KU64},{"LeaveLobby",2,K0},
    {"InviteUserToLobby",4,K0},{"GetNumLobbyMembers",2,K0},{"GetLobbyMemberByIndex",4,KSID},{"GetLobbyData",3,KSTR_EMPTY},
    {"SetLobbyData",4,K0},{"GetLobbyDataCount",2,K0},{"GetLobbyDataByIndex",7,K0},{"DeleteLobbyData",3,K0},
    {"GetLobbyMemberData",5,KSTR_EMPTY},{"SetLobbyMemberData",4,K0},{"SendLobbyChatMsg",4,K0},{"GetLobbyChatEntry",7,K0},
    {"RequestLobbyData",2,K0},{"SetLobbyGameServer",6,K0},{"GetLobbyGameServer",5,K0},{"SetLobbyMemberLimit",3,K0},
    {"GetLobbyMemberLimit",2,K0},{"SetLobbyType",3,K0},{"SetLobbyJoinable",3,K0},{"GetLobbyOwner",3,KSID},
    {"SetLobbyOwner",4,K0},{"SetLinkedLobby",4,K0},
};
static const SM NET[] = {
    {"SendP2PPacket",6,K0},{"IsP2PPacketAvailable",2,K0},{"ReadP2PPacket",5,K0},{"AcceptP2PSessionWithUser",2,K0},
    {"CloseP2PSessionWithUser",2,K0},{"CloseP2PChannelWithUser",3,K0},{"GetP2PSessionState",3,K0},{"AllowP2PPacketRelay",1,K0},
    {"CreateListenSocket",4,K0},{"CreateP2PConnectionSocket",5,K0},{"CreateConnectionSocket",3,K0},{"DestroySocket",2,K0},
    {"DestroyListenSocket",2,K0},{"SendDataOnSocket",4,K0},{"IsDataAvailableOnSocket",2,K0},{"RetrieveDataFromSocket",4,K0},
    {"IsDataAvailable",3,K0},{"RetrieveData",5,K0},{"GetSocketInfo",5,K0},{"GetListenSocketInfo",3,K0},
    {"GetSocketConnectionType",1,K0},{"GetMaxPacketSize",1,K0},
};

#define MAXM 512
static const SM *SLOT[MAXM];
static const char *SLOT_IF[MAXM];
static int base_host_index;
extern int HOST_CUR;
static u32 str_name, str_lang, str_empty;

static void steam_method(void){
    int i = HOST_CUR - base_host_index;
    const SM *m = (i >= 0 && i < MAXM) ? SLOT[i] : NULL;
    if (!m){ host_log("[steam] metodo desconocido\n"); exit(12); }
    if (LOG_API) host_log("  [steam] %s::%s\n", SLOT_IF[i], m->name);
    u32 ret = 0;
    switch (m->kind){
        case KONE: ret = 1; break;
        case KAPPID: ret = 222440; break;
        case KSTR_NAME: ret = str_name; break;
        case KSTR_LANG: ret = str_lang; break;
        case KSTR_EMPTY: ret = str_empty; break;
        case KSID: { u32 p = ARG(0); WR32(p, 1); WR32(p + 4, 0x01100001); ret = p; break; }
        case KU64: R.edx = 0; ret = 0; break;
    }
    RET(ret, m->nargs);
}

static int nslots;
static u32 make_iface(const char *name, const SM *tab, int n){
    u32 vt = galloc(4 * n);
    for (int i = 0; i < n; i++){
        u32 a = host_register(tab[i].name, steam_method);
        int hi = (int)((a - 0xF0000000u) / 16u);
        if (!nslots) base_host_index = hi;
        SLOT[hi - base_host_index] = &tab[i];
        SLOT_IF[hi - base_host_index] = name;
        nslots++;
        WR32(vt + 4 * i, a);
    }
    u32 obj = galloc(8);
    WR32(obj, vt);
    return obj;
}

static u32 I_USER, I_FRIENDS, I_UTILS, I_STATS, I_MATCH, I_NET;
static void steam_setup(void){
    if (I_USER) return;
    str_name = gstrdup("Player");
    str_lang = gstrdup("english");
    str_empty = gstrdup("");
#define N(t) (int)(sizeof t / sizeof t[0])
    I_USER = make_iface("ISteamUser", USER, N(USER));
    I_FRIENDS = make_iface("ISteamFriends", FRIENDS, N(FRIENDS));
    I_UTILS = make_iface("ISteamUtils", UTILS, N(UTILS));
    I_STATS = make_iface("ISteamUserStats", STATS, N(STATS));
    I_MATCH = make_iface("ISteamMatchmaking", MATCH, N(MATCH));
    I_NET = make_iface("ISteamNetworking", NET, N(NET));
}

/* exportadas de steam_api.dll (cdecl) */
void SteamAPI_Init(void){ host_log("[KOF] SteamAPI_Init -> Steam falso (fuera de linea)\n"); steam_setup(); RETC(1); }
void SteamUser(void){ steam_setup(); RETC(I_USER); }
void SteamFriends(void){ steam_setup(); RETC(I_FRIENDS); }
void SteamUtils(void){ steam_setup(); RETC(I_UTILS); }
void SteamUserStats(void){ steam_setup(); RETC(I_STATS); }
void SteamMatchmaking(void){ steam_setup(); RETC(I_MATCH); }
void SteamNetworking(void){ steam_setup(); RETC(I_NET); }
