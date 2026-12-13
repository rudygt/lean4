/*
Copyright (c) 2024 Amazon.com, Inc. or its affiliates. All Rights Reserved.
Released under Apache 2.0 license as described in the file LICENSE.

Author: Leonardo de Moura
*/
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include "runtime/object_ref.h"
#include "util/alloc.h"

namespace lean {
extern "C" LEAN_EXPORT uint8 lean_sharecommon_eq(b_obj_arg o1, b_obj_arg o2);
extern "C" LEAN_EXPORT uint64_t lean_sharecommon_hash(b_obj_arg o);

/*
Flat open-addressing tables for `sharecommon_quick_fn`: one array each, power-of-two capacity, linear
probing, no deletion, `nullptr` marks a free slot. `ShareCommon.shareCommon'` builds both tables from
scratch on every call (once per `by` block over the goal and its local context, once per definition),
and the node-based `std::unordered_map`/`set` used before allocated a node per entry and divided by a
prime bucket count on every lookup. Lookups and inserts mean the same as before, so results do not change.
*/
inline size_t sharecommon_slot(uint64_t h, size_t mask) {
    // Fibonacci hashing: mixes the low bits, which are constant for aligned pointers.
    return static_cast<size_t>((h * 0x9E3779B97F4A7C15ull) >> 32) & mask;
}

/* Pointer-keyed map. */
class sharecommon_ptr_map {
    struct entry { lean_object * m_key; lean_object * m_val; };
    entry * m_table    = nullptr;
    size_t  m_capacity = 0;
    size_t  m_size     = 0;
    void grow();
public:
    sharecommon_ptr_map() {}
    sharecommon_ptr_map(sharecommon_ptr_map const &) = delete;
    sharecommon_ptr_map & operator=(sharecommon_ptr_map const &) = delete;
    ~sharecommon_ptr_map() { if (m_table) lean::allocator<entry>().deallocate(m_table, m_capacity); }
    /* The value stored for `k`, or `nullptr`. */
    lean_object * find(lean_object * k) const {
        if (m_capacity == 0) return nullptr;
        size_t mask = m_capacity - 1;
        for (size_t i = sharecommon_slot(reinterpret_cast<uintptr_t>(k), mask); ; i = (i + 1) & mask) {
            entry const & e = m_table[i];
            if (e.m_key == k) return e.m_val;
            if (e.m_key == nullptr) return nullptr;
        }
    }
    /* Adds `k ↦ v` unless `k` is already present, like `std::unordered_map::insert`. */
    void insert(lean_object * k, lean_object * v) {
        if (2 * (m_size + 1) > m_capacity) grow();
        size_t mask = m_capacity - 1;
        for (size_t i = sharecommon_slot(reinterpret_cast<uintptr_t>(k), mask); ; i = (i + 1) & mask) {
            entry & e = m_table[i];
            if (e.m_key == k) return;
            if (e.m_key == nullptr) { e.m_key = k; e.m_val = v; m_size++; return; }
        }
    }
};

/* Set of objects up to `lean_sharecommon_eq`, keeping each object's `lean_sharecommon_hash`. */
class sharecommon_obj_set {
    struct entry { lean_object * m_obj; uint64_t m_hash; };
    entry * m_table    = nullptr;
    size_t  m_capacity = 0;
    size_t  m_size     = 0;
    void grow();
public:
    sharecommon_obj_set() {}
    sharecommon_obj_set(sharecommon_obj_set const &) = delete;
    sharecommon_obj_set & operator=(sharecommon_obj_set const &) = delete;
    ~sharecommon_obj_set() { if (m_table) lean::allocator<entry>().deallocate(m_table, m_capacity); }
    /* The element equal to `o`, whose hash is `h`, or `nullptr`. */
    lean_object * find(lean_object * o, uint64_t h) const {
        if (m_capacity == 0) return nullptr;
        size_t mask = m_capacity - 1;
        for (size_t i = sharecommon_slot(h, mask); ; i = (i + 1) & mask) {
            entry const & e = m_table[i];
            if (e.m_obj == nullptr) return nullptr;
            if (e.m_hash == h && lean_sharecommon_eq(e.m_obj, o)) return e.m_obj;
        }
    }
    lean_object * find(lean_object * o) const { return find(o, lean_sharecommon_hash(o)); }
    /* Adds `o`, whose hash is `h`. No element may be equal to `o`. */
    void insert_new(lean_object * o, uint64_t h) {
        if (2 * (m_size + 1) > m_capacity) grow();
        size_t mask = m_capacity - 1;
        size_t i = sharecommon_slot(h, mask);
        while (m_table[i].m_obj != nullptr) i = (i + 1) & mask;
        m_table[i].m_obj = o; m_table[i].m_hash = h; m_size++;
    }
};

/*
A faster version of `sharecommon_fn` which only uses a local state.
It optimizes the number of RC operations, the strategy for caching results,
and uses flat hash tables.
*/
class LEAN_EXPORT sharecommon_quick_fn {
protected:
    /*
    We use `m_cache` to ensure we do **not** traverse a DAG as a tree.
    We use pointer equality for this collection.
    */
    sharecommon_ptr_map m_cache;
    /* Set of maximally shared terms. AKA hash-consing table. */
    sharecommon_obj_set m_set;
    /*
    If `true`, `check_cache` will also check `m_set`.
    This is useful when the input term may contain terms that have already
    been hashconsed.
    */
    bool m_check_set;

    lean_object * check_cache(lean_object * a);
    lean_object * save(lean_object * a, lean_object * new_a);
    lean_object * visit_terminal(lean_object * a);
    lean_object * visit_array(lean_object * a);
    lean_object * visit_ctor(lean_object * a);
    lean_object * visit(lean_object * a);
public:
    sharecommon_quick_fn(bool s = false):m_check_set(s) {}
    void set_check_set(bool f) { m_check_set = f; }
    lean_object * operator()(lean_object * a) {
        return visit(a);
    }
};

/*
Similar to `sharecommon_quick_fn`, but we save the entry points and result values to ensure
they are not deleted.
*/
class LEAN_EXPORT sharecommon_persistent_fn : private sharecommon_quick_fn {
    std::vector<object_ref> m_saved;
public:
    sharecommon_persistent_fn(bool s = false):sharecommon_quick_fn(s) {}
    void set_check_set(bool f) { m_check_set = f; }
    lean_object * operator()(lean_object * e);
};

};
