// GxJobs.cpp: the shared job-system core (see Common/GxJobs.h). query lane, phase 11.
//
// Protocol (one job descriptor, guarded like a seqlock by s_gen):
//  - s_gen is even while a job descriptor is valid, odd while the caller rewrites it.
//  - a worker does s_active++ and only then reads s_gen; if s_gen is odd or already seen it does s_active--
//    and spins / sleeps again. Otherwise it reads the descriptor and takes chunks while s_next < chunks.
//  - the caller, to start a job: s_gen = odd; wait for s_active == 0 (no worker is still inside an old job);
//    write the descriptor and s_next = 0, s_done = 0; s_gen = next even; wake sleepers; take chunks itself;
//    wait for s_done == chunks. All atomics are seq_cst, so "worker: active++ then load gen" and "caller:
//    store gen then load active" can't both miss each other.
//  - a worker that spun ~30 us with no new job does s_sleepers++, re-checks s_gen and waits on it with the
//    futex (Atomics.wait); the caller wakes all waiters after publishing a job if s_sleepers > 0.
#include "PreRTS.h"
#include "Common/GxJobs.h"

#include <atomic>
#include <cstdio>
#include <cstdint>
#include <climits>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#ifdef __EMSCRIPTEN_PTHREADS__
#include <emscripten/threading.h>
#include <pthread.h>
#endif
#include "Common/GxUnitStore.h"	// GLES3_Page_Switches9 (stub on non-web builds)
#include "GameLogic/ObjectIter.h"	// self-test: a pool object made and freed on a worker

extern thread_local bool g_gxJobThread;	// GameMemory.cpp: job workers never use the pools / DMA
extern void gxJobsDrainFrees();
extern unsigned gxJobsOffPoolCount();

static inline double gxNowMs()
{
#ifdef __EMSCRIPTEN__
	return emscripten_get_now();
#else
	return 0.0;
#endif
}

static inline bool gxJobSystemOn() { return (GLES3_Page_Switches9() & 67108864) != 0; }	// ninth word bit 26
static inline bool gxJobSelfTestOn() { return (GLES3_Page_Switches9() & 134217728) != 0; }	// ninth word bit 27

// ---- job descriptor + counters ---------------------------------------------------------------------------
alignas(GX_CACHE_LINE) static std::atomic<uint32_t> s_gen{0};
alignas(GX_CACHE_LINE) static std::atomic<int> s_active{0};
alignas(GX_CACHE_LINE) static std::atomic<int> s_next{0};
alignas(GX_CACHE_LINE) static std::atomic<int> s_done{0};
alignas(GX_CACHE_LINE) static std::atomic<int> s_sleepers{0};
alignas(GX_CACHE_LINE) static GxJobKernel s_kernel = nullptr;
static void *s_ctx = nullptr;
static int s_count = 0, s_chunk = GX_JOB_CHUNK, s_chunks = 0;

// per-thread stats, each on its own line (index 0 = caller, 1.. = workers)
struct alignas(GX_CACHE_LINE) GxJobStat { unsigned long long chunks = 0, wakes = 0; };
static GxJobStat s_stat[GX_JOB_MAX_WORKERS + 1];
static int s_workers = 0;		// started
static bool s_warmed = false;

// per-chunk state for the watchdog: 0 = free, 1 = claimed, 2 = done (grown on the caller, never shrunk)
static std::atomic<unsigned char> *s_state = nullptr;
static int s_stateCap = 0;
// what each thread is running (for the stall warning): kernel and chunk, -1 = none
struct alignas(GX_CACHE_LINE) GxJobNow { std::atomic<GxJobKernel> kernel{nullptr}; std::atomic<int> chunk{-1}; };
static GxJobNow s_now[GX_JOB_MAX_WORKERS + 1];
static bool s_dead = false;	// a dispatch stalled: workers are no longer used (serial from then on)
static thread_local bool t_gxJobWorker = false;	// this thread is one of the workers
static int s_crashTest = 0;	// setting jobCrashTest: a worker traps once in a self-test chunk
enum { GX_JOB_STALL_MS = 1000 };	// a join waiting this long means a worker died or hangs

static unsigned long long s_calls = 0;
static double s_dispatchMs = 0.0, s_dispatchMax = 0.0;	// self-test empty-kernel dispatches only
static unsigned long long s_testCalls = 0, s_testMismatch = 0;

static inline void runChunks(int self)
{
	const int chunks = s_chunks;
	const GxJobKernel k = s_kernel;
	for (int c; (c = s_next.fetch_add(1)) < chunks;)
	{
		const int b = c * s_chunk;
		int e = b + s_chunk;
		if (e > s_count) e = s_count;
		s_state[c].store(1);
		s_now[self].kernel.store(k, std::memory_order_relaxed);
		s_now[self].chunk.store(c, std::memory_order_relaxed);
		k(s_ctx, b, e, c);
		s_now[self].chunk.store(-1, std::memory_order_relaxed);
		s_state[c].store(2);
		++s_stat[self].chunks;
		s_done.fetch_add(1);
	}
}

#ifdef __EMSCRIPTEN_PTHREADS__
static void *workerMain(void *arg);
static void workerLoop(int self)
{
	uint32_t seen = s_gen.load();
	seen &= ~1u;
	for (;;)
	{
		// spin ~30 us for a new job, then sleep on s_gen
		double t0 = 0.0;
		for (int i = 0;; ++i)
		{
			// plain look first, so idle spinners don't keep s_active busy while the caller waits on it
			const uint32_t peek = s_gen.load(std::memory_order_relaxed);
			if (!(peek & 1u) && peek != seen)
			{
				s_active.fetch_add(1);
				const uint32_t g = s_gen.load();
				if (!(g & 1u) && g != seen)
				{
					seen = g;
					runChunks(self);
					i = 0;
					t0 = 0.0;
				}
				s_active.fetch_sub(1);
				continue;
			}
			if ((i & 63) == 63)
			{
				const double now = gxNowMs();
				if (t0 == 0.0) t0 = now;
				else if (now - t0 > 0.03) break;
			}
		}
		s_sleepers.fetch_add(1);
		const uint32_t g = s_gen.load();
		if (g == seen)
			emscripten_futex_wait((volatile void *)&s_gen, g, 1000.0);	// re-checks at least every second
		s_sleepers.fetch_sub(1);
		++s_stat[self].wakes;
	}
}
static void *workerMain(void *arg) { t_gxJobWorker = true; g_gxJobThread = true; workerLoop((int)(intptr_t)arg); return nullptr; }
#endif

void gxJobsWarm()
{
	if (s_warmed) return;
	s_warmed = true;
#ifdef __EMSCRIPTEN_PTHREADS__
	int want = EM_ASM_INT({
		var st = (typeof window !== 'undefined' && window.GeneralsX && window.GeneralsX.settings) || {};	// numbers live in settings, not opt
		var n = Number(st.jobWorkers || 0) | 0;
		if (n <= 0)
		{
			var hc = (typeof navigator !== 'undefined' && navigator.hardwareConcurrency) || 4;
			n = Math.max(1, Math.min(3, ((hc / 2) | 0) - 1));
		}
		return Number(st.jobCrashTest || 0) > 0 ? -n : n;	// negative: crash test on
	});
	if (want < 0)
	{
		s_crashTest = 1;
		want = -want;
	}
	if (want > GX_JOB_MAX_WORKERS) want = GX_JOB_MAX_WORKERS;
	// pthreads with a 1 MB stack (std::thread gets emscripten's 64 KB default, too small for a big kernel)
	int started = 0;
	for (int i = 0; i < want; ++i)
	{
		pthread_attr_t a;
		pthread_attr_init(&a);
		pthread_attr_setstacksize(&a, 1024 * 1024);
		pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
		pthread_t t;
		if (pthread_create(&t, &a, workerMain, (void *)(intptr_t)(started + 1)) == 0)
			++started;
		pthread_attr_destroy(&a);
	}
	want = started;
	s_workers = want;
	printf("GXJOBS started %d workers\n", want);
#endif
}

int gxJobWorkers() { return gxJobSystemOn() && !s_dead ? s_workers : 0; }

// the watchdog: a join that waited GX_JOB_STALL_MS. Names what was running, finishes every chunk not marked done on
// this thread (a claimed one runs again: kernels must be re-runnable per chunk, see GxJobs.h) and stops using the
// workers for the rest of the session. The game goes on; with a crashed worker its results are the serial ones.
static void gxJobsTellPage()
{
#ifdef __EMSCRIPTEN__
	EM_ASM({ if (typeof window !== 'undefined') window.gxJobsRecoveredAt = Date.now(); });	// web_shell: no Engine fault overlay for this
#endif
}

static void gxJobStall(GxJobKernel kernel, void *ctx, int count, int chunk, int chunks)
{
	s_dead = true;
	gxJobsTellPage();
	int claimed = 0, freeN = 0;
	for (int c = 0; c < chunks; ++c)
	{
		const unsigned char st = s_state[c].load();
		claimed += st == 1;
		freeN += st == 0;
	}
	printf("GXJOBS WARNING: dispatch stalled %d ms (kernel %p, %d chunks of %d rows: done %d, claimed not done %d, free %d); "
		"workers off for the rest of the session, the game thread finishes the job\n",
		(int)GX_JOB_STALL_MS, (void *)kernel, chunks, chunk, s_done.load(), claimed, freeN);
	for (int w = 1; w <= s_workers && w <= GX_JOB_MAX_WORKERS; ++w)
		if (s_now[w].chunk.load() >= 0)
			printf("GXJOBS WARNING: worker %d was in chunk %d of kernel %p\n", w, s_now[w].chunk.load(), (void *)s_now[w].kernel.load());
	s_next.store(chunks);	// nobody claims more
	for (int c = 0; c < chunks; ++c)
		if (s_state[c].load() != 2)
		{
			const int b = c * chunk;
			kernel(ctx, b, b + chunk < count ? b + chunk : count, c);
			s_state[c].store(2);
		}
}

void gxParallelFor(GxJobKernel kernel, void *ctx, int count, int chunk)
{
	if (count <= 0) return;
	if (chunk <= 0) chunk = GX_JOB_CHUNK;
	++s_calls;
	const int chunks = gxJobChunks(count, chunk);
	if (chunks == 1 || !gxJobSystemOn() || s_workers == 0 || s_dead)
	{
		// serial: the same chunks in order on this thread
		for (int c = 0; c < chunks; ++c)
		{
			const int b = c * chunk;
			kernel(ctx, b, b + chunk < count ? b + chunk : count, c);
		}
		s_stat[0].chunks += chunks;
		return;
	}
	if (chunks > s_stateCap)
	{
		// grown before the gen goes odd? no worker reads s_state outside a job, and none is in one now: the last
		// call's join saw every chunk done and the wait for s_active below has not started; a late worker of the old
		// job only does fetch_add on s_next (>= its chunks) and never touches s_state
		int cap = s_stateCap ? s_stateCap : 64;
		while (cap < chunks) cap *= 2;
		std::atomic<unsigned char> *ns = new std::atomic<unsigned char>[cap];
		delete[] s_state;
		s_state = ns;
		s_stateCap = cap;
	}
	// close the old job: no worker may still be reading the descriptor
	const uint32_t g = s_gen.load();
	s_gen.store(g + 1);	// odd: rewriting
	{
		const double t0 = gxNowMs();
		for (unsigned i = 0; s_active.load() != 0; ++i)
			if ((i & 1023) == 1023 && gxNowMs() - t0 > GX_JOB_STALL_MS)
			{
				// a worker still inside the last job (it died there): run serially from now on
				s_dead = true;
				gxJobsTellPage();
				s_gen.store(g + 2);
				printf("GXJOBS WARNING: a worker never left the last job (%d active); workers off for the rest of the session\n", s_active.load());
				for (int c = 0; c < chunks; ++c)
				{
					const int b = c * chunk;
					kernel(ctx, b, b + chunk < count ? b + chunk : count, c);
				}
				return;
			}
	}
	for (int c = 0; c < chunks; ++c)
		s_state[c].store(0, std::memory_order_relaxed);
	s_kernel = kernel;
	s_ctx = ctx;
	s_count = count;
	s_chunk = chunk;
	s_chunks = chunks;
	s_done.store(0);
	s_next.store(0);
	s_gen.store(g + 2);	// even: published
#ifdef __EMSCRIPTEN_PTHREADS__
	if (s_sleepers.load() > 0)
		emscripten_futex_wake((volatile void *)&s_gen, INT_MAX);
#endif
	runChunks(0);
	const double t0 = gxNowMs();
	for (unsigned i = 0; s_done.load() != chunks; ++i)
		if ((i & 1023) == 1023 && gxNowMs() - t0 > GX_JOB_STALL_MS)
		{
			gxJobStall(kernel, ctx, count, chunk, chunks);
			return;	// a stalled worker may still write its free list: leave it (leak) rather than race it
		}
	gxJobsDrainFrees();	// every chunk is done: no worker is inside a kernel, so their queued pool frees are ours now
}

// ---- self-test (jobSelfTest, measuring only; touches no game state) --------------------------------------
namespace {
struct SelfTest
{
	GxAlignedColumn<uint32_t> in;
	GxChunkOut<uint32_t> out;
	unsigned run = 0;
};
/// self-test bucket padding: varies per run and chunk, so buckets grow on workers now and then
inline int gxSelfTestPad(unsigned run, int c) { return (int)((run * 7u + (unsigned)c * 13u) % 600u); }
SelfTest s_test;

void selfTestKernel(void *ctx, int b, int e, int c)
{
	SelfTest &t = *static_cast<SelfTest *>(ctx);
	uint32_t h = 2166136261u;
	for (int i = b; i < e; ++i) { h ^= t.in[i]; h *= 16777619u; }
	if (s_crashTest == 1 && t_gxJobWorker)
	{
		s_crashTest = 2;
		__builtin_trap();	// jobCrashTest: this worker dies here, as collide's did
	}
	std::vector<uint32_t> &o = t.out.fresh(c);
	o.push_back(h);
	o.push_back((uint32_t)b);
	// stress: grow the bucket (frees a buffer the game thread may have allocated), a local vector, a DMA string and a
	// pool object, all on whatever thread runs the chunk (job workers must get malloc and never the pools)
	const int pad = gxSelfTestPad(t.run, c);
	for (int k = 0; k < pad; ++k)
		o.push_back(h ^ (uint32_t)k);
	std::vector<int> tmp((size_t)(16 + pad));
	tmp.back() = pad;
	AsciiString name("selfTest");
	name.concat("x");
	SimpleObjectIterator *it = newInstance(SimpleObjectIterator);
	deleteInstance(it);
	if (tmp.back() != pad || name.getLength() != 9)
		o.push_back(0xdeadbeefu);	// a corrupted allocation shows up as a mismatch
}

void emptyKernel(void *, int, int, int) {}
}

void gxJobsTick()
{
	if (!gxJobSystemOn()) return;
	gxJobsWarm();
	if (!gxJobSelfTestOn()) return;
	// dispatch cost: an empty kernel over 8 chunks
	const double t0 = gxNowMs();
	gxParallelFor(emptyKernel, nullptr, 8 * GX_JOB_CHUNK);
	const double d = gxNowMs() - t0;
	s_dispatchMs += d;
	if (d > s_dispatchMax) s_dispatchMax = d;
	// correctness: chunked hash of 16 chunks, applied in order, against the serial answer
	const int n = 16 * GX_JOB_CHUNK + 37;
	s_test.in.resize(n);
	for (int i = 0; i < n; ++i) s_test.in[i] = (uint32_t)(i * 2654435761u) ^ (uint32_t)s_testCalls;
	s_test.out.prepare(gxJobChunks(n));
	s_test.run = (unsigned)s_testCalls;
	if (s_testCalls % 7 == 0)	// buckets with a fresh small buffer from the game thread: a worker's growth frees it
		for (int c = 0; c < gxJobChunks(n); ++c)
		{
			std::vector<uint32_t>().swap(s_test.out[c]);
			s_test.out[c].reserve(4);
		}
	gxParallelFor(selfTestKernel, &s_test, n);
	uint32_t par = 0;
	s_test.out.apply([&](uint32_t v) { par = par * 31u + v; });
	uint32_t ser = 0;
	for (int c = 0; c < gxJobChunks(n); ++c)
	{
		uint32_t h = 2166136261u;
		const int b = c * GX_JOB_CHUNK, e = b + GX_JOB_CHUNK < n ? b + GX_JOB_CHUNK : n;
		for (int i = b; i < e; ++i) { h ^= s_test.in[i]; h *= 16777619u; }
		ser = ser * 31u + h;
		ser = ser * 31u + (uint32_t)b;
		for (int k = 0, pad = gxSelfTestPad(s_test.run, c); k < pad; ++k)
			ser = ser * 31u + (h ^ (uint32_t)k);
	}
	if (par != ser) ++s_testMismatch;
	++s_testCalls;
}

void gxJobsPrint(unsigned long long ticks)
{
	if (!gxJobSystemOn() || !ticks) return;
	char buf[512];
	int k = snprintf(buf, sizeof(buf), "GXJOBS ticks %llu: workers %d; calls %.2f/tick; chunks", ticks, s_workers, (double)s_calls / ticks);
	for (int i = 0; i <= s_workers && i <= GX_JOB_MAX_WORKERS; ++i)
		k += snprintf(buf + k, sizeof(buf) - k, " %s%d %.1f/tick", i ? "w" : "caller", i, (double)s_stat[i].chunks / ticks);
	k += snprintf(buf + k, sizeof(buf) - k, "; wakes");
	for (int i = 1; i <= s_workers && i <= GX_JOB_MAX_WORKERS; ++i)
		k += snprintf(buf + k, sizeof(buf) - k, " %.2f/tick", (double)s_stat[i].wakes / ticks);
	k += snprintf(buf + k, sizeof(buf) - k, "; off-pool allocations on workers %u", gxJobsOffPoolCount());
	if (s_testCalls)
		snprintf(buf + k, sizeof(buf) - k, "; selfTest %llu runs, %llu mismatches, empty dispatch %.4f ms avg, %.3f max",
			s_testCalls, s_testMismatch, s_dispatchMs / s_testCalls, s_dispatchMax);
	printf("%s\n", buf);
}
