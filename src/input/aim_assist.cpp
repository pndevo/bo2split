// Aim assist on gamepads, for all players. The engine of the PC version still has the aim
// assist of the consoles, in the pad's part of a usercmd (0x0048ee80, see predict.cpp):
//   0x0048d300  slowdown: the turn rate shrinks while the crosshair is on a target
//   0x0048e580  lock-on: the view follows 60 % of the sideways motion between player and target
//   0x0048e230  auto aim ("target assist"): the view goes to a target near the crosshair when the
//               player starts to aim down the sights
//   0x0048eac0  knife lunge: a target for the server to pull the player to, and the view turns to it
// Two things keep it from working here:
// - It is switched off in three places. 0x0048c290, which copies the playerState to the
//   aim state, always sets the byte +0x62, and slowdown and lock-on stop when it is set. The
//   lock-on also needs the dvar aim_lockon_enabled, 0 and cheat protected. The test of the auto aim
//   (0x0048e1b0) ends in "return false"; its other conditions are in place, among them the one
//   for the zombies mode.
// - It only runs for the usercmd of local client 0. A shadow player's usercmd is built by the mod.
// So player 1 gets the switches, and for a shadow player the mod calls the same engine code at
// the end of the player's view pass. There the aim state (engine::kAimState) holds the targets on
// the screen, the weapon and the view of that player, and the cgame block is the player's, which
// the engine's line of sight test starts from. Regions, ranges and strengths are the game's own.
#include "core/common.h"
#include "engine/client.h"
#include "engine/common.h"
#include "engine/offsets.h"
#include "shadow/shadow.h"

namespace {

// The engine's input of 0x0048ee80 and the part of its output used here.
struct AimInput {
    float dt; // seconds
    float pitch, pitchAxis, pitchMax;
    float yaw, yawAxis, yawMax;
    float forwardAxis, rightAxis;
    int buttons, buttons2, localClient;
    const void* ps;
    float ps1e0; // playerState +0x1e0, as the engine's caller fills it
};
struct AimOutput {
    float pitch, yaw, meleeYaw;
    uint16_t meleeEntity; // to usercmd +0x2a, kNoEntity = no lunge
    uint8_t meleeDist;    // to usercmd +0x2c
    uint8_t rest[5];
};
static_assert(offsetof(AimInput, buttons) == 0x24 && offsetof(AimInput, localClient) == 0x2c, "engine layout");
static_assert(offsetof(AimOutput, meleeEntity) == 0xc && offsetof(AimOutput, meleeDist) == 0xe, "engine layout");

constexpr int kButtonAds = 0x280;        // usercmd bits of "aim down the sights" (controls.cpp, kBitsAds)
constexpr int kButtonGamepad = 0x100000; // usercmd bit: the input is a gamepad
constexpr int kButtonMelee = 0x20000000; // usercmd bit of the knife (controls.cpp, kBitsMelee)
constexpr uint32_t kNoEntity = 0x3ff;

// Fields of the aim state (engine::kAimState).
constexpr size_t kAimPmFlags = 0x30;       // flags of the playerState (+0xfc); 0x300 counts as aiming down the sights
constexpr size_t kAimWeaponState = 0x48;   // state of the weapon (playerState +0x1d0)
constexpr size_t kAimAdsFrac = 0x50;       // aim-down-sights fraction (playerState +0x1e0)
constexpr size_t kAimNoAssist = 0x62;      // byte: 1 = no slowdown and no lock-on, always set on this build
constexpr size_t kAimReady = 0x6c;         // byte: the state is set up, all of 0x0048ee80 depends on it
constexpr size_t kAimAdsUsed = 0xd4;       // the aim-down-sights fraction the steps blend with
constexpr size_t kAimScreenSize = 0xe0;    // two floats: width and height the regions are divided by
constexpr size_t kAimTargetCount = 0x1270; // targets on the screen
constexpr size_t kAimAutoTarget = 0x1274;  // entity of the auto aim
constexpr size_t kAimAutoActive = 0x1279;  // byte: the auto aim is turning the view
constexpr size_t kAimSlowActive = 0x128e;  // byte: the slowdown is on
constexpr size_t kAimSlowTarget = 0x1290;  // entity of the slowdown
constexpr size_t kAimMeleeTarget = 0x1294; // entity of the knife lunge
constexpr size_t kAimLockTarget = 0x12ac;  // entity of the lock-on
constexpr size_t kAimPrevButtons = 0x12b0; // two ints: usercmd buttons of the call before

// Fields of the refdef in the cgame block.
constexpr size_t kRefdefTanHalfFov = 0x4d8b0; // two floats: tangents of the half fields of view
constexpr size_t kRefdefOrigin = 0x4d8c4;     // three floats
constexpr size_t kRefdefAxis = 0x4d8d4;       // nine floats: forward, left, up

// Fields of the aim state that carry over from frame to frame: they belong to one player, unlike
// the rest, which every view pass fills anew.
constexpr size_t kStickyFrom = kAimAutoTarget, kStickyTo = 0x12b8;

struct ShadowAim {
    // input of the last command
    float pitch, yaw, pitchAxis, yawAxis, forwardAxis, rightAxis;
    int buttons, buttons2;
    bool pad;
    // result of the last view pass
    float slowPitch, slowYaw, addPitch, addYaw;
    uint8_t sticky[kStickyTo - kStickyFrom];
    bool stickyValid;
    // the knife: the button as it was, a stroke held back for one usercmd, the target for it
    bool meleeWas, meleePending;
    uint16_t meleeEntity;
    uint8_t meleeDist;
    LARGE_INTEGER last;
};
ShadowAim g_aim[3];

struct AimStats {
    unsigned frames, targets, ads, slow, lock, snap, lunge, buttons;
    float turned;
} g_stats[4];

template <typename T> T& State(size_t offset) {
    return *(T*)(engine::kAimState + offset);
}

void ClearSticky(uint8_t* sticky) {
    memset(sticky, 0, kStickyTo - kStickyFrom);
    const size_t fields[] = {kAimAutoTarget, kAimSlowTarget, kAimMeleeTarget, kAimLockTarget};
    for (size_t field : fields)
        memcpy(sticky + field - kStickyFrom, &kNoEntity, sizeof(kNoEntity));
}

// The regions on the screen (0x0048db20): the local client in EAX, the input on the stack.
__declspec(naked) void __cdecl UpdateRegions(const AimInput*) {
    __asm {
        mov ecx, [esp + 4]
        xor eax, eax
        push ecx
        mov edx, 0x0048db20
        call edx
        add esp, 4
        ret
    }
}

// The turn rate factors on a target (0x0048d300): the input in EAX, the results on the stack.
__declspec(naked) void __cdecl Slowdown(const AimInput*, float*, float*) {
    __asm {
        mov eax, [esp + 4]
        mov ecx, [esp + 12]
        mov edx, [esp + 8]
        push ecx
        push edx
        mov ecx, 0x0048d300
        call ecx
        add esp, 8
        ret
    }
}

// The view and the targets on the screen (0x0048cab0): origin, angles, tangents of the half fields of view.
typedef void(__cdecl* UpdateView_t)(int localClient, const float* origin, const float* angles, float tanX, float tanY);
const UpdateView_t UpdateView = (UpdateView_t)0x0048cab0;
typedef void(__cdecl* AimStep_t)(const AimInput*, AimOutput*);
const AimStep_t AutoAim = (AimStep_t)0x0048e230;
const AimStep_t LockOn = (AimStep_t)0x0048e580;
const AimStep_t MeleeLunge = (AimStep_t)0x0048eac0;

// The switch of the auto aim for the current call: the end of 0x0048e1b0 asks here.
bool __cdecl AutoAimWanted(const AimInput* in) {
    return (in->buttons & kButtonAds) != 0 && AimAssistOn() && ReadIniInt(L"target_assist", 1) != 0;
}
__declspec(naked) void AutoAimGate() { // the input arrives in ESI, the answer leaves in AL
    __asm {
        push esi
        call AutoAimWanted
        add esp, 4
        ret
    }
}

// aim_log=1 (diagnostic): once a second what the aim assist did for a player.
void CountStats(int player, int buttons, float dPitch, float dYaw) {
    if (!ReadIniInt(L"aim_log", 0)) return;
    AimStats& s = g_stats[player];
    ++s.frames;
    s.buttons |= buttons;
    s.targets += State<int>(kAimTargetCount);
    s.ads += State<float>(kAimAdsFrac) > 0.5f;
    s.slow += State<uint8_t>(kAimSlowActive) != 0;
    s.lock += State<uint32_t>(kAimLockTarget) != kNoEntity;
    s.snap += State<uint8_t>(kAimAutoActive) != 0;
    s.lunge += State<uint32_t>(kAimMeleeTarget) != kNoEntity;
    s.turned += fabsf(dPitch) + fabsf(dYaw);
    static DWORD next[4];
    DWORD now = GetTickCount();
    if ((LONG)(now - next[player]) < 0) return;
    next[player] = now + 1000;
    Log("[aim] player %d: %u frames, %.1f targets on the screen, ads %u, slowdown %u, lock-on %u, auto aim %u, "
        "knife target %u, "
        "turned %.2f degrees, buttons %08x",
        player + 1, s.frames, (float)s.targets / s.frames, s.ads, s.slow, s.lock, s.snap, s.lunge, s.turned, s.buttons);
    s = {};
}

} // namespace

static int g_aimPlayer; // the player whose step runs: 0 outside ShadowAimPass
static bool AimAssistFor(int player) {
    return ReadIniInt(L"aim_assist", 0) != 0 && PlayerAimAssist(player);
}
bool AimAssistOn() {
    return AimAssistFor(g_aimPlayer);
}

AimLockOnScope::AimLockOnScope() {
    uint8_t* d = *(uint8_t**)engine::kAimLockonEnabledDvar;
    if (!d || d[0x18] || !AimAssistOn()) return;
    dvar = d;
    dvar[0x18] = 1;
}
AimLockOnScope::~AimLockOnScope() {
    if (dvar) dvar[0x18] = 0;
}

// The regions on the screen are the region dvars in units of the pass's screen placement, divided
// by the screen size the aim state got at the start of the match. That size is the whole screen's or
// another view's here, so it is set to the size of the pass's own view.
void AimAssistViewSize() {
    const int* cgs = *(const int* const*)engine::kCgs;
    if (!cgs || cgs[2] < 16 || cgs[3] < 16) return;
    State<float>(kAimScreenSize) = (float)cgs[2];
    State<float>(kAimScreenSize + 4) = (float)cgs[3];
}

void AimAssistAllow() {
    State<uint8_t>(kAimNoAssist) = AimAssistOn() ? 0 : 1;
}

void AimAssistLogPlayer1(int buttons, float dPitch, float dYaw) {
    CountStats(0, buttons, dPitch, dYaw);
}

void ShadowAimInput(int slot, bool pad, float pitch, float yaw, float rx, float ry, float lx, float ly, int buttons,
                    int buttons2) {
    if (slot < 0 || slot > 2) return;
    ShadowAim& a = g_aim[slot];
    a.pad = pad;
    a.pitch = pitch;
    a.yaw = yaw;
    a.pitchAxis = ry;
    a.yawAxis = -rx;
    a.forwardAxis = ly;
    a.rightAxis = lx;
    a.buttons = buttons;
    a.buttons2 = buttons2;
}

// The server takes the target of the lunge (0x008c2100) from the usercmd that starts the stroke. The
// target is found in the view pass after the press, so the stroke waits for the next usercmd.
// Without a target the engine's own usercmds carry kNoEntity; 0 would be player 1.
int ShadowAimMelee(int slot, uint8_t* cmd, int buttons) {
    uint16_t entity = kNoEntity;
    uint8_t dist = 0;
    if (slot >= 0 && slot <= 2) {
        ShadowAim& a = g_aim[slot];
        bool down = (buttons & kButtonMelee) != 0;
        if (a.meleePending) {
            a.meleePending = false;
            buttons |= kButtonMelee; // also when the button was only tapped
            entity = a.meleeEntity;
            dist = a.meleeDist;
            if (ReadIniInt(L"aim_log", 0))
                Log("[aim] player %d: knife, target %d, distance %d", slot + 2, (int)entity, (int)dist);
        } else if (down && !a.meleeWas && a.pad && AimAssistFor(slot + 1)) {
            a.meleePending = true;
            buttons &= ~kButtonMelee;
        }
        a.meleeWas = down;
        a.meleeEntity = kNoEntity;
        a.meleeDist = 0;
    }
    memcpy(cmd + 0x2a, &entity, sizeof(entity));
    cmd[0x2c] = dist;
    return buttons;
}

void ShadowAimSlowdown(int slot, float* pitch, float* yaw) {
    bool on = slot >= 0 && slot <= 2 && g_aim[slot].pad && g_aim[slot].slowYaw > 0.0f;
    *pitch = on ? g_aim[slot].slowPitch : 1.0f;
    *yaw = on ? g_aim[slot].slowYaw : 1.0f;
}

void ShadowAimTakeTurn(int slot, float* pitch, float* yaw) {
    if (slot < 0 || slot > 2) return;
    ShadowAim& a = g_aim[slot];
    *pitch += a.addPitch;
    *yaw += a.addYaw;
    a.addPitch = a.addYaw = 0.0f;
}

// The camera a shadow player's picture is drawn with is made late: scene.cpp turns the refdef handed
// to R_RenderScene by the player's delta angles, which are any angle, depending on where the player
// spawned. The refdef in the cgame block, which the engine's aim assist reads, is not turned. So the
// axes drawn are kept, and stand in the block while targets are collected or used.
struct DrawnCamera {
    float axis[9];
    unsigned frame; // g_renderFrames + 1, 0 = none
};
static DrawnCamera g_drawn[4];
void AimAssistDrawnCamera(int pass, const float* axis) {
    if (pass < 0 || pass > 3) return;
    memcpy(g_drawn[pass].axis, axis, sizeof(g_drawn[pass].axis));
    g_drawn[pass].frame = g_renderFrames + 1;
}
AimCameraScope::AimCameraScope() {
    uint8_t* cg = *(uint8_t**)engine::kCg;
    if (!cg || !g_inRenderViews || !g_cgSwapped || g_viewPass < 1 || g_viewPass > 3) return;
    const DrawnCamera& d = g_drawn[g_viewPass];
    if (!d.frame || g_renderFrames + 1 - d.frame > 2) return;
    axis = (float*)(cg + kRefdefAxis);
    memcpy(saved, axis, sizeof(saved));
    memcpy(axis, d.axis, sizeof(saved));
}
AimCameraScope::~AimCameraScope() {
    if (axis) memcpy(axis, saved, sizeof(saved));
}

void ShadowAimPass(int slot) {
    if (slot < 0 || slot > 2) return;
    ShadowAim& a = g_aim[slot];
    a.slowPitch = a.slowYaw = 1.0f;
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    double dt = a.last.QuadPart ? (double)(now.QuadPart - a.last.QuadPart) / (double)freq.QuadPart : 1.0;
    a.last = now;
    const uint8_t* cg = *(const uint8_t* const*)engine::kCg;
    if (!a.pad || !cg || !State<uint8_t>(kAimReady) || !AimAssistFor(slot + 1) || dt <= 0.0 || dt > 0.25) {
        a.stickyValid = false; // nothing from before a pause or a new match
        a.addPitch = a.addYaw = 0.0f;
        return;
    }
    g_aimPlayer = slot + 1;
    static uint8_t saved[engine::kAimStateSize];
    memcpy(saved, (const void*)engine::kAimState, sizeof(saved));
    if (!a.stickyValid) ClearSticky(a.sticky);
    a.stickyValid = true;
    memcpy((void*)(engine::kAimState + kStickyFrom), a.sticky, sizeof(a.sticky));

    AimCameraScope camera;
    AimInput in = {};
    in.dt = (float)dt;
    in.pitch = a.pitch;
    in.yaw = a.yaw;
    in.pitchAxis = a.pitchAxis;
    in.yawAxis = a.yawAxis;
    in.forwardAxis = a.forwardAxis;
    in.rightAxis = a.rightAxis;
    in.buttons = a.buttons | kButtonGamepad;
    in.buttons2 = a.buttons2;
    in.ps = cg + engine::kCgPredictedPs;
    in.ps1e0 = *(const float*)(cg + engine::kCgPredictedPs + 0x1e0);
    AimOutput out = {};
    out.pitch = in.pitch;
    out.yaw = in.yaw;
    out.meleeEntity = kNoEntity;

    // The steps of 0x0048ee80 without the turn by the stick (the mod's own, shadow_client.cpp).
    // The engine filled the view from values that are not the camera of a shadow player's pass (the
    // origin at the feet, the angles without the player's delta angles), so it gets the refdef's.
    const float* tanHalf = (const float*)(cg + kRefdefTanHalfFov);
    const float* forward = (const float*)(cg + kRefdefAxis);
    float up = forward[2] > 1.0f ? 1.0f : forward[2] < -1.0f ? -1.0f : forward[2];
    const float angles[3] = {-asinf(up) * 57.29578f, atan2f(forward[1], forward[0]) * 57.29578f, 0.0f};
    UpdateView(0, (const float*)(cg + kRefdefOrigin), angles, tanHalf[0], tanHalf[1]);
    AimAssistAllow();
    AimAssistViewSize();
    UpdateRegions(&in);
    State<float>(kAimAdsUsed) = (State<uint32_t>(kAimPmFlags) & 0x300) ? 1.0f : State<float>(kAimAdsFrac);
    Slowdown(&in, &a.slowPitch, &a.slowYaw);
    int weaponState = State<int>(kAimWeaponState);
    if (weaponState < 0x38 || weaponState > 0x3a) { // 0x0048ee80 leaves the steps out in these states
        AutoAim(&in, &out);
        MeleeLunge(&in, &out);
        if (out.meleeEntity != kNoEntity) {
            a.meleeEntity = out.meleeEntity;
            a.meleeDist = out.meleeDist;
        }
        AimLockOnScope lockOn;
        LockOn(&in, &out);
    }
    State<int>(kAimPrevButtons) = in.buttons;
    State<int>(kAimPrevButtons + 4) = in.buttons2;

    float dPitch = out.pitch - in.pitch, dYaw = out.yaw - in.yaw;
    if (fabsf(dPitch) < 45.0f && fabsf(dYaw) < 45.0f) { // also false for a value that is not a number
        a.addPitch += dPitch;
        a.addYaw += dYaw;
    }
    CountStats(slot + 1, in.buttons, dPitch, dYaw);
    memcpy(a.sticky, (const void*)(engine::kAimState + kStickyFrom), sizeof(a.sticky));
    memcpy((void*)engine::kAimState, saved, sizeof(saved));
    g_aimPlayer = 0;
}

void AimAssistInstall() {
    // 0x0048e228: call 0x00889850 / xor al, al / ret. The call's result is dropped, so the test
    // always fails; the call becomes a jump to AutoAimGate. The earlier exits use the xor.
    const uint8_t expect[] = {0xe8, 0x23, 0xb6, 0x3f, 0x00, 0x32, 0xc0, 0xc3};
    const uintptr_t site = 0x0048e228;
    if (!BytesMatch(site, expect, sizeof(expect))) {
        Log("aim assist: unexpected bytes at %08x, auto aim stays off", (unsigned)site);
        return;
    }
    uint8_t jump[5] = {0xe9};
    int32_t rel = (int32_t)((uintptr_t)AutoAimGate - (site + 5));
    memcpy(jump + 1, &rel, sizeof(rel));
    Log("aim assist: auto aim gate at %08x: %s", (unsigned)site, WriteCode(site, jump, sizeof(jump)) ? "ok" : "FAILED");
}
