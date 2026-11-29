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
//  (c) 2001-2003 Electronic Arts Inc.
//  //
//																																						//
////////////////////////////////////////////////////////////////////////////////

// FILE: Weapon.cpp
// ///////////////////////////////////////////////////////////////////////////////
// Author: Colin Day, November 2001
// Desc:   Weapon descriptions
///////////////////////////////////////////////////////////////////////////////////////////////////

// INCLUDES
// ///////////////////////////////////////////////////////////////////////////////////////
#include "PreRTS.h" // This must go first in EVERY cpp file in the GameEngine
#include "Common/GxMatchRules.h"
#include "Common/GxTime.h"
#include "GameLogic/GxMissileRows.h"	// web port: match rule missileRows
#include "GameLogic/GxEffectRows.h"	// web port: match rule effectRows
#include <unordered_map>
#ifdef __EMSCRIPTEN__
extern int GLES3_Page_Switches();
extern int GLES3_Page_Switches4();
extern int GLES3_Page_Switches5();
#else
static int GLES3_Page_Switches() { return 0; }
static int GLES3_Page_Switches5() { return 0; }
#endif
#include "Common/GxUnitStore.h"
#include <algorithm>
#include <vector>

#define DEFINE_DEATH_NAMES
#define DEFINE_WEAPONBONUSCONDITION_NAMES
#define DEFINE_WEAPONBONUSFIELD_NAMES
#define DEFINE_WEAPONCOLLIDEMASK_NAMES
#define DEFINE_WEAPONAFFECTSMASK_NAMES
#define DEFINE_WEAPONRELOAD_NAMES
#define DEFINE_WEAPONPREFIRE_NAMES

#include "Common/CRCDebug.h"
#include "Common/GameAudio.h"
#include "Common/GameState.h"
#include "Common/INI.h"
#include "Common/PerfTimer.h"
#include "Common/Player.h"
#include "Common/ThingFactory.h"
#include "Common/ThingTemplate.h"
#include "Common/Xfer.h"
#include "Common/crc.h"

#include "GameClient/Drawable.h"
#include "GameClient/FXList.h"
#include "GameClient/InGameUI.h"
#include "GameClient/ParticleSys.h"

#include "GameLogic/AIPathfind.h"
#include "GameLogic/Damage.h"
#include "GameLogic/ExperienceTracker.h"
#include "GameLogic/GameLogic.h"
#include "GameLogic/Module/AssaultTransportAIUpdate.h"
#include "GameLogic/Module/BehaviorModule.h"
#include "GameLogic/Module/BodyModule.h"
#include "GameLogic/Module/ActiveBody.h"
#include "GameLogic/Module/ContainModule.h"
#include "GameLogic/Module/LaserUpdate.h"
#include "GameLogic/Module/SpecialPowerCompletionDie.h"
#include "GameLogic/Module/UpdateModule.h"
#include "GameLogic/Object.h"
#include "GameLogic/ObjectCreationList.h"
#include "GameLogic/PartitionManager.h"
#include "GameLogic/Weapon.h"

#include "GameLogic/Module/AIUpdate.h"
#include "GameLogic/Module/AssistedTargetingUpdate.h"
#include "GameLogic/Module/PhysicsUpdate.h"
#include "GameLogic/Module/ProjectileStreamUpdate.h"
#include "GameLogic/TerrainLogic.h"
#include "Common/GxTime.h"

// phase 13 part A (combat): weapon work inside unit updates, timed by name in the moduleCost table
// (inclusive: choose holds the estimates it asks for, fire holds the projectile and damage it makes)
#define GX_WCOST(name) static int gxWk_ = -1; \
	GxCostScope gxWCost_(&GxTimeState::mod, gxCostOn() ? (gxWk_ < 0 ? (gxWk_ = (int)NAMEKEY(name)) : gxWk_) : -1)


#define RATIONALIZE_ATTACK_RANGE
#define ATTACK_RANGE_IS_2D

#ifdef ATTACK_RANGE_IS_2D
const DistanceCalculationType ATTACK_RANGE_CALC_TYPE = FROM_BOUNDINGSPHERE_2D;
#else
const DistanceCalculationType ATTACK_RANGE_CALC_TYPE = FROM_BOUNDINGSPHERE_3D;
#endif

// damage is ALWAYS 3d
const DistanceCalculationType DAMAGE_RANGE_CALC_TYPE = FROM_BOUNDINGSPHERE_3D;

//-------------------------------------------------------------------------------------------------
static void parsePerVetLevelAsciiString(INI *ini, void * /*instance*/,
                                        void *store,
                                        const void * /*userData*/) {
  AsciiString *s = (AsciiString *)store;
  VeterancyLevel v = (VeterancyLevel)INI::scanIndexList(ini->getNextToken(),
                                                        TheVeterancyNames);
  s[v] = ini->getNextAsciiString();
}

//-------------------------------------------------------------------------------------------------
static void parseAllVetLevelsAsciiString(INI *ini, void * /*instance*/,
                                         void *store,
                                         const void * /*userData*/) {
  AsciiString *s = (AsciiString *)store;
  AsciiString a = ini->getNextAsciiString();
  for (Int i = LEVEL_FIRST; i <= LEVEL_LAST; ++i)
    s[i] = a;
}

//-------------------------------------------------------------------------------------------------
static void parsePerVetLevelFXList(INI *ini, void * /*instance*/, void *store,
                                   const void * /*userData*/) {
  typedef const FXList *ConstFXListPtr;
  ConstFXListPtr *s = (ConstFXListPtr *)store;
  VeterancyLevel v = (VeterancyLevel)INI::scanIndexList(ini->getNextToken(),
                                                        TheVeterancyNames);
  const FXList *fx = nullptr;
  INI::parseFXList(ini, nullptr, &fx, nullptr);
  s[v] = fx;
}

//-------------------------------------------------------------------------------------------------
static void parseAllVetLevelsFXList(INI *ini, void * /*instance*/, void *store,
                                    const void * /*userData*/) {
  typedef const FXList *ConstFXListPtr;
  ConstFXListPtr *s = (ConstFXListPtr *)store;
  const FXList *fx = nullptr;
  INI::parseFXList(ini, nullptr, &fx, nullptr);
  for (Int i = LEVEL_FIRST; i <= LEVEL_LAST; ++i)
    s[i] = fx;
}

//-------------------------------------------------------------------------------------------------
static void parsePerVetLevelPSys(INI *ini, void * /*instance*/, void *store,
                                 const void * /*userData*/) {
  typedef const ParticleSystemTemplate *ConstParticleSystemTemplatePtr;
  ConstParticleSystemTemplatePtr *s = (ConstParticleSystemTemplatePtr *)store;
  VeterancyLevel v = (VeterancyLevel)INI::scanIndexList(ini->getNextToken(),
                                                        TheVeterancyNames);
  ConstParticleSystemTemplatePtr pst = nullptr;
  INI::parseParticleSystemTemplate(ini, nullptr, &pst, nullptr);
  s[v] = pst;
}

//-------------------------------------------------------------------------------------------------
static void parseAllVetLevelsPSys(INI *ini, void * /*instance*/, void *store,
                                  const void * /*userData*/) {
  typedef const ParticleSystemTemplate *ConstParticleSystemTemplatePtr;
  ConstParticleSystemTemplatePtr *s = (ConstParticleSystemTemplatePtr *)store;
  ConstParticleSystemTemplatePtr pst = nullptr;
  INI::parseParticleSystemTemplate(ini, nullptr, &pst, nullptr);
  for (Int i = LEVEL_FIRST; i <= LEVEL_LAST; ++i)
    s[i] = pst;
}

///////////////////////////////////////////////////////////////////////////////////////////////////
// PUBLIC DATA
// ////////////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////
WeaponStore *TheWeaponStore = nullptr; ///< the weapon store definition

///////////////////////////////////////////////////////////////////////////////////////////////////
// PRIVATE DATA
// ///////////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////
const FieldParse WeaponTemplate::TheWeaponTemplateFieldParseTable[] = {

    {"PrimaryDamage", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_primaryDamage)},
    {"PrimaryDamageRadius", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_primaryDamageRadius)},
    {"SecondaryDamage", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_secondaryDamage)},
    {"SecondaryDamageRadius", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_secondaryDamageRadius)},
    {"ShockWaveAmount", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_shockWaveAmount)},
    {"ShockWaveRadius", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_shockWaveRadius)},
    {"ShockWaveTaperOff", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_shockWaveTaperOff)},
    {"AttackRange", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_attackRange)},
    {"MinimumAttackRange", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_minimumAttackRange)},
    {"RequestAssistRange", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_requestAssistRange)},
    {"AcceptableAimDelta", INI::parseAngleReal, nullptr,
     offsetof(WeaponTemplate, m_aimDelta)},
    {"ScatterRadius", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_scatterRadius)},
    {"ScatterTargetScalar", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_scatterTargetScalar)},
    {"ScatterRadiusVsInfantry", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_infantryInaccuracyDist)},
    {"DamageType", DamageTypeFlags::parseSingleBitFromINI, nullptr,
     offsetof(WeaponTemplate, m_damageType)},
    {"DamageStatusType", ObjectStatusMaskType::parseSingleBitFromINI, nullptr,
     offsetof(WeaponTemplate, m_damageStatusType)},
    {"DeathType", INI::parseIndexList, TheDeathNames,
     offsetof(WeaponTemplate, m_deathType)},
    {"WeaponSpeed", INI::parseVelocityReal, nullptr,
     offsetof(WeaponTemplate, m_weaponSpeed)},
    {"MinWeaponSpeed", INI::parseVelocityReal, nullptr,
     offsetof(WeaponTemplate, m_minWeaponSpeed)},
    {"ScaleWeaponSpeed", INI::parseBool, nullptr,
     offsetof(WeaponTemplate, m_isScaleWeaponSpeed)},
    {"WeaponRecoil", INI::parseAngleReal, nullptr,
     offsetof(WeaponTemplate, m_weaponRecoil)},
    {"MinTargetPitch", INI::parseAngleReal, nullptr,
     offsetof(WeaponTemplate, m_minTargetPitch)},
    {"MaxTargetPitch", INI::parseAngleReal, nullptr,
     offsetof(WeaponTemplate, m_maxTargetPitch)},
    {"RadiusDamageAngle", INI::parseAngleReal, nullptr,
     offsetof(WeaponTemplate, m_radiusDamageAngle)},
    {"ProjectileObject", INI::parseAsciiString, nullptr,
     offsetof(WeaponTemplate, m_projectileName)},
    {"FireSound", INI::parseAudioEventRTS, nullptr,
     offsetof(WeaponTemplate, m_fireSound)},
    {"FireSoundLoopTime", INI::parseDurationUnsignedInt, nullptr,
     offsetof(WeaponTemplate, m_fireSoundLoopTime)},
    {"FireFX", parseAllVetLevelsFXList, nullptr,
     offsetof(WeaponTemplate, m_fireFXs)},
    {"ProjectileDetonationFX", parseAllVetLevelsFXList, nullptr,
     offsetof(WeaponTemplate, m_projectileDetonateFXs)},
    {"FireOCL", parseAllVetLevelsAsciiString, nullptr,
     offsetof(WeaponTemplate, m_fireOCLNames)},
    {"ProjectileDetonationOCL", parseAllVetLevelsAsciiString, nullptr,
     offsetof(WeaponTemplate, m_projectileDetonationOCLNames)},
    {"ProjectileExhaust", parseAllVetLevelsPSys, nullptr,
     offsetof(WeaponTemplate, m_projectileExhausts)},
    {"VeterancyFireFX", parsePerVetLevelFXList, nullptr,
     offsetof(WeaponTemplate, m_fireFXs)},
    {"VeterancyProjectileDetonationFX", parsePerVetLevelFXList, nullptr,
     offsetof(WeaponTemplate, m_projectileDetonateFXs)},
    {"VeterancyFireOCL", parsePerVetLevelAsciiString, nullptr,
     offsetof(WeaponTemplate, m_fireOCLNames)},
    {"VeterancyProjectileDetonationOCL", parsePerVetLevelAsciiString, nullptr,
     offsetof(WeaponTemplate, m_projectileDetonationOCLNames)},
    {"VeterancyProjectileExhaust", parsePerVetLevelPSys, nullptr,
     offsetof(WeaponTemplate, m_projectileExhausts)},
    {"ClipSize", INI::parseInt, nullptr, offsetof(WeaponTemplate, m_clipSize)},
    {"ContinuousFireOne", INI::parseInt, nullptr,
     offsetof(WeaponTemplate, m_continuousFireOneShotsNeeded)},
    {"ContinuousFireTwo", INI::parseInt, nullptr,
     offsetof(WeaponTemplate, m_continuousFireTwoShotsNeeded)},
    {"ContinuousFireCoast", INI::parseDurationUnsignedInt, nullptr,
     offsetof(WeaponTemplate, m_continuousFireCoastFrames)},
    {"AutoReloadWhenIdle", INI::parseDurationUnsignedInt, nullptr,
     offsetof(WeaponTemplate, m_autoReloadWhenIdleFrames)},
    {"ClipReloadTime", INI::parseDurationUnsignedInt, nullptr,
     offsetof(WeaponTemplate, m_clipReloadTime)},
    {"DelayBetweenShots", WeaponTemplate::parseShotDelay, nullptr, 0},
    {"ShotsPerBarrel", INI::parseInt, nullptr,
     offsetof(WeaponTemplate, m_shotsPerBarrel)},
    {"DamageDealtAtSelfPosition", INI::parseBool, nullptr,
     offsetof(WeaponTemplate, m_damageDealtAtSelfPosition)},
    {"RadiusDamageAffects", INI::parseBitString32, TheWeaponAffectsMaskNames,
     offsetof(WeaponTemplate, m_affectsMask)},
    {"ProjectileCollidesWith", INI::parseBitString32, TheWeaponCollideMaskNames,
     offsetof(WeaponTemplate, m_collideMask)},
    {"AntiAirborneVehicle", INI::parseBitInInt32,
     (void *)WEAPON_ANTI_AIRBORNE_VEHICLE,
     offsetof(WeaponTemplate, m_antiMask)},
    {"AntiGround", INI::parseBitInInt32, (void *)WEAPON_ANTI_GROUND,
     offsetof(WeaponTemplate, m_antiMask)},
    {"AntiProjectile", INI::parseBitInInt32, (void *)WEAPON_ANTI_PROJECTILE,
     offsetof(WeaponTemplate, m_antiMask)},
    {"AntiSmallMissile", INI::parseBitInInt32,
     (void *)WEAPON_ANTI_SMALL_MISSILE, offsetof(WeaponTemplate, m_antiMask)},
    {"AntiMine", INI::parseBitInInt32, (void *)WEAPON_ANTI_MINE,
     offsetof(WeaponTemplate, m_antiMask)},
    {"AntiParachute", INI::parseBitInInt32, (void *)WEAPON_ANTI_PARACHUTE,
     offsetof(WeaponTemplate, m_antiMask)},
    {"AntiAirborneInfantry", INI::parseBitInInt32,
     (void *)WEAPON_ANTI_AIRBORNE_INFANTRY,
     offsetof(WeaponTemplate, m_antiMask)},
    {"AntiBallisticMissile", INI::parseBitInInt32,
     (void *)WEAPON_ANTI_BALLISTIC_MISSILE,
     offsetof(WeaponTemplate, m_antiMask)},
    {"AutoReloadsClip", INI::parseIndexList, TheWeaponReloadNames,
     offsetof(WeaponTemplate, m_reloadType)},
    {"ProjectileStreamName", INI::parseAsciiString, nullptr,
     offsetof(WeaponTemplate, m_projectileStreamName)},
    {"LaserName", INI::parseAsciiString, nullptr,
     offsetof(WeaponTemplate, m_laserName)},
    {"LaserBoneName", INI::parseAsciiString, nullptr,
     offsetof(WeaponTemplate, m_laserBoneName)},
    {"WeaponBonus", WeaponTemplate::parseWeaponBonusSet, nullptr, 0},
    {"HistoricBonusTime", INI::parseDurationUnsignedInt, nullptr,
     offsetof(WeaponTemplate, m_historicBonusTime)},
    {"HistoricBonusRadius", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_historicBonusRadius)},
    {"HistoricBonusCount", INI::parseInt, nullptr,
     offsetof(WeaponTemplate, m_historicBonusCount)},
    {"HistoricBonusWeapon", INI::parseWeaponTemplate, nullptr,
     offsetof(WeaponTemplate, m_historicBonusWeapon)},
    {"LeechRangeWeapon", INI::parseBool, nullptr,
     offsetof(WeaponTemplate, m_leechRangeWeapon)},
    {"ScatterTarget", WeaponTemplate::parseScatterTarget, nullptr, 0},
    {"CapableOfFollowingWaypoints", INI::parseBool, nullptr,
     offsetof(WeaponTemplate, m_capableOfFollowingWaypoint)},
    {"ShowsAmmoPips", INI::parseBool, nullptr,
     offsetof(WeaponTemplate, m_isShowsAmmoPips)},
    {"AllowAttackGarrisonedBldgs", INI::parseBool, nullptr,
     offsetof(WeaponTemplate, m_allowAttackGarrisonedBldgs)},
    {"PlayFXWhenStealthed", INI::parseBool, nullptr,
     offsetof(WeaponTemplate, m_playFXWhenStealthed)},
    {"PreAttackDelay", INI::parseDurationUnsignedInt, nullptr,
     offsetof(WeaponTemplate, m_preAttackDelay)},
    {"PreAttackType", INI::parseIndexList, TheWeaponPrefireNames,
     offsetof(WeaponTemplate, m_prefireType)},
    {"ContinueAttackRange", INI::parseReal, nullptr,
     offsetof(WeaponTemplate, m_continueAttackRange)},
    {"SuspendFXDelay", INI::parseDurationUnsignedInt, nullptr,
     offsetof(WeaponTemplate, m_suspendFXDelay)},
    {"MissileCallsOnDie", INI::parseBool, nullptr,
     offsetof(WeaponTemplate, m_dieOnDetonate)},
    {nullptr, nullptr, nullptr, 0}

};

///////////////////////////////////////////////////////////////////////////////////////////////////
// PUBLIC FUNCTIONS
// ///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////

//-------------------------------------------------------------------------------------------------
WeaponTemplate::WeaponTemplate() : m_nextTemplate(nullptr) {

  m_name = "NoNameWeapon";
  m_nameKey = NAMEKEY_INVALID;
  m_primaryDamage = 0.0f;
  m_primaryDamageRadius = 0.0f;
  m_secondaryDamage = 0.0f;
  m_secondaryDamageRadius = 0.0f;
  m_attackRange = 0.0f;
  m_minimumAttackRange = 0.0f;
  m_requestAssistRange = 0.0f;
  m_aimDelta = 0.0f;
  m_scatterRadius = 0.0f;
  m_scatterTargetScalar = 0.0f;
  m_shockWaveAmount = 0.0f;
  m_shockWaveRadius = 0.0f;
  m_shockWaveTaperOff = 0.0f;
  m_damageType = DAMAGE_EXPLOSION;
  m_deathType = DEATH_NORMAL;
  m_weaponSpeed = 999999.0f;    // effectively instant
  m_minWeaponSpeed = 999999.0f; // effectively instant
  m_isScaleWeaponSpeed = FALSE;
  m_weaponRecoil = 0.0f; // no recoil
  m_minTargetPitch = -PI;
  m_maxTargetPitch = PI;
  m_radiusDamageAngle = PI; // PI each way, so full circle
  m_projectileName.clear(); // no projectile
  m_projectileTmpl = nullptr;
  for (Int i = LEVEL_FIRST; i <= LEVEL_LAST; ++i) {
    m_fireOCLNames[i].clear();
    m_projectileDetonationOCLNames[i].clear();
    m_projectileExhausts[i] = nullptr;
    m_fireOCLs[i] = nullptr;
    m_projectileDetonationOCLs[i] = nullptr;
    m_fireFXs[i] = nullptr;
    m_projectileDetonateFXs[i] = nullptr;
  }
  m_damageDealtAtSelfPosition = false;
  m_affectsMask = (WEAPON_AFFECTS_ALLIES | WEAPON_AFFECTS_ENEMIES |
                   WEAPON_AFFECTS_NEUTRALS);
  // most projectile weapons don't want to collide with nontargeted
  // enemies/allies or trees...
  m_collideMask = (WEAPON_COLLIDE_STRUCTURES);
  m_reloadType = AUTO_RELOAD;
  m_prefireType = PREFIRE_PER_SHOT;
  m_clipSize = 0;
  m_continuousFireOneShotsNeeded = INT_MAX;
  m_continuousFireTwoShotsNeeded = INT_MAX;
  m_continuousFireCoastFrames = 0;
  m_autoReloadWhenIdleFrames = 0;
  m_clipReloadTime = 0;
  m_minDelayBetweenShots = 0;
  m_maxDelayBetweenShots = 0;
  m_fireSoundLoopTime = 0;
  m_extraBonus = nullptr;
  m_shotsPerBarrel = 1;
  m_antiMask = WEAPON_ANTI_GROUND; // but not air or projectile.
  m_projectileStreamName.clear();
  m_laserName.clear();
  m_laserBoneName.clear();
  m_historicBonusTime = 0;
  m_historicBonusCount = 0;
  m_historicBonusRadius = 0;
  m_historicBonusWeapon = nullptr;
  m_leechRangeWeapon = FALSE;
  m_capableOfFollowingWaypoint = FALSE;
  m_isShowsAmmoPips = FALSE;
  m_allowAttackGarrisonedBldgs = FALSE;
  m_playFXWhenStealthed = FALSE;
  m_preAttackDelay = 0;
  m_continueAttackRange = 0.0f;
  m_infantryInaccuracyDist = 0.0f;
  m_damageStatusType = OBJECT_STATUS_NONE;
  m_suspendFXDelay = 0;
  m_dieOnDetonate = FALSE;

  m_historicDamageTriggerId = 0;
}

//-------------------------------------------------------------------------------------------------
WeaponTemplate::~WeaponTemplate() {
  deleteInstance(m_nextTemplate);

  // delete any extra-bonus that's present
  deleteInstance(m_extraBonus);
}

// ------------------------------------------------------------------------------------------------
void WeaponTemplate::reset() {
  m_historicDamage.clear();
  m_gxHistHead = m_gxHistCount = 0;
}

// histRing: add at the back, doubling the ring (oldest first) when full
void WeaponTemplate::gxHistPush(UnsignedInt frame, const Coord3D &loc) const {
  const UnsignedInt size = (UnsignedInt)m_gxHist.size();
  if (m_gxHistCount == size) {
    std::vector<GxHist> grown(size ? size * 2 : 32);
    for (UnsignedInt i = 0; i < m_gxHistCount; ++i)
      grown[i] = m_gxHist[(m_gxHistHead + i) & (size - 1)];
    m_gxHist.swap(grown);
    m_gxHistHead = 0;
  }
  GxHist &h = m_gxHist[(m_gxHistHead + m_gxHistCount) & (m_gxHist.size() - 1)];
  h.frame = frame;
  h.location = loc;
  ++m_gxHistCount;
}

//-------------------------------------------------------------------------------------------------
/*static*/ void WeaponTemplate::parseWeaponBonusSet(INI *ini, void *instance,
                                                    void * /*store*/,
                                                    const void * /*userData*/) {
  WeaponTemplate *self = (WeaponTemplate *)instance;

  if (!self->m_extraBonus)
    self->m_extraBonus = newInstance(WeaponBonusSet);

  self->m_extraBonus->parseWeaponBonusSet(ini);
}

//-------------------------------------------------------------------------------------------------
/*static*/ void WeaponTemplate::parseScatterTarget(INI *ini, void *instance,
                                                   void * /*store*/,
                                                   const void * /*userData*/) {
  // Accept multiple listings of Coord2D's.
  WeaponTemplate *self = (WeaponTemplate *)instance;

  Coord2D target;
  target.x = 0;
  target.y = 0;
  INI::parseCoord2D(ini, nullptr, &target, nullptr);

  self->m_scatterTargets.push_back(target);
}

//-------------------------------------------------------------------------------------------------
/*static*/ void WeaponTemplate::parseShotDelay(INI *ini, void *instance,
                                               void * /*store*/,
                                               const void * /*userData*/) {
  // This smart parser allows both a single number for traditional delay, and a
  // labeled pair of numbers for a delay range
  WeaponTemplate *self = (WeaponTemplate *)instance;
  static const char *MIN_LABEL = "Min";
  static const char *MAX_LABEL = "Max";

  const char *token = ini->getNextTokenOrNull(ini->getSepsColon());

  if (stricmp(token, MIN_LABEL) == 0) {
    // Two entry min/max
    self->m_minDelayBetweenShots =
        INI::scanInt(ini->getNextToken(ini->getSepsColon()));
    token = ini->getNextTokenOrNull(ini->getSepsColon());
    if (stricmp(token, MAX_LABEL) != 0) {
      // Messed up double entry
      self->m_maxDelayBetweenShots = self->m_minDelayBetweenShots;
    } else
      self->m_maxDelayBetweenShots =
          INI::scanInt(ini->getNextToken(ini->getSepsColon()));
  } else {
    // single entry, as in no label so the first token is just a number
    self->m_minDelayBetweenShots = INI::scanInt(token);
    self->m_maxDelayBetweenShots = self->m_minDelayBetweenShots;
  }

  // No matter what we have now, we want to convert it to frames from msec.
  // ShotDelay used to use parseDurationUnsignedInt, and we are expanding on
  // that.
  self->m_minDelayBetweenShots = ceilf(
      ConvertDurationFromMsecsToFrames((Real)self->m_minDelayBetweenShots));
  self->m_maxDelayBetweenShots = ceilf(
      ConvertDurationFromMsecsToFrames((Real)self->m_maxDelayBetweenShots));
}

//-------------------------------------------------------------------------------------------------
void WeaponTemplate::postProcessLoad() {
  if (!TheThingFactory) {
    DEBUG_CRASH(("you must call this after TheThingFactory is inited"));
    return;
  }

  if (m_projectileName.isEmpty()) {
    m_projectileTmpl = nullptr;
  } else {
    m_projectileTmpl = TheThingFactory->findTemplate(m_projectileName);
    DEBUG_ASSERTCRASH(m_projectileTmpl,
                      ("projectile %s not found!", m_projectileName.str()));
  }

  for (Int i = LEVEL_FIRST; i <= LEVEL_LAST; ++i) {
    // And the OCL if there is one
    if (m_fireOCLNames[i].isEmpty()) {
      m_fireOCLs[i] = nullptr;
    } else {
      m_fireOCLs[i] = TheObjectCreationListStore->findObjectCreationList(
          m_fireOCLNames[i].str());
      DEBUG_ASSERTCRASH(m_fireOCLs[i], ("OCL %s not found in a weapon!",
                                        m_fireOCLNames[i].str()));
    }
    m_fireOCLNames[i].clear();

    // And the other OCL if there is one
    if (m_projectileDetonationOCLNames[i].isEmpty()) {
      m_projectileDetonationOCLs[i] = nullptr;
    } else {
      m_projectileDetonationOCLs[i] =
          TheObjectCreationListStore->findObjectCreationList(
              m_projectileDetonationOCLNames[i].str());
      DEBUG_ASSERTCRASH(m_projectileDetonationOCLs[i],
                        ("OCL %s not found in a weapon!",
                         m_projectileDetonationOCLNames[i].str()));
    }
    m_projectileDetonationOCLNames[i].clear();
  }
}

//-------------------------------------------------------------------------------------------------
Real WeaponTemplate::getAttackRange(const WeaponBonus &bonus) const {
#ifdef RATIONALIZE_ATTACK_RANGE
  // Note - undersize by 1/4 of a pathfind cell, so that the goal is not
  // teetering on the edge of firing range.  jba.
  const Real UNDERSIZE = PATHFIND_CELL_SIZE_F * 0.25f;
  Real r = m_attackRange * bonus.getField(WeaponBonus::RANGE) - UNDERSIZE;
  if (r < 0.0f)
    r = 0.0f;
  return r;
#else
  // fudge this a little to account for pathfinding roundoff & such
  const Real ATTACK_RANGE_FUDGE = 1.05f;
  return m_attackRange * bonus.getField(WeaponBonus::RANGE) *
         ATTACK_RANGE_FUDGE;
#endif
}

//-------------------------------------------------------------------------------------------------
Real WeaponTemplate::getMinimumAttackRange() const {
#ifdef RATIONALIZE_ATTACK_RANGE
  // Note - undersize by 1/4 of a pathfind cell, so that the goal is not
  // teetering on the edge of firing range.  jba.
  const Real UNDERSIZE = PATHFIND_CELL_SIZE_F * 0.25f;
  Real r = m_minimumAttackRange - UNDERSIZE;
  if (r < 0.0f)
    r = 0.0f;
  return r;
#else
  return m_minimumAttackRange;
#endif
}

//-------------------------------------------------------------------------------------------------
Real WeaponTemplate::getUnmodifiedAttackRange() const { return m_attackRange; }

//-------------------------------------------------------------------------------------------------
Int WeaponTemplate::getDelayBetweenShots(const WeaponBonus &bonus) const {
  // yes, divide, not multiply; the larger the rate-of-fire bonus, the shorter
  // we want the delay time to be.
  Int delayToUse;
  if (m_minDelayBetweenShots == m_maxDelayBetweenShots)
    delayToUse =
        m_minDelayBetweenShots; // Random number thing doesn't like this case
  else
    delayToUse =
        GameLogicRandomValue(m_minDelayBetweenShots, m_maxDelayBetweenShots);

  Real bonusROF = bonus.getField(WeaponBonus::RATE_OF_FIRE);
  // CRCDEBUG_LOG(("WeaponTemplate::getDelayBetweenShots() - min:%d max:%d
  // val:%d, bonusROF=%g/%8.8X", m_minDelayBetweenShots, m_maxDelayBetweenShots,
  // delayToUse, bonusROF, AS_INT(bonusROF)));

  return REAL_TO_INT_FLOOR(delayToUse / bonusROF);
}

//-------------------------------------------------------------------------------------------------
Int WeaponTemplate::getClipReloadTime(const WeaponBonus &bonus) const {
  // yes, divide, not multiply; the larger the rate-of-fire bonus, the shorter
  // we want the reload time to be.
  return REAL_TO_INT_FLOOR(m_clipReloadTime /
                           bonus.getField(WeaponBonus::RATE_OF_FIRE));
}

//-------------------------------------------------------------------------------------------------
Int WeaponTemplate::getPreAttackDelay(const WeaponBonus &bonus) const {
  return m_preAttackDelay * bonus.getField(WeaponBonus::PRE_ATTACK);
}

//-------------------------------------------------------------------------------------------------
Real WeaponTemplate::getPrimaryDamage(const WeaponBonus &bonus) const {
  return m_primaryDamage * bonus.getField(WeaponBonus::DAMAGE);
}

//-------------------------------------------------------------------------------------------------
Real WeaponTemplate::getPrimaryDamageRadius(const WeaponBonus &bonus) const {
  return m_primaryDamageRadius * bonus.getField(WeaponBonus::RADIUS);
}

//-------------------------------------------------------------------------------------------------
Real WeaponTemplate::getSecondaryDamage(const WeaponBonus &bonus) const {
  return m_secondaryDamage * bonus.getField(WeaponBonus::DAMAGE);
}

//-------------------------------------------------------------------------------------------------
Real WeaponTemplate::getSecondaryDamageRadius(const WeaponBonus &bonus) const {
  return m_secondaryDamageRadius * bonus.getField(WeaponBonus::RADIUS);
}

//-------------------------------------------------------------------------------------------------
Bool WeaponTemplate::isContactWeapon() const {
#ifdef RATIONALIZE_ATTACK_RANGE
  // Note - undersize by 1/4 of a pathfind cell, so that the goal is not
  // teetering on the edge of firing range.  jba.
  const Real UNDERSIZE = PATHFIND_CELL_SIZE_F * 0.25f;
  return (m_attackRange - UNDERSIZE) < PATHFIND_CELL_SIZE_F;
#else
  // fudge this a little to account for pathfinding roundoff & such
  const Real ATTACK_RANGE_FUDGE = 1.05f;
  return m_attackRange * ATTACK_RANGE_FUDGE < PATHFIND_CELL_SIZE_F;
#endif
}

//-------------------------------------------------------------------------------------------------
Real WeaponTemplate::estimateWeaponTemplateDamage(
    const Object *sourceObj, const Object *victimObj, const Coord3D *victimPos,
    const WeaponBonus &bonus) const {
  if (sourceObj == nullptr || (victimObj == nullptr && victimPos == nullptr)) {
    DEBUG_CRASH(("bad args to estimate"));
    return 0.0f;
  }

  const Real damageAmount = getPrimaryDamage(bonus);
  if (victimObj == nullptr) {
    return damageAmount;
  }

  DamageType damageType = getDamageType();
  DeathType deathType = getDeathType();

  if (victimObj->isKindOf(KINDOF_SHRUBBERY)) {
    if (deathType == DEATH_BURNED) {
      // this is just a nonzero value, to ensure we can target shrubbery with
      // flame weapons, regardless...
      return 1.0f;
    } else {
      return 0.0f;
    }
  }

  // hmm.. must be shooting a firebase or such, if there is noone home to take
  // the bullet, return 0!
  if (victimObj->isKindOf(KINDOF_STRUCTURE) && damageType == DAMAGE_SNIPER) {
    if (victimObj->getContain()) {
      if (victimObj->getContain()->getContainCount() == 0)
        return 0.0f;
    }
  }

  if (damageType == DAMAGE_SURRENDER || m_allowAttackGarrisonedBldgs) {
    ContainModuleInterface *contain = victimObj->getContain();
    if (contain && contain->getContainCount() > 0 &&
        contain->isGarrisonable() &&
        !contain->isImmuneToClearBuildingAttacks()) {
      // this is just a nonzero value, to ensure we can target garrisoned things
      // with surrender weapons, regardless...
      return 1.0f;
    }
  }

  if (damageType == DAMAGE_DISARM) {
    if (victimObj->isKindOf(KINDOF_MINE) ||
        victimObj->isKindOf(KINDOF_BOOBY_TRAP) ||
        victimObj->isKindOf(KINDOF_DEMOTRAP)) {
      // this is just a nonzero value, to ensure we can target mines with disarm
      // weapons, regardless...
      return 1.0f;
    }
    return 0.0f;
  }
  if (damageType == DAMAGE_DEPLOY && !victimObj->isAirborneTarget()) {
    return 1.0f;
  }

  //@todo Kris need to examine the DAMAGE_HACK type for damage estimation
  //purposes. Likely this damage type will have threat implications that won't
  // properly be dealt with until resolved.

  DamageInfoInput damageInfo;
  damageInfo.m_damageType = damageType;
  damageInfo.m_deathType = deathType;
  damageInfo.m_sourceID = sourceObj->getID();
  damageInfo.m_amount = damageAmount;

  // Round 5 (fourth word bit 26, damageTable; same game): a per-frame table of weapon x armor
  // results, keyed by weapon template, bonus state (the bonused amount it gives) and the victim's
  // current armor template. Only for victims with an ActiveBody and damage types whose estimate is
  // plain armor (ActiveBody::estimateDamage's special cases are subdual, KILL_GARRISONED, SNIPER).
  if ((GLES3_Page_Switches4() & 67108864) && !IsSubdualDamage(damageType) &&
      damageType != DAMAGE_KILL_GARRISONED && damageType != DAMAGE_SNIPER) {
    const ActiveBody *ab = dynamic_cast<const ActiveBody *>(victimObj->getBodyModule());
    if (ab) {
      struct Key {
        const WeaponTemplate *w; const ArmorTemplate *a; UnsignedInt amount;
        bool operator==(const Key &o) const { return w == o.w && a == o.a && amount == o.amount; }
      };
      struct KeyHash {
        size_t operator()(const Key &k) const {
          return (size_t)(uintptr_t)k.w * 2654435761u ^ (size_t)(uintptr_t)k.a * 40503u ^ k.amount;
        }
      };
      static std::unordered_map<Key, Real, KeyHash> table;
      static UnsignedInt tableFrame = ~0u;
      if (tableFrame != TheGameLogic->getFrame()) {
        tableFrame = TheGameLogic->getFrame();
        table.clear();
      }
      Key k;
      k.w = this;
      k.a = ab->gxArmorTemplate();
      memcpy(&k.amount, &damageAmount, sizeof(UnsignedInt));
      std::unordered_map<Key, Real, KeyHash>::const_iterator it = table.find(k);
      if (it != table.end()) {
        gxCount(GXC_TABLE_HITS);
        return it->second;
      }
      gxCount(GXC_TABLE_MISSES);
      const Real r = victimObj->estimateDamage(damageInfo);
      table[k] = r;
      return r;
    }
  }
  return victimObj->estimateDamage(damageInfo);
}

//-------------------------------------------------------------------------------------------------
Bool WeaponTemplate::shouldProjectileCollideWith(
    const Object *projectileLauncher, const Object *projectile,
    const Object *thingWeCollidedWith,
    ObjectID intendedVictimID // could be INVALID_ID for a position-shot
) const {
  if (!projectile || !thingWeCollidedWith)
    return false;

  // if it's our intended victim, we want to collide with it, regardless of any
  // other considerations.
  if (intendedVictimID == thingWeCollidedWith->getID())
    return true;

  if (projectileLauncher != nullptr) {

    // Don't hit your own launcher, ever.
    if (projectileLauncher == thingWeCollidedWith)
      return false;

    // If our launcher is inside something, and that something is
    // 'thingWeCollidedWith' we won't collide
    const Object *launcherContainedBy = projectileLauncher->getContainedBy();
    if (launcherContainedBy == thingWeCollidedWith)
      return false;
  }

  // never bother burning already-burned things. (srj)
  if (getDamageType() == DAMAGE_FLAME ||
      getDamageType() == DAMAGE_PARTICLE_BEAM) {
    if (thingWeCollidedWith->testStatus(OBJECT_STATUS_BURNED)) {
      return false;
    }
  }

  // horrible special case for airplanes sitting on airfields: the projectile
  // might "collide" with the airfield's (invisible) collision geometry when a
  // resting plane is targeted. we don't want this. special case it:
  if (thingWeCollidedWith->isKindOf(KINDOF_FS_AIRFIELD)) {
    //
    // ok, so if we are an airfield, and our intended victim has a reserved
    // space with us, it "belongs" to us and collisions intended for it should
    // not detonate as a result of colliding with us.
    //
    // notes:
    //	-- we have already established that "thingWeCollidedWith" is not the
    //intended victim (above)
    //	-- this does NOT verify that the plane is actually parked at the
    //airfield; it might be elsewhere 			(but if it is, it's highly unlikely that
    //this sort of collision could occur)
    //
    for (BehaviorModule **i = thingWeCollidedWith->getBehaviorModules(); *i;
         ++i) {
      ParkingPlaceBehaviorInterface *pp =
          (*i)->getParkingPlaceBehaviorInterface();
      if (pp != nullptr && pp->hasReservedSpace(intendedVictimID))
        return false;
    }
  }

  // if something has a Sneaky Target offset, it is momentarily immune to being
  // hit... normally this shouldn't happen, but occasionally can by accident. so
  // avoid it. (srj)
  const AIUpdateInterface *ai = thingWeCollidedWith->getAI();
  if (ai != nullptr && ai->getSneakyTargetingOffset(nullptr)) {
    return false;
  }

  Int requiredMask = 0;

  Relationship r = projectile->getRelationship(thingWeCollidedWith);
  if (r == ALLIES)
    requiredMask = WEAPON_COLLIDE_ALLIES;
  else if (r == ENEMIES)
    requiredMask = WEAPON_COLLIDE_ENEMIES;

  if (thingWeCollidedWith->isKindOf(KINDOF_STRUCTURE)) {
    if (thingWeCollidedWith->getControllingPlayer() ==
        projectile->getControllingPlayer())
      requiredMask |= WEAPON_COLLIDE_CONTROLLED_STRUCTURES;
    else
      requiredMask |= WEAPON_COLLIDE_STRUCTURES;
  }
  if (thingWeCollidedWith->isKindOf(KINDOF_SHRUBBERY))
    requiredMask |= WEAPON_COLLIDE_SHRUBBERY;
  if (thingWeCollidedWith->isKindOf(KINDOF_PROJECTILE))
    requiredMask |= WEAPON_COLLIDE_PROJECTILE;
  if (thingWeCollidedWith->getTemplate()->getFenceWidth() > 0)
    requiredMask |= WEAPON_COLLIDE_WALLS;
  if (thingWeCollidedWith->isKindOf(KINDOF_SMALL_MISSILE))
    requiredMask |=
        WEAPON_COLLIDE_SMALL_MISSILES; // All missiles are also projectiles!
  if (thingWeCollidedWith->isKindOf(KINDOF_BALLISTIC_MISSILE))
    requiredMask |=
        WEAPON_COLLIDE_BALLISTIC_MISSILES; // All missiles are also projectiles!

  // if any in requiredMask are present in collidemask, do the collision. (srj)
  if ((getProjectileCollideMask() & requiredMask) != 0)
    return true;

  // DEBUG_LOG(("Rejecting projectile collision between %s and
  // %s!",projectile->getTemplate()->getName().str(),thingWeCollidedWith->getTemplate()->getName().str()));
  return false;
}

//-------------------------------------------------------------------------------------------------
UnsignedInt WeaponTemplate::fireWeaponTemplate(
    const Object *sourceObj, WeaponSlotType wslot, Int specificBarrelToUse,
    Object *victimObj, const Coord3D *victimPos, const WeaponBonus &bonus,
    Bool isProjectileDetonation, Bool ignoreRanges, Weapon *firingWeapon,
    ObjectID *projectileID, Bool inflictDamage) const {
  GxAllocScope gxA(GXC_ALLOC_FIRE); // tickTiming: allocations per fire (damage dealt inside included)

//-extraLogging
#if defined(RTS_DEBUG)
  AsciiString targetStr;
  if (TheGlobalData->m_extraLogging) {
    if (victimObj)
      targetStr.format("%s", victimObj->getTemplate()->getName().str());
    else if (victimPos)
      targetStr.format("%d,%d,%d", victimPos->x, victimPos->y, victimPos->z);
    else
      targetStr.format("SELF.");

    DEBUG_LOG(
        ("%d - WeaponTemplate::fireWeaponTemplate() begin - %s attacking %s",
         TheGameLogic->getFrame(), sourceObj->getTemplate()->getName().str(),
         targetStr.str()));
  }
#endif
  // end -extraLogging

  // CRCDEBUG_LOG(("WeaponTemplate::fireWeaponTemplate() from %s",
  // DescribeObject(sourceObj).str()));
  DEBUG_ASSERTCRASH(specificBarrelToUse >= 0,
                    ("specificBarrelToUse should no longer be -1"));

  if (sourceObj == nullptr || (victimObj == nullptr && victimPos == nullptr)) {
//-extraLogging
#if defined(RTS_DEBUG)
    if (TheGlobalData->m_extraLogging)
      DEBUG_LOG(("FAIL 1 (sourceObj %d == nullptr || (victimObj %d == nullptr "
                 "&& victimPos %d == nullptr)",
                 sourceObj != 0, victimObj != 0, victimPos != 0));
#endif
    // end -extraLogging

    return 0;
  }

  DEBUG_ASSERTCRASH(
      (m_primaryDamage > 0) || (victimObj == nullptr),
      ("You can't really shoot a zero damage weapon at an Object."));

  ObjectID sourceID = sourceObj->getID();
  const Coord3D *sourcePos = sourceObj->getPosition();

  Real distSqr;
  ObjectID victimID;
  TBridgeAttackInfo info;
  Coord3D victimPosStorage;
  if (victimObj) {
    DEBUG_ASSERTLOG(
        sourceObj != victimObj,
        ("*** firing weapon at self -- is this really what you want?"));
    victimPos = victimObj->getPosition();
    victimID = victimObj->getID();

    Coord3D sneakyOffset;
    const AIUpdateInterface *ai = victimObj->getAI();
    if (ai != nullptr && ai->getSneakyTargetingOffset(&sneakyOffset)) {
      victimPosStorage = *victimPos;
      victimPosStorage.x += sneakyOffset.x;
      victimPosStorage.y += sneakyOffset.y;
      victimPosStorage.z += sneakyOffset.z;

      victimPos = &victimPosStorage;
      // for a sneaky offset, we always target a position rather than an object
      victimObj = nullptr;
      victimID = INVALID_ID;
      distSqr = ThePartitionManager->getDistanceSquared(sourceObj, victimPos,
                                                        ATTACK_RANGE_CALC_TYPE);
    } else {
      if (victimObj->isKindOf(KINDOF_BRIDGE)) {
        // Bridges are kind of oddball - they have 2 target points at either
        // end.
        TheTerrainLogic->getBridgeAttackPoints(victimObj, &info);
        distSqr = ThePartitionManager->getDistanceSquared(
            sourceObj, &info.attackPoint1, ATTACK_RANGE_CALC_TYPE);
        victimPos = &info.attackPoint1;
        Real distSqr2 = ThePartitionManager->getDistanceSquared(
            sourceObj, &info.attackPoint2, ATTACK_RANGE_CALC_TYPE);
        if (distSqr > distSqr2) {
          // Try the other one.
          distSqr = distSqr2;
          victimPos = &info.attackPoint2;
        }
      } else {
        distSqr = ThePartitionManager->getDistanceSquared(
            sourceObj, victimObj, ATTACK_RANGE_CALC_TYPE);
      }
    }
  } else {
    victimID = INVALID_ID;
    distSqr = ThePartitionManager->getDistanceSquared(sourceObj, victimPos,
                                                      ATTACK_RANGE_CALC_TYPE);
  }

  //	DEBUG_LOG(("WeaponTemplate::fireWeaponTemplate: firing weapon %s
  //(source=%s, victim=%s)",
  //		m_name.str(),sourceObj->getTemplate()->getName().str(),victimObj?victimObj->getTemplate()->getName().str():"null"));

  // Only perform this check if the weapon isn't a leech range weapon (which can
  // have unlimited range!)
  if (!ignoreRanges && !isLeechRangeWeapon()) {
    Real attackRangeSqr = sqr(getAttackRange(bonus));
    if (distSqr > attackRangeSqr) {
// DEBUG_ASSERTCRASH(distSqr < 5*5 || distSqr < attackRangeSqr*1.2f, ("***
// victim is out of range (%f vs %f) of this weapon -- why did we attempt to
// fire?",sqrtf(distSqr),sqrtf(attackRangeSqr)));

//-extraLogging
#if defined(RTS_DEBUG)
      if (TheGlobalData->m_extraLogging)
        DEBUG_LOG(("FAIL 2 (distSqr %.2f > attackRangeSqr %.2f)", distSqr,
                   attackRangeSqr));
#endif
      // end -extraLogging

      return 0;
    }
  }

  if (!ignoreRanges) {
    Real minAttackRangeSqr = sqr(getMinimumAttackRange());
#ifdef RATIONALIZE_ATTACK_RANGE
    if (distSqr < minAttackRangeSqr && !isProjectileDetonation)
#else
    if (distSqr < minAttackRangeSqr - 0.5f && !isProjectileDetonation)
#endif
    {
      DEBUG_ASSERTCRASH(distSqr > minAttackRangeSqr * 0.8f,
                        ("*** victim is closer than min attack range (%f vs "
                         "%f) of this weapon -- why did we attempt to fire?",
                         sqrtf(distSqr), sqrtf(minAttackRangeSqr)));

//-extraLogging
#if defined(RTS_DEBUG)
      if (TheGlobalData->m_extraLogging)
        DEBUG_LOG(("FAIL 3 (distSqr %.2f< minAttackRangeSqr %.2f - 0.5f && "
                   "!isProjectileDetonation %d)",
                   distSqr, minAttackRangeSqr, isProjectileDetonation));
#endif
      // end -extraLogging

      return 0;
    }
  }

  // call this even if FXList is null, because this also handles stuff like Gun
  // Barrel Recoil
  if (sourceObj && sourceObj->getDrawable()) {
    Coord3D targetPos;
    if (victimObj) {
      victimObj->getGeometryInfo().getCenterPosition(*victimObj->getPosition(),
                                                     targetPos);
    } else {
      targetPos.set(victimPos);
    }
    Real reAngle = getWeaponRecoilAmount();
    Real reDir =
        reAngle != 0.0f
            ? (atan2(victimPos->y - sourcePos->y, victimPos->x - sourcePos->x))
            : 0.0f;
    VeterancyLevel v = sourceObj->getVeterancyLevel();
    const FXList *fx =
        isProjectileDetonation ? getProjectileDetonateFX(v) : getFireFX(v);

    if (TheGameLogic->getFrame() < firingWeapon->getSuspendFXFrame())
      fx = nullptr;

    Bool handled;

    // TheSuperHackers @todo: Remove hardcoded KINDOF_MINE check and apply
    // PlayFXWhenStealthed = Yes to the mine weapons instead.

    if (!sourceObj->isLogicallyVisible()     // if user watching cannot see us
        && !sourceObj->isKindOf(KINDOF_MINE) // and not a mine (which always do
                                             // the FX, even if hidden)...
        &&
        !isPlayFXWhenStealthed() // and not a weapon marked to playwhenstealthed
    ) {
      handled =
          TRUE; // then let's just pretend like we did the fx by returning true
    } else {
      GX_WCOST("WeaponDrawFX");	// moduleCost
      handled = sourceObj->getDrawable()->handleWeaponFireFX(
          wslot, specificBarrelToUse, fx, getWeaponSpeed(), reAngle, reDir,
          &targetPos, getPrimaryDamageRadius(bonus));
    }

    if (handled == false && fx != nullptr) {
      // bah. just play it at the drawable's pos.
      // DEBUG_LOG(("*** WeaponFireFX not fully handled by the client"));
      const Coord3D *where = isContactWeapon()
                                 ? &targetPos
                                 : sourceObj->getDrawable()->getPosition();
      GxAllocScope gxFx(GXC_ALLOC_FX); // tickTiming: allocations in the fire FX (client side)
      GX_WCOST("WeaponFireFX");	// moduleCost
      FXList::doFXPos(fx, where, sourceObj->getDrawable()->getTransformMatrix(),
                      getWeaponSpeed(), &targetPos,
                      getPrimaryDamageRadius(bonus));
    }
  }

  // Now do the FireOCL if there is one
  if (sourceObj) {
    VeterancyLevel v = sourceObj->getVeterancyLevel();
    const ObjectCreationList *oclToUse =
        isProjectileDetonation ? getProjectileDetonationOCL(v) : getFireOCL(v);
    if (oclToUse) {
      GxAllocScope gxSp(GXC_ALLOC_SPAWN); // tickTiming: allocations creating objects
      GX_WCOST("WeaponFireOCL");	// moduleCost
      ObjectCreationList::create(oclToUse, sourceObj, nullptr);
    }
  }

  Coord3D projectileDestination =
      *victimPos; // Need to copy this, as we have a pointer to their actual
                  // position
  Real scatterRadius = 0.0f;
  if (m_scatterRadius > 0.0f || (m_infantryInaccuracyDist > 0.0f && victimObj &&
                                 victimObj->isKindOf(KINDOF_INFANTRY))) {
    // This weapon scatters, so clear the victimObj, as we are no longer
    // shooting it directly, and find a random point within the radius to shoot
    // at as victimPos
    scatterRadius = m_scatterRadius;

    // if it's an object, aim at the center, not the ground part (srj)
    PathfindLayerEnum targetLayer = LAYER_GROUND;
    if (victimObj) {
      if (victimObj->isKindOf(KINDOF_STRUCTURE)) {
        victimObj->getGeometryInfo().getCenterPosition(
            *victimObj->getPosition(), projectileDestination);
      }
      if (m_infantryInaccuracyDist > 0.0f &&
          victimObj->isKindOf(KINDOF_INFANTRY)) {
        // If we are firing a weapon that is considered inaccurate against
        // infantry, then add it to the scatter radius!
        scatterRadius += m_infantryInaccuracyDist;
      }
      targetLayer = victimObj->getLayer();
    }

    // victimObj = nullptr; // his position is already in victimPos, if he
    // existed

    // Randomize the scatter radius (sometimes it can be more accurate than
    // others)
    scatterRadius = GameLogicRandomValueReal(0, scatterRadius);
    Real scatterAngleRadian = GameLogicRandomValueReal(0, 2 * PI);

    Coord3D firingOffset;
    firingOffset.zero();
    firingOffset.x = scatterRadius * Cos(scatterAngleRadian);
    firingOffset.y = scatterRadius * Sin(scatterAngleRadian);

    projectileDestination.x += firingOffset.x;
    projectileDestination.y += firingOffset.y;

    // What's suddenly become crucially important is to FIRE at the ground at
    // this location!!! If we aim for the center point of our target and miss,
    // the shot will go much farther than we expect!
    //  srj sez: we should actually fire at the layer the victim is on, if
    //  possible, in case it is on a bridge...
    projectileDestination.z = TheTerrainLogic->getLayerHeight(
        projectileDestination.x, projectileDestination.y, targetLayer);
  }

  if (getProjectileTemplate() == nullptr || isProjectileDetonation) {
    // see if we need to be called back at a later point to deal the damage.
    Coord3D v;
    v.x = victimPos->x - sourcePos->x;
    v.y = victimPos->y - sourcePos->y;
    v.z = victimPos->z - sourcePos->z;
    // don't round the result; we WANT a fractional-frame-delay in this case.
    Real delayInFrames = (v.length() / getWeaponSpeed());

    ObjectID damageID = getDamageDealtAtSelfPosition() ? INVALID_ID : victimID;

    if (firingWeapon->isLaser()) {
      if (scatterRadius <= getPrimaryDamageRadius(bonus) ||
          scatterRadius <= getSecondaryDamageRadius(bonus)) {
        // The laser is close enough to damage the object, so just hit it
        // directly. Some victim objects adjust the laser's position to prevent
        // it from hitting the ground.
        if (victimObj) {
          projectileDestination.set(victimObj->getPosition());
        }
        GX_WCOST("WeaponLaser");	// moduleCost
        firingWeapon->createLaser(sourceObj, victimObj, &projectileDestination);
      } else {
        // We are missing our intended target, so now we want to aim at the
        // ground at the projectile offset.
        damageID = INVALID_ID;
        GX_WCOST("WeaponLaser");	// moduleCost
        firingWeapon->createLaser(sourceObj, nullptr, &projectileDestination);
      }
      if (inflictDamage) {
        dealDamageInternal(sourceID, damageID, &projectileDestination, bonus,
                           isProjectileDetonation);
      }
      return TheGameLogic->getFrame();
    }

    const Coord3D *damagePos =
        getDamageDealtAtSelfPosition() ? sourcePos : victimPos;
    if (delayInFrames < 1.0f) {
      // go ahead and do it now
      // DEBUG_LOG(("WeaponTemplate::fireWeaponTemplate: firing weapon
      // immediately!"));
      if (inflictDamage) {
        dealDamageInternal(sourceID, damageID, damagePos, bonus,
                           isProjectileDetonation);
      }

//-extraLogging
#if defined(RTS_DEBUG)
      if (TheGlobalData->m_extraLogging)
        DEBUG_LOG(("EARLY 4 (delayed damage applied now)"));
#endif
      // end -extraLogging

      return TheGameLogic->getFrame();
    } else {
      UnsignedInt when = 0;
      if (TheWeaponStore && inflictDamage) {
        UnsignedInt delayInWholeFrames = REAL_TO_INT_CEIL(delayInFrames);
        when = TheGameLogic->getFrame() + delayInWholeFrames;
        // DEBUG_LOG(("WeaponTemplate::fireWeaponTemplate: firing weapon in %d
        // frames (= %d)!", delayInWholeFrames,when));
        TheWeaponStore->setDelayedDamage(this, damagePos, when, sourceID,
                                         damageID, bonus);
      }

//-extraLogging
#if defined(RTS_DEBUG)
      if (TheGlobalData->m_extraLogging)
        DEBUG_LOG(("EARLY 5 (delaying damage applied until frame %d)", when));
#endif
      // end -extraLogging

      return when;
    }
  } else // must be a projectile
  {
    Player *owningPlayer =
        sourceObj->getControllingPlayer(); // Need to know so missiles don't
                                           // collide with firer
    Object *projectile;
    // web port (combat, match rule missileRows): plain missiles fly as rows, no object (GxMissileRows.cpp)
    if (projectileID == nullptr && gxMissileRowsOn() && getProjectileStreamName().isEmpty()) {
      GX_WCOST("WeaponProjectileRow");	// moduleCost
      const Object *rowVictim = scatterRadius > 0.0f ? nullptr : victimObj;
      if (gxMissileRowLaunch(this, getProjectileTemplate(), sourceObj, rowVictim, &projectileDestination,
                             wslot, specificBarrelToUse, m_projectileExhausts[sourceObj->getVeterancyLevel()])) {
        if (SpecialPowerCompletionDie *die = sourceObj->findSpecialPowerCompletionDie())
          die->notifyScriptEngine();
        return 0;
      }
    }
    {
      GxAllocScope gxSp(GXC_ALLOC_SPAWN); // tickTiming
      GX_WCOST("WeaponProjectileNew");	// moduleCost
      projectile = TheThingFactory->newObject(
          getProjectileTemplate(), owningPlayer->getDefaultTeam());
    }
    projectile->setProducer(sourceObj);

    // If the player has battle plans (America Strategy Center), then apply
    // those bonuses to this object if applicable. Internally it validates
    // certain kinds of objects. When projectiles are created, weapon bonuses
    // such as damage may get applied.
    if (owningPlayer->getNumBattlePlansActive() > 0) {
      owningPlayer->applyBattlePlanBonusesForObject(projectile);
    }

    // Store the project ID in the object as the last projectile fired!
    if (projectileID)
      *projectileID = projectile->getID();

    // Notify special power tracking
    SpecialPowerCompletionDie *die = sourceObj->findSpecialPowerCompletionDie();
    if (die) {
      die->notifyScriptEngine();
      die = projectile->findSpecialPowerCompletionDie();
      if (die) {
        die->setCreator(INVALID_ID);
      }
    } else {
      die = projectile->findSpecialPowerCompletionDie();
      if (die) {
        die->setCreator(sourceObj->getID());
      }
    }

    firingWeapon->newProjectileFired(
        sourceObj, projectile, victimObj,
        victimPos); // The actual logic weapon needs to know this was created.

    ProjectileUpdateInterface *pui = nullptr;
    for (BehaviorModule **u = projectile->getBehaviorModules(); *u; ++u) {
      if ((pui = (*u)->getProjectileUpdateInterface()) != nullptr)
        break;
    }
    if (pui) {
      GX_WCOST("WeaponLaunch");	// moduleCost
      VeterancyLevel v = sourceObj->getVeterancyLevel();
      if (scatterRadius > 0.0f) {
        // With a scatter radius, don't follow the victim (overriding the
        // intent).
        pui->projectileLaunchAtObjectOrPosition(
            nullptr, &projectileDestination, sourceObj, wslot,
            specificBarrelToUse, this, m_projectileExhausts[v]);
      } else {
        pui->projectileLaunchAtObjectOrPosition(
            victimObj, &projectileDestination, sourceObj, wslot,
            specificBarrelToUse, this, m_projectileExhausts[v]);
      }
    } else {
      // DEBUG_CRASH(("Projectiles should implement
      // ProjectileUpdateInterface!"));
      //  actually, this is ok, for things like Firestorm.... (srj)
      projectile->setPosition(&projectileDestination);
    }

    // If we're launching a missile at a unit with valid countermeasures, then
    // communicate it
    if (projectile->isKindOf(KINDOF_SMALL_MISSILE) && victimObj &&
        victimObj->hasCountermeasures()) {
      const AIUpdateInterface *ai = victimObj->getAI();
      // Only allow jets not currently supersonic to launch countermeasures
      if (ai && ai->getCurLocomotorSetType() != LOCOMOTORSET_SUPERSONIC) {
        // This function will determine now whether or not the fired projectile
        // will be diverted to an available decoy flare.
        victimObj->reportMissileForCountermeasures(projectile);
      }
    }
//-extraLogging
#if defined(RTS_DEBUG)
    if (TheGlobalData->m_extraLogging)
      DEBUG_LOG(("DONE"));
#endif
    // end -extraLogging

    return 0;
  }
}

//-------------------------------------------------------------------------------------------------
#if RETAIL_COMPATIBLE_CRC || PRESERVE_RETAIL_BEHAVIOR
void WeaponTemplate::trimOldHistoricDamage() const {
  UnsignedInt expirationDate =
      TheGameLogic->getFrame() - TheGlobalData->m_historicDamageLimit;
  if (m_gxHistOn) {
    // histRing: same pops from the front
    const UnsignedInt mask = (UnsignedInt)m_gxHist.size() - 1;
    while (m_gxHistCount && m_gxHist[m_gxHistHead].frame <= expirationDate) {
      m_gxHistHead = (m_gxHistHead + 1) & mask;
      --m_gxHistCount;
    }
    return;
  }
  while (!m_historicDamage.empty()) {
    HistoricWeaponDamageInfo &h = m_historicDamage.front();
    if (h.frame <= expirationDate) {
      m_historicDamage.pop_front();
      continue;
    } else {
      // since they are in strict chronological order,
      // stop as soon as we get to a nonexpired one
      break;
    }
  }
}
#else
void WeaponTemplate::trimOldHistoricDamage() const {
  if (m_historicDamage.empty())
    return;

  const UnsignedInt currentFrame = TheGameLogic->getFrame();
  const UnsignedInt expirationFrame = currentFrame - m_historicBonusTime;

  HistoricWeaponDamageList::iterator it = m_historicDamage.begin();

  while (it != m_historicDamage.end()) {
    if (it->frame <= expirationFrame)
      it = m_historicDamage.erase(it);
    else
      break;
  }
}
#endif

//-------------------------------------------------------------------------------------------------
void WeaponTemplate::trimTriggeredHistoricDamage() const {
  HistoricWeaponDamageList::iterator it = m_historicDamage.begin();

  while (it != m_historicDamage.end()) {
    if (it->triggerId == m_historicDamageTriggerId)
      it = m_historicDamage.erase(it);
    else
      ++it;
  }
}

//-------------------------------------------------------------------------------------------------
static Bool is2DDistSquaredLessThan(const Coord3D &a, const Coord3D &b,
                                    Real distSqr) {
  Real da = sqr(a.x - b.x) + sqr(a.y - b.y);
  return da <= distSqr;
}

//-------------------------------------------------------------------------------------------------
#if RETAIL_COMPATIBLE_CRC || PRESERVE_RETAIL_BEHAVIOR
void WeaponTemplate::processHistoricDamage(const Object *source,
                                           const Coord3D *pos) const {
  //
  /** @todo We need to rewrite the historic stuff ... if you fire 5 missiles,
  and the 5th,
  // one creates a firestorm ... and then half a second later another volley of
  5 missiles
  // come in, the second wave of 5 missiles would all do a historic weapon,
  making 5 more
  // firestorms (CBD) */
  //

  if (m_historicBonusCount > 0 && m_historicBonusWeapon != this) {
    if (m_historicDamage.empty() && m_gxHistCount == 0)
      m_gxHistOn = (GLES3_Page_Switches9() & 32768) != 0; // histRing: chosen while nothing is kept
    trimOldHistoricDamage();

    Real radSqr = m_historicBonusRadius * m_historicBonusRadius;
    Int count = 0;
    UnsignedInt frameNow = TheGameLogic->getFrame();
    UnsignedInt oldestThatWillCount =
        frameNow - m_historicBonusTime; // Anything before this frame is "more
                                        // than two seconds ago" eg
    if (m_gxHistOn) {
      // histRing: the same count, clear and add on the ring
      const UnsignedInt mask = (UnsignedInt)m_gxHist.size() - 1;
      for (UnsignedInt i = 0; i < m_gxHistCount; ++i) {
        const GxHist &h = m_gxHist[(m_gxHistHead + i) & mask];
        if (h.frame >= oldestThatWillCount &&
            is2DDistSquaredLessThan(*pos, h.location, radSqr))
          ++count;
      }
      if (count >= m_historicBonusCount - 1) {
        TheWeaponStore->createAndFireTempWeapon(m_historicBonusWeapon, source,
                                                pos);
        m_gxHistHead = m_gxHistCount = 0;
      } else {
        gxHistPush(frameNow, *pos);
      }
      return;
    }
    for (HistoricWeaponDamageList::const_iterator it = m_historicDamage.begin();
         it != m_historicDamage.end(); ++it) {
      if (it->frame >= oldestThatWillCount &&
          is2DDistSquaredLessThan(*pos, it->location, radSqr)) {
        // This one is close enough in time and distance, so count it. This is
        // tracked by template since it applies across units, so don't try to
        // clear historicDamage on success in here.
        ++count;
      }
    }

    if (count >= m_historicBonusCount -
                     1) // minus 1 since we include ourselves implicitly
    {
      TheWeaponStore->createAndFireTempWeapon(m_historicBonusWeapon, source,
                                              pos);

      /** @todo E3 hack! Clear the list for now to make sure we don't have
       * multiple firestorms remove this when the branches merge back into one.
       * What is causing the multiple firestorms, who is to say ... this is a
       * plug, not a fix! */
      m_historicDamage.clear();

    } else {

      // add AFTER checking for historic stuff
      m_historicDamage.push_back(HistoricWeaponDamageInfo(frameNow, *pos));
    }
  }
}
#else
void WeaponTemplate::processHistoricDamage(const Object *source,
                                           const Coord3D *pos) const {
  if (m_historicBonusCount > 0 && m_historicBonusWeapon != this) {
    trimOldHistoricDamage();

    ++m_historicDamageTriggerId;

    const Int requiredCount =
        m_historicBonusCount -
        1; // minus 1 since we include ourselves implicitly
    if (m_historicDamage.size() >= requiredCount) {
      const Real radSqr = m_historicBonusRadius * m_historicBonusRadius;
      Int count = 0;

      for (HistoricWeaponDamageList::iterator it = m_historicDamage.begin();
           it != m_historicDamage.end(); ++it) {
        if (is2DDistSquaredLessThan(*pos, it->location, radSqr)) {
          // This one is close enough in time and distance, so count it. This is
          // tracked by template since it applies across units, so don't try to
          // clear historicDamage on success in here.
          it->triggerId = m_historicDamageTriggerId;

          if (++count == requiredCount) {
            TheWeaponStore->createAndFireTempWeapon(m_historicBonusWeapon,
                                                    source, pos);
            trimTriggeredHistoricDamage();
            return;
          }
        }
      }
    }

    // add AFTER checking for historic stuff
    m_historicDamage.push_back(
        HistoricWeaponDamageInfo(TheGameLogic->getFrame(), *pos));
  }
}
#endif

//-------------------------------------------------------------------------------------------------
// match rule damageQueue (combat, third word bit 18): weapon damage is queued during the tick and
// applied in one pass in victim-ID order (each victim's hits in the order they were dealt), after
// the update queue and the movement and weapon-status passes. Damage dealt while applying (death
// explosions) is applied in further rounds of the same pass. A victim gone by then is skipped.
// Nothing reads the damage result at the call site, so only the timing within the tick moves.
struct GxQueuedDamage { ObjectID victim; UnsignedInt seq; DamageInfoInput in; };
static std::vector<GxQueuedDamage> s_gxDamageQueue;

void gxQueueDamage(ObjectID victim, const DamageInfoInput &in)
{
  GxQueuedDamage d;
  d.victim = victim;
  d.seq = (UnsignedInt)s_gxDamageQueue.size();
  d.in = in;
  s_gxDamageQueue.push_back(d);
}

static bool gxDamageLess(const GxQueuedDamage &a, const GxQueuedDamage &b)
{
  return a.victim != b.victim ? a.victim < b.victim : a.seq < b.seq;
}

void gxApplyDamageQueue()
{
  static std::vector<GxQueuedDamage> batch; // heap churn: both buffers keep their capacity
  while (!s_gxDamageQueue.empty()) {
    batch.swap(s_gxDamageQueue);
    s_gxDamageQueue.clear();
    std::sort(batch.begin(), batch.end(), gxDamageLess);
    for (size_t i = 0; i < batch.size(); ++i) {
      Object *victim = TheGameLogic->findObjectByID(batch[i].victim);
      if (victim == nullptr)
        continue;
      DamageInfo damageInfo;
      damageInfo.in = batch[i].in;
      victim->attemptDamage(&damageInfo);
    }
    batch.clear();
  }
}

void WeaponTemplate::dealDamageInternal(ObjectID sourceID, ObjectID victimID,
                                        const Coord3D *pos,
                                        const WeaponBonus &bonus,
                                        Bool isProjectileDetonation) const {
  GxAllocScope gxA(GXC_ALLOC_DAMAGE); // tickTiming
	GX_WCOST("WeaponDamage");	// moduleCost
  if (sourceID == 0) // must have a source
    return;

  if (victimID == 0 && pos == nullptr) // must have some sort of destination
    return;

  Object *source = TheGameLogic->findObjectByID(sourceID); // might be null...

  processHistoricDamage(source, pos);

  // DEBUG_LOG(("WeaponTemplate::dealDamageInternal: dealing damage %s at frame
  // %d",m_name.str(),TheGameLogic->getFrame()));

  // if there's a specific victim, use it's pos (overriding the value passed in)
  Object *primaryVictim = victimID ? TheGameLogic->findObjectByID(victimID)
                                   : nullptr; // might be null...
  if (primaryVictim) {
    pos = primaryVictim->getPosition();
  }

  DamageType damageType = getDamageType();
  DeathType deathType = getDeathType();
  ObjectStatusTypes damageStatusType = getDamageStatusType();
  if (getProjectileTemplate() == nullptr || isProjectileDetonation) {
    SimpleObjectIterator *iter;
    Object *curVictim;
    Real curVictimDistSqr;

    Real primaryRadius = getPrimaryDamageRadius(bonus);
    Real secondaryRadius = getSecondaryDamageRadius(bonus);
    Real primaryDamage = getPrimaryDamage(bonus);
    Real secondaryDamage = getSecondaryDamage(bonus);
    Int affects = getAffectsMask();

    DEBUG_ASSERTCRASH(
        secondaryRadius >= primaryRadius || secondaryRadius == 0.0f,
        ("secondary radius should be >= primary radius (or zero)"));

    Real primaryRadiusSqr = sqr(primaryRadius);
    Real radius = max(primaryRadius, secondaryRadius);
    if (radius > 0.0f) {
      GxTimeScope gxT(GXT_SPLASH);	// tickTiming
      iter = (GLES3_Page_Switches4() & 33554432)	// fourth word bit 25, splashSimd
                 ? ThePartitionManager->gxSplashSearch(pos, radius, DAMAGE_RANGE_CALC_TYPE)
                 : nullptr;
      if (iter && (GLES3_Page_Switches() & 2097152)) {
        // verify mode: the plain walk must give the same units, distances and order
        static UnsignedInt checked = 0, bad = 0;
        SimpleObjectIterator *ref = ThePartitionManager->iterateObjectsInRange(pos, radius, DAMAGE_RANGE_CALC_TYPE);
        Real da, db;
        Object *a = iter->firstWithNumeric(&da), *b = ref->firstWithNumeric(&db);
        Bool same = true;
        for (; a && b && same; a = iter->nextWithNumeric(&da), b = ref->nextWithNumeric(&db))
          same = a == b && memcmp(&da, &db, sizeof(Real)) == 0;
        same = same && !a && !b;
        ++checked;
        if (!same) {
          ++bad;
          printf("GXVERIFY splash mismatch at frame %u\n", TheGameLogic->getFrame());
        }
        if (checked % 500 == 0)
          printf("GXVERIFY splash searches checked %u, mismatches %u\n", checked, bad);
        deleteInstance(ref);
      }
      if (!iter)
        iter = ThePartitionManager->iterateObjectsInRange(pos, radius,
                                                          DAMAGE_RANGE_CALC_TYPE);
      gxCount(GXC_SPLASHES);
      gxCount(GXC_SPLASH_VICTIMS, iter->getCount());
      curVictim = iter->firstWithNumeric(&curVictimDistSqr);
    } else {
      // DEBUG_ASSERTCRASH(primaryVictim != nullptr, ("weapons without radii
      // should always pass in specific victims"));
      //  check against victimID rather than primaryVictim, since we may have
      //  targeted a legitimate victim that got killed before the damage was
      //  dealt... (srj)
      // DEBUG_ASSERTCRASH(victimID != 0, ("weapons without radii should always
      // pass in specific victims"));
      iter = nullptr;
      curVictim = primaryVictim;
      curVictimDistSqr = 0.0f;

      if (affects & WEAPON_KILLS_SELF) {
        DamageInfo damageInfo;
        damageInfo.in.m_damageType = damageType;
        damageInfo.in.m_deathType = deathType;
        damageInfo.in.m_sourceID = sourceID;
        damageInfo.in.m_sourcePlayerMask = 0;
        damageInfo.in.m_damageStatusType = damageStatusType;
        damageInfo.in.m_amount = HUGE_DAMAGE_AMOUNT;
        source->attemptDamage(&damageInfo);
        return;
      }
    }
    MemoryPoolObjectHolder hold(iter);

    for (; curVictim != nullptr;
         curVictim = iter ? iter->nextWithNumeric(&curVictimDistSqr)
                          : nullptr) {
      Bool killSelf = false;
      if (source != nullptr) {
        // anytime something is designated as the "primary victim" (ie, the
        // direct target of the weapon), we ignore all the "affects" flags.
        if (curVictim != primaryVictim) {

          if ((affects & WEAPON_KILLS_SELF) && source == curVictim) {
            killSelf = true;
          } else {

            // should object ever be allowed to damage themselves? methinks
            // not... exception: a few weapons allow this (eg, for suicide
            // bombers).
            if ((affects & WEAPON_AFFECTS_SELF) == 0) {
              // Remember that source is a missile for some units, and they
              // don't want to injure them'selves' either
              if (source == curVictim ||
                  source->getProducerID() == curVictim->getID()) {
                // DEBUG_LOG(("skipping damage done to SELF..."));
                continue;
              }
            }

            if (affects & WEAPON_DOESNT_AFFECT_SIMILAR) {
              // This means we probably are affecting allies, but don't want to
              // kill nearby members that are the same type as us. A good
              // example are a group of terrorists blowing themselves up. We
              // don't want to cause a domino effect that kills all of them.
              if (source->getTemplate()->isEquivalentTo(
                      curVictim->getTemplate()) &&
                  source->getRelationship(curVictim) == ALLIES) {
                continue;
              }
            }

            if ((affects & WEAPON_DOESNT_AFFECT_AIRBORNE) != 0 &&
                curVictim->isSignificantlyAboveTerrain()) {
              continue;
            }

            /*
                    The idea here is: if its our ally(/enemies), AND it's not
               the direct target, AND the weapon doesn't do radius-damage to
               allies(/enemies)... skip it.
            */
            Relationship r = curVictim->getRelationship(source);
            Int requiredMask;
            if (r == ALLIES)
              requiredMask = WEAPON_AFFECTS_ALLIES;
            else if (r == ENEMIES)
              requiredMask = WEAPON_AFFECTS_ENEMIES;
            else /* r == NEUTRAL */
              requiredMask = WEAPON_AFFECTS_NEUTRALS;

            if (!(affects & requiredMask)) {
              // Skip if we aren't affected by this weapon.
              continue;
            }
          }
        }
      }

      DamageInfo damageInfo;
      damageInfo.in.m_damageType = damageType;
      damageInfo.in.m_deathType = deathType;
      damageInfo.in.m_sourceID = sourceID;
      damageInfo.in.m_sourcePlayerMask = 0;
      damageInfo.in.m_damageStatusType = damageStatusType;

      Coord3D damageDirection;
      damageDirection.zero();
      if (curVictim && source) {
        damageDirection.set(curVictim->getPosition());
        damageDirection.sub(source->getPosition());
      }

      Real allowedAngle = getRadiusDamageAngle();
      if (allowedAngle < PI) {
        if (curVictim == nullptr || source == nullptr)
          continue; // We are directional damage, but can't figure out our
                    // direction.  Just bail.

        // People can only be hit in a cone oriented as the firer is oriented
        Vector3 sourceVector = source->getTransformMatrix()->Get_X_Vector();
        Vector3 damageVector(damageDirection.x, damageDirection.y,
                             damageDirection.z);
        sourceVector.Normalize();
        damageVector.Normalize();

        // These are now normalized, so the dot productis actually the Cos of
        // the angle they form A smaller Cos would mean a more obtuse angle
        if (Vector3::Dot_Product(sourceVector, damageVector) <
            Cos(allowedAngle))
          continue; // Too far to the side, can't hurt them.
      }

      // Grab the vector between the source object causing the damage and the
      // victim in order that we can simulate a shockwave pushing objects around
      damageInfo.in.m_shockWaveAmount = m_shockWaveAmount;
      if (damageInfo.in.m_shockWaveAmount > 0.0f) {
        // Calculate the vector of the shockwave
        Coord3D shockWaveVector = damageDirection;

        // Guard against zero vector. Make vector straight up if that is the
        // case
        if (fabs(shockWaveVector.x) < WWMATH_EPSILON &&
            fabs(shockWaveVector.y) < WWMATH_EPSILON &&
            fabs(shockWaveVector.z) < WWMATH_EPSILON) {
          shockWaveVector.z = 1.0f;
        }

        // Populate the damage information with the shockwave information
        damageInfo.in.m_shockWaveVector = shockWaveVector;
        damageInfo.in.m_shockWaveRadius = m_shockWaveRadius;
        damageInfo.in.m_shockWaveTaperOff = m_shockWaveTaperOff;
      }

      if (source && source->getControllingPlayer()) {
        damageInfo.in.m_sourcePlayerMask =
            source->getControllingPlayer()->getPlayerMask();
      }
      // note, don't bother with damage multipliers here...
      // that's handled internally by the attemptDamage() method.
      damageInfo.in.m_amount = (curVictimDistSqr <= primaryRadiusSqr)
                                   ? primaryDamage
                                   : secondaryDamage;

      if (killSelf) {
        // Deal enough damage to kill yourself. I thought about getting the
        // current health and applying enough unresistable damage to die...
        // however it's possible that we have different types of deaths based on
        // damage type and/or the possibility to resist certain damage types and
        // surviving -- so instead, I'm blindly inflicting a very high value of
        // the intended damage type.
        damageInfo.in.m_amount = HUGE_DAMAGE_AMOUNT;
        // BodyModuleInterface* body = curVictim->getBodyModule();
        // if( body )
        //{
        //	Real curVictimHealth = curVictim->getBodyModule()->getHealth();
        //	damageInfo.in.m_amount = __max( damageInfo.in.m_amount,
        //curVictimHealth );
        // }
      }

      // if the damage-dealer is a projectile, designate the damage as done by
      // its launcher, not the projectile. this is much more useful for the
      // AI...
      if (source && source->isKindOf(KINDOF_PROJECTILE)) {
        for (BehaviorModule **u = source->getBehaviorModules(); *u; ++u) {
          ProjectileUpdateInterface *pui = (*u)->getProjectileUpdateInterface();
          if (pui != nullptr) {
            damageInfo.in.m_sourceID = pui->projectileGetLauncherID();
            break;
          }
        }
      }

      if (gxMatchRule(GXRULE_DAMAGE_QUEUE))
        gxQueueDamage(curVictim->getID(), damageInfo.in);	// applied by gxApplyDamageQueue
      else
        curVictim->attemptDamage(&damageInfo);
      // DEBUG_ASSERTLOG(damageInfo.out.m_noEffect,
      // ("WeaponTemplate::dealDamageInternal: dealt to %s %08lx: attempted %f,
      // actual %f (%f)", 	curVictim->getTemplate()->getName().str(),curVictim,
      //	damageInfo.in.m_amount, damageInfo.out.m_actualDamageDealt,
      //damageInfo.out.m_actualDamageClipped));
    }
    // web port (combat, match rule missileRows): splash reaches missile rows too, with the same filters
    if (radius > 0.0f && gxMissileRowsOn())
      gxMissileRowsSplash(this, source, pos, radius, primaryRadiusSqr, primaryDamage, secondaryDamage,
                          affects, damageType, deathType, sourceID);
    // web port (combat, match rule effectRows): and field rows
    if (radius > 0.0f && gxEffectRowsOn())
      gxEffectRowsSplash(this, source, pos, radius, primaryRadiusSqr, primaryDamage, secondaryDamage,
                         affects, damageType, deathType, sourceID);
  } else {
    DEBUG_CRASH(
        ("projectile weapons should never get dealDamage called directly"));
  }
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
WeaponStore::WeaponStore() {}

//-------------------------------------------------------------------------------------------------
WeaponStore::~WeaponStore() {
  deleteAllDelayedDamage();

  for (size_t i = 0; i < m_weaponTemplateVector.size(); i++) {
    WeaponTemplate *wt = m_weaponTemplateVector[i];
    deleteInstance(wt);
  }
  m_weaponTemplateVector.clear();
  m_weaponTemplateHashMap.clear();
}

//-------------------------------------------------------------------------------------------------
void WeaponStore::handleProjectileDetonation(
    const WeaponTemplate *wt, const Object *source, const Coord3D *pos,
    WeaponBonusConditionFlags extraBonusFlags, Bool inflictDamage) {
  Weapon *w = allocateNewWeapon(wt, PRIMARY_WEAPON);
  w->loadAmmoNow(source);
  w->fireProjectileDetonationWeapon(source, pos, extraBonusFlags,
                                    inflictDamage);
  deleteInstance(w);
}

//-------------------------------------------------------------------------------------------------
void WeaponStore::createAndFireTempWeapon(const WeaponTemplate *wt,
                                          const Object *source,
                                          const Coord3D *pos) {
  if (wt == nullptr)
    return;
  Weapon *w = allocateNewWeapon(wt, PRIMARY_WEAPON);
  w->loadAmmoNow(source);
  w->fireWeapon(source, pos);
  deleteInstance(w);
}

//-------------------------------------------------------------------------------------------------
void WeaponStore::createAndFireTempWeapon(const WeaponTemplate *wt,
                                          const Object *source,
                                          Object *target) {
  // CRCDEBUG_LOG(("WeaponStore::createAndFireTempWeapon() for %s",
  // DescribeObject(source)));
  if (wt == nullptr)
    return;
  Weapon *w = allocateNewWeapon(wt, PRIMARY_WEAPON);
  w->loadAmmoNow(source);
  w->fireWeapon(source, target);
  deleteInstance(w);
}

//-------------------------------------------------------------------------------------------------
const WeaponTemplate *
WeaponStore::findWeaponTemplate(const AsciiString &name) const {
  if (name.compareNoCase("None") == 0)
    return nullptr;
  const WeaponTemplate *wt =
      findWeaponTemplatePrivate(TheNameKeyGenerator->nameToKey(name));
  DEBUG_ASSERTCRASH(wt != nullptr, ("Weapon %s not found!", name.str()));
  return wt;
}

//-------------------------------------------------------------------------------------------------
const WeaponTemplate *WeaponStore::findWeaponTemplate(const char *name) const {
  if (stricmp(name, "None") == 0)
    return nullptr;
  const WeaponTemplate *wt =
      findWeaponTemplatePrivate(TheNameKeyGenerator->nameToKey(name));
  DEBUG_ASSERTCRASH(wt != nullptr, ("Weapon %s not found!", name));
  return wt;
}

//-------------------------------------------------------------------------------------------------
WeaponTemplate *WeaponStore::findWeaponTemplatePrivate(NameKeyType key) const {
  // search weapon list for name
  WeaponTemplateMap::const_iterator it = m_weaponTemplateHashMap.find(key);
  if (it != m_weaponTemplateHashMap.end())
    return it->second;

  return nullptr;
}

//-------------------------------------------------------------------------------------------------
WeaponTemplate *WeaponStore::newWeaponTemplate(AsciiString name) {

  // sanity
  if (name.isEmpty())
    return nullptr;

  // allocate a new weapon
  WeaponTemplate *wt = newInstance(WeaponTemplate);
  wt->m_name = name;
  wt->m_nameKey = TheNameKeyGenerator->nameToKey(name);
  m_weaponTemplateVector.push_back(wt);
  m_weaponTemplateHashMap[wt->m_nameKey] = wt;

  return wt;
}

//-------------------------------------------------------------------------------------------------
WeaponTemplate *WeaponStore::newOverride(WeaponTemplate *weaponTemplate) {
  if (!weaponTemplate)
    return nullptr;

  // allocate a new weapon
  WeaponTemplate *wt = newInstance(WeaponTemplate);
  (*wt) = (*weaponTemplate);
  (wt)->friend_setNextTemplate(weaponTemplate);

  return wt;
}

//-------------------------------------------------------------------------------------------------
void WeaponStore::update() {
  gxWheelUpdate(); // ddiWheel (keeps its frame count even when empty)
  for (std::list<WeaponDelayedDamageInfo>::iterator ddi = m_weaponDDI.begin();
       ddi != m_weaponDDI.end();) {
    UnsignedInt curFrame = TheGameLogic->getFrame();
    if (curFrame >= ddi->m_delayDamageFrame) {
      // we never do projectile-detonation-damage via this code path.
      const Bool isProjectileDetonation = false;
      ddi->m_delayedWeapon->dealDamageInternal(
          ddi->m_delaySourceID, ddi->m_delayIntendedVictimID,
          &ddi->m_delayDamagePos, ddi->m_bonus, isProjectileDetonation);
      ddi = m_weaponDDI.erase(ddi);
    } else {
      ++ddi;
    }
  }
}

//-------------------------------------------------------------------------------------------------
void WeaponStore::deleteAllDelayedDamage() {
  m_weaponDDI.clear();
  for (Int i = 0; i < GX_DDI_WHEEL; ++i)
    m_gxWheel[i].clear();
  m_gxOverflow.clear();
  m_gxDue.clear();
  m_gxCount = 0;
  m_gxKnown = false;
}

//-------------------------------------------------------------------------------------------------
// switch ddiWheel (ninth word bit 14, exact): see Weapon.h. Buckets cover the frames m_gxLast+1 ..
// m_gxLast+64, one frame per bucket; later frames wait in the overflow vector. An entry due at or before a
// frame already dealt goes to the next frame dealt, and one added while a frame is being dealt with that
// frame or earlier is dealt in the same walk (at its end), as the list walk saw it.
void WeaponStore::gxWheelPush(const WeaponDelayedDamageInfo &wi) {
  GxDDI e;
  e.d = wi;
  e.seq = m_gxSeq++;
  ++m_gxCount;
  if (m_gxInUpdate && wi.m_delayDamageFrame <= m_gxDueFrame) {
    m_gxDue.push_back(e);
    return;
  }
  if (!m_gxKnown) {
    m_gxOverflow.push_back(e);
    return;
  }
  UnsignedInt key = wi.m_delayDamageFrame;
  if (key <= m_gxLast)
    key = m_gxLast + 1;
  if (key - (m_gxLast + 1) < (UnsignedInt)GX_DDI_WHEEL)
    m_gxWheel[key & (GX_DDI_WHEEL - 1)].push_back(e);
  else
    m_gxOverflow.push_back(e);
}

void WeaponStore::gxWheelUpdate() {
  const UnsignedInt cur = TheGameLogic->getFrame();
  if (m_gxCount == 0) {
    m_gxKnown = true;
    m_gxLast = cur;
    return;
  }
  m_gxDue.clear();
  if (!m_gxKnown || cur < m_gxLast || cur - m_gxLast >= (UnsignedInt)GX_DDI_WHEEL) {
    // frames skipped or unknown: everything goes through the overflow test below
    for (Int i = 0; i < GX_DDI_WHEEL; ++i) {
      m_gxOverflow.insert(m_gxOverflow.end(), m_gxWheel[i].begin(), m_gxWheel[i].end());
      m_gxWheel[i].clear();
    }
  } else {
    for (UnsignedInt f = m_gxLast + 1; f <= cur; ++f) {
      std::vector<GxDDI> &b = m_gxWheel[f & (GX_DDI_WHEEL - 1)];
      if (b.empty())
        continue;
      m_gxDue.insert(m_gxDue.end(), b.begin(), b.end());
      b.clear();
    }
  }
  m_gxKnown = true;
  m_gxLast = cur;
  if (!m_gxOverflow.empty()) {
    size_t keep = 0;
    for (size_t i = 0; i < m_gxOverflow.size(); ++i) {
      const GxDDI &e = m_gxOverflow[i];
      const UnsignedInt when = e.d.m_delayDamageFrame;
      if (when <= cur) {
        m_gxDue.push_back(e);
      } else if (when - (cur + 1) < (UnsignedInt)GX_DDI_WHEEL) {
        m_gxWheel[when & (GX_DDI_WHEEL - 1)].push_back(e);	// out of seq order there: sorted when due
      } else {
        m_gxOverflow[keep++] = e;
      }
    }
    m_gxOverflow.resize(keep);
  }
  if (m_gxDue.empty())
    return;
  if (m_gxDue.size() > 1) {
    // in push order unless several buckets were due or entries came from the overflow
    Bool inOrder = true;
    for (size_t i = 1; i < m_gxDue.size(); ++i)
      if (m_gxDue[i].seq < m_gxDue[i - 1].seq) { inOrder = false; break; }
    if (!inOrder)
      std::sort(m_gxDue.begin(), m_gxDue.end(), [](const GxDDI &a, const GxDDI &b) { return a.seq < b.seq; });
  }
  m_gxInUpdate = true;
  m_gxDueFrame = cur;
  for (size_t i = 0; i < m_gxDue.size(); ++i) {
    const WeaponDelayedDamageInfo d = m_gxDue[i].d; // a copy: dealing may add to m_gxDue
    --m_gxCount;
    // we never do projectile-detonation-damage via this code path.
    d.m_delayedWeapon->dealDamageInternal(d.m_delaySourceID, d.m_delayIntendedVictimID,
                                          &d.m_delayDamagePos, d.m_bonus, false);
  }
  m_gxInUpdate = false;
  m_gxDue.clear();
}

// ------------------------------------------------------------------------------------------------
void WeaponStore::resetWeaponTemplates() {

  for (size_t i = 0; i < m_weaponTemplateVector.size(); i++) {
    WeaponTemplate *wt = m_weaponTemplateVector[i];
    wt->reset();
  }
}

//-------------------------------------------------------------------------------------------------
void WeaponStore::reset() {
  // clean up any overrides.
  for (size_t i = 0; i < m_weaponTemplateVector.size(); ++i) {
    WeaponTemplate *wt = m_weaponTemplateVector[i];
    if (wt->isOverride()) {
      WeaponTemplate *overrideData = wt;
      wt = wt->friend_clearNextTemplate();
      deleteInstance(overrideData);
    }
  }

  deleteAllDelayedDamage();
  resetWeaponTemplates();
}

//-------------------------------------------------------------------------------------------------
void WeaponStore::setDelayedDamage(const WeaponTemplate *weapon,
                                   const Coord3D *pos, UnsignedInt whichFrame,
                                   ObjectID sourceID, ObjectID victimID,
                                   const WeaponBonus &bonus) {
  WeaponDelayedDamageInfo wi;
  wi.m_delayedWeapon = weapon;
  wi.m_delayDamagePos = *pos;
  wi.m_delayDamageFrame = whichFrame;
  wi.m_delaySourceID = sourceID;
  wi.m_delayIntendedVictimID = victimID;
  wi.m_bonus = bonus;
  if (m_weaponDDI.empty() && m_gxCount == 0)
    m_gxWheelOn = (GLES3_Page_Switches9() & 16384) != 0; // ddiWheel: chosen only while nothing is pending
  if (m_gxWheelOn) {
    gxWheelPush(wi);
    return;
  }
  m_weaponDDI.push_back(wi);
}

//-------------------------------------------------------------------------------------------------
void WeaponStore::postProcessLoad() {
  if (!TheThingFactory) {
    DEBUG_CRASH(("you must call this after TheThingFactory is inited"));
    return;
  }

  for (size_t i = 0; i < m_weaponTemplateVector.size(); i++) {
    WeaponTemplate *wt = m_weaponTemplateVector[i];
    if (wt)
      wt->postProcessLoad();
  }
}

//-------------------------------------------------------------------------------------------------
/*static*/ void WeaponStore::parseWeaponTemplateDefinition(INI *ini) {
  AsciiString name;

  // read the weapon name
  const char *c = ini->getNextToken();
  name.set(c);

  // find existing item if present
  WeaponTemplate *weapon = TheWeaponStore->findWeaponTemplatePrivate(
      TheNameKeyGenerator->nameToKey(name));
  if (weapon) {
    if (ini->getLoadType() == INI_LOAD_CREATE_OVERRIDES)
      weapon = TheWeaponStore->newOverride(weapon);
    else {
      DEBUG_CRASH(
          ("Weapon '%s' already exists, but OVERRIDE not specified", c));
      return;
    }

  } else {
    // no item is present, create a new one
    weapon = TheWeaponStore->newWeaponTemplate(name);
  }

  // parse the ini weapon definition
  ini->initFromINI(weapon, weapon->getFieldParse());

  if (weapon->m_projectileName.isNone())
    weapon->m_projectileName.clear();

#if defined(RTS_DEBUG)
  if (!weapon->getFireSound().getEventName().isEmpty() &&
      weapon->getFireSound().getEventName().compareNoCase("NoSound") != 0) {
    DEBUG_ASSERTCRASH(TheAudio->isValidAudioEvent(&weapon->getFireSound()),
                      ("Invalid FireSound %s in Weapon '%s'.",
                       weapon->getFireSound().getEventName().str(),
                       weapon->getName().str()));
  }
#endif
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
Weapon::Weapon(const WeaponTemplate *tmpl, WeaponSlotType wslot) : m_row(TheGxWeapons.alloc()) {
  // Weapons start empty; you must reload before use.
  // (however, there is no delay for reloading the first time.)
  TheGxWeapons.tmpl[m_row] = tmpl;
  TheGxWeapons.wslot[m_row] = wslot;
  TheGxWeapons.status[m_row] = OUT_OF_AMMO;
  TheGxWeapons.ammo[m_row] = 0;
  TheGxWeapons.whenFire[m_row] = 0;
  TheGxWeapons.preAttack[m_row] = 0;
  TheGxWeapons.lastReload[m_row] = 0;
  TheGxWeapons.projStream[m_row] = INVALID_ID;
  TheGxWeapons.leech[m_row] = false;
  TheGxWeapons.pitchLimited[m_row] = (TheGxWeapons.tmpl[m_row]->getMinTargetPitch() > -PI ||
                    TheGxWeapons.tmpl[m_row]->getMaxTargetPitch() < PI);
  TheGxWeapons.maxShot[m_row] = NO_MAX_SHOTS_LIMIT;
  TheGxWeapons.curBarrel[m_row] = 0;
  TheGxWeapons.numShots[m_row] = TheGxWeapons.tmpl[m_row]->getShotsPerBarrel();
  TheGxWeapons.lastFire[m_row] = 0;
  TheGxWeapons.suspendFX[m_row] = TheGameLogic->getFrame() + TheGxWeapons.tmpl[m_row]->getSuspendFXDelay();
}

//-------------------------------------------------------------------------------------------------
Weapon::Weapon(const Weapon &that) : m_row(TheGxWeapons.alloc()) {
  // Weapons lose all ammo when copied.
  TheGxWeapons.tmpl[m_row] = TheGxWeapons.tmpl[that.m_row];
  TheGxWeapons.wslot[m_row] = TheGxWeapons.wslot[that.m_row];
  TheGxWeapons.status[m_row] = OUT_OF_AMMO;
  TheGxWeapons.ammo[m_row] = 0;
  TheGxWeapons.preAttack[m_row] = 0;
  TheGxWeapons.lastReload[m_row] = 0;
  TheGxWeapons.whenFire[m_row] = 0;
  TheGxWeapons.projStream[m_row] = INVALID_ID;
  TheGxWeapons.leech[m_row] = false;
  TheGxWeapons.pitchLimited[m_row] = (TheGxWeapons.tmpl[m_row]->getMinTargetPitch() > -PI ||
                          TheGxWeapons.tmpl[m_row]->getMaxTargetPitch() < PI);
  TheGxWeapons.maxShot[m_row] = NO_MAX_SHOTS_LIMIT;
  TheGxWeapons.curBarrel[m_row] = 0;
  TheGxWeapons.numShots[m_row] = TheGxWeapons.tmpl[m_row]->getShotsPerBarrel();
  TheGxWeapons.lastFire[m_row] = 0;
  TheGxWeapons.suspendFX[m_row] = that.getSuspendFXFrame();
}

//-------------------------------------------------------------------------------------------------
// weaponSkip (combat): every change to this weapon's reload, ammo, status, pre-attack or last shot
// zeroes its unit's weaponReady in the store, so the weapon-status pass looks at that unit this frame.
void Weapon::gxTouch() const {
  if (TheGxWeapons.owner[m_row] != INVALID_ID)
    TheGxUnitStore.weaponTouch((int)TheGxWeapons.owner[m_row]);
}

Weapon &Weapon::operator=(const Weapon &that) {
  if (this != &that) {
    // Weapons lose all ammo when copied.
    TheGxWeapons.tmpl[m_row] = TheGxWeapons.tmpl[that.m_row];
    TheGxWeapons.wslot[m_row] = TheGxWeapons.wslot[that.m_row];
    TheGxWeapons.status[m_row] = OUT_OF_AMMO;
    TheGxWeapons.ammo[m_row] = 0;
    TheGxWeapons.preAttack[m_row] = 0;
    TheGxWeapons.lastReload[m_row] = 0;
    TheGxWeapons.whenFire[m_row] = 0;
    gxTouch();
    TheGxWeapons.leech[m_row] = false;
    TheGxWeapons.pitchLimited[m_row] = (TheGxWeapons.tmpl[m_row]->getMinTargetPitch() > -PI ||
                            TheGxWeapons.tmpl[m_row]->getMaxTargetPitch() < PI);
    TheGxWeapons.maxShot[m_row] = NO_MAX_SHOTS_LIMIT;
    TheGxWeapons.curBarrel[m_row] = 0;
    TheGxWeapons.lastFire[m_row] = 0;
    TheGxWeapons.suspendFX[m_row] = that.getSuspendFXFrame();
    TheGxWeapons.numShots[m_row] = TheGxWeapons.tmpl[m_row]->getShotsPerBarrel();
    TheGxWeapons.projStream[m_row] = INVALID_ID;
  }
  return *this;
}

//-------------------------------------------------------------------------------------------------
Weapon::~Weapon() { TheGxWeapons.release(m_row); }


//-------------------------------------------------------------------------------------------------
// Round 5, weapon reload system (fourth switch word bit 24; rides on match rule updatePasses,
// because a weapon's saved status is part of the CRC). At the start of the tick every weapon whose
// reload or between-shots wait is over takes the status getStatus() would give it when next read.
//
// Kernel over weapon rows [b, e)
//   reads:  live, preAttack, whenFire, ammo, status, owner (rows b..e-1); now
//   writes: status of rows b..e-1 only (64-byte aligned column, chunks of GX_COMBAT_CHUNK rows: no shared line);
//           appends to out (its chunk's own list) the owners whose weapon changed
//   no allocation beyond out's kept capacity, no events, RNG, globals or other rows.
static void gxWeaponReloadKernel(GxWeaponRows &w, Int b, Int e, UnsignedInt now, std::vector<ObjectID> &out) {
  for (Int r = b; r < e; ++r) {
    if (!w.live[r] || now < w.preAttack[r] || now < w.whenFire[r])
      continue;
    const WeaponStatus st = w.ammo[r] > 0 ? READY_TO_FIRE : OUT_OF_AMMO;
    if (w.status[r] != st) {
      w.status[r] = st;
      if (w.owner[r] != INVALID_ID)
        out.push_back(w.owner[r]);
    }
  }
}

// Fork / join over the weapon rows (gxCombatChunks: serial until the job system lands), then the apply on the
// main thread in chunk order = row order: the units whose weapons changed go back into the weapon-status pass.
void gxWeaponReloadSystem() {
  if (!(GLES3_Page_Switches4() & 16777216) || !gxMatchRule(131072))
    return;
  static std::vector<GxCombatOut<ObjectID> > outs;
  const Int rows = (Int)TheGxWeapons.live.size();
  GxTimeScope gxT(GXT_RELOAD);	// tickTiming
  const UnsignedInt now = TheGameLogic->getFrame();
  const Int chunks = gxCombatChunks<ObjectID>(rows, outs, [now](int b, int e, int c) {
    gxWeaponReloadKernel(TheGxWeapons, b, e, now, outs[c].v);
  });
  Int n = 0;
  for (Int c = 0; c < chunks; ++c) {
    const std::vector<ObjectID> &o = outs[c].v;
    for (size_t i = 0; i < o.size(); ++i)
      TheGxUnitStore.weaponTouch((int)o[i]);
    n += (Int)o.size();
  }
  gxCount(GXC_RELOAD_ROWS, rows);
  gxCount(GXC_RELOAD_CHANGED, n);
}
//-------------------------------------------------------------------------------------------------
GxWeaponRows TheGxWeapons;

Int GxWeaponRows::alloc() {
  Int r;
  if (!freeRows.empty()) {
    r = freeRows.back();
    freeRows.pop_back();
  } else {
    r = (Int)tmpl.size();
    const size_t n = r + 1;
    tmpl.resize(n); wslot.resize(n); status.resize(n); ammo.resize(n); whenFire.resize(n);
    preAttack.resize(n); lastReload.resize(n); lastFire.resize(n); suspendFX.resize(n);
    projStream.resize(n); owner.resize(n); maxShot.resize(n); curBarrel.resize(n);
    numShots.resize(n); scatter.resize(n); pitchLimited.resize(n); leech.resize(n); live.resize(n);
  }
  owner[r] = INVALID_ID;
  scatter[r].clear();
  live[r] = 1;
  return r;
}

void GxWeaponRows::release(Int r) {
  live[r] = 0;
  owner[r] = INVALID_ID;
  scatter[r].clear();
  freeRows.push_back(r);
}

//-------------------------------------------------------------------------------------------------
void Weapon::computeBonus(const Object *source,
                          WeaponBonusConditionFlags extraBonusFlags,
                          WeaponBonus &bonus) const {
  bonus.clear();
  WeaponBonusConditionFlags flags = source->getWeaponBonusCondition();
  // CRCDEBUG_LOG(("Weapon::computeBonus() - flags are %X for %s", flags,
  // DescribeObject(source).str()));
  flags |= extraBonusFlags;

  if (source->getContainedBy()) {
    // We may be able to add in our container's flags
    const ContainModuleInterface *theirContain =
        source->getContainedBy()->getContain();
    if (theirContain && theirContain->isWeaponBonusPassedToPassengers())
      flags |= theirContain->getWeaponBonusPassedToPassengers();
  }

  // Round 5 (fourth word bit 26, damageTable; same game): the bonus chain depends only on the
  // weapon template (its extra bonus set) and the condition flags, so this frame's answers are kept in
  // a table keyed by both; target evaluation (estimateWeaponDamage per weapon per candidate) then
  // reads the table instead of walking the bonus sets again.
  const WeaponTemplate *tmpl = TheGxWeapons.tmpl[m_row];
  // Phase 13 B (eighth word bit 12, bonusRows; same game): the last answer per weapon row, kept in
  // row-indexed columns with the frame and the condition flags it was made for. The bonus chain reads
  // only the template (fixed per row), the flags and the global bonus set, so a row whose frame and
  // flags match gets the same bonus without walking the sets. Worker-ready: reads its row, writes
  // only its own row's slot.
  if (GLES3_Page_Switches8() & 4096) {
    static std::vector<UnsignedInt> bFrame, bFlags;
    static std::vector<WeaponBonus> bVal;
    static std::vector<const WeaponTemplate *> bTmpl;	// rows are reused: the template is part of the key
    const size_t r = (size_t)m_row;
    if (r >= bFrame.size()) { bFrame.resize(r + 64, ~0u); bFlags.resize(r + 64, 0); bVal.resize(r + 64); bTmpl.resize(r + 64, nullptr); }
    const UnsignedInt now = TheGameLogic->getFrame();
    if (bFrame[r] == now && bFlags[r] == (UnsignedInt)flags && bTmpl[r] == tmpl) { bonus = bVal[r]; return; }
    if (TheGlobalData->m_weaponBonusSet)
      TheGlobalData->m_weaponBonusSet->appendBonuses(flags, bonus);
    if (tmpl->getExtraBonus())
      tmpl->getExtraBonus()->appendBonuses(flags, bonus);
    bFrame[r] = now; bFlags[r] = (UnsignedInt)flags; bVal[r] = bonus; bTmpl[r] = tmpl;
    return;
  }
  const Bool table = (GLES3_Page_Switches4() & 67108864) != 0;
  unsigned long long key = 0;
  if (table) {
    static std::unordered_map<unsigned long long, WeaponBonus> cache;
    static UnsignedInt cacheFrame = ~0u;
    if (cacheFrame != TheGameLogic->getFrame()) {
      cacheFrame = TheGameLogic->getFrame();
      cache.clear();
    }
    key = ((unsigned long long)(uintptr_t)tmpl << 32) | flags;
    std::unordered_map<unsigned long long, WeaponBonus>::const_iterator it = cache.find(key);
    if (it != cache.end()) {
      bonus = it->second;
      gxCount(GXC_BONUS_HITS);
      return;
    }
    gxCount(GXC_BONUS_MISSES);
    if (TheGlobalData->m_weaponBonusSet)
      TheGlobalData->m_weaponBonusSet->appendBonuses(flags, bonus);
    if (tmpl->getExtraBonus())
      tmpl->getExtraBonus()->appendBonuses(flags, bonus);
    cache[key] = bonus;
    return;
  }

  if (TheGlobalData->m_weaponBonusSet)
    TheGlobalData->m_weaponBonusSet->appendBonuses(flags, bonus);
  const WeaponBonusSet *extra = tmpl->getExtraBonus();
  if (extra)
    extra->appendBonuses(flags, bonus);
}

//-------------------------------------------------------------------------------------------------
void Weapon::loadAmmoNow(const Object *sourceObj) {
  WeaponBonus bonus;
  computeBonus(sourceObj, 0, bonus);
  reloadWithBonus(sourceObj, bonus, true);
}

//-------------------------------------------------------------------------------------------------
void Weapon::reloadAmmo(const Object *sourceObj) {
	GX_WCOST("WeaponReload");	// moduleCost

  WeaponBonus bonus;
  computeBonus(sourceObj, 0, bonus);
  reloadWithBonus(sourceObj, bonus, false);
}

//-------------------------------------------------------------------------------------------------
Int Weapon::getClipReloadTime(const Object *source) const {
  WeaponBonus bonus;
  computeBonus(source, 0, bonus);
  return TheGxWeapons.tmpl[m_row]->getClipReloadTime(bonus);
}

//-------------------------------------------------------------------------------------------------
void Weapon::setClipPercentFull(Real percent, Bool allowReduction) {
  if (TheGxWeapons.tmpl[m_row]->getClipSize() == 0)
    return;

  Int ammo = REAL_TO_INT_FLOOR(TheGxWeapons.tmpl[m_row]->getClipSize() * percent);
  if (ammo > TheGxWeapons.ammo[m_row] || (allowReduction && ammo < TheGxWeapons.ammo[m_row])) {
    TheGxWeapons.ammo[m_row] = ammo;
    TheGxWeapons.status[m_row] = TheGxWeapons.ammo[m_row] ? OUT_OF_AMMO : READY_TO_FIRE;
    // CRCDEBUG_LOG(("Weapon::setClipPercentFull() just set TheGxWeapons.status[m_row] to %d (ammo
    // in clip is %d)", TheGxWeapons.status[m_row], TheGxWeapons.ammo[m_row]));
    TheGxWeapons.lastReload[m_row] = TheGameLogic->getFrame();
    TheGxWeapons.whenFire[m_row] = TheGxWeapons.lastReload[m_row];
    gxTouch();
    // CRCDEBUG_LOG(("Just set TheGxWeapons.whenFire[m_row] to %d in
    // Weapon::setClipPercentFull", TheGxWeapons.whenFire[m_row]));
    rebuildScatterTargets();
  }
}

//-------------------------------------------------------------------------------------------------
void Weapon::rebuildScatterTargets() {
  TheGxWeapons.scatter[m_row].clear();
  Int scatterTargetsCount = TheGxWeapons.tmpl[m_row]->getScatterTargetsVector().size();
  if (scatterTargetsCount) {
    // When I reload, I need to rebuild the list of ScatterTargets to shoot at.
    for (Int targetIndex = 0; targetIndex < scatterTargetsCount; targetIndex++)
      TheGxWeapons.scatter[m_row].push_back(targetIndex);
  }
}

//-------------------------------------------------------------------------------------------------
void Weapon::reloadWithBonus(const Object *sourceObj, const WeaponBonus &bonus,
                             Bool loadInstantly) {
  if (TheGxWeapons.tmpl[m_row]->getClipSize() > 0 &&
      TheGxWeapons.ammo[m_row] == TheGxWeapons.tmpl[m_row]->getClipSize() &&
      !sourceObj->isReloadTimeShared())
    return; // don't restart our reload delay.

  TheGxWeapons.ammo[m_row] = TheGxWeapons.tmpl[m_row]->getClipSize();
  if (TheGxWeapons.ammo[m_row] <= 0)
    TheGxWeapons.ammo[m_row] = 0x7fffffff; // 0 == unlimited (or effectively so)

  TheGxWeapons.status[m_row] = RELOADING_CLIP;
  Real reloadTime = loadInstantly ? 0 : TheGxWeapons.tmpl[m_row]->getClipReloadTime(bonus);
  TheGxWeapons.lastReload[m_row] = TheGameLogic->getFrame();
  TheGxWeapons.whenFire[m_row] = TheGxWeapons.lastReload[m_row] + reloadTime;
  gxTouch();
  // CRCDEBUG_LOG(("Just set TheGxWeapons.whenFire[m_row] to %d in
  // Weapon::reloadWithBonus 1", TheGxWeapons.whenFire[m_row]));

  // if we are sharing reload times
  // go through other weapons in weapon set
  // set their TheGxWeapons.whenFire[m_row] to this guy's delay
  // set their TheGxWeapons.status[m_row] to this guy's status
  if (sourceObj->isReloadTimeShared()) {
    for (Int wt = 0; wt < WEAPONSLOT_COUNT; wt++) {
      Weapon *weapon = sourceObj->getWeaponInWeaponSlot((WeaponSlotType)wt);
      if (weapon) {
        weapon->setPossibleNextShotFrame(TheGxWeapons.whenFire[m_row]);
        // CRCDEBUG_LOG(("Just set TheGxWeapons.whenFire[m_row] to %d in
        // Weapon::reloadWithBonus 2", TheGxWeapons.whenFire[m_row]));
        weapon->setStatus(RELOADING_CLIP);
      }
    }
  }

  rebuildScatterTargets();
}

//-------------------------------------------------------------------------------------------------
static void clipToTerrainExtent(Coord3D &approachTargetPos) {
  Region3D bounds;
  TheTerrainLogic->getExtent(&bounds);
  if (approachTargetPos.x < bounds.lo.x + PATHFIND_CELL_SIZE_F) {
    approachTargetPos.x = bounds.lo.x + PATHFIND_CELL_SIZE_F;
  }
  if (approachTargetPos.y < bounds.lo.y + PATHFIND_CELL_SIZE_F) {
    approachTargetPos.y = bounds.lo.y + PATHFIND_CELL_SIZE_F;
  }
  if (approachTargetPos.x > bounds.hi.x - PATHFIND_CELL_SIZE_F) {
    approachTargetPos.x = bounds.hi.x - PATHFIND_CELL_SIZE_F;
  }
  if (approachTargetPos.y > bounds.hi.y - PATHFIND_CELL_SIZE_F) {
    approachTargetPos.y = bounds.hi.y - PATHFIND_CELL_SIZE_F;
  }
}

//-------------------------------------------------------------------------------------------------
void Weapon::onWeaponBonusChange(const Object *source) {
  // We are concerned with our reload times being off if our ROF just changed.

  WeaponBonus bonus;
  computeBonus(source, 0, bonus); // The middle arg is for projectiles to
                                  // inherit damage bonus from launcher

  Int newDelay;
  Bool needUpdate = FALSE;

  if (getStatus() == RELOADING_CLIP) {
    newDelay = TheGxWeapons.tmpl[m_row]->getClipReloadTime(bonus);
    needUpdate = TRUE;
  } else if (getStatus() == BETWEEN_FIRING_SHOTS) {
    newDelay = TheGxWeapons.tmpl[m_row]->getDelayBetweenShots(bonus);
    needUpdate = TRUE;
  }

  if (needUpdate) {
    TheGxWeapons.lastReload[m_row] = TheGameLogic->getFrame();
    TheGxWeapons.whenFire[m_row] = TheGxWeapons.lastReload[m_row] + newDelay;
    gxTouch();

    if (source->isReloadTimeShared()) {
      for (Int wt = 0; wt < WEAPONSLOT_COUNT; wt++) {
        Weapon *weapon = source->getWeaponInWeaponSlot((WeaponSlotType)wt);
        if (weapon) {
          weapon->setPossibleNextShotFrame(TheGxWeapons.whenFire[m_row]);
          weapon->setStatus(RELOADING_CLIP);
        }
      }
    }
  }
}

//-------------------------------------------------------------------------------------------------
Bool Weapon::computeApproachTarget(const Object *source, const Object *target,
                                   const Coord3D *pos, Real angleOffset,
                                   Coord3D &approachTargetPos) const {
	GX_WCOST("WeaponApproach");	// moduleCost
  // compute unit direction vector from us to our victim
  const Coord3D *targetPos;
  Coord3D dir;
  if (target) {
    targetPos = target->getPosition();
    ThePartitionManager->getVectorTo(target, source, ATTACK_RANGE_CALC_TYPE,
                                     dir);
  } else if (pos) {
    targetPos = pos;
    ThePartitionManager->getVectorTo(source, pos, ATTACK_RANGE_CALC_TYPE, dir);
    // Flip the vector to get from source to pos.
    dir.x = -dir.x;
    dir.y = -dir.y;
    dir.z = -dir.z;
  } else {
    DEBUG_CRASH(("error"));
    approachTargetPos.zero();
    return false;
  }

  Real dist = dir.length();
  Real minAttackRange = TheGxWeapons.tmpl[m_row]->getMinimumAttackRange();
  if (minAttackRange > PATHFIND_CELL_SIZE_F && dist < minAttackRange) {
    // We aret too close, so move away from the target.
    DEBUG_ASSERTCRASH((minAttackRange < 0.9f * getAttackRange(source)),
                      ("Min attack range is too near attack range."));
    // Recompute dir, cause if the bounding spheres touch, it will be 0.
    Coord3D srcPos = *source->getPosition();
    dir.x = srcPos.x - targetPos->x;
    dir.y = srcPos.y - targetPos->y;
#ifdef ATTACK_RANGE_IS_2D
    dir.z = 0.0f;
#else
    dir.z = srcPos.z - targetPos->z;
#endif
    dir.normalize();

    // if we're airborne and too close, just head for the opposite side.
    if (source->isAboveTerrain()) {
      // Don't do a 180 degree turn.
      Real angle = atan2(-dir.y, -dir.x);
      Real relAngle = source->getOrientation() - angle;
      if (relAngle > 2 * PI)
        relAngle -= 2 * PI;
      if (relAngle < -2 * PI)
        relAngle += 2 * PI;
      if (fabs(relAngle) < PI / 2) {
        dir.x = -dir.x;
        dir.y = -dir.y;
        dir.z = -dir.z;
      }
    }

    if (angleOffset != 0.0f) {
      Real angle = atan2(dir.y, dir.x);
      dir.x = (Real)Cos(angle + angleOffset);
      dir.y = (Real)Sin(angle + angleOffset);
    }

    // select a spot along the line between us, halfway between the min & max
    // range.
    Real attackRange = (getAttackRange(source) + minAttackRange) / 2.0f;
#ifdef ATTACK_RANGE_IS_2D
    if (target)
      attackRange += target->getBoundingCircleRadius();
    attackRange += source->getBoundingCircleRadius();
#else
    if (target)
      attackRange += target->getGeometryInfo().getBoundingSphereRadius();
    attackRange += source->getGeometryInfo().getBoundingSphereRadius();
#endif
    approachTargetPos.x = attackRange * dir.x + targetPos->x;
    approachTargetPos.y = attackRange * dir.y + targetPos->y;
    approachTargetPos.z = attackRange * dir.z + targetPos->z;
    ///@todo - make sure we can get to the approach position.
    clipToTerrainExtent(approachTargetPos);
    return false;
  }

  const Real FUDGE = 0.001f;
  if (dist < FUDGE) {
    // we're close enough!
    approachTargetPos = *source->getPosition();
    return true;
  } else {
    if (isContactWeapon()) {
      // Weapon is basically a contact weapon, like a car bomb.  The approach
      // target logic has been modified to let it approach the object, so just
      // return the target position.	jba.
      approachTargetPos = *targetPos;
      return false;
    }

    dir.x /= dist;
    dir.y /= dist;
    dir.z /= dist;

    if (angleOffset != 0.0f) {
      Real angle = atan2(dir.y, dir.x);
      dir.x = (Real)Cos(angle + angleOffset);
      dir.y = (Real)Sin(angle + angleOffset);
    }

    // select a spot along the line between us, in range of our weapon
    const Real ATTACK_RANGE_APPROACH_FUDGE = 0.9f;
    Real attackRange = getAttackRange(source) * ATTACK_RANGE_APPROACH_FUDGE;
    approachTargetPos.x = attackRange * dir.x + targetPos->x;
    approachTargetPos.y = attackRange * dir.y + targetPos->y;
    approachTargetPos.z = attackRange * dir.z + targetPos->z;

    if (source->getAI() &&
        source->getAI()->isAircraftThatAdjustsDestination()) {
      // Adjust the target so that we are not stacked atop another aircraft.
      TheAI->pathfinder()->adjustTargetDestination(source, target, pos, this,
                                                   &approachTargetPos);
    }

    return false;
  }
}

//-------------------------------------------------------------------------------------------------
// Special case attack range calculate that fakes moving the object (to a
// garrisoned point) without actually moving the object. This is used to help
// determine if a garrisoned unit not yet positioned can attack someone.
//-------------------------------------------------------------------------------------------------
Bool Weapon::isSourceObjectWithGoalPositionWithinAttackRange(
    const Object *source, const Coord3D *goalPos, const Object *target,
    const Coord3D *targetPos) const {

  Real distSqr;
  if (target)
    distSqr = ThePartitionManager->getGoalDistanceSquared(
        source, goalPos, target, ATTACK_RANGE_CALC_TYPE);
  else if (targetPos)
    distSqr = ThePartitionManager->getGoalDistanceSquared(
        source, goalPos, targetPos, ATTACK_RANGE_CALC_TYPE);
  else
    return false;

  Real attackRangeSqr = sqr(getAttackRange(source));
  Real minAttackRangeSqr = sqr(TheGxWeapons.tmpl[m_row]->getMinimumAttackRange());
#ifdef RATIONALIZE_ATTACK_RANGE
  if (distSqr < minAttackRangeSqr)
#else
  if (distSqr < minAttackRangeSqr - 0.5f)
#endif
  {
    return false;
  }
  return (distSqr <= attackRangeSqr);
}

//-------------------------------------------------------------------------------------------------
Bool Weapon::isWithinAttackRange(const Object *source,
                                 const Coord3D *pos) const {
	GX_WCOST("WeaponRangeCheck");	// moduleCost
  Real distSqr = ThePartitionManager->getDistanceSquared(
      source, pos, ATTACK_RANGE_CALC_TYPE);
  Real attackRangeSqr = sqr(getAttackRange(source));
  Real minAttackRangeSqr = sqr(TheGxWeapons.tmpl[m_row]->getMinimumAttackRange());
#ifdef RATIONALIZE_ATTACK_RANGE
  if (distSqr < minAttackRangeSqr)
#else
  if (distSqr < minAttackRangeSqr - 0.5f)
#endif
  {
    return false;
  }
  return (distSqr <= attackRangeSqr);
}

//-------------------------------------------------------------------------------------------------
Bool Weapon::isWithinAttackRange(const Object *source,
                                 const Object *target) const {
	GX_WCOST("WeaponRangeCheck");	// moduleCost
  Real distSqr;
  Real attackRangeSqr = sqr(getAttackRange(source));

  if (!target->isKindOf(KINDOF_BRIDGE)) {
    distSqr = ThePartitionManager->getDistanceSquared(source, target,
                                                      ATTACK_RANGE_CALC_TYPE);
  } else {
    // Special case - bridges have two attackable points at either end.
    TBridgeAttackInfo info;
    TheTerrainLogic->getBridgeAttackPoints(target, &info);
    distSqr = ThePartitionManager->getDistanceSquared(
        source, &info.attackPoint1, ATTACK_RANGE_CALC_TYPE);
    if (distSqr > attackRangeSqr) {
      // Try the other one.
      distSqr = ThePartitionManager->getDistanceSquared(
          source, &info.attackPoint2, ATTACK_RANGE_CALC_TYPE);
    }
  }

  Real minAttackRangeSqr = sqr(TheGxWeapons.tmpl[m_row]->getMinimumAttackRange());
#ifdef RATIONALIZE_ATTACK_RANGE
  if (distSqr < minAttackRangeSqr)
#else
  if (distSqr < minAttackRangeSqr - 0.5f)
#endif
  {
    // too close. can't attack.
    return false;
  }

  if (distSqr <= attackRangeSqr) {
    // Note - only compare contact weapons with structures.  If you do the
    // collision check against vehicles, the attacker may get close enough to
    // the vehicle to get crushed before it fires its weapon.  jba.
    if (isContactWeapon() && target->isKindOf(KINDOF_STRUCTURE)) {
      // We're close enough to fire off ranged weapons -- but in the case of
      // contact weapons we want to do a more detailed check to see if we're
      // actually colliding with the target.
      ObjectIterator *iter = ThePartitionManager->iteratePotentialCollisions(
          source->getPosition(), source->getGeometryInfo(), 0.0f);
      MemoryPoolObjectHolder hold(iter);
      for (Object *them = iter->first(); them; them = iter->next()) {
        if (target == them) {
          return true;
        }
      }
      return false;
    }
    return true;
  }
  return false;
}

//-------------------------------------------------------------------------------------------------
Bool Weapon::isTooClose(const Object *source, const Object *target) const {
	GX_WCOST("WeaponTooClose");	// moduleCost
  Real minAttackRange = TheGxWeapons.tmpl[m_row]->getMinimumAttackRange();
  if (minAttackRange == 0.0f)
    return false;

  Real distSqr = ThePartitionManager->getDistanceSquared(
      source, target, ATTACK_RANGE_CALC_TYPE);
  if (distSqr < sqr(minAttackRange)) {
    return true;
  }
  return false;
}

//-------------------------------------------------------------------------------------------------
Bool Weapon::isTooClose(const Object *source, const Coord3D *pos) const {
	GX_WCOST("WeaponTooClose");	// moduleCost
  Real minAttackRange = TheGxWeapons.tmpl[m_row]->getMinimumAttackRange();
  if (minAttackRange == 0.0f)
    return false;

  Real distSqr = ThePartitionManager->getDistanceSquared(
      source, pos, ATTACK_RANGE_CALC_TYPE);
  if (distSqr < sqr(minAttackRange)) {
    return true;
  }
  return false;
}

//-------------------------------------------------------------------------------------------------
Bool Weapon::isGoalPosWithinAttackRange(const Object *source,
                                        const Coord3D *goalPos,
                                        const Object *target,
                                        const Coord3D *targetPos) const {
	GX_WCOST("WeaponRangeCheck");	// moduleCost
  Real distSqr;
  // Note - undersize by 1/4 of a pathfind cell, so that the goal is not
  // teetering on the edge of firing range.  jba. Note 2 - even with
  // RATIONALIZE_ATTACK_RANGE, we still need to subtract 1/4 of a pathfind cell,
  // otherwise if it teters on the edge, attacks can fail.  jba.
  Real attackRangeSqr =
      sqr(getAttackRange(source) - (PATHFIND_CELL_SIZE_F * 0.25f));

  if (target != nullptr) {
    if (target->isKindOf(KINDOF_BRIDGE)) {
      // Special case - bridges have two attackable points at either end.
      TBridgeAttackInfo info;
      TheTerrainLogic->getBridgeAttackPoints(target, &info);
      distSqr = ThePartitionManager->getGoalDistanceSquared(
          source, goalPos, &info.attackPoint1, ATTACK_RANGE_CALC_TYPE);
      if (distSqr > attackRangeSqr) {
        // Try the other one.
        distSqr = ThePartitionManager->getGoalDistanceSquared(
            source, goalPos, &info.attackPoint2, ATTACK_RANGE_CALC_TYPE);
      }
    } else {
      distSqr = ThePartitionManager->getGoalDistanceSquared(
          source, goalPos, target, ATTACK_RANGE_CALC_TYPE);
    }
  } else {
    distSqr = ThePartitionManager->getGoalDistanceSquared(
        source, goalPos, targetPos, ATTACK_RANGE_CALC_TYPE);
  }

  // Note - oversize by 1/4 of a pathfind cell, so that the goal is not
  // teetering on the edge of firing range.  jba. Note 2 - even with
  // RATIONALIZE_ATTACK_RANGE, we still need to add 1/4 of a pathfind cell,
  // otherwise if it teters on the edge, attacks can fail.  jba.
  Real minAttackRangeSqr =
      sqr(TheGxWeapons.tmpl[m_row]->getMinimumAttackRange() + (PATHFIND_CELL_SIZE_F * 0.25f));
#ifdef RATIONALIZE_ATTACK_RANGE
  if (distSqr < minAttackRangeSqr)
#else
  if (distSqr < minAttackRangeSqr - 0.5f)
#endif
  {
    return false;
  }
  return (distSqr <= attackRangeSqr);
}

//-------------------------------------------------------------------------------------------------
Real Weapon::getPercentReadyToFire() const {
  switch (getStatus()) {
  case OUT_OF_AMMO:
  case PRE_ATTACK:
    return 0.0f;

  case READY_TO_FIRE:
    return 1.0f;

  case BETWEEN_FIRING_SHOTS:
  case RELOADING_CLIP: {
    UnsignedInt now = TheGameLogic->getFrame();
    UnsignedInt nextShot = getPossibleNextShotFrame();
    DEBUG_ASSERTCRASH(now >= TheGxWeapons.lastReload[m_row],
                      ("now >= TheGxWeapons.lastReload[m_row]"));
    if (now >= nextShot)
      return 1.0f;

    DEBUG_ASSERTCRASH(nextShot >= TheGxWeapons.lastReload[m_row],
                      ("nextShot >= TheGxWeapons.lastReload[m_row]"));
    UnsignedInt totalTime = nextShot - TheGxWeapons.lastReload[m_row];
    if (totalTime == 0) {
      return 1.0f;
    }

    UnsignedInt timeLeft = nextShot - now;
    DEBUG_ASSERTCRASH(timeLeft <= totalTime, ("timeLeft <= totalTime"));
    UnsignedInt timeSoFar = totalTime - timeLeft;
    if (timeSoFar >= totalTime) {
      return 1.0f;
    } else {
      return (Real)timeSoFar / (Real)totalTime;
    }
  }
  }
  DEBUG_CRASH(("should not get here"));
  return 0.0f;
}

//-------------------------------------------------------------------------------------------------
Real Weapon::getAttackRange(const Object *source) const {
  WeaponBonus bonus;
  computeBonus(source, 0, bonus);
  return TheGxWeapons.tmpl[m_row]->getAttackRange(bonus);

  // Contained objects have longer ranges.
  // const Object *container = source->getContainedBy();
  // if( container )
  //{
  //	attackRange += container->getBoundingCircleRadius();
  // }
  // return attackRange;
}

//-------------------------------------------------------------------------------------------------
Real Weapon::getAttackDistance(const Object *source, const Object *victimObj,
                               const Coord3D *victimPos) const {
  Real range = getAttackRange(source);

  if (victimObj != nullptr) {
#ifdef ATTACK_RANGE_IS_2D
    range += source->getBoundingCircleRadius();
    range += victimObj->getBoundingCircleRadius();
#else
    range += source->getGeometryInfo().getBoundingSphereRadius();
    range += victimObj->getGeometryInfo().getBoundingSphereRadius();
#endif
  }

  return range;
}

//-------------------------------------------------------------------------------------------------
Real Weapon::estimateWeaponDamage(const Object *sourceObj,
                                  const Object *victimObj,
                                  const Coord3D *victimPos) {
	GX_WCOST("WeaponEstimate");	// moduleCost
  GxAllocScope gxA(GXC_ALLOC_ESTIMATE); // tickTiming
  if (!TheGxWeapons.tmpl[m_row])
    return 0.0f;

  // if the weapon is just reloading, it's ok. if it's out of ammo
  // (and won't autoreload), then we aren't gonna do any damage.
  if (getStatus() == OUT_OF_AMMO && !TheGxWeapons.tmpl[m_row]->getAutoReloadsClip())
    return 0.0f;

  GxTimeScope gxT(GXT_ESTIMATE);	// tickTiming
  gxCount(GXC_ESTIMATES);
  WeaponBonus bonus;
  computeBonus(sourceObj, 0, bonus);

  return TheGxWeapons.tmpl[m_row]->estimateWeaponTemplateDamage(sourceObj, victimObj,
                                                  victimPos, bonus);
}

//-------------------------------------------------------------------------------------------------
void Weapon::newProjectileFired(const Object *sourceObj,
                                const Object *projectile,
                                const Object *victimObj,
                                const Coord3D *victimPos) {
  // If I have a stream, I need to tell it about this new guy
  if (TheGxWeapons.tmpl[m_row]->getProjectileStreamName().isEmpty())
    return; // nope, no streak logic to do

  Object *projectileStream = TheGameLogic->findObjectByID(TheGxWeapons.projStream[m_row]);
  if (projectileStream == nullptr) {
    TheGxWeapons.projStream[m_row] = INVALID_ID; // reset, since it might have been
                                       // "valid" but deleted out from under us
    const ThingTemplate *pst =
        TheThingFactory->findTemplate(TheGxWeapons.tmpl[m_row]->getProjectileStreamName());
    projectileStream = TheThingFactory->newObject(
        pst, sourceObj->getControllingPlayer()->getDefaultTeam());
    if (projectileStream == nullptr)
      return;
    TheGxWeapons.projStream[m_row] = projectileStream->getID();
  }

  // Check for projectile stream update
  static NameKeyType key_ProjectileStreamUpdate =
      NAMEKEY("ProjectileStreamUpdate");
  ProjectileStreamUpdate *update =
      (ProjectileStreamUpdate *)projectileStream->findUpdateModule(
          key_ProjectileStreamUpdate);
  if (update) {
    update->setPosition(sourceObj->getPosition());
    update->addProjectile(sourceObj->getID(), projectile->getID(),
                          victimObj ? victimObj->getID() : INVALID_ID,
                          victimPos);
    return;
  }
}

//-------------------------------------------------------------------------------------------------
void Weapon::createLaser(const Object *sourceObj, const Object *victimObj,
                         const Coord3D *victimPos) {
  const ThingTemplate *pst =
      TheThingFactory->findTemplate(TheGxWeapons.tmpl[m_row]->getLaserName());
  if (!pst) {
    DEBUG_CRASH(
        ("Weapon::createLaser(). %s could not find template for its laser %s.",
         sourceObj->getTemplate()->getName().str(),
         TheGxWeapons.tmpl[m_row]->getLaserName().str()));
    return;
  }
  Object *laser = TheThingFactory->newObject(
      pst, sourceObj->getControllingPlayer()->getDefaultTeam());
  if (laser == nullptr)
    return;

  // Give it a good basis in reality to ensure it can draw when on screen.
  laser->setPosition(sourceObj->getPosition());

  // Check for laser update
  Drawable *draw = laser->getDrawable();
  if (draw) {
    static NameKeyType key_LaserUpdate = NAMEKEY("LaserUpdate");
    LaserUpdate *update =
        (LaserUpdate *)draw->findClientUpdateModule(key_LaserUpdate);
    if (update) {
      Coord3D pos = *victimPos;
      if (victimObj && !victimObj->isKindOf(KINDOF_PROJECTILE) &&
          !victimObj->isAirborneTarget()) {
        // Targets are positioned on the ground, so raise the beam up so we're
        // not shooting their feet. Projectiles are a different story, target
        // their exact position.
        pos.z += 10.0f;
      }
      update->initLaser(sourceObj, victimObj, sourceObj->getPosition(), &pos,
                        TheGxWeapons.tmpl[m_row]->getLaserBoneName());
    }
  }
}

//-------------------------------------------------------------------------------------------------
// return true if we auto-reloaded our clip after firing.
// DECLARE_PERF_TIMER(fireWeapon)
Bool Weapon::privateFireWeapon(const Object *sourceObj, Object *victimObj,
                               const Coord3D *victimPos,
                               Bool isProjectileDetonation, Bool ignoreRanges,
                               WeaponBonusConditionFlags extraBonusFlags,
                               ObjectID *projectileID, Bool inflictDamage) {
	GX_WCOST("WeaponFire");	// moduleCost
  // CRCDEBUG_LOG(("Weapon::privateFireWeapon() for %s",
  // DescribeObject(sourceObj).str())); USE_PERF_TIMER(fireWeapon)
  if (projectileID)
    *projectileID = INVALID_ID;

  if (!TheGxWeapons.tmpl[m_row])
    return false;

  // If we are a networked weapon, tell everyone nearby they might want to get
  // in on this shot
  if (TheGxWeapons.tmpl[m_row]->getRequestAssistRange() && victimObj) {
    GX_WCOST("WeaponAssist");	// moduleCost
    processRequestAssistance(sourceObj, victimObj);
  }

  // For weapon templates that have the leech range weapon flag set, it
  // essentially grants the weapon unlimited range for the remainder of the
  // attack. While it's triggered here it's the AIAttackState machine that
  // actually uses and resets this value. This makes the ASSUMPTION that it is
  // IMPOSSIBLE TO FIRE A WEAPON WITHOUT BEING IN AN AIATTACKSTATE
  //
  //  @todo srj -- this isn't a universally true assertion! eg, FireWeaponDie
  //  lets you do this easily.
  //
  if (TheGxWeapons.tmpl[m_row]->isLeechRangeWeapon()) {
    setLeechRangeActive(TRUE);
  }

  // Special case damage type overrides requiring special handling.
  switch (TheGxWeapons.tmpl[m_row]->getDamageType()) {
  case DAMAGE_DEPLOY: {
    const AIUpdateInterface *ai = sourceObj->getAI();
    if (ai) {
      const AssaultTransportAIInterface *atInterface =
          ai->getAssaultTransportAIInterface();
      if (atInterface) {
        atInterface->beginAssault(victimObj);
      }
    }
    break;
  }

  case DAMAGE_DISARM: {
    if (sourceObj && victimObj) {
      Bool found = false;
      for (BehaviorModule **bmi = victimObj->getBehaviorModules(); *bmi;
           ++bmi) {
        LandMineInterface *lmi = (*bmi)->getLandMineInterface();
        if (lmi) {
          VeterancyLevel v = sourceObj->getVeterancyLevel();
          FXList::doFXPos(TheGxWeapons.tmpl[m_row]->getFireFX(v), victimObj->getPosition(),
                          victimObj->getTransformMatrix(), 0,
                          victimObj->getPosition(), 0);
          lmi->disarm();
          found = true;
          break;
        }
      }

      // it's a mine, but doesn't have LandMineInterface...
      if ((!found && victimObj->isKindOf(KINDOF_MINE)) ||
          victimObj->isKindOf(KINDOF_BOOBY_TRAP) ||
          victimObj->isKindOf(KINDOF_DEMOTRAP)) {
        VeterancyLevel v = sourceObj->getVeterancyLevel();
        FXList::doFXPos(TheGxWeapons.tmpl[m_row]->getFireFX(v), victimObj->getPosition(),
                        victimObj->getTransformMatrix(), 0,
                        victimObj->getPosition(), 0);
        TheGameLogic->destroyObject(
            victimObj); // douse this thing before somebody gets hurt!
        found = true;
      }

      if (found) {
        sourceObj->getControllingPlayer()
            ->getAcademyStats()
            ->recordMineCleared();
      }
    }

    --TheGxWeapons.maxShot[m_row];
    --TheGxWeapons.ammo[m_row]; // so we can use the delay between shots on the mine
                    // clearing weapon
    if (TheGxWeapons.ammo[m_row] <= 0 && TheGxWeapons.tmpl[m_row]->getAutoReloadsClip()) {
      reloadAmmo(sourceObj);
      return TRUE; // reloaded
    } else {
      return FALSE; // did not reload
    }
  }

  case DAMAGE_HACK: {
    // We're using a hacker unit to hack a target. Hacking has various effects
    // and instead of inflicting damage, we are waiting for a period of time
    // until the hack takes effect. return FALSE;
  }
  }

  WeaponBonus bonus;
  computeBonus(sourceObj, extraBonusFlags, bonus);

  DEBUG_ASSERTCRASH(getStatus() != OUT_OF_AMMO,
                    ("Hmm, firing weapon that is OUT_OF_AMMO"));
  DEBUG_ASSERTCRASH(
      getStatus() == READY_TO_FIRE,
      ("Hmm, Weapon is firing more often than should be possible"));
  DEBUG_ASSERTCRASH(TheGxWeapons.ammo[m_row] > 0, ("Hmm, firing an empty weapon"));

  if (getStatus() != READY_TO_FIRE)
    return false;

  UnsignedInt now = TheGameLogic->getFrame();
  Bool reloaded = false;
  if (TheGxWeapons.ammo[m_row] > 0) {
    // TheSuperHackers @logic-client-separation helmutbuhler 11/04/2025
    // barrelCount shouln't depend on Drawable, which belongs to client.
    Int barrelCount = sourceObj->getDrawable()->getBarrelCount(TheGxWeapons.wslot[m_row]);
    if (TheGxWeapons.curBarrel[m_row] >= barrelCount) {
      TheGxWeapons.curBarrel[m_row] = 0;
      TheGxWeapons.numShots[m_row] = TheGxWeapons.tmpl[m_row]->getShotsPerBarrel();
    }

    if (!TheGxWeapons.scatter[m_row].empty()) {
      // If I have a set scatter pattern, I need to offset the target by a
      // random pick from that pattern
      if (victimObj) {
        victimPos = victimObj->getPosition();
        victimObj = nullptr;
      }
      Coord3D targetPos = *victimPos; // need to copy, as this pointer is
                                      // actually inside somebody potentially
      Int randomPick =
          GameLogicRandomValue(0, TheGxWeapons.scatter[m_row].size() - 1);
      Int targetIndex = TheGxWeapons.scatter[m_row][randomPick];

      Real scatterTargetScalar =
          getScatterTargetScalar(); // essentially a radius, but operates only
                                    // on this scatterTarget table
      Coord2D scatterOffset =
          TheGxWeapons.tmpl[m_row]->getScatterTargetsVector().at(targetIndex);

      scatterOffset.x *= scatterTargetScalar;
      scatterOffset.y *= scatterTargetScalar;

      targetPos.x += scatterOffset.x;
      targetPos.y += scatterOffset.y;

      targetPos.z = TheTerrainLogic->getGroundHeight(targetPos.x, targetPos.y);

      // To erase from a vector, put the last on the one you used and pop the
      // back.
      TheGxWeapons.scatter[m_row][randomPick] = TheGxWeapons.scatter[m_row].back();
      TheGxWeapons.scatter[m_row].pop_back();
      TheGxWeapons.tmpl[m_row]->fireWeaponTemplate(sourceObj, TheGxWeapons.wslot[m_row], TheGxWeapons.curBarrel[m_row], victimObj,
                                     &targetPos, bonus, isProjectileDetonation,
                                     ignoreRanges, this, projectileID,
                                     inflictDamage);
    } else {
      GX_WCOST("WeaponTemplateFire");	// moduleCost
      TheGxWeapons.tmpl[m_row]->fireWeaponTemplate(sourceObj, TheGxWeapons.wslot[m_row], TheGxWeapons.curBarrel[m_row], victimObj,
                                     victimPos, bonus, isProjectileDetonation,
                                     ignoreRanges, this, projectileID,
                                     inflictDamage);
    }

    TheGxWeapons.lastFire[m_row] = now;
    gxTouch();
    --TheGxWeapons.ammo[m_row];
    --TheGxWeapons.maxShot[m_row];
    --TheGxWeapons.numShots[m_row];
    if (TheGxWeapons.numShots[m_row] <= 0) {
      ++TheGxWeapons.curBarrel[m_row];
      TheGxWeapons.numShots[m_row] = TheGxWeapons.tmpl[m_row]->getShotsPerBarrel();
    }

    if (TheGxWeapons.ammo[m_row] <= 0) {
      if (TheGxWeapons.tmpl[m_row]->getAutoReloadsClip()) {
        reloadAmmo(sourceObj);
        reloaded = true;
      } else {
        TheGxWeapons.status[m_row] = OUT_OF_AMMO;
        TheGxWeapons.whenFire[m_row] = 0x7fffffff;
        // CRCDEBUG_LOG(("Just set TheGxWeapons.whenFire[m_row] to %d in
        // Weapon::privateFireWeapon 1", TheGxWeapons.whenFire[m_row]));
      }
    } else {
      TheGxWeapons.status[m_row] = BETWEEN_FIRING_SHOTS;
      // CRCDEBUG_LOG(("Weapon::privateFireWeapon() just set TheGxWeapons.status[m_row] to
      // BETWEEN_FIRING_SHOTS"));
      Int delay = TheGxWeapons.tmpl[m_row]->getDelayBetweenShots(bonus);
      TheGxWeapons.lastReload[m_row] = now;
      TheGxWeapons.whenFire[m_row] = now + delay;
      // CRCDEBUG_LOG(("Just set TheGxWeapons.whenFire[m_row] to %d (delay is %d) in
      // Weapon::privateFireWeapon", TheGxWeapons.whenFire[m_row], delay));

      // if we are sharing reload times
      // go through other weapons in weapon set
      // set their TheGxWeapons.whenFire[m_row] to this guy's delay
      // set their TheGxWeapons.status[m_row] to this guy's status

      if (sourceObj->isReloadTimeShared()) {
        for (Int wt = 0; wt < WEAPONSLOT_COUNT; wt++) {
          Weapon *weapon = sourceObj->getWeaponInWeaponSlot((WeaponSlotType)wt);
          if (weapon) {
            weapon->setPossibleNextShotFrame(TheGxWeapons.whenFire[m_row]);
            // CRCDEBUG_LOG(("Just set TheGxWeapons.whenFire[m_row] to %d in
            // Weapon::privateFireWeapon 3", TheGxWeapons.whenFire[m_row]));
            weapon->setStatus(BETWEEN_FIRING_SHOTS);
          }
        }
      }
    }
  }

  return reloaded;
}

//-------------------------------------------------------------------------------------------------
void Weapon::preFireWeapon(const Object *source, const Object *victim) {
  Int delay = getPreAttackDelay(source, victim);
  if (delay > 0) {
    setStatus(PRE_ATTACK);
    setPreAttackFinishedFrame(TheGameLogic->getFrame() + delay);
    if (TheGxWeapons.tmpl[m_row]->isLeechRangeWeapon()) {
      setLeechRangeActive(TRUE);
    }
  }
}

//-------------------------------------------------------------------------------------------------
Bool Weapon::fireWeapon(const Object *source, Object *target,
                        ObjectID *projectileID) {
  // CRCDEBUG_LOG(("Weapon::fireWeapon() for %s at %s",
  // DescribeObject(source).str(), DescribeObject(target).str()));
  return privateFireWeapon(source, target, nullptr, false, false, 0,
                           projectileID, TRUE);
}

//-------------------------------------------------------------------------------------------------
// return true if we auto-reloaded our clip after firing.
Bool Weapon::fireWeapon(const Object *source, const Coord3D *pos,
                        ObjectID *projectileID) {
  // CRCDEBUG_LOG(("Weapon::fireWeapon() for %s",
  // DescribeObject(source).str()));
  return privateFireWeapon(source, nullptr, pos, false, false, 0, projectileID,
                           TRUE);
}

//-------------------------------------------------------------------------------------------------
void Weapon::fireProjectileDetonationWeapon(
    const Object *source, Object *target,
    WeaponBonusConditionFlags extraBonusFlags, Bool inflictDamage) {
  // CRCDEBUG_LOG(("Weapon::fireProjectileDetonationWeapon() for %sat %s",
  // DescribeObject(source).str(), DescribeObject(target).str()));
  privateFireWeapon(source, target, nullptr, true, false, extraBonusFlags,
                    nullptr, inflictDamage);
}

//-------------------------------------------------------------------------------------------------
void Weapon::fireProjectileDetonationWeapon(
    const Object *source, const Coord3D *pos,
    WeaponBonusConditionFlags extraBonusFlags, Bool inflictDamage) {
  // CRCDEBUG_LOG(("Weapon::fireProjectileDetonationWeapon() for %s",
  // DescribeObject(source).str()));
  privateFireWeapon(source, nullptr, pos, true, false, extraBonusFlags, nullptr,
                    inflictDamage);
}

//-------------------------------------------------------------------------------------------------
// Currently, this function was added to allow a script to force fire a weapon,
// and immediately gain control of the weapon that was fired to give it special
// orders...
Object *Weapon::forceFireWeapon(const Object *source, const Coord3D *pos) {
  // CRCDEBUG_LOG(("Weapon::forceFireWeapon() for %s",
  // DescribeObject(source).str())); Force the ammo to load instantly.
  // loadAmmoNow( source );
  // Fire the weapon at the position. Internally, it'll store the weapon
  // projectile ID if so created.
  ObjectID projectileID = INVALID_ID;
  const Bool ignoreRange = true;
  privateFireWeapon(source, nullptr, pos, false, ignoreRange, 0, &projectileID,
                    TRUE);
  return TheGameLogic->findObjectByID(projectileID);
}

//-------------------------------------------------------------------------------------------------
// phase 11 groundwork: getStatus() without its write (the status it would store and return). For kernels: the
// write is left to their apply on the main thread (FireWeaponUpdate::gxApply calls getStatus()).
//   reads: preAttack, whenFire, ammo, status of this weapon's row; writes nothing.
WeaponStatus Weapon::gxPeekStatus() const {
  const UnsignedInt now = TheGameLogic->getFrame();
  if (now < TheGxWeapons.preAttack[m_row])
    return PRE_ATTACK;
  if (now >= TheGxWeapons.whenFire[m_row])
    return TheGxWeapons.ammo[m_row] > 0 ? READY_TO_FIRE : OUT_OF_AMMO;
  return TheGxWeapons.status[m_row];
}

WeaponStatus Weapon::getStatus() const {
	GX_WCOST("WeaponStatus");	// moduleCost
  UnsignedInt now = TheGameLogic->getFrame();
  if (now < TheGxWeapons.preAttack[m_row]) {
    return PRE_ATTACK;
  }
  if (now >= TheGxWeapons.whenFire[m_row]) {
    if (TheGxWeapons.ammo[m_row] > 0)
      TheGxWeapons.status[m_row] = READY_TO_FIRE;
    else
      TheGxWeapons.status[m_row] = OUT_OF_AMMO;
    // CRCDEBUG_LOG(("Weapon::getStatus() just set TheGxWeapons.status[m_row] to %d (ammo in clip
    // is %d)", TheGxWeapons.status[m_row], TheGxWeapons.ammo[m_row]));
  }
  return TheGxWeapons.status[m_row];
}

//-------------------------------------------------------------------------------------------------
Bool Weapon::isWithinTargetPitch(const Object *source,
                                 const Object *victim) const {
	GX_WCOST("WeaponPitchCheck");	// moduleCost
  if (isContactWeapon() || !isPitchLimited())
    return true;

  const Coord3D *src = source->getPosition();
  const Coord3D *dst = victim->getPosition();

  const Real ACCEPTABLE_DZ = 10.0f;
  if (fabs(dst->z - src->z) < ACCEPTABLE_DZ)
    return true; // always good enough if dz is small, regardless of pitch

  Real minPitch, maxPitch;
  source->getGeometryInfo().calcPitches(*src, victim->getGeometryInfo(), *dst,
                                        minPitch, maxPitch);

  // if there's any intersection between the the two pitch ranges, we're good to
  // go.
  if ((minPitch >= TheGxWeapons.tmpl[m_row]->getMinTargetPitch() &&
       minPitch <= TheGxWeapons.tmpl[m_row]->getMaxTargetPitch()) ||
      (maxPitch >= TheGxWeapons.tmpl[m_row]->getMinTargetPitch() &&
       maxPitch <= TheGxWeapons.tmpl[m_row]->getMaxTargetPitch()) ||
      (minPitch <= TheGxWeapons.tmpl[m_row]->getMinTargetPitch() &&
       maxPitch >= TheGxWeapons.tmpl[m_row]->getMaxTargetPitch()))
    return true;

  // DEBUG_LOG(("pitch %f-%f is out of
  // range",rad2deg(minPitch),rad2deg(maxPitch),rad2deg(TheGxWeapons.tmpl[m_row]->getMinTargetPitch()),rad2deg(TheGxWeapons.tmpl[m_row]->getMaxTargetPitch())));
  return false;
}

//-------------------------------------------------------------------------------------------------
Real Weapon::getPrimaryDamageRadius(const Object *source) const {
  WeaponBonus bonus;
  computeBonus(source, 0, bonus);
  return TheGxWeapons.tmpl[m_row]->getPrimaryDamageRadius(bonus);
}

//-------------------------------------------------------------------------------------------------
Bool Weapon::isDamageWeapon() const {
  // These damage types are special attacks that don't do damage directly, even
  // if they can indirectly. These are here to prevent the UI from allowing the
  // user to mouseover a target and think it can attack it using these types.
  switch (TheGxWeapons.tmpl[m_row]->getDamageType()) {
  case DAMAGE_DEPLOY:
    // Kris @todo
    // Evaluate a better way to handle this weapon type... doesn't fit being a
    // damage weapon. May want to check if cargo can attack!
    return TRUE;

  case DAMAGE_DISARM:
    return TRUE; // hmm, can only "damage" mines, but still...

  case DAMAGE_HACK:
    return FALSE;
  }

  // Use no bonus
  WeaponBonus whoCares;
  if (TheGxWeapons.tmpl[m_row]->getPrimaryDamage(whoCares) > 0.0f ||
      TheGxWeapons.tmpl[m_row]->getSecondaryDamage(whoCares) > 0.0f) {
    return TRUE;
  }

  return FALSE;
}

//-------------------------------------------------------------------------------------------------
Int Weapon::getPreAttackDelay(const Object *source,
                              const Object *victim) const {
  // Look for a reason to return zero and have no delay.
  WeaponPrefireType type = TheGxWeapons.tmpl[m_row]->getPrefireType();
  if (type == PREFIRE_PER_CLIP) {
    if (TheGxWeapons.tmpl[m_row]->getClipSize() > 0 &&
        TheGxWeapons.ammo[m_row] < TheGxWeapons.tmpl[m_row]->getClipSize())
      return 0; // I only delay once a clip, and this is not the first shot
  } else if (type == PREFIRE_PER_ATTACK) {
    if (source->getNumConsecutiveShotsFiredAtTarget(victim) > 0)
      return 0; // I only delay once an attack, and I have already shot this guy
  }
  // else it is per shot, so it always applies

  WeaponBonus bonus;
  computeBonus(source, 0, bonus);
  return TheGxWeapons.tmpl[m_row]->getPreAttackDelay(bonus);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
class AssistanceRequestData {
public:
  AssistanceRequestData();

  const Object *m_requestingObject;
  Object *m_victimObject;
  Real m_requestDistanceSquared;
};

//-------------------------------------------------------------------------------------------------
AssistanceRequestData::AssistanceRequestData() {
  m_requestingObject = nullptr;
  m_victimObject = nullptr;
  m_requestDistanceSquared = 0.0f;
}

//-------------------------------------------------------------------------------------------------
static void makeAssistanceRequest(Object *requestOf, void *userData) {
  AssistanceRequestData *requestData = (AssistanceRequestData *)userData;

  // Don't ask ourselves (can't believe I forgot this one)
  if (requestOf == requestData->m_requestingObject)
    return;

  // Only request of our kind of people
  if (!requestOf->getTemplate()->isEquivalentTo(
          requestData->m_requestingObject->getTemplate()))
    return;

  // Who are close enough
  Real distSq = ThePartitionManager->getDistanceSquared(
      requestOf, requestData->m_requestingObject, FROM_CENTER_2D);
  if (distSq > requestData->m_requestDistanceSquared)
    return;

  // and respond to requests
  static const NameKeyType key_assistUpdate =
      NAMEKEY("AssistedTargetingUpdate");
  AssistedTargetingUpdate *assistModule =
      (AssistedTargetingUpdate *)requestOf->findUpdateModule(key_assistUpdate);
  if (assistModule == nullptr)
    return;

  // and say yes
  if (!assistModule->isFreeToAssist())
    return;

  assistModule->assistAttack(requestData->m_requestingObject,
                             requestData->m_victimObject);
}

//-------------------------------------------------------------------------------------------------
void Weapon::processRequestAssistance(const Object *requestingObject,
                                      Object *victimObject) {
  // Iterate through our player's objects, and tell everyone like us within our
  // assistance range who is free to do so to assist us on this shot.
  Player *ourPlayer = requestingObject->getControllingPlayer();
  if (!ourPlayer)
    return;

  gxCount(GXC_ASSIST_ASKS);
  AssistanceRequestData requestData;
  requestData.m_requestingObject = requestingObject;
  requestData.m_victimObject = victimObject;
  requestData.m_requestDistanceSquared =
      TheGxWeapons.tmpl[m_row]->getRequestAssistRange() * TheGxWeapons.tmpl[m_row]->getRequestAssistRange();

  if (GLES3_Page_Switches5() & 33554432) {
    // #8 assistList: the same objects in the same order, without walking every object the player owns
    const std::vector<Object *> &list = ourPlayer->gxAssistList();
    if (GLES3_Page_Switches() & 2097152) {
      static unsigned long long s_checked = 0, s_bad = 0;
      std::vector<Object *> walk;
      ourPlayer->iterateObjects([](Object *o, void *u) {
        static const NameKeyType k = NAMEKEY("AssistedTargetingUpdate");
        if (o->findUpdateModule(k)) ((std::vector<Object *> *)u)->push_back(o);
      }, &walk);
      ++s_checked;
      if (walk != list) ++s_bad;
      if ((s_checked & 255) == 1 || walk != list)
        printf("GXVERIFY assistList checked %llu, mismatches %llu\n", s_checked, s_bad);
    }
    for (size_t i = 0; i < list.size(); ++i)
      makeAssistanceRequest(list[i], &requestData);
    return;
  }
  ourPlayer->iterateObjects(makeAssistanceRequest, &requestData);
}

//-------------------------------------------------------------------------------------------------
/*static*/ void Weapon::calcProjectileLaunchPosition(const Object *launcher,
                                                     WeaponSlotType wslot,
                                                     Int specificBarrelToUse,
                                                     Matrix3D &worldTransform,
                                                     Coord3D &worldPos) {
  if (launcher->getContainedBy()) {
    // If we are in an enclosing container, our launch position is our actual
    // position.  Yes, I am putting a minor case and an oft used function, but
    // the major case is huge and full of math.
    if (launcher->getContainedBy()->getContain()->isEnclosingContainerFor(
            launcher)) {
      worldTransform = *launcher->getTransformMatrix();
      Vector3 tmp = worldTransform.Get_Translation();
      worldPos.x = tmp.X;
      worldPos.y = tmp.Y;
      worldPos.z = tmp.Z;
      return;
    }
  }

  Real turretAngle = 0.0f;
  Real turretPitch = 0.0f;
  const AIUpdateInterface *ai = launcher->getAIUpdateInterface();
  WhichTurretType tur =
      ai ? ai->getWhichTurretForWeaponSlot(wslot, &turretAngle, &turretPitch)
         : TURRET_INVALID;
  // CRCDEBUG_LOG(("calcProjectileLaunchPosition(): Turret %d, slot %d, barrel
  // %d for %s", tur, wslot, specificBarrelToUse,
  // DescribeObject(launcher).str()));

  Matrix3D attachTransform(true);
  Coord3D turretRotPos = {0.0f, 0.0f, 0.0f};
  Coord3D turretPitchPos = {0.0f, 0.0f, 0.0f};
  const Drawable *draw = launcher->getDrawable();
  // CRCDEBUG_LOG(("Do we have a drawable? %d", (draw != nullptr)));
  if (!draw || !draw->getProjectileLaunchOffset(
                   wslot, specificBarrelToUse, &attachTransform, tur,
                   &turretRotPos, &turretPitchPos)) {
    // CRCDEBUG_LOG(("ProjectileLaunchPos %d %d not found!",wslot,
    // specificBarrelToUse));
    DEBUG_CRASH(
        ("ProjectileLaunchPos %d %d not found!", wslot, specificBarrelToUse));
    attachTransform.Make_Identity();
    turretRotPos.zero();
    turretPitchPos.zero();
  }
  if (tur != TURRET_INVALID) {
    // The attach transform is the pristine front and center position of the
    // fire point We can't read from the client, so we need to reproduce the
    // actual point that takes turn and pitch into account.
    Matrix3D turnAdjustment(1);
    Matrix3D pitchAdjustment(1);

    // To rotate about a point, move that point to 0,0, rotate, then move it
    // back. Pre rotate will keep the first twist from screwing the angle of the
    // second pitch
    pitchAdjustment.Translate(turretPitchPos.x, turretPitchPos.y,
                              turretPitchPos.z);
    pitchAdjustment.In_Place_Pre_Rotate_Y(-turretPitch);
    pitchAdjustment.Translate(-turretPitchPos.x, -turretPitchPos.y,
                              -turretPitchPos.z);

    turnAdjustment.Translate(turretRotPos.x, turretRotPos.y, turretRotPos.z);
    turnAdjustment.In_Place_Pre_Rotate_Z(turretAngle);
    turnAdjustment.Translate(-turretRotPos.x, -turretRotPos.y, -turretRotPos.z);

#ifdef ALLOW_TEMPORARIES
    attachTransform = turnAdjustment * pitchAdjustment * attachTransform;
#else
    Matrix3D tmp = attachTransform;
    attachTransform.mul(turnAdjustment, pitchAdjustment);
    attachTransform.postMul(tmp);
#endif
  }

  // #if defined(RTS_DEBUG)
  //   Real muzzleHeight = attachTransform.Get_Z_Translation();
  //   DEBUG_ASSERTCRASH( muzzleHeight > 0.001f, ("YOUR TURRET HAS A VERY LOW
  //   PROJECTILE LAUNCH POSITION, BUT FOUND A VALID BONE. DID YOU PICK THE
  //   WRONG ONE? %s", launcher->getTemplate()->getName().str()));
  // #endif

  launcher->convertBonePosToWorldPos(nullptr, &attachTransform, nullptr,
                                     &worldTransform);

  Vector3 tmp = worldTransform.Get_Translation();
  worldPos.x = tmp.X;
  worldPos.y = tmp.Y;
  worldPos.z = tmp.Z;
}

//-------------------------------------------------------------------------------------------------
/*static*/ void Weapon::positionProjectileForLaunch(Object *projectile,
                                                    const Object *launcher,
                                                    WeaponSlotType wslot,
                                                    Int specificBarrelToUse) {
  // CRCDEBUG_LOG(("Weapon::positionProjectileForLaunch() for %s from %s",
  // DescribeObject(projectile).str(), DescribeObject(launcher).str()));

  // if our launch vehicle is gone, destroy ourselves
  if (launcher == nullptr) {
    TheGameLogic->destroyObject(projectile);
    return;
  }

  Matrix3D worldTransform(true);
  Coord3D worldPos;

  Weapon::calcProjectileLaunchPosition(launcher, wslot, specificBarrelToUse,
                                       worldTransform, worldPos);

  projectile->getDrawable()->setDrawableHidden(false);
  projectile->setTransformMatrix(&worldTransform);
  projectile->setPosition(&worldPos);
  projectile->getExperienceTracker()->setExperienceSink(launcher->getID());

  const PhysicsBehavior *launcherPhys = launcher->getPhysics();
  PhysicsBehavior *missilePhys = projectile->getPhysics();
  if (launcherPhys && missilePhys) {
    launcherPhys->transferVelocityTo(missilePhys);
    missilePhys->setIgnoreCollisionsWith(launcher);
  }
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
void Weapon::getFiringLineOfSightOrigin(const Object *source,
                                        Coord3D &origin) const {
  // GS 1-6-03
  //  Sorry, but we have to simplify this.  If we take the actual projectile
  //  launch pos, then that point can change. Take a Ranger with his gun on his
  //  shoulder.  His point is very high so he clears this check and transitions
  //  to attacking.  This puts his gun at waist level and now he fails this
  //  check so he transitions back.  Our height won't change.
  origin.z += source->getGeometryInfo().getMaxHeightAbovePosition();

  /*
          if (TheGxWeapons.tmpl[m_row]->getProjectileTemplate() == nullptr)
          {
                  // note that we want to measure from the top of the collision
                  // shape, not the bottom! (most objects have eyes a lot closer
                  // to their head than their feet. if we have really odd
     critters
                  // with eye-feet, we'll need to change this assumption.)
                  origin.z +=
     source->getGeometryInfo().getMaxHeightAbovePosition();
          }
          else
          {
                  Matrix3D tmp(true);
                  Coord3D launchPos = {0.0f, 0.0f, 0.0f};
                  calcProjectileLaunchPosition(source, TheGxWeapons.wslot[m_row], TheGxWeapons.curBarrel[m_row],
     tmp, launchPos); origin.x += launchPos.x - source->getPosition()->x;
                  origin.y += launchPos.y - source->getPosition()->y;
                  origin.z += launchPos.z - source->getPosition()->z;
          }
  */
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
Bool Weapon::isClearFiringLineOfSightTerrain(const Object *source,
                                             const Object *victim) const {
  Coord3D origin;
  origin = *source->getPosition();
  // CRCDEBUG_LOG(("Weapon::isClearFiringLineOfSightTerrain(Object) for %s",
  // DescribeObject(source).str())); DUMPCOORD3D(&origin);
  getFiringLineOfSightOrigin(source, origin);
  Coord3D victimPos;
  victim->getGeometryInfo().getCenterPosition(*victim->getPosition(),
                                              victimPos);
  // CRCDEBUG_LOG(("Weapon::isClearFiringLineOfSightTerrain() - victimPos is
  // (%g,%g,%g) (%X,%X,%X)", 	victimPos.x, victimPos.y, victimPos.z,
  //	AS_INT(victimPos.x),AS_INT(victimPos.y),AS_INT(victimPos.z)));
  return ThePartitionManager->isClearLineOfSightTerrain(nullptr, origin,
                                                        nullptr, victimPos);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
Bool Weapon::isClearFiringLineOfSightTerrain(const Object *source,
                                             const Coord3D &victimPos) const {
  Coord3D origin;
  origin = *source->getPosition();
  // CRCDEBUG_LOG(("Weapon::isClearFiringLineOfSightTerrain(Coord3D) for %s",
  // DescribeObject(source).str())); DUMPCOORD3D(&origin);
  getFiringLineOfSightOrigin(source, origin);
  return ThePartitionManager->isClearLineOfSightTerrain(nullptr, origin,
                                                        nullptr, victimPos);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
/** Determine whether if source was at goalPos whether it would have clear line
 * of sight. */
Bool Weapon::isClearGoalFiringLineOfSightTerrain(const Object *source,
                                                 const Coord3D &goalPos,
                                                 const Object *victim) const {
  Coord3D origin = goalPos;
  // CRCDEBUG_LOG(("Weapon::isClearGoalFiringLineOfSightTerrain(Object) for %s",
  // DescribeObject(source).str())); DUMPCOORD3D(&origin);
  getFiringLineOfSightOrigin(source, origin);
  Coord3D victimPos;
  victim->getGeometryInfo().getCenterPosition(*victim->getPosition(),
                                              victimPos);
  return ThePartitionManager->isClearLineOfSightTerrain(nullptr, origin,
                                                        nullptr, victimPos);
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------
/** Determine whether if source was at goalPos whether it would have clear line
 * of sight. */
Bool Weapon::isClearGoalFiringLineOfSightTerrain(
    const Object *source, const Coord3D &goalPos,
    const Coord3D &victimPos) const {
  Coord3D origin = goalPos;
  // CRCDEBUG_LOG(("Weapon::isClearGoalFiringLineOfSightTerrain(Coord3D) for
  // %s", DescribeObject(source).str())); DUMPCOORD3D(&origin);
  getFiringLineOfSightOrigin(source, origin);
  // CRCDEBUG_LOG(("Weapon::isClearFiringLineOfSightTerrain() - victimPos is
  // (%g,%g,%g) (%X,%X,%X)", 	victimPos.x, victimPos.y, victimPos.z,
  //	AS_INT(victimPos.x),AS_INT(victimPos.y),AS_INT(victimPos.z)));
  return ThePartitionManager->isClearLineOfSightTerrain(nullptr, origin,
                                                        nullptr, victimPos);
}

//-------------------------------------------------------------------------------------------------
// Kris: Patch 1.01 - November 10, 2003
// This function was added to transfer key weapon stats for Jarmen Kell to and
// from the bike for the sniper attack, so he can share the stats.
//-------------------------------------------------------------------------------------------------
void Weapon::transferNextShotStatsFrom(const Weapon &weapon) {
  TheGxWeapons.whenFire[m_row] = weapon.getPossibleNextShotFrame();
  TheGxWeapons.lastReload[m_row] = weapon.getLastReloadStartedFrame();
  TheGxWeapons.status[m_row] = weapon.getStatus();
  gxTouch();
}

// ------------------------------------------------------------------------------------------------
// ------------------------------------------------------------------------------------------------
void Weapon::crc(Xfer *xfer) {
#ifdef DEBUG_CRC
  AsciiString logString;
  AsciiString tmp;
  Bool doLogging = g_logObjectCRCs;
  if (doLogging) {
    tmp.format("CRC of weapon %s: ", TheGxWeapons.tmpl[m_row]->getName().str());
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  AsciiString tmplName = TheGxWeapons.tmpl[m_row]->getName();
  xfer->xferAsciiString(&tmplName);

  // slot
  xfer->xferUser(&TheGxWeapons.wslot[m_row], sizeof(WeaponSlotType));
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.wslot[m_row] %d ", TheGxWeapons.wslot[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // status
  /*
  xfer->xferUser( &TheGxWeapons.status[m_row], sizeof( WeaponStatus ) );
#ifdef DEBUG_CRC
  if (doLogging)
  {
          tmp.format("TheGxWeapons.status[m_row] %d ", TheGxWeapons.status[m_row]);
          logString.concat(tmp);
  }
#endif // DEBUG_CRC
  */

  // ammo
  xfer->xferUnsignedInt(&TheGxWeapons.ammo[m_row]);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.ammo[m_row] %d ", TheGxWeapons.ammo[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // when can fire again
  xfer->xferUnsignedInt(&TheGxWeapons.whenFire[m_row]);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.whenFire[m_row] %d ", TheGxWeapons.whenFire[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // when pre attack finished
  xfer->xferUnsignedInt(&TheGxWeapons.preAttack[m_row]);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.preAttack[m_row] %d ", TheGxWeapons.preAttack[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // when last reload started
  xfer->xferUnsignedInt(&TheGxWeapons.lastReload[m_row]);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.lastReload[m_row] %d ", TheGxWeapons.lastReload[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // last fire frame
  xfer->xferUnsignedInt(&TheGxWeapons.lastFire[m_row]);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.lastFire[m_row] %d ", TheGxWeapons.lastFire[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // projectile stream object
  xfer->xferObjectID(&TheGxWeapons.projStream[m_row]);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("projectileStreamID %d ", TheGxWeapons.projStream[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // laser object (defunct)
  ObjectID laserIDUnused = INVALID_ID;
  xfer->xferObjectID(&laserIDUnused);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("laserID %d ", laserIDUnused);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // max shot count
  xfer->xferInt(&TheGxWeapons.maxShot[m_row]);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.maxShot[m_row] %d ", TheGxWeapons.maxShot[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // current barrel
  xfer->xferInt(&TheGxWeapons.curBarrel[m_row]);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.curBarrel[m_row] %d ", TheGxWeapons.curBarrel[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // num shots for current barrel
  xfer->xferInt(&TheGxWeapons.numShots[m_row]);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.numShots[m_row] %d ", TheGxWeapons.numShots[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // scatter targets unused
  UnsignedShort scatterCount = TheGxWeapons.scatter[m_row].size();
  xfer->xferUnsignedShort(&scatterCount);
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("scatterCount %d ", scatterCount);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  Int intData;

  std::vector<Int>::const_iterator it;

  for (it = TheGxWeapons.scatter[m_row].begin(); it != TheGxWeapons.scatter[m_row].end();
       ++it) {

    intData = *it;
    xfer->xferInt(&intData);
#ifdef DEBUG_CRC
    if (doLogging) {
      tmp.format("%d ", intData);
      logString.concat(tmp);
    }
#endif // DEBUG_CRC
  }

  // pitch limited
  { Bool b = TheGxWeapons.pitchLimited[m_row] != 0; xfer->xferBool(&b); TheGxWeapons.pitchLimited[m_row] = b; }
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.pitchLimited[m_row] %d ", TheGxWeapons.pitchLimited[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

  // leech weapon range active
  { Bool b = TheGxWeapons.leech[m_row] != 0; xfer->xferBool(&b); TheGxWeapons.leech[m_row] = b; }
#ifdef DEBUG_CRC
  if (doLogging) {
    tmp.format("TheGxWeapons.leech[m_row] %d ", TheGxWeapons.leech[m_row]);
    logString.concat(tmp);
  }
#endif // DEBUG_CRC

#ifdef DEBUG_CRC
  if (doLogging) {
    CRCDEBUG_LOG(("%s", logString.str()));
  }
#endif // DEBUG_CRC
}

// ------------------------------------------------------------------------------------------------
/** Xfer
 * Version Info:
 * 1: Initial version */
// ------------------------------------------------------------------------------------------------
void Weapon::xfer(Xfer *xfer) {
  // version
  const XferVersion currentVersion = 3;
  XferVersion version = currentVersion;
  xfer->xferVersion(&version, currentVersion);

  if (version >= 2) {
    AsciiString tmplName = TheGxWeapons.tmpl[m_row]->getName();
    xfer->xferAsciiString(&tmplName);
    if (xfer->getXferMode() == XFER_LOAD) {
      TheGxWeapons.tmpl[m_row] = TheWeaponStore->findWeaponTemplate(tmplName);
      if (TheGxWeapons.tmpl[m_row] == nullptr)
        throw INI_INVALID_DATA;
    }
  }

  // slot
  xfer->xferUser(&TheGxWeapons.wslot[m_row], sizeof(WeaponSlotType));

  // status
  xfer->xferUser(&TheGxWeapons.status[m_row], sizeof(WeaponStatus));

  // ammo
  xfer->xferUnsignedInt(&TheGxWeapons.ammo[m_row]);

  // when can fire again
  xfer->xferUnsignedInt(&TheGxWeapons.whenFire[m_row]);

  // when pre attack finished
  xfer->xferUnsignedInt(&TheGxWeapons.preAttack[m_row]);

  // when last reload started
  xfer->xferUnsignedInt(&TheGxWeapons.lastReload[m_row]);

  // last fire frame
  xfer->xferUnsignedInt(&TheGxWeapons.lastFire[m_row]);

  // suspendFXFrame, this affects client only
  if (version >= 3)
    xfer->xferUnsignedInt(&TheGxWeapons.suspendFX[m_row]);
  else
    TheGxWeapons.suspendFX[m_row] = 0;

  // projectile stream object
  xfer->xferObjectID(&TheGxWeapons.projStream[m_row]);

  // laser object
  ObjectID laserIDUnused = INVALID_ID;
  xfer->xferObjectID(&laserIDUnused);

  // max shot count
  xfer->xferInt(&TheGxWeapons.maxShot[m_row]);

  // current barrel
  xfer->xferInt(&TheGxWeapons.curBarrel[m_row]);

  // num shots for current barrel
  xfer->xferInt(&TheGxWeapons.numShots[m_row]);

  // scatter targets unused
  UnsignedShort scatterCount = TheGxWeapons.scatter[m_row].size();
  xfer->xferUnsignedShort(&scatterCount);
  Int intData;
  if (xfer->getXferMode() == XFER_SAVE) {
    std::vector<Int>::const_iterator it;

    for (it = TheGxWeapons.scatter[m_row].begin();
         it != TheGxWeapons.scatter[m_row].end(); ++it) {

      intData = *it;
      xfer->xferInt(&intData);
    }

  } else {

    // sanity, the scatter targets must be empty
    TheGxWeapons.scatter[m_row].clear();

    for (UnsignedShort i = 0; i < scatterCount; ++i) {

      xfer->xferInt(&intData);
      TheGxWeapons.scatter[m_row].push_back(intData);
    }
  }

  // pitch limited
  { Bool b = TheGxWeapons.pitchLimited[m_row] != 0; xfer->xferBool(&b); TheGxWeapons.pitchLimited[m_row] = b; }

  // leech weapon range active
  { Bool b = TheGxWeapons.leech[m_row] != 0; xfer->xferBool(&b); TheGxWeapons.leech[m_row] = b; }
}

// ------------------------------------------------------------------------------------------------
/** Load post process */
// ------------------------------------------------------------------------------------------------
void Weapon::loadPostProcess() {
  if (TheGxWeapons.projStream[m_row] != INVALID_ID) {
    Object *projectileStream =
        TheGameLogic->findObjectByID(TheGxWeapons.projStream[m_row]);
    if (projectileStream == nullptr) {
      TheGxWeapons.projStream[m_row] = INVALID_ID;
    }
  }
}

//-------------------------------------------------------------------------------------------------
//-------------------------------------------------------------------------------------------------

//-------------------------------------------------------------------------------------------------
void WeaponBonus::appendBonuses(WeaponBonus &bonus) const {
  for (int f = 0; f < WeaponBonus::FIELD_COUNT; ++f) {
    bonus.m_field[f] += this->m_field[f] - 1.0f;
  }
}

//-------------------------------------------------------------------------------------------------
/*static*/ void WeaponBonusSet::parseWeaponBonusSet(INI *ini,
                                                    void * /*instance*/,
                                                    void *store,
                                                    const void * /*userData*/) {
  WeaponBonusSet *self = (WeaponBonusSet *)store;
  self->parseWeaponBonusSet(ini);
}

//-------------------------------------------------------------------------------------------------
/*static*/ void
WeaponBonusSet::parseWeaponBonusSetPtr(INI *ini, void * /*instance*/,
                                       void *store, const void * /*userData*/) {
  WeaponBonusSet **selfPtr = (WeaponBonusSet **)store;
  (*selfPtr)->parseWeaponBonusSet(ini);
}

//-------------------------------------------------------------------------------------------------
void WeaponBonusSet::parseWeaponBonusSet(INI *ini) {
  WeaponBonusConditionType wb = (WeaponBonusConditionType)INI::scanIndexList(
      ini->getNextToken(), TheWeaponBonusNames);
  WeaponBonus::Field wf = (WeaponBonus::Field)INI::scanIndexList(
      ini->getNextToken(), TheWeaponBonusFieldNames);
  m_bonus[wb].setField(wf, INI::scanPercentToReal(ini->getNextToken()));
}

//-------------------------------------------------------------------------------------------------
void WeaponBonusSet::appendBonuses(WeaponBonusConditionFlags flags,
                                   WeaponBonus &bonus) const {
  if (flags == 0)
    return; // my, that was easy

  for (int i = 0; i < WEAPONBONUSCONDITION_COUNT; ++i) {
    if ((flags & (1 << i)) == 0)
      continue;

    this->m_bonus[i].appendBonuses(bonus);
  }
}
