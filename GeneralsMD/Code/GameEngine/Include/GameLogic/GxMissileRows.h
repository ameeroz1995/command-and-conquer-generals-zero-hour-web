// GxMissileRows.h: web port, phase 13 C (combat). Match rule missileRows (rule word 2 bit 9, GXRULE2_MISSILE_ROWS;
// Settings switch ninth word bit 13). Missiles of plain MissileAIUpdate templates are flown as rows, not
// objects: no object ID, no update-queue entry, no physics module, no drawable. One pass a tick
// (gxMissileRowsPass, after the update queue) steps every row: missile states (launch, ignition, no-turn,
// attack, kill), thrust steering toward the goal, gravity, fuel, decoys, collision with objects and the
// ground, detonation. Point-defense lasers, splash damage and missile jamming also look at the rows.
//
// Detonation and death effects need an Object as their source (weapon damage rules, FX, OCLs), so each
// (missile template, player) keeps one hidden, indestructible proxy object of that template; it is moved to
// the row and used as the source, so the damage rules are the original ones.
//
// Not exact (object IDs, order of detonations, random draws, simplified collision): a match rule, the
// host / replay decide. Rows are not saved in save games.
#pragma once

#include "Lib/BaseType.h"
#include "Common/GameType.h"

class Object;
class Weapon;
class WeaponTemplate;
class ThingTemplate;
class ParticleSystemTemplate;
struct Coord3D;
enum WeaponSlotType CPP_11(: Int);
enum DamageType CPP_11(: Int);
enum DeathType CPP_11(: Int);	// (no Damage.h here: Weapon.cpp defines its name tables before including it)

Bool gxMissileRowsOn();	///< the match rule is on in the game being played

/// Launch a missile as a row instead of creating projectileTmpl. False: not eligible (create the object).
Bool gxMissileRowLaunch(const WeaponTemplate *detWeap, const ThingTemplate *projectileTmpl, const Object *launcher,
	const Object *victim, const Coord3D *victimPos, WeaponSlotType wslot, Int barrel,
	const ParticleSystemTemplate *exhaust);

void gxMissileRowsPass();	///< one tick of every row (GameLogic::update, after the update queue)
void gxMissileRowsReset();	///< end / start of a game

/// Point-defense scan: the rows a PDL at me would consider, closest first in each class. Calls back per row
/// with (row key, position, is-primary). Kind and relationship filters are the caller's (see below).
Int gxMissileRowsCount();
Bool gxMissileRowGet(Int i, UnsignedInt *key, Coord3D *pos, const ThingTemplate **tmpl, Int *playerIndex, Coord3D *vel);
Bool gxMissileRowFind(UnsignedInt key, Coord3D *pos, Coord3D *vel);	///< false: the row is gone
Bool gxMissileRowIsEnemyOf(Int i, const Object *me);					///< me->getRelationship(row) == ENEMIES

/// Damage a row directly (point-defense laser). Armor, subdual (jamming) and death as for the object.
void gxMissileRowDamage(UnsignedInt key, Real amount, DamageType type, DeathType death, ObjectID sourceID);

/// Splash damage reaches rows too (WeaponTemplate::dealDamageInternal, after the objects).
void gxMissileRowsSplash(const WeaponTemplate *wt, const Object *source, const Coord3D *pos, Real radius,
	Real primaryRadiusSqr, Real primaryDamage, Real secondaryDamage, Int affects, DamageType type,
	DeathType death, ObjectID sourceID);

/// MissileAIUpdate of a proxy: is this object a proxy, and the countermeasure call forwarded to the row
/// being launched.
Bool gxMissileRowIsProxy(const Object *obj);
void gxMissileRowForwardDecoy(UnsignedInt frames);
