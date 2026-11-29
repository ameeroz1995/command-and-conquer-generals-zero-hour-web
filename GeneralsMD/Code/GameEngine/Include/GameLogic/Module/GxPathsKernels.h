// Web port (round 5 addendum, paths): range kernels through ai's per-kind batch hook
// (GameLogic::gxRegisterKindKernel). Each paths module type with a kernel that reads only its own unit
// registers its kind (the module's INI name key) on its first update. Right before the kind's update
// loop the hook passes the kind's awake modules (object-ID order): each runs its kernel step and keeps
// the result (an op) in its row, stamped with the frame. The module's update() then applies that op in
// its usual place. The hook runs only under match rule updatePasses (host / replay header decide);
// otherwise, and for modules woken from sleep, update() computes inline as before.
#pragma once

#include "GameLogic/GameLogic.h"
#include "GameLogic/Object.h"
#include "GameLogic/Module/UpdateModule.h"
#include "Common/GxTime.h"
#include <vector>
#include <cstring>

// ---- phase 11 groundwork (paths): range kernels in the job system's shape ----
// A paths kernel has the job core's kernel signature (query lane, Common/GxJobs.h GxJobKernel): rows
// [begin, end) of its list, chunkIndex for the chunk's own outputs. Until the core lands, gxPkFor runs the
// chunks one after another on the calling thread, in row order (the same game); then it becomes gxParallelFor.
// Rules each kernel keeps (stated above it as reads / writes): reads declared inputs, writes only its own rows,
// no allocation, events, RNG, object changes or shared counters; side effects go to the apply step on the
// main thread in object-ID order.
typedef void (*GxPkKernel)(void *ctx, int begin, int end, int chunkIndex);
enum { GX_PK_CHUNK = 256 };	// rows per chunk (a multiple of 16: two chunks never write one cache line of a float column)
inline int gxPkChunks(int count) { return count <= 0 ? 0 : (count + GX_PK_CHUNK - 1) / GX_PK_CHUNK; }
inline void gxPkFor(GxPkKernel kernel, void *ctx, int count)
{
	for (int c = 0, b = 0; b < count; ++c, b += GX_PK_CHUNK)
		kernel(ctx, b, b + GX_PK_CHUNK < count ? b + GX_PK_CHUNK : count, c);
}

/// per-chunk work counters (tickTiming): one aligned GxCountSink per chunk, added into gxTime() after the join
struct GxPkSinks
{
	std::vector<GxCountSink> sinks;	// never shrinks
	int used = 0;
	void prepare(int chunks)
	{
		used = gxTimingOn() ? chunks : 0;
		if ((int)sinks.size() < used) sinks.resize(used);
		for (int i = 0; i < used; ++i) memset(sinks[i].n, 0, sizeof(sinks[i].n));
	}
	GxCountSink *at(int chunkIndex) { return chunkIndex < used ? &sinks[chunkIndex] : nullptr; }
	void merge()
	{
		for (int i = 0; i < used; ++i)
			for (int k = 0; k < GXC_COUNT; ++k) gxTime().n[k] += sinks[i].n[k];
		used = 0;
	}
};
/// inside a kernel chunk: gxCount on this thread goes to the chunk's sink (none when timing is off)
struct GxPkSinkScope
{
	GxCountSink *prev;
	explicit GxPkSinkScope(GxCountSink *s) : prev(g_gxCountSink) { g_gxCountSink = s; }
	~GxPkSinkScope() { g_gxCountSink = prev; }
};

/// the kernel over a kind's modules: each module's gxKernelStep(now) (reads its own unit, writes its own row)
template <class M>
void gxModuleKernel(UpdateModulePtr *mods, Int begin, Int end)
{
	const UnsignedInt now = TheGameLogic->getFrame();
	for (Int i = begin; i < end; ++i)
		static_cast<M*>(mods[i])->gxKernelStep(now);
}

/// inside a module's gxKernelStep: skip the unit unless its update() runs this frame (due, not disabled)
#define GX_PK_WILL_UPDATE \
	{ if (getWakeFrame() != UPDATE_SLEEP_NONE) return; \
	  DisabledMaskType gxDis = getObject()->getDisabledFlags(); \
	  if (gxDis.any() && !gxDis.anyIntersectionWith(getDisabledTypesToProcess())) return; }

/// every kernel-run module's row carries: UnsignedInt gxOpFrame (frame + 1 of the result), Int gxOp,
/// Bool gxJoined

/// at the top of update(): register the module's kind once (the registry keeps one entry per kind)
#define GX_PK_JOIN(M) \
	if (!R().gxJoined) { R().gxJoined = TRUE; GameLogic::gxRegisterKindKernel(getModuleNameKey(), &gxModuleKernel<M>, nullptr); }
#define GX_PK_HAVE(now) (R().gxOpFrame == (now) + 1)
