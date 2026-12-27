#include "core/common.h"
#include "shadow/shadow.h"
#include "engine/client.h"
#include "engine/common.h"
#include "engine/ui.h"
#include "hud/draw2d.h"

// The pause menu of players 2 to 4 (player_pause_menu=1), and the aim assist of each player.
//
// The game's pause menu belongs to player 1's root. While it is up, every shadow player gets a page
// with the same entries inside its own view: resume, restart level, controller options (the game's own
// page, player_menu.cpp), aim assist, end game. The page is drawn here with the calls of hud/draw2d.cpp
// after the views (PauseMenuDraw); the texts are the game's, in the game's language.
//
// Restart and end first take the pause away the way B in player 1's menu does, then send what the
// game's own entries send (seen at Cbuf_AddText 0x006bbc50):
//   restart  stopControllerRumble / fade 0 0 0 255 0 0 1 / silence / fast_restart
//   end      cmd mr <server id> <index of the script menu> endround
//
// Player 1 has the game's menu, so its aim assist is X on its pad while the pause menu is up.

namespace {

enum Entry { kResume, kRestart, kOptions, kAim, kEnd, kEntryCount };
struct Page {
    bool up;
    int row;     // of the entries shown
    int confirm; // the entry that waits for yes or no, 0 = none
    int answer;  // focused answer: 0 = no, 1 = yes
    WORD before; // buttons of the last frame
    DWORD repeatAt;
    DWORD release; // the page closed: the pad stays away from the game until its buttons are up
};
Page g_page[3];
int g_action; // kRestart or kEnd, sent once the pause is over
DWORD g_actionTick;
volatile LONG g_aim[4] = {-1, -1, -1, -1}; // aim assist per player, -1 = not read yet

struct PadState {
    DWORD packet;
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};
constexpr WORD kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kA = 0x1000, kB = 0x2000, kX = 0x4000;

void PlayersPath(wchar_t* path) {
    lstrcpynW(path, g_gameDir, MAX_PATH);
    lstrcatW(path, L"bo2ss_players.ini");
}

int Entries(int* list) {
    int n = 0;
    for (int e = 0; e < kEntryCount; ++e) {
        if (e == kAim && !ReadIniInt(L"aim_assist", 0)) continue;
        if (e == kOptions && !ReadIniInt(L"player_menu", 1)) continue;
        list[n++] = e;
    }
    return n;
}

void ClosePage(int slot) {
    Page& p = g_page[slot];
    if (!p.up) return;
    p.up = false;
    p.release = GetTickCount() | 1;
}

// The number of a script menu: the server precaches the names in the config strings 0x80a and up
// (0x00545860 returns the text of a config string).
int ScriptMenuIndex(const char* name) {
    for (int i = 0; i < 0x20; ++i) {
        const char* s = ((const char*(__cdecl*)(int))0x00545860)(0x80a + i);
        if (s && _stricmp(s, name) == 0) return i;
    }
    return -1;
}

void Send(int action) {
    if (action == kRestart) {
        engine::Cbuf_AddText(0, "stopControllerRumble\nfade 0 0 0 255 0 0 1\nsilence\nfast_restart\n");
        Log("[pause] restart level");
        return;
    }
    int menu = ScriptMenuIndex("popup_leavegame");
    if (menu < 0) {
        Log("[pause] end game: the script menu popup_leavegame is not there");
        return;
    }
    char text[64];
    // 0x010f109c: the server id the client sends with its commands
    sprintf_s(text, "cmd mr %d %d endround\n", *(const int*)0x010f109c, menu);
    engine::Cbuf_AddText(0, text);
    Log("[pause] end game (script menu %d)", menu);
}

void Choose(int slot, int entry) {
    Page& p = g_page[slot];
    switch (entry) {
    case kResume: ShadowControlsPauseToggle(); break;
    case kOptions:
        p.up = false;
        if (!ShadowOptionsOpen(slot)) p.up = true;
        break;
    case kAim: SetPlayerAimAssist(slot + 1, !PlayerAimAssist(slot + 1)); break;
    default: p.confirm = entry; p.answer = 0;
    }
}

struct Rect {
    float x, y, w, h;
};
Rect ViewOf(int pass) {
    float f[4];
    ShadowViewFractions(pass, f);
    float w = (float)*(const int*)engine::kVidWidth, h = (float)*(const int*)engine::kVidHeight;
    return {f[0] * w, f[1] * h, f[2] * w, f[3] * h};
}

const float kWhite[4] = {1, 1, 1, 1}, kGrey[4] = {0.6f, 0.6f, 0.6f, 1}, kOrange[4] = {1, 0.41f, 0.08f, 1};

void DrawPage(int slot, void* font) {
    const Page& p = g_page[slot];
    Rect v = ViewOf(slot + 1);
    float unit = (float)*(const int*)engine::kVidHeight / 1080.0f;
    static const float kShade[4] = {0, 0, 0, 0.72f};
    Draw2DRect(v.x, v.y, v.w, v.h, kShade);
    // Where the game's own menu has its lines in a view.
    float x = v.x + v.w * 0.5f - 324 * unit, y = v.y + 30 * unit, step = 30 * unit;
    if (x < v.x + 30 * unit) x = v.x + 30 * unit;
    auto line = [&](const char* text, bool focus, float size) {
        Draw2DText(x, y, size * unit, text, focus ? kOrange : kWhite, font);
    };
    if (p.confirm) {
        line(p.confirm == kRestart ? GameText("MENU_RESTART_LEVEL_CAPS", "RESTART LEVEL")
                                   : GameText("MENU_END_GAME_CAPS", "END GAME"),
             false, 36);
        y += 44 * unit;
        Draw2DText(x, y, 26 * unit, GameText("MENU_ARE_YOU_SURE", "Are you sure?"), kGrey, font);
        y += step * 1.3f;
        line(GameText("MENU_NO_CAPS", "NO"), p.answer == 0, 26);
        y += step;
        line(GameText("MENU_YES_CAPS", "YES"), p.answer == 1, 26);
        return;
    }
    char title[32];
    sprintf_s(title, "%s %d", GameText("MENU_PLAYER_CAPS", "PLAYER"), slot + 2);
    line(title, false, 36);
    y += 44 * unit;
    int list[kEntryCount], n = Entries(list);
    for (int i = 0; i < n; ++i) {
        const char* text = "";
        switch (list[i]) {
        case kResume: text = GameText("MENU_RESUMEGAME_CAPS", "RESUME GAME"); break;
        case kRestart: text = GameText("MENU_RESTART_LEVEL_CAPS", "RESTART LEVEL"); break;
        case kOptions: text = GameText("MENU_CONTROLS_CAPS", "CONTROLS"); break;
        case kAim: text = GameText("MENU_AIM_ASSIST_CAPS", "AIM ASSIST"); break;
        case kEnd: text = GameText("MENU_END_GAME_CAPS", "END GAME"); break;
        }
        line(text, i == p.row, 26);
        if (list[i] == kAim)
            Draw2DText(x + 300 * unit, y, 26 * unit,
                       PlayerAimAssist(slot + 1) ? GameText("MENU_ENABLED_CAPS", "ENABLED")
                                                 : GameText("MENU_DISABLED_CAPS", "DISABLED"),
                       i == p.row ? kOrange : kWhite, font);
        y += step;
    }
}

bool PauseUp() {
    return g_p2.started && *(const int*)engine::kActiveMenu == 3;
}

} // namespace

bool PlayerAimAssist(int player) {
    if (player < 0 || player > 3) return false;
    if (g_aim[player] < 0) {
        wchar_t path[MAX_PATH], section[16];
        PlayersPath(path);
        _snwprintf_s(section, _TRUNCATE, L"player%d", player + 1);
        InterlockedExchange(&g_aim[player], GetPrivateProfileIntW(section, L"aim_assist", 1, path) != 0);
    }
    return g_aim[player] != 0;
}
void SetPlayerAimAssist(int player, bool on) {
    if (player < 0 || player > 3) return;
    InterlockedExchange(&g_aim[player], on);
    wchar_t path[MAX_PATH], section[16];
    PlayersPath(path);
    _snwprintf_s(section, _TRUNCATE, L"player%d", player + 1);
    WritePrivateProfileStringW(section, L"aim_assist", on ? L"1" : L"0", path);
    Log("[pause] player %d aim assist %s", player + 1, on ? "on" : "off");
}

bool PauseMenuOn() {
    return ReadIniInt(L"player_pause_menu", 1) != 0;
}
void PauseMenuOpen(int slot, bool fromOptions) {
    if (slot < 0 || slot > 2) return;
    Page& p = g_page[slot];
    p = {};
    p.up = true;
    p.before = 0xffff; // no press from a button that is still held
    int list[kEntryCount], n = Entries(list);
    for (int i = 0; fromOptions && i < n; ++i)
        if (list[i] == kOptions) p.row = i;
}
bool PauseMenuHolds(int slot) {
    return slot >= 0 && slot <= 2 && (g_page[slot].up || g_page[slot].release);
}

void PauseMenuPress(int slot, WORD button) {
    if (slot < 0 || slot > 2 || !g_page[slot].up) return;
    Page& p = g_page[slot];
    if (p.confirm) {
        if (button & (kUp | kDown)) p.answer ^= 1;
        bool yes = (button & kA) && p.answer == 1;
        if (yes && !g_action) {
            g_action = p.confirm;
            g_actionTick = GetTickCount();
            Log("[pause] player %d: %s", slot + 2, g_action == kRestart ? "restart level" : "end game");
            ShadowControlsPauseToggle();
        }
        if (button & (kA | kB)) p.confirm = 0;
        return;
    }
    int list[kEntryCount], n = Entries(list);
    if (p.row >= n) p.row = n - 1;
    if (button & kUp) p.row = (p.row + n - 1) % n;
    if (button & kDown) p.row = (p.row + 1) % n;
    if ((button & (kLeft | kRight)) && list[p.row] == kAim) Choose(slot, kAim);
    if (button & kA)
        Choose(slot, list[p.row]);
    else if (button & kB)
        Choose(slot, kResume);
}

// Once per frame, from ShadowMenuFrame.
void PauseMenuFrame() {
    DWORD now = GetTickCount();
    bool up = PauseUp();
    void* paused = *(void**)engine::kClPausedDvar;
    if (g_action) {
        if (!g_p2.started || now - g_actionTick > 4000) {
            Log("[pause] the menu did not close, nothing sent");
            g_action = 0;
        } else if (*(const int*)engine::kActiveMenu == 0 && paused && !engine::DvarIntValue(paused)) {
            int action = g_action;
            g_action = 0;
            Send(action);
        }
    }
    for (int slot = 0; slot < 3; ++slot) {
        Page& p = g_page[slot];
        if (!up) ClosePage(slot);
        if (!p.up && !p.release) continue;
        PadState st = {};
        int dev = PlayerInputDevice(slot + 1);
        WORD held = 0;
        if (dev >= 0 && pGetState && pGetState((DWORD)dev, &st) == ERROR_SUCCESS) {
            held = st.buttons;
            if (st.ly > 16000) held |= kUp;
            if (st.ly < -16000) held |= kDown;
            if (st.lx < -16000) held |= kLeft;
            if (st.lx > 16000) held |= kRight;
        }
        if (!p.up) {
            if (!held || now - p.release > 1000) p.release = 0;
            continue;
        }
        WORD before = p.before, pressed = held & ~before;
        p.before = held;
        constexpr WORD kMoves = kUp | kDown;
        if (pressed & kMoves)
            p.repeatAt = now + 400;
        else if ((held & kMoves) && (LONG)(now - p.repeatAt) >= 0 && before != 0xffff) {
            pressed |= held & kMoves;
            p.repeatAt = now + 130;
        }
        const WORD buttons[] = {kUp, kDown, kLeft, kRight, kA, kB};
        for (WORD b : buttons)
            if ((pressed & b) && p.up) PauseMenuPress(slot, b);
    }
    static WORD p1Before = 0xffff;
    PadState st = {};
    int pad = P1EnginePad();
    if (!up || pad < 0 || !pGetState || pGetState((DWORD)pad, &st) != ERROR_SUCCESS) {
        p1Before = 0xffff;
        return;
    }
    if ((st.buttons & ~p1Before & kX) && ReadIniInt(L"aim_assist", 0) && PauseMenuOn())
        SetPlayerAimAssist(0, !PlayerAimAssist(0));
    p1Before = st.buttons;
}

// After the views, with the full-screen 2D viewport set (the hook of hud.cpp at 0x005459c0).
void PauseMenuDraw() {
    if (!PauseUp() || !PauseMenuOn()) return;
    void* font = UiFont();
    if (!font) return;
    for (int slot = 0; slot < 3 && slot + 1 < g_viewCount; ++slot)
        if (g_page[slot].up) DrawPage(slot, font);
    if (P1EnginePad() < 0 || !ReadIniInt(L"aim_assist", 0)) return;
    Rect v = ViewOf(0);
    float unit = (float)*(const int*)engine::kVidHeight / 1080.0f;
    char text[128];
    sprintf_s(text, "X   %s : %s", GameText("MENU_AIM_ASSIST_CAPS", "AIM ASSIST"),
              PlayerAimAssist(0) ? GameText("MENU_ENABLED_CAPS", "ENABLED")
                                 : GameText("MENU_DISABLED_CAPS", "DISABLED"));
    Draw2DText(v.x + v.w * 0.5f, v.y + v.h - 52 * unit, 22 * unit, text, kGrey, font);
}
