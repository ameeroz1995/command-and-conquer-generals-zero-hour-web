#pragma once
// Web port (phase 12, ai lane): the AI's lists without per-node heap allocations. Made permanent in
// phase 18 (the crcRing, jetTargeters, sellVec, groupVec and aiInline switches are gone; ninth word bits
// 18-22 stay unused): same order, same xfer bytes as the lists they replaced.
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>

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

#include <vector>
#include <iterator>
class Object;

/// An AI group's member list: a vector where a removed member leaves a null slot that walks skip. Slots
/// never move while a walk can run, so erasing any member or appending during a walk behaves exactly as the
/// std::list it replaced did; the null slots are closed up at the start of AI::update (gxCompact), when no
/// group walk is on the stack.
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
		iterator(GxMemberList *cc, size_t ii) : c(cc), i(ii) {}
		Object *&operator*() const { return c->m_v[i]; }
		iterator &operator++()
		{
			++i; while (i < c->m_v.size() && !c->m_v[i]) ++i;
			return *this;
		}
		iterator operator++(int) { iterator t = *this; ++*this; return t; }
		iterator &operator--()
		{
			do { --i; } while (i > 0 && !c->m_v[i]);
			return *this;
		}
		bool operator==(const iterator &o) const { return i == o.i; }
		bool operator!=(const iterator &o) const { return !(*this == o); }
		GxMemberList *c;
		size_t i;
	};
	typedef iterator const_iterator;

	GxMemberList() : m_live(0) {}

	iterator begin() { size_t i = 0; while (i < m_v.size() && !m_v[i]) ++i; return iterator(this, i); }
	iterator end() { return iterator(this, m_v.size()); }
	iterator begin() const { return const_cast<GxMemberList *>(this)->begin(); }
	iterator end() const { return const_cast<GxMemberList *>(this)->end(); }
	bool empty() const { return m_live == 0; }
	size_t size() const { return m_live; }
	void push_back(Object *o) { m_v.push_back(o); if (o) ++m_live; }
	/// erase one member; returns the member after it (the slot becomes null)
	iterator erase(iterator it)
	{
		if (m_v[it.i]) { m_v[it.i] = nullptr; --m_live; }
		return ++it;
	}
	/// empty every slot (the vector itself keeps its size until gxCompact)
	void gxNullAll() { for (size_t i = 0; i < m_v.size(); ++i) m_v[i] = nullptr; m_live = 0; }
	void clear() { m_v.clear(); m_live = 0; }
	std::vector<Object *> &gxVec() { return m_v; }
	bool gxHasHoles() const { return m_v.size() != m_live; }
private:
	size_t m_live;
	std::vector<Object *> m_v;
};
