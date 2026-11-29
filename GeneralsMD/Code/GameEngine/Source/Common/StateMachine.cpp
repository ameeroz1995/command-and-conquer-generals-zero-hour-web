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

// StateMachine.cpp
// Implementation of basic state machine
// Author: Michael S. Booth, January 2002

#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine
#include "Common/GxSweep.h"
#include "Common/GxAiLists.h"

#include "Common/Errors.h"
#include "Common/StateMachine.h"
#include "Common/ThingTemplate.h"
#include "Common/GameState.h"
#include "Common/GlobalData.h"
#include "Common/Xfer.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"

#include "ref_ptr.h"
#include "Common/GxTime.h"
#include <typeinfo>

// Web port (round 5, units are pure data): State's per-unit state is a row of TheGxStates;
// GXROW_STATE is this unit's row (the old m_ members), so logic and xfer/CRC order are unchanged.
#define GXROW_STATE (const_cast<GxStateRow &>(*m_gxStateRow))


// Web port (round 5, units are pure data): StateMachine's per-unit state is a row of TheGxStateMachines;
// GXROW_STATEMACHINE is this unit's row (the old m_ members), so logic and xfer/CRC order are unchanged.
#define GXROW_STATEMACHINE (const_cast<GxStateMachineRow &>(*m_gxStateMachineRow))



//------------------------------------------------------------------------------ Performance Timers
//#include "Common/PerfMetrics.h"
//#include "Common/PerfTimer.h"

//static PerfTimer s_stateMachineTimer("StateMachine::update", false, PERFMETRICS_LOGIC_STARTFRAME, PERFMETRICS_LOGIC_STOPFRAME);
//-------------------------------------------------------------------------------------------------
//-----------------------------------------------------------------------------
/**
 * Constructor
 */
State::State( StateMachine *machine, AsciiString name )
{

#ifdef STATE_MACHINE_DEBUG
	GXROW_STATE.name = name;
#endif
	GXROW_STATE.ID = INVALID_STATE_ID;
	GXROW_STATE.successStateID = INVALID_STATE_ID;
	GXROW_STATE.failureStateID = INVALID_STATE_ID;
	GXROW_STATE.machine = machine;
}

//-----------------------------------------------------------------------------
/**
 * Add another state transition condition for this state
 */
void State::friend_onCondition( StateTransFuncPtr test, StateID toStateID, void* userData, const char* description )
{
	GXROW_STATE.transitions.push_back(TransitionInfo(test, toStateID, userData, description));
}

void State::friend_setConditions( const StateConditionInfo *conditions )
{
	GXROW_STATE.gxConds = conditions;
}


//-----------------------------------------------------------------------------
class StIncrementer
{
private:
	Int& num;
public:
	StIncrementer(Int& n) : num(n)
	{
		++num;
	}
	~StIncrementer()
	{
		--num;
	}
};
#ifdef STATE_MACHINE_DEBUG
//-----------------------------------------------------------------------------
std::vector<StateID> * State::getTransitions()
{
	std::vector<StateID> *ids = new std::vector<StateID>;
	ids->push_back(GXROW_STATE.successStateID);
	ids->push_back(GXROW_STATE.failureStateID);
	// check transition condition list
	for (const StateConditionInfo *c = GXROW_STATE.gxConds; c && c->test; ++c)
		ids->push_back(c->toStateID);
	if (!GXROW_STATE.transitions.empty())
	{
		for(std::vector<TransitionInfo>::const_iterator it = GXROW_STATE.transitions.begin(); it != GXROW_STATE.transitions.end(); ++it)
		{
			ids->push_back(it->toStateID);
		}
	}
	return ids;
}
#endif

//-----------------------------------------------------------------------------
/**
 * Given a return code, handle state transitions
 */
StateReturnType State::friend_checkForTransitions( StateReturnType status )
{
	static Int checkfortransitionsnum = 0;

	StIncrementer inc(checkfortransitionsnum);
	if (checkfortransitionsnum >= 20)
	{
		DEBUG_CRASH(("checkfortransitionsnum is > 20"));
		return STATE_FAILURE;
	}

	DEBUG_ASSERTCRASH(!IS_STATE_SLEEP(status), ("Please handle sleep states prior to this"));

	// handle transitions
	switch( status )
	{
		case STATE_SUCCESS:
			// check if machine should exit
			if (GXROW_STATE.successStateID == EXIT_MACHINE_WITH_SUCCESS)
			{
				getMachine()->internalSetState( MACHINE_DONE_STATE_ID );
				return STATE_SUCCESS;
			}
			else if (GXROW_STATE.successStateID == EXIT_MACHINE_WITH_FAILURE)
			{
				getMachine()->internalSetState( MACHINE_DONE_STATE_ID );
				return STATE_FAILURE;
			}

			// move to new state
			return getMachine()->internalSetState( GXROW_STATE.successStateID );

		case STATE_FAILURE:
			// check if machine should exit
			if (GXROW_STATE.failureStateID == EXIT_MACHINE_WITH_SUCCESS)
			{
				getMachine()->internalSetState( MACHINE_DONE_STATE_ID );
				return STATE_SUCCESS;
			}
			else if (GXROW_STATE.failureStateID == EXIT_MACHINE_WITH_FAILURE)
			{
				getMachine()->internalSetState( MACHINE_DONE_STATE_ID );
				return STATE_FAILURE;
			}

			// move to new state
			return getMachine()->internalSetState( GXROW_STATE.failureStateID );

		case STATE_CONTINUE:

			// check transition condition list
			if (GXROW_STATE.gxConds)
			{
				// aiInline: the same tests, in the same order, read from defineState's static table
				GxNamedScope gxsTests("~sm.tests");
				for (const StateConditionInfo *c = GXROW_STATE.gxConds; c->test != nullptr; ++c)
				{
					if (c->test( this, c->userData ))
					{
						if (c->toStateID == EXIT_MACHINE_WITH_SUCCESS)
							return STATE_SUCCESS;
						else if (c->toStateID == EXIT_MACHINE_WITH_FAILURE)
							return STATE_FAILURE;
						return getMachine()->internalSetState( c->toStateID );
					}
				}
			}
			else if (!GXROW_STATE.transitions.empty())
			{
				GxNamedScope gxsTests("~sm.tests");	// tickTiming (ai): the condition tests (and any state change they start)
				for(std::vector<TransitionInfo>::const_iterator it = GXROW_STATE.transitions.begin(); it != GXROW_STATE.transitions.end(); ++it)
				{
					if (it->test( this, it->userData ))
					{
						// test returned true, change to associated state

	#ifdef STATE_MACHINE_DEBUG
						if (getMachine()->getWantsDebugOutput())
						{
							DEBUG_LOG(("%d '%s' -- '%s' condition '%s' returned true!", TheGameLogic->getFrame(), getMachineOwner()->getTemplate()->getName().str(),
											getMachine()->getName().str(), it->description ? it->description : "[no description]"));
						}
	#endif

						// check if machine should exit
						if (it->toStateID == EXIT_MACHINE_WITH_SUCCESS)
						{
							return STATE_SUCCESS;
						}
						else if (it->toStateID == EXIT_MACHINE_WITH_FAILURE)
						{
							return STATE_FAILURE;//Lorenzen wants to know why...
						}

						// move to new state
						return getMachine()->internalSetState( it->toStateID );
					}
				}
			}
			break;
	}

	// the machine keeps running
	return STATE_CONTINUE;
}

//-----------------------------------------------------------------------------
/**
 * Given a return code, handle state transitions
 */
StateReturnType State::friend_checkForSleepTransitions( StateReturnType status )
{
	static Int checkfortransitionsnum = 0;

	StIncrementer inc(checkfortransitionsnum);
	if (checkfortransitionsnum >= 20)
	{
		DEBUG_CRASH(("checkforsleeptransitionsnum is > 20"));
		return STATE_FAILURE;
	}

	DEBUG_ASSERTCRASH(IS_STATE_SLEEP(status), ("Please only pass sleep states here"));

	// check transition condition list
	if (GXROW_STATE.gxConds)
	{
		// aiInline: the same tests, in the same order, read from defineState's static table
		for (const StateConditionInfo *c = GXROW_STATE.gxConds; c->test != nullptr; ++c)
		{
			if (!c->test( this, c->userData ))
				continue;
			if (c->toStateID == EXIT_MACHINE_WITH_SUCCESS)
				return STATE_SUCCESS;
			else if (c->toStateID == EXIT_MACHINE_WITH_FAILURE)
				return STATE_FAILURE;
			return getMachine()->internalSetState( c->toStateID );
		}
		return status;
	}
	if (GXROW_STATE.transitions.empty())
		return status;

	for(std::vector<TransitionInfo>::const_iterator it = GXROW_STATE.transitions.begin(); it != GXROW_STATE.transitions.end(); ++it)
	{
		if (!it->test( this, it->userData ))
			continue;

		// test returned true, change to associated state

#ifdef STATE_MACHINE_DEBUG
		if (getMachine()->getWantsDebugOutput())
		{
			DEBUG_LOG(("%d '%s' -- '%s' condition '%s' returned true!", TheGameLogic->getFrame(), getMachineOwner()->getTemplate()->getName().str(),
							getMachine()->getName().str(), it->description ? it->description : "[no description]"));
		}
#endif

		// check if machine should exit
		if (it->toStateID == EXIT_MACHINE_WITH_SUCCESS)
		{
			return STATE_SUCCESS;
		}
		else if (it->toStateID == EXIT_MACHINE_WITH_FAILURE)
		{
			return STATE_FAILURE;
		}
		else
		{
			// move to new state
			return getMachine()->internalSetState( it->toStateID );
		}
	}

	return status;
}
//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------

//-----------------------------------------------------------------------------
/**
 * Constructor
 */
StateMachine::StateMachine( Object *owner, AsciiString name )
{

	GXROW_STATEMACHINE.owner = owner;
	GXROW_STATEMACHINE.sleepTill = 0;
	GXROW_STATEMACHINE.defaultStateID = INVALID_STATE_ID;
	GXROW_STATEMACHINE.defaultStateInited = false;
	GXROW_STATEMACHINE.currentState = nullptr; gxNoteCurrentState();
	GXROW_STATEMACHINE.locked = false;
#ifdef STATE_MACHINE_DEBUG
	GXROW_STATEMACHINE.name = name;
	GXROW_STATEMACHINE.debugOutput = false;
	GXROW_STATEMACHINE.lockedby = nullptr;
#endif
	internalClear();
}


// web port (stateNoMap): every state this machine owns, in ascending ID order (the order the map alone gave):
// the array's states first when they are not also in the map (IDs < 1024), then the map's.
template <class F> static inline void gxForEachState(GxStateMachineRow &r, F f)
{
	if (r.gxNoMap)
		for (size_t k = 0; k < r.stateById.size(); ++k)
			if (r.stateById[k]) f(r.stateById[k]);
	for (std::map<StateID, State *>::iterator i = r.stateMap.begin(); i != r.stateMap.end(); ++i)
		f(i->second);
}

//-----------------------------------------------------------------------------
/**
 * Destructor.  Destroy any states attached to this machine.
 */
StateMachine::~StateMachine()
{

	// do not allow current state to exit
	if (GXROW_STATEMACHINE.currentState)
		GXROW_STATEMACHINE.currentState->onExit( EXIT_RESET );

	// delete all states in the mapping (stateNoMap: and the array's own)
	gxForEachState(GXROW_STATEMACHINE, [](State *st) { deleteInstance(st); });
}

//-----------------------------------------------------------------------------
#ifdef STATE_MACHINE_DEBUG
Bool StateMachine::getWantsDebugOutput() const
{
	if (GXROW_STATEMACHINE.debugOutput)
	{
		return true;
	}

	if (TheGlobalData->m_stateMachineDebug)
	{
		return true;
	}

#ifdef DEBUG_OBJECT_ID_EXISTS
	if (TheObjectIDToDebug != 0 && getOwner() != nullptr && getOwner()->getID() == TheObjectIDToDebug)
	{
		return true;
	}
#endif

	return false;
}
#endif

//-----------------------------------------------------------------------------
/**
 * Clear the internal variables of state machine to known values.
 */
void StateMachine::internalClear()
{
	GXROW_STATEMACHINE.goalObjectID = INVALID_ID;
	GXROW_STATEMACHINE.goalPosition.x = 0.0f;
	GXROW_STATEMACHINE.goalPosition.y = 0.0f;
	GXROW_STATEMACHINE.goalPosition.z = 0.0f;
#ifdef STATE_MACHINE_DEBUG
	if (getWantsDebugOutput())
	{
		DEBUG_LOG(("%d '%s'%x -- '%s' %x internalClear()", TheGameLogic->getFrame(), GXROW_STATEMACHINE.owner->getTemplate()->getName().str(), GXROW_STATEMACHINE.owner, GXROW_STATEMACHINE.name.str(), this));
	}
#endif
}

//-----------------------------------------------------------------------------
void StateMachine::gxRecycle()
{
	// as ~StateMachine: the current state exits with EXIT_RESET, lock or not
	if (GXROW_STATEMACHINE.currentState)
		GXROW_STATEMACHINE.currentState->onExit( EXIT_RESET );
	// as StateMachine::StateMachine
	GXROW_STATEMACHINE.sleepTill = 0;
	GXROW_STATEMACHINE.defaultStateInited = false;
	GXROW_STATEMACHINE.currentState = nullptr; gxNoteCurrentState();
	GXROW_STATEMACHINE.locked = false;
#ifdef STATE_MACHINE_DEBUG
	GXROW_STATEMACHINE.lockedby = nullptr;
#endif
	internalClear();
	gxForEachState(GXROW_STATEMACHINE, [](State *st) { st->gxReinit(); });
}

//-----------------------------------------------------------------------------
/**
 * Clear the machine
 */
void StateMachine::clear()
{
	// if the machine is locked, it cannot be cleared
	if (GXROW_STATEMACHINE.locked)
	{
#ifdef STATE_MACHINE_DEBUG
		if (GXROW_STATEMACHINE.currentState) DEBUG_LOG((" cur state '%s'", GXROW_STATEMACHINE.currentState->getName().str()));
		DEBUG_LOG(("machine is locked (by %s), cannot be cleared (Please don't ignore; this generally indicates a potential logic flaw)",GXROW_STATEMACHINE.lockedby));
#endif
		return;
	}

	// invoke the old state's onExit()
	if (GXROW_STATEMACHINE.currentState)
		GXROW_STATEMACHINE.currentState->onExit( EXIT_RESET );

	GXROW_STATEMACHINE.currentState = nullptr; gxNoteCurrentState();

	internalClear();
}

//-----------------------------------------------------------------------------
/**
 * Reset the machine to its default state
 */
StateReturnType StateMachine::resetToDefaultState()
{
	// if the machine is locked, it cannot be reset
	if (GXROW_STATEMACHINE.locked)
	{
#ifdef STATE_MACHINE_DEBUG
		if (GXROW_STATEMACHINE.currentState) DEBUG_LOG((" cur state '%s'", GXROW_STATEMACHINE.currentState->getName().str()));
		DEBUG_LOG(("machine is locked (by %s), cannot be cleared (Please don't ignore; this generally indicates a potential logic flaw)",GXROW_STATEMACHINE.lockedby));
#endif
		return STATE_FAILURE;
	}

	if (!GXROW_STATEMACHINE.defaultStateInited)
	{
		DEBUG_CRASH(("you may not call resetToDefaultState before initDefaultState"));
		return STATE_FAILURE;
	}

	// allow current state to exit with EXIT_RESET if present
	if (GXROW_STATEMACHINE.currentState)
		GXROW_STATEMACHINE.currentState->onExit( EXIT_RESET );
	GXROW_STATEMACHINE.currentState = nullptr; gxNoteCurrentState();

	//
	// the current state has done an onExit, clear the internal guts before we set
	// the new state, to clear it after the new state is set might be overwriting
	// things the new state transition causes to happen
	//
	internalClear();

	// change to the default state
	StateReturnType status = internalSetState( GXROW_STATEMACHINE.defaultStateID );

	DEBUG_ASSERTCRASH( status != STATE_FAILURE, ( "StateMachine::resetToDefaultState() Error setting default state" ) );

	return status;

}

//-----------------------------------------------------------------------------
/**
 * Run one step of the machine
 */
StateReturnType StateMachine::updateStateMachine()
{
	UnsignedInt now = TheGameLogic->getFrame();
	if (GXROW_STATEMACHINE.sleepTill != 0 && now < GXROW_STATEMACHINE.sleepTill)
	{
		if( GXROW_STATEMACHINE.currentState == nullptr )
		{
			return STATE_FAILURE;
		}
		return GXROW_STATEMACHINE.currentState->friend_checkForSleepTransitions( STATE_SLEEP(GXROW_STATEMACHINE.sleepTill - now) );
	}

	// not sleeping anymore
	GXROW_STATEMACHINE.sleepTill = 0;

	if (GXROW_STATEMACHINE.currentState)
	{
		// TheSuperHackers @bugfix xezon 20/05/2025 Defer the deletion of this state machine.
		// Calling GXROW_STATEMACHINE.currentState->update() can release this state machine in certain circumstances,
		// for example if something kills the entity of this state machine as a result of this state update.
		// See https://github.com/TheSuperHackers/GeneralsGameCode/issues/212
		RefCountPtr<StateMachine> refThis = RefCountPtr<StateMachine>::Create_AddRef(this);

		// update() can change GXROW_STATEMACHINE.currentState, so save it for a moment...
		State* stateBeforeUpdate = GXROW_STATEMACHINE.currentState;

		// execute this state
		StateReturnType status;
		if (gxTimingOn())
		{
			GxNamedScope gxs(typeid(*stateBeforeUpdate).name());	// tickTiming (ai, phase 13 part A): self time per state class
			status = GXROW_STATEMACHINE.currentState->update();
		}
		else
			status = GXROW_STATEMACHINE.currentState->update();

		// it is possible that the state's update() method clears the state machine.
		if (GXROW_STATEMACHINE.currentState == nullptr)
		{
			return STATE_FAILURE;
		}

		// here's the scenario:
		// -- State A calls foo() and then says "sleep for 2000 frames".
		// -- however, foo() called setState() to State B. thus our current state is not the same.
		// -- thus, if the state changed, we must ignore any sleep result and pretend we got STATE_CONTINUE,
		// so that the new state will be called immediately.
		if (stateBeforeUpdate != GXROW_STATEMACHINE.currentState)
		{
			status = STATE_CONTINUE;
		}

		if (IS_STATE_SLEEP(status))
		{
			// hey, we're sleepy!
			GXROW_STATEMACHINE.sleepTill = now + GET_STATE_SLEEP_FRAMES(status);
			return GXROW_STATEMACHINE.currentState->friend_checkForSleepTransitions( STATE_SLEEP(GXROW_STATEMACHINE.sleepTill - now) );
		}
		else
		{
			// check for state transitions, possibly exiting this machine
			GxNamedScope gxs("~sm.transitions");
			return GXROW_STATEMACHINE.currentState->friend_checkForTransitions( status );
		}
	}
	else
	{
		DEBUG_CRASH(("State machine has no current state -- did you remember to call initDefaultState?"));
		return STATE_FAILURE;
	}
}

//-----------------------------------------------------------------------------
/**
 * Given a unique (for this machine) id number, and an instance of the
 * State class, the machine records this as a possible state, and
 * retains the id mapping.
 * These state id's are used to change the machine's state via setState().
 */
void StateMachine::defineState( StateID id, State *state, StateID successID, StateID failureID, const StateConditionInfo* conditions )
{
#ifdef STATE_MACHINE_DEBUG
	DEBUG_ASSERTCRASH(GXROW_STATEMACHINE.stateMap.find( id ) == GXROW_STATEMACHINE.stateMap.end(), ("duplicate state ID in statemachine %s",GXROW_STATEMACHINE.name.str()));
#endif

	if (!GXROW_STATEMACHINE.gxDefined)
	{
		GXROW_STATEMACHINE.gxDefined = true;
		GXROW_STATEMACHINE.gxNoMap = gxSweepOn(GXSW_STATE_NOMAP);
		if (GXROW_STATEMACHINE.gxNoMap) GXROW_STATEMACHINE.stateById.reserve(64);
	}
	// map the ID to the state (stateNoMap: only an ID without an array slot)
	if (!GXROW_STATEMACHINE.gxNoMap || (UnsignedInt)id >= 1024)
		GXROW_STATEMACHINE.stateMap.insert( std::map<StateID, State *>::value_type( id, state ) );
	if ((UnsignedInt)id < 1024)	// stateArray: IDs are small enums; a larger one is only in the map
	{
		std::vector<State *> &v = GXROW_STATEMACHINE.stateById;
		if (v.size() <= (size_t)id) v.resize((size_t)id + 1, nullptr);
		if (!v[id]) v[id] = state;	// insert keeps the first state of an ID, so does the array
	}

	// store the ID in the state itself, as well
	state->friend_setID( id );

	state->friend_onSuccess(successID);
	state->friend_onFailure(failureID);

	if (conditions && conditions->test != nullptr && gxAiListOn(GXAL_AI_INLINE))
	{
		// aiInline (ninth word bit 22, exact): every caller passes a static table, so the state keeps a
		// pointer to it instead of a vector copy (one allocation less per state with conditions per unit)
		state->friend_setConditions(conditions);
		conditions = nullptr;
	}
	while (conditions && conditions->test != nullptr)
	{
		state->friend_onCondition(conditions->test, conditions->toStateID, conditions->userData);
		++conditions;
	}

	if (GXROW_STATEMACHINE.defaultStateID == INVALID_STATE_ID)
		GXROW_STATEMACHINE.defaultStateID = id;
}

//-----------------------------------------------------------------------------
// web port (lazyStates): see StateMachine.h
extern int GLES3_Page_Switches8();
void StateMachine::gxDefineStates( const GxLazyState *defs, Int count )
{
	GxStateMachineRow &r = GXROW_STATEMACHINE;
	if (!r.gxDefined)
	{
		r.gxDefined = true;
		r.gxNoMap = gxSweepOn(GXSW_STATE_NOMAP);
		if (r.gxNoMap) r.stateById.reserve(64);
	}
	const Bool lazy = r.gxNoMap && r.gxLazy == nullptr && (GLES3_Page_Switches8() & 8) != 0;
	if (lazy)
	{
		for (Int k = 0; k < count; ++k)
			if ((UnsignedInt)defs[k].id >= 1024) { DEBUG_CRASH(("lazyStates: state ID too large")); }
		r.gxLazy = defs; r.gxLazyCount = count;
	}
	for (Int k = 0; k < count; ++k)
	{
		const GxLazyState &d = defs[k];
		if (!lazy || d.eager || (UnsignedInt)d.id >= 1024)
		{
			defineState(d.id, d.make(this), d.successID, d.failureID);
			continue;
		}
		// as defineState: an ID already taken keeps its first state; the first ID defined is the default
		std::vector<State *> &v = r.stateById;
		if (v.size() <= (size_t)d.id) v.resize((size_t)d.id + 1, nullptr);
		if (r.defaultStateID == INVALID_STATE_ID)
			r.defaultStateID = d.id;
	}
}

State *StateMachine::gxBuildLazyState( StateID id )
{
	GxStateMachineRow &r = GXROW_STATEMACHINE;
	for (Int k = 0; k < r.gxLazyCount; ++k)
	{
		const GxLazyState &d = r.gxLazy[k];
		if (d.id != id || d.eager) continue;
		std::vector<State *> &v = r.stateById;
		if ((size_t)id < v.size() && v[id]) return v[id];
		State *state = d.make(this);
		v[id] = state;
		state->friend_setID( id );
		state->friend_onSuccess( d.successID );
		state->friend_onFailure( d.failureID );
		return state;
	}
	return nullptr;
}

//-----------------------------------------------------------------------------
/**
 * Given a state ID, return the state instance
 */
State *StateMachine::internalGetState( StateID id )
{
	if (GXROW_STATEMACHINE.gxNoMap || gxSweepOn(GXSW_STATE_ARRAY))
	{
		// stateArray: the state by ID from the array (same state as the map's); anything else as before
		const std::vector<State *> &v = GXROW_STATEMACHINE.stateById;
		if ((UnsignedInt)id < v.size() && v[id])
			return v[id];
		if (GXROW_STATEMACHINE.gxLazy)	// lazyStates: a recipe not built yet
		{
			if (State *st = gxBuildLazyState(id))
				return st;
			if (State *st = gxBuildLazyState(GXROW_STATEMACHINE.defaultStateID))	// the recovery below lands here
				if (GXROW_STATEMACHINE.stateMap.find(id) == GXROW_STATEMACHINE.stateMap.end())
				{
					DEBUG_CRASH( ("StateMachine::internalGetState(): Invalid state for object %s using state %d", GXROW_STATEMACHINE.owner->getTemplate()->getName().str(), id) );
					return st;
				}
		}
	}
	// locate the actual state associated with the given ID
	std::map<StateID, State *>::iterator i;
	i = GXROW_STATEMACHINE.stateMap.find( id );

	if (i == GXROW_STATEMACHINE.stateMap.end())
	{
		DEBUG_CRASH( ("StateMachine::internalGetState(): Invalid state for object %s using state %d", GXROW_STATEMACHINE.owner->getTemplate()->getName().str(), id) );
		DEBUG_LOG(("Transitioning to state %d", (Int)id));
		DEBUG_LOG(("Attempting to recover - locating default state..."));
		if (GXROW_STATEMACHINE.gxNoMap && GXROW_STATEMACHINE.defaultStateID < GXROW_STATEMACHINE.stateById.size() && GXROW_STATEMACHINE.stateById[GXROW_STATEMACHINE.defaultStateID])
			return GXROW_STATEMACHINE.stateById[GXROW_STATEMACHINE.defaultStateID];
		i = GXROW_STATEMACHINE.stateMap.find(GXROW_STATEMACHINE.defaultStateID);
		if (i == GXROW_STATEMACHINE.stateMap.end()) {
			DEBUG_LOG(("Failed to located default state.  Aborting..."));
			throw ERROR_BAD_ARG;
		} else {
			DEBUG_LOG(("Located default state to recover."));
		}
	}

	return (*i).second;
}

//-----------------------------------------------------------------------------
/**
 * Change the current state of the machine.
 * This causes the old state's onExit() method to be invoked,
 * and the new state's onEnter() method to be invoked.
 */
StateReturnType StateMachine::setState( StateID newStateID )
{
	// if the machine is locked, it cannot change state via external events
	if (GXROW_STATEMACHINE.locked)
	{
#ifdef STATE_MACHINE_DEBUG
		if (GXROW_STATEMACHINE.currentState) DEBUG_LOG((" cur state '%s'", GXROW_STATEMACHINE.currentState->getName().str()));
		DEBUG_LOG(("machine is locked (by %s), cannot be cleared (Please don't ignore; this generally indicates a potential logic flaw)",GXROW_STATEMACHINE.lockedby));
#endif
		return STATE_CONTINUE;
	}

	return internalSetState( newStateID );
}

//-----------------------------------------------------------------------------
/**
 * Change the current state of the machine.
 * This causes the old state's onExit() method to be invoked,
 * and the new state's onEnter() method to be invoked.
 */
StateReturnType StateMachine::internalSetState( StateID newStateID )
{
	State *newState = nullptr;

	// anytime the state changes, stop sleeping
	GXROW_STATEMACHINE.sleepTill = 0;

	// if we're not setting the "done" state ID we will continue with the actual transition
	if( newStateID != MACHINE_DONE_STATE_ID )
	{

		// if incoming state is invalid, go to the machine's default state
		if (newStateID == INVALID_STATE_ID)
		{
			newStateID = GXROW_STATEMACHINE.defaultStateID;
			if (newStateID == INVALID_STATE_ID)
			{
				DEBUG_CRASH(("you may NEVER set the current state to an invalid state id."));
				return STATE_FAILURE;
			}
		}

		// extract the state associated with the given ID
		newState = internalGetState( newStateID );
#ifdef STATE_MACHINE_DEBUG
		if (getWantsDebugOutput())
		{
			StateID curState = INVALID_STATE_ID;
			if (GXROW_STATEMACHINE.currentState) {
				curState = GXROW_STATEMACHINE.currentState->getID();
			}
			DEBUG_LOG_RAW(("%d '%s'%x -- '%s' %x exit ", TheGameLogic->getFrame(), GXROW_STATEMACHINE.owner->getTemplate()->getName().str(), GXROW_STATEMACHINE.owner, GXROW_STATEMACHINE.name.str(), this));
			if (GXROW_STATEMACHINE.currentState) {
				DEBUG_LOG_RAW((" '%s' ", GXROW_STATEMACHINE.currentState->getName().str()));
			} else {
				DEBUG_LOG_RAW((" INVALID_STATE_ID "));
			}
			if (newState) {
				DEBUG_LOG(("enter '%s'", newState->getName().str()));
			} else {
				DEBUG_LOG(("to INVALID_STATE"));
			}
		}
#endif
	}

	// invoke the old state's onExit()
	if (GXROW_STATEMACHINE.currentState)
		{ GxNamedScope gxs("~sm.exit"); GXROW_STATEMACHINE.currentState->onExit( EXIT_NORMAL ); }

	// set the new state
	GXROW_STATEMACHINE.currentState = newState; gxNoteCurrentState();

	// invoke the new state's onEnter()
	/// @todo It might be useful to pass the old state in... (MSB)
	if( GXROW_STATEMACHINE.currentState )
	{
		// onEnter() could conceivably change GXROW_STATEMACHINE.currentState, so save it for a moment...
		State* stateBeforeEnter = GXROW_STATEMACHINE.currentState;

		StateReturnType status; { GxNamedScope gxs("~sm.enter"); status = GXROW_STATEMACHINE.currentState->onEnter(); }

		// it is possible that the state's onEnter() method may cause the state to be destroyed
		if (GXROW_STATEMACHINE.currentState == nullptr)
		{
			return STATE_FAILURE;
		}

		// here's the scenario:
		// -- State A calls foo() and then says "sleep for 2000 frames".
		// -- however, foo() called setState() to State B. thus our current state is not the same.
		// -- thus, if the state changed, we must ignore any sleep result and pretend we got STATE_CONTINUE,
		// so that the new state will be called immediately.
		if (stateBeforeEnter != GXROW_STATEMACHINE.currentState)
		{
			status = STATE_CONTINUE;
		}

		if (IS_STATE_SLEEP(status))
		{
			// hey, we're sleepy!
			UnsignedInt now = TheGameLogic->getFrame();
			GXROW_STATEMACHINE.sleepTill = now + GET_STATE_SLEEP_FRAMES(status);
			return GXROW_STATEMACHINE.currentState->friend_checkForSleepTransitions( STATE_SLEEP(GXROW_STATEMACHINE.sleepTill - now) );
		}
		else
		{
			// check for state transitions, possibly exiting this machine
			return GXROW_STATEMACHINE.currentState->friend_checkForTransitions( status );
		}
	}
	else
	{
		return STATE_CONTINUE;  // irrelevant return code, but we must return something
	}
}

//-----------------------------------------------------------------------------
/**
 * Define the default state of the machine, and
 * set the machine's state to it.
 */
StateReturnType StateMachine::initDefaultState()
{
#ifdef DEBUG_LOGGING
#ifdef STATE_MACHINE_DEBUG
#define REALLY_VERBOSE_LOG(x) /* DEBUG_LOG_RAW(x) */
	// Run through all the transitions and make sure there aren't any transitions to undefined states. jba. [8/18/2003]
	std::map<StateID, State *>::iterator i;
	REALLY_VERBOSE_LOG(("SM_BEGIN\n"));
	for( i = GXROW_STATEMACHINE.stateMap.begin(); i != GXROW_STATEMACHINE.stateMap.end(); ++i ) {
		State *state = (*i).second;
		StateID id = state->getID();
		// Check transitions. [8/18/2003]
		std::vector<StateID> *ids = state->getTransitions();
		// check transitions
		REALLY_VERBOSE_LOG(("State %s(%d) : ", state->getName().str(), id));
		if (!ids->empty())
		{
			for(std::vector<StateID>::const_iterator it = ids->begin(); it != ids->end(); ++it)
			{
				StateID curID = *it;
				REALLY_VERBOSE_LOG(("%d('", curID));
				if (curID == INVALID_STATE_ID) {
					REALLY_VERBOSE_LOG(("INVALID_STATE_ID', "));
					continue;
				}
				if (curID == EXIT_MACHINE_WITH_SUCCESS) {
					REALLY_VERBOSE_LOG(("EXIT_MACHINE_WITH_SUCCESS', "));
					continue;
				}
				if (curID == EXIT_MACHINE_WITH_FAILURE) {
					REALLY_VERBOSE_LOG(("EXIT_MACHINE_WITH_FAILURE', "));
					continue;
				}
				// locate the actual state associated with the given ID
				std::map<StateID, State *>::iterator i;
				i = GXROW_STATEMACHINE.stateMap.find( curID );

				if (i == GXROW_STATEMACHINE.stateMap.end()) {
					DEBUG_LOG(("\nState %s(%d) : Transition %d not found", state->getName().str(), id, curID));
					DEBUG_LOG(("This MUST BE FIXED!!!jba"));
					DEBUG_CRASH(("Invalid transition."));
				} else {
					State *st = (*i).second;
					if (st->getName().isNotEmpty()) {
						REALLY_VERBOSE_LOG(("%s') ", st->getName().str()));
					}
				}
			}
		}
		REALLY_VERBOSE_LOG(("\n"));
		delete ids;
		ids = nullptr;
	}
	REALLY_VERBOSE_LOG(("SM_END\n\n"));
#endif
#endif
	DEBUG_ASSERTCRASH(!GXROW_STATEMACHINE.locked, ("Machine is locked here, but probably should not be"));
	if (GXROW_STATEMACHINE.defaultStateInited)
	{
		DEBUG_CRASH(("you may not call initDefaultState twice for the same StateMachine"));
		return STATE_FAILURE;
	}
	else
	{
		GXROW_STATEMACHINE.defaultStateInited = true;
		return internalSetState( GXROW_STATEMACHINE.defaultStateID );
	}
}

//-----------------------------------------------------------------------------
void StateMachine::setGoalObject( const Object *obj )
{
	if (GXROW_STATEMACHINE.locked)
		return;

	internalSetGoalObject( obj );
}

//-----------------------------------------------------------------------------
Bool StateMachine::isGoalObjectDestroyed() const
{
	if (GXROW_STATEMACHINE.goalObjectID == 0)
	{
		return false; // never had a goal object
	}
	return getGoalObject() == nullptr;
}

//-----------------------------------------------------------------------------
void StateMachine::halt()
{
	GXROW_STATEMACHINE.locked = true;
	GXROW_STATEMACHINE.currentState = nullptr; gxNoteCurrentState(); // don't exit current state, just clear it.
#ifdef STATE_MACHINE_DEBUG
	if (getWantsDebugOutput())
	{
		DEBUG_LOG(("%d '%s' -- '%s' %x halt()", TheGameLogic->getFrame(), GXROW_STATEMACHINE.owner->getTemplate()->getName().str(), GXROW_STATEMACHINE.name.str(), this));
	}
#endif
}

//-----------------------------------------------------------------------------
void StateMachine::internalSetGoalObject( const Object *obj )
{
	if (obj) {
		GXROW_STATEMACHINE.goalObjectID = obj->getID();
		internalSetGoalPosition(obj->getPosition());
	}
	else {
		GXROW_STATEMACHINE.goalObjectID = INVALID_ID;
	}
}

//-----------------------------------------------------------------------------
Object *StateMachine::getGoalObject()
{
	return TheGameLogic->findObjectByID( GXROW_STATEMACHINE.goalObjectID );
}

//-----------------------------------------------------------------------------
const Object *StateMachine::getGoalObject() const
{
	return TheGameLogic->findObjectByID( GXROW_STATEMACHINE.goalObjectID );
}

//-----------------------------------------------------------------------------
void StateMachine::setGoalPosition( const Coord3D *pos )
{
	if (GXROW_STATEMACHINE.locked)
		return;

	internalSetGoalPosition( pos );
}

//-----------------------------------------------------------------------------
void StateMachine::internalSetGoalPosition( const Coord3D *pos )
{
	if (pos) {
		GXROW_STATEMACHINE.goalPosition = *pos;
		// Don't clear the goal object, or everything breaks.  Like construction of buildings.
	}
}

// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void StateMachine::crc( Xfer *xfer )
{

}

// ------------------------------------------------------------------------------------------------
/** Xfer Method
	* Version Info
	* 1: Initial version
	*/
// ------------------------------------------------------------------------------------------------
void StateMachine::xfer( Xfer *xfer )
{

	// version
	XferVersion currentVersion = 1;
	XferVersion version = currentVersion;
	xfer->xferVersion( &version, currentVersion );

	xfer->xferUnsignedInt(&GXROW_STATEMACHINE.sleepTill);
	xfer->xferUnsignedInt(&GXROW_STATEMACHINE.defaultStateID);
	StateID curStateID = getCurrentStateID();
	xfer->xferUnsignedInt(&curStateID);
	if (xfer->getXferMode() == XFER_LOAD)	{
		// We are going to jump into the current state.	We don't call onEnter or onExit, because the
		// state was already active when we saved.
		GXROW_STATEMACHINE.currentState = internalGetState( curStateID ); gxNoteCurrentState();
	}

	Bool snapshotAllStates = false;
#ifdef RTS_DEBUG
	//snapshotAllStates = true;
#endif
	xfer->xferBool(&snapshotAllStates);
	if (snapshotAllStates) {
		// count all states in the mapping (stateNoMap: with the array's own, same ascending ID order)
		Int count = 0;
		gxForEachState(GXROW_STATEMACHINE, [&](State *) { count++; });
		Int saveCount = count;
		xfer->xferInt(&saveCount);
		if (saveCount!=count) {
			DEBUG_CRASH(("State count mismatch - %d expected, %d read", count, saveCount));
			throw SC_INVALID_DATA;
		}
		gxForEachState(GXROW_STATEMACHINE, [&](State *state) {
			StateID id = state->getID();
			xfer->xferUnsignedInt(&id);
			if (id!=state->getID()) {
				DEBUG_CRASH(("State ID mismatch - %d expected, %d read", state->getID(), id));
				throw SC_INVALID_DATA;
			}
			xfer->xferSnapshot(state);
		});

	}	else {
		if( GXROW_STATEMACHINE.currentState == nullptr )
		{
			DEBUG_ASSERTCRASH(GXROW_STATEMACHINE.currentState != nullptr, ("currentState was null on xfer, trying to heal..."));
			// Hmm... too late to find out why we are getting nullptr in our state, but if we let it go, we will Throw in xferSnapshot.
			GXROW_STATEMACHINE.currentState = internalGetState(GXROW_STATEMACHINE.defaultStateID); gxNoteCurrentState();
		}
		xfer->xferSnapshot(GXROW_STATEMACHINE.currentState);
	}


	xfer->xferObjectID(&GXROW_STATEMACHINE.goalObjectID);
	xfer->xferCoord3D(&GXROW_STATEMACHINE.goalPosition);
	xfer->xferBool(&GXROW_STATEMACHINE.locked);
	xfer->xferBool(&GXROW_STATEMACHINE.defaultStateInited);
}


// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void StateMachine::loadPostProcess()
{

}

State::~State()
{
}

//-------------------------------------------------------------------------------------------------
// web port: the current state's ID and idleness kept in the row, so isIdle() checks read no state object
void StateMachine::gxNoteCurrentState()
{
	GxStateMachineRow &r = GXROW_STATEMACHINE;
	r.gxCurID = r.currentState ? r.currentState->getID() : INVALID_STATE_ID;
	r.gxCurIdle = r.currentState ? r.currentState->isIdle() : true;
}
