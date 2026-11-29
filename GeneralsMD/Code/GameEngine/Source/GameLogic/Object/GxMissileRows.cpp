// GxMissileRows.cpp: see GameLogic/GxMissileRows.h. Match rule missileRows (rule word 2 bit 9).
// The steps follow MissileAIUpdate (states, lock, dive, fuel, decoys, jamming), Locomotor's THRUST move
// (moveTowardsPositionThrust, calcDirectionToApplyThrust) and PhysicsBehavior's airborne step (gravity, no
// friction: missiles use the default aerodynamic friction 0), on plain data.

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/GxMatchRules.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/RandomValue.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "Common/Team.h"
#include "GameClient/Drawable.h"
#include "GameClient/FXList.h"
#include "GameClient/GXRowDraw.h"
#include "GameClient/ParticleSys.h"
#include "GameLogic/AIPathfind.h"
#include "GameLogic/ArmorSet.h"
#include "GameLogic/Armor.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/GxMissileRows.h"
#include "GameLogic/GxEffectRows.h"
#include "GameLogic/Locomotor.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Module/InstantDeathBehavior.h"
#include "GameLogic/Module/MissileAIUpdate.h"
#include "GameLogic/Module/PhysicsUpdate.h"
#include "GameLogic/Object.h"
#include "GameLogic/PartitionManager.h"
#include "GameLogic/TerrainLogic.h"
#include "GameLogic/Weapon.h"
#include "GameLogic/WeaponSet.h"

#include <cstdint>
#include <deque>
#include <unordered_map>
#include <unordered_set>

// Drawing (rendering chat, GXRowDraw.cpp) and the default model name (W3DModelDraw.cpp); weak, so logic-only
// builds link without them (rows are then not drawn).
void gxRowSpawn(const GXRowSpawn &s) __attribute__((weak));
// perf/webgpu (rendering): spawn from the template's W3DModelDraw (default model, its particle bones, the JAMMED
// state's bone FX); FALSE if the template has no model draw. Declared here, not in GXRowDraw.h, so that header
// stays identical to perf/webgpu's.
Bool gxRowSpawnTemplate(UnsignedInt key, const ThingTemplate *tmpl, UnsignedInt color, const Matrix3D &xf, const char *exhaust) __attribute__((weak));
void gxRowMove(UnsignedInt key, const Matrix3D &xf) __attribute__((weak));
void gxRowFlags(UnsignedInt key, UnsignedInt flags) __attribute__((weak));
void gxRowEnd(UnsignedInt key) __attribute__((weak));
const char *gxDefaultModelName(const ThingTemplate *tmpl) __attribute__((weak));

namespace {

const Real BIGNUM = 99999.0f;
const Real APPROACH_HEIGHT = 10.0f;

// what a missile template needs to fly as a row (read once per template)
struct TmplInfo
{
	Bool ok;
	const MissileAIUpdateModuleData *md;
	const ArmorTemplate *armor;
	Real radius;          // bounding sphere radius
	Real maxHealth;
	Real maxSpeed, minSpeed, accel, turnRate, thrustAngle, prefHeight, prefDamping;
	const char *model;
};

enum State { PRELAUNCH, LAUNCH, IGNITION, ATTACK_NOTURN, ATTACK, KILL };

struct Row
{
	UnsignedInt key;
	const ThingTemplate *tmpl;
	const TmplInfo *ti;
	const WeaponTemplate *detWeap;
	const Team *team;
	Int playerIndex;
	ObjectID launcherID, victimID;
	Coord3D pos, vel, goalPos, originalTargetPos, prevPos;
	Vector3 dir;           // forward (transform X)
	Real maxSpeed, maxAccel, noTurnDistLeft, health, subdual;
	UnsignedInt stateFrame, fuelEnd, decoyFrame;
	WeaponBonusConditionFlags bonusFlags;
	State state;
	Bool tracking, armed, jammed, noDamage, preciseZ, alive;
};

std::deque<Row> s_rows;	// deque: a detonation may launch rows while a row is being stepped (references stay valid)
UnsignedInt s_nextKey = 1;
Int s_launching = -1;	// row being launched (countermeasure call forwarded from its proxy)
std::unordered_map<const ThingTemplate *, TmplInfo> s_tmpl;
std::unordered_map<unsigned long long, ObjectID> s_proxies;	// (template, player) -> proxy object
std::unordered_set<ObjectID> s_proxyIds;

inline Bool nearlyZero(Real a) { return fabs(a) < 0.001f; }

// Locomotor.cpp's tryToRotateVector3D
Real rotateToward(Real maxAngle, const Vector3 &inCur, const Vector3 &inGoal, Vector3 &out)
{
	if (nearlyZero(maxAngle))
	{
		out = inCur;
		return 0.0f;
	}
	Vector3 cur = inCur;
	cur.Normalize();
	Vector3 goal = inGoal;
	goal.Normalize();
	Real angle = (Real)ACos(clamp(-1.0f, Vector3::Dot_Product(cur, goal), 1.0f));
	if (fabs(angle) <= maxAngle)
	{
		out = goal;
		return angle;
	}
	Vector3 axis;
	Vector3::Normalized_Cross_Product(cur, goal, &axis);
	Matrix3D rot(axis, maxAngle);
	out = rot.Rotate_Vector(cur);
	return maxAngle;
}

// Locomotor.cpp's calcDirectionToApplyThrust
Vector3 thrustDirection(const Row &r, const Coord3D &goal, Real maxAccel)
{
	Vector3 toGoal(goal.x - r.pos.x, goal.y - r.pos.y, goal.z - r.pos.z);
	if (nearlyZero(toGoal.Length2()))
		return r.dir;
	Vector3 v(r.vel.x, r.vel.y, r.vel.z + TheGlobalData->m_gravity);
	Real dist = sqrtf(toGoal.Length2());
	Real vMag2 = v.Length2(), vMag = sqrtf(vMag2);
	Real denom = vMag2 - sqr(maxAccel);
	if (!nearlyZero(denom))
	{
		Real t = (dist * (vMag + maxAccel)) / denom;
		Real t2 = (dist * (vMag - maxAccel)) / denom;
		if (t >= 0 || t2 >= 0)
		{
			if (t < 0 || (t2 >= 0 && t2 < t))
				t = t2;
			if (!nearlyZero(t))
			{
				Vector3 g(toGoal.X / t - v.X, toGoal.Y / t - v.Y, toGoal.Z / t - v.Z);
				g.Normalize();
				return g;
			}
		}
	}
	toGoal.Normalize();
	return toGoal;
}

// stage 1 (no object needed): only the plain missile module set flies as a row; anything else (streams,
// death weapons, special powers, neutron missiles, garrison clearing, shells) stays an object
TmplInfo &tmplModules(const ThingTemplate *t)
{
	auto it = s_tmpl.find(t);
	if (it != s_tmpl.end())
		return it->second;
	TmplInfo ti = {};
	const ModuleInfo &mi = t->getBehaviorModuleInfo();
	Bool missile = false, other = false;
	for (Int i = 0; i < mi.getCount(); ++i)
	{
		const AsciiString n = mi.getNthName(i);
		if (n == "MissileAIUpdate")
		{
			missile = true;
			ti.md = (const MissileAIUpdateModuleData *)mi.getNthData(i);
		}
		else if (n != "PhysicsBehavior" && n != "ActiveBody" && n != "InstantDeathBehavior" && n != "WeaponBonusUpgrade")
			other = true;
	}
	ti.ok = missile && !other && ti.md && !ti.md->m_detonateCallsKill && ti.md->m_garrisonHitKillCount == 0;
	ti.model = nullptr;
	ti.maxHealth = -1.0f;	// stage 2 not done
	return s_tmpl[t] = ti;
}

// stage 2: values read from the first proxy of the template
void tmplFill(TmplInfo &ti, const ThingTemplate *t, Object *proxy)
{
	if (ti.maxHealth >= 0.0f || !ti.ok)
		return;
	if (!proxy || !proxy->getAI() || !proxy->getAI()->getCurLocomotor() || !proxy->getBodyModule())
	{
		ti.ok = false;
		return;
	}
	const Locomotor *loco = proxy->getAI()->getCurLocomotor();
	ti.maxSpeed = loco->gxTmplMaxSpeed();
	ti.minSpeed = loco->getMinSpeed();
	ti.accel = loco->gxTmplAcceleration();
	ti.turnRate = loco->gxTmplTurnRate();
	ti.thrustAngle = loco->gxTmplMaxThrustAngle();
	ti.prefHeight = loco->gxTmplPreferredHeight();
	ti.prefDamping = loco->gxTmplPreferredHeightDamping();
	ti.maxHealth = proxy->getBodyModule()->getMaxHealth();
	ti.radius = t->getTemplateGeometryInfo().getBoundingSphereRadius();
	const ArmorTemplateSet *as = t->findArmorTemplateSet(ArmorSetFlags());
	ti.armor = as ? as->getArmorTemplate() : nullptr;
	ti.model = gxDefaultModelName ? gxDefaultModelName(t) : nullptr;
}

// the hidden stand-in object of this template for this player (detonation source, death FX, decoys)
Object *proxyFor(const ThingTemplate *t, Player *p)
{
	const unsigned long long k = ((unsigned long long)(uintptr_t)t << 8) ^ (unsigned long long)p->getPlayerIndex();
	auto it = s_proxies.find(k);
	if (it != s_proxies.end())
	{
		if (Object *o = TheGameLogic->findObjectByID(it->second))
			return o;
	}
	Object *o = TheThingFactory->newObject(t, p->getDefaultTeam());
	if (!o)
		return nullptr;
	if (MissileAIUpdate *ai = (MissileAIUpdate *)o->getAI())
		ai->gxMakeProxy();
	o->setStatus(MAKE_OBJECT_STATUS_MASK3(OBJECT_STATUS_MASKED, OBJECT_STATUS_UNSELECTABLE, OBJECT_STATUS_NO_COLLISIONS));
	if (o->getBodyModule())
		o->getBodyModule()->setIndestructible(true);
	if (o->getDrawable())
		o->getDrawable()->setDrawableHidden(true);
	s_proxies[k] = o->getID();
	s_proxyIds.insert(o->getID());
	return o;
}

Matrix3D rowXf(const Row &r)
{
	Matrix3D xf;
	xf.buildTransformMatrix(Vector3(r.pos.x, r.pos.y, r.pos.z), r.dir);
	return xf;
}

// put the proxy where the row is, as the row's launcher's missile
Object *placeProxy(const Row &r)
{
	Player *p = ThePlayerList->getNthPlayer(r.playerIndex);
	Object *o = p ? proxyFor(r.tmpl, p) : nullptr;
	if (!o)
		return nullptr;
	Matrix3D xf = rowXf(r);
	o->setTransformMatrix(&xf);
	o->setProducer(TheGameLogic->findObjectByID(r.launcherID));
	if (MissileAIUpdate *ai = (MissileAIUpdate *)o->getAI())
		ai->gxSetProxyLaunch(r.launcherID, r.victimID);
	return o;
}

void endRow(Row &r)
{
	if (!r.alive)
		return;
	r.alive = false;
	if (gxRowEnd)
		gxRowEnd(GXROW_LANE_PROJECTILE | r.key);
}

void deathFX(Row &r, DeathType death, ObjectID sourceID)
{
	Object *o = placeProxy(r);
	if (!o)
		return;
	DamageInfo di;
	di.in.m_damageType = DAMAGE_UNRESISTABLE;
	di.in.m_deathType = death;
	di.in.m_sourceID = sourceID;
	static const NameKeyType key = NAMEKEY("InstantDeathBehavior");
	for (BehaviorModule **m = o->getBehaviorModules(); *m; ++m)
		if ((*m)->getModuleNameKey() == key)
			((InstantDeathBehavior *)*m)->gxRowDeath(&di);
}

void detonate(Row &r)
{
	endRow(r);	// first: its own blast must not reach it (the object path skips the source)
	Object *o = placeProxy(r);
	if (o)
	{
		TheWeaponStore->handleProjectileDetonation(r.detWeap, o, &r.pos, r.bonusFlags, !r.noDamage);
		if (r.detWeap->getDieOnDetonate())
			deathFX(r, DEATH_DETONATED, INVALID_ID);
	}
}

void jam(Row &r)
{
	if (r.jammed)
		return;
	r.jammed = true;
	Object *goal = r.tracking ? TheGameLogic->findObjectByID(r.victimID) : nullptr;
	Coord3D t = goal ? *goal->getPosition() : r.goalPos;
	Real scatter = r.ti->md->m_distanceScatterWhenJammed;
	t.x += GameLogicRandomValue(-scatter, scatter);
	t.y += GameLogicRandomValue(-scatter, scatter);
	t.z = TheTerrainLogic->getLayerHeight(t.x, t.y, TheTerrainLogic->getHighestLayerForDestination(&t));
	r.goalPos = t;
	r.originalTargetPos = t;
	r.tracking = false;
	r.victimID = INVALID_ID;
	if (gxRowFlags)
		gxRowFlags(GXROW_LANE_PROJECTILE | r.key, GXROW_JAMMED);
}

void damageRow(Row &r, Real amount, DamageType type, DeathType death, ObjectID sourceID)
{
	if (!r.alive)
		return;
	if (r.ti->armor)
		amount = r.ti->armor->adjustDamage(type, amount);
	if (amount <= 0.0f)
		return;
	if (IsSubdualDamage(type))
	{
		if (type == DAMAGE_SUBDUAL_MISSILE)
		{
			r.subdual += amount;
			if (r.subdual >= r.ti->maxHealth)
				jam(r);
		}
		return;
	}
	if (IsHealthDamagingDamage(type))
	{
		r.health -= amount;
		if (r.health <= 0.0f)
		{
			deathFX(r, death, sourceID);
			endRow(r);
		}
	}
}

// does the row hit an object this tick (PhysicsBehavior collision -> MissileAIUpdate::projectileHandleCollision)
Bool hitObject(Row &r)
{
	SimpleObjectIterator *it = ThePartitionManager->iterateObjectsInRange(&r.pos, r.ti->radius, FROM_BOUNDINGSPHERE_3D, nullptr, ITER_SORTED_NEAR_TO_FAR);
	MemoryPoolObjectHolder hold(it);
	Object *launcher = nullptr;
	Bool launcherLooked = false;
	const GeometryInfo &geom = r.tmpl->getTemplateGeometryInfo();
	for (Object *o = it->first(); o; o = it->next())
	{
		if (o->getID() == r.launcherID || o->testStatus(OBJECT_STATUS_NO_COLLISIONS) || o->isKindOf(KINDOF_PROJECTILE))
			continue;
		if (!ThePartitionManager->geomCollidesWithGeom(&r.pos, geom, 0.0f, o->getPosition(), o->getGeometryInfo(), o->getOrientation()))
			continue;
		if (!launcherLooked)
		{
			launcher = TheGameLogic->findObjectByID(r.launcherID);
			launcherLooked = true;
		}
		Object *proxy = placeProxy(r);
		if (proxy && r.detWeap->shouldProjectileCollideWith(launcher, proxy, o, r.victimID))
			return true;
	}
	return false;
}

void stepRow(Row &r, UnsignedInt now)
{
	const MissileAIUpdateModuleData *md = r.ti->md;

	// kernel part (MissileAIUpdate::gxMissileKernel): no-turn distance, decoy
	if (r.noTurnDistLeft > 0.0f && r.state >= IGNITION)
	{
		r.noTurnDistLeft -= sqrtf(sqr(r.pos.x - r.prevPos.x) + sqr(r.pos.y - r.prevPos.y) + sqr(r.pos.z - r.prevPos.z));
		r.prevPos = r.pos;
	}
	if (r.decoyFrame && r.decoyFrame <= now)
	{
		r.decoyFrame = 0;
		r.noDamage = true;
		Object *victim = TheGameLogic->findObjectByID(r.victimID);
		Object *proxy = victim ? placeProxy(r) : nullptr;
		if (proxy)
		{
			ObjectID flare = proxy->calculateCountermeasureToDivertTo(*victim);
			Coord3D flarePos;
			if (flare != INVALID_ID && gxEffectFlareFind(flare, &flarePos))
			{	// effectRows: a flare row, followed by position every tick (below)
				r.goalPos = flarePos;
				r.originalTargetPos = flarePos;
				r.tracking = true;
				r.victimID = flare;
			}
			else if (Object *f = flare != INVALID_ID ? TheGameLogic->findObjectByID(flare) : nullptr)
			{
				r.goalPos = *f->getPosition();
				r.originalTargetPos = r.goalPos;
				r.tracking = true;
				r.victimID = flare;
			}
		}
	}
	if (r.pos.z < 0)
	{
		endRow(r);
		return;
	}

	Object *goalObj = r.tracking ? TheGameLogic->findObjectByID(r.victimID) : nullptr;
	if (goalObj)
		r.goalPos = *goalObj->getPosition();
	else if (r.tracking && gxEffectIsFlareKey(r.victimID) && gxEffectFlareFind(r.victimID, &r.goalPos))
		;	// effectRows: chasing a flare row
	else if (r.tracking && r.state >= ATTACK_NOTURN)
	{
		endRow(r);	// airborneTargetGone: kill self, no detonation
		return;
	}

	// states: accel / turn limits as MissileAIUpdate sets them on the locomotor
	Real accel = 0.0f, turn = 0.0f;
	Bool braking = false;
	switch (r.state)
	{
	case PRELAUNCH:
		break;
	case LAUNCH:
		if (now - r.stateFrame < md->m_ignitionDelay)
			break;
		r.state = IGNITION;
		r.stateFrame = now;
		FALLTHROUGH;
	case IGNITION:
	{
		accel = r.maxAccel;
		Matrix3D xf = rowXf(r);
		FXList::doFXPos(md->m_ignitionFX, &r.pos, &xf, 0, nullptr, 0.0f);
		r.armed = true;
		r.fuelEnd = md->m_fuelLifetime ? (now + md->m_fuelLifetime) : 0x7fffffff;
		r.state = ATTACK_NOTURN;
		r.stateFrame = now;
		break;
	}
	case ATTACK_NOTURN:
	case ATTACK:
	{
		const Bool turnOK = r.state == ATTACK;
		if (now >= r.fuelEnd)
		{
			if (md->m_detonateOnNoFuel)
			{
				detonate(r);
				return;
			}
		}
		else
		{
			accel = r.maxAccel;
			turn = turnOK ? r.ti->turnRate : 0.0f;
		}
		if (md->m_lockDistance > 0)
		{
			Real lock = md->m_lockDistance;
			if (!r.tracking)
				lock *= 0.5f;
			const Real d2 = sqr(r.goalPos.x - r.pos.x) + sqr(r.goalPos.y - r.pos.y);
			if (d2 < sqr(lock))
			{
				if (!r.tracking)
					r.goalPos = r.originalTargetPos;
				r.state = KILL;
				r.stateFrame = now;
				break;
			}
		}
		if (r.ti->prefHeight > 0)
		{
			const Real d2 = sqr(r.goalPos.x - r.pos.x) + sqr(r.goalPos.y - r.pos.y);
			if (d2 < sqr(md->m_diveDistance))
				r.preciseZ = true;
		}
		if (r.noTurnDistLeft <= 0.0f && r.state == ATTACK_NOTURN)
		{
			r.state = ATTACK;
			r.stateFrame = now;
		}
		break;
	}
	case KILL:
		break;
	}
	if (r.state == KILL)
	{
		if (now >= r.fuelEnd)
		{
			if (md->m_detonateOnNoFuel)
				detonate(r);
			else
				endRow(r);
			return;
		}
		accel = r.maxAccel;
		turn = r.ti->turnRate;
		braking = true;
		// close enough: snap onto the target and go off (MissileAIUpdate::doKillState when the move is done)
		const Real reach = r.maxSpeed;
		Real d2;
		if (goalObj)
		{
			Real d = sqrtf(sqr(r.goalPos.x - r.pos.x) + sqr(r.goalPos.y - r.pos.y) + sqr(r.goalPos.z - r.pos.z))
				- goalObj->getGeometryInfo().getBoundingSphereRadius();
			d2 = d > 0 ? d * d : 0;
		}
		else
			d2 = sqr(r.goalPos.x - r.pos.x) + sqr(r.goalPos.y - r.pos.y) + sqr(r.goalPos.z - r.pos.z);
		if (d2 < reach * reach)
		{
			if (goalObj)
				r.pos = *goalObj->getPosition();
			else
				r.pos = r.goalPos;
			detonate(r);
			return;
		}
	}

	// Locomotor::moveTowardsPositionThrust
	if (accel > 0.0f || turn > 0.0f || r.state >= IGNITION)
	{
		Coord3D goal = r.goalPos;
		if (r.ti->prefHeight != 0.0f && !r.preciseZ)
		{
			Real want = r.ti->prefHeight + TheTerrainLogic->getGroundHeight(r.pos.x, r.pos.y);
			goal.z = r.pos.z + (want - r.pos.z) * r.ti->prefDamping;
		}
		const Real desired = clamp(r.ti->minSpeed, r.maxSpeed, r.maxSpeed);
		const Real fwdSpeed = r.vel.x * r.dir.X + r.vel.y * r.dir.Y + r.vel.z * r.dir.Z;
		const Real fwdDelta = desired - fwdSpeed;
		Vector3 want = thrustDirection(r, goal, accel);
		Vector3 thrust;
		const Real thrustAngle = rotateToward(turn > 0 ? r.ti->thrustAngle : 0.0f, r.dir, want, thrust);
		Vector3 v(r.vel.x, r.vel.y, r.vel.z);
		if (!nearlyZero(sqrtf(v.Length2())))
		{
			Bool adjust = true;
			Real t = turn;
			if (braking)
			{
				v.Set(r.goalPos.x - r.pos.x, r.goalPos.y - r.pos.y, r.goalPos.z - r.pos.z);
				adjust = !nearlyZero(v.Length2());
				t = 3 * turn;
			}
			if (adjust)
			{
				Vector3 nd;
				if (rotateToward(t, r.dir, v, nd) != 0.0f)
					r.dir = nd;
			}
		}
		if (fwdDelta != 0.0f || thrustAngle != 0.0f)
		{
			const Real damping = clamp(0.0f, accel / (r.maxSpeed > 0 ? r.maxSpeed : 0.01f), 1.0f);
			r.vel.x += thrust.X * accel - r.vel.x * damping;
			r.vel.y += thrust.Y * accel - r.vel.y * damping;
			r.vel.z += thrust.Z * accel - r.vel.z * damping;
		}
	}

	// PhysicsBehavior: gravity, then move
	r.vel.z += TheGlobalData->m_gravity;
	r.pos.x += r.vel.x;
	r.pos.y += r.vel.y;
	r.pos.z += r.vel.z;

	// ground (PhysicsBehavior's ground collision -> projectileHandleCollision(nullptr))
	const Real ground = TheTerrainLogic->getGroundHeight(r.pos.x, r.pos.y);
	if (r.pos.z <= ground)
	{
		r.pos.z = ground;
		if (r.vel.z < 0)
			r.vel.z = 0;
		if (r.armed)
		{
			Coord3D d = { r.pos.x - r.goalPos.x, r.pos.y - r.goalPos.y, r.pos.z - r.goalPos.z };
			if (!(d.z > PATHFIND_CELL_SIZE_F && d.length() > 3 * PATHFIND_CELL_SIZE_F))
			{
				detonate(r);
				return;
			}
		}
	}
	if (r.armed && hitObject(r))
	{
		detonate(r);
		return;
	}
	if (gxRowMove)
		gxRowMove(GXROW_LANE_PROJECTILE | r.key, rowXf(r));
}

Row *findRow(UnsignedInt key)
{
	for (Row &r : s_rows)
		if (r.key == key && r.alive)
			return &r;
	return nullptr;
}

} // namespace

Bool gxMissileRowsOn()
{
	return gxMatchRule2(GXRULE2_MISSILE_ROWS);
}

Bool gxMissileRowLaunch(const WeaponTemplate *detWeap, const ThingTemplate *t, const Object *launcher, const Object *victim,
	const Coord3D *victimPos, WeaponSlotType wslot, Int barrel, const ParticleSystemTemplate *exhaust)
{
	if (!t || !launcher || !detWeap || !victimPos)
		return false;
	Player *p = launcher->getControllingPlayer();
	if (!p)
		return false;
	TmplInfo &ti = tmplModules(t);
	if (!ti.ok)
		return false;
	Object *proxy = proxyFor(t, p);
	tmplFill(ti, t, proxy);
	if (!ti.ok)
		return false;
	const MissileAIUpdateModuleData *md = ti.md;

	Row r = {};
	r.key = s_nextKey++ & 0x0FFFFFFFu;
	r.tmpl = t;
	r.ti = &ti;
	r.detWeap = detWeap;
	r.team = p->getDefaultTeam();
	r.playerIndex = p->getPlayerIndex();
	r.launcherID = launcher->getID();
	r.bonusFlags = launcher->getWeaponBonusCondition();
	r.health = ti.maxHealth;
	r.maxSpeed = ti.maxSpeed;
	r.maxAccel = ti.accel;
	Real initialVel = md->m_initialVel;
	if (md->m_useWeaponSpeed)
	{
		initialVel = detWeap->getWeaponSpeed();
		r.maxSpeed = initialVel;
		r.maxAccel = initialVel < ti.accel ? initialVel : ti.accel;
	}
	r.noTurnDistLeft = md->m_initialDist;
	r.alive = true;

	// Weapon::positionProjectileForLaunch
	Matrix3D xf(true);
	Weapon::calcProjectileLaunchPosition(launcher, wslot, barrel, xf, r.pos);
	if (const PhysicsBehavior *lp = launcher->getPhysics())
		r.vel = *lp->getVelocity();

	// MissileAIUpdate::projectileFireAtObjectOrPosition
	const Real dz = victimPos->z - r.pos.z;
	Real xy = sqrtf(sqr(victimPos->x - r.pos.x) + sqr(victimPos->y - r.pos.y));
	if (xy < 1)
		xy = 1;
	Vector3 dir = xf.Get_X_Vector();
	dir.Normalize();
	dir.Z += 2 * (dz > 0 ? dz / xy : 0.0f);
	dir.Normalize();
	r.dir = dir;
	if (initialVel > 0)
	{
		r.vel.x += initialVel * dir.X;
		r.vel.y += initialVel * dir.Y;
		r.vel.z += initialVel * dir.Z;
	}
	r.state = LAUNCH;
	r.stateFrame = TheGameLogic->getFrame();
	if (victim && md->m_tryToFollowTarget)
	{
		r.goalPos = *victim->getPosition();
		r.originalTargetPos = r.goalPos;
		r.tracking = true;
		r.victimID = victim->getID();
	}
	else
	{
		r.goalPos = *victimPos;
		r.originalTargetPos = *victimPos;
		if (md->m_lockDistance > 0.0f)
			r.goalPos.z += APPROACH_HEIGHT;
		r.victimID = INVALID_ID;
	}
	r.prevPos = r.pos;
	s_rows.push_back(r);

	{
		// drawing only: the template spawn when rendering has it, else the plain model spawn
		const AsciiString trail = exhaust ? exhaust->getName() : AsciiString::TheEmptyString;
		const char *trailName = trail.isEmpty() ? nullptr : trail.str();
		const UnsignedInt color = (UnsignedInt)p->getPlayerColor();
		const Matrix3D sx = rowXf(r);
		if (!(gxRowSpawnTemplate && gxRowSpawnTemplate(GXROW_LANE_PROJECTILE | r.key, t, color, sx, trailName))
			&& gxRowSpawn && ti.model)
		{
			GXRowSpawn s = {};
			s.key = GXROW_LANE_PROJECTILE | r.key;
			s.model = ti.model;
			s.tmpl = t;
			s.color = color;
			s.trail = trailName;
			s.xf = &sx;
			gxRowSpawn(s);
		}
	}

	// Weapon.cpp: a missile at a unit with countermeasures may be diverted (the proxy stands in; its
	// MissileAIUpdate forwards the decoy delay to this row)
	if (t->isKindOf(KINDOF_SMALL_MISSILE) && victim && victim->hasCountermeasures())
	{
		const AIUpdateInterface *ai = victim->getAI();
		if (ai && ai->getCurLocomotorSetType() != LOCOMOTORSET_SUPERSONIC && proxy)
		{
			s_launching = (Int)s_rows.size() - 1;
			const_cast<Object *>(victim)->reportMissileForCountermeasures(proxy);
			s_launching = -1;
		}
	}
	return true;
}

void gxMissileRowsPass()
{
	const UnsignedInt now = TheGameLogic->getFrame();
	if (s_rows.empty())
		return;
	// rows launched during the pass (none: launches come from weapons) would be stepped next tick
	const size_t n = s_rows.size();
	for (size_t i = 0; i < n; ++i)
		if (s_rows[i].alive)
			stepRow(s_rows[i], now);
	size_t w = 0;
	for (size_t i = 0; i < s_rows.size(); ++i)
		if (s_rows[i].alive)
			s_rows[w++] = s_rows[i];
	s_rows.resize(w);
}

void gxMissileRowsReset()
{
	for (Row &r : s_rows)
		endRow(r);
	s_rows.clear();
	s_proxies.clear();
	s_proxyIds.clear();
	s_tmpl.clear();
	s_launching = -1;
}

Int gxMissileRowsCount()
{
	return (Int)s_rows.size();
}

Bool gxMissileRowGet(Int i, UnsignedInt *key, Coord3D *pos, const ThingTemplate **tmpl, Int *playerIndex, Coord3D *vel)
{
	if (i < 0 || i >= (Int)s_rows.size() || !s_rows[i].alive)
		return false;
	const Row &r = s_rows[i];
	if (key) *key = r.key;
	if (pos) *pos = r.pos;
	if (tmpl) *tmpl = r.tmpl;
	if (playerIndex) *playerIndex = r.playerIndex;
	if (vel) *vel = r.vel;
	return true;
}

Bool gxMissileRowFind(UnsignedInt key, Coord3D *pos, Coord3D *vel)
{
	Row *r = findRow(key);
	if (!r)
		return false;
	if (pos) *pos = r->pos;
	if (vel) *vel = r->vel;
	return true;
}

Bool gxMissileRowIsEnemyOf(Int i, const Object *me)
{
	if (i < 0 || i >= (Int)s_rows.size() || !me->getTeam())
		return false;
	return me->getTeam()->getRelationship(s_rows[i].team) == ENEMIES;
}

void gxMissileRowDamage(UnsignedInt key, Real amount, DamageType type, DeathType death, ObjectID sourceID)
{
	if (Row *r = findRow(key))
		damageRow(*r, amount, type, death, sourceID);
}

void gxMissileRowsSplash(const WeaponTemplate *wt, const Object *source, const Coord3D *pos, Real radius,
	Real primaryRadiusSqr, Real primaryDamage, Real secondaryDamage, Int affects, DamageType type,
	DeathType death, ObjectID sourceID)
{
	if (s_rows.empty())
		return;
	// the same victim filters as dealDamageInternal's object loop (rows are never the source, its producer
	// or the primary victim)
	for (size_t i = 0; i < s_rows.size(); ++i)
	{
		Row &r = s_rows[i];
		if (!r.alive)
			continue;
		Real d = sqrtf(sqr(r.pos.x - pos->x) + sqr(r.pos.y - pos->y) + sqr(r.pos.z - pos->z)) - r.ti->radius;
		if (d < 0)
			d = 0;
		if (d > radius)
			continue;
		if (source)
		{
			if ((affects & WEAPON_DOESNT_AFFECT_SIMILAR) && source->getTemplate()->isEquivalentTo(r.tmpl)
				&& source->getTeam() && source->getTeam()->getRelationship(r.team) == ALLIES)
				continue;
			if (affects & WEAPON_DOESNT_AFFECT_AIRBORNE)
			{
				const Real h = r.pos.z - TheTerrainLogic->getGroundHeight(r.pos.x, r.pos.y);
				if (h > -(3 * 3) * TheGlobalData->m_gravity)
					continue;
			}
			const Relationship rel = source->getTeam() ? r.team->getRelationship(source->getTeam()) : NEUTRAL;
			const Int need = rel == ALLIES ? WEAPON_AFFECTS_ALLIES : rel == ENEMIES ? WEAPON_AFFECTS_ENEMIES : WEAPON_AFFECTS_NEUTRALS;
			if (!(affects & need))
				continue;
			if (wt->getRadiusDamageAngle() < PI)
				continue;	// directional damage: rows are left out
		}
		damageRow(r, d * d <= primaryRadiusSqr ? primaryDamage : secondaryDamage, type, death, sourceID);
	}
}

Bool gxMissileRowIsProxy(const Object *obj)
{
	if (!obj || !obj->isKindOf(KINDOF_PROJECTILE) || !obj->testStatus(OBJECT_STATUS_MASKED))
		return false;
	return s_proxyIds.count(obj->getID()) != 0;
}

void gxMissileRowForwardDecoy(UnsignedInt frames)
{
	if (s_launching >= 0 && s_launching < (Int)s_rows.size())
		s_rows[s_launching].decoyFrame = TheGameLogic->getFrame() + frames;
}
