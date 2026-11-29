// GxEffectRows.h: web port, phase 13 C (combat). Match rule effectRows (rule word 2 bit 10, GXRULE2_EFFECT_ROWS;
// Settings switch ninth word bit 17). Damage fields (poison, radiation, fire: templates made only of
// FireWeaponUpdate + LifetimeUpdate / DeletionUpdate + ActiveBody / InactiveBody + DestroyDie / FXListDie, created
// by plain ON_GROUND_ALIGNED object creation lists) and countermeasure flares (PhysicsBehavior +
// AIUpdateInterface + LifetimeUpdate) are kept as rows of one shared row type, not objects: no object ID,
// update-queue entries, physics or drawable. One pass a tick (gxEffectRowsPass, after the missile rows) fires the
// fields' weapons, flies the flares and ends rows whose lifetime is up.
//
// Fields fire their weapons from a hidden stand-in object of their template and player (modules asleep, drawable
// hidden, indestructible), moved to the row first, so the damage rules are the original ones. Splash damage
// reaches field rows (HazardousMaterialArmor: only HAZARD_CLEANUP hurts them), cleanup-hazard scans see them
// (CleanupHazardUpdate attacks the row's position; its splash cleans it). Death FX: the template's FXListDie on the
// stand-in.
//
// Flares get IDs in a range no object uses (gxEffectIsFlareKey); CountermeasuresBehavior keeps them in its list,
// and a missile diverted to one flies at the flare's position (object missiles: the position at diversion;
// missile rows: the flare's position every tick).
//
// Not exact (object IDs, update order, random draws, flare flight is ballistic): a match rule, the host / replay
// decide. Rows are not saved in save games.
#pragma once

#include "Lib/BaseType.h"
#include "Common/GameType.h"

class Object;
class Team;
class ThingTemplate;
class WeaponTemplate;
struct Coord3D;
enum DamageType CPP_11(: Int);
enum DeathType CPP_11(: Int);
enum ObjectID CPP_11(: Int);

Bool gxEffectRowsOn();		///< the match rule is on in the game being played

/// a field template that can be a row (cached per template)
Bool gxEffectFieldEligible(const ThingTemplate *tmpl);
/// create a field row (the object creation list has drawn the object path's random values and placement).
/// lifeMin / lifeMax: the list's lifetime override in frames (0, 0: the template's). False: make the object.
Bool gxEffectFieldSpawn(const ThingTemplate *tmpl, Team *owner, const Coord3D &pos, Real orientation,
	UnsignedInt lifeMin, UnsignedInt lifeMax, Real healthPercent, const Object *producer);

/// flares (CountermeasuresBehavior::launchVolley). Spawn returns the flare's ID (INVALID_ID: make the object).
Bool gxEffectFlareEligible(const ThingTemplate *tmpl);
ObjectID gxEffectFlareSpawn(const ThingTemplate *tmpl, Team *owner, const Coord3D &pos, Real orientation,
	const Coord3D &velocity);
inline Bool gxEffectIsFlareKey(ObjectID id) { return ((Int)id & 0x40000000) != 0 && (Int)id > 0; }
Bool gxEffectFlareFind(ObjectID id, Coord3D *pos);	///< false: the flare is gone

void gxEffectRowsPass();	///< one tick of every row (GameLogic::update)
void gxEffectRowsReset();	///< end / start of a game

/// splash damage reaches field rows (WeaponTemplate::dealDamageInternal, after the objects)
void gxEffectRowsSplash(const WeaponTemplate *wt, const Object *source, const Coord3D *pos, Real radius,
	Real primaryRadiusSqr, Real primaryDamage, Real secondaryDamage, Int affects, DamageType type,
	DeathType death, ObjectID sourceID);

/// CleanupHazardUpdate: the closest CLEANUP_HAZARD field row within range of center (2D); its key and position
Bool gxEffectClosestHazard(const Coord3D &center, Real range, UnsignedInt *key, Coord3D *pos, Real *distSqr);
Bool gxEffectFieldFind(UnsignedInt key, Coord3D *pos);	///< false: the field row is gone

/// a stand-in object of a field template (scans and FX skip it)
Bool gxEffectRowIsProxy(const Object *obj);
