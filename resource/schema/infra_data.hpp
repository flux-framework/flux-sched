/*****************************************************************************\
 * Copyright 2021 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

#ifndef INFRA_DATA_HPP
#define INFRA_DATA_HPP

#include <map>
#include <cstdint>
#include <limits>
#include "resource/schema/data_std.hpp"
#include "resource/schema/ephemeral.hpp"
#include "resource/planner/c/planner_multi.h"

namespace Flux {
namespace resource_model {

/*! Base type to organize the data supporting scheduling infrastructure's
 * operations (e.g., graph organization, coloring and edge evaluation).
 */
struct infra_base_t {
    infra_base_t ();
    infra_base_t (const infra_base_t &o);
    infra_base_t &operator= (const infra_base_t &o);
    virtual ~infra_base_t ();
    virtual void scrub () = 0;

    intern::interned_key_vec<subsystem_t, bool> member_of;
};

struct pool_infra_t : public infra_base_t {
    pool_infra_t ();
    pool_infra_t (const pool_infra_t &o);
    pool_infra_t &operator= (const pool_infra_t &o);
    bool operator== (const pool_infra_t &o) const;
    bool equal_except_color (const pool_infra_t &o) const;
    virtual ~pool_infra_t ();
    virtual void scrub ();

    std::map<int64_t, int64_t> tags;
    std::map<int64_t, int64_t> x_spans;
    std::map<int64_t, int64_t> job2span;
    planner_t *x_checker = NULL;
    subsystem_key_vec<planner_multi_t *> subplans;
    subsystem_key_vec<uint64_t> colors;
    ephemeral_t ephemeral;
};

class relation_infra_t : public infra_base_t {
   public:
    relation_infra_t ();
    relation_infra_t (const relation_infra_t &o);
    relation_infra_t &operator= (const relation_infra_t &o);
    virtual ~relation_infra_t ();
    virtual void scrub ();

    void set_for_trav_update (uint64_t needs, int exclusive, uint64_t sequence_number);

    uint64_t get_needs () const;
    int get_exclusive () const;
    uint64_t get_sequence_number () const;
    uint64_t get_weight () const;
    void set_weight (uint64_t);

    /*! Task slot membership of this edge, kept separately from the
     *  traversal update fields above so that restamping an edge for the
     *  update traversal does not erase it.
     *
     *  \param token     attempt-local slot candidate token (nonzero)
     *  \param epoch     traversal sequence number of the attempt
     *  \return          0 on success; -1 if the edge already belongs to a
     *                   different slot candidate in the same epoch, in
     *                   which case the membership is marked ambiguous.
     */
    int set_slot_member (uint64_t token, uint64_t epoch);
    //! Slot candidate token if a member in epoch, else 0
    uint64_t get_slot_token (uint64_t epoch) const;
    //! True if membership in epoch is ambiguous
    bool slot_member_ambiguous (uint64_t epoch) const;

   private:
    uint64_t m_needs = 0;
    uint64_t m_sequence_number = 0;
    uint64_t m_weight = std::numeric_limits<uint64_t>::max ();
    int m_exclusive = 0;
    uint64_t m_slot_token = 0;
    uint64_t m_slot_epoch = 0;
    bool m_slot_ambiguous = false;
};

}  // namespace resource_model
}  // namespace Flux

#endif  // INFRA_DATA_HPP

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */
