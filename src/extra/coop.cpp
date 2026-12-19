#include "extra/coop.h"

#include "ai/player.h"
#include "ai/behaviour.h"
#include "ai/colfight.h"
#include "gen/ai.h"
#include "gen/director.h"
#include "gen/game.h"
#include "gen/model.h"
#include "pc/log.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace Coop {

namespace {
Player* s_p2 = nullptr;
bool s_spawningP2 = false;
bool s_spawnPending = false;     // create player 2 on the next gameplay frame
bool s_unpopulating = false;     // level unload in progress
bool s_p2RespawnRequested = false;
bool s_wasCutscene = false;

// During cutscenes player 2 stands this far from player 1 (world units, X),
// so both are visible. Spawn and respawn use no offset: any offset can land
// in a pit, and humanoid collision pushes the two apart anyway.
constexpr s32 kCutsceneOffsetX = 150;
constexpr s32 kP2OffsetX = 0;

u32 Player1ModelHash(const Player* p1);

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

// A cutscene (NIS) is a director script that takes input away from the player.
bool IsCutsceneRunning() {
    if (g_director && g_director->scriptState != 0 && g_director->enableInput == 0) {
        return true;
    }
    Player* p1 = Player::s_player;
    return p1 && p1->actionState == static_cast<s32>(AS_NIS_MODE);
}

LVector BesidePlayer1(const Player* p1, s32 offsetX = kP2OffsetX) {
    LVector pos = p1->pos;
    pos.x += offsetX;
    return pos;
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

// Full reset next to player 1 (spawn and death).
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
    p2->flags |= TF_ACTIVATED;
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

// Player 2 is in play: not removed, not dead, not in a cutscene.
bool P2InPlay() {
    return s_p2 && (s_p2->flags & TF_ACTIVATED) && !(s_p2->flags & TF_DEAD)
        && s_p2->health > 0 && !s_p2RespawnRequested && !IsCutsceneRunning();
}

f32 DistSq(const Thing* a, const Thing* b) {
    const f32 dx = (f32)(a->pos.x - b->pos.x);
    const f32 dy = (f32)(a->pos.y - b->pos.y);
    const f32 dz = (f32)(a->pos.z - b->pos.z);
    return dx * dx + dy * dy + dz * dz;
}
} // namespace

bool IsEnabled() {
    static const bool enabled = [] {
        const char* env = std::getenv("RECHAN_COOP");
        return !(env && std::strcmp(env, "0") == 0);
    }();
    return enabled;
}

Player* GetP2() {
    return s_p2;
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
    s_p2RespawnRequested = false;
    if (!s_unpopulating) {
        // Removed by the game during play (death staging): bring a new one back.
        LOG_ALWAYS("[Coop] player 2 was deleted during play, spawning a new one");
        s_spawnPending = true;
    }
}

void SpawnP2(Player* p1, const DBRoot* /*spawnPoint*/) {
    if (!IsEnabled()) {
        return;
    }
    if (s_p2) {
        // Still alive from before (no unload): move it to the new start point.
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
}

void OnUnPopulateDone() {
    s_unpopulating = false;
}

void Update() {
    if (!IsEnabled() || !g_ai || !g_game || g_game->GetState() != GameState::Play) {
        return;
    }
    Player* p1 = Player::s_player;
    if (!p1) {
        return;
    }

    if (!s_p2) {
        if (s_spawnPending) {
            s_spawnPending = false;
            CreateP2(p1);
        }
        return;
    }

    const bool cutscene = IsCutsceneRunning();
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
        p2->flags2 &= ~0x70;
        if (p2->actionState == static_cast<s32>(AS_NIS_MODE)) {
            PlaceP2AtPlayer1(p2, p1);
        }
        LOG_ALWAYS("[Coop] cutscene over");
    }
    else if (!s_p2RespawnRequested) {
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

Player* TargetFor(const Humanoid* agent) {
    Player* p1 = Player::s_player;
    if (!P2InPlay() || !agent) {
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
    if (!cameraTarget || cameraTarget != static_cast<const Thing*>(p1) || !P2InPlay()) {
        return;
    }
    // Midpoint between the two players.
    offset.x = (s_p2->pos.x - p1->pos.x) / 2;
    offset.y = (s_p2->pos.y - p1->pos.y) / 2;
    offset.z = (s_p2->pos.z - p1->pos.z) / 2;
}

s32 GetCameraPullback(const Thing* cameraTarget) {
    Player* p1 = Player::s_player;
    if (!cameraTarget || cameraTarget != static_cast<const Thing*>(p1) || !P2InPlay()) {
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

Humanoid* GetDirectorMirror(Humanoid* target) {
    if (!s_p2 || !target || target != static_cast<Humanoid*>(Player::s_player)) {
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

void RequestP2Respawn(const char* reason) {
    if (!s_p2RespawnRequested && s_p2) {
        LOG_ALWAYS("[Coop] player 2 died (%s) at (%d, %d, %d) hp=%d state=%d; player 1 at (%d, %d, %d)",
                   reason ? reason : "?",
                   s_p2->pos.x, s_p2->pos.y, s_p2->pos.z,
                   (s32)s_p2->health, (s32)s_p2->actionState,
                   Player::s_player ? Player::s_player->pos.x : 0,
                   Player::s_player ? Player::s_player->pos.y : 0,
                   Player::s_player ? Player::s_player->pos.z : 0);
    }
    s_p2RespawnRequested = true;
}

bool ConsumeP2Respawn() {
    const bool requested = s_p2RespawnRequested;
    s_p2RespawnRequested = false;
    return requested;
}

void RespawnP2BesidePlayer1() {
    if (s_p2 && Player::s_player) {
        PlaceP2AtPlayer1(s_p2, Player::s_player);
    }
}

} // namespace Coop
