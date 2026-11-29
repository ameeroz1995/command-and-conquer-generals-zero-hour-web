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

// FILE: RebuildHoleBehavior.cpp //////////////////////////////////////////////////////////////////
// Author: Colin Day, June 2002
// Desc:   GLA Hole behavior that reconstructs a building after death
///////////////////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine
#include "Common/GxTime.h"
#include <unordered_map>
#include "Common/GameState.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "Common/Xfer.h"
#include "GameClient/Drawable.h"
#include "GameLogic/GameLogic.h"
#include "Common/GxMatchRules.h"
#include "GameLogic/Object.h"
#include "GameLogic/ScriptEngine.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Module/RebuildHoleBehavior.h"
#include "GameLogic/Module/StickyBombUpdate.h"
#include "Common/GxEventIndex.h"
#include "Common/GxAiJobs.h"

// Web port (round 5, units are pure data): RebuildHoleBehavior's per-unit state is a row of TheGxRebuildHoleBehaviors;
// GXROW_REBUILDHOLEBEHAVIOR is this unit's row (the old m_ members), so logic and xfer/CRC order are unchanged.
#define GXROW_REBUILDHOLEBEHAVIOR (const_cast<GxRebuildHoleBehaviorRow &>(*m_gxRebuildHoleBehaviorRow))



//-------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
RebuildHoleBehaviorModuleData::RebuildHoleBehaviorModuleData()
{

	m_workerRespawnDelay = 0.0f;
	m_holeHealthRegenPercentPerSecond = 0.1f;

}

//-------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
/*static*/ void RebuildHoleBehaviorModuleData::buildFieldParse( MultiIniFieldParse &p )
{

  UpdateModuleData::buildFieldParse( p );

	static const FieldParse dataFieldParse[] =
	{
	  { "WorkerObjectName", INI::parseAsciiString, nullptr, offsetof( RebuildHoleBehaviorModuleData, m_workerTemplateName ) },
		{ "WorkerRespawnDelay", INI::parseDurationReal,	nullptr, offsetof( RebuildHoleBehaviorModuleData, m_workerRespawnDelay ) },
		{ "HoleHealthRegen%PerSecond", INI::parsePercentToReal, nullptr, offsetof( RebuildHoleBehaviorModuleData, m_holeHealthRegenPercentPerSecond ) },
		{ nullptr, nullptr, nullptr, 0 }
	};

  p.add( dataFieldParse );

}

///////////////////////////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
RebuildHoleBehavior::RebuildHoleBehavior( Thing *thing, const ModuleData* moduleData ) : UpdateModule( thing, moduleData )
{
	static Bool gxRegistered = FALSE;
	if (!gxRegistered)
	{
		gxRegistered = TRUE;
		GameLogic::gxRegisterKindKernel(NAMEKEY("RebuildHoleBehavior"), gxKernel, nullptr);
	}


	GXROW_REBUILDHOLEBEHAVIOR.workerID = INVALID_ID;
	GXROW_REBUILDHOLEBEHAVIOR.reconstructingID = INVALID_ID;
	GXROW_REBUILDHOLEBEHAVIOR.spawnerObjectID = INVALID_ID;
	GXROW_REBUILDHOLEBEHAVIOR.workerWaitCounter = 0;
	GXROW_REBUILDHOLEBEHAVIOR.workerTemplate = nullptr;
	GXROW_REBUILDHOLEBEHAVIOR.rebuildTemplate = nullptr;

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
RebuildHoleBehavior::~RebuildHoleBehavior()
{
	// ensure that our generated worker is destroyed,
	// just in case someone decides to destroy (not kill) us...
	if( GXROW_REBUILDHOLEBEHAVIOR.workerID != INVALID_ID )
	{
		Object *worker = TheGameLogic->findObjectByID(GXROW_REBUILDHOLEBEHAVIOR.workerID);
		if( worker )
		{
			TheGameLogic->destroyObject(worker);
			GXROW_REBUILDHOLEBEHAVIOR.workerID = INVALID_ID;
		}
	}

}

// ------------------------------------------------------------------------------------------------
/** we need to start all the timers and ID ties to make a new worker at the correct time */
// ------------------------------------------------------------------------------------------------
void RebuildHoleBehavior::newWorkerRespawnProcess( Object *existingWorker )
{
	const RebuildHoleBehaviorModuleData *modData = getRebuildHoleBehaviorModuleData();

	// if we have an existing worker, get rid of it
	if( existingWorker )
	{
		DEBUG_ASSERTCRASH(existingWorker->getID() == GXROW_REBUILDHOLEBEHAVIOR.workerID, ("GXROW_REBUILDHOLEBEHAVIOR.workerID mismatch in RebuildHole"));
		TheGameLogic->destroyObject( existingWorker );
	}
	GXROW_REBUILDHOLEBEHAVIOR.workerID = INVALID_ID;

	// set the timer for the next worker respawn
	GXROW_REBUILDHOLEBEHAVIOR.workerWaitCounter = modData->m_workerRespawnDelay;

	//
	// this method is called when a worker needs to be respawned from the hole.  One of those
	// situations is where the building was killed.  Since during building reconstruction
	// we made the hole "effectively not here" we will always want to make the hole
	// "here again" (able to be selected, targeted by the AI etc) because it's the
	// "focus" of this small area again
	//
	getObject()->maskObject( FALSE );

}

// ------------------------------------------------------------------------------------------------
// web port (hash-map sweep #10, aiWorldIndex): spawner ID -> IDs of holes it spawned. Entries are never
// removed (a lookup re-checks each one, so dead or reused IDs are skipped); one per hole ever started.
static std::unordered_map<ObjectID, std::vector<ObjectID> > s_gxHolesBySpawner;
void gxNoteHoleSpawner(ObjectID spawner, ObjectID hole)
{
	if (spawner != INVALID_ID)
		s_gxHolesBySpawner[spawner].push_back(hole);
}
const std::vector<ObjectID> *gxHolesOfSpawner(ObjectID spawner)
{
	std::unordered_map<ObjectID, std::vector<ObjectID> >::const_iterator it = s_gxHolesBySpawner.find(spawner);
	return it == s_gxHolesBySpawner.end() ? nullptr : &it->second;
}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void RebuildHoleBehavior::startRebuildProcess( const ThingTemplate *rebuild, ObjectID spawnerID )
{

	// save what we're gonna do
	GXROW_REBUILDHOLEBEHAVIOR.rebuildTemplate = rebuild;

	// store the object that spawned this hole (even though it's likely being destroyed)
	GXROW_REBUILDHOLEBEHAVIOR.spawnerObjectID = spawnerID;
	gxNoteHoleSpawner(spawnerID, getObject()->getID());	// web port: spawner -> hole index (aiWorldIndex)

	// start the spawning process for a worker
	Object *worker = TheGameLogic->findObjectByID(GXROW_REBUILDHOLEBEHAVIOR.workerID);
	newWorkerRespawnProcess( worker ); //Kill the worker if we have one.

}


//----------------------------------------------------------------------------------------------
void RebuildHoleBehavior::transferBombs( Object *reconstruction )
{

	Object *self = getObject();

	if (gxEventIndexOn())
	{
		// #11 eventIndex: the mines, in object-list order
		std::vector<Object *> mines;
		TheGxEventIndex.get(GX_EV_MINES, mines);
		gxEventIndexVerify(GX_EV_MINES, mines);
		gxCount(GXC_EVENT_WALK, mines.size());
		static NameKeyType key_StickyBombUpdate = NAMEKEY( "StickyBombUpdate" );
		for (Object *mine : mines)
		{
			StickyBombUpdate *update = (StickyBombUpdate*)mine->findUpdateModule( key_StickyBombUpdate );
			if( update && update->getTargetObject() == self )
				update->setTargetObject( reconstruction );
		}
		return;
	}
	Object *obj = TheGameLogic->getFirstObject();
	while( obj )
	{
		gxCount(GXC_EVENT_WALK);
		if( obj->isKindOf( KINDOF_MINE ) )
		{
			static NameKeyType key_StickyBombUpdate = NAMEKEY( "StickyBombUpdate" );
			StickyBombUpdate *update = (StickyBombUpdate*)obj->findUpdateModule( key_StickyBombUpdate );
			if( update && update->getTargetObject() == self )
			{
				update->setTargetObject( reconstruction );
			}
		}
		obj = obj->getNextObject();
	}
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
// Round 5 addendum (drifting part: match rule updatePasses, switch containKernels, fourth word bit 8, carried as match rule containKernelsOff)
// kernel over [begin, end) (phase 11 job-safe):
//   reads: the frame, the containKernelsOff / updatePasses match rules, each module's row (workerID,
//          workerWaitCounter);
//   writes: its own row only (workerWaitCounter, gxSpawnDue, gxKernelFrame).
// apply: the module's own update (spawns the worker), main thread, update order.
void RebuildHoleBehavior::gxKernel( UpdateModulePtr *mods, Int begin, Int end )
{
	if (!GameLogic::gxKernelSwitch(GXRULE_CONTAIN_KERNELS_OFF)) return;
	gxAiRun<UpdateModulePtr, &RebuildHoleBehavior::gxKernelRange>(GXAJ_REBUILD_HOLE, mods, begin, end);	// jobRebuildHole (tenth word bit 19)
}
void RebuildHoleBehavior::gxKernelRange( UpdateModulePtr *mods, Int begin, Int end )
{
	const UnsignedInt now = TheGameLogic->getFrame();	// read only: fixed for the frame
	for (Int k = begin; k < end; ++k)
	{
		GxRebuildHoleBehaviorRow &r = static_cast<RebuildHoleBehavior *>(mods[k])->gxRow();
		r.gxSpawnDue = FALSE;
		if (r.workerID == 0 && r.workerWaitCounter > 0)
			r.gxSpawnDue = (--r.workerWaitCounter == 0);
		r.gxKernelFrame = now;
	}
}

UpdateSleepTime RebuildHoleBehavior::update()
{
	const RebuildHoleBehaviorModuleData *modData = getRebuildHoleBehaviorModuleData();
	Object *hole = getObject();
	Object *reconstructing = nullptr;
	Object *worker = nullptr;

	// get the worker object if we have one
	if( GXROW_REBUILDHOLEBEHAVIOR.workerID != 0 )
	{

		// get the worker
		worker = TheGameLogic->findObjectByID( GXROW_REBUILDHOLEBEHAVIOR.workerID );

		// if the worker is no longer there, start the respawning process for a worker again
		if( worker == nullptr )
			newWorkerRespawnProcess( nullptr );

	}

	// if we have a reconstructing object built, get the actual object pointer
	if( GXROW_REBUILDHOLEBEHAVIOR.reconstructingID != 0 )
	{

		// get object pointer
		reconstructing = TheGameLogic->findObjectByID( GXROW_REBUILDHOLEBEHAVIOR.reconstructingID );

		//
		// if that object does not exist anymore, we need to kill a worker if we have one
		// and start the spawning process over again
		//
		if( reconstructing == nullptr )
		{
			newWorkerRespawnProcess( worker );
			GXROW_REBUILDHOLEBEHAVIOR.reconstructingID = INVALID_ID;
		}

	}

	// see if it's time for us to spawn a worker (under the kernel the counter was stepped ahead of the
	// turns for holes without a worker; a worker lost this frame starts its countdown next frame)
	const Bool gxStepped = GXROW_REBUILDHOLEBEHAVIOR.gxKernelFrame == TheGameLogic->getFrame() && GXROW_REBUILDHOLEBEHAVIOR.gxKernelFrame != 0;
	if( worker == nullptr && (gxStepped || GXROW_REBUILDHOLEBEHAVIOR.workerWaitCounter > 0) )
	{

		// decrement counter and respawn if it's time
		if( gxStepped ? GXROW_REBUILDHOLEBEHAVIOR.gxSpawnDue : --GXROW_REBUILDHOLEBEHAVIOR.workerWaitCounter == 0 )
		{

			// resolve the worker template pointer if necessary
			if( GXROW_REBUILDHOLEBEHAVIOR.workerTemplate == nullptr )
				GXROW_REBUILDHOLEBEHAVIOR.workerTemplate = TheThingFactory->findTemplate( modData->m_workerTemplateName );

			// create a worker
			worker = TheThingFactory->newObject( GXROW_REBUILDHOLEBEHAVIOR.workerTemplate, hole->getTeam() );
			if( worker )
			{

				// set the position of the worker to that of the hole
				worker->setPosition( hole->getPosition() );

				// save the ID of the worker spawned
				GXROW_REBUILDHOLEBEHAVIOR.workerID = worker->getID();

				//
				// tell the worker to begin construction of a building if one does not
				// exist yet.  If one does, have construction resume
				//
				AIUpdateInterface *ai = worker->getAIUpdateInterface();
				if( ai )
				{

					if( reconstructing == nullptr )
						reconstructing = ai->construct( GXROW_REBUILDHOLEBEHAVIOR.rebuildTemplate,
																						hole->getPosition(),
																						hole->getOrientation(),
																						hole->getControllingPlayer(),
																						TRUE );
					else
						ai->aiResumeConstruction( reconstructing, CMD_FROM_AI );

					if (gxEventIndexOn())
					{
						// #11 eventIndex: the AI objects, in object-list order
						std::vector<Object *> ais;
						TheGxEventIndex.get(GX_EV_AI, ais);
						gxEventIndexVerify(GX_EV_AI, ais);
						gxCount(GXC_EVENT_WALK, ais.size());
						for (Object *obj : ais)
							obj->getAI()->transferAttack(hole->getID(), reconstructing->getID());
					}
					else
					for ( Object *obj = TheGameLogic->getFirstObject(); obj; obj = obj->getNextObject() )
					{
						// Just like the building transfers attackers to the hole when it creates us, we need to transfer
						// attackers to our replacement building before we mask ourselves.
						AIUpdateInterface* ai = obj->getAI();
						if (!ai)
							continue;

						ai->transferAttack(hole->getID(), reconstructing->getID());
					}

					// save the id of what we are reconstructing
					GXROW_REBUILDHOLEBEHAVIOR.reconstructingID = reconstructing->getID();

					//Kris: Hacking the building to set the hole as the producer... so if the site dies, we
					//can transfer the attack back to the hole. The object has OBJECT_STATUS_RECONSTRUCTING
					//which we check when the object dies.
					reconstructing->setProducer( hole );

					// we want to prevent the player from selecting and doing things with this worker
					worker->setStatus( MAKE_OBJECT_STATUS_MASK( OBJECT_STATUS_UNSELECTABLE ) );

					//
					// we want to prevent the player and the AI from selecting or targeting the hole
					// cause the focus in this area (while reconstruction is happening) is the
					// actual reconstructing building
					//
					hole->maskObject( TRUE );

					transferBombs( reconstructing );

				}

			}

		}

	}

	// holes get auto-healed when they're sitting around
	BodyModuleInterface *body = hole->getBodyModule();
	if( body->getHealth() < body->getMaxHealth() )
	{
		DamageInfo healingInfo;

		// do some healing
		healingInfo.in.m_amount = (modData->m_holeHealthRegenPercentPerSecond / LOGICFRAMES_PER_SECOND) *
															body->getMaxHealth();
		healingInfo.in.m_sourceID = hole->getID();
		healingInfo.in.m_damageType = DAMAGE_HEALING;
		healingInfo.in.m_deathType = DEATH_NONE;
		body->attemptHealing( &healingInfo );

	}

	// when re-construction is complete, we remove this hole and worker
	if( reconstructing && !reconstructing->getStatusBits().test( OBJECT_STATUS_UNDER_CONSTRUCTION ) )
	{
		// Transfer hole name to new building
		TheScriptEngine->transferObjectName( hole->getName(), reconstructing );

		// make the worker go away
		if( worker )
			TheGameLogic->destroyObject( worker );

		// make the hole go away
		TheGameLogic->destroyObject( hole );

	}

	return UPDATE_SLEEP_NONE;

}

// ------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void RebuildHoleBehavior::onDie( const DamageInfo *damageInfo )
{
	if( GXROW_REBUILDHOLEBEHAVIOR.workerID != INVALID_ID )
	{
		// Our rebuilding building and us the hole can be killed in the same frame, which means we may not have
		// deleted our generated worker since we do that in our update.
		Object *worker = TheGameLogic->findObjectByID(GXROW_REBUILDHOLEBEHAVIOR.workerID);
		if( worker )
		{
			TheGameLogic->destroyObject(worker);
			GXROW_REBUILDHOLEBEHAVIOR.workerID = INVALID_ID;
		}
	}

	Object *obj = getObject();

	// destroy us
	TheGameLogic->destroyObject( obj );

}

// ------------------------------------------------------------------------------------------------
/** Helper method to get interface given an object */
// ------------------------------------------------------------------------------------------------
/*static*/ RebuildHoleBehaviorInterface* RebuildHoleBehavior::getRebuildHoleBehaviorInterfaceFromObject( Object *obj )
{
	RebuildHoleBehaviorInterface *rhbi = nullptr;

	if( obj )
	{

		for( BehaviorModule **i = obj->getBehaviorModules(); *i; ++i )
		{

			rhbi = (*i)->getRebuildHoleBehaviorInterface();
			if( rhbi )
				break;  // exit for

		}

	}

	return rhbi;

}

// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void RebuildHoleBehavior::crc( Xfer *xfer )
{

	// extend base class
	UpdateModule::crc( xfer );

}

// ------------------------------------------------------------------------------------------------
/** Xfer method
	* Version Info:
	* 1: Initial version,
	* 2: Added spawner id */
// ------------------------------------------------------------------------------------------------
void RebuildHoleBehavior::xfer( Xfer *xfer )
{

	// version
	XferVersion currentVersion = 2;
	XferVersion version = currentVersion;
	xfer->xferVersion( &version, currentVersion );

	// extend base class
	UpdateModule::xfer( xfer );

	// worker ID
	xfer->xferObjectID( &GXROW_REBUILDHOLEBEHAVIOR.workerID );

	// reconstructing id
	xfer->xferObjectID( &GXROW_REBUILDHOLEBEHAVIOR.reconstructingID );

	// spawner ID
	if( version >= 2 )
		xfer->xferObjectID( &GXROW_REBUILDHOLEBEHAVIOR.spawnerObjectID );
		if (xfer->getXferMode() == XFER_LOAD)
			gxNoteHoleSpawner(GXROW_REBUILDHOLEBEHAVIOR.spawnerObjectID, getObject()->getID());

	// worker wait counter
	xfer->xferUnsignedInt( &GXROW_REBUILDHOLEBEHAVIOR.workerWaitCounter );

	// worker template
	AsciiString workerName = GXROW_REBUILDHOLEBEHAVIOR.workerTemplate ? GXROW_REBUILDHOLEBEHAVIOR.workerTemplate->getName() : AsciiString::TheEmptyString;
	xfer->xferAsciiString( &workerName );
	if( xfer->getXferMode() == XFER_LOAD )
	{

		if( workerName != AsciiString::TheEmptyString )
		{

			GXROW_REBUILDHOLEBEHAVIOR.workerTemplate = TheThingFactory->findTemplate( workerName );
			if( GXROW_REBUILDHOLEBEHAVIOR.workerTemplate == nullptr )
			{

				DEBUG_CRASH(( "RebuildHoleBehavior::xfer - Unable to find template '%s'",
											workerName.str() ));
				throw SC_INVALID_DATA;

			}

		}
		else
			GXROW_REBUILDHOLEBEHAVIOR.workerTemplate = nullptr;

	}

	// rebuild template
	AsciiString rebuildName = GXROW_REBUILDHOLEBEHAVIOR.rebuildTemplate ? GXROW_REBUILDHOLEBEHAVIOR.rebuildTemplate->getName() : AsciiString::TheEmptyString;
	xfer->xferAsciiString( &rebuildName );
	if( xfer->getXferMode() == XFER_LOAD )
	{

		if( rebuildName != AsciiString::TheEmptyString )
		{

			GXROW_REBUILDHOLEBEHAVIOR.rebuildTemplate = TheThingFactory->findTemplate( rebuildName );
			if( GXROW_REBUILDHOLEBEHAVIOR.rebuildTemplate == nullptr )
			{

				DEBUG_CRASH(( "RebuildHoleBehavior::xfer - Unable to find template '%s'",
											rebuildName.str() ));
				throw SC_INVALID_DATA;

			}

		}
		else
			GXROW_REBUILDHOLEBEHAVIOR.rebuildTemplate = nullptr;

	}

}

// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void RebuildHoleBehavior::loadPostProcess()
{

	// extend base class
	UpdateModule::loadPostProcess();

}
