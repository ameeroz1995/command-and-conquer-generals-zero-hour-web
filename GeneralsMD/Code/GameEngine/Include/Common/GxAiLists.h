#pragma once
// Web port (phase 12, ai lane): fewer heap allocations in the AI's lists. Each item is a plain
// Settings switch in the ninth switch word (ai bits 18-23), exact: same order, same xfer bytes.
// A switch is read when its container is made (CRC info at replay start, a jet's AI, the build
// assistant at game reset, an AI group), so turning it mid-game only affects new containers.
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>

#ifdef __EMSCRIPTEN__
extern int GLES3_Page_Switches9();
inline int gxAiSwitches9() { return GLES3_Page_Switches9(); }
#else
inline int gxAiSwitches9() { return 0; }
#endif

enum GxAiListSwitch
{
	GXAL_CRC_RING      = 18,	///< crcRing: replay CRC queue as a reused buffer with a head index (Recorder.cpp, ring #7)
	GXAL_JET_TARGETERS = 19,	///< jetTargeters: a jet's targeted-by list as an inline vector of 4 (JetAIUpdate.cpp, ring #8)
	GXAL_SELL_VEC      = 20,	///< sellVec: the build assistant's sell list as a vector (BuildAssistant.cpp, ring #12)
	GXAL_GROUP_VEC     = 21,	///< groupVec: AI group members as a vector with tombstones (AIGroup.cpp, ring #11)
	GXAL_AI_INLINE     = 22,	///< aiInline: small per-unit AI lists inline (phase 12 item 3)
};
inline bool gxAiListOn(GxAiListSwitch sw) { return (gxAiSwitches9() >> (int)sw) & 1; }

/// A vector of trivially copyable T holding up to N in place, growing on the heap past N.
/// Order is kept on erase (like the std::list it replaces), so walks and xfer see the same sequence.
template <typename T, int N>
class GxSmallVec
{
public:
	typedef T *iterator;
	typedef const T *const_iterator;
	GxSmallVec() : m_p(m_in), m_n(0), m_cap(N) {}
	~GxSmallVec() { if (m_p != m_in) std::free(m_p); }
	GxSmallVec(const GxSmallVec &o) : m_p(m_in), m_n(0), m_cap(N) { for (size_t i = 0; i < o.m_n; ++i) push_back(o.m_p[i]); }
	GxSmallVec &operator=(const GxSmallVec &o) { if (this != &o) { m_n = 0; for (size_t i = 0; i < o.m_n; ++i) push_back(o.m_p[i]); } return *this; }
	iterator begin() { return m_p; }
	iterator end() { return m_p + m_n; }
	const_iterator begin() const { return m_p; }
	const_iterator end() const { return m_p + m_n; }
	size_t size() const { return m_n; }
	bool empty() const { return m_n == 0; }
	void clear() { m_n = 0; }
	T &operator[](size_t i) { return m_p[i]; }
	const T &operator[](size_t i) const { return m_p[i]; }
	void push_back(const T &v)
	{
		if (m_n == m_cap) grow();
		m_p[m_n++] = v;
	}
	void push_front(const T &v)
	{
		if (m_n == m_cap) grow();
		std::memmove(m_p + 1, m_p, m_n * sizeof(T));
		m_p[0] = v; ++m_n;
	}
	/// erase keeping order; returns the element after it
	iterator erase(iterator it)
	{
		const size_t i = (size_t)(it - m_p);
		std::memmove(m_p + i, m_p + i + 1, (m_n - i - 1) * sizeof(T));
		--m_n;
		return m_p + i;
	}
private:
	void grow()
	{
		const size_t nc = m_cap * 2;
		T *np = (T *)std::malloc(nc * sizeof(T));
		std::memcpy(np, m_p, m_n * sizeof(T));
		if (m_p != m_in) std::free(m_p);
		m_p = np; m_cap = nc;
	}
	T *m_p;
	size_t m_n, m_cap;
	T m_in[N];
};

#include <list>
#include <vector>
#include <iterator>
class Object;

/// groupVec (ninth word bit 21): an AI group's member list, a std::list or (switch on when the group is
/// made) a vector where a removed member leaves a null slot that walks skip. Slots never move while a walk
/// can run, so erasing any member or appending during a walk behaves exactly as the list did; the null
/// slots are closed up at the start of AI::update (gxCompact), when no group walk is on the stack.
class GxMemberList
{
public:
	class iterator
	{
	public:
		typedef std::forward_iterator_tag iterator_category;
		typedef Object *value_type;
		typedef std::ptrdiff_t difference_type;
		typedef Object **pointer;
		typedef Object *&reference;
		iterator() : c(nullptr), i(0) {}
		iterator(GxMemberList *cc, std::list<Object *>::iterator l) : c(cc), li(l), i(0) {}
		iterator(GxMemberList *cc, size_t ii) : c(cc), i(ii) {}
		Object *&operator*() const { return c->m_vec ? c->m_v[i] : *li; }
		iterator &operator++()
		{
			if (c->m_vec) { ++i; while (i < c->m_v.size() && !c->m_v[i]) ++i; }
			else ++li;
			return *this;
		}
		iterator operator++(int) { iterator t = *this; ++*this; return t; }
		iterator &operator--()
		{
			if (c->m_vec) { do { --i; } while (i > 0 && !c->m_v[i]); }
			else --li;
			return *this;
		}
		bool operator==(const iterator &o) const { return c->m_vec ? i == o.i : li == o.li; }
		bool operator!=(const iterator &o) const { return !(*this == o); }
		GxMemberList *c;
		std::list<Object *>::iterator li;
		size_t i;
	};
	typedef iterator const_iterator;

	GxMemberList() : m_vec(false), m_live(0) {}
	void gxSetVec(bool on) { m_vec = on; }
	bool gxIsVec() const { return m_vec; }

	iterator begin() { if (!m_vec) return iterator(this, m_l.begin()); size_t i = 0; while (i < m_v.size() && !m_v[i]) ++i; return iterator(this, i); }
	iterator end() { return m_vec ? iterator(this, m_v.size()) : iterator(this, m_l.end()); }
	iterator begin() const { return const_cast<GxMemberList *>(this)->begin(); }
	iterator end() const { return const_cast<GxMemberList *>(this)->end(); }
	bool empty() const { return m_vec ? m_live == 0 : m_l.empty(); }
	size_t size() const { return m_vec ? m_live : m_l.size(); }
	void push_back(Object *o)
	{
		if (m_vec) { m_v.push_back(o); if (o) ++m_live; }
		else m_l.push_back(o);
	}
	/// erase one member; returns the member after it (vector: the slot becomes null)
	iterator erase(iterator it)
	{
		if (!m_vec) return iterator(this, m_l.erase(it.li));
		if (m_v[it.i]) { m_v[it.i] = nullptr; --m_live; }
		return ++it;
	}
	/// vector mode: empty every slot (the vector itself keeps its size until gxCompact)
	void gxNullAll() { for (size_t i = 0; i < m_v.size(); ++i) m_v[i] = nullptr; m_live = 0; }
	void clear() { m_l.clear(); m_v.clear(); m_live = 0; }
	std::list<Object *> &gxList() { return m_l; }
	std::vector<Object *> &gxVec() { return m_v; }
	bool gxHasHoles() const { return m_vec && m_v.size() != m_live; }
private:
	bool m_vec;
	size_t m_live;
	std::list<Object *> m_l;
	std::vector<Object *> m_v;
};
