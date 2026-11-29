// GxSnapshot.h (web port, phase 11, collide): the one-tick-behind snapshot of the hot store columns.
//
// Match rule snapshot (rule word 2 bit 3, GXRULE2_SNAPSHOT; Settings `snapshot`, ninth word bit 5). While it
// is on, GameLogic::update copies the unit store's geometry columns (x, y, z, radius, cell) into their
// snapshot columns (GxUnitStore sx .. scell) at the very end of every tick, and the declared readers below
// read the snapshot instead of the live columns for the OTHER units they look at. The live columns may then
// change while those readers run (a job system can run a reader beside the systems that write positions),
// and the readers see the same values on every thread and in every order. It changes the game (a reader
// sees where units were at the end of the last tick, not where they are mid-tick), so it is a match rule:
// the host / replay header decides.
//
// A reader declares itself here: one bit, the columns it reads, the system it belongs to. A job scheduler
// can then run every reader of the snapshot in parallel with any system that writes only live columns.
// Units made during the tick have no snapshot yet (slot >= TheGxUnitStore.snapCount()): readers use their
// live columns, through GxUnitStore::snapX() and the like.
#pragma once

#include "Common/GxMatchRules.h"

enum GxSnapColumn
{
	GXSNAPCOL_X = 1, GXSNAPCOL_Y = 2, GXSNAPCOL_Z = 4, GXSNAPCOL_RADIUS = 8, GXSNAPCOL_CELL = 16, GXSNAPCOL_SPHERE = 32
};

enum GxSnapReader
{
	GXSNAP_COLLIDE_BROAD = 1,	///< collide: the storePairs collision broad phase buckets the other units by their snapshot
	                          	///< cell / x / y / radius (PartitionManager.cpp gxStoreBroadPhase); the seeker itself and the
	                          	///< narrow phase stay live. Reads X | Y | RADIUS | CELL.
	GXSNAP_COMBAT_SPLASH = 2,	///< combat: the splash victim search (PartitionManager.cpp gxSplashSearch) culls and measures the
	                          	///< other units by their snapshot x / y / z / sphere and takes them in slot (object-ID) order;
	                          	///< its own match rule too (splashSnap, rule word 2 bit 11). Reads X | Y | Z | SPHERE.
	// other lanes: add a bit, the columns it reads and the system it belongs to
};

struct GxSnapReaderInfo { unsigned int bit; unsigned int columns; const char *system; };
static const GxSnapReaderInfo g_gxSnapReaders[] = {
	{ GXSNAP_COLLIDE_BROAD, GXSNAPCOL_X | GXSNAPCOL_Y | GXSNAPCOL_RADIUS | GXSNAPCOL_CELL, "collide broad phase (storePairs)" },
	{ GXSNAP_COMBAT_SPLASH, GXSNAPCOL_X | GXSNAPCOL_Y | GXSNAPCOL_Z | GXSNAPCOL_SPHERE, "combat splash victim search" },
};

/// is the snapshot rule on in the game being played (and so: does `reader` read the snapshot)?
inline bool gxSnapReads(unsigned int reader) { (void)reader; return gxMatchRule2(GXRULE2_SNAPSHOT); }
