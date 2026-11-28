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

namespace {

struct PooledModel
{
	RenderObjClass *robj;
	Shadow *shadow;
	DrawableInfo *info;     // rowFade: marks the model as a row for the scene and carries its opacity
};

struct Row
{
	PooledModel m;
	std::string poolKey;
	HAnimClass *anims[3];
	Int state;              // 0 initial, 1 flying, 2 final
	Int frames;
	Bool finalStop, landed;
	const FXList *fxFinal;
	ParticleSystemID trail;
	ParticleSystemID jam;
	std::string jammedFx;
};

std::unordered_map<UnsignedInt, Row> s_rows;
std::map<std::string, std::vector<PooledModel> > s_pool;

std::string poolKeyOf(const char *model, UnsignedInt color, Int shadowType, Real scale)
{
	char buf[64];
	snprintf(buf, sizeof(buf), "|%08x|%d|%g", color, shadowType, scale);
	return std::string(model) + buf;
}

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

void park(PooledModel &m)
{
	if (m.shadow)
		m.shadow->enableShadowInvisible(TRUE);
	if (m.robj && m.robj->Peek_Scene() && W3DDisplay::m_3DScene)
		W3DDisplay::m_3DScene->Remove_Render_Object(m.robj);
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
	else if (r.state < 2 && isAnimationComplete(r.m.robj))
		++r.state;
	HAnimClass *h = r.anims[r.state];
	if (h && (h != r.m.robj->Peek_Animation() || oldState != r.state))
	{
		RenderObjClass::AnimMode mode = modes[r.state];
		if (r.state == 2)
		{
			FXList::doFXPos(r.fxFinal, &pos, &xf, 0, nullptr, 0.0f);
			if (r.finalStop)
				mode = RenderObjClass::ANIM_MODE_MANUAL;
		}
		r.m.robj->Set_Animation(h, 0, mode);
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
		it->second.m.info->m_gxRowAlpha = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
}

void gxRowSpawn(const GXRowSpawn &s)
{
	if (!s.model || !*s.model || !W3DDisplay::m_assetManager || !W3DDisplay::m_3DScene)
		return;
	gxRowEnd(s.key);	// a reused key replaces the old row

	const Real scale = s.tmpl ? s.tmpl->getAssetScale() : 1.0f;
	Row r;
	r.poolKey = poolKeyOf(s.model, s.color, s.shadowType, scale);
	std::vector<PooledModel> &free = s_pool[r.poolKey];
	if (!free.empty())
	{
		r.m = free.back();
		free.pop_back();
	}
	else
	{
		r.m.robj = W3DDisplay::m_assetManager->Create_Render_Obj(s.model, scale, s.color ? (s.color | 0xFF000000) : 0);
		r.m.shadow = nullptr;
		if (!r.m.robj)
			return;
		r.m.info = new DrawableInfo;
		r.m.info->m_gxRow = true;
		if (s.shadowType != SHADOW_NONE && TheW3DShadowManager)
		{
			Shadow::ShadowTypeInfo info;
			info.m_type = (ShadowType)s.shadowType;
			r.m.shadow = TheW3DShadowManager->addShadow(r.m.robj, &info);
		}
	}
	r.m.info->m_gxRowAlpha = 1.0f;
	r.m.robj->Set_User_Data(gxRowFadeOn() ? r.m.info : nullptr);
	if (s.xf)
		r.m.robj->Set_Transform(*s.xf);
	W3DDisplay::m_3DScene->Add_Render_Object(r.m.robj);
	const Coord3D pos = { s.xf ? s.xf->Get_X_Translation() : 0, s.xf ? s.xf->Get_Y_Translation() : 0, s.xf ? s.xf->Get_Z_Translation() : 0 };
	const Bool vis = visibleTo(pos);
	r.m.robj->Set_Hidden(!vis);
	if (r.m.shadow)
		r.m.shadow->enableShadowInvisible(!vis);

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
	s_rows[s.key] = r;
	if (s.xf)
		stepAnim(s_rows[s.key], pos, *s.xf);
}

void gxRowMove(UnsignedInt key, const Matrix3D &xf)
{
	auto it = s_rows.find(key);
	if (it == s_rows.end())
		return;
	Row &r = it->second;
	r.m.robj->Set_Transform(xf);
	const Coord3D pos = { xf.Get_X_Translation(), xf.Get_Y_Translation(), xf.Get_Z_Translation() };
	const Bool vis = visibleTo(pos);
	r.m.robj->Set_Hidden(!vis);
	if (r.m.shadow)
		r.m.shadow->enableShadowInvisible(!vis);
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
		const Matrix3D &xf = r.m.robj->Get_Transform();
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
	r.m.robj->Set_Animation();	// pooled models start from their rest pose
	park(r.m);
	s_pool[r.poolKey].push_back(r.m);
	s_rows.erase(it);
}

void gxRowReset()
{
	while (!s_rows.empty())
		gxRowEnd(s_rows.begin()->first);
	for (auto &kv : s_pool)
		for (PooledModel &m : kv.second)
		{
			if (m.shadow && TheW3DShadowManager)
				TheW3DShadowManager->removeShadow(m.shadow);
			REF_PTR_RELEASE(m.robj);
			delete m.info;
		}
	s_pool.clear();
}
