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

// AIUpdate.cpp //
// Implementation of generic AI mechanisms
// Author: Michael S. Booth, 2001-2002
// Subsequently : John Ahlquist 2002 and a cast of thousands.

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine
#include "Common/GxUnitStore.h"
#include "Common/GxTime.h"
#include "GameLogic/Module/GxPathsKernels.h"	// phase 11: gxPkFor, GxPkSinks
#include "Common/GxJobs.h"	// phase 11: gxParallelFor (query's job core)
#include "Common/GxMatchRules.h"
#include "GameLogic/GxLocoAngle.h"

#define DEFINE_LOCOMOTORSET_NAMES					// for TheLocomotorSetNames[]
#define DEFINE_AUTOACQUIRE_NAMES

#include "Common/ActionManager.h"
#include "Common/Recorder.h"
#include "Common/GameState.h"
#include "Common/CRCDebug.h"
#include "Common/GlobalData.h"
#include "Common/Player.h"
#include "Common/PlayerList.h"
#include "Common/RandomValue.h"
#include "Common/Team.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "Common/Upgrade.h"
#include "Common/PerfTimer.h"
#include "Common/UnitTimings.h"
#include "Common/Xfer.h"
#include "Common/XferCRC.h"

#include "GameClient/ControlBar.h"
#include "GameClient/Drawable.h"
#include "GameClient/InGameUI.h"  // useful for printing quick debug strings when we need to

#include "GameLogic/AI.h"
#include "GameLogic/AIPathfind.h"
#include "GameLogic/Locomotor.h"
#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Module/ContainModule.h"
#include "GameLogic/Module/PhysicsUpdate.h"
#include "GameLogic/Module/ProneUpdate.h"
#include "GameLogic/Module/DeliverPayloadAIUpdate.h"
#include "GameLogic/Module/HackInternetAIUpdate.h"
#include "GameLogic/Module/HordeUpdate.h"
#include "GameLogic/Object.h"
#include "GameLogic/PartitionManager.h"
#include "Common/GxMatchRules.h"
#include <algorithm>
#include "GameLogic/PolygonTrigger.h"
#include "GameLogic/ScriptEngine.h"
#include "GameLogic/TurretAI.h"
#include "GameLogic/Weapon.h"
#include "Common/Radar.h"									// For TheRadar
#include "Common/GxSweep.h"
#include "Common/GxAiJobs.h"

// Web port (round 5, units are pure data): AIUpdateInterface's per-unit state is a row of TheGxAIUpdateInterfaces;
// GXROW_AIUPDATEINTERFACE is this unit's row (the old m_ members), so logic and xfer/CRC order are unchanged.
#define GXROW_AIUPDATEINTERFACE (const_cast<GxAIUpdateInterfaceRow &>(*m_gxAIUpdateInterfaceRow))


#define SLEEPY_AI


//-------------------------------------------------------------------------------------------------
AIUpdateModuleData::AIUpdateModuleData()
{
	//m_locomotorTemplates	-- nothing to do
	for (int i = 0; i < MAX_TURRETS; i++)
		m_turretData[i] = nullptr;
	m_autoAcquireEnemiesWhenIdle = 0;
	m_moodAttackCheckRate = LOGICFRAMES_PER_SECOND * 2;
#ifdef ALLOW_SURRENDER
	m_surrenderDuration = LOGICFRAMES_PER_SECOND * 120;
#endif

  m_forbidPlayerCommands = FALSE;
	m_turretsLinked = FALSE;
}

//-------------------------------------------------------------------------------------------------
AIUpdateModuleData::~AIUpdateModuleData()
{
	for (int i = 0; i < MAX_TURRETS; i++)
	{
		if (m_turretData[i])
		{
			TurretAIData* td = const_cast<TurretAIData*>(m_turretData[i]);
			deleteInstance(td);
		}
	}
}

//-------------------------------------------------------------------------------------------------
const LocomotorTemplateVector* AIUpdateModuleData::findLocomotorTemplateVector(LocomotorSetType t) const
{
	if (m_locomotorTemplates.empty())
		return nullptr;

  LocomotorTemplateMap::const_iterator it = m_locomotorTemplates.find(t);
  if (it == m_locomotorTemplates.end())
	{
		return nullptr;
	}
	else
	{
		return &(*it).second;
	}
}

//-------------------------------------------------------------------------------------------------
/*static*/ void AIUpdateModuleData::buildFieldParse(MultiIniFieldParse& p)
{
  ModuleData::buildFieldParse(p);

	static const FieldParse dataFieldParse[] =
	{
		{ "Turret",											AIUpdateModuleData::parseTurret,	nullptr, offsetof(AIUpdateModuleData, m_turretData[0]) },
		{ "AltTurret",									AIUpdateModuleData::parseTurret,	nullptr, offsetof(AIUpdateModuleData, m_turretData[1]) },
		{ "AutoAcquireEnemiesWhenIdle", INI::parseBitString32, TheAutoAcquireEnemiesNames, offsetof(AIUpdateModuleData, m_autoAcquireEnemiesWhenIdle) },
		{ "MoodAttackCheckRate",				INI::parseDurationUnsignedInt,		nullptr, offsetof(AIUpdateModuleData, m_moodAttackCheckRate) },
#ifdef ALLOW_SURRENDER
		{ "SurrenderDuration",					INI::parseDurationUnsignedInt,		nullptr, offsetof(AIUpdateModuleData, m_surrenderDuration) },
#endif
    { "ForbidPlayerCommands",				INI::parseBool,										nullptr, offsetof(AIUpdateModuleData, m_forbidPlayerCommands) },
    { "TurretsLinked",							INI::parseBool,										nullptr, offsetof( AIUpdateModuleData, m_turretsLinked ) },
		{ nullptr, nullptr, nullptr, 0 }
	};
  p.add(dataFieldParse);
}

//-------------------------------------------------------------------------------------------------
/*static*/ void AIUpdateModuleData::parseTurret(INI* ini, void *instance, void * store, const void* /*userData*/)
{
	if (*(TurretAIData**)store)
	{
		DEBUG_CRASH(("Only one turret to a customer, for now"));
		throw INI_INVALID_DATA;
	}

	TurretAIData* td = newInstance(TurretAIData);
	ini->initFromINIMultiProc(td, td->buildFieldParse);
	*(TurretAIData**)store = td;
}

//-------------------------------------------------------------------------------------------------
/*static*/ void AIUpdateModuleData::parseLocomotorSet(INI* ini, void *instance, void * /*store*/, const void* /*userData*/)
{
	ThingTemplate *tt = (ThingTemplate *)instance;
	AIUpdateModuleData *self = tt->friend_getAIModuleInfo();
	if (!self)
	{
		DEBUG_CRASH( ("Attempted to specify a locomotor for object %s without an AIUpdate block.", tt->getName().str() ) );
		throw INI_INVALID_DATA;
	}

	LocomotorSetType set = (LocomotorSetType)INI::scanIndexList(ini->getNextToken(), TheLocomotorSetNames);
	if (!self->m_locomotorTemplates[set].empty())
	{
		if (ini->getLoadType() != INI_LOAD_CREATE_OVERRIDES)
		{
			DEBUG_CRASH(("re-specifying a LocomotorSet is no longer allowed"));
			throw INI_INVALID_DATA;
		}
	}

	self->m_locomotorTemplates[set].clear();
	for (const char* locoName = ini->getNextToken(); locoName; locoName = ini->getNextTokenOrNull())
	{
		if (!*locoName || stricmp(locoName, "None") == 0)
			continue;

		NameKeyType locoKey = NAMEKEY(locoName);
		const LocomotorTemplate* lt = TheLocomotorStore->findLocomotorTemplate(locoKey);
		if (!lt)
		{
			DEBUG_CRASH(("Locomotor %s not found!",locoName));
			throw INI_INVALID_DATA;
		}
		self->m_locomotorTemplates[set].push_back(lt);
	}
}

//-------------------------------------------------------------------------------------------------
// subclasses may want to override this, to use a subclass of AIStateMachine.
AIStateMachine* AIUpdateInterface::makeStateMachine()
{
	return newInstance(AIStateMachine)( getObject(), "AIUpdateInterfaceMachine");
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
AIUpdateInterface::AIUpdateInterface( Thing *thing, const ModuleData* moduleData ) : UpdateModule( thing, moduleData )	// web port (round 5): this unit's row (zeroed, like the module was)
{

	int i;

	GXROW_AIUPDATEINTERFACE.priorWaypointID = 0xfacade;
	GXROW_AIUPDATEINTERFACE.currentWaypointID	= 0xfacade;
	GXROW_AIUPDATEINTERFACE.stateMachine = nullptr;
	GXROW_AIUPDATEINTERFACE.nextEnemyScanTime = 0;
	GXROW_AIUPDATEINTERFACE.currentVictimID = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.desiredSpeed = FAST_AS_POSSIBLE;
	m_lastCommandSource = CMD_FROM_AI;
	GXROW_AIUPDATEINTERFACE.guardMode = GUARDMODE_NORMAL;
	GXROW_AIUPDATEINTERFACE.guardTargetType[0] = GXROW_AIUPDATEINTERFACE.guardTargetType[1] = GUARDTARGET_NONE;
	GXROW_AIUPDATEINTERFACE.locationToGuard.zero();
	GXROW_AIUPDATEINTERFACE.objectToGuard = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.areaToGuard = nullptr;
	GXROW_AIUPDATEINTERFACE.attackInfo = nullptr;
	GXROW_AIUPDATEINTERFACE.waypointCount = 0;
	GXROW_AIUPDATEINTERFACE.waypointIndex = 0;
	GXROW_AIUPDATEINTERFACE.completedWaypoint = nullptr;
	GXROW_AIUPDATEINTERFACE.path = nullptr;
	GXROW_AIUPDATEINTERFACE.requestedVictimID = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.requestedDestination.zero();
	GXROW_AIUPDATEINTERFACE.requestedDestination2.zero();
	GXROW_AIUPDATEINTERFACE.pathTimestamp = 0;
	GXROW_AIUPDATEINTERFACE.ignoreObstacleID = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.pathExtraDistance = 0;
	GXROW_AIUPDATEINTERFACE.pathfindGoalCell.x = GXROW_AIUPDATEINTERFACE.pathfindGoalCell.y = -1;
	GXROW_AIUPDATEINTERFACE.pathfindCurCell.x = GXROW_AIUPDATEINTERFACE.pathfindCurCell.y = -1;
	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed = 0;
	GXROW_AIUPDATEINTERFACE.bumpSpeedLimit = FAST_AS_POSSIBLE;
	GXROW_AIUPDATEINTERFACE.ignoreCollisionsUntil = 0;
	GXROW_AIUPDATEINTERFACE.queueForPathFrame = 0;
	GXROW_AIUPDATEINTERFACE.finalPosition.zero();
	GXROW_AIUPDATEINTERFACE.repulsor1 = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.repulsor2 = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.nextGoalPathIndex = -1;
	GXROW_AIUPDATEINTERFACE.moveOutOfWay1 = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.moveOutOfWay2 = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.locomotorSet.clear(); GXROW_AIUPDATEINTERFACE.gxLocoValid = false;
	GXROW_AIUPDATEINTERFACE.curLocomotor = nullptr;
	GXROW_AIUPDATEINTERFACE.curLocomotorSet = LOCOMOTORSET_INVALID;
	GXROW_AIUPDATEINTERFACE.locomotorGoalType = NONE;
	GXROW_AIUPDATEINTERFACE.locomotorGoalData.zero();
	for (i = 0; i < MAX_TURRETS; i++)
		GXROW_AIUPDATEINTERFACE.turretAI[i] = nullptr;
	GXROW_AIUPDATEINTERFACE.turretSyncFlag = TURRET_INVALID;
	GXROW_AIUPDATEINTERFACE.attitude = ATTITUDE_NORMAL;
	GXROW_AIUPDATEINTERFACE.nextMoodCheckTime = 0;
#ifdef ALLOW_DEMORALIZE
	GXROW_AIUPDATEINTERFACE.demoralizedFramesLeft = 0;
#endif
#ifdef ALLOW_SURRENDER
	GXROW_AIUPDATEINTERFACE.surrenderedFramesLeft = 0;
	GXROW_AIUPDATEINTERFACE.surrenderedPlayerIndex = -1;
#endif
	GXROW_AIUPDATEINTERFACE.crateCreated = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.tmpInt = 0;
	GXROW_AIUPDATEINTERFACE.doFinalPosition = FALSE;
	GXROW_AIUPDATEINTERFACE.waitingForPath = FALSE;
	GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE;
	GXROW_AIUPDATEINTERFACE.isFinalGoal = FALSE;
	GXROW_AIUPDATEINTERFACE.isApproachPath = FALSE;
	GXROW_AIUPDATEINTERFACE.isSafePath = FALSE;
	GXROW_AIUPDATEINTERFACE.movementComplete = FALSE;
	GXROW_AIUPDATEINTERFACE.isMoving = FALSE;
	GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
	GXROW_AIUPDATEINTERFACE.upgradedLocomotors = FALSE;
	GXROW_AIUPDATEINTERFACE.canPathThroughUnits = FALSE;
	GXROW_AIUPDATEINTERFACE.randomlyOffsetMoodCheck = FALSE;
	GXROW_AIUPDATEINTERFACE.isAiDead = FALSE;
	GXROW_AIUPDATEINTERFACE.isRecruitable = TRUE; // Things default to being recruitable.
	GXROW_AIUPDATEINTERFACE.executingWaypointQueue = FALSE;
	GXROW_AIUPDATEINTERFACE.retryPath = FALSE;
	GXROW_AIUPDATEINTERFACE.isInUpdate = FALSE;
	GXROW_AIUPDATEINTERFACE.fixLocoInPostProcess = FALSE;

	// ---------------------------------------------

	for (i = 0; i < MAX_TURRETS; i++)
	{
		if (getAIUpdateModuleData()->m_turretData[i])
		{
			GXROW_AIUPDATEINTERFACE.turretAI[i] = newInstance(TurretAI)(getObject(), getAIUpdateModuleData()->m_turretData[i], (WhichTurretType)i);
		}
	}

	chooseLocomotorSet(LOCOMOTORSET_NORMAL);

#ifdef SLEEPY_AI
	setWakeFrame(getObject(), UPDATE_SLEEP_NONE);
#endif
}

#ifdef ALLOW_SURRENDER
//=============================================================================
// Object::setSurrendered, and related methods ================================
//=============================================================================
void AIUpdateInterface::setSurrendered( const Object *objWeSurrenderedTo, Bool surrendered )
{
	if (surrendered)
	{
		Bool wasSurrendered = isSurrendered();

		const AIUpdateModuleData* d = getAIUpdateModuleData();

		if (GXROW_AIUPDATEINTERFACE.surrenderedFramesLeft < d->m_surrenderDuration)
			GXROW_AIUPDATEINTERFACE.surrenderedFramesLeft = d->m_surrenderDuration;

		const Player* playerWeSurrenderedTo = objWeSurrenderedTo ? objWeSurrenderedTo->getControllingPlayer() : nullptr;
		GXROW_AIUPDATEINTERFACE.surrenderedPlayerIndex = playerWeSurrenderedTo ? playerWeSurrenderedTo->getPlayerIndex() : -1;

		if (!wasSurrendered)
		{
			//aiIdle(CMD_FROM_AI);
			// srj sez: calling aiIdle() won't work, since we are probably "effectivelyDead"...
			// meaning we won't respong to aiDoCommand! so go straight to the metal here:
			getStateMachine()->clear();
			getStateMachine()->setState( AI_IDLE );
			setLastCommandSource(CMD_FROM_AI);

			// Play our sound surrendered
			AudioEventRTS surrenderSound = *getObject()->getTemplate()->getVoiceSurrender();
			surrenderSound.setObjectID(getObject()->getID());
			TheAudio->addAudioEvent(&surrenderSound);
		}
	}
	else
	{
		// GS During the act of surrendering, we dipped to 0 and then were manually set to have hit points.
		// That made us alive but marked as Dead.  Gotta undo that.

		getObject()->setEffectivelyDead( FALSE );

		GXROW_AIUPDATEINTERFACE.surrenderedFramesLeft = 0;
		GXROW_AIUPDATEINTERFACE.surrenderedPlayerIndex = -1;
	}

}
#endif

//=============================================================================
void AIUpdateInterface::setGoalPositionClipped(const Coord3D* in, CommandSourceType cmdSource)
{
	if (in)
	{
		Coord3D tmp  = *in;
		if (cmdSource == CMD_FROM_PLAYER)
		{
			Real fudge = TheGlobalData->m_partitionCellSize * 0.5f;
			if (getObject()->isKindOf(KINDOF_AIRCRAFT) && getObject()->isSignificantlyAboveTerrain() && GXROW_AIUPDATEINTERFACE.curLocomotor != nullptr)
			{
				// aircraft must stay further away from the map edges, to prevent getting "lost"
				fudge = max(fudge, GXROW_AIUPDATEINTERFACE.curLocomotor->getPreferredHeight());
			}
			Region3D mapRegion;
			TheTerrainLogic->getExtent( &mapRegion );
			if (tmp.x < mapRegion.lo.x + fudge)
			{
				tmp.x = mapRegion.lo.x + fudge;
			}
			if (tmp.x > mapRegion.hi.x - fudge)
			{
				tmp.x = mapRegion.hi.x - fudge;
			}
			if (tmp.y < mapRegion.lo.y + fudge)
			{
				tmp.y = mapRegion.lo.y + fudge;
			}
			if (tmp.y > mapRegion.hi.y - fudge)
			{
				tmp.y = mapRegion.hi.y - fudge;
			}
		}
		getStateMachine()->setGoalPosition(&tmp);
	}
	else
	{
		getStateMachine()->setGoalPosition(nullptr);
	}
}

/* Called by the pathfinder when it processes the pathfind queue.  Basically, it's our turn
to call use the PathfindServicesInterface to do a pathfind operation.  This shouldn't be called
(and in fact is very hard to do because PathfindServicesInterace is private to the pathfinder)
except by the pathfinder during pathfind queue processing.  jba */
//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::doPathfind( PathfindServicesInterface *pathfinder )
{
	if (!GXROW_AIUPDATEINTERFACE.waitingForPath) {
		return;
	}
	//CRCDEBUG_LOG(("AIUpdateInterface::doPathfind() for object %d", getObject()->getID()));
	GXROW_AIUPDATEINTERFACE.waitingForPath = FALSE;
	if (GXROW_AIUPDATEINTERFACE.isSafePath) {
		destroyPath();
		Coord3D pos1, pos2;
		pos1.set(-1000,-1000,0);
		Object *repulsor = TheGameLogic->findObjectByID(GXROW_AIUPDATEINTERFACE.repulsor1);
		if (repulsor) {
			pos1 = *repulsor->getPosition();
		}
		pos2 = pos1;
		repulsor = TheGameLogic->findObjectByID(GXROW_AIUPDATEINTERFACE.repulsor2);
		if (repulsor) {
			pos2 = *repulsor->getPosition();
		}
		GXROW_AIUPDATEINTERFACE.path = pathfinder->findSafePath(getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet,
			getObject()->getPosition(),
			&pos1, 	&pos2,
			getObject()->getVisionRange() + TheAI->getAiData()->m_repulsedDistance);
		return;
	}
	if (GXROW_AIUPDATEINTERFACE.isApproachPath & !isDoingGroundMovement()) {
		GXROW_AIUPDATEINTERFACE.isApproachPath = false;
	}
	if (GXROW_AIUPDATEINTERFACE.isApproachPath) {
		destroyPath();
		GXROW_AIUPDATEINTERFACE.path = pathfinder->findClosestPath(getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, getObject()->getPosition(),
			&GXROW_AIUPDATEINTERFACE.requestedDestination, GXROW_AIUPDATEINTERFACE.isBlockedAndStuck, 0.2f, FALSE );
		if (isDoingGroundMovement() && getPath()) {
			TheAI->pathfinder()->updateGoal(getObject(), getPath()->getLastNode()->getPosition(),
				getPath()->getLastNode()->getLayer());
		}
		return;
	}
	if (GXROW_AIUPDATEINTERFACE.isAttackPath) {
		Object *victim = nullptr;
		if (GXROW_AIUPDATEINTERFACE.requestedVictimID != INVALID_ID) {
			victim = TheGameLogic->findObjectByID(GXROW_AIUPDATEINTERFACE.requestedVictimID);
		}
		if (computeAttackPath(pathfinder, victim, &GXROW_AIUPDATEINTERFACE.requestedDestination))	{
			if (getPath()) {
				TheAI->pathfinder()->updateGoal(getObject(), getPath()->getLastNode()->getPosition(),
					getPath()->getLastNode()->getLayer());
			}
			//CRCDEBUG_LOG(("AIUpdateInterface::doPathfind() - GXROW_AIUPDATEINTERFACE.isAttackPath = TRUE after computeAttackPath"));
			GXROW_AIUPDATEINTERFACE.isAttackPath = TRUE;
			return;
		}
		//CRCDEBUG_LOG(("AIUpdateInterface::doPathfind() - GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE after computeAttackPath()"));
		GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE;
		if (victim) {
			GXROW_AIUPDATEINTERFACE.requestedDestination = *victim->getPosition();
			/* find a pathable destination near the victim.*/
			TheAI->pathfinder()->adjustToPossibleDestination(getObject(), getLocomotorSet(), &GXROW_AIUPDATEINTERFACE.requestedDestination);
			ignoreObstacle(victim);
		}
	}
	// match rule orderQueue: a member of a group order takes its kind's shared route, shifted
	if (gxMatchRule(GXRULE_ORDER_QUEUE) && isDoingGroundMovement() && !GXROW_AIUPDATEINTERFACE.isAttackPath && !GXROW_AIUPDATEINTERFACE.isBlockedAndStuck && !canComputeQuickPath()) {
		extern Bool gxTakeSharedRoute(Object *obj, const Coord3D *dest, std::vector<Coord3D> &mine);
		static std::vector<Coord3D> s_pts;
		if (gxTakeSharedRoute(getObject(), &GXROW_AIUPDATEINTERFACE.requestedDestination, s_pts)) {
			destroyPath();	// as computePath
			gxSetPathFromPoints(s_pts, &GXROW_AIUPDATEINTERFACE.requestedDestination);
			GXROW_AIUPDATEINTERFACE.pathTimestamp = TheGameLogic->getFrame();
			GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
			if (GXROW_AIUPDATEINTERFACE.queueForPathFrame > TheGameLogic->getFrame())
				GXROW_AIUPDATEINTERFACE.waitingForPath = TRUE;
#ifdef SLEEPY_AI
			if (!GXROW_AIUPDATEINTERFACE.waitingForPath)
				wakeUpNow();
#endif
			return;
		}
	}
	computePath(pathfinder, &GXROW_AIUPDATEINTERFACE.requestedDestination);
	if (GXROW_AIUPDATEINTERFACE.isFinalGoal && isDoingGroundMovement() && getPath()) {
		TheAI->pathfinder()->updateGoal(getObject(), getPath()->getLastNode()->getPosition(),
			getPath()->getLastNode()->getLayer());
	}
	if (GXROW_AIUPDATEINTERFACE.queueForPathFrame > TheGameLogic->getFrame()) {
		GXROW_AIUPDATEINTERFACE.waitingForPath = TRUE;
	}
#ifdef SLEEPY_AI
	// if we're no longer waiting for a path, make sure we wake up right away!
	if (!GXROW_AIUPDATEINTERFACE.waitingForPath)
	{
		wakeUpNow();
	}
#endif
}

/* Requests a path to be found.  Note that if it is possible to do it without having to use the
pathfinder (air units just move point to point) it generates the path immediately.  Otherwise the path
will be processed when we get to the front of the pathfind queue. jba */
//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::requestPath( Coord3D *destination, Bool isFinalGoal )
{

	if (GXROW_AIUPDATEINTERFACE.locomotorSet.getValidSurfaces() == 0) {
		DEBUG_CRASH(("Attempting to path immobile unit."));
	}

	//DEBUG_LOG(("Request Frame %d, obj %s %x", TheGameLogic->getFrame(), getObject()->getTemplate()->getName().str(), getObject()));
	GXROW_AIUPDATEINTERFACE.requestedDestination = *destination;
	GXROW_AIUPDATEINTERFACE.isFinalGoal = isFinalGoal;
	CRCDEBUG_LOG(("AIUpdateInterface::requestPath() - GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE for object %d", getObject()->getID()));
	GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE;
	GXROW_AIUPDATEINTERFACE.requestedVictimID = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.isApproachPath = FALSE;
	GXROW_AIUPDATEINTERFACE.isSafePath = FALSE;
	if (canComputeQuickPath()) {
		computeQuickPath(destination);
		return;
	}
	// web port (match rule groupRoute): the group's route, shifted to us, instead of a queued search
	if (!GXROW_AIUPDATEINTERFACE.gxHintPts.empty()) {
		std::vector<Coord3D> pts; pts.swap(GXROW_AIUPDATEINTERFACE.gxHintPts);
		extern bool gxMatchRule(unsigned int rule);
		if (gxMatchRule(1024 /* GXRULE_GROUP_ROUTE */) && TheGameLogic->getFrame() - GXROW_AIUPDATEINTERFACE.gxHintFrame <= 2 && isDoingGroundMovement()) {
			destroyPath();	// also: no request outstanding
			gxSetPathFromPoints(pts, destination);
			return;
		}
	}
	GXROW_AIUPDATEINTERFACE.waitingForPath = TRUE;
	if (GXROW_AIUPDATEINTERFACE.pathTimestamp > TheGameLogic->getFrame()-3) {
		/* Requesting path very quickly.  Can cause a spin. */
		//DEBUG_LOG(("%d Pathfind - repathing in less than 3 frames.  Waiting 1 second",
			//TheGameLogic->getFrame()));
		setQueueForPathTime(LOGICFRAMES_PER_SECOND);
		// See if it has been too soon.
		// jba intense debug
		//DEBUG_LOG(("Info - RePathing very quickly %d, %d.", GXROW_AIUPDATEINTERFACE.pathTimestamp, TheGameLogic->getFrame()));
		if (GXROW_AIUPDATEINTERFACE.path && GXROW_AIUPDATEINTERFACE.isBlockedAndStuck) {
			setIgnoreCollisionTime(2*LOGICFRAMES_PER_SECOND);
			GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
			GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
			GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
		}
		return;
	}
	TheAI->pathfinder()->queueForPath(getObject()->getID());
	{
		extern bool gxMatchRule(unsigned int rule);
		extern void gxDeferCoarseStart(ObjectID id);
		if (gxMatchRule(1048576 /* GXRULE_ROUTE_QUEUE */))
			gxDeferCoarseStart(getObject()->getID());	// started by the pathfinder, at most 32 a frame
		else
			gxStartCoarse(destination);
	}

}

// web port (groupRoute / orderQueue): our path = our position, the shifted route points, the destination
void AIUpdateInterface::gxSetPathFromPoints( const std::vector<Coord3D> &pts, const Coord3D *destination )
{
	Path *path = newInstance(Path);
	path->appendNode(getObject()->getPosition(), LAYER_GROUND);
	for (const Coord3D &p : pts) path->appendNode(&p, LAYER_GROUND);
	path->appendNode(destination, LAYER_GROUND);
	for (PathNode *node = path->getFirstNode(); node && node->getNext(); node = node->getNext())
		node->setNextOptimized(node->getNext());
	path->markOptimized();
	deleteInstance(GXROW_AIUPDATEINTERFACE.path);
	GXROW_AIUPDATEINTERFACE.path = path;
	if (GXROW_AIUPDATEINTERFACE.isFinalGoal)
		TheAI->pathfinder()->updateGoal(getObject(), GXROW_AIUPDATEINTERFACE.path->getLastNode()->getPosition(), LAYER_GROUND);
}

// Match rule coarseStart: while the full route waits in the queue, follow the zone-level route.
void AIUpdateInterface::gxStartCoarse( const Coord3D *destination )
{
	extern bool gxMatchRule(unsigned int rule);
	if (!gxMatchRule(32 /* GXRULE_COARSE_START */) || !isDoingGroundMovement())
		return;
	if (GXROW_AIUPDATEINTERFACE.gxCoarse && GXROW_AIUPDATEINTERFACE.path && GXROW_AIUPDATEINTERFACE.gxCoarseTo.x == destination->x && GXROW_AIUPDATEINTERFACE.gxCoarseTo.y == destination->y)
		return;	// already on a coarse route there (blocked units ask again every frame)
	Object *obj = getObject();
	Path *coarse = TheAI->pathfinder()->gxCoarsePath(obj, GXROW_AIUPDATEINTERFACE.locomotorSet, destination);
	if (!coarse)
		return;
	deleteInstance(GXROW_AIUPDATEINTERFACE.path);	// not destroyPath(): the request stays outstanding
	GXROW_AIUPDATEINTERFACE.path = coarse;
	GXROW_AIUPDATEINTERFACE.gxCoarse = TRUE;
	GXROW_AIUPDATEINTERFACE.gxCoarseTo = *destination;
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::requestAttackPath( ObjectID victimID, const Coord3D* victimPos )
{
	if (GXROW_AIUPDATEINTERFACE.locomotorSet.getValidSurfaces() == 0) {
		DEBUG_CRASH(("Attempting to path immobile unit."));
	}
	CRCDEBUG_LOG(("AIUpdateInterface::requestAttackPath() - GXROW_AIUPDATEINTERFACE.isAttackPath = TRUE for object %d", getObject()->getID()));
	GXROW_AIUPDATEINTERFACE.requestedDestination = *victimPos;
	GXROW_AIUPDATEINTERFACE.requestedVictimID = victimID;
	GXROW_AIUPDATEINTERFACE.isAttackPath = TRUE;
	GXROW_AIUPDATEINTERFACE.isApproachPath = FALSE;
	GXROW_AIUPDATEINTERFACE.isSafePath = FALSE;
	GXROW_AIUPDATEINTERFACE.waitingForPath = TRUE;
	if (GXROW_AIUPDATEINTERFACE.pathTimestamp > TheGameLogic->getFrame()-3) {
		/* Requesting path very quickly.  Can cause a spin. */
		//DEBUG_LOG(("%d Pathfind - repathing in less than 3 frames.  Waiting 2 second",TheGameLogic->getFrame()));
		setQueueForPathTime(2*LOGICFRAMES_PER_SECOND);
		setLocomotorGoalNone();
		return;
	}
	TheAI->pathfinder()->queueForPath(getObject()->getID());
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::requestApproachPath( Coord3D *destination )
{
	if (GXROW_AIUPDATEINTERFACE.locomotorSet.getValidSurfaces() == 0) {
		DEBUG_CRASH(("Attempting to path immobile unit."));
	}
	GXROW_AIUPDATEINTERFACE.requestedDestination = *destination;
	GXROW_AIUPDATEINTERFACE.isFinalGoal = TRUE;
	CRCDEBUG_LOG(("AIUpdateInterface::requestApproachPath() - GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE for object %d", getObject()->getID()));
	GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE;
	GXROW_AIUPDATEINTERFACE.requestedVictimID = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.isApproachPath = TRUE;
	GXROW_AIUPDATEINTERFACE.isSafePath = FALSE;
	GXROW_AIUPDATEINTERFACE.waitingForPath = TRUE;
	if (GXROW_AIUPDATEINTERFACE.pathTimestamp > TheGameLogic->getFrame()-3) {
		/* Requesting path very quickly.  Can cause a spin. */
		//DEBUG_LOG(("%d Pathfind - repathing in less than 3 frames.  Waiting 2 second",TheGameLogic->getFrame()));
		setQueueForPathTime(2*LOGICFRAMES_PER_SECOND);
		return;
	}
	TheAI->pathfinder()->queueForPath(getObject()->getID());
}

//-------------------------------------------------------------------------------------------------
// Requests a safe path away from the repulsor.
void AIUpdateInterface::requestSafePath( ObjectID repulsor )
{
	if (repulsor != GXROW_AIUPDATEINTERFACE.repulsor1) {
		GXROW_AIUPDATEINTERFACE.repulsor2 = GXROW_AIUPDATEINTERFACE.repulsor1; // save the prior repulsor.
	}
	GXROW_AIUPDATEINTERFACE.repulsor1 = repulsor;
	GXROW_AIUPDATEINTERFACE.isFinalGoal = FALSE;
	CRCDEBUG_LOG(("AIUpdateInterface::requestSafePath() - GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE for object %d", getObject()->getID()));
	GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE;
	GXROW_AIUPDATEINTERFACE.requestedVictimID = INVALID_ID;
	GXROW_AIUPDATEINTERFACE.isApproachPath = FALSE;
	GXROW_AIUPDATEINTERFACE.isSafePath = TRUE;
	GXROW_AIUPDATEINTERFACE.waitingForPath = TRUE;
	if (GXROW_AIUPDATEINTERFACE.pathTimestamp > TheGameLogic->getFrame()-3) {
		/* Requesting path very quickly.  Can cause a spin. */
		//DEBUG_LOG(("%d Pathfind - repathing in less than 3 frames.  Waiting 2 second",TheGameLogic->getFrame()));
		setQueueForPathTime(2*LOGICFRAMES_PER_SECOND);
		return;
	}
	TheAI->pathfinder()->queueForPath(getObject()->getID());
}

enum {WAYPOINT_PATH_LIMIT=1024};
//-------------------------------------------------------------------------------------------------
//
void AIUpdateInterface::setPathFromWaypoint(const Waypoint *way, const Coord2D *offset)
{
	destroyPath();
	GXROW_AIUPDATEINTERFACE.path = newInstance(Path);
	Coord3D pos = *getObject()->getPosition();
	GXROW_AIUPDATEINTERFACE.path->prependNode( &pos, LAYER_GROUND );
	GXROW_AIUPDATEINTERFACE.path->markOptimized();
	int count = 0;
	while (way) {
		Coord3D wayPos = *way->getLocation();
		wayPos.x += offset->x;
		wayPos.y += offset->y;
		if (way->getLink(0) == nullptr) {
			TheAI->pathfinder()->snapPosition(getObject(), &wayPos);
		}
		GXROW_AIUPDATEINTERFACE.path->appendNode( &wayPos, LAYER_GROUND );
		way = way->getLink(0);
		count++;
		if (count>WAYPOINT_PATH_LIMIT) break;
	}
	GXROW_AIUPDATEINTERFACE.waitingForPath = FALSE;
	TheAI->pathfinder()->setDebugPath(GXROW_AIUPDATEINTERFACE.path);
#ifdef SLEEPY_AI
	// if we're no longer waiting for a path, make sure we wake up right away!
	wakeUpNow();
#endif
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::onObjectCreated()
{
	// create the behavior state machine.
	// can't do this in the ctor because makeStateMachine is a protected virtual func,
	// and overrides to virtual funcs don't exist in our ctor. (look it up.)
	if (GXROW_AIUPDATEINTERFACE.stateMachine == nullptr)
	{
		GXROW_AIUPDATEINTERFACE.stateMachine = makeStateMachine();
		GXROW_AIUPDATEINTERFACE.stateMachine->initDefaultState();
	}
}

//-------------------------------------------------------------------------------------------------
AIUpdateInterface::~AIUpdateInterface()
{
	GXROW_AIUPDATEINTERFACE.locomotorSet.clear(); GXROW_AIUPDATEINTERFACE.gxLocoValid = false;
	GXROW_AIUPDATEINTERFACE.curLocomotor = nullptr;

	if( GXROW_AIUPDATEINTERFACE.stateMachine ) {
		GXROW_AIUPDATEINTERFACE.stateMachine->halt();
		deleteInstance(GXROW_AIUPDATEINTERFACE.stateMachine);
	}

	for (int i = 0; i < MAX_TURRETS; i++)
	{
		deleteInstance(GXROW_AIUPDATEINTERFACE.turretAI[i]);
		GXROW_AIUPDATEINTERFACE.turretAI[i] = nullptr;
	}
	GXROW_AIUPDATEINTERFACE.stateMachine = nullptr;

	// destroy the current path. (destroyPath is nullptr savvy)
	destroyPath();

}

//=============================================================================
void AIUpdateInterface::setTurretTargetObject(WhichTurretType tur, Object* o, Bool forceAttacking)
{
	if (GXROW_AIUPDATEINTERFACE.turretAI[tur])
	{
		GXROW_AIUPDATEINTERFACE.turretAI[tur]->setTurretTargetObject(o, forceAttacking);
	}
}

//=============================================================================
Object* AIUpdateInterface::getTurretTargetObject( WhichTurretType tur, Bool clearDeadTargets )
{
	if( GXROW_AIUPDATEINTERFACE.turretAI[ tur ] )
	{
		Object *obj;
		Coord3D pos;
		if( GXROW_AIUPDATEINTERFACE.turretAI[ tur ]->friend_getTurretTarget( obj, pos, clearDeadTargets ) == TARGET_OBJECT )
		{
			return obj;
		}
	}
	return nullptr;
}

//=============================================================================
void AIUpdateInterface::setTurretTargetPosition(WhichTurretType tur, const Coord3D* pos)
{
	if (GXROW_AIUPDATEINTERFACE.turretAI[tur])
	{
		GXROW_AIUPDATEINTERFACE.turretAI[tur]->setTurretTargetPosition(pos);
	}
}

//=============================================================================
void AIUpdateInterface::setTurretEnabled(WhichTurretType tur, Bool enabled)
{
	if (GXROW_AIUPDATEINTERFACE.turretAI[tur])
	{
		GXROW_AIUPDATEINTERFACE.turretAI[tur]->setTurretEnabled( enabled );
	}
}

//=============================================================================
void AIUpdateInterface::recenterTurret(WhichTurretType tur)
{
	if (GXROW_AIUPDATEINTERFACE.turretAI[tur])
	{
		GXROW_AIUPDATEINTERFACE.turretAI[tur]->recenterTurret();
	}
}

//=============================================================================
Bool AIUpdateInterface::isTurretEnabled( WhichTurretType tur ) const
{
	if( GXROW_AIUPDATEINTERFACE.turretAI[ tur ] )
	{
		return GXROW_AIUPDATEINTERFACE.turretAI[ tur ]->isTurretEnabled();
	}
	return FALSE;
}

//=============================================================================
Bool AIUpdateInterface::isTurretInNaturalPosition(WhichTurretType tur) const
{
	if (GXROW_AIUPDATEINTERFACE.turretAI[tur])
	{
		return GXROW_AIUPDATEINTERFACE.turretAI[tur]->isTurretInNaturalPosition();
	}
	return FALSE;
}

//=============================================================================
Bool AIUpdateInterface::isWeaponSlotOnTurretAndAimingAtTarget(WeaponSlotType wslot, const Object* victim) const
{
	for (int i = 0; i < MAX_TURRETS; i++)
	{
		if (GXROW_AIUPDATEINTERFACE.turretAI[i] && GXROW_AIUPDATEINTERFACE.turretAI[i]->isWeaponSlotOnTurret(wslot))
		{
			return GXROW_AIUPDATEINTERFACE.turretAI[i]->isTryingToAimAtTarget(victim);
		}
	}
	return FALSE;
}

//=============================================================================
Bool AIUpdateInterface::getTurretRotAndPitch(WhichTurretType tur, Real* turretAngle, Real* turretPitch) const
{
	if (GXROW_AIUPDATEINTERFACE.turretAI[tur])
	{
		if (turretAngle)
			*turretAngle = GXROW_AIUPDATEINTERFACE.turretAI[tur]->getTurretAngle();
		if (turretPitch)
			*turretPitch = GXROW_AIUPDATEINTERFACE.turretAI[tur]->getTurretPitch();
		return TRUE;
	}
	return FALSE;
}

//=============================================================================
Real AIUpdateInterface::getTurretTurnRate(WhichTurretType tur) const
{
	return (tur != TURRET_INVALID && GXROW_AIUPDATEINTERFACE.turretAI[tur] != nullptr) ?
					GXROW_AIUPDATEINTERFACE.turretAI[tur]->getTurnRate() :
					0.0f;
}

//=============================================================================
WhichTurretType AIUpdateInterface::getWhichTurretForCurWeapon() const
{
	for (int i = 0; i < MAX_TURRETS; ++i)
		if (GXROW_AIUPDATEINTERFACE.turretAI[i] && GXROW_AIUPDATEINTERFACE.turretAI[i]->isOwnersCurWeaponOnTurret())
			return (WhichTurretType)i;

	return TURRET_INVALID;
}

//=============================================================================
WhichTurretType AIUpdateInterface::getWhichTurretForWeaponSlot(WeaponSlotType wslot, Real* turretAngle, Real* turretPitch) const
{
	for (int i = 0; i < MAX_TURRETS; ++i)
	{
		if (GXROW_AIUPDATEINTERFACE.turretAI[i] && GXROW_AIUPDATEINTERFACE.turretAI[i]->isWeaponSlotOnTurret(wslot))
		{
			if (turretAngle)
				*turretAngle = GXROW_AIUPDATEINTERFACE.turretAI[i]->getTurretAngle();
			if (turretPitch)
				*turretPitch = GXROW_AIUPDATEINTERFACE.turretAI[i]->getTurretPitch();

			return (WhichTurretType)i;
		}
	}
	return TURRET_INVALID;
}

//=============================================================================
Real AIUpdateInterface::getCurLocomotorSpeed() const
{
	if (GXROW_AIUPDATEINTERFACE.curLocomotor != nullptr)
		return GXROW_AIUPDATEINTERFACE.curLocomotor->getMaxSpeedForCondition(getObject()->getBodyModule()->getDamageState());

	DEBUG_LOG(("no current locomotor!"));
	return 0.0f;
}

//=============================================================================
void AIUpdateInterface::setLocomotorUpgrade(Bool set)
{
	GXROW_AIUPDATEINTERFACE.upgradedLocomotors = set;
	if (GXROW_AIUPDATEINTERFACE.curLocomotorSet == LOCOMOTORSET_NORMAL || GXROW_AIUPDATEINTERFACE.curLocomotorSet == LOCOMOTORSET_NORMAL_UPGRADED)
		chooseLocomotorSet(LOCOMOTORSET_NORMAL);
}

//=============================================================================
Bool AIUpdateInterface::chooseLocomotorSet(LocomotorSetType wst)
{
	DEBUG_ASSERTCRASH(wst != LOCOMOTORSET_NORMAL_UPGRADED, ("never pass LOCOMOTORSET_NORMAL_UPGRADED here"));
	if (wst == LOCOMOTORSET_NORMAL && GXROW_AIUPDATEINTERFACE.upgradedLocomotors)
		wst = LOCOMOTORSET_NORMAL_UPGRADED;

	if (wst == GXROW_AIUPDATEINTERFACE.curLocomotorSet)
		return TRUE;

	if (chooseLocomotorSetExplicit(wst))
	{
		chooseGoodLocomotorFromCurrentSet();
		return TRUE;
	}

	return FALSE;
}

//=============================================================================
// this should only be called by load/save, or by chooseLocomotorSet.
// it does no sanity checking; it just jams it in.
Bool AIUpdateInterface::chooseLocomotorSetExplicit(LocomotorSetType wst)
{
	const LocomotorTemplateVector* set = getAIUpdateModuleData()->findLocomotorTemplateVector(wst);
	if (set)
	{
		GXROW_AIUPDATEINTERFACE.locomotorSet.clear(); GXROW_AIUPDATEINTERFACE.gxLocoValid = false;
		GXROW_AIUPDATEINTERFACE.curLocomotor = nullptr;
		for (size_t i = 0; i < set->size(); ++i)
		{
			const LocomotorTemplate* lt = set->at(i);
			if (lt)
				GXROW_AIUPDATEINTERFACE.locomotorSet.addLocomotor(lt);
		}
		GXROW_AIUPDATEINTERFACE.curLocomotorSet = wst;
		return TRUE;
	}
	return FALSE;
}

//-------------------------------------------------------------------------------------------------
extern int GLES3_Page_Switches();
extern int GLES3_Page_Switches4();
void AIUpdateInterface::chooseGoodLocomotorFromCurrentSet()
{
	Locomotor* prevLoco = GXROW_AIUPDATEINTERFACE.curLocomotor;

	Locomotor* newLoco;
	if (GLES3_Page_Switches4() & 64)	// dataBehaviors: same cell, same cell types, same set -> same answer
	{
		GxAIUpdateInterfaceRow &r = GXROW_AIUPDATEINTERFACE;
		const Coord3D *pos = getObject()->getPosition();
		const Int layer = (Int)getObject()->getLayer();
		const Int x = REAL_TO_INT_FLOOR(pos->x/PATHFIND_CELL_SIZE);
		const Int y = REAL_TO_INT_FLOOR(pos->y/PATHFIND_CELL_SIZE);
		const UnsignedInt ver = Pathfinder::gxCellTypeVersion();
		if (r.gxLocoValid && r.gxLocoVer == ver && r.gxLocoLayer == layer && r.gxLocoX == x && r.gxLocoY == y)
		{
			newLoco = r.gxLocoResult;
			if (GLES3_Page_Switches() & 2097152)	// verify mode
			{
				extern int gx_verify_mismatch, gx_verify_checked;
				Locomotor *real = TheAI->pathfinder()->chooseBestLocomotorForPosition(getObject()->getLayer(), &r.locomotorSet, pos);
				++gx_verify_checked;
				static int n = 0;
				if (real != newLoco) ++gx_verify_mismatch;
				if (real != newLoco || (++n % 100000) == 0)
					printf("GXVERIFY loco cache: %s, checked %d, mismatches %d\n", real == newLoco ? "ok" : "MISMATCH", gx_verify_checked, gx_verify_mismatch);
			}
		}
		else
		{
			newLoco = TheAI->pathfinder()->chooseBestLocomotorForPosition(getObject()->getLayer(), &r.locomotorSet, pos);
			r.gxLocoValid = true; r.gxLocoVer = ver; r.gxLocoLayer = layer; r.gxLocoX = x; r.gxLocoY = y;
			r.gxLocoResult = newLoco;
		}
	}
	else
		newLoco = TheAI->pathfinder()->chooseBestLocomotorForPosition(getObject()->getLayer(), &GXROW_AIUPDATEINTERFACE.locomotorSet, getObject()->getPosition());

	if (newLoco == nullptr)
	{
		if (prevLoco != nullptr)
		{
		/* due to physics, we might slight into a cell for which we have no loco
			(eg, cliff) and get stuck. this is bad. as a solution, we do this.
			this may look a little funny, but as a practical matter, it works well,
			since the pathfinder will prevent us from doing any significant "wrong" terrain. */
			newLoco = prevLoco;
		}
		else
		{
			/* this can happen for a newly-created object, which might come into being in
				the middle of an obstacle. for now, we just fake it and choose a ground locomotor. */
			newLoco = GXROW_AIUPDATEINTERFACE.locomotorSet.findLocomotor(LOCOMOTORSURFACE_GROUND);
		}
	}

	GXROW_AIUPDATEINTERFACE.curLocomotor = newLoco;

	if (prevLoco != GXROW_AIUPDATEINTERFACE.curLocomotor)
	{
		// make sure the group's speed will be recalculated
		if (getGroup())
			getGroup()->recomputeGroupSpeed();

		// turn off precision-z-pos anytime the loco changes, just in case,
		// since it should only be enabled in very special cases
		GXROW_AIUPDATEINTERFACE.curLocomotor->setUsePreciseZPos(FALSE);
		// ditto for no-slow-down.
		GXROW_AIUPDATEINTERFACE.curLocomotor->setNoSlowDownAsApproachingDest(FALSE);
		// ditto for ultra-accuracy.
		GXROW_AIUPDATEINTERFACE.curLocomotor->setUltraAccurate(FALSE);
	}
}

//----------------------------------------------------------------------------------------------------------
Object* AIUpdateInterface::checkForCrateToPickup()
{
	if (GXROW_AIUPDATEINTERFACE.crateCreated != INVALID_ID)
	{
		GXROW_AIUPDATEINTERFACE.crateCreated = INVALID_ID; // we have processed it, so clear it.
		Object* crate = TheGameLogic->findObjectByID(GXROW_AIUPDATEINTERFACE.crateCreated);
		if (crate)
		{
			for (BehaviorModule** m = crate->getBehaviorModules(); *m; ++m)
			{
				CollideModuleInterface* collide = (*m)->getCollide();
				if (!collide)
					continue;

				if( collide->wouldLikeToCollideWith(getObject()))
				{
					return crate;
				}
			}
		}
	}
	return nullptr;
}

#ifdef ALLOW_SURRENDER
//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::doSurrenderUpdateStuff()
{
	RELEASE_CRASH(("Read the comment in doSurrenderUpdateStuff"));

	/*
		If you ever re-enable this code, you must convert it to be
		properly sleepy. It is crucial that we avoid requiring a call
		to AIUpdate every frame just to support this. (srj)
	*/

	UnsignedInt prevSurrenderedFrames = GXROW_AIUPDATEINTERFACE.surrenderedFramesLeft;

	if (GXROW_AIUPDATEINTERFACE.surrenderedFramesLeft > 0)
		--GXROW_AIUPDATEINTERFACE.surrenderedFramesLeft;

	if (GXROW_AIUPDATEINTERFACE.surrenderedFramesLeft > 0)
		getObject()->setModelConditionState( MODELCONDITION_SURRENDER );
	else
		getObject()->clearModelConditionState( MODELCONDITION_SURRENDER );

	//
	// when we leave a surrendered state we give ourselves an idle command ... why you ask? Well
	// during the surrender sequence we might have started moving towards a POW truck come
	// to pick us up, but now we should stop and be all normal again
	//
	if( prevSurrenderedFrames > 0 && GXROW_AIUPDATEINTERFACE.surrenderedFramesLeft == 0 )
	{
		GXROW_AIUPDATEINTERFACE.surrenderedPlayerIndex = -1;
		aiIdle( CMD_FROM_AI );
	}
}
#endif

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::setQueueForPathTime(Int frames)
{
#ifdef SLEEPY_AI
	if (frames >= UPDATE_SLEEP_NONE && getWakeFrame() > UPDATE_SLEEP(frames))
	{
		if (GXROW_AIUPDATEINTERFACE.isInUpdate)
		{
			// we're changing this while in our own update (probably via a move state).
			// just do nothing, since update will calculate the correct sleep behavior at the end.
		}
		else
		{
			setWakeFrame(getObject(), UPDATE_SLEEP(frames));
		}
	}
#endif
	GXROW_AIUPDATEINTERFACE.queueForPathFrame = frames ? (TheGameLogic->getFrame() + frames) : 0;
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::wakeUpNow()
{
#ifdef SLEEPY_AI
	if (getWakeFrame() > UPDATE_SLEEP_NONE)
	{
		if (GXROW_AIUPDATEINTERFACE.isInUpdate)
		{
			// we're changing this while in our own update (probably via a move state).
			// just do nothing, since update will calculate the correct sleep behavior at the end.
		}
		else
		{
			setWakeFrame(getObject(), UPDATE_SLEEP_NONE);
		}
	}
#endif
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::friend_notifyStateMachineChanged()
{
	wakeUpNow();
}

//-------------------------------------------------------------------------------------------------
/**
 * The "main loop" of the AI subsystem
 */
DECLARE_PERF_TIMER(AIUpdateInterface_update)
// web port (match rule moveAfterTick, round 4): the movement manager. A unit is in the store's MOVE
// list while its locomotor needs calling: AIUpdate puts it there when it wakes (gxSetMoving), and the
// pass takes it out when doLocomotor says it can sleep. Each frame, after the update queue, one pass
// over pass(GXB_MOVE), in object-ID order, runs locomotion + route following for every unit in it.
void AIUpdateInterface::gxSetMoving(Bool on)
{
	if (GXROW_AIUPDATEINTERFACE.gxMoveOn == on)
		return;
	GXROW_AIUPDATEINTERFACE.gxMoveOn = on;
	TheGxUnitStore.setMask(getObject(), on ? GXB_BIT(GXB_MOVE) : 0, on ? 0 : GXB_BIT(GXB_MOVE));
}

void AIUpdateInterface::gxMovementPassStep()
{
	UpdateSleepTime sleep = doLocomotor();
	if (sleep == UPDATE_SLEEP_FOREVER)
	{
		gxSetMoving(FALSE);	// idle: out of the list until the AI wakes again
		return;
	}
#ifdef SLEEPY_AI
	if (sleep < getWakeFrame())
		setWakeFrame(getObject(), sleep);	// still moving: the AI runs next frame, as before
#endif
}

// Route-following kernel (round 5 addendum). With match rule updatePasses, every MOVE unit's point on
// its route is computed for the whole list before any unit moves, then the apply loop moves them in
// object-ID order. Per slot, valid for this frame, used only if the unit's route and position are
// still the ones the kernel saw (otherwise doLocomotor computes it again).
struct alignas(64) GxCpopRow	// phase 11: a row per cache line(s), so kernels on two threads never write one line
{
	UnsignedInt frame;
	const Path *path;
	Coord3D pos;
	ClosestPointOnPathInfo info;
	UnsignedInt angleFrame;	// match rule locoSimd: heading of (posOnPath - pos), valid this frame
	Real angleDy, angleDx, angle;
	UnsignedInt groundFrame;	// switch locoKernel: the locomotor's terrain checks at pos, valid this frame
	const Locomotor *groundLoco; PathfindLayerEnum groundLayer; Real groundH; Bool groundValid;
};
static std::vector<GxCpopRow> s_gxCpop;	// by store slot

// what the move pass's kernels share: the slot list, the frame, the chunks' counters
struct GxMoveCtx { const int *list; UnsignedInt frame; GxPkSinks *sinks; };

// kernel over slots list[begin, end) (GxPkKernel)
// reads: store obj; per unit its AI goal type, route, locomotor set, position, KINDOF / dead flags; the route's
//        nodes and flat segments (built before the kernel: gxPrepareSegs); the pathfinder grid
// writes: its own s_gxCpop row and its own route's point-on-path cache (Path::m_cpop*; every route has one
//         owner, AIUpdateInterface::friend_setPath / destroyPath); counters to its chunk's sink
// no allocation, events, RNG, object changes or shared writes (verify mode's GXVERIFY tallies excepted: verify
// runs serially)
static void gxMoveKernel(void *ctxp, int begin, int end, int chunk)
{
	const GxMoveCtx &ctx = *static_cast<const GxMoveCtx *>(ctxp);
	GxPkSinkScope sink(ctx.sinks->at(chunk));
	for (int i = begin; i < end; ++i)
	{
		const int s = ctx.list[i];
		Object *obj = TheGxUnitStore.obj[s];
		if (!obj || obj->isDestroyed())
			continue;
		AIUpdateInterface *ai = obj->getAI();
		if (ai)
			ai->gxMoveKernelStep(s_gxCpop[s], ctx.frame);
	}
}

void AIUpdateInterface::gxMoveKernelStep(GxCpopRow &row, UnsignedInt frame)
{
	// the same conditions under which doLocomotor follows a ground route
	if (getObject()->isKindOf(KINDOF_IMMOBILE) || !GXROW_AIUPDATEINTERFACE.curLocomotor || GXROW_AIUPDATEINTERFACE.locomotorGoalType != POSITION_ON_PATH
		|| !getPath() || (isAiInDeadState() && !GXROW_AIUPDATEINTERFACE.curLocomotor->getLocomotorWorksWhenDead()) || !isDoingGroundMovement())
		return;
	row.pos = *getObject()->getPosition();
	row.path = getPath();
	getPath()->computePointOnPath(getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, row.pos, row.info);
	row.frame = frame;
	gxCount(GXC_MOVE_KERNEL_POINTS);
}

Bool AIUpdateInterface::gxTakeKernelPoint(const Coord3D &pos, ClosestPointOnPathInfo &info) const
{
	const int s = getObject()->gxStoreSlot();
	if (s < 0 || s >= (int)s_gxCpop.size())
		return FALSE;
	GxCpopRow &row = s_gxCpop[s];
	if (row.frame != TheGameLogic->getFrame() || row.path != getPath() || row.pos.x != pos.x || row.pos.y != pos.y || row.pos.z != pos.z)
		return FALSE;
	row.frame = ~0u;	// used once
	info = row.info;
	gxCount(GXC_MOVE_KERNEL_TAKEN);
	return TRUE;
}

// match rule locoSimd: the locomotor's heading atan2(goal - position) of every unit the route kernel
// just served, 4 per wasm SIMD op (gxLocoAtan2x4, the same floats as the scalar gxLocoAtan2, checked in
// verify mode), so how the served rows group into fours does not change any angle.
// Kernel over slots list[begin, end) (GxPkKernel). reads: its own s_gxCpop rows (frame, pos, posOnPath);
// writes: their angle fields; counters to its chunk's sink. Works in blocks of up to 16 served rows on the stack.
static void gxLocoAngleKernel(void *ctxp, int begin, int end, int chunk)
{
	const GxMoveCtx &ctx = *static_cast<const GxMoveCtx *>(ctxp);
	GxPkSinkScope sink(ctx.sinks->at(chunk));
	int rows[16];
	alignas(16) Real dy[16], dx[16], a[16];
	int i = begin;
	while (i < end)
	{
		int m = 0;
		for (; i < end && m < 16; ++i)
		{
			const GxCpopRow &row = s_gxCpop[ctx.list[i]];
			if (row.frame != ctx.frame)
				continue;
			rows[m] = ctx.list[i];
			dy[m] = row.info.posOnPath.y - row.pos.y;	// as the locomotor computes it
			dx[m] = row.info.posOnPath.x - row.pos.x;
			++m;
		}
		int k = 0;
#ifdef __EMSCRIPTEN__
		for (; k + 4 <= m; k += 4)
			wasm_v128_store(&a[k], gxLocoAtan2x4(wasm_v128_load(&dy[k]), wasm_v128_load(&dx[k])));
		gxCount(GXC_LOCO_SIMD_ANGLES, k);
#endif
		for (; k < m; ++k)
			a[k] = gxLocoAtan2(dy[k], dx[k]);
		for (int j = 0; j < m; ++j)
		{
			GxCpopRow &row = s_gxCpop[rows[j]];
			row.angleFrame = ctx.frame; row.angleDy = dy[j]; row.angleDx = dx[j]; row.angle = a[j];
		}
	}
}

// switch locoKernel (eighth word bit 8): the two terrain checks every ground locomotor's
// moveTowardsPosition makes at the unit's position (valid movement terrain for its locomotor, the layer
// height under it), for every unit the route kernel just served, before any of them moves.
// Kernel over slots list[begin, end) (GxPkKernel). reads: its own s_gxCpop rows, the unit's locomotor and
// layer, the pathfinder grid and the terrain heights (nobody moves during this phase); writes: its own rows'
// ground fields. No counters, allocation or shared writes.
static void gxLocoGroundKernel(void *ctxp, int begin, int end, int)
{
	const GxMoveCtx &ctx = *static_cast<const GxMoveCtx *>(ctxp);
	const UnsignedInt frame = ctx.frame;
	for (int i = begin; i < end; ++i)
	{
		GxCpopRow &row = s_gxCpop[ctx.list[i]];
		row.groundFrame = ~0u;
		if (row.frame != frame)
			continue;
		Object *obj = TheGxUnitStore.obj[ctx.list[i]];
		AIUpdateInterface *ai = obj ? obj->getAI() : nullptr;
		const Locomotor *loco = ai ? ai->getCurLocomotor() : nullptr;
		if (!loco)
			continue;
		row.groundLoco = loco;
		row.groundLayer = obj->getLayer();
		row.groundValid = TheAI->pathfinder()->validMovementTerrain(row.groundLayer, const_cast<Locomotor *>(loco), &row.pos);
		row.groundH = TheTerrainLogic->getLayerHeight(row.pos.x, row.pos.y, row.groundLayer);
		row.groundFrame = frame;
	}
}

#ifdef __EMSCRIPTEN__
extern int GLES3_Page_Switches();
#endif
// locoKernel: the stored terrain checks when the unit is still where they were made, on the same layer
Bool gxTakeLocoGround(const Object *obj, const Locomotor *loco, const Coord3D &pos, Bool &valid, Real &h)
{
	const int s = obj->gxStoreSlot();
	if (s < 0 || s >= (int)s_gxCpop.size())
		return FALSE;
	const GxCpopRow &row = s_gxCpop[s];
	if (row.groundFrame != TheGameLogic->getFrame() || row.groundLoco != loco || row.groundLayer != obj->getLayer()
		|| row.pos.x != pos.x || row.pos.y != pos.y || row.pos.z != pos.z)
		return FALSE;
	valid = row.groundValid; h = row.groundH;
#ifdef __EMSCRIPTEN__
	if (GLES3_Page_Switches() & 2097152)	// verify mode: the same answers as the inline checks
	{
		static int s_checked = 0, s_bad = 0;
		const Bool v = TheAI->pathfinder()->validMovementTerrain(obj->getLayer(), const_cast<Locomotor *>(loco), &pos);
		const Real hh = TheTerrainLogic->getLayerHeight(pos.x, pos.y, obj->getLayer());
		if ((v != valid || hh != h) && ++s_bad <= 20) printf("GXVERIFY locoKernel mismatch: object %u\n", obj->getID());
		if (++s_checked % 100000 == 0) printf("GXVERIFY locoKernel checked %d, mismatches %d\n", s_checked, s_bad);
	}
#endif
	return TRUE;
}

Bool gxTakeLocoAngle(const Object *obj, Real dy, Real dx, Real &angle)
{
	const int s = obj->gxStoreSlot();
	if (s < 0 || s >= (int)s_gxCpop.size())
		return FALSE;
	const GxCpopRow &row = s_gxCpop[s];
	if (row.angleFrame != TheGameLogic->getFrame() || row.angleDy != dy || row.angleDx != dx)
		return FALSE;
	angle = row.angle;
	gxCount(GXC_LOCO_ANGLE_HITS);
#ifdef __EMSCRIPTEN__
	if (GLES3_Page_Switches() & 2097152)	// verify mode: the SIMD lane against the scalar formula
	{
		static int s_checked = 0, s_bad = 0;
		const Real ref = gxLocoAtan2(dy, dx);
		if (memcmp(&ref, &angle, sizeof(Real)) != 0)
		{
			if (++s_bad <= 20)
				printf("GXVERIFY locoSimd mismatch dy %.9g dx %.9g simd %.9g scalar %.9g\n", dy, dx, angle, ref);
		}
		const double libm = atan2((double)dy, (double)dx);
		static double s_maxErr = 0.0;
		double e = fabs(libm - angle); if (e > 3.14159265358979) e = fabs(e - 2 * 3.14159265358979);
		if (e > s_maxErr) s_maxErr = e;
		if (++s_checked % 20000 == 0)
			printf("GXVERIFY locoSimd checked %d, mismatches %d, max error vs libm %.3g rad\n", s_checked, s_bad, s_maxErr);
	}
#endif
	return TRUE;
}

void gxRunMovementPass()
{
	static std::vector<int> s_list;	// copy: a step may change masks (the store rebuilds its list)
	GxTimeScope gxTimeMove(GXT_MOVE);
	s_list = TheGxUnitStore.pass(GXB_MOVE);
	gxCount(GXC_MOVE_UNITS, s_list.size());
	extern bool gxMatchRule(unsigned int rule);
	if (gxMatchRule(131072 /* GXRULE_UPDATE_PASSES */) && !s_list.empty())
	{
		if ((int)s_gxCpop.size() < TheGxUnitStore.size())
		{
			GxCpopRow none; none.frame = ~0u; none.angleFrame = ~0u; none.groundFrame = ~0u; none.groundLoco = nullptr; none.groundLayer = LAYER_GROUND; none.groundH = 0; none.groundValid = FALSE; none.path = nullptr; none.pos.zero();
			s_gxCpop.resize(TheGxUnitStore.size() + 256, none);
		}
		GxTimeScope gxTimeKernel(GXT_MOVE_KERNEL);
		// prepare, main thread: every route's flat segments, so the kernel never allocates (cpopSegments)
		extern int GLES3_Page_Switches3();
		if (GLES3_Page_Switches3() & 1)
			for (size_t i = 0; i < s_list.size(); ++i)
			{
				Object *obj = TheGxUnitStore.obj[s_list[i]];
				AIUpdateInterface *ai = obj && !obj->isDestroyed() ? obj->getAI() : nullptr;
				if (ai && ai->getPath())
					ai->getPath()->gxPrepareSegs();
			}
		// kernels: switch moveJobs (ninth word bit 8; same game) runs each as one fork/join on the job core
		// (gxParallelFor; workers when jobSystem is on); off, serial chunks in row order. Verify mode stays
		// serial (its GXVERIFY tallies are shared). Every kernel writes only its own rows, so the order the
		// chunks run in changes nothing.
		extern int GLES3_Page_Switches(), GLES3_Page_Switches9();
		const Bool gxJobs = (GLES3_Page_Switches9() & 256) != 0 && (GLES3_Page_Switches() & 2097152) == 0;
		auto gxRun = [gxJobs](GxPkKernel k, void *c, int count) { if (gxJobs) gxParallelFor(k, c, count, GX_PK_CHUNK); else gxPkFor(k, c, count); };
		static GxPkSinks s_sinks;
		GxMoveCtx ctx = { s_list.data(), TheGameLogic->getFrame(), &s_sinks };
		const int n = (int)s_list.size();
		s_sinks.prepare(gxPkChunks(n));
		gxRun(gxMoveKernel, &ctx, n);
		if (gxMatchRule(GXRULE_LOCO_SIMD))
			gxRun(gxLocoAngleKernel, &ctx, n);
		extern int GLES3_Page_Switches8();
		if (GLES3_Page_Switches8() & 256)
			gxRun(gxLocoGroundKernel, &ctx, n);
		s_sinks.merge();
	}
	// apply, in object-ID order: locomotion, physics forces, positions, grid marks
	for (size_t i = 0; i < s_list.size(); ++i)
	{
		Object *obj = TheGxUnitStore.obj[s_list[i]];
		if (!obj || obj->isDestroyed())
			continue;
		AIUpdateInterface *ai = obj->getAI();
		if (ai)
			ai->gxMovementPassStep();
		else
			TheGxUnitStore.setMask(obj, 0, GXB_BIT(GXB_MOVE));
	}
}

//-------------------------------------------------------------------------------------------------
UpdateSleepTime AIUpdateInterface::update()
{
	//DEBUG_LOG(("AIUpdateInterface frame %d: %08lx",TheGameLogic->getFrame(),getObject()));

	USE_PERF_TIMER(AIUpdateInterface_update)

	GXROW_AIUPDATEINTERFACE.isInUpdate = TRUE;

	GXROW_AIUPDATEINTERFACE.completedWaypoint = nullptr; // Reset so state machine update can set it if we just completed the path.

	// assume we can sleep forever, unless the state machine (or turret, etc) demand otherwise
	UpdateSleepTime subMachineSleep = UPDATE_SLEEP_FOREVER;

	StateReturnType stRet = getStateMachine()->updateStateMachine();

	if (IS_STATE_SLEEP(stRet))
	{
		Int frames = GET_STATE_SLEEP_FRAMES(stRet);
		if (frames < subMachineSleep)
			subMachineSleep = UPDATE_SLEEP(frames);
	}
	else
	{
		// it's STATE_CONTINUE, STATE_SUCCESS, or STATE_FAILURE,
		// any of which will probably require next frame
		subMachineSleep = UPDATE_SLEEP_NONE;
	}

	// note that this is all OK with sleepiness, since GXROW_AIUPDATEINTERFACE.movementComplete can
	// only be set via our statemachine (via friend_startingMove or friend_endMove),
	// which we just called. thus we should
	// never have worry about waking ourselves up when this changes, since
	// if it changes the code will always flow thru here anyway. (srj)
	if (GXROW_AIUPDATEINTERFACE.movementComplete)
	{
		setQueueForPathTime(0);

		// destroy path
		destroyPath();
		setLocomotorGoalNone();

		getObject()->clearModelConditionState(MODELCONDITION_MOVING);

		Coord3D goalPos;
		if (TheAI->pathfinder()->goalPosition(getObject(), &goalPos))
		{
			// Pop to goal - This shouldn't happen (often), but make sure we got to where we're going.
			Real dx = goalPos.x-getObject()->getPosition()->x;
			Real dy = goalPos.y-getObject()->getPosition()->y;
			if (dx*dx+dy*dy>=PATHFIND_CELL_SIZE_F*PATHFIND_CELL_SIZE_F)
			{
				// Too far, so just grid current pos.
				goalPos = *getObject()->getPosition();
				TheAI->pathfinder()->snapPosition(getObject(), &goalPos);
			}
			setFinalPosition(&goalPos);
			TheAI->pathfinder()->updateGoal(getObject(), &goalPos, getObject()->getLayer());
		}
		GXROW_AIUPDATEINTERFACE.movementComplete = FALSE;
		ignoreObstacle(nullptr);
	}

	UnsignedInt now = TheGameLogic->getFrame();
	if (GXROW_AIUPDATEINTERFACE.queueForPathFrame != 0)
	{
		if (now >= GXROW_AIUPDATEINTERFACE.queueForPathFrame)
		{
			TheAI->pathfinder()->queueForPath(getObject()->getID());
			setQueueForPathTime(0);
		}
		else
		{
			UnsignedInt sleepForPathDelta = GXROW_AIUPDATEINTERFACE.queueForPathFrame - now;
			if (sleepForPathDelta < subMachineSleep)
				subMachineSleep = UPDATE_SLEEP(sleepForPathDelta);
		}
	}

	Object *obj = getObject();

	if (! obj->isEffectivelyDead() &&
			! obj->isDisabledByType( DISABLED_PARALYZED ) &&
			! obj->isDisabledByType( DISABLED_UNMANNED ) &&
			! obj->isDisabledByType( DISABLED_EMP ) &&
			! obj->isDisabledByType( DISABLED_SUBDUED ) &&
			! obj->isDisabledByType( DISABLED_HACKED ) )
	{
		// If we are dead, don't let the turrets do anything anymore, or else they will keep attacking
		for (int i = 0; i < MAX_TURRETS; ++i)
		{
			if (GXROW_AIUPDATEINTERFACE.turretAI[i])
			{
				UpdateSleepTime tmp = GXROW_AIUPDATEINTERFACE.turretAI[i]->updateTurretAI();
				if (tmp < subMachineSleep)
					subMachineSleep = tmp;
			}
		}
	}

	// must do death check outside of the state machine update, to avoid corruption
	if (isAiInDeadState() && !(getStateMachine()->getCurrentStateID() == AI_DEAD) )
	{
		/// @todo Yikes! If we are not interruptible, and we die, what do we do? (MSB)
		getStateMachine()->clear();
		getStateMachine()->setState( AI_DEAD );
		getStateMachine()->lock("AIUpdateInterface::update");
		// strangely, dead things need to NOT sleep at all. (but they don't stay dead for long,
		// so this is not too bad.)
		subMachineSleep = UPDATE_SLEEP_NONE;
	}

	// do this objects movement
	// web port (match rule moveAfterTick): locomotion runs for every unit in one pass after the
	// update queue (gxRunMovementPass), in this same order; the pass wakes us earlier if needed
	extern bool gxMatchRule(unsigned int rule);
	if (gxMatchRule(32768 /* GXRULE_MOVE_AFTER_TICK */)) {
		gxSetMoving(TRUE);
	} else {
	UpdateSleepTime tmp = doLocomotor();
	if (tmp < subMachineSleep)
		subMachineSleep = tmp;
	}

#ifdef ALLOW_DEMORALIZE
	RELEASE_CRASH(("If ALLOW_DEMORALIZE is ever defined, this code must be redone to do proper SLEEPY updates. (srj)"));
	// update the demoralized frames if present
	if( GXROW_AIUPDATEINTERFACE.demoralizedFramesLeft > 0 )
	{
		setDemoralized( GXROW_AIUPDATEINTERFACE.demoralizedFramesLeft - 1 );
	}
#endif

#ifdef ALLOW_SURRENDER
	RELEASE_CRASH(("If ALLOW_SURRENDER is ever defined, this code must be redone to do proper SLEEPY updates. (srj)"));
	doSurrenderUpdateStuff();
#endif

	GXROW_AIUPDATEINTERFACE.isInUpdate = FALSE;

	if (GXROW_AIUPDATEINTERFACE.completedWaypoint != nullptr)
	{
		// sleep NONE here so that it will get reset next frame.
		// this happen infrequently, so it shouldn't be an issue.
		return UPDATE_SLEEP_NONE;
	}
	else
	{
#ifdef SLEEPY_AI
		return subMachineSleep;
#else
		return UPDATE_SLEEP_NONE;
#endif
	}
}



//-------------------------------------------------------------------------------------------------
/**
 * Append waypoint to queue for later movement
 */
Bool AIUpdateInterface::queueWaypoint( const Coord3D *pos )
{
	if (GXROW_AIUPDATEINTERFACE.waypointCount < MAX_WAYPOINTS)
	{
		GXROW_AIUPDATEINTERFACE.waypointQueue[ GXROW_AIUPDATEINTERFACE.waypointCount++ ] = *pos;
		return TRUE;
	}
	return FALSE;
}

//-------------------------------------------------------------------------------------------------
/**
 * Start moving along the waypoint path in the queue
 */
void AIUpdateInterface::executeWaypointQueue()
{
	// the dead don't listen very well
	if (isAiInDeadState())
		return;

//	m_actionStack->clear();

	if (GXROW_AIUPDATEINTERFACE.waypointCount > 0)
	{
		GXROW_AIUPDATEINTERFACE.waypointIndex = 0;
		GXROW_AIUPDATEINTERFACE.executingWaypointQueue = TRUE;
	}
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::clearWaypointQueue()
{
	GXROW_AIUPDATEINTERFACE.waypointCount = 0;
	GXROW_AIUPDATEINTERFACE.executingWaypointQueue = FALSE;
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::markAsDead()
{
	GXROW_AIUPDATEINTERFACE.isAiDead = TRUE;
	getObject()->setEffectivelyDead(TRUE);
	wakeUpNow();	// wake us up immediately so that our anim plays promptly!
}

//-------------------------------------------------------------------------------------------------
/* Returns TRUE if this ai has a higher path priority than the other one.
The way to have a higher priority is:
1. If the paths were assigned when both units were in the same ai group, we use the path priority assigned.
2. If not, the unit that is in front has the higher priority.
3. If exactly tied (usually beacause both units got unfortunately snapped to the same location), ObjectID is used
to break the tie.
*/
Bool AIUpdateInterface::hasHigherPathPriority(AIUpdateInterface *otherAI) const
{
	Object *other = otherAI->getObject();

	// Dozers have highest priority.
	if (getObject()->isKindOf(KINDOF_DOZER) && !other->isKindOf(KINDOF_DOZER)) {
		return TRUE;
	}
	if (!getObject()->isKindOf(KINDOF_DOZER) && other->isKindOf(KINDOF_DOZER)) {
		return FALSE;
	}

	// Vehicles always have higher priority than infantry.
	if (getObject()->isKindOf(KINDOF_VEHICLE) && other->isKindOf(KINDOF_INFANTRY)) {
		return TRUE;
	}
	if (getObject()->isKindOf(KINDOF_INFANTRY) && other->isKindOf(KINDOF_VEHICLE)) {
		return FALSE;
	}

	// The paths aren't of the same group, so see which unit is in front.
	Coord3D ourDir = *getObject()->getUnitDirectionVector2D();
	Coord3D otherDir = *other->getUnitDirectionVector2D();
	if (ourDir.x*otherDir.x + ourDir.y*otherDir.y <= 0) {
		return getObject()->getID() < other->getID();
	}
	Coord2D	combinedDir;
	combinedDir.x = ourDir.x + otherDir.x;
	combinedDir.y = ourDir.y + otherDir.y;
	Coord2D vectorToOther;
	vectorToOther.x = other->getPosition()->x - getObject()->getPosition()->x;
	vectorToOther.y = other->getPosition()->y - getObject()->getPosition()->y;
	// Dot product is our directions projected onto each other.
	Real dotProduct = combinedDir.x*vectorToOther.x	+ combinedDir.y*vectorToOther.y;
	if (dotProduct>0) return FALSE;  // other is ahead of us along our directional vector.
	if (dotProduct<0) return TRUE; // We are ahead of other.
	// Exactly equal.  Use object id's to break the tie.
	return getObject()->getID() < other->getID();
}

//-------------------------------------------------------------------------------------------------
/* Returns max speed we can have and not run into unit that is blocking us.
*/
Real AIUpdateInterface::calculateMaxBlockedSpeed(Object *other) const
{
	Coord3D ourDir = *getObject()->getUnitDirectionVector2D();
	Coord3D otherDir = *other->getUnitDirectionVector2D();
	// Dot product is our directions projected onto each other.
	Coord2D vectorToOther;
	vectorToOther.x = other->getPosition()->x - getObject()->getPosition()->x;
	vectorToOther.y = other->getPosition()->y - getObject()->getPosition()->y;
	vectorToOther.normalize();
	Real dotProduct = vectorToOther.x*otherDir.x	+ vectorToOther.y*otherDir.y;
	if (dotProduct<0) return 0; // They are running into us.

	Real speedFactor = dotProduct;
	PhysicsBehavior *otherPhysics = other->getPhysics();
	if (!otherPhysics) {
		return GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed;
	}
	Coord3D otherVel = *otherPhysics->getVelocity();
	otherVel.z = 0;
	// Calculate how fast other is moving away from us...
	Real awaySpeed = otherVel.length() * speedFactor;

	// Now calculate the amount we are moving relative to towards them...
	dotProduct = vectorToOther.x*ourDir.x	+ vectorToOther.y*ourDir.y;
	if (dotProduct<=0) {
		// Unexpected - we are moving away.  Shouldn't be blocked...
		return GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed;
	}
	Real maxSpeed = awaySpeed / dotProduct;
	if (other->getFormationID()!=NO_FORMATION_ID && getObject()->getFormationID()==other->getFormationID()) {
		maxSpeed *= 0.55f; // don't let formations crowd each other.
	}
	if (maxSpeed>GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed) return GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed;
	return maxSpeed;
}


//-------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::blockedBy(Object *other)
/* Returns TRUE if we are blocked from moving by the other object.*/
{
	Coord3D goalPos = *getStateMachine()->getGoalPosition();
	Object *obj = getObject();
	Coord3D pos = *obj->getPosition();
	ICoord2D goalCell = *getPathfindGoalCell();

	// If we are near our final goal, don't get stuck.
	if (goalCell.x>0 && goalCell.y>0) {
		Real dx = fabs(goalPos.x-pos.x);
		Real dy = fabs(goalPos.y-pos.y);
		if (dx<PATHFIND_CELL_SIZE_F && dy<PATHFIND_CELL_SIZE_F) {
			return FALSE; // If we're approaching our goal, ignore obstacles.
		}
	}

	Bool canCrush = obj->canCrushOrSquish(other, TEST_CRUSH_OR_SQUISH);
	if (canCrush) return FALSE; // just run over them.

	AIUpdateInterface* aiOther = other->getAI();

	if (!aiOther->isDoingGroundMovement()) {
		return FALSE; // Can't be blocked if the other is airborne.
	}
	if (!aiOther) return FALSE; // Ignore it.

	if (getCurLocomotor() && getCurLocomotor()->isMovingBackwards()) {
		return false; // don't collide.
	}
	Bool otherMoving = ( aiOther->gxRow().locomotorGoalType != NONE );
	Coord3D otherPos = *other->getPosition();
	Real dx = pos.x-otherPos.x;
	Real dy = pos.y-otherPos.y;
	Real curDSqr = dx*dx+dy*dy;

	if (obj->isKindOf(KINDOF_INFANTRY) && other->isKindOf(KINDOF_INFANTRY)) {
		// Infantry doesn't tend to impede other infantry...
#ifdef INFANTRY_MOVES_THROUGH_INFANTRY
		if (!otherMoving) {
			return FALSE;  // Infantry can run through other infantry.
		}
		return FALSE;
#else
		// If we are crossing, just pass through.
		Coord3D ourDir = *obj->getUnitDirectionVector2D();
		Coord3D theirDir = *other->getUnitDirectionVector2D();
		// Dot product is our directions projected onto each other.
		Real dotProduct = ourDir.x*theirDir.x	+ ourDir.y*theirDir.y;
		if (dotProduct<=0.25) return FALSE;  // we are not moving in the same direction.
#endif
	}

	if (curDSqr < PATHFIND_CELL_SIZE_F*PATHFIND_CELL_SIZE_F*0.0001f) {
		// Somehow 2 units ended up on the same grid.
		// Lowest path priority wins.
		return (hasHigherPathPriority(aiOther));
	}

	// we've been blocked for a while.  If we're crossing, just move through.
	Coord3D ourDir = *obj->getUnitDirectionVector2D();
	Coord3D theirDir = *other->getUnitDirectionVector2D();
	// Dot product is our directions projected onto each other.
	Real dotProduct = ourDir.x*theirDir.x	+ ourDir.y*theirDir.y;
	if (getNumFramesBlocked()>LOGICFRAMES_PER_SECOND) {
		if (dotProduct<=0.0f) return FALSE;  // we are not moving in the same direction.
	}

	Real collisionAngle = ThePartitionManager->getRelativeAngle2D( obj, &otherPos );
	Real otherAngle = ThePartitionManager->getRelativeAngle2D( other, &pos );
	//DEBUG_LOG(("Collision angle %.2f, %.2f, %s, %x %s", collisionAngle*180/PI, otherAngle*180/PI, obj->getTemplate()->getName().str(), obj, other->getTemplate()->getName().str()));
	Real angleLimit = PI/4; // 45 degrees.
	if (collisionAngle>PI/2 || collisionAngle<-PI/2) {
		return FALSE; // we're moving away.
	}
	if (!otherMoving) angleLimit *= 0.75f;
	if (collisionAngle>angleLimit || collisionAngle<-angleLimit) {
		if (dotProduct<=0.0f) return FALSE;  // we are not moving in the same direction.
		if (otherMoving && (otherAngle>angleLimit || otherAngle<-angleLimit) ) {
			// See if we're running into each other.
			Coord3D ourDir = *obj->getUnitDirectionVector2D();
			Coord3D theirDir = *other->getUnitDirectionVector2D();
			dx += ourDir.x - theirDir.x;
			dy += ourDir.y - theirDir.y;
			if (curDSqr>dx*dx+dy*dy) {
				if (hasHigherPathPriority(aiOther)) {
					// Lowest path priority wins.
					return FALSE;
				}
			}	else {
				//DEBUG_LOG(("Moving Away From EachOther"));
				return FALSE;  // moving away, so no need for corrective action.
			}
		} else {
			return FALSE;	 // Off angle, and they're not moving, so we aren't moving into each other.
		}
	}


	if (!aiOther->isAiInDeadState())
	{
		return TRUE;
	}

	return FALSE;
}

//-------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::needToRotate()
/* Returns TRUE if we need to rotate to point in our path's direction.*/
{
	if (isWaitingForPath())
		return TRUE; // new path will probably require rotation.

	if (this->getCurLocomotor() && this->getCurLocomotor()->getWanderWidthFactor()>0.0f)
		return FALSE; // wanderers don't need to rotate.

	Real deltaAngle = 0;
	if (getPath())
	{
		ClosestPointOnPathInfo info;
		CRCDEBUG_LOG(("AIUpdateInterface::needToRotate() - calling computePointOnPath() for object %d", getObject()->getID()));
		getPath()->computePointOnPath(getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, *getObject()->getPosition(), info);
		deltaAngle = ThePartitionManager->getRelativeAngle2D( getObject(), &info.posOnPath );
	}

	if (fabs(deltaAngle)>PI/30)
	{
		return TRUE;
	}

	return FALSE;
}


//-------------------------------------------------------------------------------------------------
/* Returns TRUE if the physics collide should apply the force.  Normally not.
Also determines whether objects are blocked, and if so, if they are stuck.  jba.*/
Bool AIUpdateInterface::processCollision(PhysicsBehavior *physics, Object *other)
{

#ifdef DO_UNIT_TIMINGS
	return false;
#endif

	if (GXROW_AIUPDATEINTERFACE.ignoreCollisionsUntil > TheGameLogic->getFrame())
		return FALSE;

	if (GXROW_AIUPDATEINTERFACE.canPathThroughUnits)
		return FALSE;

	AIUpdateInterface* aiOther = other->getAI();
	if (aiOther == nullptr)
		return FALSE;

	Bool selfMoving = isMoving();
	Bool otherMoving = ( aiOther && aiOther->isMoving() );
	if (!isDoingGroundMovement()) return FALSE;
	if (!aiOther->isDoingGroundMovement()) return FALSE;
	if (selfMoving)
	{
		Bool blocked = blockedBy(other);
		if (blocked)
		{
			if (getObject()->isKindOf(KINDOF_INFANTRY))
			{
				// Panic bounces around.
				if (getStateMachine()->getCurrentStateID() == AI_PANIC)
				{
					return TRUE; // just bounce off of other humans.
				}
			}
			GXROW_AIUPDATEINTERFACE.isBlocked = TRUE; // we are blocked.
 			if (otherMoving && aiOther->isWaitingForPath())
			{
				return FALSE; // let them get their path;
			}

			Real maxSpeed = calculateMaxBlockedSpeed(other);
			if (maxSpeed < GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed)
			{
				GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed = maxSpeed;
			}

			if (!aiOther->isMovingAwayFrom(getObject())) {

				if (other->isKindOf(KINDOF_INFANTRY) && !getObject()->isKindOf(KINDOF_INFANTRY))
				{
					//Kris: Patch 1.01 -- November 5, 2003
					//Prevent busy units from being told to move out of the way!
					if( other->testStatus( OBJECT_STATUS_IS_USING_ABILITY ) || (other->getAI() && other->getAI()->isBusy()) )
					{
						return FALSE;
					}
					aiOther->aiMoveAwayFromUnit(getObject(), CMD_FROM_AI);
					return FALSE;
				}
#define dont_MOVE_AROUND // It just causes more problems than it fixes. jba.
#ifdef MOVE_AROUND
				if (GXROW_AIUPDATEINTERFACE.curLocomotor!= nullptr && (other->isKindOf(KINDOF_INFANTRY)==getObject()->isKindOf(KINDOF_INFANTRY))) {
					Real myMaxSpeed = GXROW_AIUPDATEINTERFACE.curLocomotor->getMaxSpeedForCondition(getObject()->getBodyModule()->getDamageState());
					Locomotor *hisLoco = aiOther->getCurLocomotor();
					if (hisLoco) {
						Real hisMaxSpeed = hisLoco->getMaxSpeedForCondition(other->getBodyModule()->getDamageState());
						if (hisMaxSpeed > 0.05 && hisMaxSpeed < 0.6f*myMaxSpeed)	{
							aiOther->aiMoveAwayFromUnit(getObject(), CMD_FROM_AI);
							return FALSE;
						}
					}
				}
#endif
			}

			//DEBUG_LOG(("Blocked %s, %x, %s", getObject()->getTemplate()->getName().str(), getObject(), other->getTemplate()->getName().str()));
			if (GXROW_AIUPDATEINTERFACE.blockedFrames==0) GXROW_AIUPDATEINTERFACE.blockedFrames = 1;
			if (!needToRotate())
			{
				// If we are already pointing in the right direction, we may be stuck.
				if (!otherMoving)
				{
					// Intense logging jba
					// DEBUG_LOG(("Blocked&Stuck !otherMoving"));
					GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = TRUE;
					return FALSE;
				}

				// See if other is blocked by us.
				if (aiOther->blockedBy(getObject()))
				{
					if (!aiOther->needToRotate())
					{
						// Deadlocked.
						if (!hasHigherPathPriority(aiOther))
						{
							// get out of his way.
							aiMoveAwayFromUnit(aiOther->getObject(), CMD_FROM_AI);
							//GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = TRUE;
							// Intense logging jba.
							// DEBUG_LOG(("Blocked&Stuck other is blockedByUs, has higher priority"));
						}
					}
				}
				else
				{
					// Just wait.
				}
			}
			else
			{
				// We are rotating, so don't accumulate blocked frames.
				GXROW_AIUPDATEINTERFACE.blockedFrames = 1;
			}
		}
	}
	else
	{
		if (isAiInDeadState())
		{
			// Dead infantry get pushed around by crushers.
			if (getObject()->isKindOf(KINDOF_INFANTRY) && other->canCrushOrSquish(getObject(), TEST_SQUISH_ONLY))
			{
				return TRUE;
			}
		}

		Coord3D otherPos = *other->getPosition();
		Real dx = getObject()->getPosition()->x - otherPos.x;
		Real dy = getObject()->getPosition()->y - otherPos.y;
		Real curDSqr = dx*dx+dy*dy;
		if (!otherMoving && curDSqr < PATHFIND_CELL_SIZE_F*PATHFIND_CELL_SIZE_F*0.25f)
		{
			if (this->getCurrentStateID() == AI_BUSY) {
				return false;
			}
			if (getObject()->testStatus(OBJECT_STATUS_IS_USING_ABILITY)) {
				return false;  // we are doing a special ability.  Shouldn't move at this time.  jba.
			}
			// jba intense debug
			//DEBUG_LOG(("*****Units ended up on top of each other.  Shouldn't happen."));
			if (isIdle()) {
				Coord3D safePosition = *getObject()->getPosition();

				TheAI->pathfinder()->adjustToPossibleDestination(getObject(), getLocomotorSet(), &safePosition);
				aiMoveToPosition( &safePosition, CMD_FROM_AI );
			}
			if (aiOther->isIdle()) {
				TheAI->pathfinder()->adjustToPossibleDestination(other, aiOther->getLocomotorSet(),
					&otherPos);
				aiOther->aiMoveToPosition( &otherPos, CMD_FROM_AI);
			}
		}
	}
	return FALSE;
}

//-------------------------------------------------------------------------------------------------
/**
 * See if we can do a quick path without pathfinding.
 */
Bool AIUpdateInterface::canComputeQuickPath()
{
	/* Basically, if a unit is moving through the air, we can quick path.  jba. */
	Bool landBound = FALSE;
	// Note - if a truck happens to pop into the air and gets a move to command, it still
	// needs to pathfind.  So only skip pathfinding for airborne things that can fly... jba.
	if (!(GXROW_AIUPDATEINTERFACE.locomotorSet.getValidSurfaces() & LOCOMOTORSURFACE_AIR))
  {
		landBound = TRUE;
	}

	Bool unitIsFlyingThroughTheAir = FALSE;
	if (landBound) {
		unitIsFlyingThroughTheAir = FALSE; // Land bound units never fly.
	}	else {
		if (!isDoingGroundMovement()) {
			// If it can fly, and it isn't moving on the ground, we're flying.
			unitIsFlyingThroughTheAir = TRUE;
		}
	}
	return unitIsFlyingThroughTheAir;
}

//-------------------------------------------------------------------------------------------------
/**
 * Create a quick path.  (Just places the start & end point as the path). jba.
 */
Bool AIUpdateInterface::computeQuickPath( const Coord3D *destination )
{
	// for now, quick path objects don't pathfind, generally airborne units
	// build a trivial one-node path containing destination


	// First, see if our path already goes to the destination.
	if (GXROW_AIUPDATEINTERFACE.path) {
		PathNode *closeNode = nullptr;
		closeNode = GXROW_AIUPDATEINTERFACE.path->getLastNode();
		if (closeNode && closeNode->getNextOptimized()==nullptr) {
			Real dxSqr = destination->x - closeNode->getPosition()->x;
			dxSqr *= dxSqr;
			Real dySqr = destination->y - closeNode->getPosition()->y;
			dySqr *= dySqr;
			Real dzSqr = destination->z - closeNode->getPosition()->z;
			dzSqr *= dzSqr;
			if (dxSqr+dySqr+dzSqr<0.25f) {
				return TRUE;
			}
		}
	}
	// destroy previous path
	destroyPath();
	if (getObject()->isKindOf(KINDOF_AIRCRAFT) && !getObject()->isKindOf(KINDOF_PROJECTILE)) {
		GXROW_AIUPDATEINTERFACE.path = TheAI->pathfinder()->getAircraftPath(getObject(), destination);
	} else {
		GXROW_AIUPDATEINTERFACE.path = newInstance(Path);
		GXROW_AIUPDATEINTERFACE.path->prependNode( destination, LAYER_GROUND );
		Coord3D pos = *getObject()->getPosition();
		pos.z = destination->z;
		GXROW_AIUPDATEINTERFACE.path->prependNode( &pos, getObject()->getLayer() );
		GXROW_AIUPDATEINTERFACE.path->getFirstNode()->setNextOptimized(GXROW_AIUPDATEINTERFACE.path->getFirstNode()->getNext());

		if (TheGlobalData->m_debugAI==AI_DEBUG_PATHS)
		{
			TheAI->pathfinder()->setDebugPath(GXROW_AIUPDATEINTERFACE.path);
		}
	}


	// timestamp when the path was created
	GXROW_AIUPDATEINTERFACE.pathTimestamp = TheGameLogic->getFrame();

	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
	return TRUE;
}

//-------------------------------------------------------------------------------------------------
// sharedRoutes: a free spot near a goal that many units were sent to. Spots are taken ring by ring
// outwards; the ring where the last spot for this goal cell was found is remembered for a few
// seconds, so the next unit starts there (one step back, in case a spot came free).
namespace {
struct GxSpotRing { Int x = 0, y = 0, ring = 0; UnsignedInt frame = 0; };
GxSpotRing s_gxSpotRings[32];
const Int GX_SPOT_MAX_RING = 40;	// 81x81 cells around the goal
}
static Bool gxFindSpotNearGoal(Object *obj, const LocomotorSet &locos, Coord3D *dest)
{
	ICoord2D c;
	TheAI->pathfinder()->worldToCell(dest, &c);
	const UnsignedInt now = TheGameLogic->getFrame();
	GxSpotRing *e = nullptr, *oldest = &s_gxSpotRings[0];
	for (GxSpotRing &r : s_gxSpotRings) {
		if (r.frame && r.x == c.x && r.y == c.y && now - r.frame < 5*LOGICFRAMES_PER_SECOND) { e = &r; break; }
		if (r.frame < oldest->frame) oldest = &r;
	}
	const Int first = e && e->ring > 1 ? e->ring - 1 : 1;	// ring 0 is the goal cell itself, which just failed
	Int found = 0;
	if (!TheAI->pathfinder()->gxAdjustDestinationRings(obj, locos, dest, first, GX_SPOT_MAX_RING, &found))
		return FALSE;
	if (!e) { e = oldest; e->x = c.x; e->y = c.y; }
	e->ring = found; e->frame = now;
	return TRUE;
}

//-------------------------------------------------------------------------------------------------
/**
 * Invoke the pathfinder to compute a path to the desired location.
 */
Bool AIUpdateInterface::computePath( PathfindServicesInterface *pathServices, Coord3D *destination )
{

	if (!GXROW_AIUPDATEINTERFACE.isBlockedAndStuck)	{
		destroyPath();
	}

	if (canComputeQuickPath())
	{
		return computeQuickPath(destination);
	}
	GXROW_AIUPDATEINTERFACE.retryPath = false;
	Region3D extent;
	TheTerrainLogic->getMaximumPathfindExtent(&extent);
	if (!extent.isInRegionNoZ(destination)) {
		// We're going off the map.
		Coord3D pos = *getObject()->getPosition();
		if (!extent.isInRegionNoZ(&pos))	{
			// We're starting off the map.  Since we're off the map, we can't pathfind so just build a path.
			return computeQuickPath(destination);
		}
	}

	// Special case of exit factory. jba.
	if ((GXROW_AIUPDATEINTERFACE.stateMachine->getCurrentStateID() == AI_FOLLOW_EXITPRODUCTION_PATH) && canPathThroughUnits()) {
		Bool ok = computeQuickPath(destination);
		if (ok) {
			TheAI->pathfinder()->moveAlliesAwayFromDestination(getObject(), *destination);
			setCanPathThroughUnits(false);
			setGoalPositionClipped(destination, CMD_FROM_AI);
			return ok;
		}
	}

	Path *theNewPath = nullptr;
	TheAI->pathfinder()->setIgnoreObstacleID( getIgnoredObstacleID() );

	Coord3D originalDestination = *destination;
	// sanity check - if destination cell is invalid, don't bother pathing

	LocomotorSurfaceTypeMask surfaces = GXROW_AIUPDATEINTERFACE.locomotorSet.getValidSurfaces();
	if (!GXROW_AIUPDATEINTERFACE.isFinalGoal && TheAI->pathfinder()->isLinePassable( getObject(), surfaces,
			getObject()->getLayer(), *getObject()->getPosition(), originalDestination, false, true)) {
		return computeQuickPath(destination);
	}

	PathfindLayerEnum destinationLayer = TheTerrainLogic->getLayerForDestination(destination);
	if (TheAI->pathfinder()->validMovementPosition( getObject()->getCrusherLevel()>0, destinationLayer, GXROW_AIUPDATEINTERFACE.locomotorSet, destination ) == FALSE)
	{
		theNewPath = nullptr;
	}
	else
	{
		// compute a ground-based path
		if (GXROW_AIUPDATEINTERFACE.isBlockedAndStuck) {
			theNewPath = pathServices->patchPath( getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet,
				getPath(), GXROW_AIUPDATEINTERFACE.isBlockedAndStuck);
		}	else {
			theNewPath = pathServices->findPath( getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, getObject()->getPosition(),
				destination);
		}
	}
	if (theNewPath==nullptr && GXROW_AIUPDATEINTERFACE.path==nullptr && !GXROW_AIUPDATEINTERFACE.isBlockedAndStuck && gxAiRule(8192))
	{
		// sharedRoutes: a group sent to one point all ask for the same cell, so after the first unit
		// takes it every other search fails and fell back to findClosestPath, which examines thousands
		// of cells. Take a free spot near the goal instead (a short spiral) and plan to that; long
		// routes then come from the shared flow field for the goal's area.
		Coord3D nearGoal = *destination;
		if (gxFindSpotNearGoal(getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, &nearGoal))
		{
			theNewPath = pathServices->findPath( getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, getObject()->getPosition(), &nearGoal);
			if (theNewPath)
				GXROW_AIUPDATEINTERFACE.retryPath = true;	// like the closest-path fallback: one more try for the real goal on arrival
		}
	}
	if (theNewPath==nullptr && GXROW_AIUPDATEINTERFACE.path==nullptr) {
		Real pathCostFactor = 0.0f;
		theNewPath = pathServices->findClosestPath( getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, getObject()->getPosition(),
			destination, GXROW_AIUPDATEINTERFACE.isBlockedAndStuck, pathCostFactor, FALSE );
		GXROW_AIUPDATEINTERFACE.retryPath = true;
	}
	TheAI->pathfinder()->setIgnoreObstacleID( INVALID_ID );
	if (theNewPath) {
		// destroy previous path
		destroyPath();
		GXROW_AIUPDATEINTERFACE.path = theNewPath;
		if (getCurLocomotor() && getCurLocomotor()->isUltraAccurate()) {
			// Move exactly to the destination.  Normal ground pathfinding moves to a gridded location.
			theNewPath->updateLastNode(&originalDestination);
		}
		setLocomotorGoalPositionOnPath();
 		if( !getObject()->isKindOf(KINDOF_NO_COLLIDE))// If I don't collide with things, I don't need to tell them to get out of the way
			TheAI->pathfinder()->moveAllies(getObject(), theNewPath);
	} else {
		// Keep using the old path.
 		if (GXROW_AIUPDATEINTERFACE.path && GXROW_AIUPDATEINTERFACE.isBlockedAndStuck) {
			destroyPath();
			// Stop and wait one second.

			setQueueForPathTime(LOGICFRAMES_PER_SECOND);
			Coord3D goalPos;
			Object *obj = getObject();
			goalPos = *obj->getPosition();
			TheAI->pathfinder()->snapPosition(obj, &goalPos);
			setFinalPosition(&goalPos);
			setLocomotorGoalNone();

			GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
			GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
			GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
		}
	}
	// timestamp when the path was created
	GXROW_AIUPDATEINTERFACE.pathTimestamp = TheGameLogic->getFrame();

	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
	if (GXROW_AIUPDATEINTERFACE.path)
		return TRUE;

	return FALSE;
}

//-------------------------------------------------------------------------------------------------
// The one gate for the game-changing AI rules (switch word 2): bit 12 lazyScans, bit 13
// sharedRoutes, bit 14 routeBudget. They change the game, so they are match rules (Common/GxMatchRules.h):
// the host's setting in network games, the recorded one in replays, the local switch in single player.
Bool AIUpdateInterface::gxAiRule(Int switchBit)
{
	extern bool gxMatchRule(unsigned int rule);
	const unsigned int rule = switchBit == 4096 ? 8 /* GXRULE_LAZY_SCANS */
		: switchBit == 8192 ? 64 /* GXRULE_SHARED_ROUTES */
		: switchBit == 16384 ? 128 /* GXRULE_ROUTE_BUDGET */ : 0;
	return rule != 0 && gxMatchRule(rule);
}

//-------------------------------------------------------------------------------------------------
/**
 * Invoke the pathfinder to compute a path to attack the current victim.
 */
Bool AIUpdateInterface::computeAttackPath( PathfindServicesInterface *pathServices, const Object *victim, const Coord3D* victimPos )
{
	//CRCDEBUG_LOG(("AIUpdateInterface::computeAttackPath() for object %d", getObject()->getID()));
	// See if it has been too soon.
	if (GXROW_AIUPDATEINTERFACE.pathTimestamp >= TheGameLogic->getFrame()-2)
	{
		// jba intense debug
		//CRCDEBUG_LOG(("Info - RePathing very quickly %d, %d.", GXROW_AIUPDATEINTERFACE.pathTimestamp, TheGameLogic->getFrame()));
		if (GXROW_AIUPDATEINTERFACE.path && GXROW_AIUPDATEINTERFACE.isBlockedAndStuck)
		{
			setIgnoreCollisionTime(2*LOGICFRAMES_PER_SECOND);
			GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
			GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
			GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
			return TRUE;
		}
	}
	Bool landBound = FALSE;
	// Note - if a truck happens to pop into the air and gets a move to command, it still
	// needs to pathfind.  So only skip pathfinding for airborne things that can fly... jba.
	if (!(GXROW_AIUPDATEINTERFACE.locomotorSet.getValidSurfaces() & LOCOMOTORSURFACE_AIR))
  {
		landBound = TRUE;
	}

	Object* source = getObject();
	if (!victim && !victimPos)
	{
		//CRCDEBUG_LOG(("AIUpdateInterface::computeAttackPath() - victim is null"));
		return FALSE;
	}

	PathfindLayerEnum victimLayer = LAYER_GROUND;
	if (victim) {
		victimLayer = victim->getLayer();
	}

	Weapon *weapon = source->getCurrentWeapon();
	if (!weapon)
	{
		DEBUG_CRASH(("no weapon in AIUpdateInterface::computeAttackPath"));
		return FALSE;
	}

	// is our weapon within attack range?
	// if so, just return TRUE with no path.
	if (victim != nullptr)
	{
		if (weapon->isWithinAttackRange(source, victim))
		{
			Bool viewBlocked = FALSE;
			if (isDoingGroundMovement() && !victim->isSignificantlyAboveTerrain())
			{
				viewBlocked = TheAI->pathfinder()->isAttackViewBlockedByObstacle(source, *source->getPosition(), victim, *victim->getPosition());
			}
			if (!viewBlocked)
			{
				destroyPath();
				//CRCDEBUG_LOG(("AIUpdateInterface::computeAttackPath() - target is in range and visible"));
				return TRUE;
			}

		}
	}
	else if (victimPos != nullptr)
	{
		if (weapon->isWithinAttackRange(source, victimPos))
		{
			Bool viewBlocked = FALSE;
			if (isDoingGroundMovement())
			{
				viewBlocked = TheAI->pathfinder()->isAttackViewBlockedByObstacle(source, *source->getPosition(), nullptr, *victimPos);
			}
			if (!viewBlocked) {
				destroyPath();
				//CRCDEBUG_LOG(("AIUpdateInterface::computeAttackPath() target pos is in range and visible"));
				return TRUE;
			}
		}
	}

	// Contact weapon
	if (weapon->isContactWeapon())
	{
		// Weapon is basically a contact weapon, like a car bomb.  The approach target logic
		// has been modified to let it approach the object, so just approach the target position.	jba.
		Coord3D tmp = *victimPos;
		destroyPath();
		if (this->getCurLocomotor())
		{
			getCurLocomotor()->setNoSlowDownAsApproachingDest(TRUE);
		}
		Bool ok = computePath(pathServices, &tmp);
		if (GXROW_AIUPDATEINTERFACE.path==nullptr) return false;
		Real dx, dy;
		dx = victimPos->x - GXROW_AIUPDATEINTERFACE.path->getLastNode()->getPosition()->x;
		dy = victimPos->y - GXROW_AIUPDATEINTERFACE.path->getLastNode()->getPosition()->y;
		if (sqr(dx)+sqr(dy) < sqr(PATHFIND_CELL_SIZE_F*3)) {
			if (GXROW_AIUPDATEINTERFACE.path)
			{
				GXROW_AIUPDATEINTERFACE.path->updateLastNode(victimPos); // jam in the coordinates of the target.
			}
		}
		dx = source->getPosition()->x - GXROW_AIUPDATEINTERFACE.path->getLastNode()->getPosition()->x;
		dy = source->getPosition()->y - GXROW_AIUPDATEINTERFACE.path->getLastNode()->getPosition()->y;
		if (sqr(dx)+sqr(dy) < sqr(PATHFIND_CELL_SIZE_F)) {
			// Very short path - we can't get to the goal.
			destroyPath();
			return false;
		}
		//CRCDEBUG_LOG(("AIUpdateInterface::computeAttackPath() is contact weapon"));
		return ok;
	}


	Coord3D localVictimPos;
	if (victim != nullptr)
	{
		if (victim->isKindOf(KINDOF_BRIDGE))
		{
			TBridgeAttackInfo info;
			TheTerrainLogic->getBridgeAttackPoints(victim, &info);
			Real distSqr1 = ThePartitionManager->getDistanceSquared( source, &info.attackPoint1, FROM_BOUNDINGSPHERE_3D );
			Real distSqr2 = ThePartitionManager->getDistanceSquared( source, &info.attackPoint2, FROM_BOUNDINGSPHERE_3D );
			if (distSqr2<distSqr1) {
 				localVictimPos = info.attackPoint2;
			} else {
 				localVictimPos = info.attackPoint1;
			}
		}
		else
		{
			localVictimPos = *victim->getPosition();
		}
	}
	else
	{
		localVictimPos = *victimPos;
	}

	localVictimPos.z = TheTerrainLogic->getLayerHeight( localVictimPos.x, localVictimPos.y, victimLayer );

	if (getObject()->isAboveTerrain() && !landBound)
	{
		// for now, airborne objects don't pathfind
		// build a trivial one-node path containing destination

		weapon->computeApproachTarget(getObject(), victim, &localVictimPos, 0, localVictimPos);
		//DEBUG_ASSERTCRASH(weapon->isGoalPosWithinAttackRange(getObject(), &localVictimPos, victim, victimPos, nullptr),
		//	("position we just calced is not acceptable"));

		// First, see if our path already goes to the destination.
		if (GXROW_AIUPDATEINTERFACE.path)
		{
			PathNode *startNode, *closeNode = nullptr;
			startNode = GXROW_AIUPDATEINTERFACE.path->getFirstNode();
			closeNode = startNode->getNextOptimized();
			if (closeNode && closeNode->getNextOptimized()==nullptr) {
				Real dxSqr = localVictimPos.x - closeNode->getPosition()->x;
				dxSqr *= dxSqr;
				Real dySqr = localVictimPos.y - closeNode->getPosition()->y;
				dySqr *= dySqr;
				if (dxSqr+dySqr<0.25f)
				{
					return TRUE;
				}
			}
		}
		// destroy previous path
		destroyPath();
		GXROW_AIUPDATEINTERFACE.path = newInstance(Path);
		GXROW_AIUPDATEINTERFACE.path->prependNode( &localVictimPos, LAYER_GROUND );
		Coord3D pos = *getObject()->getPosition();
		pos.z = localVictimPos.z;
		GXROW_AIUPDATEINTERFACE.path->prependNode( &pos, LAYER_GROUND );
		GXROW_AIUPDATEINTERFACE.path->getFirstNode()->setNextOptimized(GXROW_AIUPDATEINTERFACE.path->getFirstNode()->getNext());
		if (TheGlobalData->m_debugAI==AI_DEBUG_PATHS)
		{
			TheAI->pathfinder()->setDebugPath(GXROW_AIUPDATEINTERFACE.path);
		}
	}
	else
	{
		// destroy previous path
		destroyPath();

		TheAI->pathfinder()->setIgnoreObstacleID( getIgnoredObstacleID() );

		// compute a ground-based path
		GXROW_AIUPDATEINTERFACE.path = pathServices->findAttackPath( getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, getObject()->getPosition(),
			victim, &localVictimPos, weapon);
		if (GXROW_AIUPDATEINTERFACE.path) {
			Coord3D goal = *GXROW_AIUPDATEINTERFACE.path->getLastNode()->getPosition();
			if (!weapon->isGoalPosWithinAttackRange(getObject(), &goal, victim, &localVictimPos)) {
				// We didn't actually find a path we can attack from. [8/14/2003]
				// If the move is a short distance, just do a find closest path to our current
				// position.  This will unstack us if we are on top of another unit. jba.
				Coord3D objPos = *getObject()->getPosition();
				goal.sub(&objPos);
				if (goal.length()<3*PATHFIND_CELL_SIZE_F) {
					destroyPath();
					TheAI->pathfinder()->adjustDestination(getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, &objPos);
					GXROW_AIUPDATEINTERFACE.path = pathServices->findClosestPath(getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, getObject()->getPosition(),
								&objPos, false, 0.2f, true );
				}
				if (GXROW_AIUPDATEINTERFACE.path==nullptr) {
					return false;
				}
			}
			goal = *GXROW_AIUPDATEINTERFACE.path->getLastNode()->getPosition();
			TheAI->pathfinder()->updateGoal(getObject(), &goal, TheTerrainLogic->getLayerForDestination(&goal));
			if (GXROW_AIUPDATEINTERFACE.path->getBlockedByAlly())
			{
	 			if( !getObject()->isKindOf(KINDOF_NO_COLLIDE))// If I don't collide with things, I don't need to tell them to get out of the way
					TheAI->pathfinder()->moveAllies(getObject(), GXROW_AIUPDATEINTERFACE.path);
			}
		}
		TheAI->pathfinder()->setIgnoreObstacleID( INVALID_ID );
	}

	// timestamp when the path was created
	GXROW_AIUPDATEINTERFACE.pathTimestamp = TheGameLogic->getFrame();

	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
	//CRCDEBUG_LOG(("AIUpdateInterface::computeAttackPath() done"));
	if (GXROW_AIUPDATEINTERFACE.path)
		return TRUE;

	return FALSE;
}

//-------------------------------------------------------------------------------------------------
/**
 * Destroy the current path, and set it to null
 */
void AIUpdateInterface::destroyPath()
{
	// destroy previous path
	deleteInstance(GXROW_AIUPDATEINTERFACE.path);
	GXROW_AIUPDATEINTERFACE.path = nullptr;
	GXROW_AIUPDATEINTERFACE.gxCoarse = FALSE;

	GXROW_AIUPDATEINTERFACE.waitingForPath = FALSE; // we no longer need it.
	//CRCDEBUG_LOG(("AIUpdateInterface::destroyPath() - GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE for object %d", getObject()->getID()));
	GXROW_AIUPDATEINTERFACE.isAttackPath = FALSE;
	setLocomotorGoalNone();
}

//-------------------------------------------------------------------------------------------------
/**
 * This is used by the internal move to state to indicate that a move started.
 */
void AIUpdateInterface::friend_startingMove()
{
	GXROW_AIUPDATEINTERFACE.movementComplete = FALSE; // we aren't finished moving.
	GXROW_AIUPDATEINTERFACE.isMoving = TRUE;
	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
}

//-------------------------------------------------------------------------------------------------
/**
 * This is used by the internal move to state to indicate that a move completed.
 */
void AIUpdateInterface::friend_endingMove()
{
	GXROW_AIUPDATEINTERFACE.movementComplete = TRUE;
	GXROW_AIUPDATEINTERFACE.isMoving = FALSE;
}

//-------------------------------------------------------------------------------------------------
/**
 * This is used by the jetai to set a specific path.
 */
void AIUpdateInterface::friend_setPath(Path *path)
{
	destroyPath();
	GXROW_AIUPDATEINTERFACE.path = path;
}

//-------------------------------------------------------------------------------------------------
/**
 * This is used by the guard tunnel network state to set a target object.
 */
void AIUpdateInterface::friend_setGoalObject(Object *obj)
{
	Bool locked = getStateMachine()->isLocked();
	getStateMachine()->unlock();
	getStateMachine()->setGoalObject(obj);
	if (locked) {
		getStateMachine()->lock("Friend_setGlobalObject re-locking");
	}
}

//-------------------------------------------------------------------------------------------------
/** Is there a path at all that exists from us to the destination location */
//-------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::isPathAvailable( const Coord3D *destination ) const
{

	// sanity
	if( destination == nullptr )
		return FALSE;

	const Coord3D *myPos = getObject()->getPosition();

	return TheAI->pathfinder()->clientSafeQuickDoesPathExist( GXROW_AIUPDATEINTERFACE.locomotorSet, myPos, destination );

}

//-------------------------------------------------------------------------------------------------
/** Is there a path (computed using the less accurate but quick method )
	* at all that exists from us to the destination location */
//-------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::isQuickPathAvailable( const Coord3D *destination ) const
{

	// sanity
	if( destination == nullptr )
		return FALSE;

	const Coord3D *myPos = getObject()->getPosition();

#if RTS_GENERALS && RETAIL_COMPATIBLE_PATHFINDING
	return TheAI->pathfinder()->clientSafeQuickDoesPathExist(GXROW_AIUPDATEINTERFACE.locomotorSet, myPos, destination);
#else
	return TheAI->pathfinder()->clientSafeQuickDoesPathExistForUI(GXROW_AIUPDATEINTERFACE.locomotorSet, myPos, destination);
#endif

}




//-------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::isValidLocomotorPosition(const Coord3D* pos) const
{
	return TheAI->pathfinder()->validMovementPosition( getObject()->getCrusherLevel()>0, getObject()->getLayer(), GXROW_AIUPDATEINTERFACE.locomotorSet, pos );
}

//-------------------------------------------------------------------------------------------------
DECLARE_PERF_TIMER(doLocomotor)
/**
 * Compute drive forces
 */
UpdateSleepTime AIUpdateInterface::doLocomotor()
{
	USE_PERF_TIMER(doLocomotor)

	if (getObject()->isKindOf(KINDOF_IMMOBILE))
		return UPDATE_SLEEP_FOREVER;

	chooseGoodLocomotorFromCurrentSet();

	if (GXROW_AIUPDATEINTERFACE.isBlocked)
	{
		++GXROW_AIUPDATEINTERFACE.blockedFrames;
	}
	else
	{
		GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	}

	GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;

	Bool blocked = GXROW_AIUPDATEINTERFACE.blockedFrames > 0;
	Bool requiresConstantCalling = TRUE;	// assume the worst.

	if (GXROW_AIUPDATEINTERFACE.curLocomotor)
	{
		GXROW_AIUPDATEINTERFACE.curLocomotor->setPhysicsOptions(getObject());

		if (isAiInDeadState() && !GXROW_AIUPDATEINTERFACE.curLocomotor->getLocomotorWorksWhenDead())
		{
			// now it's over, I'm dead, and I haven't done anything that I want,
			// or, I'm still alive, and there's nothing I want to do
		}
		else
		{
			switch (GXROW_AIUPDATEINTERFACE.locomotorGoalType)
			{
				case POSITION_EXPLICIT:
					{
						Real speed = GXROW_AIUPDATEINTERFACE.desiredSpeed;
						Real myMaxSpeed = GXROW_AIUPDATEINTERFACE.curLocomotor->getMaxSpeedForCondition(getObject()->getBodyModule()->getDamageState());
						if( speed == FAST_AS_POSSIBLE || speed > myMaxSpeed )
							speed = myMaxSpeed;
						GXROW_AIUPDATEINTERFACE.curLocomotor->locoUpdate_moveTowardsPosition(getObject(),
							GXROW_AIUPDATEINTERFACE.locomotorGoalData, 0.0f, speed, &blocked);
						GXROW_AIUPDATEINTERFACE.doFinalPosition = FALSE;
					}
					break;

				case POSITION_ON_PATH:
					{
						if (!getPath())
						{
							if (GXROW_AIUPDATEINTERFACE.waitingForPath)
							{
								return UPDATE_SLEEP_FOREVER;  // Can't move till we get our path.
							}
							DEBUG_LOG(("Dead %d, obj %s %x", isAiInDeadState(), getObject()->getTemplate()->getName().str(), getObject()));
#ifdef STATE_MACHINE_DEBUG
							DEBUG_LOG(("Waiting %d, state %s", GXROW_AIUPDATEINTERFACE.waitingForPath, getStateMachine()->getCurrentStateName().str()));
							GXROW_AIUPDATEINTERFACE.stateMachine->setDebugOutput(1);
#endif
							DEBUG_CRASH(("must have a path here (doLocomotor)"));
							break;
						}
						Coord3D goalPos;
						Real onPathDistToGoal;
						if (!isDoingGroundMovement())
						{
							// airborne locomotor.  Get the goal and distance direct to the goal, don't consider obstacles.
							onPathDistToGoal = getPath()->computeFlightDistToGoal(getObject()->getPosition(), goalPos);
						}
						else
						{
							// Compute the actual goal position along the path to move towards.  Consider
							// obstacles, and follow the intermediate path points.
							ClosestPointOnPathInfo info;
							CRCDEBUG_LOG(("AIUpdateInterface::doLocomotor() - calling computePointOnPath() for %s",
								DebugDescribeObject(getObject()).str()));
							if (!gxTakeKernelPoint(*getObject()->getPosition(), info))	// web port: the movement kernel's result
							{
								getPath()->computePointOnPath(getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, *getObject()->getPosition(), info);
								gxCount(GXC_MOVE_APPLY_POINTS);
							}
							onPathDistToGoal = info.distAlongPath;
							goalPos = info.posOnPath;
							// layer is a possible bridge in the path.  Check & set the layer if applicable.
							TheAI->pathfinder()->updateLayer(getObject(), info.layer);
						}

						Real speed = GXROW_AIUPDATEINTERFACE.desiredSpeed;
						Real myMaxSpeed = GXROW_AIUPDATEINTERFACE.curLocomotor->getMaxSpeedForCondition(getObject()->getBodyModule()->getDamageState());
						if( speed == FAST_AS_POSSIBLE || speed > myMaxSpeed )
							speed = myMaxSpeed;

						if (blocked && speed>GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed)
						{
							speed = GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed;
							if (GXROW_AIUPDATEINTERFACE.bumpSpeedLimit>speed) {
								GXROW_AIUPDATEINTERFACE.bumpSpeedLimit = speed;
							}
							GXROW_AIUPDATEINTERFACE.bumpSpeedLimit *= 0.95f;
							speed = GXROW_AIUPDATEINTERFACE.bumpSpeedLimit;
						}
						else
						{
							blocked = FALSE;
							if (GXROW_AIUPDATEINTERFACE.bumpSpeedLimit<FAST_AS_POSSIBLE) {
								if (GXROW_AIUPDATEINTERFACE.bumpSpeedLimit<speed*0.2f) {
									GXROW_AIUPDATEINTERFACE.bumpSpeedLimit = speed*0.2f;
								}
								GXROW_AIUPDATEINTERFACE.bumpSpeedLimit *= 1.05f;
							}
							if (speed>GXROW_AIUPDATEINTERFACE.bumpSpeedLimit) {
								speed = GXROW_AIUPDATEINTERFACE.bumpSpeedLimit;
							}
						}

						GXROW_AIUPDATEINTERFACE.curLocomotor->locoUpdate_moveTowardsPosition(getObject(), goalPos,
							onPathDistToGoal+getPathExtraDistance(), speed, &blocked);

						GXROW_AIUPDATEINTERFACE.doFinalPosition = FALSE;
					}
					break;

				case ANGLE:
					{
						GXROW_AIUPDATEINTERFACE.curLocomotor->locoUpdate_moveTowardsAngle(getObject(), GXROW_AIUPDATEINTERFACE.locomotorGoalData.x);
						GXROW_AIUPDATEINTERFACE.doFinalPosition = FALSE;
					}
					break;

				case NONE:
					{
						if (GXROW_AIUPDATEINTERFACE.doFinalPosition)
						{
							Coord3D pos = *getObject()->getPosition();
							Bool onGround = !getObject()->isAboveTerrain() && getObject()->getLayer() == LAYER_GROUND;
							Real dx = GXROW_AIUPDATEINTERFACE.finalPosition.x - pos.x;
							Real dy = GXROW_AIUPDATEINTERFACE.finalPosition.y - pos.y;
							Real dSqr = dx*dx+dy*dy;
							const Real DARN_CLOSE = 0.25f;
							if (dSqr < DARN_CLOSE)
							{
								GXROW_AIUPDATEINTERFACE.doFinalPosition = FALSE;
								if (onGround)
									GXROW_AIUPDATEINTERFACE.finalPosition.z = TheTerrainLogic->getGroundHeight( GXROW_AIUPDATEINTERFACE.finalPosition.x, GXROW_AIUPDATEINTERFACE.finalPosition.y );
								else
									GXROW_AIUPDATEINTERFACE.finalPosition.z = pos.z;
								getObject()->setPosition(&GXROW_AIUPDATEINTERFACE.finalPosition);
							}
							else
							{
								Real dist = sqrtf(dSqr);
								if (dist<1) dist = 1;
								pos.x += 2*PATHFIND_CELL_SIZE_F*dx/(dist*LOGICFRAMES_PER_SECOND);
								pos.y += 2*PATHFIND_CELL_SIZE_F*dy/(dist*LOGICFRAMES_PER_SECOND);
								if (onGround)
									pos.z = TheTerrainLogic->getGroundHeight( pos.x, pos.y );
								getObject()->setPosition(&pos);
							}
						}
						requiresConstantCalling = GXROW_AIUPDATEINTERFACE.curLocomotor->locoUpdate_maintainCurrentPosition(getObject());
					}
					break;
			}
		}

		if (!blocked && GXROW_AIUPDATEINTERFACE.blockedFrames>1)
		{
			GXROW_AIUPDATEINTERFACE.blockedFrames = 1;
		}

		// After our movement for the frame, update our AirborneTarget flag.
		if(getObject()->getHeightAboveTerrain() > GXROW_AIUPDATEINTERFACE.curLocomotor->getAirborneTargetingHeight() )
			getObject()->setStatus( MAKE_OBJECT_STATUS_MASK( OBJECT_STATUS_AIRBORNE_TARGET ) );
		else
			getObject()->clearStatus( MAKE_OBJECT_STATUS_MASK( OBJECT_STATUS_AIRBORNE_TARGET ) );

		GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed = FAST_AS_POSSIBLE;
	}

	if (GXROW_AIUPDATEINTERFACE.curLocomotor != nullptr
			&& GXROW_AIUPDATEINTERFACE.locomotorGoalType == NONE
			&& GXROW_AIUPDATEINTERFACE.doFinalPosition == FALSE
			&& GXROW_AIUPDATEINTERFACE.isBlocked == FALSE
			&& requiresConstantCalling == FALSE)
	{
		return UPDATE_SLEEP_FOREVER;
	}
	else
	{
		return UPDATE_SLEEP_NONE;
	}

}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::setLocomotorGoalPositionOnPath()
{
	GXROW_AIUPDATEINTERFACE.locomotorGoalType = POSITION_ON_PATH;
	GXROW_AIUPDATEINTERFACE.locomotorGoalData.zero();
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::setLocomotorGoalPositionExplicit(const Coord3D& newPos)
{
	GXROW_AIUPDATEINTERFACE.locomotorGoalType = POSITION_EXPLICIT;
	GXROW_AIUPDATEINTERFACE.locomotorGoalData = newPos;
#ifdef RTS_DEBUG
if (_isnan(GXROW_AIUPDATEINTERFACE.locomotorGoalData.x) || _isnan(GXROW_AIUPDATEINTERFACE.locomotorGoalData.y) || _isnan(GXROW_AIUPDATEINTERFACE.locomotorGoalData.z))
{
	DEBUG_CRASH(("NAN in setLocomotorGoalPositionExplicit"));
}
#endif
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::setLocomotorGoalOrientation(Real angle)
{
	GXROW_AIUPDATEINTERFACE.locomotorGoalType = ANGLE;
	GXROW_AIUPDATEINTERFACE.locomotorGoalData.x = angle;
#ifdef RTS_DEBUG
if (_isnan(GXROW_AIUPDATEINTERFACE.locomotorGoalData.x) || _isnan(GXROW_AIUPDATEINTERFACE.locomotorGoalData.y) || _isnan(GXROW_AIUPDATEINTERFACE.locomotorGoalData.z))
{
	DEBUG_CRASH(("NAN in setLocomotorGoalOrientation"));
}
#endif
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::setLocomotorGoalNone()
{
	GXROW_AIUPDATEINTERFACE.locomotorGoalType = NONE;
}

//-------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::isDoingGroundMovement() const
{

  if (getObject()->isDisabledByType( DISABLED_UNMANNED )
   && getObject()->isKindOf( KINDOF_PRODUCED_AT_HELIPAD ) )
  {
    return TRUE; // an unmanned helicopter gets grounded, eventually.
  }

	if (GXROW_AIUPDATEINTERFACE.locomotorSet.getValidSurfaces() == LOCOMOTORSURFACE_AIR)
	{
		return FALSE;  // air only loco.
	}

	if (GXROW_AIUPDATEINTERFACE.curLocomotor == nullptr)
	{
		return FALSE;	// No loco, so we aren't moving.
	}

	// Cur loco is air, so not ground.
	if (GXROW_AIUPDATEINTERFACE.curLocomotor->getLegalSurfaces() & LOCOMOTORSURFACE_AIR)
	{
		return FALSE;
	}

	// We are held, so not moving on ground.
	if( getObject()->isDisabledByType( DISABLED_HELD ) )
	{
		return FALSE;
	}

	// if we're airborne and "allowed to fall", we are probably deliberately in midair
	// due to rappel or accident...
	const PhysicsBehavior* physics = getObject()->getPhysics();
	if (getObject()->isAboveTerrain() && physics != nullptr && physics->getAllowToFall())
	{
		return FALSE;
	}

	// After all exceptions, we must be doing ground movement.
	//DEBUG_ASSERTLOG(getObject()->isSignificantlyAboveTerrain(), ("Object %s is significantly airborne but also doing ground movement. What?",getObject()->getTemplate()->getName().str()));
	return TRUE;
}

//-------------------------------------------------------------------------------------------------
/** Some aircraft (comanche in particular, which hover) shouldn't stack destinations.
Others, like missles, should stack destinations.  AdjustDestination in pathfinder unstacks
destinations, and this routine identifies non-ground units that should unstack. */

Bool AIUpdateInterface::isAircraftThatAdjustsDestination() const
{
	if (GXROW_AIUPDATEINTERFACE.curLocomotor == nullptr)
	{
		return FALSE;	// No loco, so we aren't moving.
	}

	if (GXROW_AIUPDATEINTERFACE.curLocomotor->getAppearance() == LOCO_HOVER)
	{
		return TRUE;	// Hover adjusts.
	}
	if (GXROW_AIUPDATEINTERFACE.curLocomotor->getAppearance() == LOCO_WINGS)
	{
		return TRUE; // wings adjusts.
	}
	if (GXROW_AIUPDATEINTERFACE.curLocomotor->getAppearance() == LOCO_THRUST)
	{
		return FALSE; // thrust doesn't adjust.
	}

	return FALSE;
}

//-------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::getTreatAsAircraftForLocoDistToGoal() const
{
	Bool treatAsAircraft = !isDoingGroundMovement();
	if (getPathExtraDistance() > PATHFIND_CLOSE_ENOUGH)
	{
		// We are following a waypoint or other multiple point path, so use the "easy" success criteria.
		treatAsAircraft = TRUE;
	}
	if (GXROW_AIUPDATEINTERFACE.curLocomotor && GXROW_AIUPDATEINTERFACE.curLocomotor->getAppearance() == LOCO_HOVER)
	{
		// Hovercrafts are very sloppy.  So use aircraft tests for distance to goal.  jba.
		treatAsAircraft = TRUE;
	}
	return treatAsAircraft;
}

//-------------------------------------------------------------------------------------------------
Real AIUpdateInterface::getLocomotorDistanceToGoal()
{
	switch (GXROW_AIUPDATEINTERFACE.locomotorGoalType)
	{
		case POSITION_EXPLICIT:
			DEBUG_CRASH(("not yet implemented"));
			return 0.0f;

		case POSITION_ON_PATH:
			if (!getPath())
			{
				DEBUG_CRASH(("must have a path here (getLocomotorDistanceToGoal)"));
				return 0.0f;
			}
			else if (!GXROW_AIUPDATEINTERFACE.curLocomotor)
			{
				//DEBUG_LOG(("no locomotor here, so no dist. (this is ok.)"));
				return 0.0f;
			}
			else if( GXROW_AIUPDATEINTERFACE.curLocomotor->isCloseEnoughDist3D() || getObject()->isKindOf(KINDOF_PROJECTILE))
			{
				const Object *me = getObject();
				const Coord3D *dest = getGoalPosition();
				if (GXROW_AIUPDATEINTERFACE.path->getLastNode()) {
					dest = GXROW_AIUPDATEINTERFACE.path->getLastNode()->getPosition();
				}
				Real distance = ThePartitionManager->getDistanceSquared( me, dest, FROM_CENTER_3D );
				return sqrt( distance );// Other paths return dots of normalized vectors, so one sqrt ain't so bad
			}
			else
			{
				Coord3D goalPos;
				Bool treatAsAircraft = getTreatAsAircraftForLocoDistToGoal();
				Real dist;
				if (treatAsAircraft)
				{
					// airborne locomotor.  Get the goal and distance direct to the goal, don't consider obstacles.
					dist =  getPath()->computeFlightDistToGoal(getObject()->getPosition(), goalPos);
				}	else {
					// Ground based locomotor.
					ClosestPointOnPathInfo info;
					CRCDEBUG_LOG(("AIUpdateInterface::getLocomotorDistanceToGoal() - calling computePointOnPath() for object %d", getObject()->getID()));
					getPath()->computePointOnPath(getObject(), GXROW_AIUPDATEINTERFACE.locomotorSet, *getObject()->getPosition(), info);
					goalPos = info.posOnPath;
					dist = info.distAlongPath;
				}
				if (GXROW_AIUPDATEINTERFACE.path->getLastNode()) {
					goalPos = *GXROW_AIUPDATEINTERFACE.path->getLastNode()->getPosition();
				}
				// We are trying to get to goal.  So,
				// If the actual distance is farther, then use the actual distance so we get there.
				Real dx = goalPos.x - getObject()->getPosition()->x;
				Real dy = goalPos.y - getObject()->getPosition()->y;
				Real distSqr = dx*dx + dy*dy;

				if (treatAsAircraft)
				{
					if (sqr(dist) > distSqr)
					{
						return sqrt(distSqr);
					}
					else
					{
						return dist;
					}
				}

				if (dist<PATHFIND_CELL_SIZE_F || sqr(dist) < distSqr)
					return sqrtf(distSqr);
				else
					return dist;

			}

		case ANGLE:
		case NONE:
			// If it isn't a positional goal, we are there already.
			return 0.0f;
	}

	return 0.0f;
}


/**
 * Catch up with the rest of the team.
 */
void AIUpdateInterface::joinTeam()
{
	// the dead don't listen very well
	if (isAiInDeadState())
		return;

	if (getObject()->isMobile() == FALSE)
		return;

	chooseLocomotorSet(LOCOMOTORSET_NORMAL);
	getStateMachine()->clear();
	getStateMachine()->setGoalWaypoint(nullptr);
	Object *obj = getObject();
	Object *other = nullptr;
	Team *team = obj->getTeam();
	for (DLINK_ITERATOR<Object> iter = team->iterate_TeamMemberList(); !iter.done(); iter.advance())
	{
		Object *anObj = iter.cur();
		if (!anObj)
		{
			continue;
		}
		if (obj == anObj)
		{
			// it's us.
			continue;
		}
		else if (anObj->getAI())
		{
			if( !anObj->isDisabledByType( DISABLED_HELD ) )
			{
				other = anObj;
				break;
			}
		}
	}
	if (other) {
		AIUpdateInterface* ai = other->getAI();
		if (ai->isIdle()) {
			aiMoveToPosition(other->getPosition(), CMD_FROM_AI);
			return;
		}
		if (ai->getGoalObject()) {
			getStateMachine()->setGoalObject(ai->getGoalObject());
		} else {
			getStateMachine()->setGoalPosition(ai->getGoalPosition());
		}
		StateID	state = getCurrentStateID();
		setLastCommandSource( CMD_FROM_AI );
		// Match the state.
		getStateMachine()->setState( state );
	}

}

//-------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::isAllowedToRespondToAiCommands(const AICommandParms* parms) const
{
	// the dead don't listen very well
	// (unless they are seeking to feed on the brains of the living)
	// [urrr, need brains]
	if (getObject()->isEffectivelyDead())
		return FALSE;

	// We're catching the sleep mood here. AI Units that are asleep actually ignore all commands.
	// (See the AI Mood matrix for more info)
	UnsignedInt moodParms = getMoodMatrixValue();
	if ((moodParms & MM_Controller_AI) && (moodParms & MM_Mood_Sleep) && (parms->m_cmd != AICMD_MOVE_TO_POSITION_EVEN_IF_SLEEPING))
		return FALSE;

  const AIUpdateModuleData *data = getAIUpdateModuleData();

  Bool forbidden = data->m_forbidPlayerCommands;

  if ( parms->m_cmdSource == CMD_FROM_PLAYER && forbidden )
    return FALSE;
  // THIS IS JUST FOR THE SPECTREGUNSHIP FOR NOW...
  // IT LOCKS OUT USER INPUT,
  // ALLOWING ONLY THE SPECTREUPDATE TO COMMAND IT VIA CMD_FROM_AI
  // AUTHOR, LORENZEN... 5/15/03


	return TRUE;
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::aiDoCommand(const AICommandParms* parms)
{
	// TheSuperHackers @info The AiCommandParms for m_obj, m_otherObj and m_team should be null tested before use.
	// These variables could relate to a deleted object when a pending command is reconstituted.

	if (!isAllowedToRespondToAiCommands(parms))
		return;

#ifdef ALLOW_SURRENDER
	// surrendered items have very limited options, and only via AI cmds
	if (isSurrendered())
	{
		if (parms->m_cmdSource != CMD_FROM_AI)
			return;

		switch (parms->m_cmd)
		{
			case AICMD_MOVE_TO_POSITION:
			case AICMD_MOVE_TO_OBJECT:
			case AICMD_IDLE:
			case AICMD_ENTER:
			case AICMD_EXIT:
				break;

			default:
				DEBUG_LOG(("ignoring ai cmd due to surrender condition"));
				return;
		}
	}
#endif


	switch (parms->m_cmd)
	{
		case AICMD_MOVE_TO_POSITION:
		case AICMD_MOVE_TO_POSITION_EVEN_IF_SLEEPING:
			privateMoveToPosition(&parms->m_pos, parms->m_cmdSource);
			break;
		case AICMD_MOVE_TO_OBJECT:
			privateMoveToObject(parms->m_obj, parms->m_cmdSource);
			break;
		case AICMD_TIGHTEN_TO_POSITION:
			privateTightenToPosition(&parms->m_pos, parms->m_cmdSource);
			break;
		case AICMD_MOVE_TO_POSITION_AND_EVACUATE:
			privateMoveToAndEvacuate(&parms->m_pos, parms->m_cmdSource);
			break;
		case AICMD_MOVE_TO_POSITION_AND_EVACUATE_AND_EXIT:
			privateMoveToAndEvacuateAndExit(&parms->m_pos, parms->m_cmdSource);
			break;
		case AICMD_IDLE:
			privateIdle(parms->m_cmdSource);
			break;
		case AICMD_FOLLOW_WAYPOINT_PATH:
			privateFollowWaypointPath(parms->m_waypoint, parms->m_cmdSource);
			break;
		case AICMD_FOLLOW_WAYPOINT_PATH_AS_TEAM:
			privateFollowWaypointPathAsTeam(parms->m_waypoint, parms->m_cmdSource);
			break;
		case AICMD_FOLLOW_WAYPOINT_PATH_EXACT:
			privateFollowWaypointPathExact(parms->m_waypoint, parms->m_cmdSource);
			break;
		case AICMD_FOLLOW_WAYPOINT_PATH_AS_TEAM_EXACT:
			privateFollowWaypointPathAsTeamExact(parms->m_waypoint, parms->m_cmdSource);
			break;
		case AICMD_FOLLOW_PATH:
		{
			std::vector<Coord3D> coords = parms->m_coords;
			privateFollowPath(&coords, parms->m_obj, parms->m_cmdSource, FALSE);
			break;
		}
		case AICMD_FOLLOW_PATH_APPEND:
			privateFollowPathAppend(&parms->m_pos, parms->m_cmdSource);
			break;
		case AICMD_FOLLOW_EXITPRODUCTION_PATH:
		{
			std::vector<Coord3D> coords = parms->m_coords;
			privateFollowPath(&coords, parms->m_obj, parms->m_cmdSource, TRUE);
			break;
		}
		case AICMD_ATTACK_OBJECT:
			privateAttackObject(parms->m_obj, parms->m_intValue, parms->m_cmdSource);
			break;
		case AICMD_FORCE_ATTACK_OBJECT:
			privateForceAttackObject(parms->m_obj, parms->m_intValue, parms->m_cmdSource);
			break;
		case AICMD_GUARD_RETALIATE:
			privateGuardRetaliate( parms->m_obj, &parms->m_pos, parms->m_intValue, parms->m_cmdSource );
			break;
		case AICMD_ATTACK_TEAM:
			privateAttackTeam(parms->m_team, parms->m_intValue, parms->m_cmdSource);
			break;
		case AICMD_ATTACK_POSITION:
			privateAttackPosition(&parms->m_pos, parms->m_intValue, parms->m_cmdSource);
			break;
		case AICMD_ATTACKMOVE_TO_POSITION:
			privateAttackMoveToPosition(&parms->m_pos, parms->m_intValue, parms->m_cmdSource);
			break;
		case AICMD_ATTACKFOLLOW_WAYPOINT_PATH:
			privateAttackFollowWaypointPath(parms->m_waypoint, parms->m_intValue, FALSE, parms->m_cmdSource);
			break;
		case AICMD_ATTACKFOLLOW_WAYPOINT_PATH_AS_TEAM:
			privateAttackFollowWaypointPath(parms->m_waypoint, parms->m_intValue, TRUE, parms->m_cmdSource);
			break;
		case AICMD_HUNT:
			privateHunt(parms->m_cmdSource);
			break;
		case AICMD_ATTACK_AREA:
			privateAttackArea(parms->m_polygon, parms->m_cmdSource);
			break;
		case AICMD_REPAIR:
			privateRepair(parms->m_obj, parms->m_cmdSource);
			break;
#ifdef ALLOW_SURRENDER
		case AICMD_PICK_UP_PRISONER:
			privatePickUpPrisoner( parms->m_obj, parms->m_cmdSource );
			break;
		case AICMD_RETURN_PRISONERS:
			privateReturnPrisoners( parms->m_obj, parms->m_cmdSource );
			break;
#endif
		case AICMD_RESUME_CONSTRUCTION:
			privateResumeConstruction(parms->m_obj, parms->m_cmdSource);
			break;
		case AICMD_GET_HEALED:
			privateGetHealed(parms->m_obj, parms->m_cmdSource);
			break;
		case AICMD_GET_REPAIRED:
			privateGetRepaired(parms->m_obj, parms->m_cmdSource);
			break;
		case AICMD_ENTER://///////////////////////////////////////////////////////////////
			privateEnter(parms->m_obj, parms->m_cmdSource);
			break;
		case AICMD_DOCK:
			privateDock(parms->m_obj, parms->m_cmdSource);
			break;
		case AICMD_EXIT:////////////////////////////////////////////////////////////////////
			privateExit(parms->m_obj, parms->m_cmdSource);
			break;
		case AICMD_EXIT_INSTANTLY://///////////////////////////////////////////////////////
			privateExitInstantly( parms->m_obj, parms->m_cmdSource );
			break;
		case AICMD_EVACUATE://///////////////////////////////////////////////////////////
			privateEvacuate(parms->m_intValue, parms->m_cmdSource);
			break;
		case AICMD_EVACUATE_INSTANTLY:////////////////////////////////////////////////////
			privateEvacuateInstantly( parms->m_intValue, parms->m_cmdSource );
			break;
		case AICMD_EXECUTE_RAILED_TRANSPORT:
			privateExecuteRailedTransport( parms->m_cmdSource );
			break;
		case AICMD_GO_PRONE:
			privateGoProne(&parms->m_damage, parms->m_cmdSource);
			break;
		case AICMD_GUARD_POSITION:
		{
			//Kris: Aug 18, 2003 -- If you were retaliating and ordered to enter guard mode,
			//the state needs to be cleared before doing so or else we leave the state too
			//late and clear data AFTER we go into the new guard mode causing units to
			//move to zero (bottom left corner).
			AIStateMachine *state = getStateMachine();
			if( state && state->getCurrentStateID() == AI_GUARD_RETALIATE )
			{
				state->clear();
			}

			privateGuardPosition(&parms->m_pos, (GuardMode)parms->m_intValue, parms->m_cmdSource);
			break;
		}
		case AICMD_GUARD_OBJECT:
		{
			//Kris: Aug 18, 2003 -- If you were retaliating and ordered to enter guard mode,
			//the state needs to be cleared before doing so or else we leave the state too
			//late and clear data AFTER we go into the new guard mode causing units to
			//move to zero (bottom left corner).
			AIStateMachine *state = getStateMachine();
			if( state && state->getCurrentStateID() == AI_GUARD_RETALIATE )
			{
				state->clear();
			}

			privateGuardObject(parms->m_obj, (GuardMode)parms->m_intValue, parms->m_cmdSource);
			break;
		}
		case AICMD_GUARD_TUNNEL_NETWORK:
		{
			//Kris: Aug 18, 2003 -- If you were retaliating and ordered to enter guard mode,
			//the state needs to be cleared before doing so or else we leave the state too
			//late and clear data AFTER we go into the new guard mode causing units to
			//move to zero (bottom left corner).
			AIStateMachine *state = getStateMachine();
			if( state && state->getCurrentStateID() == AI_GUARD_RETALIATE )
			{
				state->clear();
			}

			privateGuardTunnelNetwork((GuardMode)parms->m_intValue, parms->m_cmdSource);
			break;
		}
		case AICMD_GUARD_AREA:
		{
			//Kris: Aug 18, 2003 -- If you were retaliating and ordered to enter guard mode,
			//the state needs to be cleared before doing so or else we leave the state too
			//late and clear data AFTER we go into the new guard mode causing units to
			//move to zero (bottom left corner).
			AIStateMachine *state = getStateMachine();
			if( state && state->getCurrentStateID() == AI_GUARD_RETALIATE )
			{
				state->clear();
			}

			privateGuardArea(parms->m_polygon, (GuardMode)parms->m_intValue, parms->m_cmdSource);
			break;
		}
		case AICMD_HACK_INTERNET:
			privateHackInternet( parms->m_cmdSource );
			break;
		case AICMD_FACE_OBJECT:
			privateFaceObject( parms->m_obj, parms->m_cmdSource );
			break;
		case AICMD_FACE_POSITION:
			privateFacePosition( &parms->m_pos, parms->m_cmdSource );
			break;
		case AICMD_RAPPEL_INTO:
			privateRappelInto( parms->m_obj, parms->m_pos, parms->m_cmdSource );
			break;
		case AICMD_COMBATDROP:
			privateCombatDrop( parms->m_obj, parms->m_pos, parms->m_cmdSource );
			break;
		case AICMD_COMMANDBUTTON:
			privateCommandButton( parms->m_commandButton, parms->m_cmdSource );
			break;
		case AICMD_COMMANDBUTTON_OBJ:
			privateCommandButtonObject( parms->m_commandButton, parms->m_obj, parms->m_cmdSource );
			break;
		case AICMD_COMMANDBUTTON_POS:
			privateCommandButtonPosition( parms->m_commandButton, &parms->m_pos, parms->m_cmdSource );
			break;
		case AICMD_WANDER:
			privateWander( parms->m_waypoint, parms->m_cmdSource );
			break;
		case AICMD_WANDER_IN_PLACE:
			privateWanderInPlace(parms->m_cmdSource);
			break;
		case AICMD_PANIC:
			privatePanic( parms->m_waypoint, parms->m_cmdSource );
			break;
		case AICMD_BUSY:
			privateBusy( parms->m_cmdSource );
			break;
		case AICMD_MOVE_AWAY_FROM_UNIT:
			privateMoveAwayFromUnit( parms->m_obj, parms->m_cmdSource );
			break;
		default:
			DEBUG_CRASH(("unhandled AI command!"));
			break;
	}
}


//-------------------------------------------------------------------------------------------------
// AI Command Interface implementation for AIUpdateInterface
//

/**
 * Move to given position(s)
 */
void AIUpdateInterface::privateMoveToPosition( const Coord3D *pos, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	if (!isIdle() && cmdSource == CMD_FROM_AI) {
		// This is an internally generated move to, and we are in a non-idle state. [8/19/2003]
		// Our state could be the source of this command, so
		// Move for 20 seconds [8/19/2003]
		// Things like attack state don't take kindly to being booted out unceremoniously. jba. [8/19/2003]
		setGoalPositionClipped(pos, cmdSource);
		GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
		GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
		GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
		getStateMachine()->setTemporaryState(AI_MOVE_TO, LOGICFRAMES_PER_SECOND * 20);
	} else {
		// Normal user or script command, just do it. [8/19/2003]
		getStateMachine()->clear();
		setGoalPositionClipped(pos, cmdSource);
		GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
		GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
		GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
		setLastCommandSource( cmdSource );
		getStateMachine()->setState( AI_MOVE_TO );
	}

}

//-------------------------------------------------------------------------------------------------
/**
 * Move to given object
 */
void AIUpdateInterface::privateMoveToObject( Object *obj, CommandSourceType cmdSource )
{
	// the dead don't listen very well
	if (GXROW_AIUPDATEINTERFACE.isAiDead)
		return;

	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	getStateMachine()->setGoalObject( obj );
	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_MOVE_TO );

}

//----------------------------------------------------------------------------------------
// Face a specified object -- succeed when facing
//----------------------------------------------------------------------------------------
void AIUpdateInterface::privateFaceObject( Object *obj, CommandSourceType cmdSource )
{
	if( !getObject()->isMobile() )
	{
		return;
	}

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	getStateMachine()->setGoalObject( obj );
	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_FACE_OBJECT );
}

//----------------------------------------------------------------------------------------
// Face a specified position -- succeed when facing
//----------------------------------------------------------------------------------------
void AIUpdateInterface::privateFacePosition( const Coord3D *pos, CommandSourceType cmdSource )
{
	if( !getObject()->isMobile() )
	{
		return;
	}

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	setGoalPositionClipped(pos, cmdSource);
	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_FACE_POSITION );
}

//----------------------------------------------------------------------------------------
// Rappel into target and devastate contents (if not empty).
// If target is null, rappel to ground.
//----------------------------------------------------------------------------------------
void AIUpdateInterface::privateRappelInto( Object *target, const Coord3D& pos, CommandSourceType cmdSource )
{

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	getStateMachine()->setGoalObject( target );
	setGoalPositionClipped(&pos, cmdSource);
	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_RAPPEL_INTO );
}


//----------------------------------------------------------------------------------------
/**
 * Move to given position(s)
 * If transportExits, transport returns and deletes itself.
 */
void AIUpdateInterface::privateMoveToAndEvacuate( const Coord3D *pos, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	setGoalPositionClipped(pos, cmdSource);
	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
	setLastCommandSource( cmdSource );

	GXROW_AIUPDATEINTERFACE.stateMachine->setState( AI_MOVE_AND_EVACUATE );
}

//----------------------------------------------------------------------------------------
/**
 * Move to given position(s)
 * If transportExits, transport returns and deletes itself.
 */
void AIUpdateInterface::privateMoveToAndEvacuateAndExit( const Coord3D *pos, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	setGoalPositionClipped(pos, cmdSource);
	GXROW_AIUPDATEINTERFACE.blockedFrames = 0;
	GXROW_AIUPDATEINTERFACE.isBlocked = FALSE;
	GXROW_AIUPDATEINTERFACE.isBlockedAndStuck = FALSE;
	setLastCommandSource( cmdSource );

	static NameKeyType key_DeliverPayloadAIUpdate = NAMEKEY("DeliverPayloadAIUpdate");
	DeliverPayloadAIUpdate *dp = (DeliverPayloadAIUpdate*)getObject()->findUpdateModule( key_DeliverPayloadAIUpdate );
	if( dp )
	{
		dp->deliverPayloadViaModuleData( pos );
	}
	else
	{
		getStateMachine()->setState( AI_MOVE_AND_EVACUATE_AND_EXIT);
	}

}

//----------------------------------------------------------------------------------------
/**
 * Enter idle state.
 */
void AIUpdateInterface::privateIdle(CommandSourceType cmdSource)
{
	if (getObject()->isKindOf(KINDOF_PROJECTILE))
		return;

	getStateMachine()->clear();
	getStateMachine()->setState( AI_IDLE );
	setLastCommandSource( cmdSource );

	ContainModuleInterface *contain = getObject()->getContain();
	if (contain)
	{
		const ContainedItemsList* items = contain->getContainedItemsList();
		if (items)
		{
			for (ContainedItemsList::const_iterator it = items->begin(); it != items->end(); ++it)
			{
				Object* obj = *it;
				AIUpdateInterface* ai = obj ? obj->getAI() : nullptr;
				if (ai)
					ai->aiIdle(cmdSource);
			}
		}
	}

}

//----------------------------------------------------------------------------------------
extern int GLES3_Page_Switches();
extern int GLES3_Page_Switches4();
Bool AIUpdateInterface::isIdle() const
{
	const AIStateMachine *state = getStateMachine();
	if (GLES3_Page_Switches4() & 64)	// dataBehaviors: the state machine keeps its current state's ID / idleness
	{
		const Bool idle = state->gxCachedStateID() == AI_IDLE || state->gxCachedIdle();
		if (GLES3_Page_Switches() & 2097152)	// verify mode
		{
			extern int gx_verify_mismatch, gx_verify_checked;
			const Bool old = state->getCurrentStateID() == AI_IDLE || state->isInIdleState();
			++gx_verify_checked;
			static int n = 0;
			if (old != idle) ++gx_verify_mismatch;
			if (old != idle || (++n % 200000) == 0)
				printf("GXVERIFY idle cache: %s, checked %d, mismatches %d\n", old == idle ? "ok" : "MISMATCH", gx_verify_checked, gx_verify_mismatch);
		}
		return idle;
	}
	if( state->getCurrentStateID() == AI_IDLE )
	{
		return TRUE;
	}
	return state->isInIdleState();
}

//----------------------------------------------------------------------------------------
Bool AIUpdateInterface::isAttacking() const
{
	return getStateMachine()->isInAttackState();
}

//----------------------------------------------------------------------------------------
//Definition of busy -- when explicitly in the busy state. Moving or attacking is not considered busy!
//----------------------------------------------------------------------------------------
Bool AIUpdateInterface::isBusy() const
{
	return getStateMachine()->isInBusyState();
}

//----------------------------------------------------------------------------------------
Bool AIUpdateInterface::isClearingMines() const
{
	// if we are attacking with an anti-mine weapon, we are clearing mines, regardless
	// of our target.

	if (!getObject()->testStatus(OBJECT_STATUS_IS_ATTACKING))
		return FALSE;

	const Weapon* weapon = getObject()->getCurrentWeapon();
	if (!weapon)
		return FALSE;

	if ((weapon->getAntiMask() & WEAPON_ANTI_MINE) == 0)
		return FALSE;

	return TRUE;
}

//----------------------------------------------------------------------------------------
/**
 * Take the shortest path towards pos in order to tighten up a formation
 */
void AIUpdateInterface::privateTightenToPosition( const Coord3D *pos, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;
	getStateMachine()->clear();
	getStateMachine()->setGoalObject( nullptr );
	setGoalPositionClipped(pos, cmdSource);
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_MOVE_AND_TIGHTEN );
}
//----------------------------------------------------------------------------------------
/**
 * Is this moving out of the way of another unit.
 */
Bool AIUpdateInterface::isMovingAwayFrom(Object *obj)	 const
{
	ObjectID id = obj->getID();
	if (GXROW_AIUPDATEINTERFACE.stateMachine->getTemporaryState() == AI_MOVE_OUT_OF_THE_WAY) {
		if (GXROW_AIUPDATEINTERFACE.moveOutOfWay1 == id) return TRUE;
		if (GXROW_AIUPDATEINTERFACE.moveOutOfWay2 == id) return TRUE;
	}
	return FALSE;
}
//----------------------------------------------------------------------------------------
/**
 * Is this moving out of the way of another unit.
 */
Bool AIUpdateInterface::isMoving() const
{
	if (isIdle()) {
		return false;
	}
	if (GXROW_AIUPDATEINTERFACE.locomotorGoalType != NONE) {
		return TRUE;
	}
	if (GXROW_AIUPDATEINTERFACE.isMoving) {
		return TRUE;
	}
	return FALSE;
}

//----------------------------------------------------------------------------------------
/**
 * Move out of the way of another unit.
 */
void AIUpdateInterface::privateMoveAwayFromUnit( Object *unit, CommandSourceType cmdSource )
{
	// the dead don't listen very well
	if (isAiInDeadState() || (getObject()->isMobile() == FALSE) || !isAllowedToMoveAwayFromUnit())
	{
		return;
	}

	// TheSuperHacker @bugfix Mauller 26/05/2025 Fix dereferencing a nullptr when a delayed ai command refers to a deleted object.
	// This can occur when a hacker is told to move away from an object when in its hacking state and is transitioning to a movement state.
	if (!unit)
		return;

	ObjectID id = unit->getID();
	if (GXROW_AIUPDATEINTERFACE.stateMachine->getTemporaryState() == AI_MOVE_OUT_OF_THE_WAY) {
		if (GXROW_AIUPDATEINTERFACE.moveOutOfWay1 == id) {
			if (GXROW_AIUPDATEINTERFACE.isBlocked) {
				setIgnoreCollisionTime(LOGICFRAMES_PER_SECOND*2); // cheat for 2 seconds.
			}
			return;
		}
		if (GXROW_AIUPDATEINTERFACE.moveOutOfWay2 == id) {
			if (GXROW_AIUPDATEINTERFACE.isBlocked) {
				setIgnoreCollisionTime(LOGICFRAMES_PER_SECOND*2); // cheat for 2 seconds.
			}
			return;
		}
	}
	GXROW_AIUPDATEINTERFACE.moveOutOfWay2 = GXROW_AIUPDATEINTERFACE.moveOutOfWay1;
	GXROW_AIUPDATEINTERFACE.moveOutOfWay1 = id;
	Object *obj2 = TheGameLogic->findObjectByID(GXROW_AIUPDATEINTERFACE.moveOutOfWay2);
	Path *path2 = nullptr;
	if (obj2 && obj2->getAI()) {
		path2 = obj2->getAI()->getPath();
	}

	Path* unitPath = nullptr;
	if (unit && unit->getAI()) {
		unitPath = unit->getAI()->getPath();
	}
	if (unitPath == nullptr) return;
	Path *newPath = TheAI->pathfinder()->getMoveAwayFromPath(getObject(), unit, unitPath, obj2, path2);
	if (newPath==nullptr && !canPathThroughUnits())	{
		setCanPathThroughUnits(TRUE);
		newPath = TheAI->pathfinder()->getMoveAwayFromPath(getObject(), unit, unitPath, obj2, path2);
	}

	if (newPath) {
		destroyPath();
		GXROW_AIUPDATEINTERFACE.path = newPath;
		wakeUpNow();
		GXROW_AIUPDATEINTERFACE.stateMachine->setTemporaryState(AI_MOVE_OUT_OF_THE_WAY, 10*LOGICFRAMES_PER_SECOND);
		if (GXROW_AIUPDATEINTERFACE.path)
		{
	 		if( !getObject()->isKindOf(KINDOF_NO_COLLIDE))// If I don't collide with things, I don't need to tell them to get out of the way
				TheAI->pathfinder()->moveAllies(getObject(), GXROW_AIUPDATEINTERFACE.path);
		}
	}

}

//----------------------------------------------------------------------------------------
/**
 * Start following the path from the given point
 */
void AIUpdateInterface::privateFollowWaypointPath( const Waypoint *way, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	getStateMachine()->setGoalWaypoint( way );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_FOLLOW_WAYPOINT_PATH_AS_INDIVIDUALS );
}

//----------------------------------------------------------------------------------------
/**
 * Start following the path from the given point
 */
void AIUpdateInterface::privateFollowWaypointPathExact( const Waypoint *way, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	getStateMachine()->setGoalWaypoint( way );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_FOLLOW_WAYPOINT_PATH_AS_INDIVIDUALS_EXACT );
}

//----------------------------------------------------------------------------------------
/**
 * Start following the path from the given point
 */
void AIUpdateInterface::privateFollowWaypointPathAsTeam( const Waypoint *way, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	getStateMachine()->setGoalWaypoint( way );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_FOLLOW_WAYPOINT_PATH_AS_TEAM );
}

//----------------------------------------------------------------------------------------
/**
 * Start following the path from the given point
 */
void AIUpdateInterface::privateFollowWaypointPathAsTeamExact( const Waypoint *way, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	getStateMachine()->setGoalWaypoint( way );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_FOLLOW_WAYPOINT_PATH_AS_TEAM_EXACT );
}

//----------------------------------------------------------------------------------------
void AIUpdateInterface::privateFollowPathAppend( const Coord3D *pos, CommandSourceType cmdSource )
{
	// We're adding a dynamic waypoint!
	Bool effectivelyMoving = isMoving() || isWaitingForPath();

	if (getAIStateType() == AI_FOLLOW_PATH && getStateMachine()->getGoalPathSize() > 0 && effectivelyMoving)
	{
		//We already have a path, so simply add the point to the end of it!
		getStateMachine()->addToGoalPath(pos);
	}
	else if (effectivelyMoving)
	{
		//Our unit is moving to a point already so simply add our waypoint after that point
		//and convert it to a waypoint command!
		std::vector<Coord3D> path;
		path.push_back( *getGoalPosition() );
		path.push_back( *pos );
		privateFollowPath( &path, nullptr, cmdSource, false );
	}
	else
	{
		//Hopefully we're idle or doing something that doesn't require movement.
		std::vector<Coord3D> path;
		path.push_back( *pos );
		privateFollowPath( &path, nullptr, cmdSource, false );
	}
}

//----------------------------------------------------------------------------------------
/**
 * Follow the path defined by the given array of points
 */
void AIUpdateInterface::privateFollowPath( std::vector<Coord3D>* path, Object *ignoreObject, CommandSourceType cmdSource, Bool exitProduction )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	// clear current state machine
	getStateMachine()->clear();

	if (!path->empty()) {
		const Coord3D goal = (*path)[path->size()-1];
		getStateMachine()->setGoalPosition(&goal);
	}
	// set path info
	getStateMachine()->setGoalPath( path );


	// set the command source
	setLastCommandSource( cmdSource );

	ignoreObstacle(ignoreObject);

	// start us following
	getStateMachine()->setState( exitProduction ? AI_FOLLOW_EXITPRODUCTION_PATH : AI_FOLLOW_PATH );

}

//----------------------------------------------------------------------------------------
/**
 * Attack given object
 */
void AIUpdateInterface::privateAttackObject( Object *victim, Int maxShotsToFire, CommandSourceType cmdSource )
{
	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	if (!victim)
	{
		// Hard to kill em if they're already dead.  jba
		return;
	}

	getStateMachine()->clear();
	getStateMachine()->setGoalObject( victim );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_ATTACK_OBJECT );

	// do this after setting it as the current state, as the max-shots-to-fire is reset in AttackState::onEnter()
	Weapon* weapon = getObject()->getCurrentWeapon();
	if (weapon)
		weapon->setMaxShotCount(maxShotsToFire);
}

//-----------------------------------------------------------------------------------------
void AIUpdateInterface::privateForceAttackObject( Object *victim, Int maxShotsToFire, CommandSourceType cmdSource )
{
	if (!victim) {
		return;
	}

	getStateMachine()->clear();
	getStateMachine()->setGoalObject( victim );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_FORCE_ATTACK_OBJECT );

	// do this after setting it as the current state, as the max-shots-to-fire is reset in AttackState::onEnter()
	Weapon* weapon = getObject()->getCurrentWeapon();
	if (weapon)
		weapon->setMaxShotCount(maxShotsToFire);
}

//-----------------------------------------------------------------------------------------
void AIUpdateInterface::privateGuardRetaliate( Object *victim, const Coord3D *pos, Int maxShotsToFire, CommandSourceType cmdSource )
{
	if (!victim) {
		return;
	}

	getStateMachine()->clear();
	getStateMachine()->setGoalObject( victim );
	setGoalPositionClipped( pos, cmdSource );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_GUARD_RETALIATE );

	// do this after setting it as the current state, as the max-shots-to-fire is reset in AttackState::onEnter()
	Weapon* weapon = getObject()->getCurrentWeapon();
	if (weapon)
		weapon->setMaxShotCount(maxShotsToFire);
}

//----------------------------------------------------------------------------------------
/**
 * Attack the given team
 */
void AIUpdateInterface::privateAttackTeam( const Team *team, Int maxShotsToFire, CommandSourceType cmdSource )
{
	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	getStateMachine()->setGoalTeam( team );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_ATTACK_SQUAD );

	// do this after setting it as the current state, as the max-shots-to-fire is reset in AttackState::onEnter()
	Weapon* weapon = getObject()->getCurrentWeapon();
	if (weapon)
		weapon->setMaxShotCount(maxShotsToFire);
}

//----------------------------------------------------------------------------------------
/**
 * Attack given spot
 */
void AIUpdateInterface::privateAttackPosition( const Coord3D *pos, Int maxShotsToFire, CommandSourceType cmdSource )
{
	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	Coord3D localPos = *pos;
	pos = nullptr;

	// ick... rather grody hack for disarming stuff. if we attack a position,
	// but have a "continue range" for the weapon, try to find a suitable object
	// to attack first.
	Weapon* weapon = getObject()->getCurrentWeapon();
	Real continueRange = weapon ? weapon->getContinueAttackRange() : 0.0f;
	if (continueRange > 0.0f)
	{
		// ick. set this bit so we can find the mine to go target, even if stealthed. (srj)
		getObject()->setStatus( MAKE_OBJECT_STATUS_MASK( OBJECT_STATUS_IGNORING_STEALTH ) );
		PartitionFilterPossibleToAttack filterAttack(ATTACK_NEW_TARGET, getObject(), cmdSource);
		PartitionFilterSameMapStatus filterMapStatus(getObject());
		PartitionFilter *filters[] = { &filterAttack, &filterMapStatus, nullptr };
		Object* victim = ThePartitionManager->getClosestObject(&localPos, continueRange, FROM_CENTER_2D, filters);
		getObject()->clearStatus( MAKE_OBJECT_STATUS_MASK( OBJECT_STATUS_IGNORING_STEALTH ) );

		if (victim)
		{
 			aiAttackObject(victim, maxShotsToFire, cmdSource);
			return;
		}
		else
		{
			// limit 'em to one shot, and fall thru.
			maxShotsToFire = 1;
		}
	}

	// if it's a contact weapon, we must be able to path to the target pos. if not, find a spot close by.
	// this fixes an obscure bug with mine-clearing: if you tell someone to clear mines and put the centerpoint
	// inside a building, the dozer/worker will just go thru the building to that spot. ick. so if you find that
	// this clause (below) is problematic, you'll probably have to find another way to fix this mine-clearing bug. (srj)
	if (weapon && weapon->isContactWeapon() && !isPathAvailable(&localPos))
	{
		FindPositionOptions fpOptions;
		fpOptions.minRadius = 0.0f;
		fpOptions.maxRadius = 100.0f;
		fpOptions.sourceToPathToDest = getObject();// This makes it find a place forWhom can get to.
		Coord3D tmp;
		if (ThePartitionManager->findPositionAround(&localPos, &fpOptions, &tmp))
			localPos = tmp;
	}

	getStateMachine()->clear();
	destroyPath();
	setGoalPositionClipped(&localPos, cmdSource);
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_ATTACK_POSITION );


	//Set the goal object to nullptr because if we are attacking a location, we need to be able to move up to it properly.
	//When this isn't set, the move aborts before getting into firing range, thus deadlocks.
	getStateMachine()->setGoalObject( nullptr );

	// do this after setting it as the current state, as the max-shots-to-fire is reset in AttackState::onEnter()
	weapon = getObject()->getCurrentWeapon();
	if (weapon)
		weapon->setMaxShotCount(maxShotsToFire);
}

//----------------------------------------------------------------------------------------
/**
 * Attack move to the given location
 */
void AIUpdateInterface::privateAttackMoveToPosition( const Coord3D *pos, Int maxShotsToFire, CommandSourceType cmdSource )
{
	if (GXROW_AIUPDATEINTERFACE.isAiDead || getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	setGoalPositionClipped(pos, cmdSource);
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_ATTACK_MOVE_TO );

	// do this after setting it as the current state, as the max-shots-to-fire is reset in AttackState::onEnter()
	Weapon* weapon = getObject()->getCurrentWeapon();
	if (weapon)
		weapon->setMaxShotCount(maxShotsToFire);
}

//----------------------------------------------------------------------------------------
/**
 * Attack move down a given waypoint path. If asTeam is TRUE, do so as a team.
 */
void AIUpdateInterface::privateAttackFollowWaypointPath( const Waypoint *way, Int maxShotsToFire, Bool asTeam, CommandSourceType cmdSource )
{
	if (GXROW_AIUPDATEINTERFACE.isAiDead || getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	getStateMachine()->setGoalWaypoint( way );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( (asTeam ? AI_ATTACKFOLLOW_WAYPOINT_PATH_AS_TEAM : AI_ATTACKFOLLOW_WAYPOINT_PATH_AS_INDIVIDUALS) );

	// do this after setting it as the current state, as the max-shots-to-fire is reset in AttackState::onEnter()
	Weapon* weapon = getObject()->getCurrentWeapon();
	if (weapon)
		weapon->setMaxShotCount(maxShotsToFire);
}


//----------------------------------------------------------------------------------------
/**
 * Begin "seek and destroy"
 */
void AIUpdateInterface::privateHunt( CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	if (getObject()->isKindOf(KINDOF_PROJECTILE))
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_HUNT );
}

//----------------------------------------------------------------------------------------
/**
 * Begin "seek and destroy"
 */
void AIUpdateInterface::privateAttackArea( const PolygonTrigger *areaToGuard, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	if (getObject()->isKindOf(KINDOF_PROJECTILE))
		return;

	GXROW_AIUPDATEINTERFACE.areaToGuard = areaToGuard;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	getStateMachine()->clear();
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_ATTACK_AREA);
}

//----------------------------------------------------------------------------------------
/**
 * Repair the given object
 */
void AIUpdateInterface::privateRepair( Object *obj, CommandSourceType cmdSource )
{

	// there is no "default" way for generic objects to repair each other
	return;

}

#ifdef ALLOW_SURRENDER
//----------------------------------------------------------------------------------------
/**
	* Pick up prisoner
	*/
void AIUpdateInterface::privatePickUpPrisoner( Object *prisoner, CommandSourceType cmdSource )
{

	// there is no "default" way for generic units to pick up prisoners
	return;

}
#endif

#ifdef ALLOW_SURRENDER
//----------------------------------------------------------------------------------------
/**
	* Return prisoners
	*/
void AIUpdateInterface::privateReturnPrisoners( Object *prison, CommandSourceType cmdSource )
{

	// there is no "default" way for generic units to return prisoners
	return;

}
#endif

//----------------------------------------------------------------------------------------
/**
	* Resume construction of object
	*/
void AIUpdateInterface::privateResumeConstruction( Object *obj, CommandSourceType cmdSource )
{

	// there is no "default" way for generic objects to resume construction
	return;

}

//----------------------------------------------------------------------------------------
/**
 * Get healed at the heal depot
 */
void AIUpdateInterface::privateGetHealed( Object *healDepot, CommandSourceType cmdSource )
{

  // sanity, if we can't get healed from here get outta here
	if( TheActionManager->canGetHealedAt( getObject(), healDepot, cmdSource ) == FALSE )
		return;

	// enter the heal dest for healing
	aiEnter( healDepot, cmdSource );

}

//----------------------------------------------------------------------------------------
/**
 * Get repaired at the repair depot
 */
void AIUpdateInterface::privateGetRepaired( Object *repairDepot, CommandSourceType cmdSource )
{

	// sanity, if we can't get repaired from here get out of here
	if( TheActionManager->canGetRepairedAt( getObject(), repairDepot, cmdSource ) == FALSE )
		return;

	// dock with the repair depot
	aiDock( repairDepot, cmdSource );

}

//----------------------------------------------------------------------------------------
/**
 * Enter the given object
 */
void AIUpdateInterface::privateEnter( Object *obj, CommandSourceType cmdSource )
{
	Object *me = getObject();
	if( me->isMobile() == FALSE )
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_NORMAL);

	if( TheActionManager->canEnterObject( me, obj, cmdSource, DONT_CHECK_CAPACITY ) )
	{
		getStateMachine()->clear();
		getStateMachine()->setGoalObject( obj );
		setLastCommandSource( cmdSource );
		getStateMachine()->setState( AI_ENTER );
	}
}

//----------------------------------------------------------------------------------------
/**
 * Dock with the given object
 */
void AIUpdateInterface::privateDock( Object *obj, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	getStateMachine()->clear();
	getStateMachine()->setGoalObject( obj );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_DOCK );
}

//----------------------------------------------------------------------------------------
void AIUpdateInterface::privateCombatDrop( Object *target, const Coord3D& pos, CommandSourceType cmdSource )
{
	DEBUG_CRASH(("default implementation, should never be called"));
	if( getObject()->getContain() )
	{
		getObject()->getContain()->removeAllContained(FALSE);
	}
}

//----------------------------------------------------------------------------------------
/**
 * Get out of whatever it is inside of
 */
void AIUpdateInterface::privateExit( Object *objectToExit, CommandSourceType cmdSource )
{
	Object *us = getObject();
	if (!objectToExit)
	{
		objectToExit = us->getContainedBy();
	}

	if (!objectToExit)
		return;

  if ( objectToExit->isDisabledByType( DISABLED_SUBDUED ) )
    return;


	// we must go thru this state (rather than calling exitObjectViaDoor directly!),
	// because a few containers might need to delay to allow
	// us to exit (eg, Chinooks must land), meaning we might have to wait a bit, and coordinate
	// with the container by actually NOTIFYING it that we want to exit...
	getStateMachine()->clear();
	getStateMachine()->setGoalObject( objectToExit );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_EXIT );
}

//----------------------------------------------------------------------------------------
/**
 * Get out of whatever it is inside of this frame
 */
void AIUpdateInterface::privateExitInstantly( Object *objectToExit, CommandSourceType cmdSource )
{
	Object *us = getObject();
	if (!objectToExit)
	{
		objectToExit = us->getContainedBy();
	}

	if (!objectToExit)
		return;

  if ( objectToExit->isDisabledByType( DISABLED_SUBDUED ) )
    return;

	// we must go thru this state (rather than calling exitObjectViaDoor directly!),
	// because a few containers might need to delay to allow
	// us to exit (eg, Chinooks must land), meaning we might have to wait a bit, and coordinate
	// with the container by actually NOTIFYING it that we want to exit...
	getStateMachine()->clear();
	getStateMachine()->setGoalObject( objectToExit );
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_EXIT_INSTANTLY );
}


//----------------------------------------------------------------------------------------
/**
 * Get out of whatever it is inside of
 */
void AIUpdateInterface::doQuickExit( std::vector<Coord3D>* path )
{

	Bool locked = getStateMachine()->isLocked();
	getStateMachine()->unlock();

	// set path info
	getStateMachine()->setGoalPath( path );

	getStateMachine()->setTemporaryState( AI_FOLLOW_EXITPRODUCTION_PATH, 10*LOGICFRAMES_PER_SECOND);
	if (locked) {
		getStateMachine()->lock("Relocking in doQuickExit.");
	}
}

//----------------------------------------------------------------------------------------
/**
 * Empty its contents
 */
void AIUpdateInterface::privateEvacuate( Int exposeStealthUnits, CommandSourceType cmdSource )
{

  if ( getObject()->isDisabledByType( DISABLED_SUBDUED ) )
    return;


	ContainModuleInterface *contain = getObject()->getContain();
	if( contain )
	{
		if( exposeStealthUnits )
		{
			contain->markAllPassengersDetected();
		}
		contain->orderAllPassengersToExit( cmdSource, FALSE );
	}
}

//----------------------------------------------------------------------------------------
/**
 * Empty its contents this frame
 */
void AIUpdateInterface::privateEvacuateInstantly( Int exposeStealthUnits, CommandSourceType cmdSource )
{

  if ( getObject()->isDisabledByType( DISABLED_SUBDUED ) )
    return;


	ContainModuleInterface *contain = getObject()->getContain();
	if( contain )
	{
		if( exposeStealthUnits )
		{
			contain->markAllPassengersDetected();
		}
		contain->orderAllPassengersToExit( cmdSource, TRUE );
	}
}

// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::privateExecuteRailedTransport( CommandSourceType cmdSource )
{

	// there is no default implementation for this

}

//----------------------------------------------------------------------------------------
///< life altering state change, if this AI can do it
void AIUpdateInterface::privateGoProne( const DamageInfo *damageInfo, CommandSourceType )
{
	static NameKeyType proneModuleKey = TheNameKeyGenerator->nameToKey( "ProneUpdate" );
	ProneUpdate *proneModule = (ProneUpdate *)getObject()->findUpdateModule( proneModuleKey );

	if( proneModule )
		proneModule->goProne( damageInfo );
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
/**
 * Wander around
 */
void AIUpdateInterface::privateWander( const Waypoint *way, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_WANDER);

	getStateMachine()->clear();
	setLastCommandSource( cmdSource );
	getStateMachine()->setGoalWaypoint( way );
	getStateMachine()->setState( AI_WANDER );

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
/**
 * Wander around
 */
void AIUpdateInterface::privateWanderInPlace( CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_WANDER);

	getStateMachine()->clear();
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_WANDER_IN_PLACE );

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
/**
 * Panic
 */
void AIUpdateInterface::privatePanic( const Waypoint *way, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	//Resetting the locomotor here was initially added for scripting purposes. It has been moved
	//to the responsibility of the script to reset the locomotor before moving. This is needed because
	//other systems (like the battle drone) change the locomotor based on what it's trying to do, and
	//doesn't want to get reset when ordered to move.
	//chooseLocomotorSet(LOCOMOTORSET_PANIC);

	getStateMachine()->clear();
	setLastCommandSource( cmdSource );
	getStateMachine()->setGoalWaypoint( way );
	getStateMachine()->setState( AI_PANIC );

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
/**
 * Busy
 */
void AIUpdateInterface::privateBusy( CommandSourceType cmdSource )
{
	getStateMachine()->clear();
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_BUSY );
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
/**
 * Guard the given spot
 */
void AIUpdateInterface::privateGuardPosition( const Coord3D *pos, GuardMode guardMode, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	if (getObject()->isKindOf(KINDOF_PROJECTILE))
		return;

	if (GXROW_AIUPDATEINTERFACE.guardTargetType[1] == GUARDTARGET_NONE) {
		GXROW_AIUPDATEINTERFACE.guardTargetType[1] = GUARDTARGET_LOCATION;
	} else {
		GXROW_AIUPDATEINTERFACE.guardTargetType[0] = GUARDTARGET_LOCATION;
	}
	Coord3D adjPos = *pos;
	if (cmdSource==CMD_FROM_PLAYER) {
		// Clip to playable area.
		Region3D r;
		TheTerrainLogic->getExtent(&r);
		if (!r.isInRegionNoZ(&adjPos))
			adjPos = TheTerrainLogic->findClosestEdgePoint(&adjPos);
	}
	GXROW_AIUPDATEINTERFACE.locationToGuard = adjPos;
	GXROW_AIUPDATEINTERFACE.guardMode = guardMode;

	getStateMachine()->clear();
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_GUARD );
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
/**
 * Guard the given spot
 */
void AIUpdateInterface::privateGuardTunnelNetwork( GuardMode guardMode, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	if (getObject()->isKindOf(KINDOF_PROJECTILE))
		return;

	GXROW_AIUPDATEINTERFACE.guardMode = guardMode;

	getStateMachine()->clear();
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_GUARD_TUNNEL_NETWORK );
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
/**
 * Guard the given spot
 */
void AIUpdateInterface::privateGuardObject( Object *objectToGuard, GuardMode guardMode, CommandSourceType cmdSource )
{
	if (!objectToGuard)
		return;

	if (getObject()->isMobile() == FALSE)
		return;

	if (getObject()->isKindOf(KINDOF_PROJECTILE))
		return;

	if (GXROW_AIUPDATEINTERFACE.guardTargetType[1] == GUARDTARGET_NONE) {
		GXROW_AIUPDATEINTERFACE.guardTargetType[1] = GUARDTARGET_OBJECT;
	} else {
		GXROW_AIUPDATEINTERFACE.guardTargetType[0] = GUARDTARGET_OBJECT;
	}
	GXROW_AIUPDATEINTERFACE.guardMode = guardMode;
	GXROW_AIUPDATEINTERFACE.objectToGuard = objectToGuard->getID();

	getStateMachine()->clear();
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_GUARD );
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
/**
 * Guard the given spot
 */
void AIUpdateInterface::privateGuardArea( const PolygonTrigger *areaToGuard, GuardMode guardMode, CommandSourceType cmdSource )
{
	if (getObject()->isMobile() == FALSE)
		return;

	if (getObject()->isKindOf(KINDOF_PROJECTILE))
		return;

	if (GXROW_AIUPDATEINTERFACE.guardTargetType[1] == GUARDTARGET_NONE) {
		GXROW_AIUPDATEINTERFACE.guardTargetType[1] = GUARDTARGET_AREA;
	} else {
		GXROW_AIUPDATEINTERFACE.guardTargetType[0] = GUARDTARGET_AREA;
	}
	GXROW_AIUPDATEINTERFACE.areaToGuard = areaToGuard;
	GXROW_AIUPDATEINTERFACE.guardMode = guardMode;

	Coord3D pos;
	GXROW_AIUPDATEINTERFACE.areaToGuard->getCenterPoint(&pos);
	GXROW_AIUPDATEINTERFACE.locationToGuard = pos;
	GXROW_AIUPDATEINTERFACE.objectToGuard = INVALID_ID; //just in case.
	getStateMachine()->clear();
	setLastCommandSource( cmdSource );
	getStateMachine()->setState( AI_GUARD );
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::privateHackInternet( CommandSourceType cmdSource )
{
	// We need to be able to hack in containers
//	if (getObject()->isMobile() == FALSE)
//		return;

	getStateMachine()->clear();
	setLastCommandSource( cmdSource );

	static NameKeyType key_HackInternetAIUpdate = NAMEKEY("HackInternetAIUpdate");
	HackInternetAIUpdate *ai = (HackInternetAIUpdate*)getObject()->findUpdateModule( key_HackInternetAIUpdate );
	if( ai )
	{
		ai->hackInternet();
	}
	else
	{
		DEBUG_CRASH(("Unit %s is expecting a 'Update = HackInternetAIUpdate' entry in FactionUnit.ini", getObject()->getTemplate()->getName().str() ) );
	}
}

/// if we are attacking "fromID", stop that and attack "toID" instead
void AIUpdateInterface::transferAttack(ObjectID fromID, ObjectID toID)
{
	Object *newTarget = TheGameLogic->findObjectByID( toID );

	if (GXROW_AIUPDATEINTERFACE.currentVictimID == fromID)
		GXROW_AIUPDATEINTERFACE.currentVictimID = toID;

	Object* goalObj = getStateMachine()->getGoalObject();
	if (goalObj && goalObj->getID() == fromID)
		getStateMachine()->setGoalObject( newTarget );

	//Transfer the turrets too this frame.
	for( Int i = 0; i < MAX_TURRETS; i++ )
	{
		goalObj = getTurretTargetObject( (WhichTurretType)i, FALSE );
		if( goalObj && goalObj->getID() == fromID )
		{
			setTurretTargetObject( (WhichTurretType)i, newTarget, TRUE );
		}
	}

}

//----------------------------------------------------------------------------------------------------------
/**
 * Indicate who we are attacking.
 */
void AIUpdateInterface::setCurrentVictim( const Object *victim )
{
	if (victim == nullptr)
	{
		// be paranoid, in case we are called from dtors, etc.
		if (GXROW_AIUPDATEINTERFACE.currentVictimID != INVALID_ID)
		{
			Object* self = getObject();
			Object* target = TheGameLogic->findObjectByID(GXROW_AIUPDATEINTERFACE.currentVictimID);
			if (self != nullptr && target != nullptr)
			{
				AIUpdateInterface* targetAI = target->getAI();
				if (targetAI)
				{
					targetAI->addTargeter(self->getID(), FALSE);
				}
			}
		}

		GXROW_AIUPDATEINTERFACE.currentVictimID = INVALID_ID;
	}
	else
	{
		// we don't add a targeter here, since we usually want to defer
		// that until we are actually aiming (as opposed to, say, approaching)
		// the victim.
		GXROW_AIUPDATEINTERFACE.currentVictimID = victim->getID();
	}
	TheGxUnitStore.setTarget(getObject(), (int)GXROW_AIUPDATEINTERFACE.currentVictimID);	// store column (combat): the weapon-status pass looks at units with a target
}

/**
 * Who is our current victim?
 */
Object *AIUpdateInterface::getCurrentVictim() const
{
	if (GXROW_AIUPDATEINTERFACE.currentVictimID != INVALID_ID)
		return TheGameLogic->findObjectByID( GXROW_AIUPDATEINTERFACE.currentVictimID );

	return nullptr;
}

// if we are attacking a position (and NOT an object), return it. otherwise return null.
const Coord3D *AIUpdateInterface::getCurrentVictimPos() const
{
	if (getObject()->testStatus(OBJECT_STATUS_IS_ATTACKING))
	{
		if (GXROW_AIUPDATEINTERFACE.currentVictimID == INVALID_ID)
		{
			return getStateMachine()->getGoalPosition();
		}
	}

	return nullptr;
}


/**
 * Set the behavior modifier for this agent
 */
void AIUpdateInterface::setAttitude( AttitudeType tude )
{
	GXROW_AIUPDATEINTERFACE.attitude = tude;
}

/**
 * Get the current behavior modifier state
 */
AttitudeType AIUpdateInterface::getAttitude() const
{
	return GXROW_AIUPDATEINTERFACE.attitude;
}

/**
 * Return the current state the AI is in.
 */
AIStateType AIUpdateInterface::getAIStateType() const
{
	return (AIStateType)getStateMachine()->getCurrentStateID();
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::ignoreObstacle( const Object *obj )
{
	GXROW_AIUPDATEINTERFACE.ignoreObstacleID = obj ? obj->getID() : INVALID_ID;
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::ignoreObstacleID( ObjectID id )
{
	GXROW_AIUPDATEINTERFACE.ignoreObstacleID = id;
}

//-------------------------------------------------------------------------------------------------
ObjectID AIUpdateInterface::getIgnoredObstacleID() const
{
	return GXROW_AIUPDATEINTERFACE.ignoreObstacleID;
}

//-------------------------------------------------------------------------------------------------
Object* AIUpdateInterface::getEnterTarget()
{
	AIStateType stateType = getAIStateType();

	if( stateType != AI_ENTER &&
			stateType != AI_GUARD_TUNNEL_NETWORK &&
			stateType != AI_GET_REPAIRED )
		return nullptr;

	return getStateMachine()->getGoalObject();
}

//-------------------------------------------------------------------------------------------------
void AIUpdateInterface::setLastCommandSource( CommandSourceType source )
{
	m_lastCommandSource = source;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt AIUpdateInterface::getMoodMatrixValue() const
{
	UnsignedInt returnVal = 0;
	// seems like a weird way to get my controlling object, but I don't see another
	if (!getStateMachine())
	{
		return returnVal;
	}

	const Object *owner = getObject();
	Player *player = owner->getControllingPlayer();

	if (!player)
	{
		return returnVal;
	}

	if (player->getPlayerType() == PLAYER_HUMAN)
	{
		returnVal |= MM_Controller_Player;
		// Human units don't have a mood.

	}
	else
	{
		returnVal |= MM_Controller_AI;
		switch (getAttitude())
		{
			case ATTITUDE_SLEEP:			returnVal |= MM_Mood_Sleep; break;
			case ATTITUDE_PASSIVE:		returnVal |= MM_Mood_Passive; break;
			case ATTITUDE_NORMAL:			returnVal |= MM_Mood_Normal; break;
			case ATTITUDE_ALERT:			returnVal |= MM_Mood_Alert; break;
			case ATTITUDE_AGGRESSIVE:	returnVal |= MM_Mood_Aggressive; break;
			default:
				DEBUG_CRASH(("Unknown mood '%d' in getMoodMatrixValue. (Team '%s'). Using normal. (jkmcd)", getAttitude(), getObject()->getTeam()->getName().str() ));
				returnVal |= MM_Mood_Normal;
				break;
		}
	}

	if (getLocomotorSet().getValidSurfaces() & LOCOMOTORSURFACE_AIR)
	{
		returnVal |= MM_UnitType_Air;
	}
	else
	{
		if (GXROW_AIUPDATEINTERFACE.turretAI[0] != nullptr)
		{
			returnVal |= MM_UnitType_Turreted;
		}
		else
		{
			returnVal |= MM_UnitType_NonTurreted;
		}
	}

	return returnVal;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt AIUpdateInterface::getMoodMatrixActionAdjustment( MoodMatrixAction action ) const
{
	// Angry Mob Members (but not Nexi) are never subject to moods. In particular,
	// they must never, ever, ever convert a move into an attack move, or Bad Things
	// will happen, since MobMemberSlavedUpdate expects a moveto to remain a moveto.
	// Mark L sez that members do not, in fact, need any mood adjustment whatsoever,
	// since the mood of the nexus wants to control all this anyway. Unfortunately, there
	// is no KINDOF_MOB_MEMBER, and we don't want to add one at the eleventh hour...
	// this, however, is a unique and safe combination that applies only to mob members. (srj)
	if (getObject()->isKindOf(KINDOF_INFANTRY) && getObject()->isKindOf(KINDOF_IGNORED_IN_GUI))
	{
		return MAA_Action_Ok;
	}

	UnsignedInt moodMatrix = getMoodMatrixValue();
	UnsignedInt returnVal = 0;

	if (moodMatrix & MM_Controller_Player)
	{
		// Player-controlled units can always do actions (from a mood perspective, at any rate)
		returnVal = MAA_Action_Ok;
		return returnVal;
	}

	returnVal = MAA_Action_Ok;
	switch (action)
	{
		case MM_Action_Idle:
		{
			switch( moodMatrix & MM_Mood_Bitmask )
			{
				case MM_Mood_Sleep:				returnVal = MAA_Action_Ok | MAA_Affect_Range_IgnoreAll; break;
				case MM_Mood_Passive:			returnVal = MAA_Action_Ok | MAA_Affect_Range_WaitForAttack; break;
				case MM_Mood_Normal:			returnVal = MAA_Action_Ok; break;
				case MM_Mood_Alert:				returnVal = MAA_Action_Ok | MAA_Affect_Range_Alert; break;
				case MM_Mood_Aggressive:	returnVal = MAA_Action_Ok | MAA_Affect_Range_Aggressive; break;
			}
			break;
		}
		case MM_Action_Move:
		{
			switch( moodMatrix & MM_Mood_Bitmask )
			{
				case MM_Mood_Sleep:				returnVal = MAA_Action_To_Idle | MAA_Affect_Range_IgnoreAll; break;
				case MM_Mood_Passive:			returnVal = MAA_Action_Ok | MAA_Affect_Range_WaitForAttack; break;
				case MM_Mood_Normal:			returnVal = MAA_Action_Ok; break;
				case MM_Mood_Alert:				returnVal = MAA_Action_To_AttackMove | MAA_Affect_Range_Alert; break;
				case MM_Mood_Aggressive:	returnVal = MAA_Action_To_AttackMove | MAA_Affect_Range_Aggressive; break;
			}
			break;
		}
		case MM_Action_Attack:
		{
			switch( moodMatrix & MM_Mood_Bitmask )
			{
				case MM_Mood_Sleep:				returnVal = MAA_Action_To_Idle | MAA_Affect_Range_IgnoreAll; break;
				case MM_Mood_Passive:			returnVal = MAA_Action_Ok; break;
				case MM_Mood_Normal:			returnVal = MAA_Action_Ok; break;
				case MM_Mood_Alert:				returnVal = MAA_Action_Ok; break;
				case MM_Mood_Aggressive:	returnVal = MAA_Action_Ok; break;
			}
			break;
		}
		case MM_Action_AttackMove:
		{
			switch( moodMatrix & MM_Mood_Bitmask )
			{
				case MM_Mood_Sleep:				returnVal = MAA_Action_To_Idle | MAA_Affect_Range_IgnoreAll; break;
				case MM_Mood_Passive:			returnVal = MAA_Action_Ok; break;
				case MM_Mood_Normal:			returnVal = MAA_Action_Ok; break;
				case MM_Mood_Alert:				returnVal = MAA_Action_Ok | MAA_Affect_Range_Alert; break;
				case MM_Mood_Aggressive:	returnVal = MAA_Action_Ok | MAA_Affect_Range_Aggressive; break;
			}
			break;
		}
	};

	return returnVal;
}

//----------------------------------------------------------------------------------------------
void AIUpdateInterface::wakeUpAndAttemptToTarget()
{
	if (!isIdle()) {
		return;
	}

	UnsignedInt now = TheGameLogic->getFrame();
	GXROW_AIUPDATEINTERFACE.nextMoodCheckTime = now;
	GXROW_AIUPDATEINTERFACE.randomlyOffsetMoodCheck = TRUE;
}

//----------------------------------------------------------------------------------------------
/**
 * Reset when we should next look for a target. Usually called by *Idle::onEnter
 */
void AIUpdateInterface::resetNextMoodCheckTime()
{
	UnsignedInt now = TheGameLogic->getFrame();
	GXROW_AIUPDATEINTERFACE.nextMoodCheckTime = now + TheAI->getAiData()->m_forceIdleFramesCount;
	GXROW_AIUPDATEINTERFACE.randomlyOffsetMoodCheck = TRUE;
}

//----------------------------------------------------------------------------------------------
void AIUpdateInterface::setNextMoodCheckTime( UnsignedInt frame )
{
	GXROW_AIUPDATEINTERFACE.nextMoodCheckTime = frame;
	GXROW_AIUPDATEINTERFACE.randomlyOffsetMoodCheck = false;
}



Bool AIUpdateInterface::canAutoAcquireWhileStealthed() const
{
  if ( getObject() && getObject()->getStealth() && getObject()->getStealth()->isGrantedBySpecialPower() )
    return TRUE;
  return getAIUpdateModuleData()->m_autoAcquireEnemiesWhenIdle & AAS_Idle_Stealthed;
}


//----------------------------------------------------------------------------------------------
/**
 * Return the next object that our mood suggests we should attack.
 */
//-------------------------------------------------------------------------------------------------
// batchScan (fifth word bit 1; rides on match rule updatePasses): before any update of the tick, GameLogic
// hands every AI module that runs this tick (pass lists, misc lists, heap entries due now) to
// gxMoodScanKernel, which collects the units whose routine mood scan is due, with the arguments
// getNextMoodTarget would use (same code, below). The first such turn of the tick searches every collected unit of every AI
// kind in one call (query's gxBatchFindClosestEnemy, which wants 16+ seekers per call). A turn takes the
// answer only if its own arguments match exactly; anything else searches as before.
extern bool gxMatchRule(unsigned int rule);
Bool AIUpdateInterface::gxMoodScanArgs( Real &range, UnsignedInt &flags )
{
	Object *obj = getObject();
	if (obj->isEffectivelyDead() || obj->testStatus(OBJECT_STATUS_IS_USING_ABILITY))
		return FALSE;
	const AIUpdateModuleData* d = getAIUpdateModuleData();
	if (isAttacking() && BitIsSet(d->m_autoAcquireEnemiesWhenIdle, AAS_Idle_Not_While_Attacking))
		return FALSE;
	if (TheGameLogic->getFrame() < GXROW_AIUPDATEINTERFACE.nextMoodCheckTime)
		return FALSE;
	// only the states whose update makes the routine scan (AIIdleState, AIAttackMoveToState,
	// AIAttackFollowWaypointPathState); a unit in any other state would never use the answer
	if (getStateMachine()->gxSleepTill() > TheGameLogic->getFrame())	// the machine sleeps: no state update this tick
		return FALSE;
	if (obj->getTeam() && obj->getTeam()->getPrototype()->getTemplateInfo()->m_attackCommonTarget)	// may take the team's target first
		return FALSE;
	const StateID st = getCurrentStateID();
	if (st == AI_IDLE)
	{
		if ((d->m_autoAcquireEnemiesWhenIdle & AAS_Idle) == 0)
			return FALSE;
	}
	else if (st != AI_ATTACK_MOVE_TO && st != AI_ATTACKFOLLOW_WAYPOINT_PATH_AS_TEAM && st != AI_ATTACKFOLLOW_WAYPOINT_PATH_AS_INDIVIDUALS)
		return FALSE;
	else if (!getStateMachine()->gxInnerIdle())	// the inner attack machine is busy: update() returns before the scan
		return FALSE;
	range = TheAI->getAdjustedVisionRangeForObject(obj, AI_VISIONFACTOR_OWNERTYPE | AI_VISIONFACTOR_MOOD);
	if (range <= 0.0f)
		return FALSE;
	const Object *container = obj->getContainedBy();
	if (container)
		range += container->getBoundingCircleRadius();
	const UnsignedInt moodMatrixVal = getMoodMatrixValue();
	if ((moodMatrixVal & MM_Controller_AI) && (moodMatrixVal & MM_Mood_Passive))
		return FALSE;
	flags = AI::CAN_ATTACK;
	if (TheAI->getAiData()->m_attackUsesLineOfSight && obj->isKindOf(KINDOF_ATTACK_NEEDS_LINE_OF_SIGHT))
		flags |= AI::CAN_SEE;
	if (TheAI->getAiData()->m_attackIgnoreInsignificantBuildings)
		flags |= AI::IGNORE_INSIGNIFICANT_BUILDINGS;
	if (d->m_autoAcquireEnemiesWhenIdle & AAS_Idle_Attack_Buildings)
		flags |= AI::ATTACK_BUILDINGS;
	if (obj->getControllingPlayer() && obj->getControllingPlayer()->getPlayerType() == PLAYER_HUMAN)
		flags |= AI::WITHIN_ATTACK_RANGE | AI::UNFOGGED;
	return TRUE;
}

static std::vector<AIUpdateInterface *> s_gxScanWho;	// collected this tick, all AI kinds
static UnsignedInt s_gxScanWhoFrame = ~0u, s_gxScanDoneFrame = ~0u;

// Phase 11 groundwork: kernel (gxMoodScanRange) + apply (gxMoodScanApply), both over the caller's list,
// which is in object-ID order and holds each module once.
static Bool gxMoodScanOn()
{
	return GameLogic::gxKernelSwitch(GXRULE_KIND_KERNELS_OFF) && gxMatchRule(GXRULE_BATCH_SCAN);	// match rules
}
void AIUpdateInterface::gxMoodScanKernel( UpdateModulePtr *mods, Int begin, Int end )
{
	if (!gxMoodScanOn())
		return;
	gxAiRun<UpdateModulePtr, &AIUpdateInterface::gxMoodScanRange>(GXAJ_MOOD_SCAN, mods, begin, end);	// jobMoodScan (tenth word bit 23)
	gxMoodScanApply(mods + begin, end - begin);
}

// apply (main thread, list order = object-ID order): the units the kernel queued join this tick's batch,
// in the order the single loop pushed them. A contained unit's arguments are worked out here: its vision
// range takes its largest weapon range, and Weapon::computeBonus fills shared per-frame caches (bonusRows,
// damageTable), so that call stays on the game thread. Nothing between the kernel and this apply changes
// what gxMoodScanArgs reads, so the answer is the one the single loop got.
void AIUpdateInterface::gxMoodScanApply( UpdateModulePtr *mods, Int count )
{
	const UnsignedInt now = TheGameLogic->getFrame();
	if (s_gxScanWhoFrame != now) { s_gxScanWho.clear(); s_gxScanWhoFrame = now; s_gxScanDoneFrame = ~0u; }
	for (Int k = 0; k < count; ++k)
	{
		AIUpdateInterface *ai = static_cast<AIUpdateInterface *>(mods[k]);
		GxAIUpdateInterfaceRow &r = ai->gxRow();
		if (r.gxScanDefer)
		{
			r.gxScanDefer = FALSE;
			if (!ai->gxMoodScanArgs(r.gxScanRange, r.gxScanFlags))
				continue;
			r.gxScanQueued = now; r.gxScanInfo = ai->getAttackInfo();
			s_gxScanWho.push_back(ai);
			continue;
		}
		if (!r.gxScanNew)
			continue;
		r.gxScanNew = FALSE;
		s_gxScanWho.push_back(ai);
	}
}

// kernel over [begin, end):
//   reads: the frame, scanLean switch, each module's next call frame, its row (gxScanQueued/Miss,
//          nextMoodCheckTime), and through gxMoodScanArgs (read-only calls) its object's status,
//          team, state machine, controlling player, container, AI data, getAttackInfo();
//   writes: its own row only (gxScanMiss, gxScanQueued, gxScanRange, gxScanFlags, gxScanInfo, gxScanNew,
//          gxScanDefer). No allocation, no globals written: the batch list is filled by gxMoodScanApply.
//   A contained unit is left to the apply (gxScanDefer): its arguments reach Weapon::computeBonus's caches.
void AIUpdateInterface::gxMoodScanRange( UpdateModulePtr *mods, Int begin, Int end )
{
	const UnsignedInt now = TheGameLogic->getFrame();
	const Bool gxLean = gxSweepOn(GXSW_SCAN_LEAN);
	for (Int k = begin; k < end; ++k)
	{
		AIUpdateInterface *ai = static_cast<AIUpdateInterface *>(mods[k]);
		GxAIUpdateInterfaceRow &r = ai->gxRow();
		if (mods[k]->friend_getNextCallFrame() != now)	// already ran this tick (woken early) or not due
			continue;
		if (r.gxScanQueued != 0 && r.gxScanQueued + 1 == now)	// collected last tick, answer never taken
			r.gxScanMiss = TRUE;
		if (r.gxScanMiss)
			continue;
		if (r.gxScanQueued == now)
			continue;
		if (gxLean && now < r.nextMoodCheckTime)	// scanLean: gxMoodScanArgs's own frame test, before its virtual calls
			continue;
		if (ai->getObject()->getContainedBy())	// computeBonus's caches: worked out on the game thread
		{
			r.gxScanDefer = TRUE;
			continue;
		}
		if (!ai->gxMoodScanArgs(r.gxScanRange, r.gxScanFlags))
			continue;
		r.gxScanQueued = now; r.gxScanInfo = ai->getAttackInfo();
		r.gxScanNew = TRUE;
	}
}

void AIUpdateInterface::gxMoodScanFlush()
{
	const UnsignedInt now = TheGameLogic->getFrame();
	s_gxScanDoneFrame = now;
	if (s_gxScanWhoFrame != now)
		return;
	static std::vector<AIUpdateInterface *> who;
	static std::vector<Object *> me;
	static std::vector<Real> range;
	static std::vector<UnsignedInt> quals;
	static std::vector<const AttackPriorityInfo *> info;
	static std::vector<Object *> out;
	who.clear(); me.clear(); range.clear(); quals.clear(); info.clear();
	for (AIUpdateInterface *ai : s_gxScanWho)
	{
		if (ai->getObject()->isEffectivelyDead())
			continue;
		GxAIUpdateInterfaceRow &r = ai->gxRow();
		who.push_back(ai); me.push_back(ai->getObject()); range.push_back(r.gxScanRange); quals.push_back(r.gxScanFlags); info.push_back(r.gxScanInfo);
	}
	s_gxScanWho.clear();
	if (who.empty())
		return;
	out.assign(who.size(), nullptr);
	gxCount(GXC_BATCH_SCANNED, who.size());
	gxCount(GXC_BATCH_CALLS);
	gxBatchFindClosestEnemy((Int)who.size(), me.data(), range.data(), quals.data(), info.data(), out.data());
	for (size_t i = 0; i < who.size(); ++i)
	{
		GxAIUpdateInterfaceRow &r = who[i]->gxRow();
		r.gxScanFrame = now;
		r.gxScanResult = out[i] ? out[i]->getID() : INVALID_ID;
	}
}

Object* AIUpdateInterface::getNextMoodTarget( Bool calledByAI, Bool calledDuringIdle )
{
	Object *obj = getObject();

	// if we're dead, we can't attack
	if (obj->isEffectivelyDead())
		return nullptr;

	if (obj->testStatus(OBJECT_STATUS_IS_USING_ABILITY)) {
		return nullptr;  // we are doing a special ability.  Shouldn't auto-acquire a target at this time.  jba.
	}

	const AIUpdateModuleData* d = getAIUpdateModuleData();

	if (calledDuringIdle)
	{
		if ((d->m_autoAcquireEnemiesWhenIdle & AAS_Idle) == 0)
		{
			return nullptr;
		}
	}

// srj sez: this should ignore calledDuringIdle, despite what the name of the bit implies.
	if (isAttacking() && BitIsSet(d->m_autoAcquireEnemiesWhenIdle, AAS_Idle_Not_While_Attacking))
	{
		return nullptr;
	}

	//Check if unit is stealthed... is so we won't acquire targets unless he has
	//AutoAcquireWhenIdle = Yes Stealthed.
	if ( calledDuringIdle )
	{
		if( obj->getStatusBits().test( OBJECT_STATUS_STEALTHED ) )
		{
			if( !canAutoAcquireWhileStealthed() )
			{
  			const Object *container = obj->getContainedBy();
  			if( ! (container && container->getContain()->isPassengerAllowedToFire()) )
  			{
					// Sorry, stealthed and not allowed to idle fire when stealthed.
					// Being in a firing container is an exception to this veto.
  				return nullptr;
  			}
			}
		}
	}

	UnsignedInt now = TheGameLogic->getFrame();

	// Check if team auto targets same victim.
	Object *teamVictim = nullptr;
	if (calledByAI && obj->getTeam()->getPrototype()->getTemplateInfo()->m_attackCommonTarget)
	{
		teamVictim = obj->getTeam()->getTeamTargetObject();
		if (teamVictim) {
			// Make sure we can attack the team victim.  Mixed teams can acquire aircraft, and units
			// like toxin tractors shouldn't acquire aircraft. jba. [8/27/2003]
			CanAttackResult result = obj->getAbleToAttackSpecificObject( ATTACK_NEW_TARGET, teamVictim, CMD_FROM_AI );
			if( result != ATTACKRESULT_POSSIBLE && result != ATTACKRESULT_POSSIBLE_AFTER_MOVING ) {
				teamVictim = nullptr; // Can't attack him. jba [8/27/2003]
			}
		}

		if (teamVictim && getAttitude()>=ATTITUDE_NORMAL)
			return teamVictim;
	}

	DEBUG_ASSERTCRASH(GXROW_AIUPDATEINTERFACE.nextMoodCheckTime != 0, ("GXROW_AIUPDATEINTERFACE.nextMoodCheckTime should never be zero here."));

	if (calledByAI)
	{
		// make sure it's time to check again.
		if (now < GXROW_AIUPDATEINTERFACE.nextMoodCheckTime)
			return nullptr;

		Int checkRate = d->m_moodAttackCheckRate;
		GXROW_AIUPDATEINTERFACE.nextMoodCheckTime = now + checkRate;
		if (GXROW_AIUPDATEINTERFACE.randomlyOffsetMoodCheck)
		{
			Int halfRate = checkRate >> 1;
			GXROW_AIUPDATEINTERFACE.nextMoodCheckTime = (UnsignedInt)((Int)GXROW_AIUPDATEINTERFACE.nextMoodCheckTime + GameLogicRandomValue(-halfRate, halfRate));
			GXROW_AIUPDATEINTERFACE.randomlyOffsetMoodCheck = FALSE;
		}
		// scanAlign (match rule; fifth word value 8): the next check waits for the next 4th frame, so
		// the routine scans of many units fall on one frame and batchScan searches them together
		if (gxMatchRule(GXRULE_SCAN_ALIGN))
			GXROW_AIUPDATEINTERFACE.nextMoodCheckTime = (GXROW_AIUPDATEINTERFACE.nextMoodCheckTime + 3u) & ~3u;
	}

	// Use Guard Outer, which typically corresponds to the total range
	Real rangeToFindWithin = TheAI->getAdjustedVisionRangeForObject(obj, AI_VISIONFACTOR_OWNERTYPE | AI_VISIONFACTOR_MOOD);

	if (rangeToFindWithin <= 0.0f)
		return nullptr;

	//If we are contained by an object, add it's bounding radius so that large buildings can auto acquire everything in
	//outer ranges. Calculating this from the center is bad... although this code makes it possible to acquire a target
	//outside of range, but in that case, it'll just fail and continue.
	const Object *container = obj->getContainedBy();
	if( container )
	{
		rangeToFindWithin += container->getBoundingCircleRadius();
	}

	UnsignedInt moodMatrixVal = getMoodMatrixValue();
	if ((moodMatrixVal & MM_Controller_AI) && (moodMatrixVal & MM_Mood_Passive))
	{
		BodyModuleInterface *bmi = obj->getBodyModule();
		if (!bmi)
			return nullptr;

		//Kris: August 26, 2003
		//Do not allow units that healed me to get acquired! They are our friends!!!
		if( bmi->getLastDamageInfo()->in.m_damageType != DAMAGE_HEALING )
		{
			return TheGameLogic->findObjectByID(bmi->getLastDamageInfo()->in.m_sourceID);
		}
	}
	UnsignedInt flags = AI::CAN_ATTACK;
	if (TheAI->getAiData()->m_attackUsesLineOfSight) {
		if (obj->isKindOf(KINDOF_ATTACK_NEEDS_LINE_OF_SIGHT)) {
			flags |= AI::CAN_SEE;
		}
	}

	if (TheAI->getAiData()->m_attackIgnoreInsignificantBuildings) {
		flags |= AI::IGNORE_INSIGNIFICANT_BUILDINGS;
	}

	if( d->m_autoAcquireEnemiesWhenIdle & AAS_Idle_Attack_Buildings )
	{
		flags |= AI::ATTACK_BUILDINGS;
	}

	// if we're called by AI, and are human controlled, then our AI will not
	// allow us to pursue the target. therefore, we should ensure that we only
	// look for targets that are already within attack range (as opposed to vision range).
	if (calledByAI && obj->getControllingPlayer()->getPlayerType() == PLAYER_HUMAN)
	{
		flags |= AI::WITHIN_ATTACK_RANGE;
	}

	// Instead of shroud affecting the ability to attack, it affects the ability to target.
	// The same checks apply as the old WeaponSet check (now commented out, search for getShroudedStatus)
	if( calledByAI
			&& obj->getControllingPlayer()
			&& obj->getControllingPlayer()->getPlayerType() == PLAYER_HUMAN
		)
	{
		flags |= AI::UNFOGGED;
	}

	Object *newVictim = nullptr;
	gxCount(GXC_MOOD_SCANS);
	GxAIUpdateInterfaceRow &gxR = GXROW_AIUPDATEINTERFACE;
	if (calledByAI)
		gxR.gxScanMiss = FALSE;	// batchScan: this unit's routine scan runs, so collecting it pays again
	if (calledByAI && gxR.gxScanQueued == now && gxR.gxScanRange == rangeToFindWithin && gxR.gxScanFlags == flags
			&& gxR.gxScanInfo == getAttackInfo() && gxMatchRule(GXRULE_BATCH_SCAN)
			&& (s_gxScanDoneFrame == now || (gxMoodScanFlush(), true)) && gxR.gxScanFrame == now)
	{
		gxR.gxScanQueued = 0;
		// batchScan: this tick's batched answer (searched before the turns, so it can differ from a search now;
		// rides on updatePasses). An answer that died since then is searched again.
		gxR.gxScanFrame = 0;
		gxCount(GXC_BATCH_USED);
		Bool fresh = gxR.gxScanResult == INVALID_ID;
		if (!fresh)
		{
			newVictim = TheGameLogic->findObjectByID(gxR.gxScanResult);
			if (!newVictim || newVictim->isEffectivelyDead())
				newVictim = TheAI->findClosestEnemy(obj, rangeToFindWithin, flags, getAttackInfo());
			else
				fresh = TRUE;
		}
		if (fresh && (GLES3_Page_Switches() & 2097152))	// verify mode: how often a search now would differ
		{
			Object *now2 = TheAI->findClosestEnemy(obj, rangeToFindWithin, flags, getAttackInfo());
			static int checked = 0, differ = 0;
			++checked;
			if (now2 != newVictim) ++differ;
			if ((checked % 1000) == 0)
				printf("GXVERIFY batchScan used %d, differs from a search in the turn %d (%.2f%%; by design, rides on updatePasses)\n", checked, differ, 100.0 * differ / checked);
		}
	}
	else
		newVictim = TheAI->findClosestEnemy(obj, rangeToFindWithin, flags, getAttackInfo());

	// lazyScans (page switch word 2, bit 12): after a routine scan that found nothing, wait one more
	// check interval before the next one. Changes the game, so it is a match rule (the host's setting
	// in network games, the recorded one in replays).
	if (!newVictim && calledByAI && gxAiRule(4096))
		GXROW_AIUPDATEINTERFACE.nextMoodCheckTime += d->m_moodAttackCheckRate;

/*
DEBUG_LOG(("GNMT frame %d: %s %08lx (con %s %08lx) uses range %f, flags %08lx, %s finds %s %08lx",
	now,
	obj->getTemplate()->getName().str(),
	obj,
	container ? container->getTemplate()->getName().str() : "",
	container,
	rangeToFindWithin,
	flags,
	getAttackInfo() != nullptr && getAttackInfo() != TheScriptEngine->getDefaultAttackInfo() ? "ATTACKINFO," : "",
	newVictim ? newVictim->getTemplate()->getName().str() : "",
	newVictim
));
*/

	if (newVictim)
	{
		CRCDEBUG_LOG(("AIUpdateInterface::getNextMoodTarget() - %d is attacking %d", obj->getID(), newVictim->getID()));
/*
srj debug hack. ignore.
Int ot = getTmpValue();
if (ot!=0&&now>ot&&now-ot<=4)
ot=ot;
setTmpValue(now);
*/
	}

	return newVictim;
}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::hasNationalism() const
{
	if (const Player *player = getObject()->getControllingPlayer())
	{
		///@todo Find a better way to represent nationalism without hard coding here (CBD)
		static const UpgradeTemplate *nationalismTemplate = TheUpgradeCenter->findUpgrade( "Upgrade_Nationalism" );
		if (nationalismTemplate != nullptr)
		{
			return player->hasUpgradeComplete( nationalismTemplate );
		}
	}
	return false;
}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::hasFanaticism() const
{
	if (const Player *player = getObject()->getControllingPlayer())
	{
		///@todo Find a better way to represent fanaticism without hard coding here (MAL)
		static const UpgradeTemplate *fanaticismTemplate = TheUpgradeCenter->findUpgrade( "Upgrade_Fanaticism" );
		if (fanaticismTemplate != nullptr)
		{
			return player->hasUpgradeComplete( fanaticismTemplate );
		}
	}
	return false;
}

// ------------------------------------------------------------------------------------------------
// TheSuperHackers @refactor The implementation has been improved and simplified.
// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::evaluateMoraleBonus( Bool inHorde, Bool allowNationalism, HordeActionType type )
{
#ifdef ALLOW_DEMORALIZE

	// if we are demoralized, then we can not have horde and nationalism effects
	if( isDemoralized() )
	{
		Object *us = getObject();

		// demoralized
		us->setWeaponBonusCondition( WEAPONBONUSCONDITION_DEMORALIZED );

		// we cannot have horde bonuses
		us->clearWeaponBonusCondition( WEAPONBONUSCONDITION_HORDE );
		us->clearWeaponBonusCondition( WEAPONBONUSCONDITION_NATIONALISM );
		us->clearWeaponBonusCondition( WEAPONBONUSCONDITION_FANATICISM );

		Drawable *draw = us->getDrawable();
		if( draw && !us->isKindOf( KINDOF_PORTABLE_STRUCTURE ) )
		{
			draw->setTerrainDecal(TERRAIN_DECAL_DEMORALIZED);
		}

		return;
	}

	// demoralized
	us->clearWeaponBonusCondition( WEAPONBONUSCONDITION_DEMORALIZED );

#endif // ALLOW_DEMORALIZE

	//Lorenzen temporarily disabled, since it fights with the horde buff
	//Object *us = getObject();
	//Drawable *draw = us->getDrawable();
	//if ( draw && !us->isKindOf( KINDOF_PORTABLE_STRUCTURE ) )
	//	draw->setTerrainDecal(TERRAIN_DECAL_NONE);

	switch (type)
	{
	case HORDEACTION_HORDE:
		evaluateNationalismBonusClassic(inHorde, allowNationalism);
		break;

#if !RETAIL_COMPATIBLE_CRC
	case HORDEACTION_HORDE_FIXED:
		evaluateNationalismBonus(inHorde, allowNationalism);
		break;
#endif
	}
}

// ------------------------------------------------------------------------------------------------
// TheSuperHackers @info The classic Nationalism Bonus implementation.
// Is not great, because Nationalism and Fanaticism bonuses are not disabled when leaving the horde.
// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::evaluateNationalismBonusClassic( Bool inHorde, Bool allowNationalism )
{
	Object *us = getObject();

	if( inHorde )
	{
		us->setWeaponBonusCondition( WEAPONBONUSCONDITION_HORDE );
	}
	else
	{
		us->clearWeaponBonusCondition( WEAPONBONUSCONDITION_HORDE );
	}

	if( allowNationalism && hasNationalism() )
	{
		us->setWeaponBonusCondition( WEAPONBONUSCONDITION_NATIONALISM );

		if ( hasFanaticism() )
		{
			us->setWeaponBonusCondition( WEAPONBONUSCONDITION_FANATICISM );
		}
		else
		{
			us->clearWeaponBonusCondition( WEAPONBONUSCONDITION_FANATICISM );
		}
	}
	else
	{
		us->clearWeaponBonusCondition( WEAPONBONUSCONDITION_NATIONALISM );
	}
}

// ------------------------------------------------------------------------------------------------
// TheSuperHackers @bugfix The fixed Nationalism Bonus implementation.
// Nationalism and Fanaticism are now tied to the horde status.
// And Fanaticism is no longer dependent on Nationalism.
// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::evaluateNationalismBonus( Bool inHorde, Bool allowNationalism )
{
	Object *us = getObject();

	if( inHorde )
	{
		us->setWeaponBonusCondition( WEAPONBONUSCONDITION_HORDE );

		if( allowNationalism && hasNationalism() )
		{
			us->setWeaponBonusCondition( WEAPONBONUSCONDITION_NATIONALISM );
		}

		if( allowNationalism && hasFanaticism() )
		{
			us->setWeaponBonusCondition( WEAPONBONUSCONDITION_FANATICISM );
		}
	}
	else
	{
		us->clearWeaponBonusCondition( WEAPONBONUSCONDITION_HORDE );
		us->clearWeaponBonusCondition( WEAPONBONUSCONDITION_NATIONALISM );
		us->clearWeaponBonusCondition( WEAPONBONUSCONDITION_FANATICISM );
	}
}

#ifdef ALLOW_DEMORALIZE
// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::setDemoralized( UnsignedInt durationInFrames )
{
	UnsignedInt prevDemoralizedFrames = GXROW_AIUPDATEINTERFACE.demoralizedFramesLeft;

	// overwrite the previous demoralized time left
	GXROW_AIUPDATEINTERFACE.demoralizedFramesLeft = durationInFrames;

	// if we turned on or turned off we need to re-evaluate our bonus conditions
	if( (prevDemoralizedFrames == 0 && GXROW_AIUPDATEINTERFACE.demoralizedFramesLeft > 0) ||
			(prevDemoralizedFrames > 0 && GXROW_AIUPDATEINTERFACE.demoralizedFramesLeft == 0) )
	{
		// evaluate demoralization, nationalism, and horde effect as they are all intertwined
		Object *us = getObject();
		for( BehaviorModule** u = us->getBehaviorModules(); *u; ++u )
		{
			if ( HordeUpdateInterface *hui = (*u)->getHordeUpdateInterface() )
			{
				evaluateMoraleBonus( hui->isInHorde(), hui->isAllowedNationalism(), hui->getHordeActionType() );
			}
		}
	}
}
#endif

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::privateCommandButton( const CommandButton *commandButton, CommandSourceType cmdSource )
{
	if( !commandButton )
	{
		return;
	}

	if (getObject()->isKindOf(KINDOF_PROJECTILE))
		return;

	//First of all, it's quite possible to get this far with an object incapable of performing such a task. Scripts will have
	//entire teams of multiple unit types and want to order units to do something... if they can, great.. if not, ignore.
	Object *owner = getObject();
	if( owner )
	{
		AIUpdateInterface *ai = owner->getAI();
		if( ai )
		{
			//Make sure the owner has the same command button.
			const CommandSet *commandSet = TheControlBar->findCommandSet( owner->getCommandSetString() );
			if( commandSet )
			{
				for( int i = 0; i < MAX_COMMANDS_PER_SET; i++ )
				{
					const CommandButton *aCommandButton = commandSet->getCommandButton(i);
					if( commandButton == aCommandButton )
					{
						//We found the matching command button so now order the unit to do what the button wants.
						switch( commandButton->getCommandType() )
						{
							//ONLY NO TARGET VIA AI BUTTONS NEED BE IMPLEMENTED HERE!
							case GUI_COMMAND_STOP:
								ai->aiIdle( cmdSource );
								break;
							default:
								if( owner->getName().isNotEmpty() )
								{
									DEBUG_CRASH( ("AIUpdate::privateCommandButton() -- unit %s ('%s'), command %s not implemented.",
										owner->getTemplate()->getName().str(), owner->getName().str(), commandButton->getTextLabel().str() ) );
								}
								else
								{
									DEBUG_CRASH( ("AIUpdate::privateCommandButton() -- unit %s, command %s not implemented.",
										owner->getTemplate()->getName().str(), commandButton->getTextLabel().str() ) );
								}
						}
					}
				}
			}
		}
	}
}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::privateCommandButtonPosition( const CommandButton *commandButton, const Coord3D *pos, CommandSourceType cmdSource )
{
	if( !commandButton )
	{
		return;
	}

	if (getObject()->isKindOf(KINDOF_PROJECTILE))
		return;

	//First of all, it's quite possible to get this far with an object incapable of performing such a task. Scripts will have
	//entire teams of multiple unit types and want to order units to do something... if they can, great.. if not, ignore.
	Object *owner = getObject();
	if( owner )
	{
		AIUpdateInterface *ai = owner->getAI();
		if( ai )
		{
			//Make sure the owner has the same command button.
			const CommandSet *commandSet = TheControlBar->findCommandSet( owner->getCommandSetString() );
			if( commandSet )
			{
				for( int i = 0; i < MAX_COMMANDS_PER_SET; i++ )
				{
					const CommandButton *aCommandButton = commandSet->getCommandButton(i);
					if( commandButton == aCommandButton )
					{
						//We found the matching command button so now order the unit to do what the button wants.
						switch( commandButton->getCommandType() )
						{
							//LOCATION BASED COMMANDS ONLY VIA AI
							case GUI_COMMAND_NONE:
							default:
								if( owner->getName().isNotEmpty() )
								{
									DEBUG_CRASH( ("AIUpdate::privateCommandButtonPosition() -- unit %s ('%s'), command %s not implemented.",
										owner->getTemplate()->getName().str(), owner->getName().str(), commandButton->getTextLabel().str() ) );
								}
								else
								{
									DEBUG_CRASH( ("AIUpdate::privateCommandButtonPosition() -- unit %s, command %s not implemented.",
										owner->getTemplate()->getName().str(), commandButton->getTextLabel().str() ) );
								}
								break;
						}
					}
				}
			}
		}
	}
}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::privateCommandButtonObject( const CommandButton *commandButton, Object *obj, CommandSourceType cmdSource )
{
	if( !commandButton || !obj )
		return;

	if (getObject()->isKindOf(KINDOF_PROJECTILE))
		return;

	//First of all, it's quite possible to get this far with an object incapable of performing such a task. Scripts will have
	//entire teams of multiple unit types and want to order units to do something... if they can, great.. if not, ignore.
	Object *owner = getObject();
	if( owner )
	{
		AIUpdateInterface *ai = owner->getAI();
		//Make sure the owner has the same command button.
		const CommandSet *commandSet = TheControlBar->findCommandSet( owner->getCommandSetString() );
		if( commandSet )
		{
			for( int i = 0; i < MAX_COMMANDS_PER_SET; i++ )
			{
				const CommandButton *aCommandButton = commandSet->getCommandButton(i);
				if( commandButton == aCommandButton )
				{
					//We found the matching command button so now order the unit to do what the button wants.
					switch( commandButton->getCommandType() )
					{
						//OBJECT BASED COMMANDS ONLY VIA AI
						case GUI_COMMAND_COMBATDROP:
							if( ai )
							{
								ai->aiCombatDrop( obj, *(obj->getPosition()), cmdSource );
							}
							break;
						default:
						{
							AsciiString myName = owner->getTemplate()->getName().str();
							AsciiString myNickname;
							AsciiString targetName = obj->getTemplate()->getName().str();
							AsciiString targetNickname;
							if( owner->getName().isNotEmpty() )
							{
								myNickname.format( "('%s')", owner->getName().str() );
							}
							if( obj->getName().isNotEmpty() )
							{
								targetNickname.format( "('%s')", obj->getName().str() );
							}

							DEBUG_CRASH( ("AIUpdate::privateCommandButtonPosition() -- unit %s %s, command %s at unit %s %s not implemented.",
								myName.str(), myNickname.str(), commandButton->getTextLabel().str(), targetName.str(), targetNickname.str() ) );
						}
					}
				}
			}
		}
	}
}

// ------------------------------------------------------------------------------------------------
AIGroup *AIUpdateInterface::getGroup()
{
	return getObject()->getGroup();
}


///////////////////////////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////

// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::crc( Xfer *x )
{
	CRCGEN_LOG(("AIUpdateInterface::crc() begin - %8.8X", ((XferCRC *)x)->getCRC()));
	// extend base class
	UpdateModule::crc( x );

	xfer(x);

	CRCGEN_LOG(("AIUpdateInterface::crc() end - %8.8X", ((XferCRC *)x)->getCRC()));

}

// ------------------------------------------------------------------------------------------------
/** Xfer method
	* Version Info:
	* 1: Initial version */
// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::xfer( Xfer *xfer )
{
  // version
  const XferVersion currentVersion = 4;
  XferVersion version = currentVersion;
  xfer->xferVersion( &version, currentVersion );

 // extend base class
  UpdateModule::xfer( xfer );

	xfer->xferUnsignedInt(&GXROW_AIUPDATEINTERFACE.priorWaypointID);
	xfer->xferUnsignedInt(&GXROW_AIUPDATEINTERFACE.currentWaypointID);
	xfer->xferSnapshot(GXROW_AIUPDATEINTERFACE.stateMachine);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.isAiDead);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.isRecruitable);

	xfer->xferUnsignedInt(&GXROW_AIUPDATEINTERFACE.nextEnemyScanTime);
	xfer->xferObjectID(&GXROW_AIUPDATEINTERFACE.currentVictimID);
	xfer->xferReal(&GXROW_AIUPDATEINTERFACE.desiredSpeed);
	xfer->xferUser(&m_lastCommandSource, sizeof(m_lastCommandSource));
	xfer->xferUser(&GXROW_AIUPDATEINTERFACE.guardTargetType[0], sizeof(GXROW_AIUPDATEINTERFACE.guardTargetType));
	xfer->xferUser(&GXROW_AIUPDATEINTERFACE.guardTargetType[1], sizeof(GXROW_AIUPDATEINTERFACE.guardTargetType));
	xfer->xferCoord3D(&GXROW_AIUPDATEINTERFACE.locationToGuard);

	xfer->xferObjectID(&GXROW_AIUPDATEINTERFACE.objectToGuard);

	AsciiString triggerName;
	if (GXROW_AIUPDATEINTERFACE.areaToGuard) triggerName = GXROW_AIUPDATEINTERFACE.areaToGuard->getTriggerName();
	xfer->xferAsciiString(&triggerName);
	if (xfer->getXferMode() == XFER_LOAD)
	{
		if (triggerName.isNotEmpty()) {
			GXROW_AIUPDATEINTERFACE.areaToGuard = TheTerrainLogic->getTriggerAreaByName(triggerName);
		}
	}

	AsciiString attackName;
	if (GXROW_AIUPDATEINTERFACE.attackInfo) attackName = GXROW_AIUPDATEINTERFACE.attackInfo->getName();
	xfer->xferAsciiString(&attackName);
	if (xfer->getXferMode() == XFER_LOAD)
	{
		if (attackName.isNotEmpty()) {
			GXROW_AIUPDATEINTERFACE.attackInfo = TheScriptEngine->getAttackInfo(attackName);
		}
	}

	xfer->xferInt(&GXROW_AIUPDATEINTERFACE.waypointCount);
	if (GXROW_AIUPDATEINTERFACE.waypointCount<0 || GXROW_AIUPDATEINTERFACE.waypointCount>MAX_WAYPOINTS) {
		DEBUG_CRASH(("Invalid waypoint count %d, max = %d", GXROW_AIUPDATEINTERFACE.waypointCount, MAX_WAYPOINTS));
		throw SC_INVALID_DATA;
	}
	Int i;
	for (i=0; i<GXROW_AIUPDATEINTERFACE.waypointCount; i++) {
		xfer->xferCoord3D(&GXROW_AIUPDATEINTERFACE.waypointQueue[i]);
	}
	xfer->xferInt(&GXROW_AIUPDATEINTERFACE.waypointIndex);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.executingWaypointQueue);

	UnsignedInt id = INVALID_WAYPOINT_ID;
	if (GXROW_AIUPDATEINTERFACE.completedWaypoint) {
		id = GXROW_AIUPDATEINTERFACE.completedWaypoint->getID();
	}
	xfer->xferUnsignedInt(&id);
	if (xfer->getXferMode() == XFER_LOAD)
	{
		GXROW_AIUPDATEINTERFACE.completedWaypoint = TheTerrainLogic->getWaypointByID(id);
	}

	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.waitingForPath);
	Bool gotPath = (GXROW_AIUPDATEINTERFACE.path != nullptr);
	xfer->xferBool(&gotPath);
	if (xfer->getXferMode() == XFER_LOAD)	{
		if (gotPath) {
			GXROW_AIUPDATEINTERFACE.path = newInstance(Path);
		}
	}
	if (gotPath) {
		xfer->xferSnapshot(GXROW_AIUPDATEINTERFACE.path);
	}
	xfer->xferObjectID(&GXROW_AIUPDATEINTERFACE.requestedVictimID);
	xfer->xferCoord3D(&GXROW_AIUPDATEINTERFACE.requestedDestination);
	xfer->xferCoord3D(&GXROW_AIUPDATEINTERFACE.requestedDestination2);

	// Not needed - we will recompute paths on load.
	//xfer->xferUnsignedInt(&GXROW_AIUPDATEINTERFACE.pathTimestamp);

	xfer->xferObjectID(&GXROW_AIUPDATEINTERFACE.ignoreObstacleID);
	xfer->xferReal(&GXROW_AIUPDATEINTERFACE.pathExtraDistance);
	xfer->xferICoord2D(&GXROW_AIUPDATEINTERFACE.pathfindGoalCell);
	xfer->xferICoord2D(&GXROW_AIUPDATEINTERFACE.pathfindCurCell);

	// Not needed - jba.
	//Int					GXROW_AIUPDATEINTERFACE.blockedFrames;						///< Number of frames we've been blocked.
	//Real				GXROW_AIUPDATEINTERFACE.curMaxBlockedSpeed;				///< Max speed we can have and not run into blocking things.
	//Bool				GXROW_AIUPDATEINTERFACE.isBlocked;
	//Bool				GXROW_AIUPDATEINTERFACE.isBlockedAndStuck;				///< True if we are stuck & need to recompute path.
	//Bool				GXROW_AIUPDATEINTERFACE.isInUpdate;
	//Bool				GXROW_AIUPDATEINTERFACE.fixLocoInPostProcess;

	xfer->xferUnsignedInt(&GXROW_AIUPDATEINTERFACE.ignoreCollisionsUntil);
	xfer->xferUnsignedInt(&GXROW_AIUPDATEINTERFACE.queueForPathFrame);
	xfer->xferCoord3D(&GXROW_AIUPDATEINTERFACE.finalPosition);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.doFinalPosition);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.isAttackPath);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.isFinalGoal);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.isApproachPath);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.isSafePath);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.movementComplete);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.isSafePath);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.upgradedLocomotors);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.canPathThroughUnits);
	xfer->xferBool(&GXROW_AIUPDATEINTERFACE.randomlyOffsetMoodCheck);
	xfer->xferObjectID(&GXROW_AIUPDATEINTERFACE.repulsor1);
	xfer->xferObjectID(&GXROW_AIUPDATEINTERFACE.repulsor2);

	if (version < 3)
	{
		Int lastFrameMoved = 0;
		xfer->xferInt(&lastFrameMoved);
	}

	xfer->xferObjectID(&GXROW_AIUPDATEINTERFACE.moveOutOfWay1);
	xfer->xferObjectID(&GXROW_AIUPDATEINTERFACE.moveOutOfWay2);

	if (xfer->getXferMode() == XFER_LOAD && version < 4)
	{
		// Read in from .ini
		//LocomotorSet			GXROW_AIUPDATEINTERFACE.locomotorSet;
		AsciiString setName;
		if (GXROW_AIUPDATEINTERFACE.curLocomotorSet > LOCOMOTORSET_INVALID && GXROW_AIUPDATEINTERFACE.curLocomotorSet < LOCOMOTORSET_COUNT)
			setName = TheLocomotorSetNames[GXROW_AIUPDATEINTERFACE.curLocomotorSet];

		xfer->xferAsciiString(&setName);

		if (setName.isNotEmpty())
			GXROW_AIUPDATEINTERFACE.curLocomotorSet = (LocomotorSetType)INI::scanIndexList(setName.str(), TheLocomotorSetNames);

		GXROW_AIUPDATEINTERFACE.fixLocoInPostProcess = TRUE;
	}
	else
	{
		if (xfer->getXferMode() == XFER_LOAD)
		{
			// our ctor choose a NORMAL set for us. it's simpler
			// to simply clear out whatever we have here and allow
			// xferSelfAndCurLocoPtr() to continue to require a pristine,
			// empty set. (srj)
			GXROW_AIUPDATEINTERFACE.locomotorSet.clear(); GXROW_AIUPDATEINTERFACE.gxLocoValid = false;
			GXROW_AIUPDATEINTERFACE.curLocomotor = nullptr;
		}
		GXROW_AIUPDATEINTERFACE.locomotorSet.xferSelfAndCurLocoPtr(xfer, &GXROW_AIUPDATEINTERFACE.curLocomotor); GXROW_AIUPDATEINTERFACE.gxLocoValid = false;
		xfer->xferUser(&GXROW_AIUPDATEINTERFACE.curLocomotorSet, sizeof(GXROW_AIUPDATEINTERFACE.curLocomotorSet));
	}

	xfer->xferUser(&GXROW_AIUPDATEINTERFACE.locomotorGoalType, sizeof(GXROW_AIUPDATEINTERFACE.locomotorGoalType));
	xfer->xferCoord3D(&GXROW_AIUPDATEINTERFACE.locomotorGoalData);

	for (i=0; i<MAX_TURRETS; i++) {
		if (GXROW_AIUPDATEINTERFACE.turretAI[i]) {
			xfer->xferSnapshot(GXROW_AIUPDATEINTERFACE.turretAI[i]);
		}
	}
	xfer->xferUser(&GXROW_AIUPDATEINTERFACE.turretSyncFlag, sizeof(GXROW_AIUPDATEINTERFACE.turretSyncFlag));
	xfer->xferUser(&GXROW_AIUPDATEINTERFACE.attitude, sizeof(GXROW_AIUPDATEINTERFACE.attitude));

	xfer->xferUnsignedInt(&GXROW_AIUPDATEINTERFACE.nextMoodCheckTime);
	if (version == 1)
	{
		// surrender + demoralize
#ifdef ALLOW_DEMORALIZE
		xfer->xferUnsignedInt(&GXROW_AIUPDATEINTERFACE.demoralizedFramesLeft);
#else
		UnsignedInt demoralizedFramesLeft = 0;
		xfer->xferUnsignedInt(&demoralizedFramesLeft);
#endif
#ifdef ALLOW_SURRENDER
		xfer->xferUnsignedInt(&GXROW_AIUPDATEINTERFACE.surrenderedFramesLeft);
		xfer->xferInt(&GXROW_AIUPDATEINTERFACE.surrenderedPlayerIndex);
#else
		UnsignedInt surrenderedFramesLeft = 0;
		Int surrenderedPlayerIndex = 0;
		xfer->xferUnsignedInt(&surrenderedFramesLeft);
		xfer->xferInt(&surrenderedPlayerIndex);
#endif
	}
	else if (version == 2)
	{
#ifdef ALLOW_SURRENDER
		DEBUG_CRASH(("fix me ALLOW_SURRENDER"));	// should not happen
#endif
		// demoralize only
#ifdef ALLOW_DEMORALIZE
		xfer->xferUnsignedInt(&GXROW_AIUPDATEINTERFACE.demoralizedFramesLeft);
#else
		UnsignedInt tmp0 = 0;
		xfer->xferUnsignedInt(&tmp0);
#endif
	}
	else
	{
		// else no surrender or demoralize
#ifdef ALLOW_SURRENDER
		DEBUG_CRASH(("fix me ALLOW_SURRENDER"));	// should not happen
#endif
#ifdef ALLOW_DEMORALIZE
		DEBUG_CRASH(("fix me ALLOW_DEMORALIZE"));	// should not happen
#endif
	}

	xfer->xferObjectID(&GXROW_AIUPDATEINTERFACE.crateCreated);
	if (version < 3)
	{
		Int repulsorCountdown = 0;
		xfer->xferInt(&repulsorCountdown);
	}


}

// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void AIUpdateInterface::loadPostProcess()
{
	UpdateModule::loadPostProcess();

	if (GXROW_AIUPDATEINTERFACE.fixLocoInPostProcess && GXROW_AIUPDATEINTERFACE.curLocomotorSet!=LOCOMOTORSET_INVALID)
	{
		GXROW_AIUPDATEINTERFACE.fixLocoInPostProcess = FALSE;

		LocomotorSetType lst = GXROW_AIUPDATEINTERFACE.curLocomotorSet;
		// Set the current to invalid, because chooseLocomotorSet aborts if it is already set to the desired value.
		GXROW_AIUPDATEINTERFACE.curLocomotorSet = LOCOMOTORSET_INVALID;
		chooseLocomotorSet(lst);
	}

	if (!isMoving()) {
		GXROW_AIUPDATEINTERFACE.pathfindGoalCell.x = -1;
		GXROW_AIUPDATEINTERFACE.pathfindGoalCell.y = -1;
		TheAI->pathfinder()->updateGoal(getObject(), getObject()->getPosition(), getObject()->getLayer());
		GXROW_AIUPDATEINTERFACE.pathfindCurCell.x = -1;
		GXROW_AIUPDATEINTERFACE.pathfindCurCell.y = -1;
		TheAI->pathfinder()->updatePos(getObject(), getObject()->getPosition());
	}	else {
		if (GXROW_AIUPDATEINTERFACE.pathfindGoalCell.x >= 0 && GXROW_AIUPDATEINTERFACE.pathfindGoalCell.y >= 0) {
			Coord3D goalPos;
			goalPos.x = GXROW_AIUPDATEINTERFACE.pathfindGoalCell.x * PATHFIND_CELL_SIZE_F + PATHFIND_CELL_SIZE_F*0.5f;
			goalPos.y = GXROW_AIUPDATEINTERFACE.pathfindGoalCell.y * PATHFIND_CELL_SIZE_F + PATHFIND_CELL_SIZE_F*0.5f;
			GXROW_AIUPDATEINTERFACE.pathfindGoalCell.x = -1;
			GXROW_AIUPDATEINTERFACE.pathfindGoalCell.y = -1;
			TheAI->pathfinder()->updateGoal(getObject(), &goalPos, getObject()->getLayer());
		}
	}

}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
Int AIUpdateInterface::friend_getWaypointGoalPathSize() const
{
			//
			// it is VERY IMPORTANT to check for the current state type as being follow-path,
			// because "getGoalPath" and friends are used for other things (eg, jet takeoff and landing).
			// if you don't do this check, you will end up with really bizarre behavior in obscure jet-related
			// cases, and our users will all laugh at us.
			//
			// the goalpath should really be completely private, but at this point, this ugly scheme
			// has to be lived with. (srj)
			//
	if (getAIStateType() != AI_FOLLOW_PATH)
		return 0;

	return getStateMachine()->getGoalPathSize();
}

// ------------------------------------------------------------------------------------------------
Bool AIUpdateInterface::hasLocomotorForSurface(LocomotorSurfaceType surfaceType)
{
	LocomotorSurfaceTypeMask surfaceMask = (LocomotorSurfaceTypeMask)surfaceType;
	if (GXROW_AIUPDATEINTERFACE.locomotorSet.findLocomotor(surfaceMask))
		return TRUE;
	else
		return FALSE;
}

// ------------------------------------------------------------------------------------------------
