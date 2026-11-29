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

/***********************************************************************************************
 ***              C O N F I D E N T I A L  ---  W E S T W O O D  S T U D I O S               ***
 ***********************************************************************************************
 *                                                                                             *
 *                 Project Name : WW3D                                                         *
 *                                                                                             *
 *                     $Archive:: /Commando/Code/ww3d2/animobj.cpp                            $*
 *                                                                                             *
 *                       Author:: Greg_h                                                       *
 *                                                                                             *
 *                     $Modtime:: 12/13/01 6:56p                                              $*
 *                                                                                             *
 *                    $Revision:: 10                                                          $*
 *                                                                                             *
 *---------------------------------------------------------------------------------------------*
 * Functions:                                                                                  *
 *   Animatable3DObjClass::Animatable3DObjClass -- constructor                                 *
 *   Animatable3DObjClass::Animatable3DObjClass -- copy constructor                            *
 *   Animatable3DObjClass::~Animatable3DObjClass -- destructor                                 *
 *   Animatable3DObjClass::operator = -- assignment operator                                   *
 *   Animatable3DObjClass::Release -- Releases any anims being held by this object             *
 *   Animatable3DObjClass::Render -- Update this object for rendering                          *
 *   Animatable3DObjClass::Special_Render -- "special render" function for animatables         *
 *   Animatable3DObjClass::Set_Transform -- sets the transform and marks sub-objects as dirty  *
 *   Animatable3DObjClass::Set_Position -- Sets the position and marks sub-objects as dirty    *
 *   Animatable3DObjClass::Get_Num_Bones -- returns number of bones in this object             *
 *   Animatable3DObjClass::Get_Bone_Name -- returns the name of the given bone                 *
 *   Animatable3DObjClass::Get_Bone_Index -- returns the index of the given bone               *
 *   Animatable3DObjClass::Set_Animation -- set the animation state to "none" (base pose)      *
 *   Animatable3DObjClass::Set_Animation -- Set the animation state to the given anim/frame    *
 *   Animatable3DObjClass::Set_Animation -- set the animation state to a blend of two anims    *
 *   Animatable3DObjClass::Set_Animation -- Set animation state with an anim combo             *
 *   Animatable3DObjClass::Get_Bone_Transform -- return the transform for the given bone       *
 *   Animatable3DObjClass::Get_Bone_Transform -- return the transform for the given bone       *
 *   Animatable3DObjClass::Capture_Bone -- capture the specified bone (override animation)     *
 *   Animatable3DObjClass::Release_Bone -- release the specified bone (allow animation)        *
 *   Animatable3DObjClass::Is_Bone_Captured -- returns whether the specified bone is captured  *
 *   Animatable3DObjClass::Control_Bone -- sets the transform for the bone                     *
 *   Animatable3DObjClass::Update_Sub_Object_Transforms -- recalculate the transforms for our  *
 * - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - */


#include "animobj.h"
#include "gxfmadraw.h"	// web port (fmaDraw)
#include "htree.h"
#include "assetmgr.h"
#include "hanim.h"
#include "hcanim.h"
#include "ww3d.h"
#include "wwmemlog.h"
#include "animatedsoundmgr.h"
#include "rinfo.h"
#include "camera.h"


/***********************************************************************************************
 * Animatable3DObjClass::Animatable3DObjClass -- constructor                                   *
 *                                                                                             *
 * INPUT:                                                                                      *
 * htree_name -- name of the hierarchy tree which defines the "bone" structure for this object *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
Animatable3DObjClass::Animatable3DObjClass(const char * htree_name) :
	IsTreeValid(0),
	CurMotionMode(BASE_POSE)
{
	// Inline struct members can't be initialized in init list for some reason...
  ModeAnim.Motion=nullptr;
	ModeAnim.Frame=0.0f;
	ModeAnim.PrevFrame=0.0f;
	ModeAnim.LastSyncTime=WW3D::Get_Logic_Time_Milliseconds();
	ModeAnim.frameRateMultiplier=1.0;	// 020607 srj -- added
	ModeAnim.animDirection=1.0;	// 020607 srj -- added
	ModeInterp.Motion0=nullptr;
	ModeInterp.Motion1=nullptr;
	ModeInterp.Frame0=0.0f;
	ModeInterp.PrevFrame0=0.0f;
	ModeInterp.PrevFrame1=0.0f;
	ModeInterp.Frame1=0.0f;
	ModeInterp.Percentage=0.0f;
	ModeCombo.AnimCombo=nullptr;

	/*
	** Store a pointer to the htree
	*/
	if (htree_name == nullptr) {
		HTree = nullptr;
	} else if (htree_name[0] == 0) {
		HTree = W3DNEW HTreeClass;
		HTree->Init_Default ();
	} else {
		HTreeClass * source = WW3DAssetManager::Get_Instance()->Get_HTree(htree_name);
		if (source != nullptr) {
			HTree = W3DNEW HTreeClass(*source);
		} else {
			WWDEBUG_SAY(("Unable to find HTree: %s",htree_name));
			HTree = W3DNEW HTreeClass;
			HTree->Init_Default();
		}
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Animatable3DObjClass -- copy constructor                              *
 *                                                                                             *
 * INPUT:                                                                                      *
 * src -- animatable object to copy.                                                           *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
Animatable3DObjClass::Animatable3DObjClass(const Animatable3DObjClass & src) :
	CompositeRenderObjClass(src),
	IsTreeValid(0),
	CurMotionMode(BASE_POSE),
	HTree(nullptr)
{
   // Inline struct members can't be initialized in init list for some reason...
	ModeAnim.Motion=nullptr;
	ModeAnim.Frame=0.0f;
	ModeAnim.PrevFrame=0.0f;
	ModeAnim.LastSyncTime=WW3D::Get_Logic_Time_Milliseconds();
	ModeAnim.frameRateMultiplier=1.0;	// 020607 srj -- added
	ModeAnim.animDirection=1.0;	// 020607 srj -- added
	ModeInterp.Motion0=nullptr;
	ModeInterp.Motion1=nullptr;
	ModeInterp.Frame0=0.0f;
	ModeInterp.PrevFrame0=0.0f;
	ModeInterp.PrevFrame1=0.0f;
	ModeInterp.Frame1=0.0f;
	ModeInterp.Percentage=0.0f;
	ModeCombo.AnimCombo=nullptr;

	*this = src;
}


/***********************************************************************************************
 * Animatable3DObjClass::~Animatable3DObjClass -- destructor                                   *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
Animatable3DObjClass::~Animatable3DObjClass()
{
	Release();

	delete HTree;
}


/***********************************************************************************************
 * Animatable3DObjClass::operator = -- assignment operator                                     *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   3/2/99     GTH : Created.                                                                 *
 *=============================================================================================*/
Animatable3DObjClass & Animatable3DObjClass::operator = (const Animatable3DObjClass & that)
{
	if (&that != this) {
		Release();

		CompositeRenderObjClass::operator = (that);

		IsTreeValid = 0;
		CurMotionMode = BASE_POSE;
		ModeAnim.Motion = nullptr;
		ModeAnim.Frame = 0.0f;
		ModeAnim.PrevFrame = 0.0f;
		ModeAnim.LastSyncTime = WW3D::Get_Logic_Time_Milliseconds();
		ModeAnim.frameRateMultiplier=1.0;	// 020607 srj -- added
		ModeAnim.animDirection=1.0;	// 020607 srj -- added
		ModeInterp.Motion0 = nullptr;
		ModeInterp.Motion1 = nullptr;
		ModeInterp.Frame0 = 0.0f;
		ModeInterp.PrevFrame0 = 0.0f;
		ModeInterp.PrevFrame1 = 0.0f;
		ModeInterp.Frame1 = 0.0f;
		ModeInterp.Percentage = 0.0f;
		ModeCombo.AnimCombo = nullptr;

		delete HTree;
		HTree = W3DNEW HTreeClass(*that.HTree);
	}
	return *this;
}

/***********************************************************************************************
 * Animatable3DObjClass::Release -- Releases any anims being held by this object               *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Release()
{
	switch (CurMotionMode) {

		case BASE_POSE:
			break;

		case SINGLE_ANIM:
			if ( ModeAnim.Motion != nullptr ) {
				ModeAnim.Motion->Release_Ref();
				ModeAnim.Motion = nullptr;
			}
			break;

		case DOUBLE_ANIM:
			if ( ModeInterp.Motion0 != nullptr ) {
				ModeInterp.Motion0->Release_Ref();
				ModeInterp.Motion0 = nullptr;
			}

			if ( ModeInterp.Motion1 != nullptr ) {
				ModeInterp.Motion1->Release_Ref();
				ModeInterp.Motion1 = nullptr;
			}
			break;

		case MULTIPLE_ANIM:
			break;

		default:
			break;
	}
}

/***********************************************************************************************
 * Animatable3DObjClass::Render -- Update this object for rendering                            *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Render(RenderInfoClass & rinfo)
{
	if (HTree == nullptr) return;

	if (Is_Not_Hidden_At_All() == false) {
		return;
	}

	// boneWorker: the worker already brought the bones to this frame (or found them not due)
	if (GxBonesFrame == WW3D::Get_Frame_Count() && Is_Hierarchy_Valid() && !Are_Sub_Object_Transforms_Dirty()) {
		return;
	}
	if (gxBonesDue(rinfo.Camera.Get_Position())) {
		Update_Sub_Object_Transforms();
	}
}

// Whether the bones must be updated for this drawn frame: always when the hierarchy is invalid;
// for single animations every frame (the animation clock moves).
bool Animatable3DObjClass::gxBonesDue(const Vector3 & camPos)
{
	if (!Is_Hierarchy_Valid() || Are_Sub_Object_Transforms_Dirty()) {
		return true;
	}
	if (CurMotionMode != SINGLE_ANIM || ModeAnim.AnimMode == ANIM_MODE_MANUAL) {
		return false;
	}
	// animStagger (second switch word bit 23, drawing only): a unit that has not moved and is
	// small on screen advances its animation every 2nd drawn frame; the animation clock still
	// runs, so the next update catches up the full time.
	extern int GLES3_Page_Switches2();
	if (GLES3_Page_Switches2() & 8388608) {
		const SphereClass & s = CachedBoundingSphere;
		const Vector3 d = s.Center - camPos;
		const float r = s.Radius * 50.0f;		// staggered when radius/distance < 1/50
		if (r * r < d.Length2() && ((WW3D::Get_Frame_Count() + ((unsigned)(size_t)this >> 6)) & 1)) {
			return false;
		}
	}
	return true;
}

bool Animatable3DObjClass::gxHasSounds() const
{
	switch (CurMotionMode) {
		case SINGLE_ANIM:
			return ModeAnim.Motion && ModeAnim.Motion->Has_Embedded_Sounds();
		case DOUBLE_ANIM:
			return (ModeInterp.Motion0 && ModeInterp.Motion0->Has_Embedded_Sounds()) ||
				(ModeInterp.Motion1 && ModeInterp.Motion1->Has_Embedded_Sounds());
		case MULTIPLE_ANIM:
			for (int i = 0; i < ModeCombo.AnimCombo->Get_Num_Anims(); i++) {
				HAnimClass * m = ModeCombo.AnimCombo->Peek_Motion(i);
				if (m && m->Has_Embedded_Sounds()) return true;
			}
			return false;
		default:
			return false;
	}
}

// Worker thread. Sounds are main-thread only, so an object whose animation plays sounds is left to
// Render. Writes only this object's own tree (its bones and its sub-objects' transforms).
void Animatable3DObjClass::gxPrepareBones(const Vector3 & camPos)
{
	if (HTree == nullptr || Is_Not_Hidden_At_All() == false || gxHasSounds()) {
		return;
	}
	if (gxBonesDue(camPos)) {
		Update_Sub_Object_Transforms();
	}
	GxBonesFrame = WW3D::Get_Frame_Count();
}

// Worker threads for drawing-side animation work (mt build). gxAnimNoCache makes animation decode
// on a worker skip the shared caches (motchan.cpp), so the game logic's own bone lookups never see
// a worker's writes. ponytail: one pthread per job kind, plain mutex + condition variable; the main
// thread also takes jobs when it arrives at the join, so it waits at most for one object.
extern int GLES3_Page_Switches3();
extern thread_local bool gxAnimNoCache;
#ifdef __EMSCRIPTEN_PTHREADS__
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <vector>
struct GxWorker {
	void (*task)() = nullptr;
	std::mutex m;
	std::condition_variable cv;
	unsigned gen = 0, done = 0;
	bool pending = false, started = false;
	static void loop(GxWorker * w)
	{
		gxAnimNoCache = true;
		g_gxFmaDraw = true;	// web port (fmaDraw): these workers only draw (bones, particles; gxfmadraw.h)
		unsigned seen = 0;
		for (;;) {
			void (*t)();
			{
				std::unique_lock<std::mutex> lock(w->m);
				w->cv.wait(lock, [&] { return w->gen != seen; });
				seen = w->gen;
				t = w->task;
			}
			t();
			{
				std::lock_guard<std::mutex> lock(w->m);
				w->done = seen;
			}
			w->cv.notify_all();
		}
	}
	void start(void (*t)())
	{
		warm();
		{
			std::lock_guard<std::mutex> lock(m);
			task = t;
			++gen;
		}
		pending = true;
		cv.notify_all();
	}
	void warm()		// spawn the thread now (a pthread start can take ~100 ms), not mid-battle
	{
		if (!started) {
			std::thread(loop, this).detach();
			started = true;
		}
	}
	bool join()		// main thread: help, then wait for the worker's last job; false if nothing ran
	{
		if (!pending) return false;
		task();
		std::unique_lock<std::mutex> lock(m);
		cv.wait(lock, [&] { return done == gen; });
		pending = false;
		return true;
	}
};
static GxWorker s_gxWorkers[3];	// 0 boneWorker, 1 boneAhead, 2 particleWorker (ParticleSys.cpp)
#define GX_HAVE_WORKERS 1
#endif

// For other files (ParticleSys.cpp): run a job on worker slot 'slot' / wait for it. Without
// pthreads gxWorkersAvailable() is false and callers keep their own path.
#ifdef GX_HAVE_WORKERS
bool gxWorkersAvailable() { return true; }
void gxWorkerStart(int slot, void (*task)()) { s_gxWorkers[slot].start(task); }
bool gxWorkerJoin(int slot) { return s_gxWorkers[slot].join(); }
#else
bool gxWorkersAvailable() { return false; }
void gxWorkerStart(int, void (*task)()) { task(); }
bool gxWorkerJoin(int) { return false; }
#endif

// boneWorker (third switch word bit 17): the visible objects (a reference held so none can go
// away) get their bones on the worker while the main thread draws the terrain. The game logic is
// not running during the draw.
static std::vector<Animatable3DObjClass *> s_gxBoneJobs;
static Vector3 s_gxBoneCam;
#ifdef GX_HAVE_WORKERS
static std::atomic<size_t> s_gxBoneNext(0);
static void gxBoneDrain()
{
	for (size_t i; (i = s_gxBoneNext.fetch_add(1)) < s_gxBoneJobs.size();) {
		s_gxBoneJobs[i]->gxPrepareBones(s_gxBoneCam);
	}
}
bool gxBoneWorkerOn() { return (GLES3_Page_Switches3() & 131072) != 0; }
#else
bool gxBoneWorkerOn() { return false; }
#endif

void gxBoneWorkerAdd(RenderObjClass * robj)
{
	robj->Add_Ref();
	s_gxBoneJobs.push_back(static_cast<Animatable3DObjClass *>(robj));
}

void gxBoneWorkerStart(const Vector3 & camPos)
{
#ifdef GX_HAVE_WORKERS
	if (s_gxBoneJobs.empty()) return;
	s_gxBoneCam = camPos;
	s_gxBoneNext = 0;
	s_gxWorkers[0].start(gxBoneDrain);
#endif
}

void gxBoneWorkerJoin()
{
#ifdef GX_HAVE_WORKERS
	s_gxWorkers[0].join();
#endif
	for (size_t i = 0; i < s_gxBoneJobs.size(); i++) {
		s_gxBoneJobs[i]->Release_Ref();
	}
	s_gxBoneJobs.clear();
}

// boneAhead (third switch word bit 23): at the end of frame N's object draw each visible unit
// playing one compressed animation is snapshotted (the animation held by a reference, its next
// frame predicted from the last step). The worker decodes the per-bone translation / rotation /
// visibility while the game logic runs frame N+1; frame N+1's draw builds the bone hierarchy from
// them if the unit still plays that animation (else it decodes as before). The worker reads only
// the animation data; the unit itself is not touched. One frame of animation lag at most.
struct GxAheadJob { HAnimClass * motion; float frame; int pivots; int treePivots; size_t pose; };
struct GxPivotPose { Vector3 t; Quaternion q; bool vis; };
static std::vector<GxAheadJob> s_gxAheadJobs;
static std::vector<GxPivotPose> s_gxAheadPose;
static unsigned s_gxAheadGen = 1;
static bool s_gxAheadReady = false;		// main thread: the worker finished this generation
#ifdef GX_HAVE_WORKERS
static std::atomic<size_t> s_gxAheadNext(0);
static void gxAheadDrain()
{
	for (size_t i; (i = s_gxAheadNext.fetch_add(1)) < s_gxAheadJobs.size();) {
		const GxAheadJob & j = s_gxAheadJobs[i];
		GxPivotPose * p = &s_gxAheadPose[j.pose];
		for (int piv = 1; piv < j.pivots; piv++, p++) {
			j.motion->Get_Translation(p->t, piv, j.frame);
			j.motion->Get_Orientation(p->q, piv, j.frame);
			p->vis = j.motion->Get_Visibility(piv, j.frame);
		}
	}
}
#endif

static bool gxAheadOn()
{
#ifdef GX_HAVE_WORKERS
	return (GLES3_Page_Switches3() & 8388608) != 0;
#else
	return false;
#endif
}

bool gxBoneAheadWanted() { return gxAheadOn() || !s_gxAheadJobs.empty(); }

void gxBoneAheadJoin()
{
#ifdef GX_HAVE_WORKERS
	// called at the start of every scene draw, so the first one (the menu) spawns the worker threads
	// any of the worker switches (bits 17, 23, 24) will use
	static bool warmed = false;
	if (!warmed && (GLES3_Page_Switches3() & (131072 | 8388608 | 16777216))) {
		for (int i = 0; i < 3; i++) s_gxWorkers[i].warm();
		warmed = true;
	}
	if (s_gxWorkers[1].join()) {
		s_gxAheadReady = true;
	}
#endif
}

void gxBoneAheadSnapshot(RenderObjClass * const * objs, int count)
{
	gxBoneAheadJoin();
	for (size_t i = 0; i < s_gxAheadJobs.size(); i++) {
		s_gxAheadJobs[i].motion->Release_Ref();
	}
	s_gxAheadJobs.clear();
	s_gxAheadReady = false;
	++s_gxAheadGen;
	if (!gxAheadOn()) return;
	size_t pose = 0;
	for (int i = 0; i < count; i++) {
		static_cast<Animatable3DObjClass *>(objs[i])->gxAheadQueue(pose);
	}
	if (s_gxAheadJobs.empty()) return;
	if (s_gxAheadPose.size() < pose) s_gxAheadPose.resize(pose);
#ifdef GX_HAVE_WORKERS
	s_gxAheadNext = 0;
	s_gxWorkers[1].start(gxAheadDrain);
#endif
}

// main thread, from gxBoneAheadSnapshot
void Animatable3DObjClass::gxAheadQueue(size_t & pose)
{
	if (HTree == nullptr || CurMotionMode != SINGLE_ANIM || ModeAnim.AnimMode == ANIM_MODE_MANUAL ||
		ModeAnim.Motion == nullptr || gxHasSounds() || dynamic_cast<HCompressedAnimClass *>(ModeAnim.Motion) == nullptr) {
		return;
	}
	HAnimClass * m = ModeAnim.Motion;
	const float nf = (float)m->Get_Num_Frames();
	float step = ModeAnim.Frame - ModeAnim.PrevFrame;
	const bool backwards = ModeAnim.AnimMode == ANIM_MODE_LOOP_BACKWARDS || ModeAnim.AnimMode == ANIM_MODE_ONCE_BACKWARDS;
	if (backwards ? step > 0.0f : step < 0.0f) step = 0.0f;		// it wrapped last frame: no estimate, repeat the frame
	float f = ModeAnim.Frame + step;
	if (f >= nf - 1.0f) f = (ModeAnim.AnimMode == ANIM_MODE_LOOP && f >= nf) ? f - nf : (ModeAnim.AnimMode == ANIM_MODE_LOOP ? f : nf - 1.0f);
	if (f < 0.0f) f = ModeAnim.AnimMode == ANIM_MODE_LOOP_BACKWARDS ? f + nf : 0.0f;
	GxAheadJob j;
	j.motion = m;
	j.frame = f;
	j.treePivots = HTree->Num_Pivots();
	j.pivots = m->Get_Num_Pivots() < j.treePivots ? m->Get_Num_Pivots() : j.treePivots;
	j.pose = pose;
	if (j.pivots < 2) return;
	m->Add_Ref();
	GxAheadIdx = (int)s_gxAheadJobs.size();
	GxAheadGen = s_gxAheadGen;
	pose += j.pivots - 1;
	s_gxAheadJobs.push_back(j);
}

// main thread, Update_Sub_Object_Transforms (SINGLE_ANIM): the worker's pose if it is for this
// animation and finished
bool Animatable3DObjClass::gxAheadApply()
{
	if (!s_gxAheadReady || GxAheadGen != s_gxAheadGen) return false;
	const GxAheadJob & j = s_gxAheadJobs[GxAheadIdx];
	if (j.motion != ModeAnim.Motion || j.treePivots != HTree->Num_Pivots()) return false;
	HTree->gxAnimUpdateFromPose(Transform, &s_gxAheadPose[j.pose].t, &s_gxAheadPose[j.pose].q, &s_gxAheadPose[j.pose].vis,
		sizeof(GxPivotPose), j.pivots);
	Set_Hierarchy_Valid(true);
	return true;
}


/***********************************************************************************************
 * Animatable3DObjClass::Special_Render -- "special render" function for animatables           *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/10/98   GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Special_Render(SpecialRenderInfoClass & rinfo)
{
	if (HTree == nullptr) return;

	//
	// Force the hierarchy to be recalculated for single animations.
	//
	const bool isSingleAnim = CurMotionMode == SINGLE_ANIM && ModeAnim.AnimMode != ANIM_MODE_MANUAL;

	if (isSingleAnim || !Is_Hierarchy_Valid()) {
		Update_Sub_Object_Transforms();
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Set_Transform -- sets the transform and marks sub-objects as dirty    *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   3/2/99     GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Set_Transform(const Matrix3D &m)
{
	CompositeRenderObjClass::Set_Transform(m);
	Set_Hierarchy_Valid(false);
}


/***********************************************************************************************
 * Animatable3DObjClass::Set_Position -- Sets the position and marks sub-objects as dirty      *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   3/2/99     GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Set_Position(const Vector3 &v)
{
	CompositeRenderObjClass::Set_Position(v);
	Set_Hierarchy_Valid(false);
}


/***********************************************************************************************
 * Animatable3DObjClass::Get_Num_Bones -- returns number of bones in this object               *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   3/2/99     GTH : Created.                                                                 *
 *=============================================================================================*/
int Animatable3DObjClass::Get_Num_Bones()
{
	if (HTree) {
		return HTree->Num_Pivots();
	} else {
		return 1;
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Get_Bone_Name -- returns the name of the given bone                   *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   3/2/99     GTH : Created.                                                                 *
 *=============================================================================================*/
const char * Animatable3DObjClass::Get_Bone_Name(int bone_index)
{
	if (HTree) {
		return HTree->Get_Bone_Name(bone_index);
	} else {
		return "RootTransform";
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Get_Bone_Index -- returns the index of the given bone                 *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   3/2/99     GTH : Created.                                                                 *
 *=============================================================================================*/
int Animatable3DObjClass::Get_Bone_Index(const char * bonename)
{
	if (HTree) {
		return HTree->Get_Bone_Index(bonename);
	} else {
		return 0;
	}
}



/***********************************************************************************************
 * Animatable3DObjClass::Set_Animation -- set the animation state to "none" (base pose)        *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Set_Animation()
{
	Release();
	CurMotionMode = BASE_POSE;
	Set_Hierarchy_Valid(false);
}


/***********************************************************************************************
 * Animatable3DObjClass::Set_Animation -- Set the animation state to the given anim/frame      *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Set_Animation(HAnimClass * motion, float frame, int mode)
{

	if ( motion ) {
		// Add_Ref before we remove, in case it is the same one.
		motion->Add_Ref();
		Release();
		CurMotionMode = SINGLE_ANIM;
		ModeAnim.Motion = motion;
		ModeAnim.PrevFrame = ModeAnim.Frame;
		ModeAnim.Frame = frame;
		ModeAnim.LastSyncTime = WW3D::Get_Logic_Time_Milliseconds();
		ModeAnim.frameRateMultiplier=1.0;	// 020607 srj -- added
		ModeAnim.animDirection=1.0;	// 020607 srj -- added

		ModeAnim.AnimMode = mode;

		if (mode < ANIM_MODE_LOOP_BACKWARDS)
			ModeAnim.animDirection = 1.0f;	//assume playing forwards
		else
			ModeAnim.animDirection = -1.0f;	//reverse animation playback

		const char* sound_name = AnimatedSoundMgrClass::Get_Embedded_Sound_Name(motion);
		if (sound_name) {
			int bone_index = Get_Bone_Index(sound_name);
			motion->Set_Embedded_Sound_Bone_Index(bone_index);
		}
	} else {
		CurMotionMode = BASE_POSE;
		Release();
	}

	Set_Hierarchy_Valid(false);
}

/***********************************************************************************************
 * Animatable3DObjClass::Set_Animation -- set the animation state to a blend of two anims      *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Set_Animation
(
	HAnimClass * motion0,
	float frame0,
	HAnimClass * motion1,
	float frame1,
	float percentage
)
{
	Release();

	CurMotionMode = DOUBLE_ANIM;
	ModeInterp.Motion0 = motion0;
	ModeInterp.Motion1 = motion1;
	ModeInterp.PrevFrame0 = ModeInterp.Frame0;
	ModeInterp.PrevFrame1 = ModeInterp.Frame1;
	ModeInterp.Frame0 = frame0;
	ModeInterp.Frame1 = frame1;
	ModeInterp.Percentage = percentage;
	Set_Hierarchy_Valid(false);

	if ( ModeInterp.Motion0 != nullptr ) {
		ModeInterp.Motion0->Add_Ref();
		const char* sound_name = AnimatedSoundMgrClass::Get_Embedded_Sound_Name(motion0);
		if (sound_name) {
			int bone_index = Get_Bone_Index(sound_name);
			motion0->Set_Embedded_Sound_Bone_Index(bone_index);
		}
	}

	if ( ModeInterp.Motion1 != nullptr ) {
		ModeInterp.Motion1->Add_Ref();
		const char* sound_name = AnimatedSoundMgrClass::Get_Embedded_Sound_Name(motion1);
		if (sound_name) {
			int bone_index = Get_Bone_Index(sound_name);
			motion1->Set_Embedded_Sound_Bone_Index(bone_index);
		}
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Set_Animation -- Set animation state with an anim combo               *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Set_Animation
(
	HAnimComboClass * anim_combo
)
{
	Release();

	CurMotionMode = MULTIPLE_ANIM;
	ModeCombo.AnimCombo = anim_combo;
	Set_Hierarchy_Valid(false);

	if (anim_combo) {
		int count = anim_combo->Get_Num_Anims();
		for (int index = 0; index < count; index ++) {
			HAnimClass *motion = anim_combo->Peek_Motion(index);

			const char* sound_name = AnimatedSoundMgrClass::Get_Embedded_Sound_Name(motion);
			if (sound_name) {
				int bone_index = Get_Bone_Index(sound_name);
				motion->Set_Embedded_Sound_Bone_Index(bone_index);
			}
		}
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Peek_Animation													                 *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
HAnimClass *	Animatable3DObjClass::Peek_Animation()
{
	if ( CurMotionMode == SINGLE_ANIM ) {
		return ModeAnim.Motion;
	} else {
		return nullptr;
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Get_Bone_Transform -- return the transform for the given bone         *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
const Matrix3D &	Animatable3DObjClass::Get_Bone_Transform(const char * bonename)
{
	if (HTree) {
		WWASSERT(HTree);
		WWASSERT(bonename);

		int idx = HTree->Get_Bone_Index(bonename);
		return Get_Bone_Transform(idx);
	} else {
		return Get_Transform();
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Get_Bone_Transform -- return the transform for the given bone         *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
const Matrix3D &	Animatable3DObjClass::Get_Bone_Transform(int boneindex)
{
	Validate_Transform();

	if (HTree) {
		/*
		** If our hierarchy isn't valid, we just need to evaluate our animation
		** state.
		*/
		if (!Is_Hierarchy_Valid()) {
			Update_Sub_Object_Transforms();
		}

		return HTree->Get_Transform(boneindex);
	} else {
		return Transform;
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Capture_Bone -- capture the specified bone (override animation)       *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   3/2/99     GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Capture_Bone(int boneindex)
{
	if (HTree) {
		HTree->Capture_Bone(boneindex);
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Release_Bone -- release the specified bone (allow animation)          *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   3/2/99     GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Release_Bone(int boneindex)
{
	if (HTree) {
		HTree->Release_Bone(boneindex);
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Is_Bone_Captured -- returns whether the specified bone is captured    *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   3/2/99     GTH : Created.                                                                 *
 *=============================================================================================*/
bool Animatable3DObjClass::Is_Bone_Captured(int boneindex) const
{
	if (HTree) {
		return HTree->Is_Bone_Captured(boneindex);
	} else {
		return false;
	}
}


/***********************************************************************************************
 * Animatable3DObjClass::Control_Bone -- sets the transform for the bone                       *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   3/2/99     GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Control_Bone(int bindex,const Matrix3D & objtm,bool world_space_translation)
{
#ifdef WWDEBUG
	for (int j=0; j<3; j++) {
		for (int i=0; i<4; i++) {
			WWASSERT(WWMath::Is_Valid_Float(objtm[j][i]));
		}
	}
#endif

	if (HTree) {
		HTree->Control_Bone(bindex,objtm,world_space_translation);
		Set_Hierarchy_Valid(false);
	}
}

/***********************************************************************************************
 * Animatable3DObjClass::Update_Sub_Object_Transforms -- recalculate the transforms for our su *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   12/8/98    GTH : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Update_Sub_Object_Transforms()
{
	/*
	** The RenderObj implementation will cause our 'container'
	** to update if we are not valid yet
	*/
	CompositeRenderObjClass::Update_Sub_Object_Transforms();

	/*
	** Update the transforms
	*/
	switch (CurMotionMode) {

		case BASE_POSE:
			Base_Update(Transform);
			break;

		case SINGLE_ANIM:

			if ( ModeAnim.AnimMode != ANIM_MODE_MANUAL ) {
				Single_Anim_Progress();
			}
			if (!gxAheadApply()) {	// boneAhead: the worker's pose for this frame, if there is one
				Anim_Update(Transform,ModeAnim.Motion,ModeAnim.Frame);
			}

			/*
			**	Play any sounds that are triggered by this frame of animation
			*/
			if ( ModeAnim.Motion->Has_Embedded_Sounds() ) {
				ModeAnim.PrevFrame = AnimatedSoundMgrClass::Trigger_Sound(ModeAnim.Motion, ModeAnim.PrevFrame, ModeAnim.Frame, HTree->Get_Transform(ModeAnim.Motion->Get_Embedded_Sound_Bone_Index()));
			}
			break;

		case DOUBLE_ANIM:
			Blend_Update(Transform,ModeInterp.Motion0,ModeInterp.Frame0,
				ModeInterp.Motion1,ModeInterp.Frame1,ModeInterp.Percentage);

			/*
			**	Play any sounds that are triggered by this frame of animation
			*/
			if ( ModeInterp.Motion0->Has_Embedded_Sounds() ) {
				ModeInterp.PrevFrame0 = AnimatedSoundMgrClass::Trigger_Sound(ModeInterp.Motion0, ModeInterp.PrevFrame0, ModeInterp.Frame0, HTree->Get_Transform(ModeInterp.Motion0->Get_Embedded_Sound_Bone_Index()));
			}

			if ( ModeInterp.Motion1->Has_Embedded_Sounds() ) {
				ModeInterp.PrevFrame1 = AnimatedSoundMgrClass::Trigger_Sound(ModeInterp.Motion1, ModeInterp.PrevFrame1, ModeInterp.Frame1, HTree->Get_Transform(ModeInterp.Motion1->Get_Embedded_Sound_Bone_Index()));
			}

			break;

		case MULTIPLE_ANIM:
		{
			Combo_Update(Transform,ModeCombo.AnimCombo);

			/*
			**	Play any sounds that are triggered by this frame of animation
			*/
			int count = ModeCombo.AnimCombo->Get_Num_Anims();
			for (int index = 0; index < count; index ++) {
				HAnimClass *motion = ModeCombo.AnimCombo->Peek_Motion(index);

				if ( motion != nullptr && motion->Has_Embedded_Sounds() ) {
					float prev_frame = AnimatedSoundMgrClass::Trigger_Sound(motion, ModeCombo.AnimCombo->Get_Prev_Frame(index),
																				ModeCombo.AnimCombo->Get_Frame(index), HTree->Get_Transform(motion->Get_Embedded_Sound_Bone_Index()));
					ModeCombo.AnimCombo->Set_Prev_Frame(index, prev_frame);
				}

			}
			break;
		}

		default:
			break;
	}
	Set_Hierarchy_Valid(true);
}


/***********************************************************************************************
 * Animatable3DObjClass::Simple_Evaluate_Bone -- If the animation is 'single', evaluate the    *
 *																	given pivot and return its transform.		  *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   04/13/2000    PDS : Created.                                                              *
 *=============================================================================================*/
bool Animatable3DObjClass::Simple_Evaluate_Bone(int boneindex, Matrix3D *tm) const
{
	bool retval = false;

	//
	//	Only do this for simple animations
	//
	if (	CurMotionMode == NONE ||
			CurMotionMode == BASE_POSE ||
			CurMotionMode == SINGLE_ANIM)
	{
		//
		//	Determine which frame we should be on, then use this
		// information to determine the bone's transform.
		//
		float curr_frame = Compute_Current_Frame ();
		retval = Simple_Evaluate_Bone (boneindex, curr_frame, tm);

	} else {

		const_cast <Animatable3DObjClass *>(this)->Update_Sub_Object_Transforms();
		*tm = HTree->Get_Transform(boneindex);

	}

	return retval;
}


/***********************************************************************************************
 * Animatable3DObjClass::Simple_Evaluate_Bone -- If the animation is 'single', evaluate the    *
 *																	given pivot and return its transform.		  *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:                                                                                   *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   04/13/2000    PDS : Created.                                                                *
 *=============================================================================================*/
bool Animatable3DObjClass::Simple_Evaluate_Bone(int boneindex, float frame, Matrix3D *tm) const
{
	bool retval = false;

	//
	//	Only do this for simple animations
	//
	if (HTree != nullptr) {

		if (CurMotionMode == SINGLE_ANIM) {
			retval = HTree->Simple_Evaluate_Pivot (ModeAnim.Motion, boneindex, frame, Get_Transform (), tm);
		} else if (CurMotionMode == NONE || CurMotionMode == BASE_POSE) {
			retval = HTree->Simple_Evaluate_Pivot (boneindex, Get_Transform (), tm);
		} else {
			*tm = Transform;
		}

	} else {
		*tm = Transform;
	}

	return retval;
}


/***********************************************************************************************
 * Animatable3DObjClass::Compute_Current_Frame -- Returns the animation frame for the next rend*
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS: Only works for Single and CSingle!                                                *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   04/13/2000    PDS : Created.                                                              *
 *=============================================================================================*/
float Animatable3DObjClass::Compute_Current_Frame(float *newDirection) const
{
	float frame = 0;
	float direction = ModeAnim.animDirection;

	switch (CurMotionMode)
	{
		case SINGLE_ANIM:
		{
			frame = ModeAnim.Frame;

			if (ModeAnim.AnimMode != ANIM_MODE_MANUAL) {
				//
				//	Compute the current frame based on elapsed time.
				//	TheSuperHackers @info Is using elapsed time because frame computation is not guaranteed to be called every render frame!
				//
				// TheSuperHackers @tweak The animation render update is now decoupled from the logic step.
				const float syncMilliseconds = WW3D::Get_Logic_Time_Milliseconds() - ModeAnim.LastSyncTime;
				const float animMilliseconds = ModeAnim.Motion->Get_Frame_Rate() * ModeAnim.frameRateMultiplier * ModeAnim.animDirection * syncMilliseconds;
				const float animSeconds = animMilliseconds * 0.001f;
				frame += animSeconds;

				//
				//	Wrap the frame
				//
				const int numFrames = ModeAnim.Motion->Get_Num_Frames() - 1;

				switch (ModeAnim.AnimMode)
				{
					case ANIM_MODE_ONCE:
						if (frame >= numFrames) {
							frame = numFrames;
						}
						break;
					case ANIM_MODE_LOOP:
						if ( frame >= numFrames ) {
							frame -= numFrames;
							// If it is still too far out, reset
							if ( frame >= numFrames ) {
								frame = 0;
							}
						}
						break;
					case ANIM_MODE_ONCE_BACKWARDS:	//play animation one time but backwards
						if (frame < 0) {
							frame = 0;
						}
						break;
					case ANIM_MODE_LOOP_BACKWARDS:	//play animation backwards in a loop
						if ( frame < 0 ) {
							frame += numFrames;
							// If it is still too far out, reset
							if ( frame < 0 ) {
								frame = numFrames;
							}
						}
						break;
					case ANIM_MODE_LOOP_PINGPONG:
						if (ModeAnim.animDirection >= 1.0f)
						{	//playing forwards, reverse direction
							if (frame >= numFrames)
							{	//step backwards in animation by excess time
								frame = numFrames * 2 - frame;
								// If it is still too far out, reset
								if ( frame >= numFrames - 1 )
									frame = numFrames;
								direction = ModeAnim.animDirection * -1.0f;
							}
						}
						else
						{	//playing backwards, reverse direction
							if (frame < 0)
							{	//step forwards in animation by excess time
								frame = -frame;
								// If it is still too far out, reset
								if ( frame >= numFrames )
										frame = 0;
								direction = ModeAnim.animDirection * -1.0f;
							}
						}
						break;
				}
			}
		}
		break;
	}

	if (newDirection)
		*newDirection = direction;
	return frame;
}

/***********************************************************************************************
 * Animatable3DObjClass::Single_Anim_Progress -- progress anims for loop and once               *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS:  Only works for Single and CSingle                                                *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   10/26/99    BMG : Created.                                                                 *
 *=============================================================================================*/
void Animatable3DObjClass::Single_Anim_Progress ()
{
	//
	//	Update the current frame (only works in "SINGLE_ANIM" mode!)
	//
	WWASSERT(CurMotionMode == SINGLE_ANIM);

	//
	// Update the frame number and sync time
	//
	ModeAnim.PrevFrame		= ModeAnim.Frame;
	ModeAnim.Frame				= Compute_Current_Frame(&ModeAnim.animDirection);
	ModeAnim.LastSyncTime	= WW3D::Get_Logic_Time_Milliseconds();
}


/***********************************************************************************************
 * Animatable3DObjClass::Is_Animation_Complete -- is the current animation on the last frame?  *
 *                                                                                             *
 * INPUT:                                                                                      *
 *                                                                                             *
 * OUTPUT:                                                                                     *
 *                                                                                             *
 * WARNINGS: Only works for Single, ONCE anims                                                 *
 *                                                                                             *
 * HISTORY:                                                                                    *
 *   4/13/99    BMG : Created.                                                                 *
 *=============================================================================================*/
bool	Animatable3DObjClass::Is_Animation_Complete() const
{
	if (CurMotionMode == SINGLE_ANIM) {

		if ( ModeAnim.AnimMode == ANIM_MODE_ONCE ) {
			return ( ModeAnim.Frame == ModeAnim.Motion->Get_Num_Frames() - 1 );
		}
		else
		if ( ModeAnim.AnimMode == ANIM_MODE_ONCE_BACKWARDS)
		{	return ( ModeAnim.Frame == 0);
		}
	}
	return false;
}

/***********************************************************************************************
 * Animatable3DObjClass::Peek_Animation_And_Info *
 *=============================================================================================*/
HAnimClass * Animatable3DObjClass::Peek_Animation_And_Info(float& frame, int& numFrames, int& mode, float& mult)
{
	if ( CurMotionMode == SINGLE_ANIM ) {
		frame = ModeAnim.Frame;
		numFrames = ModeAnim.Motion ? ModeAnim.Motion->Get_Num_Frames() : 0;
		mode = ModeAnim.AnimMode;
		mult = ModeAnim.frameRateMultiplier;
		return ModeAnim.Motion;
	} else {
		return nullptr;
	}
}

/***********************************************************************************************
 * Animatable3DObjClass::Set_Animation_Frame_Rate_Multiplier *
 *=============================================================================================*/
void Animatable3DObjClass::Set_Animation_Frame_Rate_Multiplier(float multiplier)
{
	// 020607 srj -- added
	ModeAnim.frameRateMultiplier = multiplier;
}

// (gth) TESTING DYNAMICALLY SWAPPING SKELETONS!

void Animatable3DObjClass::Set_HTree(HTreeClass * new_htree)
{
	WWMEMLOG(MEM_ANIMATION);
	// try to ensure that the htree we're using has the same structure...
	WWASSERT(new_htree->Num_Pivots() == HTree->Num_Pivots());

	// just assign it...
	delete HTree;
	HTree = W3DNEW HTreeClass(*new_htree);
}


// EOF - animobj.cpp
