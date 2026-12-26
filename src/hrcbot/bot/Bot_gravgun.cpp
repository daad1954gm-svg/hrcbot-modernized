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

static const char *GRAVGUN = "weapon_physcannon";
static const float GRAV_SPEED = 450.0f;
static const float GRAV_SEARCH_RANGE = 400.0f;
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

// Go back to a normal weapon.  A gun without ammo is refused by the game, so
// each retry offers the next one.
void Bot::PutGravGunAway()
{
	const char *spawn = g_cvSpawnWeapon ? g_cvSpawnWeapon->GetString() : "smg1";
	switch (m_gravSwitchTry++ % 5)
	{
	case 0:
		if (m_gravOldWeapon[0])
		{
			ClientCommandSafe(m_edict, "use %s", m_gravOldWeapon);
			break;
		}
		// fall through
	case 1: ClientCommandSafe(m_edict, "use weapon_%s", spawn); break;
	case 2: ClientCommandSafe(m_edict, "use weapon_smg1"); break;
	case 3: ClientCommandSafe(m_edict, "use weapon_pistol"); break;
	default:
		ClientCommandSafe(m_edict, "use weapon_crowbar");
		ClientCommandSafe(m_edict, "use weapon_stunstick");
		break;
	}
	m_gravSwitchTime = g_globals->curtime + 0.75f;
}

void Bot::EndGravGun(bool failed)
{
	HRandomStream rng((unsigned int)(g_globals->curtime * 100.0f) +
	                  m_commandNumber);
	m_gravSkip = failed ? m_gravProp.edict : NULL;
	m_gravPhase = GRAV_NONE;
	m_cmd.viewangles = m_gravAngles; // Do not snap the view this frame.
	m_gravNext = g_globals->curtime + rng.RandomFloat(4.0f, 9.0f);
	m_gravSwitchTry = 0;
	PutGravGunAway();
}

bool Bot::StartGravGun()
{
	float now = g_globals->curtime;
	if (m_gravNext > now + 30.0f) // The clock restarted with a new map.
		m_gravNext = now;
	if (!m_target || now < m_gravNext)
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
	if (!FindThrowableProp(EyePosition(), GRAV_SEARCH_RANGE, m_gravSkip,
	                       m_gravProp))
	{
		m_gravSkip = NULL;
		return false;
	}

	const char *weapon = m_pi->GetWeaponName();
	if (weapon && !HoldingGravGun(m_pi))
		snprintf(m_gravOldWeapon, sizeof(m_gravOldWeapon), "%s", weapon);
	ClientCommandSafe(m_edict, "use %s", GRAVGUN);
	m_gravMass = m_gravProp.mass;
	m_gravAngles = QAngle(0.0f, m_pi->GetAbsAngles().y, 0.0f);
	m_cmd.viewangles = m_gravAngles;
	m_gravGrabbing = false;
	m_gravThrowing = false;
	m_gravDeadline = now + 4.0f;
	m_gravPhase = GRAV_FETCH;
	return true;
}

void Bot::FetchProp(float dt)
{
	float now = g_globals->curtime;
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
			EndGravGun(true); // Somebody else got there first.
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
		m_gravDeadline = now + 5.0f;
		m_gravAimTarget = NULL;
		m_gravPhase = GRAV_HOLD;
		++g_gravPickups;
		m_cmd.viewangles = m_gravAngles;
		return;
	}
	float err = AimGravGun(m_gravProp.center, 12.0f, 0.0f, 0.0f);
	if (dist > GRAV_GRAB_RANGE)
		MoveToward(m_gravProp.center, dt);
	if (err < 5.0f && HoldingGravGun(m_pi))
	{
		// Out of reach this pulls the prop closer, in reach it grabs it.
		m_cmd.buttons |= IN_ATTACK2;
		m_gravGrabbing = true;
	}
}

void Bot::ThrowProp(float dt)
{
	float now = g_globals->curtime;
	bool exists = RefreshProp(m_gravProp);
	if (!exists || !m_gravProp.held)
	{
		if (m_gravThrowing)
			++g_gravThrows;
		EndGravGun(false);
		return;
	}
	if (now > m_gravDeadline + 2.0f)
	{
		EndGravGun(true);
		return;
	}
	if (now > m_gravDeadline)
	{
		// Nobody to throw it at.  Let go so the bot can use its gun again.
		m_cmd.viewangles = m_gravAngles;
		m_cmd.buttons |= IN_ATTACK;
		return;
	}
	if (!m_target)
	{
		m_gravAimTarget = NULL;
		m_cmd.viewangles = m_gravAngles;
		return;
	}

	// Track how fast the target moves so the throw can lead it.
	float tick = g_globals->interval_per_tick;
	if (m_gravAimTarget != m_target || tick <= 0.0f)
	{
		m_gravAimTarget = m_target;
		m_gravAimVel.Init();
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
	float err = AimGravGun(point, 5.0f, m_gravYawOff, m_gravPitchOff);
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
}

// Returns true when the gravity gun is in charge of this frame's command.
bool Bot::ThinkGravGun(float dt)
{
	if (!g_globals || !IsAlive())
	{
		m_gravPhase = GRAV_NONE;
		return false;
	}
	bool enabled = g_cvGravGun && g_cvGravGun->GetBool();
	if (m_gravPhase == GRAV_NONE)
	{
		if (!enabled)
			return false;
		if (StartGravGun())
			return true;
		// Never fight on with the gravity gun in hand.
		float now = g_globals->curtime;
		if (m_gravSwitchTime > now + 5.0f)
			m_gravSwitchTime = now;
		if (now >= m_gravSwitchTime && HoldingGravGun(m_pi))
			PutGravGunAway();
		return false;
	}
	if (!enabled)
	{
		EndGravGun(false);
		return false;
	}
	if (m_gravPhase == GRAV_FETCH)
		FetchProp(dt);
	else
		ThrowProp(dt);
	return true;
}

} // namespace hrc
