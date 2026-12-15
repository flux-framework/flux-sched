/*****************************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

/* Unit tests for the state that carries task slot identity through
 * matching: jobspec task labels, slot tokens on edge groups, the
 * attempt-local candidate registry, and slot membership on edges.
 */

extern "C" {
#if HAVE_CONFIG_H
#include <config.h>
#endif
}

#include <algorithm>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "resource/libjobspec/jobspec.hpp"
#include "resource/evaluators/edge_eval_api.hpp"
#include "resource/schema/infra_data.hpp"
#include "resource/traversers/dfu_impl.hpp"

using namespace Flux::resource_model;
using namespace Flux::resource_model::detail;
using alloc_type_t = jobmeta_t::alloc_type_t;

namespace {

const char *two_label_jobspec = R"(
version: 9999
resources:
  - type: node
    count: 1
    with:
      - type: xor_slot
        count: 2
        label: gpu_opt
        with:
          - type: core
            count: 2
          - type: gpu
            count: 1
      - type: xor_slot
        count: 2
        label: cpu_opt
        with:
          - type: core
            count: 2
tasks:
  - command: [ "a" ]
    slot: gpu_opt
    count:
      per_slot: 2
  - command: [ "b" ]
    slot: cpu_opt
    count:
      per_slot: 1
attributes:
  system:
    duration: 3600
)";

const char *one_label_jobspec = R"(
version: 9999
resources:
  - type: node
    count: 1
    with:
      - type: slot
        count: 1
        label: default
        with:
          - type: core
            count: 1
tasks:
  - command: [ "a" ]
    slot: default
    count:
      per_slot: 1
attributes:
  system:
    duration: 3600
)";

int build_meta (jobmeta_t &m, const char *spec)
{
    Flux::Jobspec::Jobspec js{std::string{spec}};
    graph_duration_t gd{};
    return m.build (js, alloc_type_t::AT_ALLOC, 1, 0, gd);
}

}  // namespace

TEST_CASE ("jobmeta extracts distinct task labels", "[slot_capture]")
{
    jobmeta_t m;
    REQUIRE (build_meta (m, two_label_jobspec) == 0);
    REQUIRE (m.task_labels.size () == 2);
    REQUIRE (m.is_task_label ("gpu_opt"));
    REQUIRE (m.is_task_label ("cpu_opt"));
    REQUIRE_FALSE (m.is_task_label ("default"));
    REQUIRE (m.slots_required ());
}

TEST_CASE ("one task label does not require slots", "[slot_capture]")
{
    jobmeta_t m;
    REQUIRE (build_meta (m, one_label_jobspec) == 0);
    REQUIRE (m.task_labels.size () == 1);
    REQUIRE_FALSE (m.slots_required ());
}

TEST_CASE ("rebuilding jobmeta replaces task labels", "[slot_capture]")
{
    jobmeta_t m;
    REQUIRE (build_meta (m, two_label_jobspec) == 0);
    REQUIRE (build_meta (m, one_label_jobspec) == 0);
    REQUIRE (m.task_labels.size () == 1);
    REQUIRE_FALSE (m.is_task_label ("gpu_opt"));
}

TEST_CASE ("egroup copy preserves the slot token", "[slot_capture]")
{
    eval_egroup_t a (10, 1, 0, 1, false);
    a.slot_token = 7;
    eval_egroup_t b (a);
    REQUIRE (b.slot_token == 7);
    eval_egroup_t c;
    c = a;
    REQUIRE (c.slot_token == 7);
}

TEST_CASE ("egroup sort and merge preserve slot tokens", "[slot_capture]")
{
    evals_t ev (0, resource_type_t{"slot"});
    for (uint64_t t = 1; t <= 4; ++t) {
        eval_egroup_t g (static_cast<int64_t> (t * 10), 1, 0, 1, false);
        g.slot_token = t;
        ev.add (g);
    }
    evals_t other (0, resource_type_t{"slot"});
    eval_egroup_t g5 (5, 1, 0, 1, false);
    g5.slot_token = 5;
    other.add (g5);
    REQUIRE (ev.merge (other) == 0);
    // choose_best_k sorts the groups; tokens must follow their groups
    REQUIRE (ev.choose_best_k (5, fold::greater ()) == 0);
    for (unsigned int i = 0; i < 5; ++i) {
        const eval_egroup_t &g = ev.at (i);
        REQUIRE (static_cast<uint64_t> (g.score) == (g.slot_token == 5 ? 5 : g.slot_token * 10));
    }
    // copying the evaluator copies groups with their tokens
    evals_t copy (ev);
    REQUIRE (copy.at (0).slot_token == ev.at (0).slot_token);
}

TEST_CASE ("capture tokens are distinct and reset per attempt", "[slot_capture]")
{
    slot_capture_t cap;
    cap.reset (3);
    slot_candidate_t a;
    a.label = "task";
    slot_candidate_t b;
    b.label = "task";  // same label, different occurrence
    uint64_t ta = cap.add (std::move (a));
    uint64_t tb = cap.add (std::move (b));
    REQUIRE (ta != 0);
    REQUIRE (tb != 0);
    REQUIRE (ta != tb);
    REQUIRE (cap.get (ta)->label == "task");
    REQUIRE (cap.get (0) == nullptr);
    REQUIRE (cap.get (tb + 1) == nullptr);
    cap.reset (4);
    REQUIRE (cap.epoch == 4);
    REQUIRE (cap.candidates.empty ());
    REQUIRE (cap.get (ta) == nullptr);
}

TEST_CASE ("edge slot membership is epoch scoped", "[slot_capture]")
{
    relation_infra_t r;
    REQUIRE (r.get_slot_token (1) == 0);
    REQUIRE (r.set_slot_member (2, 1) == 0);
    REQUIRE (r.get_slot_token (1) == 2);
    // a later epoch does not see stale membership
    REQUIRE (r.get_slot_token (2) == 0);
    // restamping for the traversal update leaves membership intact
    r.set_for_trav_update (1, 1, 1);
    REQUIRE (r.get_slot_token (1) == 2);
    // the same token again is idempotent
    REQUIRE (r.set_slot_member (2, 1) == 0);
    REQUIRE_FALSE (r.slot_member_ambiguous (1));
    // a different token in the same epoch is ambiguous, not last-wins
    REQUIRE (r.set_slot_member (3, 1) == -1);
    REQUIRE (r.slot_member_ambiguous (1));
    REQUIRE (r.get_slot_token (1) == 2);
    // a new epoch starts clean
    REQUIRE (r.set_slot_member (3, 2) == 0);
    REQUIRE_FALSE (r.slot_member_ambiguous (2));
    REQUIRE (r.get_slot_token (2) == 3);
    r.scrub ();
    REQUIRE (r.get_slot_token (2) == 0);
}
