/*****************************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

/* Unit tests for RFC 20 task slot groups in the R_lite based writers.
 */

#include <catch2/catch_test_macros.hpp>

#include <map>
#include <sstream>
#include <string>
#include <vector>

extern "C" {
#include <jansson.h>
}

#include "resource/writers/match_writers.hpp"

using namespace Flux::resource_model;

namespace {

// Two nodes (rank 0 and 1), each with cores 0-3 and gpus 0-1.
struct graph_fixture {
    resource_graph_t g;
    std::map<int64_t, vtx_t> node;
    std::map<std::pair<int64_t, int64_t>, vtx_t> core, gpu;

    graph_fixture ()
    {
        for (int64_t r = 0; r < 2; ++r) {
            vtx_t n = boost::add_vertex (g);
            g[n].type = node_rt;
            g[n].rank = r;
            g[n].id = r;
            g[n].name = "node" + std::to_string (r);
            node[r] = n;
            for (int64_t i = 0; i < 4; ++i) {
                vtx_t c = boost::add_vertex (g);
                g[c].type = core_rt;
                g[c].rank = r;
                g[c].id = i;
                core[{r, i}] = c;
            }
            for (int64_t i = 0; i < 2; ++i) {
                vtx_t c = boost::add_vertex (g);
                g[c].type = gpu_rt;
                g[c].rank = r;
                g[c].id = i;
                gpu[{r, i}] = c;
            }
        }
    }

    // Emit a node and the given leaves the way upd_dfv () does: leaves
    // first (postorder), then the node.
    void emit (match_writers_t &w,
               int64_t r,
               const std::vector<int64_t> &cores,
               const std::vector<int64_t> &gpus)
    {
        std::map<std::string, std::string> agf;
        for (auto i : cores)
            REQUIRE (w.emit_vtx ("", g, core.at ({r, i}), 1, agf, true, false) == 0);
        for (auto i : gpus)
            REQUIRE (w.emit_vtx ("", g, gpu.at ({r, i}), 1, agf, true, false) == 0);
        REQUIRE (w.emit_vtx ("", g, node.at (r), 1, agf, false, false) == 0);
    }
};

task_slot_t make_slot (int64_t rank,
                       const std::string &label,
                       std::vector<int64_t> cores,
                       std::vector<int64_t> gpus = {},
                       int64_t count = 1)
{
    task_slot_t t;
    t.rank = rank;
    t.label = label;
    t.count = count;
    t.ids[core_rt] = cores;
    if (!gpus.empty ())
        t.ids[gpu_rt] = gpus;
    return t;
}

json_t *emit (match_writers_t &w)
{
    json_t *o = nullptr;
    REQUIRE (w.emit_json (&o) >= 0);
    REQUIRE (o != nullptr);
    return o;
}

std::string dump (json_t *o)
{
    char *s = json_dumps (o, JSON_COMPACT | JSON_SORT_KEYS);
    std::string r = s ? s : "";
    free (s);
    return r;
}

std::string rlite_of (json_t *R)
{
    return dump (json_object_get (json_object_get (R, "execution"), "R_lite"));
}

json_t *nslots_of (json_t *R)
{
    return json_object_get (json_object_get (R, "execution"), "nslots");
}

}  // namespace

TEST_CASE ("rv1_nosched emits slot groups and nslots", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    REQUIRE (w.emit_slots ({make_slot (0, "cpu", {0, 1}), make_slot (0, "gpu", {2, 3}, {0})}) == 0);
    f.emit (w, 0, {0, 1, 2, 3}, {0, 1});
    REQUIRE (w.finish_slots () == 0);
    json_t *R = emit (w);
    REQUIRE (rlite_of (R)
             == "[{\"children\":{\"core\":\"0-3\",\"gpu\":\"0-1\"},\"rank\":\"0\","
                "\"slots\":[{\"core\":\"0-1\",\"count\":1,\"label\":\"cpu\"},"
                "{\"core\":\"2-3\",\"count\":1,\"gpu\":\"0\",\"label\":\"gpu\"}]}]");
    REQUIRE (json_integer_value (nslots_of (R)) == 2);
    REQUIRE (json_object_get (R, "scheduling") == nullptr);
    json_decref (R);
}

TEST_CASE ("no slots means no slots keys", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    f.emit (w, 0, {0, 1}, {});
    json_t *R = emit (w);
    REQUIRE (rlite_of (R) == "[{\"children\":{\"core\":\"0-1\"},\"rank\":\"0\"}]");
    REQUIRE (nslots_of (R) == nullptr);
    json_decref (R);
}

TEST_CASE ("equal children and equal groups compress across ranks", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0, 1}),
                            make_slot (0, "b", {2, 3}),
                            make_slot (1, "a", {0, 1}),
                            make_slot (1, "b", {2, 3})})
             == 0);
    f.emit (w, 0, {0, 1, 2, 3}, {});
    f.emit (w, 1, {0, 1, 2, 3}, {});
    REQUIRE (w.finish_slots () == 0);
    json_t *R = emit (w);
    json_t *rl = json_object_get (json_object_get (R, "execution"), "R_lite");
    REQUIRE (json_array_size (rl) == 1);
    REQUIRE (std::string (json_string_value (json_object_get (json_array_get (rl, 0), "rank")))
             == "0-1");
    // nslots counts the groups of every rank in the entry
    REQUIRE (json_integer_value (nslots_of (R)) == 4);
    json_decref (R);
}

TEST_CASE ("equal children with different groups stay separate", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0, 1}),
                            make_slot (0, "b", {2, 3}),
                            make_slot (1, "b", {0, 1}),
                            make_slot (1, "a", {2, 3})})
             == 0);
    f.emit (w, 0, {0, 1, 2, 3}, {});
    f.emit (w, 1, {0, 1, 2, 3}, {});
    json_t *R = emit (w);
    json_t *rl = json_object_get (json_object_get (R, "execution"), "R_lite");
    REQUIRE (json_array_size (rl) == 2);
    REQUIRE (json_integer_value (nslots_of (R)) == 4);
    // nodelist stays aligned with sorted ranks
    REQUIRE (dump (json_object_get (json_object_get (R, "execution"), "nodelist"))
             == "[\"node[0-1]\"]");
    json_decref (R);
}

TEST_CASE ("repeated label with different shapes keeps both groups", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    REQUIRE (w.emit_slots ({make_slot (0, "t", {0}, {0}), make_slot (0, "t", {1, 2, 3})}) == 0);
    f.emit (w, 0, {0, 1, 2, 3}, {0});
    json_t *R = emit (w);
    REQUIRE (rlite_of (R)
             == "[{\"children\":{\"core\":\"0-3\",\"gpu\":\"0\"},\"rank\":\"0\","
                "\"slots\":[{\"core\":\"0\",\"count\":1,\"gpu\":\"0\",\"label\":\"t\"},"
                "{\"core\":\"1-3\",\"count\":1,\"label\":\"t\"}]}]");
    json_decref (R);
}

TEST_CASE ("exclusive surplus stays in children only", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    REQUIRE (w.emit_slots ({make_slot (0, "a", {3}), make_slot (0, "b", {2})}) == 0);
    f.emit (w, 0, {0, 1, 2, 3}, {0, 1});
    json_t *R = emit (w);
    REQUIRE (rlite_of (R)
             == "[{\"children\":{\"core\":\"0-3\",\"gpu\":\"0-1\"},\"rank\":\"0\","
                "\"slots\":[{\"core\":\"2\",\"count\":1,\"label\":\"b\"},"
                "{\"core\":\"3\",\"count\":1,\"label\":\"a\"}]}]");
    json_decref (R);
}

TEST_CASE ("present on every entry when some rank has no group", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0}), make_slot (0, "b", {1})}) == 0);
    f.emit (w, 0, {0, 1}, {});
    f.emit (w, 1, {0, 1}, {});
    json_t *R = emit (w);
    json_t *rl = json_object_get (json_object_get (R, "execution"), "R_lite");
    REQUIRE (json_array_size (rl) == 2);
    size_t i;
    json_t *e;
    size_t empty = 0;
    json_array_foreach (rl, i, e) {
        json_t *slots = json_object_get (e, "slots");
        REQUIRE (json_is_array (slots));
        if (std::string (json_string_value (json_object_get (e, "rank"))) == "1") {
            REQUIRE (json_array_size (slots) == 0);
            empty++;
        }
    }
    REQUIRE (empty == 1);
    REQUIRE (json_integer_value (nslots_of (R)) == 2);
    json_decref (R);
}

TEST_CASE ("writer reuse does not leak slots into the next operation", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0}), make_slot (0, "b", {1})}) == 0);
    f.emit (w, 0, {0, 1}, {});
    json_decref (emit (w));
    // next operation without slots
    f.emit (w, 0, {2, 3}, {});
    json_t *R = emit (w);
    REQUIRE (rlite_of (R) == "[{\"children\":{\"core\":\"2-3\"},\"rank\":\"0\"}]");
    REQUIRE (nslots_of (R) == nullptr);
    json_decref (R);
}

TEST_CASE ("reset discards slots supplied for a failed operation", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0}), make_slot (0, "b", {1})}) == 0);
    w.reset_slots ();
    f.emit (w, 0, {0, 1}, {});
    json_t *R = emit (w);
    REQUIRE (nslots_of (R) == nullptr);
    REQUIRE (rlite_of (R) == "[{\"children\":{\"core\":\"0-1\"},\"rank\":\"0\"}]");
    json_decref (R);
}

TEST_CASE ("copied writers keep their slot state", "[rfc20_slots]")
{
    graph_fixture f;
    rlite_match_writers_t a;
    REQUIRE (a.emit_slots ({make_slot (0, "a", {0}), make_slot (0, "b", {1})}) == 0);
    rlite_match_writers_t b (a);
    REQUIRE (b.slots_present ());
    REQUIRE (b.nslots () == 2);
    rlite_match_writers_t c;
    c = a;
    REQUIRE (c.nslots () == 2);
}

TEST_CASE ("invalid groups are rejected", "[rfc20_slots]")
{
    rv1_nosched_match_writers_t w;
    // overlapping groups on one rank
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0, 1}), make_slot (0, "b", {1})}) == -1);
    // count must divide the resources of each type
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0, 1, 2}, {}, 2)}) == -1);
    // count must be positive
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0}, {}, 0)}) == -1);
    // the same ids on different ranks are fine
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0}), make_slot (1, "a", {0})}) == 0);
    w.reset_slots ();
}

TEST_CASE ("groups outside children are an error", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0}), make_slot (0, "b", {3})}) == 0);
    std::map<std::string, std::string> agf;
    REQUIRE (w.emit_vtx ("", f.g, f.core.at ({0, 0}), 1, agf, true, false) == 0);
    REQUIRE (w.emit_vtx ("", f.g, f.node.at (0), 1, agf, false, false) == -1);
    REQUIRE (w.finish_slots () == -1);
}

TEST_CASE ("groups for a rank that is not emitted are an error", "[rfc20_slots]")
{
    graph_fixture f;
    rv1_nosched_match_writers_t w;
    REQUIRE (w.emit_slots ({make_slot (0, "a", {0}), make_slot (1, "b", {0})}) == 0);
    f.emit (w, 0, {0}, {});
    REQUIRE (w.finish_slots () == -1);
}
