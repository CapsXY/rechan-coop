#pragma once

// Local co-op: a second Jackie (player 2) driven by pad 1.
//
// Player 1 keeps the original global (Player::s_player), so HUD, checkpoints
// and scripted sequences keep following player 1. Player 2 is an extra Player
// object that joins when its device presses Start during gameplay.
//
// Input (see ActionInput / InputManager::ServiceHostPads): each player has its
// own device (keyboard + mouse, gamepad 1 or gamepad 2), chosen in
// Options > Controller. Menu actions work from every device.
//
// Player 2 death: player 2 stays out (knocked out) until player 1 loses a
// life (or the level changes); then it comes back next to player 1.
//
// On by default. RECHAN_COOP=0 (environment) forces it off.

class Thing;
class Humanoid;
class Player;
struct DBRoot;
struct LVector;

namespace Coop {

// --- Options -----------------------------------------------------------------

bool IsEnabled();
bool GetEnabledSetting();
void SetEnabledSetting(bool enabled);
// player: 0 or 1; device: InputDevice (keyboard, gamepad 1, gamepad 2).
// Choosing the other player's device swaps the two.
int GetPlayerDevice(int player);
void SetPlayerDevice(int player, int device);
// Pushes the options to the input layer (call after ActionInput exists).
void ApplyInputSettings();

// --- Player 2 ----------------------------------------------------------------

// The player 2 object, or nullptr. It may be out of the scene (not joined
// yet, knocked out or co-op turned off): see IsP2InScene.
Player* GetP2();
bool IsP2InScene();

// True for player 1 and player 2: use where the original code asks
// "is this humanoid the player?" (this == Player::s_player).
bool IsPlayer(const Thing* thing);

// Set while player 2 is being constructed, so the Player constructor
// does not take over Player::s_player.
bool IsSpawningP2();

// Called from the Player constructor/destructor.
void OnPlayerConstructed(Player* player);
void OnPlayerDestroyed(Player* player);

// Called from AI::Populate once player 1 is placed for the level.
void SpawnP2(Player* p1, const DBRoot* spawnPoint);

// Called every frame from AI::MoveThings: Press Start to join, knock-out,
// cutscene leash and the distance leash.
void Update();

// Called around AI::UnPopulate (level unload).
void OnUnPopulate();
void OnUnPopulateDone();

// Player 2 died (health or a death volume). It leaves the scene and waits
// for player 1 to lose a life.
void OnP2Died(const char* reason);
// True when player 2 must not think this frame (dying or out).
bool SkipP2Think(const Player* player);

// --- Cutscenes ---------------------------------------------------------------

// Director (cutscene) commands: what the director does to player 1 is
// repeated on the returned humanoid (player 2), or nullptr.
Humanoid* GetDirectorMirror(Humanoid* target);
// After a command was repeated on player 2 (op = DirectorHumanoidCmd).
void AfterDirectorMirrorCmd(Humanoid* mirror, Humanoid* primary, int op);

// --- Enemies, camera, hits -----------------------------------------------------

// The player an enemy should go after (the nearer one, with some
// stickiness). Player 1 when player 2 is not in play.
Player* TargetFor(const Humanoid* agent);

// True when player 2 is in play (in the scene, alive, no cutscene).
bool IsP2InPlay();

// Shared camera: offset from player 1 to the midpoint of both players, and
// moving the eye back (away from the look-at point) as the players separate.
// Both do nothing unless cameraTarget is player 1 and player 2 is in play.
void GetCameraFocusOffset(const Thing* cameraTarget, LVector& offset);
void PullCameraBack(const Thing* cameraTarget, LVector& eye, const LVector& lookAt);

// No friendly fire between the two players.
bool IsFriendlyHit(const Humanoid* attacker, const Humanoid* victim);

// --- HUD -----------------------------------------------------------------------

enum class HudP2 {
    None,        // co-op off or not in gameplay
    PressStart,  // waiting for player 2 to join
    Playing,     // health bar
    KnockedOut,  // waiting for player 1 to lose a life
};
HudP2 GetHudState(int& health, int& maxHealth);
// True when player 2 uses the keyboard (its Start is the pause key).
bool IsP2OnKeyboard();

// --- Black shirt -----------------------------------------------------------------

// charmgr: a character CLUT was uploaded to VRAM. Records Jackie's shirt CLUTs.
void NoteCharacterClut(const char* charName, const char* textureName,
                       int x, int y, int w, int h);

// Swaps Jackie's shirt CLUTs to black while player 2 is drawn.
class ShirtScope {
public:
    explicit ShirtScope(const Thing* drawn);
    ~ShirtScope();
    ShirtScope(const ShirtScope&) = delete;
    ShirtScope& operator=(const ShirtScope&) = delete;

private:
    bool m_active = false;
};

} // namespace Coop
