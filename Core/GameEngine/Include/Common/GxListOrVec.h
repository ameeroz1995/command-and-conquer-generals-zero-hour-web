// GxListOrVec.h (web port, phase 12): a short per-unit list that is either the original std::list or a kept
// std::vector (no allocation per entry), chosen once while it is empty (setVec) and kept for its life, so a
// Settings switch can be toggled mid-game and every unit still runs its own list exactly as before. It has
// the std::list calls the callers use (begin / end / erase / push_back / clear / size / empty, iterators that
// work with std::find); entries keep their order and erase returns the next entry, as with the list.
#pragma once

#include <list>
#include <vector>
#include <iterator>
#include <cstddef>

template <class T>
class GxListOrVec
{
public:
	typedef T value_type;

	template <class LI, class Ref, class Ptr, class Owner>
	class Iter
	{
	public:
		typedef std::forward_iterator_tag iterator_category;
		typedef T value_type;
		typedef std::ptrdiff_t difference_type;
		typedef Ptr pointer;
		typedef Ref reference;
		Iter() : m_c(nullptr), m_i(0) {}
		Iter(Owner *c, LI li, size_t i) : m_c(c), m_li(li), m_i(i) {}
		template <class LI2, class R2, class P2, class O2>
		Iter(const Iter<LI2, R2, P2, O2> &o) : m_c(o.m_c), m_li(o.m_li), m_i(o.m_i) {}	// iterator -> const_iterator
		Ref operator*() const { return m_c->m_vec ? m_c->m_v[m_i] : *m_li; }
		Ptr operator->() const { return &**this; }
		Iter &operator++() { if (m_c->m_vec) ++m_i; else ++m_li; return *this; }
		Iter operator++(int) { Iter t = *this; ++*this; return t; }
		bool operator==(const Iter &o) const { return m_c->m_vec ? m_i == o.m_i : m_li == o.m_li; }
		bool operator!=(const Iter &o) const { return !(*this == o); }
		Owner *m_c;
		LI m_li;
		size_t m_i;
	};
	typedef Iter<typename std::list<T>::iterator, T &, T *, GxListOrVec> iterator;
	typedef Iter<typename std::list<T>::const_iterator, const T &, const T *, const GxListOrVec> const_iterator;

	/// pick the storage; only while empty (otherwise ignored, so entries never move between the two)
	void setVec(bool vec) { if (empty()) m_vec = vec; }
	bool isVec() const { return m_vec; }

	iterator begin() { return iterator(this, m_l.begin(), 0); }
	iterator end() { return iterator(this, m_l.end(), m_v.size()); }
	const_iterator begin() const { return const_iterator(this, m_l.begin(), 0); }
	const_iterator end() const { return const_iterator(this, m_l.end(), m_v.size()); }
	size_t size() const { return m_vec ? m_v.size() : m_l.size(); }
	bool empty() const { return m_vec ? m_v.empty() : m_l.empty(); }
	void clear() { m_l.clear(); m_v.clear(); }	// the vector keeps its capacity
	void push_back(const T &x) { if (m_vec) m_v.push_back(x); else m_l.push_back(x); }
	iterator erase(iterator it)
	{
		if (m_vec) { m_v.erase(m_v.begin() + it.m_i); return iterator(this, m_l.end(), it.m_i); }
		return iterator(this, m_l.erase(it.m_li), 0);
	}

	/// save / load / CRC through the game's std::list xfer calls (same bytes as before)
	template <class X, class Fn>
	void xferAsList(X *xfer, Fn fn)
	{
		if (!m_vec) { (xfer->*fn)(&m_l); return; }
		std::list<T> tmp(m_v.begin(), m_v.end());
		(xfer->*fn)(&tmp);
		m_v.assign(tmp.begin(), tmp.end());
	}

private:
	std::list<T> m_l;
	std::vector<T> m_v;
	bool m_vec = false;
};
