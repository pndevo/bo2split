// The course of a match in the log, a few lines a player can find and send with a report:
// which map, start location and game mode the match runs on, which players are in it, when one
// goes down, gets up again or stops playing, the round, a restart and the end. All of it is read
// from the listen server in this process four times a second; nothing here changes the game.
#include "core/common.h"
#include "engine/common.h"
#include "engine/offsets.h"
#include "engine/server.h"
#include "engine/client.h"
#include "shadow/shadow.h"

// The text of a string dvar (value at dvar+0x18), "?" when it cannot be read.
static const char* DvarText(uintptr_t dvarPointer) {
    const uint8_t* dvar = *(const uint8_t* const*)dvarPointer;
    if (!dvar || !IsReadable((uintptr_t)dvar, 0x1c)) return "?";
    const char* text = *(const char* const*)(dvar + 0x18);
    return text && IsReadable((uintptr_t)text, 1) && *text ? text : "?";
}

static const char* ConnectionName(int state) {
    return state == 0 ? "not connected" : state == 5 ? "in the match" : "connecting";
}

static const char* MoveTypeName(int type) {
    return type == 0                          ? "plays"
           : type == engine::kPmTypeLastStand ? "is down"
           : type == engine::kPmTypeRevived   ? "is down and being revived"
                                              : "does not play (dead, watching or held)";
}

void MatchLogFrame() {
    const int kPlayers = 4;
    static DWORD next;
    static bool running;
    static int connection[kPlayers], moveType[kPlayers], round;
    static uint32_t serverId;
    DWORD now = GetTickCount();
    if ((LONG)(now - next) < 0) return;
    next = now + 250;

    void* runningDvar = *(void**)engine::kSvRunningDvar;
    bool on = runningDvar && engine::Dvar_GetBool(runningDvar);
    if (on != running) {
        running = on;
        for (int i = 0; i < kPlayers; ++i) {
            connection[i] = 0;
            moveType[i] = -1;
        }
        serverId = 0;
        round = -1;
        if (on)
            Log("[match] start: map %s, start location %s, game mode %s", DvarText(engine::kUiMapnameDvar),
                DvarText(engine::kUiZmMapStartLocationDvar), DvarText(engine::kUiGametypeDvar));
        else
            Log("[match] end: the server stopped");
    }
    if (!on) return;

    const uint8_t* clients = *(const uint8_t* const*)engine::kSvClients;
    if (!clients) return;
    for (int i = 0; i < kPlayers; ++i) {
        int state = *(const int*)(clients + i * engine::kSvClientSize);
        if (state != connection[i]) {
            Log("[match] player %d: %s (connection state %d, before %d)", i + 1, ConnectionName(state), state,
                connection[i]);
            connection[i] = state;
            moveType[i] = -1;
        }
        const uint8_t* ps = *(const uint8_t* const*)(engine::kGEntities + i * engine::kGEntitySize + 0x154);
        if (state != 5 || !ps || !IsReadable((uintptr_t)ps, 0x240)) continue;
        if (i == 0) {
            // The server counts its id up with every restart of the level and tells the clients;
            // player 1's client keeps it.
            const uint8_t* cl = *(const uint8_t* const*)engine::kClPtr;
            uint32_t id = cl ? *(const uint32_t*)(cl + shadowcl::kClServerId) : 0;
            if (id && serverId && id != serverId) Log("[match] restart (server id %u, before %u)", id, serverId);
            if (id) serverId = id;
        }
        int type = *(const int*)(ps + engine::kPsPmType);
        if (type != moveType[i]) {
            Log("[match] player %d %s (move type %d, before %d, health %d)", i + 1, MoveTypeName(type), type,
                moveType[i], *(const int*)(ps + engine::kPsHealth));
            moveType[i] = type;
        }
    }
    int roundNow = *(const int*)engine::kRoundsPlayed & 0xff;
    if (roundNow != round) {
        Log("[match] round %d", roundNow);
        round = roundNow;
    }
}
