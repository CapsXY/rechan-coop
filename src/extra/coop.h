#pragma once

// Local co-op: a second Jackie (player 2) driven by pad 1.
//
// Player 1 keeps the original global (Player::s_player), so camera, HUD,
// checkpoints and scripted sequences keep following player 1. Player 2 is an
// extra Player object spawned next to player 1 on every level populate.
//
// Input split (see ActionInput / InputManager::ServiceHostPads):
//   keyboard + mouse -> pad 0 -> player 1
//   gamepad          -> pad 1 -> player 2
//
// Enabled by default. Set RECHAN_COOP=0 to play single player as usual.

class Thing;
class Humanoid;
class Player;
struct DBRoot;
struct LVector;

namespace Coop {

bool IsEnabled();

// The spawned player 2, or nullptr.
Player* GetP2();

// True for player 1 and player 2: use where the original code asks
// "is this humanoid the player?" (this == Player::s_player).
bool IsPlayer(const Thing* thing);

// Set while player 2 is being constructed, so the Player constructor
// does not take over Player::s_player.
bool IsSpawningP2();

// Called from the Player constructor/destructor.
void OnPlayerConstructed(Player* player);
void OnPlayerDestroyed(Player* player);

// Called from AI::Populate once player 1 is placed for the level. Player 2
// is created later, in Update(), when no cutscene is running.
void SpawnP2(Player* p1, const DBRoot* spawnPoint);

// Called every frame from AI::MoveThings. Creates player 2 after the intro
// cutscene, takes it out of the scene during cutscenes and puts it back
// beside player 1 when they end.
void Update();

// Director (cutscene) commands: what the director does to player 1 is
// repeated on the returned humanoid (player 2), or nullptr.
Humanoid* GetDirectorMirror(Humanoid* target);
// After a command was repeated on player 2 (op = DirectorHumanoidCmd).
void AfterDirectorMirrorCmd(Humanoid* mirror, Humanoid* primary, int op);

// Enemies: the player an enemy should go after (the nearer one, with some
// stickiness). Player 1 when player 2 is not in play.
Player* TargetFor(const Humanoid* agent);

// Shared camera: offset from player 1 to the midpoint of both players, and
// moving the eye back (away from the look-at point) as the players separate.
// Both do nothing unless cameraTarget is player 1 and player 2 is in play.
void GetCameraFocusOffset(const Thing* cameraTarget, LVector& offset);
void PullCameraBack(const Thing* cameraTarget, LVector& eye, const LVector& lookAt);

// No friendly fire between the two players.
bool IsFriendlyHit(const Humanoid* attacker, const Humanoid* victim);

// Called around AI::UnPopulate (level unload).
void OnUnPopulate();
void OnUnPopulateDone();

// Player 2 death: instead of the death script, player 2 is put back
// beside player 1 at the start of its next Think.
void RequestP2Respawn(const char* reason);
bool ConsumeP2Respawn();
void RespawnP2BesidePlayer1();

} // namespace Coop
