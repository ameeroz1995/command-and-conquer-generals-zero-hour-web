// GXRowDraw.cpp: see GameClient/GXRowDraw.h. Rows are pooled W3D render objects, no Drawable.
// ponytail: no tick-to-frame interpolation (rows move at logic rate, like the drawables they replace);
// add it here if rows look steppy next to interpolated units.

#include "Common/FileSystem.h"
#include "Common/GlobalData.h"

#include "Common/GameUtility.h"
#include "Common/Player.h"
#include "Common/ThingTemplate.h"
#include "GameClient/DrawableInfo.h"
#include "GameClient/FXList.h"
#include "GameClient/GXRowDraw.h"
#include "GameClient/ParticleSys.h"
#include "GameClient/Shadow.h"
#include "GameLogic/PartitionManager.h"

#include "WW3D2/hanim.h"
#include "WW3D2/hlod.h"
#include "WW3D2/rendobj.h"
#include "W3DDevice/GameClient/W3DAssetManager.h"
#include "W3DDevice/GameClient/W3DDisplay.h"
#include "W3DDevice/GameClient/W3DScene.h"
#include "W3DDevice/GameClient/W3DShadow.h"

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
};

std::unordered_map<UnsignedInt, Row> s_rows;	// node-based: a row's DrawableInfo address stays put

ParticleSystemID startSystem(const char *name, const Coord3D &pos)
{
	if (!name || !*name || !TheParticleSystemManager)
		return INVALID_PARTICLE_SYSTEM_ID;
	const ParticleSystemTemplate *t = TheParticleSystemManager->findTemplate(name);
	ParticleSystem *sys = t ? TheParticleSystemManager->createParticleSystem(t) : nullptr;
	if (!sys)
		return INVALID_PARTICLE_SYSTEM_ID;
	sys->setPosition(&pos);
	return sys->getSystemID();
}

// follow pos; forget the id once the system is gone
void followSystem(ParticleSystemID &id, const Coord3D &pos)
{
	if (id == INVALID_PARTICLE_SYSTEM_ID)
		return;
	ParticleSystem *sys = TheParticleSystemManager->findParticleSystem(id);
	if (sys)
		sys->setPosition(&pos);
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

	r.trail = startSystem(s.trail, pos);
	r.jam = INVALID_PARTICLE_SYSTEM_ID;
	r.jammedFx = s.jammedFx ? s.jammedFx : "";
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
	followSystem(r.trail, pos);
	followSystem(r.jam, pos);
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
		const Coord3D pos = { xf.Get_X_Translation(), xf.Get_Y_Translation(), xf.Get_Z_Translation() };
		r.jam = startSystem(r.jammedFx.c_str(), pos);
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
