// PhysBody.cpp - see PhysBody.h for why this is needed.
#include "PhysBody.h"

#include <eiface.h>
#include <iserverunknown.h>
#include <vphysics_interface.h>

#include "HrcEngine.h"
#include "bot/Bot.h"

namespace hrc
{

IPhysics *g_physics = NULL;

// Let the body drift this far before snapping it back.  Its velocity matches
// the bot, so it normally stays inside this without being teleported.
static const float BODY_MAX_DRIFT = 2.0f;
// A larger move than this in one tick is a respawn or teleport, not running.
static const float BODY_MAX_STEP = 64.0f;
static const int BODY_MAX_BOTS = 128;

int SyncBotPhysicsBodies(TCollection<Bot> &bots)
{
	if (!g_physics || !g_globals || !g_playerInfoManager)
		return 0;

	struct Entry
	{
		void *entity;
		Vector origin;
		Vector velocity;
	};
	static Entry entries[BODY_MAX_BOTS];
	int count = 0;
	float tick = g_globals->interval_per_tick;

	for (int i = 0; i < bots.Count() && count < BODY_MAX_BOTS; ++i)
	{
		Bot *bot = bots.Get(i);
		edict_t *edict = bot ? bot->GetEdict() : NULL;
		if (!edict || edict->IsFree() || !edict->GetUnknown())
			continue;
		IPlayerInfo *pi = g_playerInfoManager->GetPlayerInfo(edict);
		if (!pi || !pi->IsConnected() || pi->IsDead() || pi->IsObserver())
		{
			bot->ForgetBodyOrigin();
			continue;
		}
		Entry &e = entries[count];
		e.entity = static_cast<void *>(edict->GetUnknown()->GetBaseEntity());
		if (!e.entity)
			continue;
		e.origin = pi->GetAbsOrigin();
		Vector step = bot->StepBodyOrigin(e.origin);
		e.velocity.Init();
		if (tick > 0.0f && step.Length() < BODY_MAX_STEP)
			e.velocity = step / tick;
		++count;
	}
	if (count == 0)
		return 0;

	// Look the bodies up afresh every frame.  The game destroys and recreates
	// them on death and respawn, so a cached pointer could dangle.
	int synced = 0;
	for (int envIndex = 0; envIndex < 4; ++envIndex)
	{
		IPhysicsEnvironment *env =
		    g_physics->GetActiveEnvironmentByIndex(envIndex);
		if (!env)
			break;
		int objectCount = 0;
		const IPhysicsObject **objects = env->GetObjectList(&objectCount);
		for (int o = 0; objects && o < objectCount; ++o)
		{
			IPhysicsObject *body = const_cast<IPhysicsObject *>(objects[o]);
			if (!body)
				continue;
			void *owner = body->GetGameData();
			if (!owner)
				continue;
			for (int n = 0; n < count; ++n)
			{
				if (entries[n].entity != owner)
					continue;
				// Each player owns a standing and a crouching body; only the
				// one in use has collisions enabled.
				if (!body->IsCollisionEnabled())
					break;
				Vector at;
				body->GetPosition(&at, NULL);
				if ((at - entries[n].origin).Length() > BODY_MAX_DRIFT)
					body->SetPosition(entries[n].origin, QAngle(0, 0, 0), true);
				body->SetVelocity(&entries[n].velocity, NULL);
				++synced;
				break;
			}
		}
	}
	return synced;
}

} // namespace hrc
