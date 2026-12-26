// Offsets and sizes inside the engine's data structures that the code reads and writes: the
// client block (cl), the playerState it holds, the cgame block (cg), the clientinfo array of the
// cgame block and the frontend view data.
// Offsets are in bytes from the start of the structure, except the view rect indices, which
// count ints. They are those of the one supported game build.
#pragma once

#include <cstddef>
#include <cstdint>

namespace engine {

// --- Client block (cl, one per local client) ---
constexpr int kClSnapshot = 0x50;     // the current snapshot, stored inside the client block; its first dword is
                                      // non-zero once a snapshot has arrived
constexpr int kClPlayerState = 0x70;  // the playerState of the current snapshot
constexpr int kClServerTime = 0x2aa4; // int: the client's server time, computed per frame while the match is not paused
constexpr int kClServerTimeDelta =
    0x2ab0; // int: the client's server time (cl+0x2aa4) is the client clock (kClClock) plus this

constexpr int kClPauseMark =
    0x2ac0; // int: set when the engine pauses; the first frame after the pause then takes the newest snapshot's time

// --- playerState ---
constexpr size_t kPlayerStateSize = 0x2a08;
constexpr int kPsPmType = 4; // int, the movement type: 0 = plays, kPmTypeLastStand = down
constexpr int kPmTypeLastStand = 7;
constexpr int kPmTypeRevived = 8;              // down, while another player revives it
constexpr int kPsHealth = 0x238;               // int
constexpr int kPsOtherFlags = 0x18;            // int, bits: 1 = takes no damage, kPofFollow, 4 = a player
constexpr int kPofFollow = 2;                  // the playerState is a copy of the player this client watches
constexpr int kPsOrigin = 0x28;                // vec3
constexpr int kPsClientNum = 0x1a0;            // int
constexpr int kPsWeapon = 0x1b8;               // int, the weapon in hand
constexpr size_t kPsWeaponPosFrac = 0x1e0;     // float, the aim-down-sights fraction (0 = hip, 1 = fully aimed)
constexpr size_t kPsViewHeightCurrent = 0x208; // float; +0x204 is the target height as an int (60 standing)
constexpr int kPsDamageEvent = 0x228;          // int, counts the hits taken; +4 yaw and +8 pitch of the last hit
                                               // (0 to 255 for 0 to 360 degrees, both 255 = no direction), +0xc amount
constexpr int kPsDamageFieldsSize = 0x10;      // the four damage fields from kPsDamageEvent on
constexpr int kPsShellshock = 0x58c;           // three ints: the shellshock's index (0 = none), its start in
                                               // server time, its duration in ms
constexpr int kPsShellshockSize = 0xc;

// --- cgame block (cg, pointer engine::kCg) ---
constexpr size_t kCgSize = 0x87700;
constexpr int kCgNextSnap = 0x24;               // pointer, the next snapshot
constexpr int kCgSnap = 0x28;                   // pointer, the current snapshot
constexpr int kCgFrametime = 0x48088;           // int, ms
constexpr int kCgTime = 0x4808c;                // int, the cgame's server time
constexpr uintptr_t kCgPredictedPs = 0x480a8;   // the predicted playerState (kPlayerStateSize bytes)
constexpr size_t kCgPredictedEnt = 0x4aab4;     // the predicted player entity (kCentSize bytes)
constexpr int kCgPredictionError = 0x4ae68;     // vec3, the prediction error the view calc adds to the camera origin
constexpr int kCgWeaponSelect = 0x69674;        // int, the selected weapon
constexpr int kCgShellshockLookScale = 0x6989c; // float, 1 = no shellshock: the scale of the look sensitivity
constexpr int kCgShellshockKick = 0x698a0;      // three floats: pitch and yaw the shellshock adds to the view, and
                                                // one more the update sets to 0
constexpr int kCgClientInfo = 0x69a60;          // array of 18 clientinfo entries
constexpr int kCgVisionSets = 0x7cb00;          // the vision sets in use: settings, names (+0xef8), blend weights
constexpr size_t kCgVisionSetsSize = 0x3c18;    // up to cg+0x80718, the target settings of the last stand slot
// Vision set slots (8 slots of kCgVisionSetSize bytes each): the settings in use, the settings a
// blend started from; slot 7 is the last stand set, its name is a string of 0x40 bytes. The settings a
// blend goes to follow at cg+0x7f9f8, and at cg+0x808f8 the state of each slot (0x10 bytes: start
// time, duration, blend, kind at +0xc; kind 0 is off, and without the first slot the view is black).
constexpr int kCgVisionSetCurrent = 0x7dbf8;
constexpr int kCgVisionSetFrom = 0x7eaf8;
constexpr size_t kCgVisionSetSize = 0x1e0;
constexpr int kVisionSetSlotLastStand = 7;
constexpr int kCgVisionSetStates = 0x808f8;
constexpr size_t kCgVisionSetStateSize = 0x10;
constexpr int kCgVisionSetLastStandName = 0x809f8;
constexpr int kCgOldPsDamageEvent = 0x80b80; // int, the damage counter of the playerState before the prediction
// The gump fade (the rectangle of one colour that hides a view while a gump loads; drawn by 0x004b0fa0).
constexpr int kCgGumpFadeState = 0x87668;  // int: 0 off, 1 started, 2 held while a gump loads, 3 fading out
constexpr int kCgGumpFadeColour = 0x8766c; // three floats
constexpr int kCgGumpFadeAlpha = 0x87678;  // float
constexpr int kCgGumpFadeStart = 0x8767c;  // int, the cgame time of the start of the current state
constexpr int kClientInfoSize = 0x808;     // bytes per clientinfo entry
constexpr size_t kCentSize = 0x380;        // bytes per entity in the cgame entity array

// --- Frontend and backend view data (pointers engine::kFrontendData / engine::kBackendData) ---
constexpr int kViewIndex = 0x474208; // int, the view being built or drawn
constexpr int kViewCount = 0x47420c; // int, the number of views of the frame
constexpr int kViewData = 0x474210;  // pointer, array of kViewDataSize bytes per view
constexpr int kViewDataSize = 0xc50;
constexpr int kViewRectX = 0x54; // index in ints (byte offset 0x150): the view's rect x, y, width, height
constexpr int kViewRectY = 0x55;
constexpr int kViewRectW = 0x56;
constexpr int kViewRectH = 0x57;

} // namespace engine
