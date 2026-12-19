#include "extra/coop.h"

#include "ai/player.h"
#include "ai/behaviour.h"
#include "ai/colfight.h"
#include "gen/ai.h"
#include "gen/director.h"
#include "gen/game.h"
#include "gen/model.h"
#include "gen/world.h"
#include "p3d/context.h"
#include "pddi/pddi.h"
#include "pddi/pddidev.h"
#include "pc/inputaction.h"
#include "pc/log.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace Coop {

namespace {
// Options (persisted by GameSettings, see settings.cpp).
bool s_enabledSetting = true;
s32 s_device[2] = { InputDevice_Keyboard, InputDevice_Gamepad1 };

Player* s_p2 = nullptr;
bool s_spawningP2 = false;
bool s_spawnPending = false;     // create player 2 on the next gameplay frame
bool s_unpopulating = false;     // level unload in progress
bool s_wasCutscene = false;

bool s_joined = false;           // player 2 pressed Start (kept across levels)
bool s_out = false;              // knocked out until player 1 loses a life
bool s_deathPending = false;     // died this frame; leaves the scene in Update
bool s_parked = false;           // removed from AI::humanoidList (out of the scene)
s32 s_lastLives = -1;            // player 1 lives, to notice a lost life

// During cutscenes player 2 stands this far from player 1 (world units, X),
// so both are visible. Spawn and respawn use no offset: any offset can land
// in a pit, and humanoid collision pushes the two apart anyway.
constexpr s32 kCutsceneOffsetX = 150;
constexpr s32 kP2OffsetX = 0;

// During a cutscene player 2 is pulled back next to player 1 when it drifts
// further than this (horizontal) or this much above/below (vertical).
constexpr s32 kCutsceneLeashXZ = 1200;
constexpr s32 kCutsceneLeashY = 600;

// Gameplay: when the two players are further apart than this (horizontal) or
// this much apart vertically, player 2 is brought back to player 1.
constexpr s32 kMaxSeparationXZ = 7000;
constexpr s32 kMaxSeparationY = 3000;

// Shared camera: it starts pulling back once the players are this far apart,
// by kCameraPullbackRate per unit of extra distance, up to kCameraPullbackMax.
constexpr s32 kCameraPullbackStart = 1200;
constexpr f32 kCameraPullbackRate = 0.6f;
constexpr s32 kCameraPullbackMax = 3500;

// Enemies keep their current player target unless the other player is
// closer by this factor (avoids flip-flopping between equidistant players).
constexpr f32 kTargetSwitchRatio = 1.5f;

u32 Player1ModelHash(const Player* p1);

bool EnvDisabled() {
    static const bool disabled = [] {
        const char* env = std::getenv("RECHAN_COOP");
        return env && std::strcmp(env, "0") == 0;
    }();
    return disabled;
}

// A cutscene (NIS) is a director script that takes input away from the player.
bool IsCutsceneRunning() {
    if (g_director && g_director->scriptState != 0 && g_director->enableInput == 0) {
        return true;
    }
    Player* p1 = Player::s_player;
    return p1 && p1->actionState == static_cast<s32>(AS_NIS_MODE);
}

bool InGameplay() {
    return g_ai && g_game && g_game->GetState() == GameState::Play;
}

LVector BesidePlayer1(const Player* p1, s32 offsetX = kP2OffsetX) {
    LVector pos = p1->pos;
    pos.x += offsetX;
    return pos;
}

bool IsInList(const ccList& list, const Thing* thing) {
    for (ccMinNode* n = list.head; n; n = n->next) {
        if (static_cast<const Thing*>(n) == thing) {
            return true;
        }
    }
    return false;
}

// Moves player 2 next to player 1 without touching its state (used while a
// cutscene is driving both of them).
void SnapP2ToPlayer1(Player* p2, Player* p1) {
    const LVector pos = BesidePlayer1(p1, kCutsceneOffsetX);
    p2->pos = pos;
    p2->homePos = pos;
    p2->velocity = {};
    p2->blockNum = p1->blockNum;
    p2->groundStandHeight = pos.y;
    p2->jumpReturnHeight = pos.y;
    p2->orientation.y = p1->orientation.y;
    p2->SetDesiredMoveDirection(p1->orientation.y);
    p2->FaceAngleY(p1->orientation.y, 0);
    p2->ResetRenderInterpolation();
}

// Full reset next to player 1 (join and revive): full health, standing.
void PlaceP2AtPlayer1(Player* p2, Player* p1) {
    const LVector pos = BesidePlayer1(p1);

    p2->Reset();
    p2->ClearFloorHeight();
    p2->homePos = pos;
    p2->pos = pos;
    p2->SetDesiredMoveDirection(p1->orientation.y);
    p2->FaceAngleY(p1->orientation.y, 0);
    p2->blockNum = p1->blockNum;
    p2->groundStandHeight = pos.y;
    p2->jumpReturnHeight = pos.y;
    p2->field620 = 0; // death latch (see Player::_Dead)
    p2->flags &= ~TF_DEAD;

    // Player 2 reads pad 1 (the Behaviour ctor/SetAIHandler set pad 0 for players).
    if (p2->behaviour) {
        p2->behaviour->padPort = 1;
    }

    p2->UpdatePosition();
    p2->ResetRenderInterpolation();
    p2->flags |= TF_ACTIVATED;
}

// Takes player 2 out of the scene: no think, no draw, no collisions, no hits.
void ParkP2() {
    if (!s_p2 || s_parked || !g_ai) {
        return;
    }
    if (!IsInList(g_ai->humanoidList, s_p2)) {
        // Already being removed by the game (death staging): leave it alone.
        return;
    }
    FightingCollision::RemoveHumanoid(s_p2);
    g_ai->humanoidList.RemNode(s_p2);
    s_parked = true;

    // Enemies chasing player 2 go after player 1.
    for (ccMinNode* n = g_ai->humanoidList.head; n; n = n->next) {
        Humanoid* h = static_cast<Humanoid*>(n);
        if (h->field256 == reinterpret_cast<uintptr_t>(s_p2)) {
            h->field256 = reinterpret_cast<uintptr_t>(Player::s_player);
        }
    }
}

void UnparkP2() {
    if (!s_p2 || !s_parked || !g_ai) {
        return;
    }
    g_ai->humanoidList.AddNodeTail(s_p2);
    FightingCollision::InsertHumanoid(s_p2);
    s_parked = false;
}

void CreateP2(Player* p1) {
    LVector pos = BesidePlayer1(p1);
    SVector orient = {};
    orient.y = (s16)p1->orientation.y;

    s_spawningP2 = true;
    Thing* thing = g_ai->AddThingNoTagList("Jackie2", AITypes::TT_PLAYER, &pos, &orient, nullptr, nullptr);
    s_spawningP2 = false;

    if (!thing || thing != static_cast<Thing*>(s_p2)) {
        LOG_ALWAYS("[Coop] failed to spawn player 2");
        s_p2 = nullptr;
        return;
    }

    if (!(s_p2->flags & TF_MODEL_CREATED)) {
        s_p2->modelHash = Player1ModelHash(p1);
        s_p2->CreateModel(nullptr);
    }

    // Join the melee hit system (player 1 is inserted by World on level load).
    FightingCollision::InsertHumanoid(s_p2);

    PlaceP2AtPlayer1(s_p2, p1);
    LOG_ALWAYS("[Coop] player 2 spawned at (%d, %d, %d) model=%s modelHash=0x%08X block=%u",
               s_p2->pos.x, s_p2->pos.y, s_p2->pos.z,
               (s_p2->flags & TF_MODEL_CREATED) ? "yes" : "NO",
               (u32)s_p2->modelHash, (u32)s_p2->blockNum);
}

// Puts player 2 (back) into the scene next to player 1.
void BringP2In(Player* p1) {
    s_out = false;
    s_deathPending = false;
    if (!s_p2) {
        CreateP2(p1);
        return;
    }
    UnparkP2();
    PlaceP2AtPlayer1(s_p2, p1);
}

// Which level model player 1 was built from. Player 1's modelHash is not kept
// after creation, but its model remembers the source (LevelManager::FindModel key).
u32 Player1ModelHash(const Player* p1) {
    if (p1->modelHash) {
        return p1->modelHash;
    }
    const Model* m = static_cast<const Model*>(p1->model);
    return m ? m->nameCRC : 0u;
}

s32 Abs(s32 v) {
    return v < 0 ? -v : v;
}

f32 DistSq(const Thing* a, const Thing* b) {
    const f32 dx = (f32)(a->pos.x - b->pos.x);
    const f32 dy = (f32)(a->pos.y - b->pos.y);
    const f32 dz = (f32)(a->pos.z - b->pos.z);
    return dx * dx + dy * dy + dz * dz;
}
} // namespace

// --- Options -----------------------------------------------------------------

bool IsEnabled() {
    return s_enabledSetting && !EnvDisabled();
}

bool GetEnabledSetting() {
    return s_enabledSetting;
}

void SetEnabledSetting(bool enabled) {
    if (s_enabledSetting == enabled) {
        return;
    }
    s_enabledSetting = enabled;
    if (!enabled) {
        // Player 2 leaves; it has to press Start again after co-op is back on.
        s_joined = false;
        s_out = false;
        s_deathPending = false;
        s_spawnPending = false;
        ParkP2();
    }
    ApplyInputSettings();
}

int GetPlayerDevice(int player) {
    return s_device[player == 0 ? 0 : 1];
}

void SetPlayerDevice(int player, int device) {
    if (device < 0 || device >= InputDevice_Count) {
        return;
    }
    const int me = player == 0 ? 0 : 1;
    const int other = 1 - me;
    if (s_device[other] == device) {
        s_device[other] = s_device[me];
    }
    s_device[me] = device;
    ApplyInputSettings();
}

void ApplyInputSettings() {
    if (!g_actionInput) {
        return;
    }
    g_actionInput->SetSplitDevices(IsEnabled());
    g_actionInput->SetPlayerDevice(0, s_device[0]);
    g_actionInput->SetPlayerDevice(1, s_device[1]);
}

// --- Player 2 ----------------------------------------------------------------

Player* GetP2() {
    return s_p2;
}

bool IsP2InScene() {
    return s_p2 && !s_parked && !s_out && !s_deathPending;
}

bool IsP2InPlay() {
    return IsP2InScene() && (s_p2->flags & TF_ACTIVATED) && !(s_p2->flags & TF_DEAD)
        && s_p2->health > 0 && !IsCutsceneRunning();
}

bool IsPlayer(const Thing* thing) {
    if (!thing) {
        return false;
    }
    return thing == static_cast<const Thing*>(Player::s_player)
        || (s_p2 && thing == static_cast<const Thing*>(s_p2));
}

bool IsSpawningP2() {
    return s_spawningP2;
}

void OnPlayerConstructed(Player* player) {
    if (s_spawningP2) {
        s_p2 = player;
        // Player 2 has no spawn point in the level database, so AnalyzeMesh
        // gives it no model hash and no block: without a model it is invisible
        // and skipped by floor collision (it falls through the level).
        if (Player* p1 = Player::s_player) {
            player->modelHash = Player1ModelHash(p1);
            player->blockNum = p1->blockNum;
        }
    }
}

void OnPlayerDestroyed(Player* player) {
    if (player != s_p2) {
        return;
    }
    s_p2 = nullptr;
    s_parked = false;
    s_deathPending = false;
    if (!s_unpopulating && s_joined && !s_out) {
        // Removed by the game during play: bring a new one in.
        LOG_ALWAYS("[Coop] player 2 was deleted during play, spawning a new one");
        s_spawnPending = true;
    }
}

void SpawnP2(Player* p1, const DBRoot* /*spawnPoint*/) {
    s_lastLives = p1 ? p1->livesLeft : -1;
    if (!IsEnabled() || !s_joined) {
        return;
    }
    // A (re)loaded level: player 1 lost a life or moved on, so a knocked out
    // player 2 is back too.
    s_out = false;
    s_deathPending = false;
    if (s_p2) {
        UnparkP2();
        if (p1) {
            PlaceP2AtPlayer1(s_p2, p1);
        }
        return;
    }
    // Created on the first gameplay frame, when player 1 is fully set up.
    s_spawnPending = true;
}

void OnUnPopulate() {
    s_unpopulating = true;
    s_spawnPending = false;
    // A parked player 2 goes back to the list so the unload deletes it.
    UnparkP2();
}

void OnUnPopulateDone() {
    s_unpopulating = false;
}

void OnP2Died(const char* reason) {
    if (!s_p2 || s_out || s_deathPending) {
        return;
    }
    Player* p1 = Player::s_player;
    LOG_ALWAYS("[Coop] player 2 knocked out (%s) at (%d, %d, %d) hp=%d state=%d; player 1 at (%d, %d, %d)",
               reason ? reason : "?",
               s_p2->pos.x, s_p2->pos.y, s_p2->pos.z,
               (s32)s_p2->health, (s32)s_p2->actionState,
               p1 ? p1->pos.x : 0, p1 ? p1->pos.y : 0, p1 ? p1->pos.z : 0);
    s_deathPending = true;
}

bool SkipP2Think(const Player* player) {
    return player && player == s_p2 && (s_deathPending || s_out);
}

void Update() {
    if (g_actionInput) {
        // While player 2 has not joined, its Start joins instead of pausing.
        g_actionInput->SetP2StartReserved(IsEnabled() && InGameplay() && !s_joined);
    }

    if (!IsEnabled()) {
        if (s_p2 && !s_parked) {
            ParkP2();
        }
        return;
    }
    if (!InGameplay()) {
        return;
    }
    Player* p1 = Player::s_player;
    if (!p1) {
        return;
    }

    const bool cutscene = IsCutsceneRunning();

    // Player 1 lost a life without a level reload: a knocked out player 2 is back.
    const s32 lives = p1->livesLeft;
    if (s_lastLives >= 0 && lives < s_lastLives && s_joined && (s_out || s_deathPending)) {
        LOG_ALWAYS("[Coop] player 1 lost a life, player 2 is back");
        BringP2In(p1);
    }
    s_lastLives = lives;

    if (!s_joined) {
        if (g_actionInput && g_actionInput->P2StartJustPressed() && !cutscene && p1->health > 0) {
            s_joined = true;
            LOG_ALWAYS("[Coop] player 2 joined");
            BringP2In(p1);
        }
        s_wasCutscene = cutscene;
        return;
    }

    if (!s_p2) {
        if (s_spawnPending && !s_out) {
            s_spawnPending = false;
            CreateP2(p1);
        }
        s_wasCutscene = cutscene;
        return;
    }

    if (s_deathPending) {
        s_deathPending = false;
        s_out = true;
        ParkP2();
        s_wasCutscene = cutscene;
        return;
    }
    if (s_out || s_parked) {
        s_wasCutscene = cutscene;
        return;
    }

    Player* p2 = s_p2;

    if (cutscene) {
        // Keep player 2 with player 1: the director may teleport player 1 to a
        // place player 2 cannot reach on its own (or leave it over a pit).
        const LVector target = BesidePlayer1(p1, kCutsceneOffsetX);
        const s32 dx = Abs(p2->pos.x - target.x);
        const s32 dz = Abs(p2->pos.z - target.z);
        const s32 dy = Abs(p2->pos.y - target.y);
        if (dx > kCutsceneLeashXZ || dz > kCutsceneLeashXZ || dy > kCutsceneLeashY) {
            SnapP2ToPlayer1(p2, p1);
        }
    }
    else if (s_wasCutscene) {
        // Cutscene over: hand player 2 back to its pad, next to player 1.
        p2->flags2 &= ~TF2_NIS_MASK;
        if (p2->actionState == static_cast<s32>(AS_NIS_MODE)) {
            PlaceP2AtPlayer1(p2, p1);
        }
        LOG_ALWAYS("[Coop] cutscene over");
    }
    else {
        // Gameplay: player 2 left too far behind (or ahead) comes back.
        const s32 dx = Abs(p2->pos.x - p1->pos.x);
        const s32 dz = Abs(p2->pos.z - p1->pos.z);
        const s32 dy = Abs(p2->pos.y - p1->pos.y);
        if (dx > kMaxSeparationXZ || dz > kMaxSeparationXZ || dy > kMaxSeparationY) {
            LOG_ALWAYS("[Coop] player 2 too far from player 1, bringing it back");
            PlaceP2AtPlayer1(p2, p1);
        }
    }
    s_wasCutscene = cutscene;
}

// --- Cutscenes ---------------------------------------------------------------

Humanoid* GetDirectorMirror(Humanoid* target) {
    if (!IsP2InScene() || !target || target != static_cast<Humanoid*>(Player::s_player)) {
        return nullptr;
    }
    return s_p2;
}

void AfterDirectorMirrorCmd(Humanoid* mirror, Humanoid* primary, int op) {
    if (!mirror || !primary) {
        return;
    }
    // Positions in the script are absolute: put player 2 beside player 1
    // instead of on top of it.
    if (op == static_cast<s32>(DirectorHumanoidCmd::SetPosition)
        || op == static_cast<s32>(DirectorHumanoidCmd::SetPositionByCurrent)) {
        LVector pos = primary->pos;
        pos.x += kCutsceneOffsetX;
        mirror->pos = pos;
        mirror->homePos = pos;
        mirror->ResetRenderInterpolation();
    }
}

// --- Enemies, camera, hits -----------------------------------------------------

Player* TargetFor(const Humanoid* agent) {
    Player* p1 = Player::s_player;
    if (!IsP2InPlay() || !agent) {
        return p1;
    }
    Player* p2 = s_p2;
    if (!p1 || p1->health <= 0) {
        return p2;
    }

    const f32 d1 = DistSq(agent, p1);
    const f32 d2 = DistSq(agent, p2);
    const f32 ratioSq = kTargetSwitchRatio * kTargetSwitchRatio;

    const Humanoid* current = reinterpret_cast<const Humanoid*>(agent->field256);
    if (current == p1 && d1 <= d2 * ratioSq) {
        return p1;
    }
    if (current == p2 && d2 <= d1 * ratioSq) {
        return p2;
    }
    return (d2 < d1) ? p2 : p1;
}

void GetCameraFocusOffset(const Thing* cameraTarget, LVector& offset) {
    offset = {};
    Player* p1 = Player::s_player;
    if (!cameraTarget || cameraTarget != static_cast<const Thing*>(p1) || !IsP2InPlay()) {
        return;
    }
    // Midpoint between the two players.
    offset.x = (s_p2->pos.x - p1->pos.x) / 2;
    offset.y = (s_p2->pos.y - p1->pos.y) / 2;
    offset.z = (s_p2->pos.z - p1->pos.z) / 2;
}

static s32 GetCameraPullback(const Thing* cameraTarget) {
    Player* p1 = Player::s_player;
    if (!cameraTarget || cameraTarget != static_cast<const Thing*>(p1) || !IsP2InPlay()) {
        return 0;
    }
    const f32 dx = (f32)(s_p2->pos.x - p1->pos.x);
    const f32 dz = (f32)(s_p2->pos.z - p1->pos.z);
    const f32 sep = std::sqrt(dx * dx + dz * dz);
    f32 pull = (sep - (f32)kCameraPullbackStart) * kCameraPullbackRate;
    if (pull < 0.0f) {
        pull = 0.0f;
    }
    if (pull > (f32)kCameraPullbackMax) {
        pull = (f32)kCameraPullbackMax;
    }
    return (s32)pull;
}

void PullCameraBack(const Thing* cameraTarget, LVector& eye, const LVector& lookAt) {
    const s32 pull = GetCameraPullback(cameraTarget);
    if (pull <= 0) {
        return;
    }
    const f32 dx = (f32)(eye.x - lookAt.x);
    const f32 dy = (f32)(eye.y - lookAt.y);
    const f32 dz = (f32)(eye.z - lookAt.z);
    const f32 len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1.0f) {
        return;
    }
    const f32 k = (f32)pull / len;
    eye.x += (s32)(dx * k);
    eye.y += (s32)(dy * k);
    eye.z += (s32)(dz * k);
}

bool IsFriendlyHit(const Humanoid* attacker, const Humanoid* victim) {
    return s_p2 && IsPlayer(attacker) && IsPlayer(victim);
}

// --- HUD -----------------------------------------------------------------------

HudP2 GetHudState(int& health, int& maxHealth) {
    health = 0;
    maxHealth = 1;
    if (!IsEnabled() || !InGameplay() || !Player::s_player) {
        return HudP2::None;
    }
    if (!s_joined) {
        return HudP2::PressStart;
    }
    if (s_out || s_deathPending || !s_p2) {
        return HudP2::KnockedOut;
    }
    health = s_p2->health > 0 ? (int)s_p2->health : 0;
    maxHealth = s_p2->maxHealth > 0 ? (int)s_p2->maxHealth : 1;
    return HudP2::Playing;
}

bool IsP2OnKeyboard() {
    return s_device[1] == InputDevice_Keyboard;
}

// --- Black shirt -----------------------------------------------------------------

namespace {
struct ClutRect {
    s16 x, y, w, h;
};
constexpr int kMaxShirtCluts = 8;
constexpr int kMaxClutEntries = 256;
ClutRect s_shirtCluts[kMaxShirtCluts] = {};
int s_shirtClutCount = 0;
u16 s_savedClut[kMaxShirtCluts][kMaxClutEntries] = {};

// Jackie's white T-shirt textures (front with the logo, back, sleeves).
const char* const kShirtTextures[] = { "Logo1", "w1New", "w2New" };

bool EqualsNoCase(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        if (std::tolower((unsigned char)*a) != std::tolower((unsigned char)*b)) {
            return false;
        }
    }
    return *a == *b;
}

// Near-grey colours (the white cloth) become near-black, keeping their
// shading; coloured ones (the logo) stay as they are.
u16 DarkenShirtColour(u16 v) {
    if (v == 0) {
        return v; // transparent
    }
    const u16 stp = v & 0x8000;
    const s32 r = v & 31;
    const s32 g = (v >> 5) & 31;
    const s32 b = (v >> 10) & 31;
    const s32 hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
    const s32 lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
    if (hi - lo > 6) {
        return v;
    }
    s32 lum = (r + g + b) / 3;
    s32 dark = 1 + (lum * 5) / 31; // 1..6 out of 31
    return (u16)(stp | dark | (dark << 5) | (dark << 10));
}

World* ShirtWorld() {
    return g_game ? g_game->GetWorld() : nullptr;
}
} // namespace

void NoteCharacterClut(const char* charName, const char* textureName, int x, int y, int w, int h) {
    if (!charName || !textureName || !EqualsNoCase(charName, "JACKIE")) {
        return;
    }
    bool shirt = false;
    for (const char* name : kShirtTextures) {
        shirt = shirt || EqualsNoCase(textureName, name);
    }
    if (!shirt || w <= 0 || h <= 0 || w * h > kMaxClutEntries) {
        return;
    }
    for (int i = 0; i < s_shirtClutCount; i++) {
        const ClutRect& r = s_shirtCluts[i];
        if (r.x == x && r.y == y && r.w == w && r.h == h) {
            return;
        }
    }
    if (s_shirtClutCount < kMaxShirtCluts) {
        s_shirtCluts[s_shirtClutCount++] = ClutRect{ (s16)x, (s16)y, (s16)w, (s16)h };
    }
}

ShirtScope::ShirtScope(const Thing* drawn) {
    if (!drawn || drawn != static_cast<const Thing*>(s_p2) || s_shirtClutCount == 0) {
        return;
    }
    // The real-texture renderer keeps its own copies of the textures.
    if (p3d::context && p3d::context->IsRealTextureModeEnabled()) {
        return;
    }
    World* world = ShirtWorld();
    if (!world) {
        return;
    }
    const PsxVRAM& vram = world->GetVRAM();
    u16 dark[kMaxClutEntries];
    for (int i = 0; i < s_shirtClutCount; i++) {
        const ClutRect& r = s_shirtCluts[i];
        int k = 0;
        for (int row = 0; row < r.h; row++) {
            for (int col = 0; col < r.w; col++, k++) {
                const u16 v = vram.Get(r.x + col, r.y + row);
                s_savedClut[i][k] = v;
                dark[k] = DarkenShirtColour(v);
            }
        }
        world->UploadToVRAM(r.x, r.y, r.w, r.h, reinterpret_cast<const u8*>(dark));
    }
    m_active = true;
}

ShirtScope::~ShirtScope() {
    if (!m_active) {
        return;
    }
    World* world = ShirtWorld();
    if (!world) {
        return;
    }
    for (int i = 0; i < s_shirtClutCount; i++) {
        const ClutRect& r = s_shirtCluts[i];
        world->UploadToVRAM(r.x, r.y, r.w, r.h, reinterpret_cast<const u8*>(s_savedClut[i]));
    }
}

} // namespace Coop
