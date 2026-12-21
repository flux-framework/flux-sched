/*****************************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

/* Unit tests for the pruning aggregates that the flexible traverser
 * computes for or_slots. The aggregates are lower bounds: a subtree is
 * pruned when it lacks them, so they must not exceed what the smallest
 * alternative needs, in either order of the alternatives.
 */

extern "C" {
#if HAVE_CONFIG_H
#include <config.h>
#endif
}

#include <string>
#include <unordered_map>

#include <catch2/catch_test_macros.hpp>

#include "resource/libjobspec/jobspec.hpp"
#include "resource/policies/dfu_match_policy_factory.hpp"
#include "resource/traversers/dfu_flexible.hpp"

using namespace Flux::Jobspec;
using namespace Flux::resource_model;

namespace {

using aggregates_t = std::unordered_map<resource_type_t, int64_t>;

/* Prime the jobspec in yaml with core and gpu as pruning types, and
 * return the aggregates of its top-level resource (the node).
 */
aggregates_t prime (const std::string &yaml, int passes = 1)
{
    auto matcher = create_match_cb ("high");
    REQUIRE (matcher);
    subsystem_t containment{"containment"};
    REQUIRE (matcher->add_subsystem (containment, "*") == 0);
    REQUIRE (matcher->set_pruning_types_w_spec (containment, "ALL:core,ALL:gpu") == 0);
    dfu_flexible_t traverser (nullptr, matcher);
    Jobspec jobspec (yaml);
    aggregates_t root;
    for (int i = 0; i < passes; i++) {
        root.clear ();
        traverser.prime_jobspec (jobspec.resources, root);
    }
    REQUIRE (jobspec.resources.size () == 1);
    return jobspec.resources[0].user_data;
}

int64_t get (const aggregates_t &a, const char *type)
{
    auto it = a.find (resource_type_t{type});
    return it == a.end () ? 0 : it->second;
}

std::string node (const std::string &with)
{
    return "version: 9999\n"
           "resources:\n"
           "  - type: node\n"
           "    count: 1\n"
           "    with:\n"
           + with
           + "tasks:\n"
             "  - command: [ \"app\" ]\n"
             "    slot: a\n"
             "    count:\n"
             "      per_slot: 1\n"
             "attributes:\n"
             "  system:\n"
             "    duration: 3600\n";
}

std::string slot (const char *label, int count, const std::string &with)
{
    return std::string ("      - type: slot\n") + "        count: " + std::to_string (count) + "\n"
           + "        label: " + label + "\n" + "        with:\n" + with;
}

std::string leaf (const char *type, int count)
{
    return std::string ("          - type: ") + type + "\n"
           + "            count: " + std::to_string (count) + "\n";
}

}  // namespace

TEST_CASE ("or_slot aggregates take the minimum of the alternatives",
           "[resource][traversers][flexible]")
{
    auto a = slot ("a", 1, leaf ("core", 8));
    auto b = slot ("b", 1, leaf ("core", 200));
    CHECK (get (prime (node (a + b)), "core") == 8);
    CHECK (get (prime (node (b + a)), "core") == 8);
}

TEST_CASE ("or_slot aggregates count a type one alternative lacks as zero",
           "[resource][traversers][flexible]")
{
    auto cores = slot ("a", 1, leaf ("core", 40));
    auto gpus = slot ("b", 1, leaf ("gpu", 1));
    for (const auto &with : {cores + gpus, gpus + cores}) {
        auto agg = prime (node (with));
        CHECK (get (agg, "core") == 0);
        CHECK (get (agg, "gpu") == 0);
    }
}

TEST_CASE ("or_slot aggregates scale each alternative by its own count",
           "[resource][traversers][flexible]")
{
    auto a = slot ("a", 2, leaf ("core", 4));
    auto b = slot ("b", 1, leaf ("core", 6));
    CHECK (get (prime (node (a + b)), "core") == 6);
    CHECK (get (prime (node (b + a)), "core") == 6);
}

TEST_CASE ("required siblings add to the or_slot minimum", "[resource][traversers][flexible]")
{
    std::string gpu = "      - type: gpu\n        count: 2\n";
    auto a = slot ("a", 1, leaf ("core", 8));
    auto b = slot ("b", 1, leaf ("core", 4));
    for (const auto &with : {gpu + a + b, a + b + gpu, a + gpu + b}) {
        auto agg = prime (node (with));
        CHECK (get (agg, "core") == 4);
        CHECK (get (agg, "gpu") == 2);
    }
}

TEST_CASE ("priming a jobspec again gives the same aggregates", "[resource][traversers][flexible]")
{
    auto a = slot ("a", 1, leaf ("core", 8));
    auto b = slot ("b", 1, leaf ("core", 200));
    auto agg = prime (node (a + b), 3);
    CHECK (get (agg, "core") == 8);
}
