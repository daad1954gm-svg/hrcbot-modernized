// SpawnProtect.cpp - see SpawnProtect.h.
//
// The plugin tints a protected player with the colour in its sakp_player_*
// settings and restores plain white the moment the protection ends.  Reading
// that tint gives the exact end, however the server has set the plugin up.
#include "SpawnProtect.h"

#include <string.h>
#include <dt_send.h>
#include <icvar.h>
#include <iservernetworkable.h>
#include <server_class.h>
#include <tier1/convar.h>
#include <game/server/iplayerinfo.h>

#include "HrcEngine.h"
#include "plugin/hrcbot_cvars.h"

namespace hrc
{

static const int MAX_TRACKED = 256;
static const unsigned char RENDER_TRANSCOLOR = 1;
// The plugin applies its tint 0.1 seconds after the spawn.
static const float SPAWN_GRACE = 0.3f;

static bool s_protected[MAX_TRACKED];
static bool s_alive[MAX_TRACKED];
static float s_graceEnd[MAX_TRACKED];
static int s_count = 0;

static bool s_active = false; // Plugin present, enabled and readable.
static bool s_found = false;
static float s_nextRead = 0.0f;
static unsigned char s_tint[4];

static int s_colorOffset = -1;
static int s_modeOffset = -1;

static int FindOffset(SendTable *table, const char *name, int depth)
{
	if (!table || depth > 16)
		return -1;
	for (int i = 0; i < table->GetNumProps(); ++i)
	{
		SendProp *prop = table->GetProp(i);
		if (!prop)
			continue;
		if (prop->GetName() && strcmp(prop->GetName(), name) == 0)
			return prop->GetOffset();
		if (prop->GetDataTable())
		{
			int inner = FindOffset(prop->GetDataTable(), name, depth + 1);
			if (inner >= 0)
				return prop->GetOffset() + inner;
		}
	}
	return -1;
}

static bool ReadByteSetting(const char *name, unsigned char &out)
{
	ConVar *cv = g_cvar->FindVar(name);
	if (!cv)
		return false;
	int v = cv->GetInt();
	out = (unsigned char)(v < 0 ? 0 : (v > 255 ? 255 : v));
	return true;
}

static void ReadPluginSettings()
{
	s_active = false;
	s_found = false;
	if (!g_cvar)
		return;
	ConVar *on = g_cvar->FindVar("sakp_enabled");
	if (!on || !ReadByteSetting("sakp_player_color_red", s_tint[0]) ||
	    !ReadByteSetting("sakp_player_color_green", s_tint[1]) ||
	    !ReadByteSetting("sakp_player_color_blue", s_tint[2]) ||
	    !ReadByteSetting("sakp_player_alpha", s_tint[3]))
		return;
	s_found = true;
	// A plain white tint cannot be told apart from an unprotected player.
	bool plain = s_tint[0] == 255 && s_tint[1] == 255 && s_tint[2] == 255 &&
	             s_tint[3] == 255;
	s_active = on->GetBool() && !plain;
}

static bool HasTint(edict_t *edict)
{
	IServerNetworkable *net = edict->GetNetworkable();
	if (!net || !edict->GetUnknown())
		return false;
	if (s_colorOffset < 0 || s_modeOffset < 0)
	{
		ServerClass *cls = net->GetServerClass();
		if (!cls)
			return false;
		s_colorOffset = FindOffset(cls->m_pTable, "m_clrRender", 0);
		s_modeOffset = FindOffset(cls->m_pTable, "m_nRenderMode", 0);
		if (s_colorOffset < 0 || s_modeOffset < 0)
			return false;
	}
	const unsigned char *entity = reinterpret_cast<const unsigned char *>(
	    edict->GetUnknown()->GetBaseEntity());
	return entity && entity[s_modeOffset] == RENDER_TRANSCOLOR &&
	       memcmp(entity + s_colorOffset, s_tint, 4) == 0;
}

void UpdateSpawnProtection()
{
	s_count = 0;
	memset(s_protected, 0, sizeof(s_protected));
	if (!g_globals || !g_engine || !g_playerInfoManager)
		return;
	float now = g_globals->curtime;
	if (now >= s_nextRead || s_nextRead > now + 5.0f)
	{
		ReadPluginSettings();
		s_nextRead = now + 1.0f;
	}
	bool wanted = g_cvRespectSpawnProtection &&
	              g_cvRespectSpawnProtection->GetBool();
	for (int i = 1; i <= g_globals->maxClients && i < MAX_TRACKED; ++i)
	{
		edict_t *edict = g_engine->PEntityOfEntIndex(i);
		IPlayerInfo *pi = edict && !edict->IsFree()
		                      ? g_playerInfoManager->GetPlayerInfo(edict)
		                      : NULL;
		// The plugin only protects humans; bots stay fair game for each other.
		bool alive = pi && pi->IsConnected() && !pi->IsFakeClient() &&
		             !pi->IsDead() && !pi->IsObserver();
		if (alive && !s_alive[i])
			s_graceEnd[i] = now + SPAWN_GRACE;
		s_alive[i] = alive;
		if (!alive || !wanted || !s_active)
			continue;
		bool grace = now < s_graceEnd[i] && s_graceEnd[i] <= now + SPAWN_GRACE;
		if (grace || HasTint(edict))
		{
			s_protected[i] = true;
			++s_count;
		}
	}
}

bool IsSpawnProtected(edict_t *player)
{
	if (!player || !g_engine)
		return false;
	int i = g_engine->IndexOfEdict(player);
	return i > 0 && i < MAX_TRACKED && s_protected[i];
}

bool SpawnProtectionPluginFound() { return s_found; }
int SpawnProtectedCount() { return s_count; }

} // namespace hrc
