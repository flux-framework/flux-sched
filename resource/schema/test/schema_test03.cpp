/*****************************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

/* idata.occupied on a vertex is the number of its out-edges in the dominant
 * subsystem whose target is busy: the target holds an allocation entry or has
 * a nonzero count. The changes are: set, erase, and clear allocation entries
 * of one or more jobs, detach a vertex, and attach an edge in each order. A
 * detached vertex has no edges, thus its count is 0. After each change, the
 * test compares busy () and the count of each vertex against a direct search
 * of the graph. This includes each vertex that has no edges.
 */

#if HAVE_CONFIG_H
#include <config.h>
#endif
#include <cstdint>
#include <tuple>
#include "resource/store/resource_graph_store.hpp"
#include "src/common/libtap/tap.h"

using namespace Flux::resource_model;

struct graph_fixture_t {
    resource_graph_t g;
    resource_graph_metadata_t m;

    graph_fixture_t ()
    {
        m.dom_subsystem = containment_sub;
    }

    vtx_t add ()
    {
        return boost::add_vertex (g);
    }

    void link (vtx_t src, vtx_t tgt, subsystem_t s = containment_sub)
    {
        edg_t e = boost::add_edge (src, tgt, g).first;
        g[e].subsystem = s;
    }

    uint32_t occupied (vtx_t v) const
    {
        return g[v].idata.occupied;
    }

    bool all_free () const
    {
        for (auto [vi, vi_end] = boost::vertices (g); vi != vi_end; ++vi) {
            if (busy (g, *vi) || g[*vi].idata.occupied != 0)
                return false;
        }
        return true;
    }
};

static bool reaches_allocation (const resource_graph_t &g, vtx_t v)
{
    if (!g[v].schedule.allocations.empty ())
        return true;
    for (auto [ei, ei_end] = boost::out_edges (v, g); ei != ei_end; ++ei) {
        if (g[*ei].subsystem == containment_sub && reaches_allocation (g, boost::target (*ei, g)))
            return true;
    }
    return false;
}

static bool exact (const resource_graph_t &g)
{
    for (auto [vi, vi_end] = boost::vertices (g); vi != vi_end; ++vi) {
        const vtx_t v = *vi;
        uint32_t count = 0;
        for (auto [ei, ei_end] = boost::out_edges (v, g); ei != ei_end; ++ei) {
            if (g[*ei].subsystem == containment_sub && busy (g, boost::target (*ei, g)))
                ++count;
        }
        if (count != g[v].idata.occupied) {
            diag ("vertex %zu: occupied is %u, the graph gives %u",
                  static_cast<size_t> (v),
                  static_cast<unsigned> (g[v].idata.occupied),
                  static_cast<unsigned> (count));
            return false;
        }
        const bool reached = reaches_allocation (g, v);
        if (busy (g, v) != reached) {
            diag ("vertex %zu: busy () is %d, the graph gives %d",
                  static_cast<size_t> (v),
                  busy (g, v),
                  reached);
            return false;
        }
    }
    return true;
}

static void test_tree ()
{
    static subsystem_t power_sub{"power"};
    graph_fixture_t f;
    vtx_t cluster = f.add ();
    vtx_t node = f.add ();
    vtx_t core0 = f.add ();
    vtx_t core1 = f.add ();
    vtx_t pdu = f.add ();
    f.link (cluster, node);
    f.link (node, core0);
    f.link (node, core1);
    f.link (pdu, node, power_sub);

    ok (exact (f.g) && f.all_free (), "tree: a new graph is free and all counts are 0");

    set_allocation (f.g, f.m, core1, 1, 10);
    ok (exact (f.g) && busy (f.g, core1) && f.occupied (node) == 1 && f.occupied (cluster) == 1
            && f.occupied (pdu) == 0 && !busy (f.g, pdu),
        "tree: an allocation on core1 counts on the node and the cluster, not on the pdu");

    set_allocation (f.g, f.m, core1, 1, 11);
    ok (exact (f.g) && f.g[core1].schedule.allocations.at (1) == 11 && f.occupied (node) == 1
            && f.occupied (cluster) == 1,
        "tree: a second span of the same job replaces the span and the counts do not change");

    set_allocation (f.g, f.m, core0, 2, 12);
    ok (exact (f.g) && f.occupied (node) == 2 && f.occupied (cluster) == 1,
        "tree: a second busy core counts on the node, the busy node does not count again");

    set_allocation (f.g, f.m, node, 3, 13);
    ok (exact (f.g) && f.occupied (node) == 2 && f.occupied (cluster) == 1,
        "tree: an allocation on the busy node does not change the counts");

    erase_allocation (f.g, f.m, node, 3);
    ok (exact (f.g) && busy (f.g, node) && f.occupied (cluster) == 1,
        "tree: the node stays busy through its cores after the erase on the node");

    erase_allocation (f.g, f.m, core1, 1);
    ok (exact (f.g) && !busy (f.g, core1) && f.occupied (node) == 1 && f.occupied (cluster) == 1,
        "tree: the erase on core1 subtracts 1 on the node");

    erase_allocation (f.g, f.m, core1, 1);
    ok (exact (f.g) && f.occupied (node) == 1 && f.occupied (cluster) == 1,
        "tree: an erase of an absent entry changes nothing");

    clear_allocations (f.g, f.m, core0);
    ok (exact (f.g) && f.all_free (), "tree: the clear on the last busy core frees all vertices");

    clear_allocations (f.g, f.m, core0);
    ok (exact (f.g) && f.all_free (), "tree: a clear of an empty map changes nothing");
}

static void test_shared_child ()
{
    graph_fixture_t f;
    vtx_t root = f.add ();
    vtx_t a = f.add ();
    vtx_t b = f.add ();
    vtx_t c = f.add ();
    f.link (root, a);
    f.link (root, b);
    f.link (a, c);
    f.link (b, c);

    set_allocation (f.g, f.m, c, 1, 1);
    ok (exact (f.g) && busy (f.g, a) && busy (f.g, b) && f.occupied (a) == 1 && f.occupied (b) == 1
            && f.occupied (root) == 2,
        "shared child: a busy child counts on each of its two parents");

    erase_allocation (f.g, f.m, c, 1);
    ok (exact (f.g) && f.all_free (), "shared child: the erase frees both parents and the root");
}

static void test_parallel_edges ()
{
    graph_fixture_t f;
    vtx_t p = f.add ();
    vtx_t c = f.add ();
    f.link (p, c);
    f.link (p, c);

    set_allocation (f.g, f.m, c, 1, 1);
    ok (exact (f.g) && f.occupied (p) == 2, "parallel edges: each edge to a busy child counts");

    erase_allocation (f.g, f.m, c, 1);
    ok (exact (f.g) && f.all_free (), "parallel edges: the erase sets the count to 0");
}

static void test_other_subsystem ()
{
    static subsystem_t power_sub{"power"};
    graph_fixture_t f;
    vtx_t p = f.add ();
    vtx_t c = f.add ();
    f.link (p, c, power_sub);

    set_allocation (f.g, f.m, c, 1, 1);
    ok (exact (f.g) && busy (f.g, c) && !busy (f.g, p) && f.occupied (p) == 0,
        "other subsystem: an edge outside the dominant subsystem does not count");
}

static void test_detach ()
{
    graph_fixture_t f;
    vtx_t root = f.add ();
    vtx_t a = f.add ();
    vtx_t b = f.add ();
    vtx_t c = f.add ();
    vtx_t d = f.add ();
    f.link (root, a);
    f.link (root, b);
    f.link (a, c);
    f.link (b, d);

    set_allocation (f.g, f.m, c, 1, 1);
    set_allocation (f.g, f.m, d, 2, 2);
    ok (exact (f.g) && f.occupied (root) == 2, "detach: two busy children count 2 on the root");

    detach_vertex (f.g, f.m, a);
    ok (exact (f.g) && busy (f.g, root) && f.occupied (root) == 1,
        "detach: the root loses the detached child and stays busy through the other child");
    ok (boost::out_degree (a, f.g) == 0 && boost::in_degree (a, f.g) == 0,
        "detach: the detached vertex has no edges");
    ok (exact (f.g) && f.g[a].schedule.allocations.empty () && f.occupied (a) == 0,
        "detach: the detached vertex has no entry and count 0");

    attach_edge (f.g, f.m, root, a, containment_sub);
    ok (exact (f.g) && !busy (f.g, a) && f.occupied (root) == 1,
        "detach: an edge from the root to the free vertex does not change the count of the root");

    attach_edge (f.g, f.m, a, c, containment_sub);
    ok (exact (f.g) && busy (f.g, a) && f.occupied (a) == 1 && f.occupied (root) == 2,
        "detach: an edge to the busy child makes the vertex busy and the root counts 2 again");

    erase_allocation (f.g, f.m, d, 2);
    ok (exact (f.g) && !busy (f.g, b) && busy (f.g, root) && f.occupied (root) == 1,
        "detach: the root stays busy through the attached vertex after the erase on the other "
        "child");

    erase_allocation (f.g, f.m, c, 1);
    ok (exact (f.g) && f.all_free (),
        "detach: the erase on the last busy child frees all vertices");
}

static void test_attach ()
{
    static subsystem_t power_sub{"power"};
    graph_fixture_t f;
    vtx_t cluster = f.add ();
    vtx_t node = f.add ();
    vtx_t core0 = f.add ();
    vtx_t core1 = f.add ();
    f.link (cluster, node);
    f.link (node, core0);
    f.link (node, core1);

    set_allocation (f.g, f.m, core0, 1, 1);
    ok (exact (f.g) && f.occupied (node) == 1 && f.occupied (cluster) == 1,
        "attach: a busy core0 counts 1 on the node and on the cluster");

    // Attach the child edge first, then the parent edge.
    vtx_t nodeA = f.add ();
    auto [e, inserted] = attach_edge (f.g, f.m, nodeA, core0, containment_sub);
    ok (inserted && f.g[e].subsystem == containment_sub && exact (f.g) && f.occupied (nodeA) == 1
            && f.occupied (node) == 1 && f.occupied (cluster) == 1,
        "attach: an edge to busy core0 makes nodeA busy with count 1, nodeA has no parent, "
        "thus no other count changes");

    attach_edge (f.g, f.m, cluster, nodeA, containment_sub);
    ok (exact (f.g) && f.occupied (cluster) == 2,
        "attach: an edge from the busy cluster to busy nodeA makes the cluster count 2");

    // Attach the parent edge first, then the child edge.
    vtx_t nodeB = f.add ();
    attach_edge (f.g, f.m, cluster, nodeB, containment_sub);
    ok (exact (f.g) && !busy (f.g, nodeB) && f.occupied (cluster) == 2,
        "attach: an edge from the cluster to free nodeB does not change the counts");

    attach_edge (f.g, f.m, nodeB, core0, containment_sub);
    ok (exact (f.g) && f.occupied (nodeB) == 1 && f.occupied (cluster) == 3,
        "attach: an edge to busy core0 makes nodeB busy and the cluster counts 3");

    std::tie (e, inserted) = attach_edge (f.g, f.m, nodeA, core0, containment_sub);
    ok (inserted && exact (f.g) && f.occupied (nodeA) == 2 && f.occupied (cluster) == 3,
        "attach: a parallel edge to busy core0 makes nodeA count 2, the cluster does not change");

    attach_edge (f.g, f.m, nodeB, core1, containment_sub);
    ok (exact (f.g) && !busy (f.g, core1) && f.occupied (nodeB) == 1 && f.occupied (cluster) == 3,
        "attach: an edge to free core1 does not change the counts");

    vtx_t pdu = f.add ();
    std::tie (e, inserted) = attach_edge (f.g, f.m, pdu, core0, power_sub);
    ok (inserted && f.g[e].subsystem == power_sub && exact (f.g) && !busy (f.g, pdu)
            && f.occupied (pdu) == 0,
        "attach: an edge outside the dominant subsystem does not make the pdu busy");

    // cluster -> node -> nodeA -> core0 does not make a cycle.
    attach_edge (f.g, f.m, node, nodeA, containment_sub);
    ok (exact (f.g) && f.occupied (node) == 2 && f.occupied (nodeA) == 2
            && f.occupied (cluster) == 3,
        "attach: an edge from the busy node to busy nodeA makes the node count 2, the cluster "
        "does not change");

    erase_allocation (f.g, f.m, core0, 1);
    ok (exact (f.g) && f.all_free (), "attach: the erase on core0 frees all vertices");
}

static void test_two_jobs ()
{
    graph_fixture_t f;
    vtx_t cluster = f.add ();
    vtx_t node = f.add ();
    vtx_t core = f.add ();
    f.link (cluster, node);
    f.link (node, core);

    set_allocation (f.g, f.m, core, 1, 1);
    set_allocation (f.g, f.m, core, 2, 2);
    ok (exact (f.g) && f.g[core].schedule.allocations.size () == 2 && f.occupied (node) == 1
            && f.occupied (cluster) == 1,
        "two jobs: the entry of a second job on the busy core does not change the counts");

    erase_allocation (f.g, f.m, core, 1);
    ok (exact (f.g) && busy (f.g, core) && f.occupied (node) == 1 && f.occupied (cluster) == 1,
        "two jobs: the core stays busy through job 2 after the erase of job 1");

    erase_allocation (f.g, f.m, core, 2);
    ok (exact (f.g) && f.all_free (), "two jobs: the erase of job 2 frees all vertices");
}

static void test_rankless_core ()
{
    graph_fixture_t f;
    vtx_t cluster = f.add ();
    vtx_t node = f.add ();
    vtx_t core0 = f.add ();
    vtx_t core1 = f.add ();
    f.link (cluster, node);
    f.link (node, core0);
    f.link (node, core1);

    set_allocation (f.g, f.m, node, 1, 1);
    set_allocation (f.g, f.m, core0, 1, 1);
    set_allocation (f.g, f.m, core1, 1, 1);
    ok (exact (f.g) && f.occupied (node) == 2 && f.occupied (cluster) == 1,
        "rankless core: the job holds the node and both cores");

    clear_allocations (f.g, f.m, node);
    erase_allocation (f.g, f.m, core0, 1);
    ok (exact (f.g) && busy (f.g, node) && f.occupied (node) == 1 && f.occupied (cluster) == 1,
        "rankless core: the node stays busy through the core that the job still holds");

    erase_allocation (f.g, f.m, core1, 1);
    ok (exact (f.g) && f.all_free (),
        "rankless core: the erase on the last core frees all vertices");
}

static void test_mixed_resources ()
{
    graph_fixture_t f;
    vtx_t cluster = f.add ();
    vtx_t rack = f.add ();
    vtx_t node0 = f.add ();
    vtx_t core0 = f.add ();
    vtx_t node1 = f.add ();
    vtx_t core1 = f.add ();
    vtx_t gpu0 = f.add ();
    f.link (cluster, rack);
    f.link (rack, node0);
    f.link (node0, core0);
    f.link (rack, node1);
    f.link (node1, core1);
    f.link (node1, gpu0);

    set_allocation (f.g, f.m, core0, 1, 1);
    set_allocation (f.g, f.m, gpu0, 1, 1);
    ok (exact (f.g) && f.occupied (rack) == 2,
        "mixed resources: a core on node0 and a gpu on node1 count 2 on the rack");

    erase_allocation (f.g, f.m, core0, 1);
    ok (exact (f.g) && busy (f.g, rack) && f.occupied (rack) == 1 && !busy (f.g, node0),
        "mixed resources: the rack stays busy through the gpu after the erase on the core");

    erase_allocation (f.g, f.m, gpu0, 1);
    ok (exact (f.g) && f.all_free (), "mixed resources: the erase on the gpu frees all vertices");
}

static void test_copy ()
{
    graph_fixture_t f;
    vtx_t cluster = f.add ();
    vtx_t node0 = f.add ();
    vtx_t node1 = f.add ();
    vtx_t core0 = f.add ();
    vtx_t core1 = f.add ();
    f.link (cluster, node0);
    f.link (cluster, node1);
    f.link (node0, core0);
    f.link (node1, core1);

    set_allocation (f.g, f.m, core0, 1, 1);
    set_allocation (f.g, f.m, node1, 2, 2);
    ok (exact (f.g) && f.occupied (cluster) == 2, "copy: the original has two busy nodes");

    resource_graph_t copy = f.g;
    bool same = boost::num_vertices (copy) == boost::num_vertices (f.g);
    for (auto [vi, vi_end] = boost::vertices (f.g); same && vi != vi_end; ++vi)
        same = copy[*vi].idata.occupied == f.g[*vi].idata.occupied;
    ok (same, "copy: each count in the copy equals the count in the original");
    ok (exact (copy), "copy: the counts in the copy match a search of the copy");
}

static void test_count_floor ()
{
    graph_fixture_t f;
    vtx_t node = f.add ();
    vtx_t core = f.add ();
    f.link (node, core);

    set_allocation (f.g, f.m, core, 1, 1);
    ok (exact (f.g) && f.occupied (node) == 1, "count floor: a busy core counts 1 on the node");

    // Simulate a stale count.
    f.g[node].idata.occupied = 0;
    erase_allocation (f.g, f.m, core, 1);
    ok (exact (f.g) && f.occupied (node) == 0,
        "count floor: an erase under a stale count of 0 keeps 0 and does not wrap");
}

int main (int argc, char *argv[])
{
    plan (NO_PLAN);
    test_tree ();
    test_shared_child ();
    test_parallel_edges ();
    test_other_subsystem ();
    test_detach ();
    test_attach ();
    test_two_jobs ();
    test_rankless_core ();
    test_mixed_resources ();
    test_copy ();
    test_count_floor ();
    done_testing ();
    return 0;
}

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */
