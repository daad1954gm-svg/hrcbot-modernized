// PropFinder.h
// Finds loose physics props that a gravity gun can pick up.
#ifndef HRCBOT_CORE_PROPFINDER_H_
#define HRCBOT_CORE_PROPFINDER_H_

#include <eiface.h>
#include <mathlib/vector.h>

namespace hrc
{

struct PropInfo
{
	edict_t *edict;
	int serial;
	Vector center;
	float mass;
	bool held; // Someone is carrying it.
};

// Picks a prop near eye, in plain view, that is worth throwing.  Props
// listed in skip are ignored (they could not be picked up).
bool FindThrowableProp(const Vector &eye, float maxDist,
                       edict_t *const *skip, int skipCount, PropInfo &out);

// Refreshes out.center / mass / held.  False once the prop is gone.
bool RefreshProp(PropInfo &prop);

} // namespace hrc

#endif // HRCBOT_CORE_PROPFINDER_H_
