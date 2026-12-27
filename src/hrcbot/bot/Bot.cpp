// Bot.cpp - fake client control and the behaviour state machine.
#include "Bot.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <eiface.h>
#include <game/server/iplayerinfo.h>

#include "core/Button.h"
#include "core/HrcEngine.h"
#include "core/SpawnProtect.h"
#include "core/Tools.h"
#include "map/Poseidon.h"
#include "map/Navigation.h"
#include "plugin/hrcbot_cvars.h"

namespace hrc
{

static const float BOT_MAX_SPEED = 450.0f;
static const float BOT_EYE_HEIGHT = 64.0f;
static const float BOT_ATTACK_RANGE = 1800.0f;

// 0 is a perfect shot, 100 a beginner; up to 200 for a real pushover.
static float Handicap()
{
	float h = g_cvHandicap ? g_cvHandicap->GetFloat() : 0.0f;
	return h < 0.0f ? 0.0f : (h > 200.0f ? 200.0f : h);
}

// ---------------------------------------------------------------------------
// Visibility
// ---------------------------------------------------------------------------

bool BotCanSee::CanSeePlayer(edict_t *self, const Vector &eyePos,
                             edict_t *target, float maxRange)
{
	if (!target || target->IsFree())
		return false;
	IPlayerInfo *pi = g_playerInfoManager->GetPlayerInfo(target);
	if (!pi || pi->IsDead() || !pi->IsConnected())
		return false;

	Vector targetEye = pi->GetAbsOrigin();
	targetEye.z += BOT_EYE_HEIGHT * 0.85f;
	Vector delta = targetEye - eyePos;
	if (delta.Length() > maxRange)
		return false;
	return HasLineOfSight(eyePos, targetEye, self);
}

// ---------------------------------------------------------------------------
// Bot
// ---------------------------------------------------------------------------

Bot::Bot(edict_t *edict, const char *name, int team, Poseidon *nav)
	: m_edict(edict), m_pi(NULL), m_controller(NULL), m_nav(nav),
	  m_team(team), m_state(BOT_STATE_CONNECTING), m_commandNumber(0),
	  m_nextThink(0.0f), m_stateTimer(0.0f), m_retargetTimer(0.0f),
	  m_respawnTimer(0.0f), m_wanderTimer(0.0f),
	  m_wanderYaw(0.0f), m_stuckTimer(0.0f), m_stuckCount(0), m_target(NULL),
	  m_hasMoveGoal(false), m_warnedNoDrive(false), m_wasAlive(false),
	  m_driveWait(0.0f), m_bodyOrigin(0, 0, 0), m_hasBodyOrigin(false),
	  m_gravPhase(GRAV_NONE), m_gravSkipNext(0), m_gravOnly(false), m_gravAimTarget(NULL),
	  m_gravAngles(0, 0, 0), m_gravAimLast(0, 0, 0), m_gravAimVel(0, 0, 0),
	  m_gravMass(0.0f), m_gravYawOff(0.0f), m_gravPitchOff(0.0f),
	  m_gravNext(0.0f), m_gravReady(0.0f), m_gravDeadline(0.0f),
	  m_gravSwitchTime(0.0f), m_gravSwitchTry(0), m_gravGrabbing(false),
	  m_gravThrowing(false),
	  m_spawnWeaponTime(0.0f)
{
	snprintf(m_name, sizeof(m_name), "%s", name ? name : "Bot");
	m_aimPoint.Init();
	m_moveGoal.Init();
	m_lastStuckPos.Init();
	m_view = QAngle(0.0f, 0.0f, 0.0f);
	m_moveCheckNext = 0.0f;
	m_moveCheckPos.Init();
	m_strafeDir = 1.0f;
	m_strafeUntil = 0.0f;
	m_closingIn = false;
	m_backingOff = false;
	m_targetVisible = false;
	m_targetSeen = 0.0f;
	m_targetFound = 0.0f;
	m_errYaw = m_errPitch = 0.0f;
	m_errYawGoal = m_errPitchGoal = 0.0f;
	m_errNext = 0.0f;
	m_burstOn = true;
	m_burstNext = 0.0f;
	m_gravOldWeapon[0] = '\0';
	m_spawnWeapon[0] = '\0';
	for (int i = 0; i < GRAV_SKIPS; ++i)
		m_gravSkips[i] = NULL;
	m_gravProp.edict = NULL;
	m_gravProp.serial = 0;
	m_gravProp.center.Init();
	m_gravProp.mass = 0.0f;
	m_gravProp.held = false;
}

Bot::~Bot() {}

// Re-acquire the per-frame interfaces.  Both are owned by the engine and must
// not be cached across frames (the player entity is recreated on respawn).
bool Bot::RefreshInfo()
{
	if (!m_edict || m_edict->IsFree())
	{
		m_pi = NULL;
		m_controller = NULL;
		return false;
	}
	m_pi = g_playerInfoManager ? g_playerInfoManager->GetPlayerInfo(m_edict)
	                           : NULL;
	m_controller = g_botManager ? g_botManager->GetBotController(m_edict)
	                            : NULL;
	return m_pi != NULL;
}

bool Bot::IsAlive() const
{
	if (!m_pi)
		return false;
	return m_pi->IsConnected() && !m_pi->IsDead() &&
	       m_pi->GetHealth() > 0;
}

void Bot::RunCommand(const char *command)
{
	if (m_edict && command && *command)
		ClientCommandSafe(m_edict, "%s", command);
}

void Bot::RequestRespawn()
{
	ClientCommandSafe(m_edict, "jointeam %i", m_team);
	ClientCommandSafe(m_edict, "joingame");
}

Vector Bot::EyePosition() const
{
	if (!m_pi)
		return Vector(0, 0, 0);
	Vector v = m_pi->GetAbsOrigin();
	v.z += BOT_EYE_HEIGHT;
	return v;
}

Vector Bot::GetEyePosition() const
{
	return EyePosition();
}

void Bot::EmitCommand()
{
	// The user command pump must run every frame from the moment the fake
	// client exists, even before it has a player info / pawn.  The engine
	// processes queued console commands (such as "jointeam") and drives the
	// connection/spawn handshake from RunPlayerMove; without it a bot sits
	// forever at the origin with no team and no pawn.
	if (!m_controller)
		return;
	++m_commandNumber;
	m_cmd.command_number = m_commandNumber;
	m_cmd.tick_count = g_globals ? g_globals->tickcount : m_commandNumber;
	m_cmd.random_seed = m_commandNumber;
	m_view = m_cmd.viewangles;
	m_controller->RunPlayerMove(&m_cmd);
}

void Bot::AimAt(const Vector &point, float dt)
{
	if (!m_pi)
		return;
	Vector eye = EyePosition();
	Vector d = point - eye;
	float dist = d.Length();
	if (dist < 1.0f)
		return;

	QAngle target;
	target.y = RAD2DEG(atan2(d.y, d.x));
	target.x = -RAD2DEG(asin(d.z / dist));
	target.z = 0.0f;

	// Continue from last frame's view.  The player entity's own angles cannot be
	// used: the game keeps their pitch at zero.
	QAngle cur = m_view;
	// Handicap lowers the turn speed.  One command runs per server tick, so
	// turn a number of degrees per command.
	float step = 12.0f - Handicap() * 0.085f;
	if (step < 2.0f)
		step = 2.0f;

	// Ease into the final angle instead of stopping dead on it.
	float yawStep = fabs(WrapAngle(target.y - cur.y)) * 0.5f + 0.1f;
	float pitchStep = fabs(WrapAngle(target.x - cur.x)) * 0.5f + 0.1f;
	cur.y = WrapAngle(ApproachAngle(target.y, cur.y,
	                                yawStep < step ? yawStep : step));
	cur.x = ApproachAngle(target.x, cur.x, pitchStep < step ? pitchStep : step);
	cur.z = 0.0f;
	m_cmd.viewangles = cur;
}

// People do not hold their aim dead on a moving target.  The error drifts
// slowly from one value to the next, so the bot misses without shaking.
Vector Bot::ShakyAimPoint()
{
	float size = Handicap() * 0.07f; // Degrees to either side.
	if (size <= 0.0f || !g_globals)
		return m_aimPoint;
	float now = g_globals->curtime;
	if (now >= m_errNext || m_errNext > now + 5.0f)
	{
		HRandomStream rng((unsigned int)(now * 100.0f) + m_commandNumber * 6151u);
		m_errYawGoal = rng.RandomFloat(-size, size);
		m_errPitchGoal = rng.RandomFloat(-size, size) * 0.5f;
		m_errNext = now + rng.RandomFloat(0.4f, 1.1f);
	}
	m_errYaw += (m_errYawGoal - m_errYaw) * 0.06f;
	m_errPitch += (m_errPitchGoal - m_errPitch) * 0.06f;

	Vector eye = EyePosition();
	Vector d = m_aimPoint - eye;
	float dist = d.Length();
	if (dist < 1.0f)
		return m_aimPoint;
	QAngle ang(-RAD2DEG(asin(d.z / dist)) + m_errPitch,
	           RAD2DEG(atan2(d.y, d.x)) + m_errYaw, 0.0f);
	Vector forward;
	AngleVectorsHRC(ang, &forward);
	return eye + forward * dist;
}

bool Bot::TriggerReady()
{
	float h = Handicap();
	if (h <= 0.0f || !g_globals)
		return true;
	float now = g_globals->curtime;
	// Reaction time: 0.8 seconds at 100.
	if (now >= m_targetFound && now - m_targetFound < h * 0.008f)
		return false;
	if (now >= m_burstNext || m_burstNext > now + 5.0f)
	{
		HRandomStream rng((unsigned int)(now * 100.0f) + m_commandNumber * 4099u);
		m_burstOn = !m_burstOn;
		m_burstNext = now + (m_burstOn ? rng.RandomFloat(0.4f, 1.0f)
		                               : h * 0.01f * rng.RandomFloat(0.3f, 0.8f));
	}
	return m_burstOn;
}

float Bot::StrafeDir()
{
	float now = g_globals->curtime;
	if (now >= m_strafeUntil || m_strafeUntil > now + 5.0f)
	{
		HRandomStream rng((unsigned int)(now * 100.0f) + m_commandNumber * 7919u);
		m_strafeDir = rng.RandomChance(0.5f) ? 1.0f : -1.0f;
		m_strafeUntil = now + rng.RandomFloat(0.8f, 2.2f);
	}
	return m_strafeDir;
}

void Bot::MoveToward(const Vector &point, float dt)
{
	if (!m_pi)
		return;
	Vector origin = m_pi->GetAbsOrigin();
	QAngle ang = m_cmd.viewangles;
	Vector forward;
	AngleVectorsHRC(ang, &forward);

	Vector to(point.x - origin.x, point.y - origin.y, 0.0f);
	float dist = to.Length2D();
	if (dist < 16.0f)
	{
		m_cmd.forwardmove = 0.0f;
		m_cmd.sidemove = 0.0f;
		return;
	}
	to /= dist;
	float dotF = forward.x * to.x + forward.y * to.y;
	float dotR = forward.y * to.x - forward.x * to.y;

	m_cmd.forwardmove = BOT_MAX_SPEED * dotF;
	m_cmd.sidemove = BOT_MAX_SPEED * dotR;

	// Jump only when something is in the way.
	float now = g_globals ? g_globals->curtime : 0.0f;
	if (now >= m_moveCheckNext || m_moveCheckNext > now + 1.0f)
	{
		bool steady = now - m_moveCheckNext < 0.2f && m_moveCheckNext <= now;
		if (steady && (origin - m_moveCheckPos).Length2D() < 20.0f)
			m_cmd.buttons |= IN_JUMP;
		m_moveCheckPos = origin;
		m_moveCheckNext = now + 0.3f;
	}
}

void Bot::ChooseTarget()
{
	m_target = NULL;
	if (!m_pi)
		return;
	float bestDist = BOT_ATTACK_RANGE;
	Vector eye = EyePosition();
	int maxClients = g_globals ? g_globals->maxClients : 0;
	for (int i = 1; i <= maxClients; ++i)
	{
		edict_t *ent = g_engine->PEntityOfEntIndex(i);
		if (!ent || ent == m_edict || ent->IsFree())
			continue;
		IPlayerInfo *pi = g_playerInfoManager->GetPlayerInfo(ent);
		if (!pi)
			continue;
		// Deathmatch is a free-for-all: every other connected player is a
		// legal target, other bots included (so an all-bot server still
		// exercises combat and respawns).  On team-play servers skip
		// team-mates, whether human or bot.
		if (g_teamPlay && m_team >= 2 && pi->GetTeamIndex() == m_team)
			continue;
		if (pi->IsDead() || !pi->IsConnected())
			continue;
		if (IsSpawnProtected(ent))
			continue;
		Vector pe = pi->GetAbsOrigin();
		pe.z += BOT_EYE_HEIGHT * 0.85f;
		float d = (pe - eye).Length();
		if (d < bestDist && HasLineOfSight(eye, pe, m_edict))
		{
			bestDist = d;
			m_target = ent;
			m_aimPoint = pe;
			m_targetVisible = true;
			m_targetSeen = g_globals->curtime;
			m_targetFound = m_targetSeen;
		}
	}
}

void Bot::DetectPlayers()
{
	m_retargetTimer -= g_globals ? g_globals->frametime : 0.016f;
	if (m_target)
	{
		float now = g_globals ? g_globals->curtime : 0.0f;
		IPlayerInfo *pi = g_playerInfoManager->GetPlayerInfo(m_target);
		if (!pi || pi->IsDead() || !pi->IsConnected() ||
		    IsSpawnProtected(m_target))
		{
			m_target = NULL;
		}
		else if (BotCanSee::CanSeePlayer(m_edict, EyePosition(), m_target,
		                                 BOT_ATTACK_RANGE))
		{
			m_targetVisible = true;
			m_targetSeen = now;
			m_aimPoint = pi->GetAbsOrigin();
			m_aimPoint.z += BOT_EYE_HEIGHT * 0.85f;
		}
		else
		{
			// Remember a target that slips behind cover for a moment, or the
			// bot would switch between fighting and walking on every glimpse.
			m_targetVisible = false;
			if (now - m_targetSeen > 0.5f || m_targetSeen > now)
				m_target = NULL;
		}
	}
	if (!m_target && m_retargetTimer <= 0.0f)
	{
		ChooseTarget();
		m_retargetTimer = 0.25f;
	}
}

void Bot::StateConnecting()
{
	if (!m_pi)
		RefreshInfo();
	if (m_pi && m_pi->IsConnected())
	{
		m_state = BOT_STATE_SPAWNING;
		m_stateTimer = 0.0f;
		ClientCommandSafe(m_edict, "jointeam %i", m_team);
	}
}

void Bot::StateSpawning()
{
	m_stateTimer += g_globals ? g_globals->frametime : 0.0f;
	if (m_stateTimer > 0.5f)
		ClientCommandSafe(m_edict, "joingame");
	if (IsAlive())
	{
		// The starting weapon is handled by WatchSpawnWeapon().
		m_state = BOT_STATE_IDLE;
		m_stateTimer = 0.0f;
	}
	else if (m_stateTimer > 8.0f)
	{
		// Give up waiting and retry.
		m_stateTimer = 0.0f;
		ClientCommandSafe(m_edict, "jointeam %i", m_team);
	}
}

void Bot::StateDead()
{
	float dt = g_globals ? g_globals->frametime : 0.0f;
	m_respawnTimer -= dt;
	if (IsAlive())
	{
		m_state = BOT_STATE_IDLE;
		m_stateTimer = 0.0f;
		return;
	}
	// In HL2DM a dead player is in the death/observer camera and respawns once
	// they press attack ("click to respawn").  Drive that with IN_ATTACK every
	// frame; jointeam is only a fallback re-arm every few seconds.
	m_cmd.buttons |= IN_ATTACK;
	if (m_respawnTimer <= 0.0f)
	{
		ClientCommandSafe(m_edict, "jointeam %i", m_team);
		m_respawnTimer = 3.0f;
	}
}

void Bot::PrepareTrip()
{
	// Pick a navigation goal when no enemy is known.  The destination must be
	// a node reachable from the bot's start node on the navigation graph.  If
	// the spawn area is not covered by the graph (no start node within range),
	// fall back to an obstacle-sliding random wander so the bot still moves and
	// can stumble into contact.
	if (!m_pi)
	{
		m_state = BOT_STATE_IDLE;
		return;
	}
	Vector origin = m_pi->GetAbsOrigin();
	Vector goal;
	if (m_nav && m_nav->RandomGoal(origin, 400.0f, goal))
	{
		m_moveGoal = goal;
		m_hasMoveGoal = true;
		m_state = BOT_STATE_GOTO;
	}
	else
	{
		HRandomStream rng((unsigned int)(g_globals->curtime * 100.0f) +
		                  m_commandNumber);
		m_wanderYaw = rng.RandomFloat(-180.0f, 180.0f);
		m_wanderTimer = rng.RandomFloat(3.0f, 6.0f);
		m_hasMoveGoal = false;
		m_state = BOT_STATE_WANDER;
	}
}

void Bot::StateWander()
{
	float dt = g_globals ? g_globals->frametime : 0.016f;
	if (!m_pi)
	{
		m_state = BOT_STATE_IDLE;
		return;
	}
	m_wanderTimer -= dt;
	if (m_wanderTimer <= 0.0f)
	{
		m_cmd.forwardmove = 0.0f;
		m_cmd.sidemove = 0.0f;
		m_state = BOT_STATE_IDLE;
		return;
	}
	Vector origin = m_pi->GetAbsOrigin();
	float rad = m_wanderYaw * 3.14159265f / 180.0f;
	Vector ahead(origin.x + cosf(rad) * 120.0f,
	             origin.y + sinf(rad) * 120.0f, origin.z + 48.0f);
	AimAt(ahead, dt);
	MoveToward(ahead, dt);
}

void Bot::GoTo()
{
	float dt = g_globals ? g_globals->frametime : 0.016f;
	Vector origin = m_pi->GetAbsOrigin();
	Vector wp;
	if (m_nav && m_nav->NextWaypoint(m_route, origin, m_moveGoal, wp))
	{
		// Look down the route rather than at the next node, which is close
		// enough to swing the view wildly in passing.
		Vector look;
		if (m_nav->LookAhead(m_route, origin, 200.0f, look) &&
		    (look - origin).Length2D() > 64.0f)
			AimAt(Vector(look.x, look.y, look.z + BOT_EYE_HEIGHT), dt);
		MoveToward(wp, dt);

		// Stuck detection: if the bot barely translates over successive
		// windows it is caught on geometry.  Hop to clear a lip, and after a
		// few failed hops give up on this goal and wander to a new heading.
		m_stuckTimer -= dt;
		if (m_stuckTimer <= 0.0f)
		{
			if ((origin - m_lastStuckPos).Length2D() < 24.0f)
			{
				m_cmd.buttons |= IN_JUMP;
				++m_stuckCount;
				if (m_stuckCount >= 3)
				{
					m_stuckCount = 0;
					m_hasMoveGoal = false;
					m_route.Clear();
					HRandomStream rng((unsigned int)(g_globals->curtime * 100.0f)
					                  + m_commandNumber);
					m_wanderYaw = rng.RandomFloat(-180.0f, 180.0f);
					m_wanderTimer = rng.RandomFloat(3.0f, 5.0f);
					m_state = BOT_STATE_WANDER;
				}
			}
			else
			{
				m_stuckCount = 0;
			}
			m_lastStuckPos = origin;
			m_stuckTimer = 0.8f;
		}
	}
	else
	{
		m_cmd.forwardmove = 0.0f;
		m_cmd.sidemove = 0.0f;
		m_hasMoveGoal = false;
		m_route.Clear();
		m_state = BOT_STATE_IDLE;
	}
}

void Bot::Hunt()
{
	float dt = g_globals ? g_globals->frametime : 0.016f;
	if (m_target)
	{
		IPlayerInfo *pi = g_playerInfoManager->GetPlayerInfo(m_target);
		if (pi)
		{
			AimAt(ShakyAimPoint(), dt);
			// Close the distance but keep some room.
			Vector origin = m_pi->GetAbsOrigin();
			float d = (m_aimPoint - origin).Length();
			if (d > 350.0f)
				MoveToward(m_aimPoint, dt);
			else
			{
				m_cmd.forwardmove = 0.0f;
				m_cmd.sidemove = 0.0f;
			}
			m_state = BOT_STATE_ATTACK;
			return;
		}
	}
	m_route.Clear(); // The fight moved the bot; plan again from here.
	m_state = m_hasMoveGoal ? BOT_STATE_GOTO : BOT_STATE_PREPARE_TRIP;
}

void Bot::Attack()
{
	float dt = g_globals ? g_globals->frametime : 0.016f;
	if (!m_target)
	{
		m_cmd.buttons &= ~IN_ATTACK;
		m_state = BOT_STATE_HUNT;
		return;
	}
	IPlayerInfo *pi = g_playerInfoManager->GetPlayerInfo(m_target);
	if (!pi || pi->IsDead())
	{
		m_cmd.buttons &= ~IN_ATTACK;
		m_target = NULL;
		m_state = BOT_STATE_HUNT;
		return;
	}
	AimAt(ShakyAimPoint(), dt);

	// Keep closing on a distant target; once near enough, orbit/strafe instead
	// of standing still (which previously left long-range bots frozen and
	// never firing a hit).  Back-pedal if the target is point-blank.
	Vector myOrigin = m_pi->GetAbsOrigin();
	Vector flat = m_aimPoint - myOrigin;
	flat.z = 0.0f;
	float hd = flat.Length();
	// Separate start and stop distances, so that a bot on the edge does not
	// flip between the two on every frame.
	if (hd > 480.0f)
		m_closingIn = true;
	else if (hd < 380.0f)
		m_closingIn = false;
	if (hd < 150.0f)
		m_backingOff = true;
	else if (hd > 220.0f)
		m_backingOff = false;
	if (m_closingIn)
	{
		MoveToward(m_aimPoint, dt);
	}
	else
	{
		m_cmd.forwardmove = m_backingOff ? -BOT_MAX_SPEED * 0.6f : 0.0f;
		m_cmd.sidemove = BOT_MAX_SPEED * 0.55f * StrafeDir();
	}

	// Fire only when roughly facing the target; handicap lowers accuracy.
	QAngle cur = m_cmd.viewangles;
	Vector to = m_aimPoint - EyePosition();
	float distTo = to.Length();
	float yaw = RAD2DEG(atan2(to.y, to.x));
	float pitch = -RAD2DEG(asin(distTo > 1.0f ? to.z / distTo : 0.0f));
	float yawErr = fabs(WrapAngle(yaw - cur.y));
	float pitchErr = fabs(WrapAngle(pitch - cur.x));
	float tolerance = 8.0f + Handicap() * 0.1f;
	if (TriggerReady() && m_targetVisible && yawErr < tolerance && pitchErr < tolerance + 12.0f)
		m_cmd.buttons |= IN_ATTACK;
	else
		m_cmd.buttons &= ~IN_ATTACK;

	// Weapon selection.
	if (g_cvAutoWeaponSwitch && g_cvAutoWeaponSwitch->GetBool() &&
	    g_cvCrowbarManiacs && g_cvCrowbarManiacs->GetBool())
	{
		ClientCommandSafe(m_edict, "use weapon_crowbar");
	}
}

void Bot::StateIdle()
{
	m_stateTimer += g_globals ? g_globals->frametime : 0.0f;
	m_cmd.forwardmove = 0.0f;
	m_cmd.sidemove = 0.0f;
	if (m_target)
		m_state = BOT_STATE_HUNT;
	else if (m_stateTimer > 1.5f)
	{
		m_stateTimer = 0.0f;
		m_state = BOT_STATE_PREPARE_TRIP;
	}
}

void Bot::HandleEvents()
{
	if (!IsAlive())
	{
		if (m_state != BOT_STATE_DEAD)
		{
			m_state = BOT_STATE_DEAD;
			m_respawnTimer = 1.5f;
			m_target = NULL;
			m_hasMoveGoal = false;
			m_stuckCount = 0;
			m_route.Clear();
		}
	}
}

void Bot::Think()
{
	if (!m_edict || !EngineReady())
		return;
	RefreshInfo();
	float dt = g_globals ? g_globals->frametime : 0.016f;

	// Diagnostics: a connected fake client without a bot controller can never
	// be driven and will never spawn.  The controller is normally created a
	// frame or two after the player info appears, so only warn once it has been
	// missing for a couple of seconds (avoids a harmless startup race warning).
	if (m_pi && m_pi->IsConnected() && !m_controller)
	{
		m_driveWait += dt;
		if (m_driveWait > 2.5f && !m_warnedNoDrive)
		{
			m_warnedNoDrive = true;
			HRC_WARN("bot '%s' has no IBotController; cannot send user commands "
			         "(IBotManager interface missing?)", m_name);
		}
	}
	else
	{
		m_driveWait = 0.0f;
	}

	bool aliveNow = IsAlive();
	bool statusOn = g_cvStatusMsgs && g_cvStatusMsgs->GetBool();
	if (aliveNow && !m_wasAlive && statusOn)
	{
		HRC_MSG("bot '%s' is now in the game (pawn ready)", m_name);
	}
	else if (!aliveNow && m_wasAlive && statusOn)
	{
		// Edge-triggered so a death is logged exactly once even though the bot
		// spends several frames in the death/observer camera.
		HRC_MSG("bot '%s' died", m_name);
	}
	WatchSpawnWeapon(aliveNow && !m_wasAlive);
	if (aliveNow && !m_wasAlive)
	{
		m_view = QAngle(0.0f, m_pi->GetAbsAngles().y, 0.0f);
		m_route.Clear();
	}
	m_wasAlive = aliveNow;

	// Keep looking the same way unless this frame aims elsewhere; a blank
	// command would snap the view to north.
	m_cmd.Reset();
	m_cmd.viewangles = m_view;

	switch (m_state)
	{
	case BOT_STATE_CONNECTING: StateConnecting(); break;
	case BOT_STATE_SPAWNING:  StateSpawning();  break;
	case BOT_STATE_DEAD:       StateDead();      break;
	default:
		HandleEvents();
		DetectPlayers();
		if (ThinkGravGun(dt))
			break;
		// A known enemy overrides any navigation or wandering.
		if (m_target && (m_state == BOT_STATE_IDLE ||
		                 m_state == BOT_STATE_PREPARE_TRIP ||
		                 m_state == BOT_STATE_GOTO ||
		                 m_state == BOT_STATE_WANDER))
		{
			m_state = BOT_STATE_HUNT;
		}
		switch (m_state)
		{
		case BOT_STATE_IDLE:         StateIdle();    break;
		case BOT_STATE_PREPARE_TRIP: PrepareTrip();  break;
		case BOT_STATE_GOTO:         GoTo();         break;
		case BOT_STATE_WANDER:       StateWander();  break;
		case BOT_STATE_HUNT:         Hunt();         break;
		case BOT_STATE_ATTACK:       Attack();       break;
		default:                     StateIdle();    break;
		}
		FinishGravGun();
		break;
	}

	EmitCommand();
}

} // namespace hrc
