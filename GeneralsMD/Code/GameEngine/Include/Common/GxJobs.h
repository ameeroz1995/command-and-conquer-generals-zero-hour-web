// GxJobs.h: the shared job-system core (phase 11 / round 6, query lane)
//
// One fork/join per call: gxParallelFor(kernel, ctx, count) splits [0, count) into chunks of 256 rows (or
// `chunk`), hands them out by one atomic fetch-add, and returns when every chunk is done. Persistent worker
// pthreads (multithreaded build only) spin briefly between calls, then sleep on a futex (Atomics.wait); the
// calling thread takes chunks too, so a call never waits on a worker that hasn't started yet.
//
// Kernel shape: a plain function `void k(void *ctx, int begin, int end, int chunkIndex)` (a capture-less lambda
// converts to one; it is called through one function pointer, the same table index on every thread). Not allowed:
// std::function, lambdas with captures, member function pointers, or anything that calls into JS (EM_ASM, printf,
// emscripten_get_now is fine), the game's memory pools (newInstance / deleteInstance: not thread-safe), or
// game objects' methods. malloc / new are thread-safe (mimalloc) but slow; prefer buffers sized on the caller.
// Put everything the kernel needs in a plain struct and pass its address as ctx.
//
// Rules for kernels (so a kernel gives the same game on 1 thread or many):
//  - read inputs from rows / columns only; write no globals and no shared state;
//  - write results to the chunk's own output bucket (GxChunkOut) or to rows only that chunk owns;
//  - no memory-pool or heap allocation inside a kernel except into the chunk's bucket (buckets are reused);
//  - apply the outputs afterwards on the calling thread with GxChunkOut::apply, which walks the chunks in
//    row order (rows in object-ID order give object-ID order);
//  - a chunk must be re-runnable: running it twice gives what running it once gives (start its bucket with
//    GxChunkOut::fresh, write whole rows). The watchdog below may run a chunk a dead worker had claimed.
//
// Watchdog: a join (or the wait for the last job's workers) that takes over 1 s means a worker died (a trap in a
// kernel on a worker thread kills only that thread) or hangs. The game thread then prints a "GXJOBS WARNING" line
// naming the kernel and the chunk each worker was in, runs every unfinished chunk itself, and uses no workers for
// the rest of the session. The game never waits forever on a worker. Workers run with a 1 MB stack.
//
// Switches (ninth word): bit 26 jobSystem (on: workers take chunks; off: the caller runs every chunk itself,
// same results), bit 27 jobSelfTest (measuring only: a synthetic kernel each tick, GXJOBS line at GXTIMEEND).
// Setting jobCrashTest (number, measuring only): with jobSelfTest, a worker traps once inside a self-test chunk,
// to show the watchdog keeps the game going.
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
	/// inside a kernel: the chunk's bucket, emptied (keeps a re-run chunk from adding its outputs twice)
	std::vector<T> &fresh(int chunkIndex) { buckets[chunkIndex].v.clear(); return buckets[chunkIndex].v; }
	/// after gxParallelFor, on the calling thread: fn(item) for every output, chunk 0 first (row order)
	template <class F> void apply(F fn)
	{
		for (int i = 0; i < used; ++i)
			for (size_t j = 0; j < buckets[i].v.size(); ++j)
				fn(buckets[i].v[j]);
	}
	int used = 0;
};
