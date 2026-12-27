// Bot_gravgun.cpp - picking up and throwing props with the gravity gun.
//
// The bot presses the same buttons a player does (attack2 to grab, attack to
// throw), so the game applies its own range, weight, damage and kill credit
// rules.
#include "Bot.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "core/Button.h"
#include "core/HrcEngine.h"
#include "core/Tools.h"
#include "plugin/hrcbot_cvars.h"

namespace hrc
{

int g_gravPickups = 0;
int g_gravThrows = 0;
int g_gravFails = 0;

static const char *GRAVGUN = "weapon_physcannon";
static const float GRAV_SPEED = 450.0f;
static const float GRAV_SEARCH_RANGE = 500.0f;
static const float GRAV_ONLY_SEARCH_RANGE = 1200.0f;
static const float GRAV_PULL_RANGE = 500.0f;
static const float GRAV_CARRY_TURN = 5.0f; // Degrees per command.
static const float GRAV_GRAB_RANGE = 180.0f; // The gun attaches within 250.
static const float GRAV_MIN_TARGET = 150.0f;
static const float GRAV_MAX_TARGET = 1000.0f;
static const float GRAV_WORLD_GRAVITY = 600.0f;

static bool HoldingGravGun(IPlayerInfo *pi)
{
	const char *name = pi ? pi->GetWeaponName() : NULL;
	return name && strcmp(name, GRAVGUN) == 0;
}

// Launch speed the game gives a prop of this mass.
static float LaunchSpeed(float mass)
{
	if (mass <= 100.0f)
		return 1500.0f;
	float t = (mass - 100.0f) / 500.0f;
	if (t > 1.0f)
		t = 1.0f;
	return 1500.0f - 800.0f * (t * t * (3.0f - 2.0f * t));
}

// AimAt() restarts from a level view every frame, which limits it to about 12
// degrees up or down.  Props lie on the floor, so keep our own view angles.
// Returns the remaining error in degrees.
float Bot::AimGravGun(const Vector &point, float step, float yawOff,
                      float pitchOff)
{
	Vector d = point - EyePosition();
	float dist = d.Length();
	if (dist < 1.0f)
	{
		m_cmd.viewangles = m_gravAngles;
		return 180.0f;
	}
	float yaw = RAD2DEG(atan2(d.y, d.x)) + yawOff;
	float pitch = -RAD2DEG(asin(d.z / dist)) + pitchOff;
	if (pitch > 85.0f)
		pitch = 85.0f;
	if (pitch < -85.0f)
		pitch = -85.0f;
	m_gravAngles.y = WrapAngle(ApproachAngle(yaw, m_gravAngles.y, step));
	m_gravAngles.x = ApproachAngle(pitch, m_gravAngles.x, step);
	m_gravAngles.z = 0.0f;
	m_cmd.viewangles = m_gravAngles;
	float yawErr = fabs(WrapAngle(yaw - m_gravAngles.y));
	float pitchErr = fabs(WrapAngle(pitch - m_gravAngles.x));
	return yawErr > pitchErr ? yawErr : pitchErr;
}

// Weapon managers replace a player's guns a moment after the spawn.  Leave the
// bot's weapon alone until that has settled, then remember what it was given.
void Bot::WatchSpawnWeapon(bool justSpawned)
{
	if (!g_globals)
		return;
	float now = g_globals->curtime;
	if (justSpawned)
	{
		m_spawnWeapon[0] = '\0';
		m_gravOldWeapon[0] = '\0';
		m_spawnWeaponTime = now + 0.6f;
	}
	if (m_spawnWeaponTime <= 0.0f || !IsAlive())
		return;
	if (now < m_spawnWeaponTime && m_spawnWeaponTime < now + 5.0f)
		return;
	m_spawnWeaponTime = 0.0f;
	const char *forced = ForcedSpawnWeapon();
	if (forced)
	{
		ClientCommandSafe(m_edict, "use weapon_%s", forced);
		return;
	}
	const char *given = m_pi->GetWeaponName();
	if (given && strcmp(given, GRAVGUN) != 0)
		snprintf(m_spawnWeapon, sizeof(m_spawnWeapon), "%s", given);
}

// Go back to a normal weapon.  The game ignores a request for a gun the bot
// does not have, so each call offers the next one.
void Bot::PutGravGunAway()
{
	static const char *const guns[] = { "smg1", "shotgun", "pistol", "357",
	                                    "ar2", "crossbow" };
	const int gunCount = (int)(sizeof(guns) / sizeof(guns[0]));
	int turn = m_gravSwitchTry++ % (gunCount + 2);
	if (turn == 0 && m_gravOldWeapon[0])
		ClientCommandSafe(m_edict, "use %s", m_gravOldWeapon);
	else if (turn <= 1)
	{
		const char *forced = ForcedSpawnWeapon();
		if (forced)
			ClientCommandSafe(m_edict, "use weapon_%s", forced);
		else if (m_spawnWeapon[0])
			ClientCommandSafe(m_edict, "use %s", m_spawnWeapon);
	}
	else
		ClientCommandSafe(m_edict, "use weapon_%s", guns[turn - 2]);

	float now = g_globals->curtime;
	m_gravSwitchTime = now + 0.2f;
	if (m_gravSwitchTry > gunCount + 2)
	{
		// Offered everything and still holding it: a gravity gun only game.
		// Keep checking now and then in case a real gun turns up.
		m_gravOnly = true;
		m_gravSwitchTime = now + 5.0f;
	}
}

void Bot::EndGravGun(bool failed)
{
	float now = g_globals->curtime;
	HRandomStream rng((unsigned int)(now * 100.0f) + m_commandNumber);
	if (failed)
	{
		++g_gravFails;
		m_gravSkips[m_gravSkipNext] = m_gravProp.edict;
		m_gravSkipNext = (m_gravSkipNext + 1) % GRAV_SKIPS;
	}
	m_gravPhase = GRAV_NONE;
	m_cmd.viewangles = m_gravAngles; // Do not snap the view this frame.
	if (m_gravOnly)
	{
		m_gravNext = now + rng.RandomFloat(0.2f, 0.7f);
		return;
	}
	m_gravNext = now + rng.RandomFloat(4.0f, 9.0f);
	m_gravSwitchTry = 0;
	PutGravGunAway();
}

bool Bot::StartGravGun()
{
	float now = g_globals->curtime;
	if (m_gravNext > now + 30.0f) // The clock restarted with a new map.
		m_gravNext = now;
	if (now < m_gravNext)
		return false;

	float search = GRAV_SEARCH_RANGE;
	if (m_gravOnly)
	{
		// Nothing else to fight with, so arm up before meeting anyone.
		m_gravNext = now + 0.5f;
		search = GRAV_ONLY_SEARCH_RANGE;
	}
	else
	{
		if (!m_target)
			return false;
		m_gravNext = now + 2.0f;
		if (g_cvCrowbarManiacs && g_cvCrowbarManiacs->GetBool())
			return false;
		float range = (m_aimPoint - EyePosition()).Length();
		if (range < GRAV_MIN_TARGET || range > GRAV_MAX_TARGET)
			return false;
		HRandomStream rng((unsigned int)(now * 100.0f) + m_commandNumber);
		float chance = g_cvGravGunChance ? g_cvGravGunChance->GetFloat() : 50.0f;
		if (rng.RandomFloat(0.0f, 100.0f) >= chance)
			return false;
	}
	if (!FindThrowableProp(EyePosition(), search, m_gravSkips, GRAV_SKIPS,
	                       m_gravProp))
	{
		for (int i = 0; i < GRAV_SKIPS; ++i)
			m_gravSkips[i] = NULL; // Give the rejects another chance.
		return false;
	}

	const char *weapon = m_pi->GetWeaponName();
	if (weapon && !HoldingGravGun(m_pi))
	{
		bool melee = strcmp(weapon, "weapon_crowbar") == 0 ||
		             strcmp(weapon, "weapon_stunstick") == 0;
		snprintf(m_gravOldWeapon, sizeof(m_gravOldWeapon), "%s",
		         melee ? "" : weapon);
	}
	ClientCommandSafe(m_edict, "use %s", GRAVGUN);
	m_gravMass = m_gravProp.mass;
	m_gravAngles = QAngle(0.0f, m_pi->GetAbsAngles().y, 0.0f);
	m_cmd.viewangles = m_gravAngles;
	m_gravGrabbing = false;
	m_gravThrowing = false;
	float dist = (m_gravProp.center - EyePosition()).Length();
	m_gravReady = now + 1.0f; // The gun must be out by then.
	m_gravDeadline = now + 2.5f + dist / 120.0f;
	m_gravPhase = GRAV_FETCH;
	return true;
}

void Bot::FetchProp(float dt)
{
	float now = g_globals->curtime;
	if (!HoldingGravGun(m_pi) && now > m_gravReady)
	{
		EndGravGun(false); // This bot was not given a gravity gun.
		m_gravNext = now + 20.0f;
		return;
	}
	if (!RefreshProp(m_gravProp) || now > m_gravDeadline)
	{
		EndGravGun(true);
		return;
	}
	float dist = (m_gravProp.center - EyePosition()).Length();
	if (m_gravProp.held)
	{
		if (!m_gravGrabbing || dist > 300.0f)
		{
			EndGravGun(false); // Somebody else got there first.
			return;
		}
		HRandomStream rng((unsigned int)(now * 100.0f) + m_commandNumber);
		float spread = g_cvHandicap ? g_cvHandicap->GetInt() * 0.15f : 0.0f;
		if (spread < 0.0f)
			spread = 0.0f;
		if (spread > 12.0f)
			spread = 12.0f;
		m_gravYawOff = rng.RandomFloat(-spread, spread);
		m_gravPitchOff = rng.RandomFloat(-spread, spread) * 0.5f;
		m_gravReady = now + 0.6f;
		m_gravDeadline = now + (m_gravOnly ? 30.0f : 5.0f);
		m_gravAimTarget = NULL;
		m_gravPhase = GRAV_HOLD;
		++g_gravPickups;
		m_cmd.viewangles = m_gravAngles;
		return;
	}
	float err = AimGravGun(m_gravProp.center, 12.0f, 0.0f, 0.0f);
	if (dist > GRAV_GRAB_RANGE)
		MoveToward(m_gravProp.center, dt);
	if (err < 5.0f && dist < GRAV_PULL_RANGE && HoldingGravGun(m_pi))
	{
		// Out of reach this pulls the prop closer, in reach it grabs it.
		m_cmd.buttons |= IN_ATTACK2;
		m_gravGrabbing = true;
	}
}

// Returns false when the bot has nobody to throw at and should roam with the
// prop in hand instead.
bool Bot::ThrowProp(float dt)
{
	float now = g_globals->curtime;
	bool exists = RefreshProp(m_gravProp);
	if (!exists || !m_gravProp.held)
	{
		if (m_gravThrowing)
			++g_gravThrows;
		EndGravGun(false);
		return true;
	}
	if (now > m_gravDeadline + 2.0f)
	{
		EndGravGun(true);
		return true;
	}
	if (now > m_gravDeadline)
	{
		// Took too long.  Let go and start over.
		m_cmd.viewangles = m_gravAngles;
		m_cmd.buttons |= IN_ATTACK;
		return true;
	}
	if (!m_target)
	{
		m_gravAimTarget = NULL;
		return false;
	}

	// Track how fast the target moves so the throw can lead it.
	float tick = g_globals->interval_per_tick;
	if (m_gravAimTarget != m_target || tick <= 0.0f)
	{
		m_gravAimTarget = m_target;
		m_gravAimVel.Init();
		m_gravDeadline = now + 6.0f;
	}
	else
	{
		Vector v = (m_aimPoint - m_gravAimLast) / tick;
		if (v.Length() < 1000.0f)
			m_gravAimVel = m_gravAimVel * 0.85f + v * 0.15f;
	}
	m_gravAimLast = m_aimPoint;

	float range = (m_aimPoint - EyePosition()).Length();
	float flight = range / LaunchSpeed(m_gravMass);
	Vector point = m_aimPoint;
	point.x += m_gravAimVel.x * flight;
	point.y += m_gravAimVel.y * flight;
	point.z += 0.5f * GRAV_WORLD_GRAVITY * flight * flight - 12.0f;

	// Turning too fast shakes the prop loose.
	float err = AimGravGun(point, GRAV_CARRY_TURN, m_gravYawOff,
	                       m_gravPitchOff);
	if (range > 500.0f)
	{
		MoveToward(m_aimPoint, dt);
	}
	else
	{
		float dir = (fmodf(now, 2.0f) < 1.0f) ? 1.0f : -1.0f;
		m_cmd.sidemove = GRAV_SPEED * 0.4f * dir;
	}
	if (now >= m_gravReady && err < 3.0f && range <= GRAV_MAX_TARGET)
	{
		m_cmd.buttons |= IN_ATTACK;
		m_gravThrowing = true;
	}
	return true;
}

// Returns true when the gravity gun is in charge of this frame's command.
bool Bot::ThinkGravGun(float dt)
{
	if (!g_globals || !IsAlive())
	{
		m_gravPhase = GRAV_NONE;
		m_gravSwitchTry = 0;
		return false;
	}
	bool enabled = g_cvGravGun && g_cvGravGun->GetBool();
	if (m_gravPhase == GRAV_NONE)
	{
		if (!enabled || m_spawnWeaponTime > 0.0f)
			return false;
		float now = g_globals->curtime;
		if (m_gravSwitchTime > now + 10.0f)
			m_gravSwitchTime = now;
		if (HoldingGravGun(m_pi))
		{
			// Never fight on with the gravity gun if there is a real gun.
			if (now >= m_gravSwitchTime)
				PutGravGunAway();
		}
		else
		{
			m_gravOnly = false;
			m_gravSwitchTry = 0;
		}
		return StartGravGun();
	}
	if (!enabled)
	{
		EndGravGun(false);
		return false;
	}
	if (m_gravPhase == GRAV_FETCH)
	{
		FetchProp(dt);
		return true;
	}
	return ThrowProp(dt);
}

// Runs after the normal behaviour has filled in the command.
void Bot::FinishGravGun()
{
	if (!HoldingGravGun(m_pi) || !g_cvGravGun || !g_cvGravGun->GetBool())
		return;
	// The normal attack only knows guns; here it would throw the prop away or
	// click on nothing.
	m_cmd.buttons &= ~IN_ATTACK;
	if (m_gravPhase != GRAV_HOLD)
		return;

	// Carrying a prop: walk where the bot wanted to go, but turn gently.
	float from = m_cmd.viewangles.y * 3.14159265f / 180.0f;
	m_gravAngles.y = WrapAngle(ApproachAngle(m_cmd.viewangles.y,
	                                         m_gravAngles.y, GRAV_CARRY_TURN));
	m_gravAngles.x = ApproachAngle(0.0f, m_gravAngles.x, GRAV_CARRY_TURN);
	m_gravAngles.z = 0.0f;
	float to = m_gravAngles.y * 3.14159265f / 180.0f;
	float worldX = cosf(from) * m_cmd.forwardmove + sinf(from) * m_cmd.sidemove;
	float worldY = sinf(from) * m_cmd.forwardmove - cosf(from) * m_cmd.sidemove;
	m_cmd.forwardmove = cosf(to) * worldX + sinf(to) * worldY;
	m_cmd.sidemove = sinf(to) * worldX - cosf(to) * worldY;
	m_cmd.viewangles = m_gravAngles;
}

} // namespace hrc
