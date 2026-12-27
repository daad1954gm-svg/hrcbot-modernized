// Bot.h
// Server side fake-client bot.  The original tree split behaviour across
// Bot.cpp, Bot_think.cpp, Bot_attack.cpp, Bot_hunt.cpp, Bot_idle.cpp,
// Bot_goTo.cpp, Bot_doTrip.cpp, Bot_prepareTrip.cpp, Bot_dead.cpp,
// Bot_detectPlayers.cpp and Bot_events.cpp.  The modern tree keeps the state
// machine and method names but consolidates them here.
#ifndef HRCBOT_BOT_BOT_H_
#define HRCBOT_BOT_BOT_H_

#include <eiface.h>
#include <mathlib/vector.h>
#include <game/server/iplayerinfo.h>
#include "core/PropFinder.h"
#include "map/Poseidon.h"

namespace hrc
{

class Poseidon;

enum BotState
{
	BOT_STATE_CONNECTING = 0,
	BOT_STATE_SPAWNING,
	BOT_STATE_IDLE,
	BOT_STATE_PREPARE_TRIP,
	BOT_STATE_GOTO,
	BOT_STATE_WANDER,
	BOT_STATE_HUNT,
	BOT_STATE_ATTACK,
	BOT_STATE_DEAD,
};

enum GravPhase
{
	GRAV_NONE = 0,
	GRAV_FETCH, // Walking to a prop and grabbing it.
	GRAV_HOLD,  // Carrying it and lining up the throw.
};

// Totals for hrcbot_info (Bot_gravgun.cpp).
extern int g_gravPickups;
extern int g_gravThrows;
extern int g_gravFails;

// Recovered interface names: IBot / IBotBaseInterface.
class IBot
{
public:
	virtual ~IBot() {}
	virtual void Think() = 0;
	virtual edict_t *GetEdict() const = 0;
	virtual bool IsAlive() const = 0;
	virtual const char *GetName() const = 0;
	virtual int GetTeam() const = 0;
};

// Small visibility helper recovered from the BotCanSee class.
class BotCanSee
{
public:
	static bool CanSeePlayer(edict_t *self, const Vector &eyePos,
	                         edict_t *target, float maxRange);
};

class Bot : public IBot
{
public:
	Bot(edict_t *edict, const char *name, int team, Poseidon *nav);
	virtual ~Bot();

	virtual void Think();
	virtual edict_t *GetEdict() const { return m_edict; }
	virtual bool IsAlive() const;
	bool IsGravGunOnly() const { return m_gravOnly; }
	virtual const char *GetName() const { return m_name; }
	virtual int GetTeam() const { return m_team; }

	IPlayerInfo *PlayerInfo() const { return m_pi; }
	BotState State() const { return m_state; }

	// Public eye/world position, used to seed ground analysis at a real spawn.
	Vector GetEyePosition() const;

	// Run a console command as the bot (hrcbot_do).
	void RunCommand(const char *command);

	// Force the bot to respawn / change team.
	void RequestRespawn();

	// Physics body tracking (core/PhysBody.cpp): returns the distance moved
	// since the previous call, or zero after a spawn.
	Vector StepBodyOrigin(const Vector &origin)
	{
		Vector step(0, 0, 0);
		if (m_hasBodyOrigin)
			step = origin - m_bodyOrigin;
		m_bodyOrigin = origin;
		m_hasBodyOrigin = true;
		return step;
	}
	void ForgetBodyOrigin() { m_hasBodyOrigin = false; }

private:
	// Behaviour steps (named after the original translation units).
	void StateConnecting();
	void StateSpawning();
	void StateDead();
	void StateIdle();
	void PrepareTrip();
	void GoTo();
	void StateWander();
	void Hunt();
	void Attack();
	void DetectPlayers();
	void HandleEvents();

	// Gravity gun (Bot_gravgun.cpp).
	bool ThinkGravGun(float dt);
	bool StartGravGun();
	void FetchProp(float dt);
	bool ThrowProp(float dt);
	void EndGravGun(bool failed);
	void PutGravGunAway();
	void WatchSpawnWeapon(bool justSpawned);
	void FinishGravGun(); // Adjusts the normal behaviour's command.
	float AimGravGun(const Vector &point, float step, float yawOff,
	                 float pitchOff);

	void ChooseTarget();
	void AimAt(const Vector &point, float dt);
	void MoveToward(const Vector &point, float dt);
	void EmitCommand();
	Vector ShakyAimPoint(); // The target, missed by a drifting error.
	bool TriggerReady();    // Reaction time and pauses between bursts.
	float StrafeDir(); // -1 or 1, changing at uneven intervals.
	Vector EyePosition() const;
	bool RefreshInfo();

	edict_t *m_edict;
	IPlayerInfo *m_pi;
	class IBotController *m_controller;
	Poseidon *m_nav;
	Route m_route;
	QAngle m_view; // Where the bot looked last frame.
	char m_name[64];
	int m_team;
	BotState m_state;

	CBotCmd m_cmd;
	int m_commandNumber;
	float m_nextThink;
	float m_stateTimer;
	float m_retargetTimer;
	float m_respawnTimer;
	float m_moveCheckNext;
	Vector m_moveCheckPos;
	float m_strafeDir;
	float m_strafeUntil;
	bool m_closingIn;
	bool m_backingOff;
	bool m_targetVisible;
	float m_targetSeen;
	float m_targetFound; // When the current target was first noticed.
	float m_errYaw, m_errPitch;         // Current aiming error, degrees.
	float m_errYawGoal, m_errPitchGoal; // Where it is drifting to.
	float m_errNext;
	bool m_burstOn;
	float m_burstNext;
	float m_wanderTimer;
	float m_wanderYaw;
	float m_stuckTimer;
	int m_stuckCount;
	Vector m_lastStuckPos;
	edict_t *m_target;
	Vector m_moveGoal;
	Vector m_aimPoint;
	bool m_hasMoveGoal;
	bool m_warnedNoDrive;
	bool m_wasAlive;
	float m_driveWait;
	Vector m_bodyOrigin;
	bool m_hasBodyOrigin;

	GravPhase m_gravPhase;
	PropInfo m_gravProp;
	enum { GRAV_SKIPS = 8 };
	edict_t *m_gravSkips[GRAV_SKIPS];
	int m_gravSkipNext;
	bool m_gravOnly; // The gravity gun is the only gun this bot has.
	edict_t *m_gravAimTarget;
	QAngle m_gravAngles;
	Vector m_gravAimLast;
	Vector m_gravAimVel;
	float m_gravMass; // Before pickup; the gun lowers it while carrying.
	float m_gravYawOff;
	float m_gravPitchOff;
	float m_gravNext;
	float m_gravReady;
	float m_gravDeadline;
	float m_gravSwitchTime;
	int m_gravSwitchTry;
	bool m_gravGrabbing;
	bool m_gravThrowing;
	char m_gravOldWeapon[64];
	char m_spawnWeapon[64]; // What the server handed out this life.
	float m_spawnWeaponTime; // Still settling until then; 0 once known.
};

} // namespace hrc

#endif // HRCBOT_BOT_BOT_H_
