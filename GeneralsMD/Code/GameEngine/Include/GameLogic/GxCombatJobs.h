// GxCombatJobs.h: web port, phase 11 (combat). The combat kernels on the shared job system (query lane's core):
// - GxAlign64Alloc: columns a kernel writes start on a 64-byte boundary, so chunks of GX_JOB_CHUNK (256) slots (a
//   multiple of 16) of 4-byte columns never share a cache line;
// - gxCombatFor: the fork / join point over the shared core (gxParallelFor, GxChunkOut buckets on their own cache
//   lines). Outputs are applied by the caller in chunk order, which is slot order (= the serial order), so the game
//   is the same on one thread or many.
#pragma once

#include <cstddef>
#include <new>
#include <vector>
#include "Common/GxJobs.h"

template <class T>
struct GxAlign64Alloc
{
	typedef T value_type;
	GxAlign64Alloc() noexcept {}
	template <class U> GxAlign64Alloc(const GxAlign64Alloc<U> &) noexcept {}
	T *allocate(std::size_t n) { return static_cast<T *>(::operator new(n * sizeof(T), std::align_val_t(64))); }
	void deallocate(T *p, std::size_t) noexcept { ::operator delete(p, std::align_val_t(64)); }
	template <class U> struct rebind { typedef GxAlign64Alloc<U> other; };
};
template <class T, class U> inline bool operator==(const GxAlign64Alloc<T> &, const GxAlign64Alloc<U> &) { return true; }
template <class T, class U> inline bool operator!=(const GxAlign64Alloc<T> &, const GxAlign64Alloc<U> &) { return false; }

/// a column a kernel writes: 64-byte aligned storage
template <class T> using GxCol64 = std::vector<T, GxAlign64Alloc<T> >;

/// combat systems on the shared job system (Common/GxJobs.h): fn(begin, end, chunk) over [0, n) in chunks of
/// GX_JOB_CHUNK (256) rows; out gets one bucket per chunk, applied afterwards on the calling thread in chunk order
/// (= row order). parallel: through gxParallelFor (workers take chunks when jobSystem is on); otherwise the caller
/// runs the chunks in order. Same outputs either way.
template <class Fn>
static void gxCombatTramp(void *ctx, int b, int e, int c) { (*static_cast<Fn *>(ctx))(b, e, c); }

template <class T, class Fn>
inline int gxCombatFor(bool parallel, int n, GxChunkOut<T> &out, Fn &fn)
{
	const int chunks = gxJobChunks(n);
	out.prepare(chunks);
	// combat kernels write at most one output per row: room for a whole chunk is made here, on the calling
	// thread, so a kernel never allocates on a worker (reserve keeps capacity: only the first calls allocate)
	for (int c = 0; c < chunks; ++c)
		out[c].reserve(GX_JOB_CHUNK);
	if (parallel)
		gxParallelFor(&gxCombatTramp<Fn>, &fn, n);
	else
		for (int c = 0; c < chunks; ++c)
		{
			const int b = c * GX_JOB_CHUNK;
			fn(b, b + GX_JOB_CHUNK < n ? b + GX_JOB_CHUNK : n, c);
		}
	return chunks;
}
