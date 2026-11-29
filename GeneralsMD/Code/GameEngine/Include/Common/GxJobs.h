// GxJobs.h: the shared job-system core (phase 11 / round 6, query lane)
//
// One fork/join per call: gxParallelFor(kernel, ctx, count) splits [0, count) into chunks of 256 rows (or
// `chunk`), hands them out by one atomic fetch-add, and returns when every chunk is done. Persistent worker
// pthreads (multithreaded build only) spin briefly between calls, then sleep on a futex (Atomics.wait); the
// calling thread takes chunks too, so a call never waits on a worker that hasn't started yet.
//
// Rules for kernels (so a kernel gives the same game on 1 thread or many):
//  - read inputs from rows / columns only; write no globals and no shared state;
//  - write results to the chunk's own output bucket (GxChunkOut) or to rows only that chunk owns;
//  - no memory-pool or heap allocation inside a kernel except into the chunk's bucket (buckets are reused);
//  - apply the outputs afterwards on the calling thread with GxChunkOut::apply, which walks the chunks in
//    row order (rows in object-ID order give object-ID order).
//
// Switches (ninth word): bit 26 jobSystem (on: workers take chunks; off: the caller runs every chunk itself,
// same results), bit 27 jobSelfTest (measuring only: a synthetic kernel each tick, GXJOBS line at GXTIMEEND).
// Setting jobWorkers (a number in GeneralsX.settings, not a switch; 0 = auto: min(3, hardwareConcurrency / 2 - 1),
// at least 1). The timing lanes are pinned to 4 cpus, so auto gives 1 worker there.
#pragma once

#include <vector>
#include <cstddef>
#include <cstdlib>

/// kernel over rows [begin, end); chunkIndex is the chunk's position (0..chunks-1) for its output bucket
typedef void (*GxJobKernel)(void *ctx, int begin, int end, int chunkIndex);

enum { GX_JOB_CHUNK = 256, GX_JOB_MAX_WORKERS = 7, GX_CACHE_LINE = 64 };

/// run kernel over [0, count) in chunks of `chunk` rows; returns when all are done. Calls must not nest
/// (a kernel must not call gxParallelFor) and come from one thread (the game thread).
void gxParallelFor(GxJobKernel kernel, void *ctx, int count, int chunk = GX_JOB_CHUNK);

/// number of chunks gxParallelFor will use for `count` rows
inline int gxJobChunks(int count, int chunk = GX_JOB_CHUNK) { return count <= 0 ? 0 : (count + chunk - 1) / chunk; }

/// worker threads running (0 on the single-threaded build, before they start, or with jobSystem off)
int gxJobWorkers();

/// start the workers now (a pthread start can take ~100 ms); harmless to call again
void gxJobsWarm();

/// once per logic tick (GameLogic::update): warms the workers, runs the self-test when jobSelfTest is on
void gxJobsTick();

/// the GXJOBS line (dispatch cost, chunks by thread, self-test result); printed with GXTIMEEND
void gxJobsPrint(unsigned long long ticks);

/// 64-byte aligned column storage (never shrinks; contents are kept on growth like std::vector)
template <class T> struct GxAlignedColumn
{
	T *data = nullptr;
	size_t size = 0, cap = 0;
	~GxAlignedColumn() { std::free(data); }
	void resize(size_t n)
	{
		if (n > cap)
		{
			size_t c = cap ? cap : 256;
			while (c < n) c *= 2;
			T *d = (T *)std::aligned_alloc(GX_CACHE_LINE, ((c * sizeof(T) + GX_CACHE_LINE - 1) / GX_CACHE_LINE) * GX_CACHE_LINE);
			for (size_t i = 0; i < size; ++i) d[i] = data[i];
			std::free(data);
			data = d;
			cap = c;
		}
		size = n;
	}
	T &operator[](size_t i) { return data[i]; }
	const T &operator[](size_t i) const { return data[i]; }
};

/// one output list per chunk, each on its own cache lines; reused between calls (never shrinks)
template <class T> struct GxChunkOut
{
	struct alignas(GX_CACHE_LINE) Bucket { std::vector<T> v; };
	std::vector<Bucket> buckets;
	/// before gxParallelFor: one empty bucket per chunk
	void prepare(int chunks)
	{
		if ((int)buckets.size() < chunks) buckets.resize(chunks);
		for (int i = 0; i < chunks; ++i) buckets[i].v.clear();
		used = chunks;
	}
	std::vector<T> &operator[](int chunkIndex) { return buckets[chunkIndex].v; }
	/// after gxParallelFor, on the calling thread: fn(item) for every output, chunk 0 first (row order)
	template <class F> void apply(F fn)
	{
		for (int i = 0; i < used; ++i)
			for (size_t j = 0; j < buckets[i].v.size(); ++j)
				fn(buckets[i].v[j]);
	}
	int used = 0;
};
