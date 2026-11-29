// GXClientHulk.h: drawing-only stand-in for vehicle husks / wrecks (KINDOF_HULK templates) that the logic no
// longer creates as game objects (match rule clientHulks, rule word 2 bit 2). The logic fills one record per
// husk at the point its object creation list would have created it and calls gxClientHulk(); the drawing
// side does the rest with client random only, so it never changes the game. The record is read during the
// call only: pointers need not outlive it. Placement and motion fields mean what they mean for debris
// (GXClientDebris.h, the nugget's Disposition / Min/MaxForceMagnitude / spin rates ...).
#pragma once

#include "GameClient/GXClientDebris.h"

struct GXClientHulk
{
	GXClientDebris place;           // placement + motion as for a debris piece: model is null (draw the template),
	                                // tmpl = the husk template, color = the source's indicator color when the
	                                // template's draw module has OkToChangeModelColor (the drawing side checks)
	const char *particleSystem;     // the nugget's ParticleSystem attached to the husk, or null
	// from the husk template's own modules (0 / false when it has none):
	UnsignedInt lifeMinFrames, lifeMaxFrames;   // LifetimeUpdate MinLifetime / MaxLifetime; place.lifetimeFrames or
	                                            // place.min/maxFrames override them as for debris (caller's
	                                            // lifetime first, then the nugget's), and a script cap applies:
	Int hulkLifetimeCapFrames;      // TheGameLogic->getHulkMaxLifetimeOverride(): -1 = none, else the most it lives
	Bool hasLifetime;               // has a LifetimeUpdate (dies when it runs out)
	Real mass;                      // PhysicsBehavior
	Bool allowBouncing, killWhenRestingOnGround, hasPhysics;
	Bool hasSlowDeath;              // after dying: SlowDeathBehavior (first one)
	UnsignedInt sinkDelayFrames, sinkDelayVarianceFrames;
	Real sinkRate;                  // world units per frame (as parsed)
	UnsignedInt destructionDelayFrames, destructionDelayVarianceFrames;
	Real destructionAltitude;
	Bool aboveTerrainSource;        // the source was above the terrain: the husk may fall (setAllowToFall)
};

void gxClientHulk(const GXClientHulk &h);
