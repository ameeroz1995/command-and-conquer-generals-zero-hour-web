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

// FILE: FireWeaponUpdate.h /////////////////////////////////////////////////////////////////////////
// Author: Graham Smallwood, August 2002
// Desc:   Update fires a weapon at its own feet as quickly as the weapon allows
///////////////////////////////////////////////////////////////////////////////////////////////////

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h"	// This must go first in EVERY cpp file in the GameEngine

#include "Common/Xfer.h"
#include "GameLogic/Object.h"
#include "GameLogic/Module/FireWeaponUpdate.h"
#include "GameLogic/WeaponStatus.h"
#include "GameLogic/GameLogic.h"
#include <cstdio>
#ifdef __EMSCRIPTEN__
extern int GLES3_Page_Switches();
#else
static int GLES3_Page_Switches() { return 0; }
#endif




//-------------------------------------------------------------------------------------------------
FireWeaponUpdateModuleData::FireWeaponUpdateModuleData()
{
	m_weaponTemplate = nullptr;
  m_initialDelayFrames = 0;
	m_exclusiveWeaponDelay = 0;
}

//-------------------------------------------------------------------------------------------------
/*static*/ void FireWeaponUpdateModuleData::buildFieldParse(MultiIniFieldParse& p)
{
  UpdateModuleData::buildFieldParse(p);

	static const FieldParse dataFieldParse[] =
	{
		{ "Weapon",								INI::parseWeaponTemplate,	      nullptr, offsetof( FireWeaponUpdateModuleData, m_weaponTemplate ) },
		{ "InitialDelay",					INI::parseDurationUnsignedInt,	nullptr, offsetof( FireWeaponUpdateModuleData, m_initialDelayFrames ) },
		{ "ExclusiveWeaponDelay",	INI::parseDurationUnsignedInt,	nullptr, offsetof( FireWeaponUpdateModuleData, m_exclusiveWeaponDelay ) },
		{ nullptr, nullptr, nullptr, 0 }
	};
  p.add(dataFieldParse);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
FireWeaponUpdate::FireWeaponUpdate( Thing *thing, const ModuleData* moduleData ) : UpdateModule( thing, moduleData )
{
	static Bool gxRegistered = FALSE;
	if (!gxRegistered)
	{
		gxRegistered = TRUE;
		GameLogic::gxRegisterKindKernel(NAMEKEY("FireWeaponUpdate"), gxKernel, gxApply);
	}
	D().m_weapon = nullptr;

	const WeaponTemplate *tmpl = getFireWeaponUpdateModuleData()->m_weaponTemplate;
	if (tmpl)
	{
		D().m_weapon = TheWeaponStore->allocateNewWeapon(tmpl, PRIMARY_WEAPON);
		D().m_weapon->loadAmmoNow( getObject() );
	}


  D().m_initialDelayFrame = TheGameLogic->getFrame() + getFireWeaponUpdateModuleData()->m_initialDelayFrames;

}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
FireWeaponUpdate::~FireWeaponUpdate()
{
	deleteInstance(D().m_weapon);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
UpdateSleepTime FireWeaponUpdate::update()
{
	const UnsignedInt now = TheGameLogic->getFrame();
	if (D().gxKernelFrame == now && now != 0)
		return UPDATE_SLEEP_NONE;	// this frame's turn was taken by the kind kernel + apply

	// If my weapon is ready, shoot it.
	if( gxDecide(now) )
	{
		D().m_weapon->forceFireWeapon( getObject(), getObject()->getPosition() );
	}
	return UPDATE_SLEEP_NONE;
}

// isOkayToFire() with the weapon's status peeked, not stored
Bool FireWeaponUpdate::gxDecidePure( UnsignedInt now ) const
{
	if( now < D().m_initialDelayFrame || D().m_weapon == nullptr )
		return FALSE;
	const Object *me = getObject();
	const FireWeaponUpdateModuleData *data = getFireWeaponUpdateModuleData();
	if( D().m_weapon->gxPeekStatus() != READY_TO_FIRE )
		return FALSE;
	if( me->testStatus(OBJECT_STATUS_UNDER_CONSTRUCTION) )
		return FALSE;
	if( data->m_exclusiveWeaponDelay > 0  &&  ( now < (me->getLastShotFiredFrame() + data->m_exclusiveWeaponDelay) ) )
		return FALSE;
	return TRUE;
}

// Kernel over modules [begin, end)
//   reads:  its row (initial delay, weapon), its weapon's row (preAttack, whenFire, ammo, status), its object's
//           status and last-shot frame; now
//   writes: its own row only (gxFire, gxKernelFrame; rows are alignas(64)); not the weapon's status (gxApply does
//           getStatus()'s write in object-ID order on the main thread)
void FireWeaponUpdate::gxKernel( UpdateModulePtr *mods, Int begin, Int end )
{
	const UnsignedInt now = TheGameLogic->getFrame();
	for (Int k = begin; k < end; ++k)
	{
		FireWeaponUpdate *m = static_cast<FireWeaponUpdate *>(mods[k]);
		m->D().gxFire = m->gxDecidePure(now);
		m->D().gxKernelFrame = now;
	}
}

void FireWeaponUpdate::gxApply( UpdateModulePtr *mods, Int count )
{
	static UnsignedInt checked = 0, mismatches = 0;
	const Bool gxVerify = (GLES3_Page_Switches() & 2097152) != 0;
	const UnsignedInt now = TheGameLogic->getFrame();
	for (Int k = 0; k < count; ++k)
	{
		FireWeaponUpdate *m = static_cast<FireWeaponUpdate *>(mods[k]);
		if (gxVerify)
		{	// the decision made now, in ID order after earlier units fired, must be the kernel's
			++checked;
			if (m->gxDecide(now) != m->D().gxFire) ++mismatches;
			if (checked % 2000 == 0)
				printf("GXVERIFY kindKernels fireWeapon: checked %u, mismatches %u\n", checked, mismatches);
		}
		else if (now >= m->D().m_initialDelayFrame && m->D().m_weapon)	// (verify's gxDecide above made it already)
			(void)m->D().m_weapon->getStatus();	// the status write gxDecide's isOkayToFire() makes (the kernel peeked)
		if (m->D().gxFire)
			m->D().m_weapon->forceFireWeapon( m->getObject(), m->getObject()->getPosition() );
	}
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
Bool FireWeaponUpdate::isOkayToFire()
{
	const Object *me = getObject();
	const FireWeaponUpdateModuleData *data = getFireWeaponUpdateModuleData();

	if( D().m_weapon == nullptr )
		return FALSE;

	// Weapon is reloading
	if( D().m_weapon->getStatus() != READY_TO_FIRE )
		return FALSE;

	if( me->testStatus(OBJECT_STATUS_UNDER_CONSTRUCTION) )
		return FALSE; // no hitting with a 0% building, cheater

	// Firing a real weapon suppresses this module
	if( data->m_exclusiveWeaponDelay > 0  &&  ( TheGameLogic->getFrame() < (me->getLastShotFiredFrame() + data->m_exclusiveWeaponDelay) ) )
		return FALSE;

	return TRUE;
}

// ------------------------------------------------------------------------------------------------
/** CRC */
// ------------------------------------------------------------------------------------------------
void FireWeaponUpdate::crc( Xfer *xfer )
{
	// extend base class
	UpdateModule::crc( xfer );

}

// ------------------------------------------------------------------------------------------------
/** Xfer method
	* Version Info:
	* 1: Initial version */
// ------------------------------------------------------------------------------------------------
void FireWeaponUpdate::xfer( Xfer *xfer )
{

	// version
	XferVersion currentVersion = 2;
	XferVersion version = currentVersion;
	xfer->xferVersion( &version, currentVersion );

	// extend base class
	UpdateModule::xfer( xfer );

	// weapon
	xfer->xferSnapshot( D().m_weapon );

  if ( version >= 2 )
    xfer->xferUnsignedInt( &D().m_initialDelayFrame );

}

// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void FireWeaponUpdate::loadPostProcess()
{

	// extend base class
	UpdateModule::loadPostProcess();

}
