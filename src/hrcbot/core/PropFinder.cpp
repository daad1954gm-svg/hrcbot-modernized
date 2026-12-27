// PropFinder.cpp - see PropFinder.h.
#include "PropFinder.h"

#include <string.h>
#include <engine/ICollideable.h>
#include <iserverunknown.h>
#include <vphysics_interface.h>

#include "HrcEngine.h"
#include "PhysBody.h"

namespace hrc
{

// Flag values from the game's physics_shared.h.
static const unsigned short PROP_CONSTRAINED = 0x0002;
static const unsigned short PROP_HELD = 0x0004;
static const unsigned short PROP_NO_PICKUP = 0x0080;

static const float PROP_MIN_MASS = 8.0f;    // Lighter props barely hurt.
static const float PROP_MAX_MASS = 250.0f;  // physcannon_maxmass.
static const int MAX_CANDIDATES = 32;

struct Candidate
{
	PropInfo info;
	void *entity;
	float dist;
	bool usable;
	bool frozen; // Motion is off; some of these wake up when grabbed.
	bool seen;
};

static void *EntityOf(edict_t *edict)
{
	if (!edict || edict->IsFree() || !edict->GetUnknown())
		return NULL;
	return static_cast<void *>(edict->GetUnknown()->GetBaseEntity());
}

static bool CenterOf(edict_t *edict, Vector &center)
{
	ICollideable *col = edict->GetCollideable();
	if (!col)
		return false;
	Vector mins, maxs;
	col->WorldSpaceSurroundingBounds(&mins, &maxs);
	center = (mins + maxs) * 0.5f;
	return true;
}

// Fills in mass and state for every candidate with one pass over the physics
// objects.  Object pointers are never kept, since the game frees them freely.
static void ReadPhysics(Candidate *list, int count)
{
	for (int n = 0; n < count; ++n)
	{
		list[n].info.mass = 0.0f;
		list[n].info.held = false;
		list[n].usable = true;
		list[n].frozen = false;
		list[n].seen = false;
	}
	if (!g_physics)
		return;
	for (int e = 0; e < 4; ++e)
	{
		IPhysicsEnvironment *env = g_physics->GetActiveEnvironmentByIndex(e);
		if (!env)
			break;
		int total = 0;
		const IPhysicsObject **objects = env->GetObjectList(&total);
		for (int o = 0; objects && o < total; ++o)
		{
			const IPhysicsObject *obj = objects[o];
			void *owner = obj ? obj->GetGameData() : NULL;
			if (!owner)
				continue;
			for (int n = 0; n < count; ++n)
			{
				if (list[n].entity != owner)
					continue;
				unsigned short flags = obj->GetGameFlags();
				list[n].seen = true;
				list[n].info.mass += obj->GetMass();
				if (flags & PROP_HELD)
					list[n].info.held = true;
				if (!obj->IsMotionEnabled())
					list[n].frozen = true;
				if (obj->IsStatic() ||
				    (flags & (PROP_NO_PICKUP | PROP_CONSTRAINED)))
					list[n].usable = false;
				break;
			}
		}
	}
}

static bool IsSkipped(edict_t *edict, edict_t *const *skip, int skipCount)
{
	for (int i = 0; i < skipCount; ++i)
		if (skip[i] == edict)
			return true;
	return false;
}

bool FindThrowableProp(const Vector &eye, float maxDist,
                       edict_t *const *skip, int skipCount, PropInfo &out)
{
	if (!g_physics || !g_globals || !g_engine)
		return false;

	static Candidate list[MAX_CANDIDATES];
	int count = 0;
	for (int i = g_globals->maxClients + 1; i < g_globals->maxEntities; ++i)
	{
		edict_t *edict = g_engine->PEntityOfEntIndex(i);
		if (!edict || edict->IsFree())
			continue;
		const char *cls = edict->GetClassName();
		if (!cls || (strncmp(cls, "prop_physics", 12) != 0 &&
		             strcmp(cls, "func_physbox") != 0))
			continue;
		if (IsSkipped(edict, skip, skipCount))
			continue;
		Candidate c;
		c.entity = EntityOf(edict);
		if (!c.entity || !CenterOf(edict, c.info.center))
			continue;
		Vector d = c.info.center - eye;
		c.dist = d.Length();
		// Too far, or underfoot: the gun refuses the prop you stand on.
		if (c.dist > maxDist || d.Length2D() < 32.0f)
			continue;
		if (!HasLineOfSight(eye, c.info.center))
			continue;
		c.info.edict = edict;
		c.info.serial = edict->m_NetworkSerialNumber;
		if (count < MAX_CANDIDATES)
		{
			list[count++] = c;
			continue;
		}
		int farthest = 0;
		for (int n = 1; n < count; ++n)
			if (list[n].dist > list[farthest].dist)
				farthest = n;
		if (c.dist < list[farthest].dist)
			list[farthest] = c;
	}
	if (count == 0)
		return false;

	ReadPhysics(list, count);
	int best = -1;
	float bestScore = 0.0f;
	for (int n = 0; n < count; ++n)
	{
		const Candidate &c = list[n];
		if (!c.seen || !c.usable || c.info.held ||
		    c.info.mass < PROP_MIN_MASS || c.info.mass > PROP_MAX_MASS)
			continue;
		// Near is good, heavy is good.
		float score = c.dist - c.info.mass;
		if (c.frozen)
			score += 600.0f; // Only when nothing loose is around.
		if (best < 0 || score < bestScore)
		{
			best = n;
			bestScore = score;
		}
	}
	if (best < 0)
		return false;
	out = list[best].info;
	return true;
}

bool RefreshProp(PropInfo &prop)
{
	Candidate c;
	c.entity = EntityOf(prop.edict);
	if (!c.entity || prop.edict->m_NetworkSerialNumber != prop.serial)
		return false;
	c.info = prop;
	if (!CenterOf(prop.edict, c.info.center))
		return false;
	ReadPhysics(&c, 1);
	if (!c.seen)
		return false;
	prop = c.info;
	return true;
}

} // namespace hrc
