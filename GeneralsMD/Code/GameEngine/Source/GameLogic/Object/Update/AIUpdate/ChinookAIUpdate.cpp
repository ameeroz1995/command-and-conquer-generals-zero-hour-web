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

// ChinookAIUpdate.cpp //////////

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine
#include "Common/GxUnitStore.h"	// web port: switch words (rappelVec)
#include "Common/GxComponentPool.h"

#define DEFINE_VETERANCY_NAMES				// for TheVeterancyNames[]

#include "Common/ActionManager.h"
#include "Common/DrawModule.h"
#include "Common/GameState.h"
#include "Common/GameUtility.h"
#include "Common/GlobalData.h"
#include "Common/RandomValue.h"
#include "Common/Team.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "Common/Xfer.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "GameClient/Drawable.h"
#include "GameClient/GameClient.h"
#include "GameClient/ParticleSys.h"
#include "GameLogic/AIPathfind.h"
#include "GameLogic/Locomotor.h"
#include "GameLogic/Module/ContainModule.h"
#include "GameLogic/Module/ChinookAIUpdate.h"
#include "GameLogic/Module/PhysicsUpdate.h"
#include "GameLogic/PartitionManager.h"

const Real BIGNUM = 99999.0f;


//-------------------------------------------------------------------------------------------------
enum ChinookAIStateType CPP_11(: Int)
{
	// note that these must be distinct (numerically) from AIStateType. ick.
	ChinookAIStateType_FIRST = 1000,

	TAKING_OFF,
	LANDING,

	MOVE_TO_AND_LAND,

	MOVE_TO_AND_EVAC,
	LAND_AND_EVAC,
	EVAC_AND_TAKEOFF,

	MOVE_TO_AND_EVAC_AND_EXIT,
	LAND_AND_EVAC_AND_EXIT,
	EVAC_AND_EXIT,
	TAKEOFF_AND_EXIT,
	HEAD_OFF_MAP,

	MOVE_TO_COMBAT_DROP,
	DO_COMBAT_DROP,
	MOVE_TO_AND_EVAC_AND_EXIT_INIT
};


//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
static Real calcDistSqr(const Coord3D& a, const Coord3D& b)
{
	return sqr(a.x-b.x) + sqr(a.y-b.y) + sqr(a.z-b.z);
}

//-------------------------------------------------------------------------------------------------
static Object* getPotentialRappeller(Object* obj)
{
	const ContainedItemsList* items = obj->getContain() ? obj->getContain()->getContainedItemsList() : nullptr;
	if (items)
	{
		for (ContainedItemsList::const_iterator it = items->begin(); it != items->end(); ++it )
		{
			Object* rider = *it;
			if (rider->isKindOf(KINDOF_CAN_RAPPEL))
			{
				return rider;
			}
		}
	}
	return nullptr;
}

//----------------------------------------------------------------------------------------------------------
class ChinookEvacuateState : public State
{
	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE(ChinookEvacuateState, "ChinookEvacuateState")
protected:
	// snapshot interface	STUBBED - no member vars to save. jba.
	virtual void crc( Xfer *xfer ){};
	virtual void xfer( Xfer *xfer ){};
	virtual void loadPostProcess(){};
public:
	ChinookEvacuateState( StateMachine *machine ) : State( machine, "ChinookEvacuateState" ) { }

	StateReturnType onEnter()
	{
		Object* obj = getMachineOwner();
		if( obj->getContain() )
		{
			obj->getContain()->removeAllContained(FALSE);
		}
		obj->getTeam()->setActive();	// why? I don't know.
		return STATE_SUCCESS;
	}

	virtual StateReturnType update()
	{
		return STATE_SUCCESS;
	}
};
EMPTY_DTOR(ChinookEvacuateState)

//-------------------------------------------------------------------------------------------------
class ChinookHeadOffMapState :  public State
{
	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE(ChinookHeadOffMapState, "ChinookHeadOffMapState")
	//I'm outta here
protected:
	// snapshot interface	STUBBED - no member vars to save. jba.
	virtual void crc( Xfer *xfer ){};
	virtual void xfer( Xfer *xfer ){};
	virtual void loadPostProcess(){};
public:
	ChinookHeadOffMapState( StateMachine *machine ) : State( machine, "ChinookHeadOffMapState" ) {}

	StateReturnType onEnter() // Give move order out of town
	{
		Object *owner = getMachineOwner();
		ChinookAIUpdate* ai = (ChinookAIUpdate*)owner->getAIUpdateInterface();

		owner->setStatus( MAKE_OBJECT_STATUS_MASK( OBJECT_STATUS_RIDER8 ) );
		ai->aiMoveToPosition( ai->getOriginalPosition(), CMD_FROM_AI );
		ai->getCurLocomotor()->setAllowInvalidPosition(true);

		return STATE_CONTINUE;
	}

	StateReturnType update()
	{
		Object *owner = getMachineOwner();

		Region3D mapRegion;
		TheTerrainLogic->getExtentIncludingBorder( &mapRegion );
		if( !mapRegion.isInRegionNoZ( owner->getPosition() ) )
		{
			TheGameLogic->destroyObject(owner);
			return STATE_SUCCESS;
		}

		return STATE_CONTINUE;
	}

	void onExit()
	{
		Object *owner = getMachineOwner();
		owner->clearStatus( MAKE_OBJECT_STATUS_MASK( OBJECT_STATUS_RIDER8 ) );
	}
};
EMPTY_DTOR(ChinookHeadOffMapState)

//-------------------------------------------------------------------------------------------------
class ChinookTakeoffOrLandingState : public State
{
	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE(ChinookTakeoffOrLandingState, "ChinookTakeoffOrLandingState")
private:

protected:
	// snapshot interface
	virtual void crc( Xfer *xfer )
	{
		// empty
	}

	virtual void xfer( Xfer *xfer )
	{
		// version
		XferVersion currentVersion = 1;
		XferVersion version = currentVersion;
		xfer->xferVersion( &version, currentVersion );

		xfer->xferCoord3D(&R().destLoc);
		xfer->xferBool(&R().landing);
	}

	virtual void loadPostProcess()
	{
		// empty
	}

public:
	ChinookTakeoffOrLandingState( StateMachine *machine, Bool landing ) :  State( machine, "ChinookTakeoffOrLandingState" )
	{
		m_gxRow = GxComponentPool<GxState>::the().alloc();
		R().landing = landing;
		R().destLoc.zero();
	}

	virtual StateReturnType onEnter()
	{
		Object* obj = getMachineOwner();
		ChinookAIUpdate* ai = (ChinookAIUpdate*)obj->getAIUpdateInterface();

		ai->friend_setFlightStatus(R().landing ? CHINOOK_LANDING : CHINOOK_TAKING_OFF);

		if( R().landing )
		{
			// A chinook given transport duty loses his supplies.
			while( ai->loseOneBox() );
		}

		// kill any drift...
		obj->getPhysics()->scrubVelocity2D(0);

		ai->chooseLocomotorSet(LOCOMOTORSET_NORMAL);
		Locomotor* loco = ai->getCurLocomotor();
		loco->setUsePreciseZPos(true);
		loco->setUltraAccurate(true);

		R().destLoc = *obj->getPosition();
		const Bool onlyHealthyBridges = true;	// ignore dead bridges.
		PathfindLayerEnum layerAtDest = TheTerrainLogic->getHighestLayerForDestination(&R().destLoc, onlyHealthyBridges);
		R().destLoc.z = TheTerrainLogic->getLayerHeight(R().destLoc.x, R().destLoc.y, layerAtDest);
		if (R().landing)
		{
			Coord3D tmp;
			FindPositionOptions options;
			options.maxRadius = obj->getBoundingCircleRadius() * 100.0f;
			if (ThePartitionManager->findPositionAround(&R().destLoc, &options, &tmp))
			{
				R().destLoc = tmp;
				TheAI->pathfinder()->adjustToLandingDestination(obj, &R().destLoc);
			}
			// recalc, since it may have changed. note that findPositionAround() will ALWAYS
			// return a position on the ground proper, so if our initial search start pos was
			// above a bridge, this will put us below the bridge, which would be unfortunate.
			// so recheck to be sure. (note that the partitionmgr is 2d-only, so if it sez that
			// the position on the ground at that xy is clear, it will be clear for both the
			// ground proper and the bridge itself.) also note: don't call objectInteractsWithBridgeLayer(),
			// since it assumes that things that aren't close in z shouldn't interact.
			tmp = R().destLoc;
			tmp.z = obj->getPosition()->z;
			layerAtDest = TheTerrainLogic->getHighestLayerForDestination(&tmp, onlyHealthyBridges);
			R().destLoc.z = TheTerrainLogic->getLayerHeight(R().destLoc.x, R().destLoc.y, layerAtDest);
			obj->setLayer(layerAtDest);
		}
		else
		{
			R().destLoc.z += loco->getPreferredHeight();
			obj->setLayer(LAYER_GROUND);
		}

		return STATE_CONTINUE;
	}

	virtual StateReturnType update()
	{
		Object* obj = getMachineOwner();
		if (obj->isEffectivelyDead())
			return STATE_FAILURE;

		ChinookAIUpdate* ai = (ChinookAIUpdate*)obj->getAIUpdateInterface();

		ai->setLocomotorGoalPositionExplicit(R().destLoc);

		const Real THRESH = 3.0f;
		const Real THRESH_SQR = THRESH*THRESH;
		if (calcDistSqr(*obj->getPosition(), R().destLoc) <= THRESH_SQR)
			return STATE_SUCCESS;

		return STATE_CONTINUE;
	}

	virtual void onExit( StateExitType status )
	{
		Object* obj = getMachineOwner();
		ChinookAIUpdate* ai = (ChinookAIUpdate*)obj->getAIUpdateInterface();

		ai->friend_setFlightStatus(R().landing ? CHINOOK_LANDED : CHINOOK_FLYING);

		// Paranoia checks - sometimes onExit is called when we are
		// shutting down, and not all pieces are valid.  CurLocomotor
		// is definitely null in some cases. jba.
		Locomotor* loco = ai->getCurLocomotor();
		if (loco)
		{
			loco->setUsePreciseZPos(false);
			loco->setUltraAccurate(false);
			// don't restore lift if dead -- this may fight with JetSlowDeathBehavior!
			if (!obj->isEffectivelyDead())
				loco->setMaxLift(BIGNUM);
		}

		if (R().landing)
		{
			ai->chooseLocomotorSet(LOCOMOTORSET_TAXIING);
		}
		else
		{
			// when takeoff is complete, always go back to layer-ground, rather than
			// some bridge layer.
			obj->setLayer(LAYER_GROUND);
		}


	}

public:
	// web port (round 5, units are pure data): the per-unit state is a row of GxComponentPool<GxState>;
	// this module object is the facade (INI, xfer, crc) holding its row handle.
	struct GxState
	{
		Coord3D destLoc;
		Bool landing;
	};
	GxState &R() const;
private:
	int m_gxRow;
};
inline ChinookTakeoffOrLandingState::GxState &ChinookTakeoffOrLandingState::R() const { return GxComponentPool<GxState>::the()[m_gxRow]; }
ChinookTakeoffOrLandingState::~ChinookTakeoffOrLandingState()
{
	GxComponentPool<GxState>::the().release(m_gxRow);
}

//-------------------------------------------------------------------------------------------------
class ChinookCombatDropState : public State
{
	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE(ChinookCombatDropState, "ChinookCombatDropState")

private:

	struct RopeInfo
	{
		Drawable*								ropeDrawable;
		DrawableID							ropeID;	// used only during save-load process
		Matrix3D								dropStartMtx;
		Real										ropeSpeed;
		Real										ropeLen;
		Real										ropeLenMax;
		UnsignedInt							nextDropTime;
		std::list<ObjectID>			rappellerIDs;
		std::vector<ObjectID>		gxRappellerVec;	// web port (rappelVec, ninth word bit 4): the same list as a vector, used when gxVec
		Bool										gxVec = false;	// rappelVec: picked when the rope is made, kept for its life
		template <class F> void gxIds(F f) { if (gxVec) f(gxRappellerVec); else f(rappellerIDs); }
	};

	void removeDoneRappellers()
	{
		for (std::vector<RopeInfo>::iterator it = R().ropes.begin(); it != R().ropes.end(); ++it)
		{
			it->gxIds([&](auto &gxL) {	// web port: rappelVec
			for (auto oit = gxL.begin(); oit != gxL.end(); )
			{
				Object* rappeller = TheGameLogic->findObjectByID(*oit);
#if RETAIL_COMPATIBLE_CRC
				if (rappeller == nullptr || rappeller->isEffectivelyDead() || !rappeller->isAboveTerrain())
#else
				if (rappeller == nullptr || rappeller->isEffectivelyDead() || !rappeller->isAboveTerrain() || rappeller->isContained())
#endif
				{
					oit = gxL.erase(oit);
				}
				else
				{
					++oit;
				}
			}
			});
		}
	}

	static void initRopeParms(Drawable* rope, Real length, Real width, const RGBColor& color, Real wobbleLen, Real wobbleAmp, Real wobbleRate)
	{
		RopeDrawInterface* tdi = nullptr;
		for (DrawModule** d = rope->getDrawModules(); *d; ++d)
		{
			if ((tdi = (*d)->getRopeDrawInterface()) != nullptr)
			{
				tdi->initRopeParms(length, width, color, wobbleLen, wobbleAmp, wobbleRate);
			}
		}
	}

	static void setRopeCurLen(Drawable* rope, Real length)
	{
		RopeDrawInterface* tdi = nullptr;
		for (DrawModule** d = rope->getDrawModules(); *d; ++d)
		{
			if ((tdi = (*d)->getRopeDrawInterface()) != nullptr)
			{
				tdi->setRopeCurLen(length);
			}
		}
	}

	static void setRopeSpeed(Drawable* rope, Real curSpeed, Real maxSpeed, Real accel)
	{
		RopeDrawInterface* tdi = nullptr;
		for (DrawModule** d = rope->getDrawModules(); *d; ++d)
		{
			if ((tdi = (*d)->getRopeDrawInterface()) != nullptr)
			{
				tdi->setRopeSpeed(curSpeed, maxSpeed, accel);
			}
		}
	}

protected:
	// snapshot interface
	virtual void crc( Xfer *xfer )
	{
		// empty
	}

	virtual void xfer( Xfer *xfer )
	{
		// version
		const XferVersion currentVersion = 2;
		XferVersion version = currentVersion;
		xfer->xferVersion( &version, currentVersion );

		Int numRopes = R().ropes.size();
		xfer->xferInt(&numRopes);

		if (version >= 2)
		{
			if (xfer->getXferMode() == XFER_LOAD)
			{
				if (!R().ropes.empty())
				{
					DEBUG_CRASH(( "ChinookCombatDropState - ropes should be empty" ));
					throw SC_INVALID_DATA;
				}
				R().ropes.resize(numRopes);
			}

			for (Int i = 0; i < numRopes; ++i)
			{
				RopeInfo info;
				if (xfer->getXferMode() == XFER_SAVE)
				{
					info = R().ropes[i];
					// always overwrite this, since it's probably stale
					info.ropeID = info.ropeDrawable ? info.ropeDrawable->getID() : INVALID_DRAWABLE_ID;
				}
				xfer->xferDrawableID(&info.ropeID);
				xfer->xferMatrix3D(&info.dropStartMtx);
				xfer->xferReal(&info.ropeSpeed);
				xfer->xferReal(&info.ropeLen);
				xfer->xferReal(&info.ropeLenMax);
				xfer->xferUnsignedInt(&info.nextDropTime);
				if (info.gxVec)	// web port: rappelVec: saved as the same list
				{
					if (xfer->getXferMode() != XFER_LOAD)
						info.rappellerIDs.assign(info.gxRappellerVec.begin(), info.gxRappellerVec.end());
					xfer->xferSTLObjectIDList(&info.rappellerIDs);
					info.gxRappellerVec.assign(info.rappellerIDs.begin(), info.rappellerIDs.end());
					info.rappellerIDs.clear();
				}
				else
				xfer->xferSTLObjectIDList(&info.rappellerIDs);
				if (xfer->getXferMode() == XFER_LOAD)
				{
					info.ropeDrawable = nullptr;	// filled in via loadPostProcess
					R().ropes[i] = info;
				}
			}
		}
	}

	virtual void loadPostProcess()
	{
		for (std::vector<RopeInfo>::iterator it = R().ropes.begin(); it != R().ropes.end(); ++it)
		{
			it->ropeDrawable = TheGameClient->findDrawableByID(it->ropeID);
			// always nuke this, since we're done with it till we save/load again
			it->ropeID = INVALID_DRAWABLE_ID;
		}
	}

public:
	ChinookCombatDropState( StateMachine *machine ): State( machine, "ChinookCombatDropState" ) {
		m_gxRow = GxComponentPool<GxState>::the().alloc(); }

	// --------------
	virtual StateReturnType onEnter()
	{
		Object* obj = getMachineOwner();
		Drawable* draw = obj->getDrawable();
		if (draw == nullptr)
			return STATE_FAILURE;

		ChinookAIUpdate* ai = (ChinookAIUpdate*)obj->getAIUpdateInterface();
		const ChinookAIUpdateModuleData* d = ai->friend_getData();

		obj->setDisabled( DISABLED_HELD );
		ai->friend_setFlightStatus(CHINOOK_DOING_COMBAT_DROP);

		// A chinook given combat drop duty also loses his supplies.
		while( ai->loseOneBox() );

		UnsignedInt now = TheGameLogic->getFrame();

		const ThingTemplate* ropeTmpl = TheThingFactory->findTemplate(d->m_ropeName);

		const Int MAX_BONES = 32;
    Coord3D ropePos[MAX_BONES];
    Matrix3D dropMtx[MAX_BONES];

		Int ropeCount = draw->getPristineBonePositions("RopeStart", 1, ropePos, nullptr, MAX_BONES);
		Int dropCount = draw->getPristineBonePositions("RopeEnd", 1, nullptr, dropMtx, MAX_BONES);

		Int numRopes = d->m_numRopes;
		if (numRopes > ropeCount) numRopes = ropeCount;
		if (numRopes > dropCount) numRopes = dropCount;
		if (numRopes <= 0)
			return STATE_FAILURE;

		R().ropes.clear();
		for (Int i = 0; i < numRopes; ++i)
		{
			RopeInfo info;

			obj->convertBonePosToWorldPos( nullptr, &dropMtx[i], nullptr, &info.dropStartMtx );

			info.ropeDrawable = ropeTmpl ? TheThingFactory->newDrawable(ropeTmpl) : nullptr;
			if (info.ropeDrawable)
			{
				obj->convertBonePosToWorldPos( &ropePos[i], nullptr, &ropePos[i], nullptr );
				info.ropeDrawable->setPosition(&ropePos[i]);
				info.ropeSpeed = 0.0f;
				info.ropeLen = 1.0f;

				const Bool onlyHealthyBridges = true;	// ignore dead bridges.
				PathfindLayerEnum layerAtDest = TheTerrainLogic->getHighestLayerForDestination(&ropePos[i], onlyHealthyBridges);

				info.ropeLenMax = ropePos[i].z - TheTerrainLogic->getLayerHeight(ropePos[i].x, ropePos[i].y, layerAtDest) - d->m_ropeFinalHeight;

				initRopeParms(info.ropeDrawable, info.ropeLenMax, d->m_ropeWidth, d->m_ropeColor, d->m_ropeWobbleLen, d->m_ropeWobbleAmp, d->m_ropeWobbleRate);
			}

			info.nextDropTime = now + GameLogicRandomValue(d->m_perRopeDelayMin, d->m_perRopeDelayMax) - d->m_perRopeDelayMin;
			info.rappellerIDs.clear();
			info.gxRappellerVec.clear();
			info.gxVec = (GLES3_Page_Switches9() & 16) != 0;	// web port: rappelVec (ninth word bit 4), for this rope's life

			R().ropes.push_back(info);
		}

		return STATE_CONTINUE;
	}

	// --------------
	virtual StateReturnType update()
	{
		Object* obj = getMachineOwner();
		ChinookAIUpdate* ai = (ChinookAIUpdate*)obj->getAIUpdateInterface();
		const ChinookAIUpdateModuleData* d = ai->friend_getData();

		if (obj->isEffectivelyDead())
		{
			return STATE_FAILURE;
		}

		// first, eliminate "done" rappellers
		removeDoneRappellers();

		UnsignedInt now = TheGameLogic->getFrame();

		// ok, now check each rope: if it's empty, or we're at the next drop time, spawn a new rappeller
		Int numRopesInUse = 0;
		for (std::vector<RopeInfo>::iterator it = R().ropes.begin(); it != R().ropes.end(); ++it)
		{
			if (it->ropeLen < it->ropeLenMax)
			{
				it->ropeSpeed += fabs(TheGlobalData->m_gravity);
				if (it->ropeSpeed > d->m_ropeDropSpeed)
					it->ropeSpeed = d->m_ropeDropSpeed;
				it->ropeLen += it->ropeSpeed;
				setRopeCurLen(it->ropeDrawable, it->ropeLen);
				if (d->m_waitForRopesToDrop)
				{
					// can't use this rope till it's dropped all the way
					++it->nextDropTime;
					continue;
				}
			}

			if (now >= it->nextDropTime)
			{
				Object* rappeller = getPotentialRappeller(obj);
				if (rappeller != nullptr)
				{
#if RETAIL_COMPATIBLE_CRC
					ExitInterface *exitInterface = obj->getObjectExitInterface();
					ExitDoorType exitDoor = exitInterface ? exitInterface->reserveDoorForExit(rappeller->getTemplate(), rappeller) : DOOR_NONE_AVAILABLE;
					if(exitDoor != DOOR_NONE_AVAILABLE)
					{
						exitInterface->exitObjectViaDoor(rappeller, exitDoor);
					}
					else
					{
						DEBUG_CRASH(("rappeller is not free to exit... what?"));
					}
#else
					// TheSuperHackers @bugfix 03/01/2026 Bypass door reservation as rappellers are always
					// expected to be free to exit. This avoids prior rappel conditions in getAiFreeToExit
					// from allowing rappellers to be freely 'dropped' from the Chinook during this state.
					if (ExitInterface* exitInterface = obj->getObjectExitInterface())
					{
						exitInterface->exitObjectViaDoor(rappeller, DOOR_1);
					}
#endif

					rappeller->setTransformMatrix(&it->dropStartMtx);

					AIUpdateInterface* rappellerAI = rappeller ? rappeller->getAIUpdateInterface() : nullptr;
					if (rappellerAI)
					{
						rappellerAI->setDesiredSpeed(d->m_rappelSpeed);
						rappellerAI->aiRappelInto(getMachineGoalObject(), *getMachineGoalPosition(), CMD_FROM_AI);
					}

					it->gxIds([&](auto &gxL) { gxL.push_back(rappeller->getID()); });	// web port: rappelVec

					it->nextDropTime = now + GameLogicRandomValue(d->m_perRopeDelayMin, d->m_perRopeDelayMax);
				}
			}

			Bool gxAny = false;
			it->gxIds([&](auto &gxL) { gxAny = !gxL.empty(); });	// web port: rappelVec
			if (gxAny)
			{
				++numRopesInUse;
			}
		}

		if (numRopesInUse == 0 && getPotentialRappeller(obj) == nullptr)
		{
			// we're done!
			return STATE_SUCCESS;
		}

		return STATE_CONTINUE;
	}

	// --------------
	virtual void onExit( StateExitType status )
	{
		Object* obj = getMachineOwner();
		ChinookAIUpdate* ai = (ChinookAIUpdate*)obj->getAIUpdateInterface();
		const ChinookAIUpdateModuleData* d = ai->friend_getData();

		obj->clearDisabled( DISABLED_HELD );
		ai->friend_setFlightStatus(CHINOOK_FLYING);

		if (obj->isEffectivelyDead())
		{
			// oops. drop the rangers.
			for (std::vector<RopeInfo>::iterator it = R().ropes.begin(); it != R().ropes.end(); ++it)
			{
				it->gxIds([&](auto &gxL) {	// web port: rappelVec
				for (auto oit = gxL.begin(); oit != gxL.end(); ++oit)
				{
					Object* rappeller = TheGameLogic->findObjectByID(*oit);
					AIUpdateInterface* rappellerAI = rappeller ? rappeller->getAIUpdateInterface() : nullptr;
					if (rappellerAI != nullptr)
					{
						rappellerAI->aiIdle(CMD_FROM_AI);
					}
				}
				});
			}
		}

		UnsignedInt now = TheGameLogic->getFrame();
		for (size_t i = 0; i < R().ropes.size(); ++i)
		{
			if (R().ropes[i].ropeDrawable)
			{
				const UnsignedInt ROPE_EXPIRATION_TIME = LOGICFRAMES_PER_SECOND * 5;
				const Real initialSpeed = TheGlobalData->m_gravity * 30;	// give it a little kick
				setRopeSpeed(R().ropes[i].ropeDrawable, initialSpeed, d->m_ropeDropSpeed, TheGlobalData->m_gravity);
				R().ropes[i].ropeDrawable->setExpirationDate(now + ROPE_EXPIRATION_TIME);
				R().ropes[i].ropeDrawable = nullptr; // we're done with it, so null it so we won't save it
			}
		}

		R().ropes.clear();
	}

public:
	// web port (round 5, units are pure data): the per-unit state is a row of GxComponentPool<GxState>;
	// this module object is the facade (INI, xfer, crc) holding its row handle.
	struct GxState
	{
		std::vector<RopeInfo> ropes;
	};
	GxState &R() const;
private:
	int m_gxRow;
};
inline ChinookCombatDropState::GxState &ChinookCombatDropState::R() const { return GxComponentPool<GxState>::the()[m_gxRow]; }
ChinookCombatDropState::~ChinookCombatDropState()
{
	GxComponentPool<GxState>::the().release(m_gxRow);
}

//-----------------------------------------------------------------------------------------------------------
/**
 * Move to the GoalPosition, or GoalObject.
 */
class ChinookMoveToBldgState : public AIMoveToState
{
	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE(ChinookMoveToBldgState, "ChinookMoveToBldgState")
private:
protected:
	// snapshot interface
	virtual void crc( Xfer *xfer )
	{
		// empty
	}

	virtual void xfer( Xfer *xfer )
	{
		// version
		XferVersion currentVersion = 1;
		XferVersion version = currentVersion;
		xfer->xferVersion( &version, currentVersion );

		xfer->xferReal(&R().oldPreferredHeight);
		xfer->xferReal(&R().newPreferredHeight);
		xfer->xferReal(&R().destZ);
	}

	virtual void loadPostProcess()
	{
		// empty
	}

public:
	ChinookMoveToBldgState( StateMachine *machine ): AIMoveToState( machine ) {
		m_gxRow = GxComponentPool<GxState>::the().alloc(); }

	virtual StateReturnType onEnter()
	{
		Object* obj = getMachineOwner();
		ChinookAIUpdate* ai = (ChinookAIUpdate*)obj->getAIUpdateInterface();
		const ChinookAIUpdateModuleData* d = ai->friend_getData();
		Locomotor* loco = ai->getCurLocomotor();
		loco->setUltraAccurate(true);
		R().oldPreferredHeight = loco->getPreferredHeight();
		R().newPreferredHeight = R().oldPreferredHeight;

		const Coord3D* destPos;
		Object* bldg = getMachineGoalObject();
		if (bldg != nullptr && !bldg->isEffectivelyDead() && bldg->isKindOf(KINDOF_STRUCTURE))
		{
			destPos = bldg->getPosition();
			R().newPreferredHeight = bldg->getGeometryInfo().getMaxHeightAbovePosition() + d->m_minDropHeight;
			if (R().newPreferredHeight < R().oldPreferredHeight)
				R().newPreferredHeight = R().oldPreferredHeight;
		}
		else
		{
			destPos = getMachineGoalPosition();
		}

		loco->setPreferredHeight(R().newPreferredHeight);

		R().destZ = TheTerrainLogic->getGroundHeight(destPos->x, destPos->y) + R().newPreferredHeight;

		return AIMoveToState::onEnter();
	}

	virtual StateReturnType update()
	{
		Object* obj = getMachineOwner();

		// the normal moveto state will bail when 2d pos matches; we need z, too
		StateReturnType status = AIMoveToState::update();

		const Real THRESH = 3.0f;
		if (status != STATE_CONTINUE && fabs(obj->getPosition()->z - R().destZ) > THRESH)
			status = STATE_CONTINUE;

		return status;
	}

	virtual void onExit( StateExitType status )
	{
		Object* obj = getMachineOwner();
		ChinookAIUpdate* ai = (ChinookAIUpdate*)obj->getAIUpdateInterface();
		Locomotor* loco = ai->getCurLocomotor();
		loco->setPreferredHeight(R().oldPreferredHeight);
		loco->setUltraAccurate(false);
		AIMoveToState::onExit(status);
	}

public:
	// web port (round 5, units are pure data): the per-unit state is a row of GxComponentPool<GxState>;
	// this module object is the facade (INI, xfer, crc) holding its row handle.
	struct GxState
	{
		Real oldPreferredHeight;
		Real newPreferredHeight;
		Real destZ;
	};
	GxState &R() const;
private:
	int m_gxRow;
};
inline ChinookMoveToBldgState::GxState &ChinookMoveToBldgState::R() const { return GxComponentPool<GxState>::the()[m_gxRow]; }
ChinookMoveToBldgState::~ChinookMoveToBldgState()
{
	GxComponentPool<GxState>::the().release(m_gxRow);
}

//-----------------------------------------------------------------------------------------------------------
/**
 * Store the original position we are assigned to for exit.
 */
class ChinookRecordCreationState : public State
{
	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE(ChinookRecordCreationState, "ChinookRecordCreationState")
protected:
	// snapshot interface
	virtual void crc( Xfer *xfer )
	{
		// empty
	}

	virtual void xfer( Xfer *xfer )
	{
		// version
		XferVersion currentVersion = 1;
		XferVersion version = currentVersion;
		xfer->xferVersion( &version, currentVersion );
	}

	virtual void loadPostProcess()
	{
		// empty
	}

public:
	ChinookRecordCreationState( StateMachine *machine ): State( machine, "ChinookRecordCreationState" ) { }

	virtual StateReturnType onEnter()
	{
		Object* obj = getMachineOwner();
		ChinookAIUpdate* ai = (ChinookAIUpdate*)obj->getAIUpdateInterface();
		if( ai )
		{
			ai->recordOriginalPosition( *obj->getPosition() );
		}
		return STATE_SUCCESS;
	}

	virtual StateReturnType update()
	{
		return STATE_SUCCESS;
	}

};
EMPTY_DTOR(ChinookRecordCreationState)


//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
class ChinookAIStateMachine : public AIStateMachine
{
	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE( ChinookAIStateMachine, "ChinookAIStateMachine" );

public:
	ChinookAIStateMachine( Object *owner, AsciiString name );

};

//-------------------------------------------------------------------------------------------------
ChinookAIStateMachine::ChinookAIStateMachine(Object *owner, AsciiString name) : AIStateMachine(owner, name)
{
	defineState( TAKING_OFF, newInstance(ChinookTakeoffOrLandingState)( this, false ), AI_IDLE, AI_IDLE );
	defineState( LANDING, newInstance(ChinookTakeoffOrLandingState)( this, true ), AI_IDLE, AI_IDLE );
	defineState( MOVE_TO_COMBAT_DROP, newInstance(ChinookMoveToBldgState)( this ), DO_COMBAT_DROP, AI_IDLE );
	defineState( DO_COMBAT_DROP, newInstance(ChinookCombatDropState)( this ), AI_IDLE, AI_IDLE );

	defineState( MOVE_TO_AND_LAND, newInstance(AIMoveToState)( this ), LANDING, AI_IDLE );

	defineState( MOVE_TO_AND_EVAC, newInstance(AIMoveToState)( this ), LAND_AND_EVAC, AI_IDLE );
	defineState( LAND_AND_EVAC, newInstance(ChinookTakeoffOrLandingState)( this, true ), EVAC_AND_TAKEOFF, AI_IDLE );
	defineState( EVAC_AND_TAKEOFF, newInstance(ChinookEvacuateState)( this ), TAKING_OFF, AI_IDLE );

	defineState( MOVE_TO_AND_EVAC_AND_EXIT_INIT, newInstance(ChinookRecordCreationState)( this ), MOVE_TO_AND_EVAC_AND_EXIT, AI_IDLE );
	defineState( MOVE_TO_AND_EVAC_AND_EXIT, newInstance(AIMoveToState)( this ), LAND_AND_EVAC_AND_EXIT, AI_IDLE );
	defineState( LAND_AND_EVAC_AND_EXIT, newInstance(ChinookTakeoffOrLandingState)( this, true ), EVAC_AND_EXIT, AI_IDLE );
	defineState( EVAC_AND_EXIT, newInstance(ChinookEvacuateState)( this ), TAKEOFF_AND_EXIT, AI_IDLE );
	defineState( TAKEOFF_AND_EXIT, newInstance(ChinookTakeoffOrLandingState)( this, false ), HEAD_OFF_MAP, AI_IDLE );
	defineState( HEAD_OFF_MAP, newInstance(ChinookHeadOffMapState)( this ), AI_IDLE, AI_IDLE );
}

//-------------------------------------------------------------------------------------------------
ChinookAIStateMachine::~ChinookAIStateMachine()
{
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
ChinookAIUpdateModuleData::ChinookAIUpdateModuleData()
{
	m_numRopes = 4;
	m_ropeWidth = 0.5f;
	m_ropeColor.red = 0.9f;
	m_ropeColor.green = 0.8f;
	m_ropeColor.blue = 0.7f;
	m_perRopeDelayMin = 0x7fffffff;
	m_perRopeDelayMax = 0x7fffffff;
	m_ropeName = "GenericRope";
	m_waitForRopesToDrop = true;
	m_minDropHeight = 30.0f;
	m_ropeFinalHeight = 0.0f;
	m_ropeDropSpeed = 1e10f;		// um, fast.
	m_rappelSpeed = fabs(TheGlobalData->m_gravity) * LOGICFRAMES_PER_SECOND * 0.5f;
	m_ropeWobbleLen = 10.0f;
	m_ropeWobbleAmp = 1.0f;
	m_ropeWobbleRate = 0.1f;
  m_rotorWashParticleSystem.clear();
	m_upgradedSupplyBoost = 0;
}

//-------------------------------------------------------------------------------------------------
/*static*/ void ChinookAIUpdateModuleData::buildFieldParse(MultiIniFieldParse& p)
{
  SupplyTruckAIUpdateModuleData::buildFieldParse(p);

	static const FieldParse dataFieldParse[] =
	{
		{ "RappelSpeed", INI::parseVelocityReal, 0, offsetof(ChinookAIUpdateModuleData, m_rappelSpeed) },
		{ "RopeDropSpeed", INI::parseVelocityReal, 0, offsetof(ChinookAIUpdateModuleData, m_ropeDropSpeed) },
		{ "RopeName", INI::parseAsciiString, 0, offsetof(ChinookAIUpdateModuleData, m_ropeName) },
		{ "RopeFinalHeight", INI::parseReal, 0, offsetof(ChinookAIUpdateModuleData, m_ropeFinalHeight) },
		{ "RopeWidth", INI::parseReal, 0, offsetof(ChinookAIUpdateModuleData, m_ropeWidth) },
		{ "RopeWobbleLen", INI::parseReal, 0, offsetof(ChinookAIUpdateModuleData, m_ropeWobbleLen) },
		{ "RopeWobbleAmplitude", INI::parseReal, 0, offsetof(ChinookAIUpdateModuleData, m_ropeWobbleAmp) },
		{ "RopeWobbleRate", INI::parseAngularVelocityReal, 0, offsetof(ChinookAIUpdateModuleData, m_ropeWobbleRate) },
		{ "RopeColor", INI::parseRGBColor, 0, offsetof(ChinookAIUpdateModuleData, m_ropeColor) },
		{ "NumRopes", INI::parseUnsignedInt, 0, offsetof(ChinookAIUpdateModuleData, m_numRopes) },
		{ "PerRopeDelayMin", INI::parseDurationUnsignedInt, 0, offsetof(ChinookAIUpdateModuleData, m_perRopeDelayMin) },
		{ "PerRopeDelayMax", INI::parseDurationUnsignedInt, 0, offsetof(ChinookAIUpdateModuleData, m_perRopeDelayMax) },
		{ "MinDropHeight", INI::parseReal, 0, offsetof(ChinookAIUpdateModuleData, m_minDropHeight) },
		{ "WaitForRopesToDrop", INI::parseBool, 0, offsetof(ChinookAIUpdateModuleData, m_waitForRopesToDrop) },
		{ "RotorWashParticleSystem", INI::parseAsciiString,	nullptr, offsetof( ChinookAIUpdateModuleData, m_rotorWashParticleSystem ) },
		{ "UpgradedSupplyBoost", INI::parseInt, nullptr, offsetof( ChinookAIUpdateModuleData, m_upgradedSupplyBoost) },

		{ 0, 0, 0, 0 }
	};
  p.add(dataFieldParse);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
AIStateMachine* ChinookAIUpdate::makeStateMachine()
{
	return newInstance(ChinookAIStateMachine)( getObject(), "ChinookAIStateMachine");
}

//-------------------------------------------------------------------------------------------------
ChinookAIUpdate::ChinookAIUpdate( Thing *thing, const ModuleData* moduleData ) : SupplyTruckAIUpdate( thing, moduleData )
{
	m_gxRow = GxComponentPool<GxState>::the().alloc();
	R().hasPendingCommand = false;
	R().flightStatus = CHINOOK_FLYING;	// yep, that's right, even if we start "on ground"
	R().airfieldForHealing = INVALID_ID;
	R().originalPos.zero();
}

//-------------------------------------------------------------------------------------------------
ChinookAIUpdate::~ChinookAIUpdate()
{
	GxComponentPool<GxState>::the().release(m_gxRow);

}

//-------------------------------------------------------------------------------------------------
static ParkingPlaceBehaviorInterface* getPP(ObjectID id)
{
	Object* airfield = TheGameLogic->findObjectByID( id );
	if (airfield == nullptr || airfield->isEffectivelyDead() || !airfield->isKindOf(KINDOF_FS_AIRFIELD))
		return nullptr;

	ParkingPlaceBehaviorInterface* pp = nullptr;
	for (BehaviorModule** i = airfield->getBehaviorModules(); *i; ++i)
	{
		if ((pp = (*i)->getParkingPlaceBehaviorInterface()) != nullptr)
			break;
	}

	return pp;
}

//-------------------------------------------------------------------------------------------------
void ChinookAIUpdate::setAirfieldForHealing(ObjectID id)
{
	// make sure we de-register with current one, if any
	if (R().airfieldForHealing != INVALID_ID && R().airfieldForHealing != id)
	{
		ParkingPlaceBehaviorInterface* pp = getPP(R().airfieldForHealing);
		if (pp != nullptr)
		{
			pp->setHealee(getObject(), false);
		}
	}
	R().airfieldForHealing = id;
}

//-------------------------------------------------------------------------------------------------
Bool ChinookAIUpdate::isIdle() const
{
	// we need to do this because we enter an idle state briefly between takeoff/landing in these cases,
	// but scripting relies on us never claiming to be "idle"...
	if (R().hasPendingCommand)
		return false;

	Bool result = SupplyTruckAIUpdate::isIdle();

	if (result && R().flightStatus == CHINOOK_LANDED)
	{
		// ditto: if we are waiting to disgorge some folks, we aren't 'idle'
		ContainModuleInterface* contain = getObject()->getContain();
		if (contain && contain->hasObjectsWantingToEnterOrExit())
			result = false;
	}

	return result;
}

//-------------------------------------------------------------------------------------------------
Bool ChinookAIUpdate::isCurrentlyFerryingSupplies() const
{
	return SupplyTruckAIUpdate::isCurrentlyFerryingSupplies();
}

//-------------------------------------------------------------------------------------------------
Bool ChinookAIUpdate::isAvailableForSupplying() const
{
	if (!SupplyTruckAIUpdate::isAvailableForSupplying())
		return false;

	ContainModuleInterface* contain = getObject()->getContain();
	if( !contain || contain->hasObjectsWantingToEnterOrExit() || contain->getContainCount() || contain->isSpecialOverlordStyleContainer())
		return false;

	return true;
}

//-------------------------------------------------------------------------------------------------
Bool ChinookAIUpdate::isAllowedToAdjustDestination() const
{
	if (R().flightStatus == CHINOOK_LANDED)
		return false;

	if( getCurLocomotor()->isInvalidPositionAllowed() )
	{
		return FALSE;
	}

	return SupplyTruckAIUpdate::isAllowedToAdjustDestination();
}

//-------------------------------------------------------------------------------------------------
ObjectID ChinookAIUpdate::getBuildingToNotPathAround() const
{
	if (getAIStateType() == MOVE_TO_COMBAT_DROP || getAIStateType() == DO_COMBAT_DROP)
	{
		const Object* goalObj = getStateMachine()->getGoalObject();
		if (goalObj)
			return goalObj->getID();
	}

	return INVALID_ID;
}

//-------------------------------------------------------------------------------------------------
AIFreeToExitType ChinookAIUpdate::getAiFreeToExit(const Object* exiter) const
{
#if RETAIL_COMPATIBLE_CRC
	 if (R().flightStatus == CHINOOK_LANDED
				|| (R().flightStatus == CHINOOK_DOING_COMBAT_DROP && exiter->isKindOf(KINDOF_CAN_RAPPEL)))
#else
	if (R().flightStatus == CHINOOK_LANDED)
#endif
		return FREE_TO_EXIT;

	return WAIT_TO_EXIT;
}

//-------------------------------------------------------------------------------------------------
Bool ChinookAIUpdate::chooseLocomotorSet(LocomotorSetType wst)
{
	if (R().flightStatus == CHINOOK_LANDED)
		wst = LOCOMOTORSET_TAXIING;
	return SupplyTruckAIUpdate::chooseLocomotorSet(wst);
}

//-------------------------------------------------------------------------------------------------
// web port (round 5 addendum): the chinook kernels. Pure: read their arguments and the row
// (flightStatus, hasPendingCommand, airfieldForHealing); write nothing.
// Healed: landed on a pad, nothing pending, fully healed (and no passengers waiting): take off.
static Bool gxChinookHealedKernel(const ChinookAIUpdate::GxState &r, Bool blockedByPassengers, Bool healed)
{
	return r.flightStatus == CHINOOK_LANDED && !blockedByPassengers && !r.hasPendingCommand && healed;
}

// Idle: run the pending command, land for passengers, or take off when nobody is waiting.
enum GxChinookOp { GXCHINOOK_NONE, GXCHINOOK_PENDING, GXCHINOOK_LAND, GXCHINOOK_TAKE_OFF };
static GxChinookOp gxChinookIdleKernel(const ChinookAIUpdate::GxState &r, Bool waitingToEnterOrExit)
{
	if (r.hasPendingCommand)
		return GXCHINOOK_PENDING;
	if (waitingToEnterOrExit && r.flightStatus != CHINOOK_LANDED)
		return GXCHINOOK_LAND;
	if (!waitingToEnterOrExit && r.flightStatus == CHINOOK_LANDED && r.airfieldForHealing == INVALID_ID)
		return GXCHINOOK_TAKE_OFF;
	return GXCHINOOK_NONE;
}

UpdateSleepTime ChinookAIUpdate::update()
{
	ParkingPlaceBehaviorInterface* pp = getPP(R().airfieldForHealing);
	const ContainModuleInterface* contain = getObject()->getContain();
	const Bool waitingToEnterOrExit = contain && contain->hasObjectsWantingToEnterOrExit();

	// web port (round 5 addendum): gather, the kernel decides, apply (healing pad, flight state)
	if (pp != nullptr)
	{
		const Bool healed = getObject()->getBodyModule()->getHealth() == getObject()->getBodyModule()->getMaxHealth();
		Bool blockedByPassengers = FALSE;
#if !RETAIL_COMPATIBLE_CRC
		// TheSuperHackers @bugfix Stubbjax 03/11/2025 Prevent Chinooks from taking off while there are still units wanting to enter or exit.
		blockedByPassengers = waitingToEnterOrExit;
#endif
		if (gxChinookHealedKernel(R(), blockedByPassengers, healed))
		{
			// we're completely healed, so take off again
			pp->setHealee(getObject(), false);
			setMyState(TAKING_OFF, nullptr, nullptr, CMD_FROM_AI);
		}
		else
		{
			pp->setHealee(getObject(), R().flightStatus == CHINOOK_LANDED);
		}
	}
	else
	{
		setAirfieldForHealing(INVALID_ID);
	}



	// have to call our parent's isIdle, because we override it to never return true
	// when we have a pending command...
	if( contain )
	{
	  if (SupplyTruckAIUpdate::isIdle())
		{
			switch (gxChinookIdleKernel(R(), waitingToEnterOrExit))
			{
				case GXCHINOOK_PENDING:
				{
					AICommandParms parms(AICMD_MOVE_TO_POSITION, CMD_FROM_AI);	// values don't matter, will be wiped by next line
					R().pendingCommand.reconstitute(parms);
					R().hasPendingCommand = false;
					aiDoCommand(&parms);
					break;
				}
				case GXCHINOOK_LAND: setMyState(LANDING, nullptr, nullptr, CMD_FROM_AI); break;
				case GXCHINOOK_TAKE_OFF: setMyState(TAKING_OFF, nullptr, nullptr, CMD_FROM_AI); break;
				default: break;
			}
		}


    if ( TheGameLogic->getFrame()%10 == 1 )
    {
	    Object *victim = getCurrentVictim();
      if ( victim )
      {
       // privateAttackObject( victim, 9999, CMD_FROM_AI );

        //If we are attacking something, lets make sure our passengers follow suit
        if ( contain->isPassengerAllowedToFire() )
        {
			    const ContainedItemsList *passengerList = contain->getContainedItemsList();
			    ContainedItemsList::const_iterator passengerIterator;
			    passengerIterator = passengerList->begin();

			    while( passengerIterator != passengerList->end() )
			    {
				    Object *passenger = *passengerIterator;
				    //Advance to the next iterator
				    passengerIterator++;

				    AIUpdateInterface *passengerAI = passenger->getAIUpdateInterface();
				    if( passengerAI && (passengerAI->getCurrentVictim() == nullptr) )
				    {
					    passengerAI->aiAttackObject( victim, 999, CMD_FROM_AI );
				    }
			    }
        }

      }
    }




	}




  // Just a handy spot to handle that groovy client effect of the rotor wash
  const Int playerIndex = rts::getObservedOrLocalPlayer()->getPlayerIndex();

  if ( getObject()->getShroudedStatus(playerIndex) == OBJECTSHROUD_CLEAR )
  {
    if ( R().flightStatus == CHINOOK_LANDING || R().flightStatus == CHINOOK_TAKING_OFF || R().flightStatus == CHINOOK_LANDED )
    {
      Coord3D pos = *getObject()->getPosition();
      Real chopperElevation = pos.z;
      pos.z = TheTerrainLogic->getGroundHeight( pos.x, pos.y ) + 3.0f;
      chopperElevation -= pos.z;

      if ( GameClientRandomValueReal( 0.0f, chopperElevation ) < 5.0f )
      {
	      const ParticleSystemTemplate *tmp = TheParticleSystemManager->findTemplate( getChinookAIUpdateModuleData()->m_rotorWashParticleSystem );
	      ParticleSystem *system;
	      if( tmp )
	      {
		      system = TheParticleSystemManager->createParticleSystem( tmp );
		      if( system )
		      {
			      system->setPosition( &pos );
		      }
	      }
      }

    }
  }




	return SupplyTruckAIUpdate::update();
}

//-------------------------------------------------------------------------------------------------
void ChinookAIUpdate::setMyState( StateID cmd, Object* target, const Coord3D* pos, CommandSourceType cmdSource )
{
	getStateMachine()->clear();
	getStateMachine()->setGoalObject( target );
	setGoalPositionClipped(pos, cmdSource); // yeah, null is ok here.
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( cmd );
}

//----------------------------------------------------------------------------------------
/**
 * Get repaired at the repair depot
 */
void ChinookAIUpdate::privateGetRepaired( Object *repairDepot, CommandSourceType cmdSource )
{
	// we are already landing. just ignore it.
	if (R().flightStatus == CHINOOK_LANDING || R().flightStatus == CHINOOK_LANDED)
		return;

	// sanity, if we can't get repaired from here get out of here
	if( TheActionManager->canGetRepairedAt( getObject(), repairDepot, cmdSource ) == FALSE )
		return;

	setAirfieldForHealing(repairDepot->getID());

	Coord3D pos = *repairDepot->getPosition();
	Coord3D tmp;
	FindPositionOptions options;
	options.maxRadius = repairDepot->getBoundingCircleRadius() * 100.0f;
	if (ThePartitionManager->findPositionAround(&pos, &options, &tmp))
		pos = tmp;

	setMyState(MOVE_TO_AND_LAND, nullptr, &pos, cmdSource);

}

//-------------------------------------------------------------------------------------------------
void ChinookAIUpdate::privateCombatDrop( Object* target, const Coord3D& pos, CommandSourceType cmdSource )
{

	//
	// when there is a target present, we must verify that we can logically do the action when
	// we get commands from players (we'll assume AI knows what its doing)
	//
	if( target != nullptr && cmdSource == CMD_FROM_PLAYER &&
			TheActionManager->canEnterObject( getObject(), target, cmdSource, COMBATDROP_INTO ) == FALSE )
		return;

	Coord3D localPos = pos;
	if (target == nullptr)
	{
		// if target is null, we are dropping at a pos, not into a bldg.
		// in this case, ensure there is no structure at the pos... this can happen
		// if you combat-drop into a spot in the fog-of-war.
		Coord3D tmp;
		FindPositionOptions options;
		options.maxRadius = getObject()->getBoundingCircleRadius() * 100.0f;
		if (ThePartitionManager->findPositionAround(&localPos, &options, &tmp))
		{
			localPos = tmp;
		}
	}

	// start the combat drop process
	setMyState(MOVE_TO_COMBAT_DROP, target, &localPos, cmdSource);

}

//-------------------------------------------------------------------------------------------------
void ChinookAIUpdate::aiDoCommand(const AICommandParms* parms)
{
#if RETAIL_COMPATIBLE_CRC
	// this gets reset every time a command is issued.
	setAirfieldForHealing(INVALID_ID);
#else
	// TheSuperHackers @bugfix Stubbjax 31/10/2025 Don't leave healing state for evacuation commands.
	if (parms->m_cmd != AICMD_EVACUATE && parms->m_cmd != AICMD_EXIT)
		setAirfieldForHealing(INVALID_ID);
#endif

	if (!isAllowedToRespondToAiCommands(parms))
		return;

	if (R().flightStatus == CHINOOK_TAKING_OFF ||
				R().flightStatus == CHINOOK_LANDING ||
				R().flightStatus == CHINOOK_DOING_COMBAT_DROP)
	{
		// have to wait for takeoff or landing (or rappel) to complete, just store the sucker.
		R().pendingCommand.store(*parms);
		R().hasPendingCommand = true;
		return;
	}

	Bool passItThru = true;
	switch (parms->m_cmd)
	{
		case AICMD_IDLE:
		case AICMD_BUSY:
		case AICMD_FOLLOW_EXITPRODUCTION_PATH:
		{
			// don't need (or want) to take off for these...
			// just pass it thru.
		}
		break;

		case AICMD_MOVE_TO_POSITION_AND_EVACUATE:
		case AICMD_MOVE_TO_POSITION_AND_EVACUATE_AND_EXIT:
		{
			const Real THRESH = 3.0f;
			const Real THRESH_SQR = THRESH*THRESH;
#if RETAIL_COMPATIBLE_CRC || PRESERVE_RETAIL_BEHAVIOR
			const bool allowExit = true;
#else
			// TheSuperHackers @bugfix Stubbjax 04/11/2025 Passengers are no longer all dumped in a single frame.
			const ContainModuleInterface* contain = getObject()->getContain();
			const bool allowExit = contain && contain->hasObjectsWantingToEnterOrExit();
#endif

			if (calcDistSqr(*getObject()->getPosition(), parms->m_pos) > THRESH_SQR &&
					R().flightStatus == CHINOOK_LANDED)
			{
				// gotta take off first!
				R().pendingCommand.store(*parms);
				R().hasPendingCommand = true;

				setMyState(TAKING_OFF, nullptr, nullptr, CMD_FROM_AI);
				passItThru = false;
			}
			else if (allowExit)
			{
				// do this INSTEAD of the standard stuff
				setMyState(
					(parms->m_cmd == AICMD_MOVE_TO_POSITION_AND_EVACUATE) ? MOVE_TO_AND_EVAC : MOVE_TO_AND_EVAC_AND_EXIT_INIT,
					nullptr, &parms->m_pos, CMD_FROM_AI);
				passItThru = false;
			}
		}
		break;

		case AICMD_EXIT:
		case AICMD_EVACUATE:
		{
			if (R().flightStatus != CHINOOK_LANDED)
			{
				// gotta land first!
				R().pendingCommand.store(*parms);
				R().hasPendingCommand = true;

				setMyState(LANDING, nullptr, nullptr, CMD_FROM_AI);
				passItThru = false;
			}
		}
		break;

		default:
		{
			if (R().flightStatus != CHINOOK_FLYING)
			{
				// gotta take off first!
				R().pendingCommand.store(*parms);
				R().hasPendingCommand = true;

				setMyState(TAKING_OFF, nullptr, nullptr, CMD_FROM_AI);
				passItThru = false;
			}
		}
		break;
	}

	if (passItThru)
	{
		R().hasPendingCommand = false;
		SupplyTruckAIUpdate::aiDoCommand(parms);
	}
}

// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void ChinookAIUpdate::crc( Xfer *xfer )
{
	SupplyTruckAIUpdate::crc(xfer);
}

// ------------------------------------------------------------------------------------------------
/** Xfer method
	* Version Info:
	* 1: Initial version */
// ------------------------------------------------------------------------------------------------
void ChinookAIUpdate::xfer( Xfer *xfer )
{

  // version
  XferVersion currentVersion = 2;
  XferVersion version = currentVersion;
  xfer->xferVersion( &version, currentVersion );
	// extend base class
	SupplyTruckAIUpdate::xfer(xfer);

	xfer->xferBool(&R().hasPendingCommand);
	if (R().hasPendingCommand) {
		R().pendingCommand.doXfer(xfer);
	}
	xfer->xferUser(&R().flightStatus, sizeof(R().flightStatus));
	xfer->xferObjectID(&R().airfieldForHealing);

	if( version >= 2 )
	{
		xfer->xferCoord3D( &R().originalPos );
	}

}

// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void ChinookAIUpdate::loadPostProcess()
{
	SupplyTruckAIUpdate::loadPostProcess();
}





//----------------------------------------------------------------------------------------
/**
 * Enter idle state.
 */
void ChinookAIUpdate::privateIdle(CommandSourceType cmdSource)
{

  // Just an extra step, here, before extending idle to parent classes.
  // Living in you own privateIdle-ho.
  ContainModuleInterface* contain = getObject()->getContain();
	if( contain != nullptr )
	{
    Object *rider = (Object*)contain->friend_getRider();
    if ( rider )
    {
			AIUpdateInterface *riderAI = rider->getAIUpdateInterface();
			if( riderAI )
				riderAI->aiIdle( cmdSource );
		}
  }

  SupplyTruckAIUpdate::privateIdle( cmdSource );

}


//-------------------------------------------------------------------------------------------------
/**
 * Attack given object
 */
void ChinookAIUpdate::privateAttackObject( Object *victim, Int maxShotsToFire, CommandSourceType cmdSource )
{

  if ( ! getObject()->isKindOf( KINDOF_CAN_ATTACK ) )
    return;

  ContainModuleInterface* contain = getObject()->getContain();
	if( contain != nullptr )
	{
		// As an extension of the normal attack, I may want to tell my passengers to attack
		// too, but only if this is a direct command.  (As opposed to a passive acquire)
		if( (cmdSource == CMD_FROM_PLAYER  ||  cmdSource == CMD_FROM_SCRIPT) )
		{
      //if ( contain->isPassengerAllowedToFire() )//moved to below
      {
			  const ContainedItemsList *passengerList = contain->getContainedItemsList();
			  ContainedItemsList::const_iterator passengerIterator;
			  passengerIterator = passengerList->begin();

			  while( passengerIterator != passengerList->end() )
			  {
				  Object *passenger = *passengerIterator;
				  //Advance to the next iterator
				  passengerIterator++;


          if ( ! contain->isPassengerAllowedToFire( passenger->getID() ) )
            continue;

          if ( ! passenger->isKindOf( KINDOF_INFANTRY ))
            continue;

				  // If I am an overlord with a gattling upgrade, I do not tell it to fire if it is disabled
				  if ( passenger->isKindOf( KINDOF_PORTABLE_STRUCTURE ) )
				  {
					  if( passenger->isDisabledByType( DISABLED_HACKED )
						  || passenger->isDisabledByType( DISABLED_EMP )
						  || passenger->isDisabledByType( DISABLED_SUBDUED )
						  || passenger->isDisabledByType( DISABLED_PARALYZED) )
						  continue;
				  }

				  AIUpdateInterface *passengerAI = passenger->getAIUpdateInterface();
				  if( passengerAI )
				  {
					  passengerAI->aiAttackObject( victim, maxShotsToFire, cmdSource );
				  }
			  }

      }

      private___TellPortableStructureToAttackWithMe( victim, maxShotsToFire, cmdSource );

		}
	}

	AIUpdateInterface::privateAttackObject( victim, maxShotsToFire, cmdSource );
}



void ChinookAIUpdate::private___TellPortableStructureToAttackWithMe( Object *victim, Int maxShotsToFire, CommandSourceType cmdSource )
{
  ContainModuleInterface* contain = getObject()->getContain();
	if( contain != nullptr )
	{
    //--------- THE GATTLING UPGRADE OR THE GUYS IN THE BUNKER_NOT_A_BUNKER-------------
    Object *rider = (Object*)contain->friend_getRider();
		if ( rider
      && rider->isKindOf( KINDOF_PORTABLE_STRUCTURE )
      && !rider->isDisabledByType( DISABLED_HACKED )
			&& !rider->isDisabledByType( DISABLED_EMP )
			&& !rider->isDisabledByType( DISABLED_SUBDUED )
			&& !rider->isDisabledByType( DISABLED_PARALYZED) )
    {
			AIUpdateInterface *riderAI = rider->getAIUpdateInterface();
			if( riderAI )
			{
				riderAI->aiAttackObject( victim, maxShotsToFire, cmdSource );
			}
		}
  }
}


//-------------------------------------------------------------------------------------------------
/**
 * Attack given object
 */
void ChinookAIUpdate::privateForceAttackObject( Object *victim, Int maxShotsToFire, CommandSourceType cmdSource )
{

  if ( ! getObject()->isKindOf( KINDOF_CAN_ATTACK ) )
    return;

  ContainModuleInterface* contain = getObject()->getContain();
	if( contain != nullptr )
	{
		// As an extension of the normal attack, I may want to tell my passengers to attack
		// too, but only if this is a direct command.  (As opposed to a passive acquire)
		if( (cmdSource == CMD_FROM_PLAYER  ||  cmdSource == CMD_FROM_SCRIPT) )
		{
//      if ( contain->isPassengerAllowedToFire() )
      {
			  const ContainedItemsList *passengerList = contain->getContainedItemsList();
			  ContainedItemsList::const_iterator passengerIterator;
			  passengerIterator = passengerList->begin();

			  while( passengerIterator != passengerList->end() )
			  {
				  Object *passenger = *passengerIterator;
				  //Advance to the next iterator
				  passengerIterator++;

          if ( ! contain->isPassengerAllowedToFire( passenger->getID() ) )
            continue;

          if ( ! passenger->isKindOf( KINDOF_INFANTRY ))
            continue;

				  // If I am an overlord with a gattling upgrade, I do not tell it to fire if it is disabled
				  if ( passenger->isKindOf( KINDOF_PORTABLE_STRUCTURE ) )
				  {
					  if( passenger->isDisabledByType( DISABLED_HACKED )
						  || passenger->isDisabledByType( DISABLED_EMP )
						  || passenger->isDisabledByType( DISABLED_SUBDUED )
						  || passenger->isDisabledByType( DISABLED_PARALYZED) )
						  continue;
				  }

				  AIUpdateInterface *passengerAI = passenger->getAIUpdateInterface();
				  if( passengerAI )
				  {
					  passengerAI->aiForceAttackObject( victim, maxShotsToFire, cmdSource );
				  }

			  }
      }


      //--------- THE GATTLING UPGRADE OR THE GUYS IN THE BUNKER_NOT_A_BUNKER-------------
      Object *rider = (Object*)contain->friend_getRider();
			if ( rider
        && rider->isKindOf( KINDOF_PORTABLE_STRUCTURE )
        && !rider->isDisabledByType( DISABLED_HACKED )
				&& !rider->isDisabledByType( DISABLED_EMP )
				&& !rider->isDisabledByType( DISABLED_SUBDUED )
				&& !rider->isDisabledByType( DISABLED_PARALYZED) )
      {
				AIUpdateInterface *riderAI = rider->getAIUpdateInterface();
				if( riderAI )
				{
					riderAI->aiForceAttackObject( victim, maxShotsToFire, cmdSource );
				}
			}

		}
	}

	AIUpdateInterface::privateForceAttackObject( victim, maxShotsToFire, cmdSource );
}

//-------------------------------------------------------------------------------------------------
/**
 * Attack given position
 */
void ChinookAIUpdate::privateAttackPosition( const Coord3D *pos, Int maxShotsToFire, CommandSourceType cmdSource )
{

  if ( ! getObject()->isKindOf( KINDOF_CAN_ATTACK ) )
    return;

	ContainModuleInterface* contain = getObject()->getContain();
	if( contain != nullptr )
	{
		// As an extension of the normal attack, I may want to tell my passengers to attack
		// too, but only if this is a direct command.  (As opposed to a passive acquire)
		if( (cmdSource == CMD_FROM_PLAYER  ||  cmdSource == CMD_FROM_SCRIPT) )
		{

      //if ( contain->isPassengerAllowedToFire() )
      {
			  const ContainedItemsList *passengerList = contain->getContainedItemsList();
			  ContainedItemsList::const_iterator passengerIterator;
			  passengerIterator = passengerList->begin();

			  while( passengerIterator != passengerList->end() )
			  {
				  Object *passenger = *passengerIterator;
				  //Advance to the next iterator
				  passengerIterator++;

          if ( ! contain->isPassengerAllowedToFire( passenger->getID() ) )
            continue;

          if ( ! passenger->isKindOf( KINDOF_INFANTRY ))
            continue;

          // If I am an overlord with a gattling upgrade, I do not tell it ti fire if it is disabled
				  if ( passenger->isKindOf( KINDOF_PORTABLE_STRUCTURE ) )
				  {
					  if( passenger->isDisabledByType( DISABLED_HACKED )
						  || passenger->isDisabledByType( DISABLED_EMP)
						  || passenger->isDisabledByType( DISABLED_SUBDUED)
						  || passenger->isDisabledByType( DISABLED_PARALYZED) )
						  continue;
				  }

				  AIUpdateInterface *passengerAI = passenger->getAIUpdateInterface();
				  if( passengerAI )
				  {
					  passengerAI->aiAttackPosition( pos, maxShotsToFire, cmdSource );
				  }

			  }
      }

      //--------- THE GATTLING UPGRADE OR THE GUYS IN THE BUNKER_NOT_A_BUNKER-------------
      Object *rider = (Object*)contain->friend_getRider();
			if ( rider
        && rider->isKindOf( KINDOF_PORTABLE_STRUCTURE )
        && !rider->isDisabledByType( DISABLED_HACKED )
				&& !rider->isDisabledByType( DISABLED_EMP )
				&& !rider->isDisabledByType( DISABLED_SUBDUED )
				&& !rider->isDisabledByType( DISABLED_PARALYZED) )
      {
				AIUpdateInterface *riderAI = rider->getAIUpdateInterface();
				if( riderAI )
				{
					riderAI->aiAttackPosition( pos, maxShotsToFire, cmdSource );
				}
			}
		}
	}

	AIUpdateInterface::privateAttackPosition( pos, maxShotsToFire, cmdSource );
}

//------------------------------------------------------------------------------------------------
Int ChinookAIUpdate::getUpgradedSupplyBoost() const
{
	Player *player = getObject()->getControllingPlayer();
	static const UpgradeTemplate *supplyLinesTemplate = TheUpgradeCenter->findUpgrade( "Upgrade_AmericaSupplyLines" );

	if (player && supplyLinesTemplate && player->hasUpgradeComplete(supplyLinesTemplate))
		return getChinookAIUpdateModuleData()->m_upgradedSupplyBoost;
	else
		return 0;
}

