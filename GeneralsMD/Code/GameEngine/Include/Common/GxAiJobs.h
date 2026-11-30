#pragma once
// Web port (phase 11, ai lane): the ai kernels on the shared job system (Common/GxJobs.h). One switch per
// system in the tenth switch word (ai bits 18-23). Each kernel writes only its own rows (see the comment
// above each kernel), so running its chunks on worker threads gives the same game; the apply steps stay on
// the game thread in list (object-ID) order. Verify mode keeps every kernel on the game thread: its row
// copies and mismatch counters are not thread-safe.
#include "Common/GxJobs.h"

#ifdef __EMSCRIPTEN__
extern int GLES3_Page_Switches10();
extern int GLES3_Page_Switches();
inline int gxAiJobWord() { return (GLES3_Page_Switches() & 2097152) ? 0 : GLES3_Page_Switches10(); }
#else
inline int gxAiJobWord() { return 0; }
#endif

enum GxAiJobSwitch
{
	GXAJ_CONTAIN      = 18,	///< jobContain: container door countdowns, all 13 container kinds (OpenContain.cpp)
	GXAJ_REBUILD_HOLE = 19,	///< jobRebuildHole: rebuild-hole worker wait counters (RebuildHoleBehavior.cpp)
	// bit 20 (jobSlowDeath) was made permanent in phase 18 (gxAiRunJobs, under jobSystem); left unused
	GXAJ_SPAWN        = 21,	///< jobSpawn: spawn behavior wait counters (SpawnBehavior.cpp)
	GXAJ_MINEFIELD    = 22,	///< jobMinefield: minefield EMP-upgrade test (GenerateMinefieldBehavior.cpp)
	GXAJ_MOOD_SCAN    = 23,	///< jobMoodScan: batchScan's mood-scan collection (AIUpdate.cpp)
};
inline bool gxAiJobOn(GxAiJobSwitch sw) { return (gxAiJobWord() >> (int)sw) & 1; }

/// Run kernel K over items[begin, end) in job chunks; K(base, b, e) sees indexes relative to items + begin.
template <class P, void (*K)(P *, int, int)>
struct GxAiJob
{
	static void run(void *ctx, int b, int e, int) { K((P *)ctx, b, e); }
};
template <class P, void (*K)(P *, int, int)>
inline void gxAiRun(GxAiJobSwitch sw, P *items, int begin, int end)
{
	if (end <= begin) return;
	if (gxAiJobOn(sw)) gxParallelFor(&GxAiJob<P, K>::run, (void *)(items + begin), end - begin);
	else K(items + begin, 0, end - begin);
}
/// Always as job chunks (gxParallelFor runs every chunk on the calling thread when jobSystem is off)
template <class P, void (*K)(P *, int, int)>
inline void gxAiRunJobs(P *items, int begin, int end)
{
	if (end <= begin) return;
	gxParallelFor(&GxAiJob<P, K>::run, (void *)(items + begin), end - begin);
}
