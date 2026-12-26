// PhysBody.h
// Keeps each bot's VPhysics body on top of the bot.
//
// The game gives every player, bots included, a physics body, and thrown props
// hurt a player by hitting that body.  For humans CBasePlayer::PhysicsSimulate
// moves the body after each user command.  IBotController::RunPlayerMove calls
// PlayerRunCommand directly and skips that step, so a plugin bot's body is
// left behind and props pass through the visible bot.
#ifndef HRCBOT_CORE_PHYSBODY_H_
#define HRCBOT_CORE_PHYSBODY_H_

#include <stddef.h>
#include "containers/TCollection.h"

class IPhysics;

namespace hrc
{

class Bot;

// Optional interface: NULL simply disables the feature.
extern IPhysics *g_physics;

// Call once per simulated frame, after the bots have moved.  Returns how many
// bots had a physics body.
int SyncBotPhysicsBodies(TCollection<Bot> &bots);

} // namespace hrc

#endif // HRCBOT_CORE_PHYSBODY_H_
