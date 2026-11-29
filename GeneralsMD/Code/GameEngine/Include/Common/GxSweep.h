#pragma once
// Web port: the AI lane's hash-map sweep switches (exact: same game, plain Settings switches).
// #4, #5, #13 are fifth-word bits 21-23; #14, #15 are sixth-word bits 0-1 (sixth-word ranges:
// ai 0-3, collide 4-7, query 8-11, combat 12-15, paths 16-19).
#ifdef __EMSCRIPTEN__
extern int GLES3_Page_Switches5();
extern int GLES3_Page_Switches6();
#else
#ifndef GX_SWITCHES56_FALLBACK
#define GX_SWITCHES56_FALLBACK
static inline int GLES3_Page_Switches5() { return 0; }
static inline int GLES3_Page_Switches6() { return 0; }
#endif
#endif
enum GxSweepSwitch
{
	GXSW_MERGE_BUF    = 0x200 | 31,	///< mergeBuf (sixth word bit 31): gxPassMerge sorts joins and merges through a kept buffer (GameLogic.cpp)
};
inline bool gxSweepOn(int sw)
{
	const int w = (sw & 0x200) ? GLES3_Page_Switches6() : GLES3_Page_Switches5();
	return (w >> (sw & 31)) & 1;
}
