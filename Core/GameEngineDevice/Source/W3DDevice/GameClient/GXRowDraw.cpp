// GXRowDraw.cpp: see GameClient/GXRowDraw.h. Rows are pooled W3D render objects, no Drawable.
// ponytail: no tick-to-frame interpolation (rows move at logic rate, like the drawables they replace);
// add it here if rows look steppy next to interpolated units.

#include "Common/FileSystem.h"
#include "Common/GlobalData.h"

#include "Common/GameUtility.h"
#include "Common/Player.h"
#include "Common/ThingTemplate.h"
#include "GameClient/ClientRandomValue.h"
#include "GameClient/DrawableInfo.h"
#include "GameClient/FXList.h"
#include "GameClient/GXRowDraw.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/Shadow.h"
#include "GameLogic/PartitionManager.h"
#include "GameLogic/Module/TransitionDamageFX.h"

#include "WW3D2/hanim.h"
#include "WW3D2/hlod.h"
#include "WW3D2/rendobj.h"
#include "W3DDevice/GameClient/W3DAssetManager.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/W3DScene.h"
#include "W3DDevice/GameClient/W3DShadow.h"
#include "W3DDevice/GameClient/Module/W3DModelDraw.h"

#include <map>
#include <string>
#include <unordered_map>
#include <vector>

extern int GLES3_Page_Switches3();

// The shared render-object pool (combat, W3DModelDraw.cpp, robjPool): units, missiles and rows
// return models there and take them back. Weak, so this links without it (then: clone / release).
RenderObjClass *gxRobjTake(const char *model, Real scale, Int hexColor) __attribute__((weak));
void gxRobjGive(RenderObjClass *r, const char *model, Real scale, Int hexColor) __attribute__((weak));

namespace {

struct Row
{
	RenderObjClass *robj;
	Shadow *shadow;
	DrawableInfo info;      // rowFade/rowAlpha: marks the model as a row for the scene and carries its opacity
	std::string model;      // pool key: model, scale, color
	Real scale;
	Int hexColor;
	HAnimClass *anims[3];
	Int state;              // 0 initial, 1 flying, 2 final
	Int frames;
	Bool finalStop, landed;
	const FXList *fxFinal;
	ParticleSystemID trail;
	ParticleSystemID jam;
	std::string jammedFx;
	Int jamBone;            // bone index of jammedFx in the model, 0 = root
	enum { MAX_BONE_SYS = 8 };
	ParticleSystemID boneSys[MAX_BONE_SYS];	// gxRowSpawnTemplate: the default state's particle-system bones
	                                        // (gxRowSpawnHulk: and the damaged/rubble state's)
	Int boneIdx[MAX_BONE_SYS];
	Int boneCount;
};

std::unordered_map<UnsignedInt, Row> s_rows;	// node-based: a row's DrawableInfo address stays put

// the parent of a row's particle system: the row, or one of its model's bones (index > 0)
const Matrix3D &boneXf(const Row &r, Int bone, const Matrix3D &xf)
{
	return bone > 0 ? r.robj->Get_Bone_Transform(bone) : xf;
}

// systems follow the row like systems attached to the Drawable it replaces
// (createAttachedParticleSystemID): its orientation and the between-tick emission spread
ParticleSystemID startSystem(const ParticleSystemTemplate *t, const Matrix3D &xf, Bool shrouded)
{
	ParticleSystem *sys = t && TheParticleSystemManager ? TheParticleSystemManager->createParticleSystem(t) : nullptr;
	if (!sys)
		return INVALID_PARTICLE_SYSTEM_ID;
	sys->gxFollow(xf, shrouded);
	return sys->getSystemID();
}

ParticleSystemID startSystem(const char *name, const Matrix3D &xf, Bool shrouded)
{
	if (!name || !*name || !TheParticleSystemManager)
		return INVALID_PARTICLE_SYSTEM_ID;
	return startSystem(TheParticleSystemManager->findTemplate(name), xf, shrouded);
}

// follow xf; forget the id once the system is gone
void followSystem(ParticleSystemID &id, const Matrix3D &xf, Bool shrouded)
{
	if (id == INVALID_PARTICLE_SYSTEM_ID)
		return;
	ParticleSystem *sys = TheParticleSystemManager->findParticleSystem(id);
	if (sys)
		sys->gxFollow(xf, shrouded);
	else
		id = INVALID_PARTICLE_SYSTEM_ID;
}

void endSystem(ParticleSystemID &id)
{
	if (id != INVALID_PARTICLE_SYSTEM_ID && TheParticleSystemManager)
	{
		ParticleSystem *sys = TheParticleSystemManager->findParticleSystem(id);
		if (sys)
			sys->destroy();	// stops emitting, existing particles fade out
	}
	id = INVALID_PARTICLE_SYSTEM_ID;
}

void releaseAnims(Row &r)
{
	for (int i = 0; i < 3; ++i)
	{
		REF_PTR_RELEASE(r.anims[i]);
		r.anims[i] = nullptr;
	}
}


Bool isAnimationComplete(RenderObjClass *r)
{
	return r->Class_ID() != RenderObjClass::CLASSID_HLOD || ((HLodClass *)r)->Is_Animation_Complete();
}

// debris-style anim states, the same steps as W3DDebrisDraw::doDrawModule
void stepAnim(Row &r, const Coord3D &pos, const Matrix3D &xf)
{
	static const RenderObjClass::AnimMode modes[3] =
		{ RenderObjClass::ANIM_MODE_ONCE, RenderObjClass::ANIM_MODE_LOOP, RenderObjClass::ANIM_MODE_ONCE };
	const Int oldState = r.state;
	if (r.state != 2 && r.landed && r.frames > 3)
		r.state = 2;
	else if (r.state < 2 && isAnimationComplete(r.robj))
		++r.state;
	HAnimClass *h = r.anims[r.state];
	if (h && (h != r.robj->Peek_Animation() || oldState != r.state))
	{
		RenderObjClass::AnimMode mode = modes[r.state];
		if (r.state == 2)
		{
			FXList::doFXPos(r.fxFinal, &pos, &xf, 0, nullptr, 0.0f);
			if (r.finalStop)
				mode = RenderObjClass::ANIM_MODE_MANUAL;
		}
		r.robj->Set_Animation(h, 0, mode);
	}
	++r.frames;
}

Bool visibleTo(const Coord3D &pos)
{
	Player *p = rts::getObservedOrLocalPlayer_Safe();
	return !p || !ThePartitionManager
		|| ThePartitionManager->getShroudStatusForPlayer(p->getPlayerIndex(), &pos) == CELLSHROUD_CLEAR;
}

} // namespace

Bool gxRowDrawOn()
{
	return (GLES3_Page_Switches3() & 8192) != 0;
}

Bool gxRowFadeOn()
{
	extern bool GXW_On();
	// rowFade (see-through pass, any renderer) or rowAlpha (batched, WebGPU only: on WebGL it would
	// fall back to the slow single-mesh fade)
	return (GLES3_Page_Switches3() & 16384) != 0 || ((GLES3_Page_Switches3() & 32768) != 0 && GXW_On());
}

void gxRowAlpha(UnsignedInt key, Real alpha)
{
	auto it = s_rows.find(key);
	if (it != s_rows.end())
		it->second.info.m_gxRowAlpha = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
}

void gxRowSpawn(const GXRowSpawn &s)
{
	if (!s.model || !*s.model || !W3DDisplay::m_assetManager || !W3DDisplay::m_3DScene)
		return;
	gxRowEnd(s.key);	// a reused key replaces the old row

	Row &r = s_rows[s.key];
	r.model = s.model;
	r.scale = s.tmpl ? s.tmpl->getAssetScale() : 1.0f;
	r.hexColor = s.color ? (Int)(s.color | 0xFF000000) : 0;
	r.robj = gxRobjTake ? gxRobjTake(s.model, r.scale, r.hexColor)
		: W3DDisplay::m_assetManager->Create_Render_Obj(s.model, r.scale, r.hexColor);
	if (!r.robj)
	{
		s_rows.erase(s.key);
		return;
	}
	r.shadow = nullptr;
	if (s.shadowType != SHADOW_NONE && TheW3DShadowManager)
	{
		Shadow::ShadowTypeInfo info;
		info.m_type = (ShadowType)s.shadowType;
		r.shadow = TheW3DShadowManager->addShadow(r.robj, &info);
	}
	r.info.m_gxRow = true;
	r.info.m_gxRowAlpha = 1.0f;
	r.robj->Set_User_Data(gxRowFadeOn() ? &r.info : nullptr);
	if (s.xf)
		r.robj->Set_Transform(*s.xf);
	W3DDisplay::m_3DScene->Add_Render_Object(r.robj);
	const Coord3D pos = { s.xf ? s.xf->Get_X_Translation() : 0, s.xf ? s.xf->Get_Y_Translation() : 0, s.xf ? s.xf->Get_Z_Translation() : 0 };
	const Bool vis = visibleTo(pos);
	r.robj->Set_Hidden(!vis);
	if (r.shadow)
		r.shadow->enableShadowInvisible(!vis);

	r.anims[0] = s.animInitial && *s.animInitial ? W3DDisplay::m_assetManager->Get_HAnim(s.animInitial) : nullptr;
	r.anims[1] = s.animFlying && *s.animFlying ? W3DDisplay::m_assetManager->Get_HAnim(s.animFlying) : nullptr;
	const char *fin = s.animFinal;
	r.finalStop = fin && stricmp(fin, "STOP") == 0;
	if (r.finalStop)
		fin = s.animFlying;
	r.anims[2] = fin && *fin ? W3DDisplay::m_assetManager->Get_HAnim(fin) : nullptr;
	r.state = 0; r.frames = 0; r.landed = FALSE;
	r.fxFinal = s.fxFinal;

	r.trail = s.xf ? startSystem(s.trail, *s.xf, !vis) : INVALID_PARTICLE_SYSTEM_ID;
	r.jam = INVALID_PARTICLE_SYSTEM_ID;
	r.jammedFx = s.jammedFx ? s.jammedFx : "";
	r.jamBone = 0;
	r.boneCount = 0;
	if (s.xf)
		stepAnim(r, pos, *s.xf);
}

void gxRowMove(UnsignedInt key, const Matrix3D &xf)
{
	auto it = s_rows.find(key);
	if (it == s_rows.end())
		return;
	Row &r = it->second;
	r.robj->Set_Transform(xf);
	const Coord3D pos = { xf.Get_X_Translation(), xf.Get_Y_Translation(), xf.Get_Z_Translation() };
	const Bool vis = visibleTo(pos);
	r.robj->Set_Hidden(!vis);
	if (r.shadow)
		r.shadow->enableShadowInvisible(!vis);
	followSystem(r.trail, xf, !vis);
	followSystem(r.jam, boneXf(r, r.jamBone, xf), !vis);
	for (Int i = 0; i < r.boneCount; ++i)
		followSystem(r.boneSys[i], boneXf(r, r.boneIdx[i], xf), !vis);
	stepAnim(r, pos, xf);
}

void gxRowFlags(UnsignedInt key, UnsignedInt flags)
{
	auto it = s_rows.find(key);
	if (it == s_rows.end())
		return;
	Row &r = it->second;
	if ((flags & GXROW_JAMMED) && r.jam == INVALID_PARTICLE_SYSTEM_ID)
	{
		const Matrix3D &xf = r.robj->Get_Transform();
		r.jam = startSystem(r.jammedFx.c_str(), boneXf(r, r.jamBone, xf), r.robj->Is_Hidden() != 0);
	}
	else if (!(flags & GXROW_JAMMED))
		endSystem(r.jam);
}

void gxRowLanded(UnsignedInt key)
{
	auto it = s_rows.find(key);
	if (it != s_rows.end())
		it->second.landed = TRUE;
}

void gxRowEnd(UnsignedInt key)
{
	auto it = s_rows.find(key);
	if (it == s_rows.end())
		return;
	Row &r = it->second;
	endSystem(r.trail);
	endSystem(r.jam);
	for (Int i = 0; i < r.boneCount; ++i)
		endSystem(r.boneSys[i]);
	releaseAnims(r);
	if (r.shadow && TheW3DShadowManager)
		TheW3DShadowManager->removeShadow(r.shadow);
	if (r.robj->Peek_Scene() && W3DDisplay::m_3DScene)
		W3DDisplay::m_3DScene->Remove_Render_Object(r.robj);
	r.robj->Set_User_Data(nullptr);
	r.robj->Set_Animation();
	r.robj->Set_Hidden(false);
	if (gxRobjGive)
		gxRobjGive(r.robj, r.model.c_str(), r.scale, r.hexColor);	// shared pool: resets the rest on take
	else
		REF_PTR_RELEASE(r.robj);
	s_rows.erase(it);
}

void gxRowReset()
{
	while (!s_rows.empty())
		gxRowEnd(s_rows.begin()->first);
}

namespace {
const W3DModelDrawModuleData *firstModelDraw(const ThingTemplate *tmpl)
{
	const ModuleInfo &mi = tmpl->getDrawModuleInfo();
	for (Int i = 0; i < (Int)mi.getCount(); ++i)
	{
		const ModuleData *d = mi.getNthData(i);
		const W3DModelDrawModuleData *md = d ? d->getAsW3DModelDrawModuleData() : nullptr;
		if (md)
			return md;
	}
	return nullptr;
}

Int boneIndex(RenderObjClass *robj, const AsciiString &bone)
{
	if (bone.isEmpty() || stricmp(bone.str(), "None") == 0)
		return 0;
	const Int i = robj->Get_Bone_Index(bone.str());
	return i > 0 ? i : 0;
}
} // namespace

namespace {
void addBoneSystem(Row &r, const ParticleSystemTemplate *t, Int bone, const Matrix3D &xf, Bool hidden)
{
	if (!t || r.boneCount >= Row::MAX_BONE_SYS)
		return;
	r.boneIdx[r.boneCount] = bone;
	r.boneSys[r.boneCount] = startSystem(t, boneXf(r, bone, xf), hidden);
	++r.boneCount;
}

Bool spawnTemplate(UnsignedInt key, const ThingTemplate *tmpl, UnsignedInt color, Int shadowType, const Matrix3D &xf,
	const char *exhaust, const W3DModelDrawModuleData **mdOut, const ModelConditionInfo **defOut);
} // namespace

Bool gxRowSpawnTemplate(UnsignedInt key, const ThingTemplate *tmpl, UnsignedInt color, const Matrix3D &xf, const char *exhaust)
{
	return spawnTemplate(key, tmpl, color, -1, xf, exhaust, nullptr, nullptr);
}

Bool gxRowSpawnHulk(UnsignedInt key, const ThingTemplate *tmpl, UnsignedInt color, Int shadowType, const Matrix3D &xf, const char *psys)
{
	const W3DModelDrawModuleData *md = nullptr;
	const ModelConditionInfo *def = nullptr;
	if (!spawnTemplate(key, tmpl, color, shadowType != SHADOW_NONE ? shadowType : -1, xf, psys, &md, &def))
		return FALSE;
	Row &r = s_rows.find(key)->second;
	const Bool hidden = r.robj->Is_Hidden() != 0;

	// the model draw's rubble-state particle-system bones (the default model stays: only its systems)
	ModelConditionFlags rubbleFlags;
	rubbleFlags.set(MODELCONDITION_RUBBLE);
	const ModelConditionInfo *rubble = md->findBestInfo(rubbleFlags);
	if (rubble && rubble != def)
		for (const ParticleSysBoneInfo &b : rubble->m_particleSysBones)
			addBoneSystem(r, b.particleSystemTemplate, boneIndex(r.robj, b.boneName), xf, hidden);

	// TransitionDamageFX: only one state's systems live at a time; a 1 HP husk shows its worst state's
	const ModuleInfo &bi = tmpl->getBehaviorModuleInfo();
	for (Int m = 0; m < (Int)bi.getCount(); ++m)
	{
		if (bi.getNthName(m).compare("TransitionDamageFX") != 0 || !bi.getNthData(m))
			continue;
		const TransitionDamageFXModuleData *td = (const TransitionDamageFXModuleData *)bi.getNthData(m);
		static const BodyDamageType order[3] = { BODY_RUBBLE, BODY_REALLYDAMAGED, BODY_DAMAGED };
		for (Int o = 0; o < 3; ++o)
		{
			Bool any = FALSE;
			for (Int i = 0; i < DAMAGE_MODULE_MAX_FX; ++i)
			{
				const FXDamageParticleSystemInfo &ps = td->m_particleSystem[order[o]][i];
				if (!ps.particleSysTemplate)
					continue;
				any = TRUE;
				Int bone = 0;
				if (ps.locInfo.locType == FX_DAMAGE_LOC_TYPE_BONE)
				{
					if (!ps.locInfo.randomBone)
						bone = boneIndex(r.robj, ps.locInfo.boneName);
					else
					{	// prefix01, prefix02 ... as getPristineBonePositions; one picked with client random
						Int found[32], n = 0;
						for (Int k = 1; k <= 32 && n < 32; ++k)
						{
							AsciiString name;
							name.format("%s%02d", ps.locInfo.boneName.str(), k);
							const Int idx = r.robj->Get_Bone_Index(name.str());
							if (idx > 0)
								found[n++] = idx;
							else if (n > 0)
								break;
						}
						bone = n > 0 ? found[GameClientRandomValue(0, n - 1)] : 0;
					}
				}
				// ponytail: a Loc: offset (no bone) starts at the row's root
				addBoneSystem(r, ps.particleSysTemplate, bone, xf, hidden);
			}
			if (any)
				break;
		}
	}
	return TRUE;
}

namespace {
Bool spawnTemplate(UnsignedInt key, const ThingTemplate *tmpl, UnsignedInt color, Int shadowType, const Matrix3D &xf,
	const char *exhaust, const W3DModelDrawModuleData **mdOut, const ModelConditionInfo **defOut)
{
	const W3DModelDrawModuleData *md = tmpl ? firstModelDraw(tmpl) : nullptr;
	if (!md)
		return FALSE;
	ModelConditionFlags none;
	const ModelConditionInfo *def = md->findBestInfo(none);
	if (!def || def->m_modelName.isEmpty())
		return FALSE;
	ModelConditionFlags jammedFlags;
	jammedFlags.set(MODELCONDITION_JAMMED);
	const ModelConditionInfo *jam = md->findBestInfo(jammedFlags);
	const ParticleSysBoneInfo *jamBone = nullptr;
	if (jam && jam != def)
		for (const ParticleSysBoneInfo &b : jam->m_particleSysBones)
			if (b.particleSystemTemplate)
			{
				jamBone = &b;
				break;
			}

	GXRowSpawn s = {};
	s.key = key;
	s.model = def->m_modelName.str();
	s.tmpl = tmpl;
	s.color = md->m_okToChangeModelColor ? color : 0;
	s.shadowType = shadowType >= 0 ? shadowType : tmpl->getShadowType();
	s.trail = exhaust;
	s.jammedFx = jamBone ? jamBone->particleSystemTemplate->getName().str() : nullptr;
	s.xf = &xf;
	gxRowSpawn(s);

	auto it = s_rows.find(key);
	if (it == s_rows.end())
		return FALSE;
	Row &r = it->second;
	if (jamBone)
		r.jamBone = boneIndex(r.robj, jamBone->boneName);
	const Bool hidden = r.robj->Is_Hidden() != 0;
	for (const ParticleSysBoneInfo &b : def->m_particleSysBones)
		addBoneSystem(r, b.particleSystemTemplate, boneIndex(r.robj, b.boneName), xf, hidden);
	if (mdOut)
		*mdOut = md;
	if (defOut)
		*defOut = def;
	return TRUE;
}
} // namespace
