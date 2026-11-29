// GxEffectRows.cpp: web port, phase 13 C (combat), match rule effectRows. Damage fields and countermeasure
// flares as rows of one shared row type (see GameLogic/GxEffectRows.h). The field steps follow FireWeaponUpdate
// (fire each weapon when its initial delay is over and it is ready), LifetimeUpdate (kill at the end: death FX)
// and DeletionUpdate (silent end); the flare steps follow the flare object's flight (aircraft velocity plus the
// launch push over its mass, then gravity, stopped by the ground) and its LifetimeUpdate.

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/GlobalData.h"
#include "Common/GxMatchRules.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/RandomValue.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "Common/Team.h"
#include "GameClient/Drawable.h"
#include "GameClient/GXRowDraw.h"
#include "GameLogic/Armor.h"
#include "GameLogic/ArmorSet.h"
#include "GameLogic/Damage.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/GxEffectRows.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Module/DeletionUpdate.h"
#include "GameLogic/Module/FireWeaponUpdate.h"
#include "GameLogic/Module/FXListDie.h"
#include "GameLogic/Module/LifetimeUpdate.h"
#include "GameLogic/Module/PhysicsUpdate.h"
#include "GameLogic/Module/UpdateModule.h"
#include "GameLogic/Object.h"
#include "GameLogic/TerrainLogic.h"
#include "GameLogic/Weapon.h"

#include <cstdint>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Drawing (rendering chat, GXRowDraw.cpp); weak, so logic-only builds and this branch alone draw nothing
Bool gxRowSpawnTemplate(UnsignedInt key, const ThingTemplate *tmpl, UnsignedInt color, const Matrix3D &xf, const char *exhaust) __attribute__((weak));
void gxRowMove(UnsignedInt key, const Matrix3D &xf) __attribute__((weak));
void gxRowEnd(UnsignedInt key) __attribute__((weak));

namespace
{

enum { MAX_FIELD_WEAPONS = 2 };
enum RowKind { FIELD, FLARE };
enum EndKind { END_KILL, END_DELETE };

struct TmplInfo
{
	Bool known, field, flare;
	// field
	const FireWeaponUpdateModuleData *fire[MAX_FIELD_WEAPONS];
	Int fireCount;
	UnsignedInt lifeMin, lifeMax;
	EndKind endKind;
	Bool activeBody, cleanupHazard;
	Real maxHealth;			// read from the first stand-in (-1: not yet)
	const ArmorTemplate *armor;
	// flare
	Real mass;
};

// the shared row: a field or a flare
struct Row
{
	RowKind kind;
	Bool alive;
	UnsignedInt key;		// 27-bit counter
	const ThingTemplate *tmpl;
	const TmplInfo *ti;
	Int playerIndex;
	Coord3D pos, vel;
	Real orientation;
	UnsignedInt endFrame;
	// field
	Real health;
	Weapon *weapon[MAX_FIELD_WEAPONS];
	UnsignedInt fireFrom[MAX_FIELD_WEAPONS];
	ObjectID producerID;
};

std::unordered_map<const ThingTemplate *, TmplInfo> s_tmpl;
std::deque<Row> s_rows;	// a deque: a field's weapon may create rows while it fires (references stay valid)
std::unordered_map<unsigned long long, ObjectID> s_proxies;
std::unordered_set<ObjectID> s_proxyIds;
UnsignedInt s_nextKey = 1;
UnsignedInt s_firingKey = 0;	// the field row firing now (its own splash skips it, as the object skips its source)

UnsignedInt drawKey(UnsignedInt key) { return GXROW_LANE_PROJECTILE | 0x08000000u | (key & 0x07ffffffu); }
ObjectID flareId(UnsignedInt key) { return (ObjectID)(0x40000000 | (Int)(key & 0x07ffffffu)); }

const TmplInfo &info(const ThingTemplate *t)
{
	auto it = s_tmpl.find(t);
	if (it != s_tmpl.end())
		return it->second;
	TmplInfo ti = {};
	ti.known = true;
	ti.maxHealth = -1.0f;
	const ModuleInfo &mi = t->getBehaviorModuleInfo();
	Int lifetimes = 0, physics = 0, ai = 0, bodies = 0, other = 0;
	Bool badFire = false;
	for (Int i = 0; i < mi.getCount(); ++i)
	{
		const AsciiString n = mi.getNthName(i);
		if (n == "FireWeaponUpdate")
		{
			const FireWeaponUpdateModuleData *d = (const FireWeaponUpdateModuleData *)mi.getNthData(i);
			if (ti.fireCount >= MAX_FIELD_WEAPONS || !d || !d->m_weaponTemplate || d->m_exclusiveWeaponDelay != 0
				|| d->m_weaponTemplate->getProjectileTemplate() != nullptr)
				badFire = true;
			else
				ti.fire[ti.fireCount++] = d;
		}
		else if (n == "LifetimeUpdate")
		{
			const LifetimeUpdateModuleData *d = (const LifetimeUpdateModuleData *)mi.getNthData(i);
			ti.lifeMin = d->m_minFrames; ti.lifeMax = d->m_maxFrames; ti.endKind = END_KILL;
			++lifetimes;
		}
		else if (n == "DeletionUpdate")
		{
			const DeletionUpdateModuleData *d = (const DeletionUpdateModuleData *)mi.getNthData(i);
			ti.lifeMin = d->m_minFrames; ti.lifeMax = d->m_maxFrames; ti.endKind = END_DELETE;
			++lifetimes;
		}
		else if (n == "ActiveBody") { ti.activeBody = true; ++bodies; }
		else if (n == "InactiveBody") ++bodies;
		else if (n == "PhysicsBehavior")
		{
			const PhysicsBehaviorModuleData *d = (const PhysicsBehaviorModuleData *)mi.getNthData(i);
			ti.mass = d ? d->m_mass : 1.0f;
			++physics;
		}
		else if (n == "AIUpdateInterface") ++ai;
		else if (n != "DestroyDie" && n != "FXListDie") ++other;
	}
	ti.cleanupHazard = t->isKindOf(KINDOF_CLEANUP_HAZARD);
	ti.field = !badFire && ti.fireCount > 0 && lifetimes == 1 && bodies <= 1 && physics == 0 && ai == 0 && other == 0
		&& t->isKindOf(KINDOF_IMMOBILE) && t->isKindOf(KINDOF_NO_COLLIDE);
	ti.flare = ti.fireCount == 0 && !badFire && lifetimes == 1 && ti.endKind == END_KILL && physics == 1 && ai == 1
		&& bodies <= 1 && !ti.activeBody && other == 0 && t->isKindOf(KINDOF_PROJECTILE) && ti.mass > 0.0f;	// the default InactiveBody + DestroyDie are allowed
	if (ti.field)
	{
		const ArmorTemplateSet *as = t->findArmorTemplateSet(ArmorSetFlags());
		ti.armor = as ? as->getArmorTemplate() : nullptr;
	}
	return s_tmpl[t] = ti;
}

// the hidden stand-in of a field template for a player: its modules asleep for good, drawable hidden and
// silent, indestructible; the weapons' source and the death FX's object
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
	for (BehaviorModule **m = o->getBehaviorModules(); *m; ++m)
		if ((*m)->getUpdate())
			TheGameLogic->friend_awakenUpdateModule(o, static_cast<UpdateModule *>(*m), UPDATE_SLEEP_FOREVER);
	o->setStatus(MAKE_OBJECT_STATUS_MASK3(OBJECT_STATUS_MASKED, OBJECT_STATUS_UNSELECTABLE, OBJECT_STATUS_NO_COLLISIONS));
	if (o->getBodyModule())
		o->getBodyModule()->setIndestructible(true);
	if (Drawable *d = o->getDrawable())
	{
		d->enableAmbientSound(false);
		d->stopAmbientSound();
		d->setDrawableHidden(true);
	}
	s_proxies[k] = o->getID();
	s_proxyIds.insert(o->getID());
	return o;
}

Matrix3D rowXf(const Row &r)
{
	Matrix3D xf(true);
	xf.Rotate_Z(r.orientation);
	xf.Set_Translation(Vector3(r.pos.x, r.pos.y, r.pos.z));
	return xf;
}

Object *placeProxy(const Row &r)
{
	Player *p = ThePlayerList->getNthPlayer(r.playerIndex);
	Object *o = p ? proxyFor(r.tmpl, p) : nullptr;
	if (!o)
		return nullptr;
	o->setPosition(&r.pos);
	o->setOrientation(r.orientation);
	o->setProducer(TheGameLogic->findObjectByID(r.producerID));
	return o;
}

void spawnDraw(const Row &r)
{
	if (!gxRowSpawnTemplate)
		return;
	Player *p = ThePlayerList->getNthPlayer(r.playerIndex);
	gxRowSpawnTemplate(drawKey(r.key), r.tmpl, p ? (UnsignedInt)p->getPlayerColor() : 0, rowXf(r), nullptr);
}

void endRow(Row &r)
{
	if (!r.alive)
		return;
	r.alive = false;
	for (Int i = 0; i < MAX_FIELD_WEAPONS; ++i)
		if (r.weapon[i])
		{
			deleteInstance(r.weapon[i]);
			r.weapon[i] = nullptr;
		}
	if (gxRowEnd)
		gxRowEnd(drawKey(r.key));
}

// the field dies: its FXListDie modules on the stand-in (DestroyDie has nothing left to destroy)
void fieldDeath(Row &r, DamageType type, DeathType death, ObjectID sourceID)
{
	if (Object *o = placeProxy(r))
	{
		DamageInfo di;
		di.in.m_damageType = type;
		di.in.m_deathType = death;
		di.in.m_sourceID = sourceID;
		static const NameKeyType key = NAMEKEY("FXListDie");
		for (BehaviorModule **m = o->getBehaviorModules(); *m; ++m)
			if ((*m)->getModuleNameKey() == key)
				((FXListDie *)*m)->onDie(&di);
	}
	endRow(r);
}

void damageField(Row &r, Real amount, DamageType type, DeathType death, ObjectID sourceID)
{
	if (!r.alive || r.kind != FIELD || !r.ti->activeBody)
		return;
	if (r.ti->armor)
		amount = r.ti->armor->adjustDamage(type, amount);
	if (amount <= 0.0f || !IsHealthDamagingDamage(type))
		return;
	r.health -= amount;
	if (r.health <= 0.0f)
	{
		fieldDeath(r, type, death, sourceID); }
}

UnsignedInt lifetime(UnsignedInt lo, UnsignedInt hi)
{
	UnsignedInt d = GameLogicRandomValue(lo, hi);	// LifetimeUpdate / DeletionUpdate::calcSleepDelay
	return d < 1 ? 1 : d;
}

void stepField(Row &r, UnsignedInt now)
{
	for (Int i = 0; i < r.ti->fireCount && r.alive; ++i)
	{
		Weapon *w = r.weapon[i];
		if (!w || now < r.fireFrom[i] || w->getStatus() != READY_TO_FIRE)
			continue;
		Object *o = placeProxy(r);
		if (!o)
			continue;
		s_firingKey = r.key;
		w->forceFireWeapon(o, &r.pos);
		s_firingKey = 0;
	}
	if (r.alive && now >= r.endFrame)
	{
		
		if (r.ti->endKind == END_KILL)
			fieldDeath(r, DAMAGE_UNRESISTABLE, DEATH_NORMAL, INVALID_ID);	// Object::kill()
		else
			endRow(r);
	}
}

void stepFlare(Row &r, UnsignedInt now)
{
	if (now >= r.endFrame)
	{
		endRow(r);
		return;
	}
	r.pos.x += r.vel.x;
	r.pos.y += r.vel.y;
	r.pos.z += r.vel.z;
	r.vel.z += TheGlobalData->m_gravity;
	const Real ground = TheTerrainLogic->getGroundHeight(r.pos.x, r.pos.y);
	if (r.pos.z <= ground)
	{
		r.pos.z = ground;
		r.vel.zero();
	}
	if (gxRowMove)
		gxRowMove(drawKey(r.key), rowXf(r));
}

Row *findKey(UnsignedInt key)
{
	for (size_t i = 0; i < s_rows.size(); ++i)
		if (s_rows[i].alive && s_rows[i].key == key)
			return &s_rows[i];
	return nullptr;
}

Row &newRow(RowKind kind, const ThingTemplate *t, const TmplInfo &ti, Team *owner, const Coord3D &pos, Real orientation)
{
	s_rows.push_back(Row());
	Row &r = s_rows.back();
	r.kind = kind;
	r.alive = true;
	r.key = s_nextKey++ & 0x07ffffffu;
	if (r.key == 0)
		r.key = s_nextKey++ & 0x07ffffffu;
	r.tmpl = t;
	r.ti = &ti;
	Player *p = owner ? owner->getControllingPlayer() : nullptr;
	r.playerIndex = p ? p->getPlayerIndex() : -1;
	r.pos = pos;
	r.orientation = orientation;
	return r;
}

} // namespace

Bool gxEffectRowsOn()
{
	return gxMatchRule2(GXRULE2_EFFECT_ROWS);
}

Bool gxEffectFieldEligible(const ThingTemplate *tmpl)
{
	return tmpl && info(tmpl).field;
}

Bool gxEffectFieldSpawn(const ThingTemplate *t, Team *owner, const Coord3D &pos, Real orientation,
	UnsignedInt lifeMin, UnsignedInt lifeMax, Real healthPercent, const Object *producer)
{
	TmplInfo &ti = const_cast<TmplInfo &>(info(t));
	Player *p = owner ? owner->getControllingPlayer() : nullptr;
	if (!ti.field || !p)
		return false;
	Object *proxy = proxyFor(t, p);
	if (!proxy)
		return false;
	if (ti.maxHealth < 0.0f)
		ti.maxHealth = proxy->getBodyModule() ? proxy->getBodyModule()->getMaxHealth() : 0.0f;
	const UnsignedInt now = TheGameLogic->getFrame();
	// the object's own lifetime draw (module constructor), then the list's override, as the object path does
	UnsignedInt life = lifetime(ti.lifeMin, ti.lifeMax);
	if (lifeMax > 0)
		life = lifetime(lifeMin, lifeMax);
	Row &r = newRow(FIELD, t, ti, owner, pos, orientation);
	r.endFrame = now + life;
	r.health = ti.maxHealth * healthPercent;
	r.producerID = producer ? producer->getID() : INVALID_ID;
	for (Int i = 0; i < ti.fireCount; ++i)
	{
		r.weapon[i] = TheWeaponStore->allocateNewWeapon(ti.fire[i]->m_weaponTemplate, PRIMARY_WEAPON);
		r.weapon[i]->loadAmmoNow(proxy);
		r.fireFrom[i] = now + ti.fire[i]->m_initialDelayFrames;
	}
	spawnDraw(r);
	return true;
}

Bool gxEffectFlareEligible(const ThingTemplate *tmpl)
{
	return tmpl && info(tmpl).flare;
}

ObjectID gxEffectFlareSpawn(const ThingTemplate *t, Team *owner, const Coord3D &pos, Real orientation,
	const Coord3D &velocity)
{
	const TmplInfo &ti = info(t);
	if (!ti.flare || !owner || !owner->getControllingPlayer())
		return INVALID_ID;
	Row &r = newRow(FLARE, t, ti, owner, pos, orientation);
	r.vel = velocity;
	r.endFrame = TheGameLogic->getFrame() + lifetime(ti.lifeMin, ti.lifeMax);
	spawnDraw(r);
	return flareId(r.key);
}

Bool gxEffectFlareFind(ObjectID id, Coord3D *pos)
{
	if (!gxEffectIsFlareKey(id))
		return false;
	Row *r = findKey((UnsignedInt)id & 0x07ffffffu);
	if (!r || r->kind != FLARE)
		return false;
	if (pos)
		*pos = r->pos;
	return true;
}

void gxEffectRowsPass()
{
	if (s_rows.empty())
		return;
	const UnsignedInt now = TheGameLogic->getFrame();
	// by index: fields' blasts may end other rows; rows made while stepping wait for the next tick
	const size_t n = s_rows.size();
	for (size_t i = 0; i < n; ++i)
	{
		Row &r = s_rows[i];
		if (!r.alive)
			continue;
		if (r.kind == FIELD)
			stepField(r, now);
		else
			stepFlare(r, now);
	}
	// drop ended rows, order kept
	size_t keep = 0;
	for (size_t i = 0; i < s_rows.size(); ++i)
		if (s_rows[i].alive)
		{
			if (keep != i)
				s_rows[keep] = s_rows[i];
			++keep;
		}
	s_rows.resize(keep);
}

void gxEffectRowsReset()
{
	for (size_t i = 0; i < s_rows.size(); ++i)
		endRow(s_rows[i]);
	s_rows.clear();
	s_proxies.clear();
	s_proxyIds.clear();
	s_firingKey = 0;
}

void gxEffectRowsSplash(const WeaponTemplate *wt, const Object *source, const Coord3D *pos, Real radius,
	Real primaryRadiusSqr, Real primaryDamage, Real secondaryDamage, Int affects, DamageType type,
	DeathType death, ObjectID sourceID)
{
	if (s_rows.empty())
		return;
	// the same victim filters as dealDamageInternal's object loop; a field row firing is the source and is
	// left out unless the weapon affects itself
	for (size_t i = 0; i < s_rows.size(); ++i)
	{
		Row &r = s_rows[i];
		if (!r.alive || r.kind != FIELD || !r.ti->activeBody)
			continue;
		if (r.key == s_firingKey && !(affects & WEAPON_AFFECTS_SELF))
			continue;
		const Real radius3 = r.tmpl->getTemplateGeometryInfo().getBoundingSphereRadius();
		Real d = sqrtf(sqr(r.pos.x - pos->x) + sqr(r.pos.y - pos->y) + sqr(r.pos.z - pos->z)) - radius3;
		if (d < 0)
			d = 0;
		if (d > radius)
			continue;
		if (source && r.key != s_firingKey)
		{
			Player *p = ThePlayerList->getNthPlayer(r.playerIndex);
			Team *team = p ? p->getDefaultTeam() : nullptr;
			if (!team)
				continue;
			if ((affects & WEAPON_DOESNT_AFFECT_SIMILAR) && source->getTemplate()->isEquivalentTo(r.tmpl)
				&& source->getTeam() && source->getTeam()->getRelationship(team) == ALLIES)
				continue;
			const Relationship rel = source->getTeam() ? team->getRelationship(source->getTeam()) : NEUTRAL;
			const Int need = rel == ALLIES ? WEAPON_AFFECTS_ALLIES : rel == ENEMIES ? WEAPON_AFFECTS_ENEMIES : WEAPON_AFFECTS_NEUTRALS;
			if (!(affects & need))
				continue;
			if (wt->getRadiusDamageAngle() < PI)
				continue;	// directional damage: rows are left out
		}
		damageField(r, d * d <= primaryRadiusSqr ? primaryDamage : secondaryDamage, type, death, sourceID);
	}
}

Bool gxEffectClosestHazard(const Coord3D &center, Real range, UnsignedInt *key, Coord3D *pos, Real *distSqr)
{
	Real best = range * range;
	const Row *found = nullptr;
	for (size_t i = 0; i < s_rows.size(); ++i)
	{
		const Row &r = s_rows[i];
		if (!r.alive || r.kind != FIELD || !r.ti->cleanupHazard)
			continue;
		const Real d = sqr(r.pos.x - center.x) + sqr(r.pos.y - center.y);
		if (d <= best)
		{
			best = d;
			found = &r;
		}
	}
	if (!found)
		return false;
	*key = found->key;
	*pos = found->pos;
	*distSqr = best;
	return true;
}

Bool gxEffectFieldFind(UnsignedInt key, Coord3D *pos)
{
	Row *r = key ? findKey(key) : nullptr;
	if (!r || r->kind != FIELD)
		return false;
	if (pos)
		*pos = r->pos;
	return true;
}

Bool gxEffectRowIsProxy(const Object *obj)
{
	return obj && obj->testStatus(OBJECT_STATUS_MASKED) && s_proxyIds.count(obj->getID()) != 0;
}
