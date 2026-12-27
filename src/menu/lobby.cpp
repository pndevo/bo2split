#include "core/common.h"
#include "shadow/shadow.h"
#include "core/dev.h"
#include "engine/common.h"
#include "engine/client.h"
#include "engine/ui.h"
#include "engine/server.h"
#include "hud/draw2d.h"

// Players join in the lobby (lobby_join=1).
//
// While the local lobby is open the DLL reads the pads itself: A on a pad that no player
// has joins the next player (2, 3, 4), B on a joined pad leaves. The list of joined pads
// replaces extra_players and p2_pad .. p4_pad: PlayerDevice and the shadow client counts ask here.
// Player 1 keeps the device of p1_pad (by default the first connected pad); its pad cannot join.
//
// Each joined player is shown by the game's own lobby: a party member is written into the
// party (0x011c7550, members from +0x208, 0x148 bytes each: status +0 with 3 = there, XUID
// +0x38, name +0x40), a copy of the host's member with the name and the XUID the shadow
// client connects with (host name + " n", host XUID + n). The lobby then lists the rows and
// counts the players (0x005600e0), and getnumexpectedplayers gets the right number from the
// engine. The lobby builds its list again on the LUI event party_joined (gamelobby_update,
// partylobby_update and party_statechanged do not).

namespace {

constexpr uintptr_t kMembers = engine::kParty + 0x208;
constexpr size_t kMemberSize = 0x148;
constexpr WORD kPadA = 0x1000, kPadB = 0x2000, kPadX = 0x4000, kPadY = 0x8000;

int g_joinPad[3] = {-1, -1, -1}; // pad of players 2, 3, 4
int g_joined;                    // how many of them
int g_written;                   // member slots 1..n this code filled
WORD g_prev[4];
bool g_listShown = true; // read in LobbyFrame, on the main thread

struct PadState {
    DWORD packet;
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};

bool PartyActive() {
    return engine::Party_IsActive(engine::kParty);
}

// The lobby is open and player 1 is not in a match or loading into one.
bool InLobby() {
    if (!g_lobbyOpened || g_p2.started) return false;
    if (*(const uint32_t*)(engine::kUiState + 8) >= 5) return false;
    return PartyActive();
}

void WriteMembers() {
    uint8_t* host = (uint8_t*)kMembers;
    if (host[0] < 3) return; // no host member yet
    bool changed = false;
    for (int i = 1; i <= 3; ++i) {
        uint8_t* m = (uint8_t*)(kMembers + i * kMemberSize);
        if (i <= g_joined) {
            uint64_t xuid = *(const uint64_t*)(host + 0x38) + (uint64_t)i;
            if (m[0] >= 3 && *(const uint64_t*)(m + 0x38) == xuid) continue;
            memcpy(m, host, kMemberSize);
            *(uint64_t*)(m + 0x38) = xuid;
            char name[32];
            _snprintf_s(name, sizeof(name), _TRUNCATE, "%.28s %d", (const char*)(host + 0x40), i);
            memset(m + 0x40, 0, 32);
            memcpy(m + 0x40, name, strlen(name));
            changed = true;
        } else if (i <= g_written && m[0]) {
            memset(m, 0, kMemberSize);
            changed = true;
        }
    }
    g_written = g_joined;
    if (changed) {
        bool sent = LuiEvent(0, "party_joined");
        Log("[lobby] party members written for %d joined players, party_joined %s", g_joined,
            sent ? "sent" : "not sent");
    }
}

// The hint line. 0x004ad520(localClient) is the second of two debug text draws at the end
// of UpdateScreenRenderLocalViews (0x0055c522); it runs every frame, also in the menus, after
// the menu is drawn. The hook draws one line before it with the engine's text draw
// 0x004b7ff0(localClient, screen placement, x, y, x scale, y scale, text, colour, style, font):
// virtual 640x480 coordinates of the placement 0x011e29d0, style & 3 == 3 centres on x,
// style & 0xc == 4 moves y down by the font height. Fonts: the UI's small font 0x02879010,
// else the dev font the debug draws use (0x00553940 registers it).
void* oDebugDraw;
const uint8_t kProDebugDraw[8] = {0x83, 0xec, 0x2c, 0xa1, 0xd8, 0x0f, 0x06, 0x01};

void DrawLine(int lc, float x, float y, float scale, const char* text, const float* colour, void* font) {
    engine::CG_DrawTextAligned(lc, engine::kScrPlaceText, x, y, scale, scale, text, colour, 4, font);
}

void WriteIni(const wchar_t* key, const wchar_t* value) {
    wchar_t ini[MAX_PATH];
    lstrcpynW(ini, g_gameDir, MAX_PATH);
    lstrcatW(ini, L"bo2ss.ini");
    WritePrivateProfileStringW(L"bo2ss", key, value, ini);
}

// The DLC maps: Y in the lobby goes through TranZit and the maps whose file is in zone\all, which is
// where Steam puts the maps the player owns. The lobby's own map choice shows the base game's only.
// Without a DLC map nothing is shown and Y does nothing.
struct Map {
    const wchar_t *map, *location, *gametype;
    const char* name;
};
const Map kMaps[] = {
    {L"zm_transit", L"transit", L"zclassic", "TRANZIT"},   {L"zm_nuked", L"nuked", L"zstandard", "NUKETOWN"},
    {L"zm_highrise", L"rooftop", L"zclassic", "DIE RISE"}, {L"zm_prison", L"prison", L"zclassic", "MOB OF THE DEAD"},
    {L"zm_buried", L"processing", L"zclassic", "BURIED"},  {L"zm_tomb", L"tomb", L"zclassic", "ORIGINS"},
};
constexpr int kMapCount = sizeof(kMaps) / sizeof(kMaps[0]);
unsigned InstalledMaps() { // a bit per entry; looked up once, the files do not change while the game runs
    static unsigned mask;
    if (mask) return mask;
    mask = 1;
    for (int i = 1; i < kMapCount; ++i) {
        wchar_t path[MAX_PATH];
        _snwprintf_s(path, _TRUNCATE, L"%lszone\\all\\%ls.ff", g_gameDir, kMaps[i].map);
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) mask |= 1u << i;
    }
    Log("[lobby] installed maps: %02x", mask);
    return mask;
}
const char* DvarText(uintptr_t dvar) {
    const uint8_t* d = *(const uint8_t* const*)dvar;
    const char* t = d ? *(const char* const*)(d + 0x18) : nullptr;
    return t ? t : "";
}
int CurrentMap() { // -1 = another one (a survival place of the base map)
    char map[64], location[64];
    for (int i = 0; i < kMapCount; ++i) {
        sprintf_s(map, "%ls", kMaps[i].map);
        sprintf_s(location, "%ls", kMaps[i].location);
        if (_stricmp(DvarText(engine::kUiMapnameDvar), map) == 0 &&
            _stricmp(DvarText(engine::kUiZmMapStartLocationDvar), location) == 0)
            return i;
    }
    return -1;
}
void NextMap() {
    unsigned maps = InstalledMaps();
    if (maps == 1) return;
    int i = CurrentMap();
    do
        i = (i + 1) % kMapCount;
    while (!(maps & (1u << i)));
    const Map& m = kMaps[i];
    char text[96];
    sprintf_s(text, "%ls", m.gametype);
    engine::SetGametype(text, 1, 0);
    sprintf_s(text, "set ui_mapname %ls\nset ui_zm_mapstartlocation %ls\n", m.map, m.location);
    engine::Cbuf_AddText(0, text);
    WriteIni(L"map", m.map);
    WriteIni(L"startlocation", m.location);
    WriteIni(L"gametype", m.gametype);
    LuiEvent(0, "party_joined"); // the lobby builds itself again
    Log("[lobby] map %ls, start location %ls, game type %ls", m.map, m.location, m.gametype);
}

// The layout of the split screen: X in the lobby, kept in bo2ss.ini. Two players: split_vertical, three:
// layout_three_players.
const wchar_t* LayoutKey() {
    return g_joined <= 1 ? L"split_vertical" : g_joined == 2 ? L"layout_three_players" : nullptr;
}
void ToggleLayout() {
    const wchar_t* key = LayoutKey();
    if (!key) return;
    bool on = ReadIniInt(key, 1) == 0;
    WriteIni(key, on ? L"1" : L"0");
    Log("[lobby] %ls=%d", key, on);
}
// The setting by name and value, the key that changes it, and the two layouts as small screens.
void DrawLayouts(float x, float y, float unit, void* font) {
    const wchar_t* key = LayoutKey();
    if (!key) return;
    static const float kOn[4] = {1, 0.41f, 0.08f, 1}, kOff[4] = {0.35f, 0.35f, 0.35f, 1},
                       kText[4] = {0.75f, 0.75f, 0.75f, 1}, kWhite[4] = {1, 1, 1, 1};
    bool one = ReadIniInt(key, 1) != 0;
    const char* value =
        g_joined <= 1 ? (one ? "LEFT / RIGHT" : "TOP / BOTTOM") : (one ? "1 WIDE + 2 SMALL" : "3 EQUAL PARTS");
    Draw2DText(x, y, 32 * unit, "SPLIT SCREEN", kWhite, font);
    Draw2DText(x + 230 * unit, y, 32 * unit, value, kOn, font);
    Draw2DText(x, y + 46 * unit, 26 * unit, "Press X to change", kText, font);
    x += 230 * unit;
    y += 44 * unit;
    for (int i = 0; i < 2; ++i) {
        const float* c = (i == 0) == one ? kOn : kOff;
        const float w = 56 * unit, h = 32 * unit, gap = 2 * unit, hw = (w - gap) / 2, hh = (h - gap) / 2;
        if (g_joined <= 1 && i == 0) { // left and right
            Draw2DRect(x, y, hw, h, c);
            Draw2DRect(x + hw + gap, y, hw, h, c);
        } else {
            Draw2DRect(x, y, g_joined == 2 && i == 1 ? hw : w, hh, c);
            if (g_joined == 2 && i == 1) Draw2DRect(x + hw + gap, y, hw, hh, c);
            Draw2DRect(x, y + hh + gap, g_joined <= 1 ? w : hw, hh, c);
            if (g_joined == 2 && i == 0) Draw2DRect(x + hw + gap, y + hh + gap, hw, hh, c);
        }
        x += w + 14 * unit;
    }
}

void __cdecl HookDebugDraw(int lc) {
    if (LobbyJoinOn() && ReadIniInt(L"lobby_hint", 1) && InLobby() && g_listShown) {
        void* font = UiFont();
        if (font) {
            static const float kBlack[4] = {0, 0, 0, 0.8f}, kWhite[4] = {0.75f, 0.75f, 0.75f, 1};
            char text[96];
            if (g_joined >= 3)
                _snprintf_s(text, sizeof(text), _TRUNCATE, "4 players. Gamepad: B = leave");
            else
                _snprintf_s(text, sizeof(text), _TRUNCATE, "Player %d: press A on a gamepad to join%s", g_joined + 2,
                            g_joined ? " (B = leave)" : "");
            // Keys in pixels of a 1920x1080 screen; virtual = (pixel - 144) / 2.25 on x, pixel / 2.25 on y.
            // The line sits under the last player row of the list and moves down with each joined player.
            float x = (ReadIniInt(L"lobby_hint_x", 1068) - 144) / 2.25f;
            float y = (ReadIniInt(L"lobby_hint_y", 136) + g_joined * ReadIniInt(L"lobby_hint_step", 45)) / 2.25f;
            float scale = ReadIniInt(L"lobby_hint_scale", 55) / 100.0f;
            DrawLine(lc, x + 1, y + 1, scale, text, kBlack, font);
            DrawLine(lc, x, y, scale, text, kWhite, font);
            float unit = (float)*(const int*)engine::kVidHeight / 1080.0f;
            float px = ReadIniInt(L"lobby_hint_x", 1068) * unit;
            float py = (ReadIniInt(L"lobby_hint_y", 136) + g_joined * ReadIniInt(L"lobby_hint_step", 45) + 150) * unit;
            DrawLayouts(px, py, unit, font);
            if (InstalledMaps() != 1) {
                int m = CurrentMap();
                static const float kName[4] = {1, 1, 1, 1}, kValue[4] = {1, 0.41f, 0.08f, 1};
                if (LayoutKey()) py += 100 * unit;
                Draw2DText(px, py, 32 * unit, "DLC MAP", kName, font);
                Draw2DText(px + 230 * unit, py, 32 * unit, m < 0 ? "..." : kMaps[m].name, kValue, font);
                Draw2DText(px, py + 46 * unit, 26 * unit, "Press Y to change", kWhite, font);
            }
        }
    }
    ((void(__cdecl*)(int))oDebugDraw)(lc);
}

} // namespace

extern const Detour kLobbyHintHook = {"lobby hint line (debug text draw)",
                                      0x004ad520,
                                      kProDebugDraw,
                                      sizeof(kProDebugDraw),
                                      (void*)HookDebugDraw,
                                      &oDebugDraw};

bool LobbyJoinOn() {
    return ReadIniInt(L"lobby_join", 1) != 0;
}
int LobbyJoined() {
    return g_joined;
}
int LobbyPad(int player) {
    return (player >= 1 && player <= g_joined) ? g_joinPad[player - 1] : -1;
}

void LobbyFrame() {
    if (!LobbyJoinOn()) return;
    if (!InLobby()) {
        memset(g_prev, 0xff, sizeof(g_prev));
        return;
    } // no edge from a button held through the match
    g_listShown = LobbyListShown();
    int p1 = PlayerDevice(0);
    for (int pad = 0; pad < 4; ++pad) {
        PadState s = {};
        bool there = pGetState && pGetState((DWORD)pad, &s) == ERROR_SUCCESS;
        WORD pressed = there ? (WORD)(s.buttons & ~g_prev[pad]) : 0;
        g_prev[pad] = there ? s.buttons : 0;
        DevLobbyPad(pad, &there, &pressed);
        if (there && (pressed & kPadX) && g_listShown) ToggleLayout();
        if (there && (pressed & kPadY) && g_listShown) NextMap();
        int slot = -1;
        for (int i = 0; i < g_joined; ++i)
            if (g_joinPad[i] == pad) slot = i;
        if (!there && slot < 0) continue;
        if (slot < 0 && (pressed & kPadA) && pad != p1 && g_joined < 3) {
            g_joinPad[g_joined++] = pad;
            Log("[lobby] pad %d joins as player %d (connection state %u)", pad, g_joined + 1,
                *(const uint32_t*)(engine::kUiState + 8));
        } else if (slot >= 0 && ((pressed & kPadB) || !there)) {
            Log("[lobby] pad %d leaves (player %d)%s", pad, slot + 2, there ? "" : ", pad gone");
            for (int i = slot; i < g_joined - 1; ++i)
                g_joinPad[i] = g_joinPad[i + 1];
            g_joinPad[--g_joined] = -1;
        }
    }
    WriteMembers();
}
