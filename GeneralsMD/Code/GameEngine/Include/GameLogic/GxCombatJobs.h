// GxCombatJobs.h: web port, phase 11 groundwork (combat). What the combat kernels need to run on the shared job
// system once it lands (query lane's core), without it yet:
// - GxAlign64Alloc: columns a kernel writes start on a 64-byte boundary, so chunks of GX_COMBAT_CHUNK slots (a
//   multiple of 16) of 4-byte columns never share a cache line;
// - GxCombatOut: a per-chunk output list, alignas(64) so two workers never write the same line;
// - gxCombatChunks: the fork / join point. Today it runs the chunks in order on the calling thread; with the core
//   each chunk is one job. Outputs are applied by the caller in chunk order, which is slot order (= the serial
//   order), so the game is the same either way.
#pragma once

#include <cstddef>
#include <new>
#include <vector>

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

enum { GX_COMBAT_CHUNK = 256 };	///< slots per job: a multiple of 16 (16 x 4 bytes = one cache line)

/// one chunk's output (its own cache lines); kept between ticks, never shrunk
template <class T>
struct alignas(64) GxCombatOut
{
	std::vector<T> v;
};

/// run fn(begin, end, chunk) over [0, n) in chunks of GX_COMBAT_CHUNK; outs gets one entry per chunk.
/// Serial today (the hook for the job system's fork / join).
template <class T, class Fn>
inline int gxCombatChunks(int n, std::vector<GxCombatOut<T> > &outs, Fn fn)
{
	const int chunks = (n + GX_COMBAT_CHUNK - 1) / GX_COMBAT_CHUNK;
	if ((int)outs.size() < chunks)
		outs.resize(chunks);
	for (int c = 0; c < chunks; ++c)
	{
		outs[c].v.clear();
		const int b = c * GX_COMBAT_CHUNK;
		const int e = b + GX_COMBAT_CHUNK < n ? b + GX_COMBAT_CHUNK : n;
		fn(b, e, c);
	}
	return chunks;
}
