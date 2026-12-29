#pragma once
// Game title
#define JCS_TITLE "ReChan"
// ReChan version this fork is based on.
#define GAME_VERSION "v1.0.3"
// Version of the co-op fork itself. Releases are tagged COOP_TAG_PREFIX + COOP_VERSION
// ("coop-v1.1.0"), and this is what the updater compares.
#define COOP_VERSION "v1.1.1"
#define COOP_TAG_PREFIX "coop-"
#define UPDATE_REPO_OWNER "CapsXY"
#define UPDATE_REPO_NAME "rechan-coop"

inline constexpr const char* LEGAL_TEXT = R"(
LEGAL NOTICE

ReChan is an independent, unofficial reimplementation project for Jackie Chan Stuntmaster.

No original game assets, disc images, ROM data, videos, music, voice recordings, textures, models, levels, or other copyrighted game content are included or distributed with ReChan. A legally obtained copy of the original game is required.

ReChan is provided free of charge. The source code developed for this project is released under the MIT License.

Jackie Chan Stuntmaster and all related trademarks, copyrights, characters, names, logos, assets, and original game data remain the property of their respective owners.

ReChan is not affiliated with, endorsed by, sponsored by, or approved by the original developers, publishers, license holders, or rights holders.

For updates and more information:
silverwiregames.com/rechan

© 2026 Silverwire Games
)";
