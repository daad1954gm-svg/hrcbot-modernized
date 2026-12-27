// SpawnProtect.h
// Tells which human players the "Spawn & Kill Protection" SourceMod plugin is
// protecting, so the bots can leave them alone until it ends.
#ifndef HRCBOT_CORE_SPAWNPROTECT_H_
#define HRCBOT_CORE_SPAWNPROTECT_H_

#include <eiface.h>

namespace hrc
{

// Call once per frame, before the bots think.
void UpdateSpawnProtection();
bool IsSpawnProtected(edict_t *player);

// For hrcbot_info.
bool SpawnProtectionPluginFound();
int SpawnProtectedCount();

} // namespace hrc

#endif // HRCBOT_CORE_SPAWNPROTECT_H_
