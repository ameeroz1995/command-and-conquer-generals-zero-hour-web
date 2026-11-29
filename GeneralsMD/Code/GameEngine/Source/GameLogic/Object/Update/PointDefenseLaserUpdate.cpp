/*
**	Command & Conquer Generals Zero Hour(tm)
**	Copyright 2025 Electronic Arts Inc.
**
**	This program is free software: you can redistribute it and/or modify
**	it under the terms of the GNU General Public License as published by
**	the Free Software Foundation, either version 3 of the License, or
**	(at your option) any later version.
**
**	This program is distributed in the hope that it will be useful,
**	but WITHOUT ANY WARRANTY; without even the implied warranty of
**	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
**	GNU General Public License for more details.
**
**	You should have received a copy of the GNU General Public License
**	along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

////////////////////////////////////////////////////////////////////////////////
//																																						//
//  (c) 2001-2003 Electronic Arts Inc.																				//
//																																						//
////////////////////////////////////////////////////////////////////////////////

// FILE: PointDefenseLaserUpdate.cpp //////////////////////////////////////////////////////////////////////////
// Author: Kris Morness, August 2002
// Desc:   Update module to handle independent targeting of point defense laser.
///////////////////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <typeinfo>
#include "Common/BitFlagsIO.h"
#include "Common/RandomValue.h"
#include "Common/ThingTemplate.h"
#include "Common/Xfer.h"

#include "GameClient/Drawable.h"

#include "GameLogic/GameLogic.h"
#include "GameLogic/PartitionManager.h"
#include "Common/Player.h"
#include "GameLogic/Object.h"
#include "GameLogic/ObjectIter.h"
#include "GameLogic/Module/PointDefenseLaserUpdate.h"
#include "GameLogic/Module/PhysicsUpdate.h"
#include "GameLogic/Weapon.h"
#include "GameLogic/GxMissileRows.h"	// web port: match rule missileRows
#include "GameLogic/TerrainLogic.h"




//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
PointDefenseLaserUpdateModuleData::PointDefenseLaserUpdateModuleData()
{
	m_weaponTemplate		= nullptr;
	m_scanFrames				= 0;
	m_scanRange					= 0.0f;
	m_velocityFactor		= 0.0f;
}

//-------------------------------------------------------------------------------------------------
/*static*/ // Web port (switch laserCells, eighth word bit 5): every laser's target kinds, gathered into one
// union as the INI is read (PartitionManager.cpp counts the objects of those kinds per cell)
extern KindOfMaskType g_gxLaserKinds;
static void gxParseLaserKinds(INI *ini, void *instance, void *store, const void *userData)
{
	KindOfMaskType::parseFromINI(ini, instance, store, userData);
	g_gxLaserKinds.set(*(const KindOfMaskType *)store);
}

void PointDefenseLaserUpdateModuleData::buildFieldParse(MultiIniFieldParse& p)
{
	ModuleData::buildFieldParse(p);

	static const FieldParse dataFieldParse[] =
	{
		{ "WeaponTemplate",				INI::parseWeaponTemplate,				nullptr, offsetof( PointDefenseLaserUpdateModuleData, m_weaponTemplate ) },
		{ "PrimaryTargetTypes",		gxParseLaserKinds,								nullptr, offsetof( PointDefenseLaserUpdateModuleData, m_primaryTargetKindOf ) },
		{ "SecondaryTargetTypes",	gxParseLaserKinds,								nullptr, offsetof( PointDefenseLaserUpdateModuleData, m_secondaryTargetKindOf ) },
		{ "ScanRate",							INI::parseDurationUnsignedInt,	nullptr, offsetof( PointDefenseLaserUpdateModuleData, m_scanFrames ) },
		{ "ScanRange",						INI::parseReal,									nullptr, offsetof( PointDefenseLaserUpdateModuleData, m_scanRange ) },
		{ "PredictTargetVelocityFactor", INI::parseReal,					nullptr, offsetof( PointDefenseLaserUpdateModuleData, m_velocityFactor ) },
		{ nullptr, nullptr, nullptr, 0 }
	};
	p.add(dataFieldParse);
}

//-------------------------------------------------------------------------------------------------
PointDefenseLaserUpdate::PointDefenseLaserUpdate( Thing *thing, const ModuleData* moduleData ) : UpdateModule( thing, moduleData )
{

	R().m_bestTargetID = INVALID_ID;
	R().m_nextScanFrames = 0;
	R().m_gxReload = getPointDefenseLaserUpdateModuleData()->m_scanFrames;
	R().m_nextShotAvailableInFrames = 0;
	R().m_inRange  					= false;
	R().m_gxRowTarget = 0;
	setWakeFrame(getObject(), UPDATE_SLEEP_NONE);// No starting sleep, but we want to sleep later.
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
PointDefenseLaserUpdate::~PointDefenseLaserUpdate()
{

}


//-------------------------------------------------------------------------------------------------
void PointDefenseLaserUpdate::onObjectCreated()
{
	const PointDefenseLaserUpdateModuleData *data = getPointDefenseLaserUpdateModuleData();

	//Make sure we have a weapon template
	if( !data->m_weaponTemplate )
	{
		DEBUG_CRASH( ("PointDefenseLaserUpdate for %s doesn't have a valid weapon template",
			getObject()->getTemplate()->getName().str() ) );
		return;
	}

	//Make sure our firing range is smaller than the scan range.
	WeaponBonus bonus;
	bonus.clear();
	Real attackRange = data->m_weaponTemplate->getAttackRange( bonus );
	if( data->m_scanRange <= attackRange )
	{
		DEBUG_CRASH( ("PointDefenseLaserUpdate for %s requires the scan range (%.1f) being larger than the firing range (%.1f)",
			getObject()->getTemplate()->getName().str(), data->m_scanRange, attackRange ) );
	}
}

//-------------------------------------------------------------------------------------------------
/** The update callback. */
//-------------------------------------------------------------------------------------------------
UpdateSleepTime PointDefenseLaserUpdate::update()
{
/// @todo srj use SLEEPY_UPDATE here
	//*** HERE'S THE UPDATE PHILOSOPHY ***
	//The point defense laser typically has short range, high rate of fire, and shoots at incoming projectiles
	//that move fast. This amounts to a potentially very expensive system. Instead of frantically scanning for
	//targets, we will scan less frequently (data->m_scanFrames) in a larger radius (data->m_scanRange). When
	//this occurs, we'll store the "best" target, and track only that target until the next update or if it is
	//killed.

	Object *me = getObject();
	if( me->isEffectivelyDead() )
		return UPDATE_SLEEP_FOREVER;//No more laser fo you.

	const PointDefenseLaserUpdateModuleData *data = getPointDefenseLaserUpdateModuleData();

	//Optimized firing at acquired target
	// round 5: the countdown is a kernel (GxComponentTable.h); this apply step commits it
	if( !gxCountdownCommit(R(), TheGameLogic->getFrame(), &GxRowT::m_nextScanFrames, &GxRowT::m_gxReload) )
	{
		fireWhenReady(); //Only happens if something is tracked.
		return UPDATE_SLEEP_NONE;
	}

	//Periodic scanning (expensive)
	if( scanClosestTarget() || R().m_gxRowTarget )
	{
		//1 frame can make a big difference so fire ASAP!
		fireWhenReady();
	}
	return UPDATE_SLEEP_NONE;
}

//-------------------------------------------------------------------------------------------------
void PointDefenseLaserUpdate::fireWhenReady()
{
	if( R().m_gxRowTarget )
	{
		gxFireAtRow();	// web port (missileRows): the tracked target is a missile row
		return;
	}
	const PointDefenseLaserUpdateModuleData *data = getPointDefenseLaserUpdateModuleData();

	//Track our target
	Object *target = TheGameLogic->findObjectByID( R().m_bestTargetID );
	if( target )
	{
		WeaponBonus bonus;
		bonus.clear();
		Real fireRange = data->m_weaponTemplate->getAttackRange( bonus );
		Object *me = getObject();
		Real fDist = sqrt( ThePartitionManager->getDistanceSquared( me, target, FROM_CENTER_2D ) );
		if( fDist < fireRange )
		{
			//We are currently in range!
			R().m_inRange = true;
		}
		else
		{
			if( R().m_inRange )
			{
				//We were in range last frame, but the target has moved out of firing range, so
				//re-evaluate by forcing a new scan.
				R().m_nextScanFrames = GameLogicRandomValue( 0, 3 );
				R().m_bestTargetID = INVALID_ID;
				if( !R().m_nextScanFrames )
				{
					scanClosestTarget();
					R().m_nextScanFrames = data->m_scanFrames;
					target = nullptr; //Set target to nullptr so we don't shoot at it (might be out of range)
				}
			}
			else
			{
				//Not in range
				R().m_inRange = false;
			}
		}
	}

	if( R().m_nextShotAvailableInFrames > 0 )
	{
		//We can't fire this frame.
		R().m_nextShotAvailableInFrames--;
		return;
	}

	WeaponTemplate *wt = data->m_weaponTemplate;
	if( wt )
	{
		WeaponBonus bonus;

		//Fire control!
		if( target && R().m_inRange )
		{
			if( !target->isEffectivelyDead() )
			{
				Weapon* w = TheWeaponStore->allocateNewWeapon( wt, TERTIARY_WEAPON );
				w->loadAmmoNow( getObject() );
				w->fireWeapon( getObject(), target );
				deleteInstance(w);

				// And now that we have shot, set our internal reload timer.
				R().m_nextShotAvailableInFrames = wt->getDelayBetweenShots( bonus );
			}

			if( target->isEffectivelyDead() )
			{
				R().m_nextScanFrames = GameLogicRandomValue( 0, 3 );
				R().m_bestTargetID = INVALID_ID;
				if( !R().m_nextScanFrames )
				{
					scanClosestTarget();
					R().m_nextScanFrames = data->m_scanFrames;
				}
			}
		}
	}

}

//-------------------------------------------------------------------------------------------------
// Web port (switch laserFilters, second word bit 17): the objects scanClosestTarget's loop would
// skip, rejected inside the range search instead, so the search does not list every unit nearby and
// the enemy filter first lets it skip cells holding no enemy. Same targets in the same order (the
// list is unsorted; removing entries keeps the order of the rest).
class PartitionFilterPointDefenseTarget : public PartitionFilter
{
	const Object *m_me;
	const PointDefenseLaserUpdateModuleData *m_data;
public:
	PartitionFilterPointDefenseTarget(const Object *me, const PointDefenseLaserUpdateModuleData *data) : m_me(me), m_data(data) { }
	virtual Bool allow(Object *other)
	{
		if (!other->isAnyKindOf(m_data->m_primaryTargetKindOf) && !other->isAnyKindOf(m_data->m_secondaryTargetKindOf))
			return false;
		if (!other->isAirborneTarget() && !(m_data->m_weaponTemplate->getAntiMask() & WEAPON_ANTI_GROUND))
			return false;
		if (m_me->getRelationship(other) != ENEMIES)
			return false;
		if (other->testStatus(OBJECT_STATUS_STEALTHED) && !other->testStatus(OBJECT_STATUS_DETECTED) && !other->testStatus(OBJECT_STATUS_DISGUISED))
			return false;
		return true;
	}
#if defined(RTS_DEBUG)
	virtual const char* debugGetName() { return "PartitionFilterPointDefenseTarget"; }
#endif
};
extern const std::type_info *g_gxLaserFilterType;
static const bool s_gxLaserFilterReg = (g_gxLaserFilterType = &typeid(PartitionFilterPointDefenseTarget), true);

#ifdef __EMSCRIPTEN__
extern int GLES3_Page_Switches();
extern int GLES3_Page_Switches2();
extern int gx_verify_mismatch, gx_verify_checked;
#else
static int GLES3_Page_Switches() { return 0; }
static int GLES3_Page_Switches2() { return 0; }
static int gx_verify_mismatch, gx_verify_checked;
#endif

//-------------------------------------------------------------------------------------------------
Object* PointDefenseLaserUpdate::scanClosestTarget()
{
	const Bool filtered = (GLES3_Page_Switches2() & 131072) != 0;
#ifdef __EMSCRIPTEN__
	extern bool gxMatchRule(unsigned int rule);
	// verify compares with a fresh plain walk; under match rule scanManager searches answer from the
	// tick's first lists by design (the same on every machine), so the comparison does not apply
	if (filtered && (GLES3_Page_Switches() & 2097152) && !gxMatchRule(262144))
	{
		// Verify mode: (1) the unfiltered list, filtered here, must be the same objects in the
		// same order; (2) scans alternate filtered / unfiltered, each timed whole (the search's own
		// verify is off meanwhile, as it would run each search twice).
		extern Bool g_gxNoSearchVerify;
		const PointDefenseLaserUpdateModuleData *data = getPointDefenseLaserUpdateModuleData();
		Object *me = getObject();
		g_gxNoSearchVerify = true;
		PartitionFilterRelationship filterEnemy(me, PartitionFilterRelationship::ALLOW_ENEMIES);
		PartitionFilterPointDefenseTarget filterTarget(me, data);
		PartitionFilter *filters[] = { &filterEnemy, &filterTarget, nullptr };
		ObjectIterator *a = ThePartitionManager->iterateObjectsInRange( me->getPosition(), data->m_scanRange, FROM_CENTER_2D, filters );
		MemoryPoolObjectHolder holdA(a);
		ObjectIterator *all = ThePartitionManager->iterateObjectsInRange( me->getPosition(), data->m_scanRange, FROM_CENTER_2D );
		MemoryPoolObjectHolder holdAll(all);
		Object *f = a->first();
		Bool same = true;
		for (Object *o = all->first(); o && same; o = all->next())
		{
			if (!filterEnemy.allow(o) || !filterTarget.allow(o))
				continue;
			same = o == f;
			f = a->next();
		}
		if (f)
			same = false;
		++gx_verify_checked;
		if (!same)
		{
			++gx_verify_mismatch;
			printf("GXVERIFY laser scan mismatch: object %u (%s) frame %u at %.2f %.2f range %.1f\n", me->getID(), me->getTemplate()->getName().str(),
				TheGameLogic->getFrame(), me->getPosition()->x, me->getPosition()->y, data->m_scanRange);
			// diagnosis: every object passing both filters in either list, with its places
			for (Int pass = 0; pass < 2; ++pass)
			{
				ObjectIterator *it = pass ? a : all;
				for (Object *o = it->first(); o; o = it->next())
				{
					if (!filterEnemy.allow(o) || !filterTarget.allow(o))
						continue;
					const PartitionData *pd = o->friend_getPartitionData();
					const Player *pl = o->getControllingPlayer();
					printf("GXVERIFY   %s %u %s pos %.2f %.2f r %.2f place %.2f %.2f %.2f player %d store %d\n", pass ? "filtered" : "all", o->getID(),
						o->getTemplate()->getName().str(), o->getPosition()->x, o->getPosition()->y, o->getGeometryInfo().getBoundingCircleRadius(),
						pd ? pd->gxX() : -1.0f, pd ? pd->gxY() : -1.0f, pd ? pd->gxR() : -1.0f, pl ? pl->getPlayerIndex() : -1, o->gxPlayerIndex());
					if (!pass && pd)
					{
						Bool found = false;
						for (Object *q = a->first(); q; q = a->next()) if (q == o) found = true;
						if (!found) pd->gxDebugDump();
					}
				}
			}
		}

		static Int gxScans;
		static double gxMs[2];
		const Bool useFilter = (gxScans & 1) != 0;
		const double t0 = emscripten_get_now();
		Object *result = gxScan(useFilter);
		gxMs[useFilter] += emscripten_get_now() - t0;
		g_gxNoSearchVerify = false;
		if (++gxScans % 500 == 0)
			printf("GXVERIFY laser scans %d, mismatches %d (all checks); unfiltered %.1f ms, filtered %.1f ms\n", gxScans, gx_verify_mismatch, gxMs[0], gxMs[1]);
		return result;
	}
#endif
	return gxScan(filtered);
}

Object* PointDefenseLaserUpdate::gxScan(Bool filtered)
{
	const PointDefenseLaserUpdateModuleData *data = getPointDefenseLaserUpdateModuleData();
	Object *me = getObject();
	Object *bestTargetOutOfRange[2] = { nullptr, nullptr };
	Object *bestTargetInRange[2] = { nullptr, nullptr };
	Real closestDist[2];
	Real closestOutsideRange[2];
	Int index;
	WeaponBonus bonus;
	bonus.clear();
	Real fireRange = data->m_weaponTemplate->getAttackRange( bonus );

	PartitionFilterRelationship filterEnemy(me, PartitionFilterRelationship::ALLOW_ENEMIES);
	PartitionFilterPointDefenseTarget filterTarget(me, data);
	PartitionFilter *filters[] = { &filterEnemy, &filterTarget, nullptr };
	ObjectIterator *iter = ThePartitionManager->iterateObjectsInRange( me->getPosition(), data->m_scanRange, FROM_CENTER_2D, filtered ? filters : nullptr );
	MemoryPoolObjectHolder hold(iter);

	for( Object *other = iter->first(); other; other = iter->next() )
	{
		if( other->isAnyKindOf( data->m_primaryTargetKindOf ) )
		{
			//Primary target type
			index = 0;
		}
		else if( other->isAnyKindOf( data->m_secondaryTargetKindOf ) )
		{
			//Secondary target type (use only if we can't find any primary targets)
			index = 1;
		}
		else
		{
			//Not a valid target.
			continue;
		}

		if( other->testStatus( OBJECT_STATUS_MASKED ) && gxMissileRowIsProxy( other ) )
			continue;	// web port (missileRows): a hidden stand-in, not a missile

		// Since we don't have an actual weapon or a weapon set, we lose all of the automatic checks.
		// "Borrow" the check for being an AA only laser to stop from shooting planes on airports.
		if( !other->isAirborneTarget() && !(data->m_weaponTemplate->getAntiMask() & WEAPON_ANTI_GROUND) )
			continue;

			// order matters: we want to know if I consider it to be an enemy, not vice versa
		if( getObject()->getRelationship( other ) != ENEMIES )
		{
			//Don't kill our friends!
			continue;
		}

		if( other->testStatus( OBJECT_STATUS_STEALTHED ) && !other->testStatus( OBJECT_STATUS_DETECTED ) && !other->testStatus( OBJECT_STATUS_DISGUISED ) )
		{
			//We can't see it.
			continue;
		}

		Real fDist = sqrt( ThePartitionManager->getDistanceSquared( me, other, FROM_CENTER_2D ) );

		if( fDist <= fireRange )
		{
			//Inside fire range (which one is closest?)
			if( !bestTargetInRange[index] || fDist < closestDist[index] )
			{
				closestDist[index] = fDist;
				bestTargetInRange[index] = other;
			}
		}
		else if( !bestTargetInRange[index] )
		{
			//Outside fire range.

			//Determine where the target will be based on current velocity using (m_velocityFactor * frames)
			if( data->m_velocityFactor != 0.0f && !other->isKindOf( KINDOF_IMMOBILE ) )
			{
				Coord3D pos;
				PhysicsBehavior *physics = other->getPhysics();
				if( physics )
				{
					pos.set( physics->getVelocity() );
					pos.scale( data->m_velocityFactor );
					pos.add( other->getPosition() );

					//Recalculate the distance.
					fDist = sqrt( ThePartitionManager->getDistanceSquared( me, other, FROM_CENTER_2D ) );
				}
			}

			//Now calculate the best outside range target.
			if( !bestTargetOutOfRange[index] || fDist < closestOutsideRange[index] )
			{
				closestOutsideRange[index] = fDist;
				bestTargetOutOfRange[index] = other;
			}
		}
	}

	// web port (match rule missileRows): missile rows are point-defense targets too, by the same tests
	UnsignedInt rowIn[2] = { 0, 0 }, rowOut[2] = { 0, 0 };
	Real rowInDist[2] = { 0, 0 }, rowOutDist[2] = { 0, 0 };
	const Int rows = gxMissileRowsCount();
	for( Int i = 0; i < rows; ++i )
	{
		UnsignedInt key;
		Coord3D pos;
		const ThingTemplate *tmpl;
		if( !gxMissileRowGet( i, &key, &pos, &tmpl, nullptr, nullptr ) )
			continue;
		if( tmpl->isAnyKindOf( data->m_primaryTargetKindOf ) )
			index = 0;
		else if( tmpl->isAnyKindOf( data->m_secondaryTargetKindOf ) )
			index = 1;
		else
			continue;
		const Bool airborne = pos.z - TheTerrainLogic->getGroundHeight( pos.x, pos.y ) > -(3*3)*TheGlobalData->m_gravity;
		if( !airborne && !(data->m_weaponTemplate->getAntiMask() & WEAPON_ANTI_GROUND) )
			continue;
		const Real fDist = sqrt( sqr( pos.x - me->getPosition()->x ) + sqr( pos.y - me->getPosition()->y ) );
		if( fDist > data->m_scanRange || !gxMissileRowIsEnemyOf( i, me ) )
			continue;
		if( fDist <= fireRange )
		{
			if( !rowIn[index] || fDist < rowInDist[index] )
			{
				rowInDist[index] = fDist;
				rowIn[index] = key;
			}
		}
		else if( !rowOut[index] || fDist < rowOutDist[index] )
		{
			rowOutDist[index] = fDist;
			rowOut[index] = key;
		}
	}

	// order: primary in range, secondary in range, primary out of range, secondary out of range; at each
	// step the closer of the best object and the best row (rows only while the match rule has made any)
	R().m_gxRowTarget = 0;
	for( Int step = 0; step < 4; ++step )
	{
		const Int k = step & 1;
		const Bool in = step < 2;
		Object *obj = in ? bestTargetInRange[k] : (bestTargetInRange[k] ? nullptr : bestTargetOutOfRange[k]);
		const Real objDist = obj ? (in ? closestDist[k] : closestOutsideRange[k]) : 0.0f;
		const UnsignedInt row = in ? rowIn[k] : (rowIn[k] ? 0 : rowOut[k]);
		const Real rowDist = in ? rowInDist[k] : rowOutDist[k];
		if( row && (!obj || rowDist < objDist) )
		{
			R().m_bestTargetID = INVALID_ID;
			R().m_gxRowTarget = row;
			R().m_inRange = in;
			return nullptr;
		}
		if( obj )
		{
			R().m_bestTargetID = obj->getID();
			R().m_inRange = in;
			return obj;
		}
	}

	//Utter failure -- nothing on the scope.
	R().m_bestTargetID = INVALID_ID;
	R().m_inRange = false;
	return nullptr;
}

// web port (match rule missileRows): fireWhenReady with a missile row as the tracked target
void PointDefenseLaserUpdate::gxFireAtRow()
{
	const PointDefenseLaserUpdateModuleData *data = getPointDefenseLaserUpdateModuleData();
	Object *me = getObject();
	const UnsignedInt key = R().m_gxRowTarget;
	Coord3D pos;
	Bool have = gxMissileRowFind( key, &pos, nullptr );
	if( have )
	{
		WeaponBonus bonus;
		bonus.clear();
		const Real fireRange = data->m_weaponTemplate->getAttackRange( bonus );
		const Real fDist = sqrt( sqr( pos.x - me->getPosition()->x ) + sqr( pos.y - me->getPosition()->y ) );
		if( fDist < fireRange )
			R().m_inRange = true;
		else if( R().m_inRange )
		{
			R().m_nextScanFrames = GameLogicRandomValue( 0, 3 );
			R().m_gxRowTarget = 0;
			if( !R().m_nextScanFrames )
			{
				scanClosestTarget();
				R().m_nextScanFrames = data->m_scanFrames;
				have = false;
			}
		}
		else
			R().m_inRange = false;
	}
	if( R().m_nextShotAvailableInFrames > 0 )
	{
		R().m_nextShotAvailableInFrames--;
		return;
	}
	WeaponTemplate *wt = data->m_weaponTemplate;
	if( wt && have && R().m_inRange && R().m_gxRowTarget == key )
	{
		WeaponBonus bonus;
		bonus.clear();
		Weapon* w = TheWeaponStore->allocateNewWeapon( wt, TERTIARY_WEAPON );
		w->loadAmmoNow( me );
		w->fireWeapon( me, &pos );	// the beam and fire FX; its damage at a point hits nothing
		deleteInstance(w);
		gxMissileRowDamage( key, wt->getPrimaryDamage( bonus ), wt->getDamageType(), wt->getDeathType(), me->getID() );
		R().m_nextShotAvailableInFrames = wt->getDelayBetweenShots( bonus );
		if( !gxMissileRowFind( key, nullptr, nullptr ) )
		{
			R().m_nextScanFrames = GameLogicRandomValue( 0, 3 );
			R().m_gxRowTarget = 0;
			if( !R().m_nextScanFrames )
			{
				scanClosestTarget();
				R().m_nextScanFrames = data->m_scanFrames;
			}
		}
	}
}


// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void PointDefenseLaserUpdate::crc( Xfer *xfer )
{

	// extend base class
	UpdateModule::crc( xfer );

}

// ------------------------------------------------------------------------------------------------
/** Xfer method
	* Version Info:
	* 1: Initial version */
// ------------------------------------------------------------------------------------------------
void PointDefenseLaserUpdate::xfer( Xfer *xfer )
{

	// version
	XferVersion currentVersion = 1;
	XferVersion version = currentVersion;
	xfer->xferVersion( &version, currentVersion );

	// extend base class
	UpdateModule::xfer( xfer );

	// best target ID
	xfer->xferObjectID( &R().m_bestTargetID );

	// in range
	xfer->xferBool( &R().m_inRange );

	// next scan frames
	xfer->xferInt( &R().m_nextScanFrames );

	// next shot available in frames
	xfer->xferInt( &R().m_nextShotAvailableInFrames );

}

// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void PointDefenseLaserUpdate::loadPostProcess()
{

	// extend base class
	UpdateModule::loadPostProcess();

}
