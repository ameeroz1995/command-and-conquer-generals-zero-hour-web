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

#pragma once

// INCLUDES ///////////////////////////////////////////////////////////////////////////////////////
#include "GameLogic/Module/UpdateModule.h"
#include "GameLogic/Weapon.h"
#include "Common/GxComponentPool.h"

//-------------------------------------------------------------------------------------------------
class FireWeaponUpdateModuleData : public UpdateModuleData
{
public:
	const WeaponTemplate* m_weaponTemplate;
  UnsignedInt m_initialDelayFrames;
	UnsignedInt m_exclusiveWeaponDelay;	///< If non-zero, any other weapon having fired this recently will keep us from doing anything

	FireWeaponUpdateModuleData();

	static void buildFieldParse(MultiIniFieldParse& p);

private:

};

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
class FireWeaponUpdate : public UpdateModule
{

	MEMORY_POOL_GLUE_WITH_USERLOOKUP_CREATE( FireWeaponUpdate, "FireWeaponUpdate" )
	MAKE_STANDARD_MODULE_MACRO_WITH_MODULE_DATA( FireWeaponUpdate, FireWeaponUpdateModuleData )

public:

	FireWeaponUpdate( Thing *thing, const ModuleData* moduleData );
	// virtual destructor prototype provided by memory pool declaration

	virtual UpdateSleepTime update();

protected:

	Bool isOkayToFire();

	// combat, kind kernel (ai's GameLogic::gxRegisterKindKernel; match rule updatePasses): the kernel
	// decides for every every-frame FireWeaponUpdate whether it fires (reads its own weapon and object,
	// writes only its row); apply fires them in object-ID order; update() then does nothing this frame
	static void gxKernel( UpdateModulePtr *mods, Int begin, Int end );
	static void gxApply( UpdateModulePtr *mods, Int count );
	Bool gxDecide( UnsignedInt now ) { return now >= D().m_initialDelayFrame && isOkayToFire(); }
	/// phase 11 groundwork: gxDecide without getStatus()'s write (the kernel's; gxApply does the write)
	Bool gxDecidePure( UnsignedInt now ) const;

	// Round 5: the per-unit state, one row per module (GxComponentPool<Row>, Common/GxComponentPool.h)
	struct alignas(64) Row	// one cache line per row: kernel chunks write disjoint lines (phase 11 groundwork)
	{
		Weapon* m_weapon;
	  UnsignedInt m_initialDelayFrame;
		UnsignedInt gxKernelFrame = 0;	///< frame the kind kernel decided for (0: never)
		Bool gxFire = FALSE;	///< the kernel's decision
	};
	GxRow<Row> m_gx;	///< this module's row in GxComponentPool<Row>; released after the destructor body
public:
	Row &D() const { return const_cast<Row &>(*m_gx); }
protected:

};
