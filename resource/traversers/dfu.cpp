/*****************************************************************************\
 * Copyright 2014 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

extern "C" {
#if HAVE_CONFIG_H
#include "config.h"
#endif
}

#include <cstdlib>
#include <cerrno>
#include <limits>

#include "resource/traversers/dfu.hpp"
#include "resource/schema/perf_data.hpp"

using namespace Flux::resource_model;
using namespace Flux::resource_model::detail;
using namespace Flux::Jobspec;

// Global perf struct from schema
extern struct match_perf_t perf;

////////////////////////////////////////////////////////////////////////////////
// DFU Traverser Private API Definitions
////////////////////////////////////////////////////////////////////////////////

int dfu_traverser_t::is_satisfiable (Jobspec::Jobspec &jobspec,
                                     detail::jobmeta_t &meta,
                                     bool x,
                                     vtx_t root,
                                     std::unordered_map<resource_type_t, int64_t> &dfv)
{
    int rc = 0;
    std::vector<uint64_t> agg;
    subsystem_t dom = get_match_cb ()->dom_subsystem ();

    meta.alloc_type = jobmeta_t::alloc_type_t::AT_SATISFIABILITY;
    planner_multi_t *p = (*get_graph ())[root].idata.subplans.at (dom);
    meta.at = planner_multi_base_time (p) + planner_multi_duration (p) - meta.duration - 1;
    traverser->count_relevant_types (p, dfv, agg);
    if ((rc = traverser->select (jobspec.resources, root, meta, x)) < 0) {
        // Translate resource unavailability to unsatisfiable
        // EBUSY: not available even at far future
        // ERANGE: exceeds total capacity
        if (errno == EBUSY || errno == ERANGE) {
            errno = ENODEV;
        }
        rc = -1;
        traverser->update ();
    }
    m_total_preorder = traverser->get_preorder_count ();
    m_total_postorder = traverser->get_postorder_count ();

    return rc;
}

/* Return false and set why if a slot named by a task has a shape that
 * slot output does not support yet: each task slot must contain only
 * core and gpu leaves (this also excludes nested task slots).
 */
static bool task_slots_supported (const std::vector<Flux::Jobspec::Resource> &resources,
                                  const detail::jobmeta_t &meta,
                                  std::string &why)
{
    for (const auto &r : resources) {
        if ((r.type == slot_rt || r.type == xor_slot_rt) && meta.is_task_label (r.label)) {
            for (const auto &c : r.with) {
                if ((c.type != core_rt && c.type != gpu_rt) || !c.with.empty ()) {
                    why = "task slot '" + r.label + "' contains " + c.type.get ()
                          + "; task slots may only contain core and gpu";
                    return false;
                }
            }
        }
        if (!task_slots_supported (r.with, meta, why))
            return false;
    }
    return true;
}

/* Return false and set why if resources, at any level, contain more than
 * one slot in the same with list.
 */
static bool has_no_sibling_slots (const std::vector<Flux::Jobspec::Resource> &resources,
                                  std::string &why)
{
    int nslots = 0;
    for (const auto &r : resources) {
        if (r.type == slot_rt)
            nslots++;
        if (!has_no_sibling_slots (r.with, why))
            return false;
    }
    if (nslots > 1) {
        why = "sibling slots, which only the flexible traverser supports";
        return false;
    }
    return true;
}

/* The counts a jobspec count allows, from min stepping by the operator
 * up to max. Return false if there are more than limit of them, e.g. for
 * an unbounded max.
 */
static bool allowed_counts (const Flux::Jobspec::Resource &r,
                            std::vector<unsigned> &counts,
                            size_t limit = 1024)
{
    const auto &c = r.count;
    unsigned v = c.min;
    counts.clear ();
    while (v <= c.max) {
        if (counts.size () == limit)
            return false;
        counts.push_back (v);
        uint64_t next;
        switch (c.oper) {
            case '+':
                next = static_cast<uint64_t> (v) + c.operand;
                break;
            case '*':
                next = static_cast<uint64_t> (v) * c.operand;
                break;
            case '^': {
                next = 1;
                for (int i = 0; i < c.operand && next <= c.max; i++)
                    next *= v;
                break;
            }
            default:
                return true;
        }
        // An operator that does not grow v (e.g. 1^2) allows only min
        if (next <= v || next > c.max)
            break;
        v = static_cast<unsigned> (next);
    }
    return true;
}

/* Return true if two jobspec counts allow the same counts, however they
 * are written: count: 2 and {min: 2, max: 2, operator: "*", operand: 2}
 * both request exactly 2.
 */
static bool same_counts (const Flux::Jobspec::Resource &a, const Flux::Jobspec::Resource &b)
{
    std::vector<unsigned> ca, cb;
    bool fa = allowed_counts (a, ca);
    bool fb = allowed_counts (b, cb);
    if (fa && fb)
        return ca == cb;
    if (fa != fb)
        return false;
    // Too many to list (e.g. unbounded): compare how they are written
    return a.count.min == b.count.min && a.count.max == b.count.max && a.count.oper == b.count.oper
           && a.count.operand == b.count.operand;
}

/* Return a jobspec count as text, e.g. "3" or "2-8" or "2+2".
 */
static std::string count_str (const Flux::Jobspec::Resource &r)
{
    std::vector<unsigned> counts;
    if (allowed_counts (r, counts) && counts.size () == 1)
        return std::to_string (counts[0]);
    std::string s = std::to_string (r.count.min);
    if (r.count.max != std::numeric_limits<unsigned int>::max ())
        s += "-" + std::to_string (r.count.max);
    if (r.count.oper != '+' || r.count.operand != 1)
        s += std::string (1, r.count.oper) + std::to_string (r.count.operand);
    else if (r.count.max == std::numeric_limits<unsigned int>::max ())
        s += "+";
    return s;
}

/* Return false and set why if sibling slots, at any level, request
 * different counts. The flexible traverser fills one pool of slots from
 * all siblings, sized by the last sibling's count, so siblings with
 * different counts would get a count that no sibling requested.
 */
static bool sibling_slot_counts_equal (const std::vector<Flux::Jobspec::Resource> &resources,
                                       std::string &why)
{
    const Flux::Jobspec::Resource *first = nullptr;
    for (const auto &r : resources) {
        if (r.type == slot_rt) {
            if (!first) {
                first = &r;
            } else if (!same_counts (r, *first)) {
                why = "sibling slots must request the same count: '" + first->label + "' requests "
                      + count_str (*first) + ", '" + r.label + "' requests " + count_str (r);
                return false;
            }
        }
        if (!sibling_slot_counts_equal (r.with, why))
            return false;
    }
    return true;
}

/* Return false and set why if a set of sibling slot alternatives, at any
 * level, has some members named by a jobspec task and some not. A chosen
 * alternative that no task names would give its resources no task.
 */
static bool slot_alternatives_named (const std::vector<Flux::Jobspec::Resource> &resources,
                                     const detail::jobmeta_t &meta,
                                     std::string &why)
{
    const Flux::Jobspec::Resource *named = nullptr;
    const Flux::Jobspec::Resource *unnamed = nullptr;
    int nalts = 0;
    for (const auto &r : resources) {
        if (r.type == slot_rt || r.type == xor_slot_rt) {
            nalts++;
            if (meta.is_task_label (r.label))
                named = &r;
            else if (!unnamed)
                unnamed = &r;
        }
        if (!slot_alternatives_named (r.with, meta, why))
            return false;
    }
    if (nalts > 1 && named && unnamed) {
        why = "slot alternatives must all be named by jobspec tasks: '" + named->label
              + "' is, but '" + unnamed->label + "' is not";
        return false;
    }
    return true;
}

int dfu_traverser_t::request_feasible (detail::jobmeta_t const &meta,
                                       match_op_t op,
                                       vtx_t root,
                                       std::unordered_map<resource_type_t, int64_t> &dfv)
{
    if (op == match_op_t::MATCH_UNKNOWN)
        return 0;

    const auto target_nodes = dfv[node_rt];
    const bool checking_satisfiability =
        op == match_op_t::MATCH_ALLOCATE_W_SATISFIABILITY || op == match_op_t::MATCH_SATISFIABILITY;

    if ((!meta.constraint) && (target_nodes <= get_graph_db ()->metadata.nodes_up))
        return 0;

    // check if there are enough nodes up at all
    if (target_nodes > get_graph_db ()->metadata.nodes_up) {
        if (op == match_op_t::MATCH_ALLOCATE_ORELSE_RESERVE || op == match_op_t::MATCH_ALLOCATE
            || op == match_op_t::MATCH_WITHOUT_ALLOCATING
            || op == match_op_t::MATCH_WITHOUT_ALLOCATING_FUTURE) {
            errno = EBUSY;
            return -1;
        }
        if (checking_satisfiability) {
            // if we're checking satisfiability, only return here if
            // it's actually unsatisfiable
            errno = ENODEV;
            return -1;
        }
    }

    const auto by_type_iter = get_graph_db ()->metadata.by_type.find (node_rt);
    if (by_type_iter == get_graph_db ()->metadata.by_type.end ())
        return 0;
    auto &all_nodes = by_type_iter->second;

    auto &g = *get_graph ();
    const int64_t graph_end =
        std::chrono::duration_cast<std::chrono::seconds> (
            get_graph_db ()->metadata.graph_duration.graph_end.time_since_epoch ())
            .count ();
    // only the initial time matters for allocate
    const int64_t target_time =
        op == match_op_t::MATCH_ALLOCATE || op == match_op_t::MATCH_WITHOUT_ALLOCATING
            ? meta.at
            : graph_end - 1;
    int feasible_nodes = 0;
    for (auto const &node_vtx : all_nodes) {
        auto const &node = g[node_vtx];
        // if it matches the constraints
        if ((!meta.constraint || meta.constraint->match (node))
            // if it's up and not drained
            && (checking_satisfiability || node.status == resource_pool_t::status_t::UP)
            // if it's available
            && planner_avail_resources_during (node.schedule.plans, target_time, meta.duration)
                   == 1) {
            ++feasible_nodes;
            if (feasible_nodes >= target_nodes) {
                break;
            }
        }
    }
    if (feasible_nodes < target_nodes) {
        // no chance, don't even try
        if (op == match_op_t::MATCH_ALLOCATE_ORELSE_RESERVE || op == match_op_t::MATCH_ALLOCATE
            || op == match_op_t::MATCH_WITHOUT_ALLOCATING
            || op == match_op_t::MATCH_WITHOUT_ALLOCATING_FUTURE) {
            errno = EBUSY;
            return -1;
        }
        if (checking_satisfiability) {
            // if we're checking satisfyability, only return here if
            // it's actually unsatisfiable
            errno = ENODEV;
            return -1;
        }
    }

    return 0;
}

int dfu_traverser_t::schedule (Jobspec::Jobspec &jobspec,
                               detail::jobmeta_t &meta,
                               bool x,
                               match_op_t op,
                               vtx_t root,
                               std::unordered_map<resource_type_t, int64_t> &dfv)
{
    int64_t t = 0;
    int64_t sched_iters = 0;  // Track the schedule iterations in perf stats
    int rc = -1;
    size_t len = 0;
    std::vector<uint64_t> agg;
    uint64_t duration = 0;
    planner_multi_t *p = NULL;
    subsystem_t dom = get_match_cb ()->dom_subsystem ();

    // precheck to see if enough resources are available for this to be feasible
    if ((rc = request_feasible (meta, op, root, dfv)) < 0)
        goto out;

    sched_iters++;
    if ((rc = traverser->select (jobspec.resources, root, meta, x)) == 0) {
        m_total_preorder = traverser->get_preorder_count ();
        m_total_postorder = traverser->get_postorder_count ();
        goto out;
    }

    /* Currently no resources/devices available... Do more... */
    switch (op) {
        case match_op_t::MATCH_ALLOCATE_W_SATISFIABILITY: {
            /* With satisfiability check */
            errno = EBUSY;
            meta.alloc_type = jobmeta_t::alloc_type_t::AT_SATISFIABILITY;
            p = (*get_graph ())[root].idata.subplans.at (dom);
            meta.at = planner_multi_base_time (p) + planner_multi_duration (p) - meta.duration - 1;
            traverser->count_relevant_types (p, dfv, agg);
            if (traverser->select (jobspec.resources, root, meta, x) < 0) {
                // Translate resource unavailability to unsatisfiable
                // EBUSY: not available even at far future
                // ERANGE: exceeds total capacity
                if (errno == EBUSY || errno == ERANGE) {
                    errno = ENODEV;
                }
                traverser->update ();
            }
            m_total_preorder += traverser->get_preorder_count ();
            m_total_postorder += traverser->get_postorder_count ();
            // increment match traversal loop count
            ++sched_iters;
            break;
        }
        case match_op_t::MATCH_ALLOCATE_ORELSE_RESERVE: {
            /* Or else reserve */
            meta.alloc_type = jobmeta_t::alloc_type_t::AT_ALLOC_ORELSE_RESERVE;
        }
            [[fallthrough]];
        case match_op_t::MATCH_WITHOUT_ALLOCATING_FUTURE: {
            /* Seek to first successful match */
            t = meta.at + 1;
            p = (*get_graph ())[root].idata.subplans.at (dom);
            len = planner_multi_resources_len (p);
            duration = meta.duration;
            traverser->count_relevant_types (p, dfv, agg);
            for (t = planner_multi_avail_time_first (p, t, duration, agg.data (), len);
                 (t != -1 && rc);
                 t = planner_multi_avail_time_next (p)) {
                meta.at = t;
                rc = traverser->select (jobspec.resources, root, meta, x);
                m_total_preorder += traverser->get_preorder_count ();
                m_total_postorder += traverser->get_postorder_count ();
                // increment match traversal loop count
                ++sched_iters;
            }
            // The planner layer returns
            //     ENOENT when no scheduleable point exists
            //     ERANGE when the total available core count at the root < the request
            if (rc < 0 && (errno == ENOENT || errno == ERANGE)) {
                errno = EBUSY;
                meta.alloc_type = jobmeta_t::alloc_type_t::AT_SATISFIABILITY;
                meta.at = planner_multi_base_time (p) + planner_multi_duration (p) - duration - 1;
                if (traverser->select (jobspec.resources, root, meta, x) < 0) {
                    // Translate resource unavailability to unsatisfiable
                    // EBUSY: not available even at far future
                    // ERANGE: exceeds total capacity
                    if (errno == EBUSY || errno == ERANGE) {
                        errno = ENODEV;
                    }
                    traverser->update ();
                }
            } else if (rc < 0) {
                m_total_preorder += traverser->get_preorder_count ();
                m_total_postorder += traverser->get_postorder_count ();
                // increment match traversal loop count
                ++sched_iters;
            }
            break;
        }
        case match_op_t::MATCH_ALLOCATE:
            errno = EBUSY;
            break;
        case match_op_t::MATCH_WITHOUT_ALLOCATING:
            errno = EBUSY;
            break;
        default:
            break;
    }

out:
    // Update the perf temporary iteration count. If this schedule invocation
    // corresponds to the max match time this value will be output in the
    // stats RPC.
    perf.tmp_iter_count = sched_iters;
    return rc;
}

////////////////////////////////////////////////////////////////////////////////
// DFU Traverser Public API Definitions
////////////////////////////////////////////////////////////////////////////////

dfu_traverser_t::dfu_traverser_t (std::string policy)
{
    traverser = detail::create_traverser (policy);
}

dfu_traverser_t::dfu_traverser_t (std::shared_ptr<resource_graph_db_t> db,
                                  std::shared_ptr<dfu_match_cb_t> m,
                                  const std::string policy)
{
    traverser = detail::create_traverser (db, m, policy);
}

dfu_traverser_t::dfu_traverser_t (const dfu_traverser_t &o) = default;

dfu_traverser_t &dfu_traverser_t::operator= (const dfu_traverser_t &o) = default;

dfu_traverser_t::~dfu_traverser_t ()
{
}

const resource_graph_t *dfu_traverser_t::get_graph () const
{
    return traverser->get_graph ();
}

const std::shared_ptr<const resource_graph_db_t> dfu_traverser_t::get_graph_db () const
{
    return traverser->get_graph_db ();
}

const std::shared_ptr<const dfu_match_cb_t> dfu_traverser_t::get_match_cb () const
{
    return traverser->get_match_cb ();
}

const std::string &dfu_traverser_t::err_message () const
{
    return traverser->err_message ();
}

const unsigned int dfu_traverser_t::get_total_preorder_count () const
{
    return m_total_preorder;
}

const unsigned int dfu_traverser_t::get_total_postorder_count () const
{
    return m_total_postorder;
}

void dfu_traverser_t::set_graph_db (std::shared_ptr<resource_graph_db_t> g)
{
    traverser->set_graph_db (g);
}

void dfu_traverser_t::set_match_cb (std::shared_ptr<dfu_match_cb_t> m)
{
    traverser->set_match_cb (m);
}

void dfu_traverser_t::clear_err_message ()
{
    traverser->clear_err_message ();
}

bool dfu_traverser_t::is_initialized () const
{
    return m_initialized;
}

int dfu_traverser_t::initialize ()
{
    // Clear the error message to disambiguate errors
    clear_err_message ();

    int rc = 0;
    vtx_t root;
    if (!get_graph () || !get_graph_db () || !get_match_cb ()) {
        errno = EINVAL;
        return -1;
    }

    m_initialized = false;
    traverser->reset_color ();
    for (auto &subsystem : get_match_cb ()->subsystems ()) {
        std::map<resource_type_t, int64_t> from_dfv;
        if (get_graph_db ()->metadata.roots.find (subsystem)
            == get_graph_db ()->metadata.roots.end ()) {
            errno = ENOTSUP;
            rc = -1;
            break;
        }
        root = get_graph_db ()->metadata.roots.at (subsystem);
        rc += traverser->prime_pruning_filter (subsystem, root, from_dfv);
    }
    m_initialized = (rc == 0) ? true : false;
    return rc;
}

int dfu_traverser_t::initialize (std::shared_ptr<resource_graph_db_t> db,
                                 std::shared_ptr<dfu_match_cb_t> m)
{
    set_graph_db (db);
    set_match_cb (m);
    return initialize ();
}

int dfu_traverser_t::run (Jobspec::Jobspec &jobspec,
                          std::shared_ptr<match_writers_t> &writers,
                          match_op_t op,
                          int64_t jobid,
                          int64_t *at)
{
    // Clear the error message to disambiguate errors
    clear_err_message ();

    subsystem_t dom = get_match_cb ()->dom_subsystem ();
    graph_duration_t graph_duration = get_graph_db ()->metadata.graph_duration;
    if (!get_graph () || !get_graph_db ()
        || (get_graph_db ()->metadata.roots.find (dom) == get_graph_db ()->metadata.roots.end ())
        || !get_match_cb () || jobspec.resources.empty ()) {
        errno = EINVAL;
        return -1;
    }

    int rc = -1;
    int64_t graph_end = std::chrono::duration_cast<std::chrono::seconds> (
                            graph_duration.graph_end.time_since_epoch ())
                            .count ();
    detail::jobmeta_t meta;
    vtx_t root = get_graph_db ()->metadata.roots.at (dom);
    bool x = traverser->exclusivity (jobspec.resources, root);
    const auto exclusive_types = traverser->get_exclusive_resource_types ();
    std::unordered_map<resource_type_t, int64_t> dfv;

    traverser->prime_jobspec (jobspec.resources, dfv);
    // prime_jobspec () adds the jobspec's exclusive types to the matcher.
    // Restore them on every early return, or a rejected job would make
    // later jobs exclusive.
    auto fail = [&] (int err) {
        traverser->reset_exclusive_resource_types (exclusive_types);
        errno = err;
        return -1;
    };
    if (meta.build (jobspec, detail::jobmeta_t::alloc_type_t::AT_ALLOC, jobid, *at, graph_duration)
        < 0)
        return fail (errno);

    // Sibling slots need a traverser that can choose between them. The
    // simple traverser would silently use only the last one.
    if (!traverser->sibling_slots_supported ()) {
        std::string why;
        if (!has_no_sibling_slots (jobspec.resources, why)) {
            traverser->add_err_message ("jobspec has " + why + ".\n");
            return fail (ENOTSUP);
        }
    }

    // Sibling slots are alternatives filled from one pool of slots, so
    // they must request the same count.
    {
        std::string why;
        if (!sibling_slot_counts_equal (jobspec.resources, why)) {
            traverser->add_err_message (why + ".\n");
            return fail (ENOTSUP);
        }
    }

    // RFC 20 requires task slot output for more than one task label.
    // Reject shapes it cannot be produced for before matching.
    if (meta.slots_required ()) {
        std::string why;
        // TEMPORARY (flux-framework/flux-core#7523): RFC 20 allows a rank
        // with no task slot (slots: []), but the job shell needs a task on
        // every rank, so an alternative that no task names cannot be run.
        if (!slot_alternatives_named (jobspec.resources, meta, why)) {
            traverser->add_err_message ("jobspec has more than one task slot label: " + why
                                        + ".\n");
            return fail (ENOTSUP);
        }
        if (!task_slots_supported (jobspec.resources, meta, why)) {
            traverser->add_err_message ("jobspec has more than one task slot label: " + why
                                        + ".\n");
            return fail (ENOTSUP);
        }
    }

    // If matching without allocation, set alloc_type to prevent allocation in update
    if (op == match_op_t::MATCH_WITHOUT_ALLOCATING
        || op == match_op_t::MATCH_WITHOUT_ALLOCATING_FUTURE)
        meta.alloc_type = jobmeta_t::alloc_type_t::AT_NO_ALLOC;

    if (op == match_op_t::MATCH_SATISFIABILITY) {
        rc = is_satisfiable (jobspec, meta, x, root, dfv);
        if (rc == 0) {
            traverser->update ();
        }
    } else if ((rc = schedule (jobspec, meta, x, op, root, dfv)) == 0) {
        *at = meta.at;
        if (*at == graph_end) {
            traverser->reset_exclusive_resource_types (exclusive_types);
            // no schedulable point found even at the end of the time, return EBUSY
            errno = EBUSY;
            return -1;
        }
        if (*at < 0 or *at > graph_end) {
            traverser->reset_exclusive_resource_types (exclusive_types);
            errno = EINVAL;
            return -1;
        }
        // If job ends after the resource graph expires, reduce the duration
        // so it coincides with the graph expiration. Note that we could
        // arguably return ENOTSUP/EINVAL instead. Also note that we
        // know *at < graph_end from the previous check, and meta.duration
        // is < int64_t max from meta.build.
        if ((*at + static_cast<int64_t> (meta.duration)) > graph_end)
            meta.duration = graph_end - *at;
        // returns 0 or -1
        rc = traverser->update (root, writers, meta);
    }
    // returns 0 or -1
    rc += traverser->reset_exclusive_resource_types (exclusive_types);

    return rc;
}

int dfu_traverser_t::run (const std::string &str,
                          std::shared_ptr<match_writers_t> &writers,
                          std::shared_ptr<resource_reader_base_t> &reader,
                          int64_t id,
                          int64_t at,
                          uint64_t duration)
{
    // Clear the error message to disambiguate errors
    clear_err_message ();

    if (!get_match_cb () || !get_graph () || !get_graph_db () || !reader || at < 0) {
        errno = EINVAL;
        return -1;
    }

    subsystem_t dom = get_match_cb ()->dom_subsystem ();
    if (get_graph_db ()->metadata.roots.find (dom) == get_graph_db ()->metadata.roots.end ()) {
        errno = EINVAL;
        return -1;
    }

    vtx_t root = get_graph_db ()->metadata.roots.at (dom);
    detail::jobmeta_t meta;
    meta.jobid = id;
    meta.at = at;
    meta.duration = duration;

    return traverser->update (root, writers, str, reader, meta);
}

int dfu_traverser_t::find (std::shared_ptr<match_writers_t> &writers, const std::string &criteria)
{
    // Clear the error message to disambiguate errors
    clear_err_message ();
    return traverser->find (writers, criteria);
}

int dfu_traverser_t::remove (int64_t jobid)
{
    int rc = 0;
    // Clear the error message to disambiguate errors
    clear_err_message ();

    subsystem_t dom = get_match_cb ()->dom_subsystem ();
    if (!get_graph () || !get_graph_db ()
        || get_graph_db ()->metadata.roots.find (dom) == get_graph_db ()->metadata.roots.end ()
        || !get_match_cb ()) {
        errno = EINVAL;
        return -1;
    }

    vtx_t root = get_graph_db ()->metadata.roots.at (dom);

    rc = traverser->remove (root, jobid);
    m_total_preorder = traverser->get_preorder_count ();
    m_total_postorder = traverser->get_postorder_count ();
    return rc;
}

int dfu_traverser_t::remove (const std::string &R_to_cancel,
                             std::shared_ptr<resource_reader_base_t> &reader,
                             int64_t jobid,
                             bool &full_cancel)
{
    int rc = 0;
    // Clear the error message to disambiguate errors
    clear_err_message ();

    subsystem_t dom = get_match_cb ()->dom_subsystem ();
    if (!get_graph () || !get_graph_db ()
        || get_graph_db ()->metadata.roots.find (dom) == get_graph_db ()->metadata.roots.end ()
        || !get_match_cb ()) {
        errno = EINVAL;
        return -1;
    }

    vtx_t root = get_graph_db ()->metadata.roots.at (dom);
    rc = traverser->remove (root, R_to_cancel, reader, jobid, full_cancel);
    m_total_preorder = traverser->get_preorder_count ();
    m_total_postorder = traverser->get_postorder_count ();
    return rc;
}

int dfu_traverser_t::remove (const std::set<int64_t> &ranks)
{
    int rc = 0;
    // Clear the error message to disambiguate errors
    clear_err_message ();

    subsystem_t dom = get_match_cb ()->dom_subsystem ();
    if (!get_graph () || !get_graph_db ()
        || get_graph_db ()->metadata.roots.find (dom) == get_graph_db ()->metadata.roots.end ()
        || !get_match_cb ()) {
        errno = EINVAL;
        return -1;
    }

    vtx_t root = get_graph_db ()->metadata.roots.at (dom);
    rc = traverser->remove (root, ranks);
    m_total_preorder = traverser->get_preorder_count ();
    m_total_postorder = traverser->get_postorder_count ();
    return rc;
}

int dfu_traverser_t::mark (const std::string &root_path, resource_pool_t::status_t status)
{
    // Clear the error message to disambiguate errors
    clear_err_message ();
    return traverser->mark (root_path, status);
}

int dfu_traverser_t::mark (std::set<int64_t> &ranks, resource_pool_t::status_t status)
{
    // Clear the error message to disambiguate errors
    clear_err_message ();
    return traverser->mark (ranks, status);
}

int dfu_traverser_t::remove_subgraph (const std::string &target)
{
    clear_err_message ();
    return traverser->remove_subgraph (target);
}

int dfu_traverser_t::remove_subgraph (const std::set<int64_t> &ranks)
{
    clear_err_message ();
    return traverser->remove_subgraph (ranks);
}

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */
