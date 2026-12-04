/*****************************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

/* Make sure that an immediate exclusive request is refused for a vertex
 * when another job holds a descendant of the vertex. Such a job has no
 * entry on the vertex, thus the planner of the vertex sees nothing, but
 * the update walk of an exclusive request gives every descendant of the
 * vertex to the new job, also the descendant that the first job holds.
 * For an immediate request, by_excl () and by_shadow () refuse a vertex
 * that is busy: the vertex has an allocation entry, or its count
 * idata.occupied of busy children in the dominant subsystem is not zero.
 * Each change of the allocation entries keeps that count exact on every
 * ancestor, thus a partial cancel, a cancel, or a shrink that takes the
 * last entry below a vertex frees the vertex again. resource-query
 * cannot do this test, because it matches at time 0 only. The traverser
 * API accepts the match time, so this test matches after the planned end
 * of the first job, as if the job (or its housekeeping) continues after
 * its walltime.
 *
 * The tests cover a held core below a node, a held node below a rack, the
 * same states after a reload with each of the two readers, the same
 * states under the nodex policies, the state after a partial release, and
 * the state after a shrink. A shrink by rank also runs on a graph whose
 * core has no rank of its own, because such a core stays in the graph
 * while its node goes. A regrow of that rank connects the held core to a
 * new node, and the new node and its ancestors must count the held core.
 * A reservation and a probe of a future match must pass, because they
 * are not immediate requests. A failed call of the rv1exec reader or of
 * the jgf reader must leave no record of the failed job, and the counts
 * must stay exact. Two jobs on one node must keep the node refused until
 * both are gone. A copy of the graph must carry the records, and a change
 * on the copy must not reach the original. A node without a pruning
 * filter is refused as with a covering filter, because the count does not
 * depend on the pruning filters. Each test also shows that the refusal
 * takes no free resource away: another node, or another rack, or the
 * released node still serves the request, and the state after a full
 * cancel is clean.
 *
 * Four areas have their own tests. A partial release of the only node
 * of a rack frees the rack, while the tag and the x_checker span of the
 * job stay on the rack until the final cancel. A reservation does not
 * hold a vertex: after its window ends, an immediate request gets the
 * vertex, but in its window the x_checker refuses an exclusive request,
 * also for a node that is exclusive by policy. A probe of a future match
 * and a reservation in the window get the first free time after the
 * window. A graph with power as the dominant subsystem refuses a node of
 * an exclusive type that holds a held power unit. Each count is exact in
 * one subsystem only, thus the traverser refuses a matcher with another
 * dominant subsystem while a job holds state.
 *
 * After each change of the state, the helper check_held_below () examines
 * every vertex of the graph, also a vertex that a shrink cut off. For
 * each vertex, it compares two results. The first comes from the
 * allocation entries only: does the vertex or a descendant in the
 * dominant subsystem hold an allocation entry? The second is busy (),
 * which the traverser examines. The two results must agree, and the count
 * idata.occupied of each vertex must equal the number of its busy
 * children. Tags, aggregate spans and x_checker spans are not evidence,
 * because they stay until the final cancel of the job.
 */

extern "C" {
#if HAVE_CONFIG_H
#include <config.h>
#endif
}

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include <jansson.h>
#include "resource/reapi/bindings/c++/reapi_cli.hpp"
#include "resource/policies/dfu_match_policy_factory.hpp"
#include "resource/policies/base/match_op.h"
#include "src/common/libtap/tap.h"

using namespace Flux::resource_model;
using namespace Flux::resource_model::detail;

// A rack with no broker rank above two nodes with one core each
static const char *rack_jgf = R"({
    "graph": {
        "nodes": [
            {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "size": 1, "paths": {"containment": "/tiny0"}}},
            {"id": "1", "metadata": {"type": "rack", "basename": "rack", "name": "rack0", "size": 1, "paths": {"containment": "/tiny0/rack0"}}},
            {"id": "2", "metadata": {"type": "node", "basename": "node", "name": "node0", "size": 1, "rank": 0, "paths": {"containment": "/tiny0/rack0/node0"}}},
            {"id": "3", "metadata": {"type": "core", "basename": "core", "name": "core0", "size": 1, "id": 0, "rank": 0, "paths": {"containment": "/tiny0/rack0/node0/core0"}}},
            {"id": "4", "metadata": {"type": "node", "basename": "node", "name": "node1", "size": 1, "rank": 1, "paths": {"containment": "/tiny0/rack0/node1"}}},
            {"id": "5", "metadata": {"type": "core", "basename": "core", "name": "core0", "size": 1, "id": 0, "rank": 1, "paths": {"containment": "/tiny0/rack0/node1/core0"}}}
        ],
        "edges": [
            {"source": "0", "target": "1"},
            {"source": "1", "target": "2"},
            {"source": "2", "target": "3"},
            {"source": "1", "target": "4"},
            {"source": "4", "target": "5"}
        ]
    }
})";

// Two racks with no broker rank. rack0 holds three nodes, rack1 holds one
// node, and each node holds one core.
static const char *two_rack_jgf = R"({
    "graph": {
        "nodes": [
            {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0"}}},
            {"id": "1", "metadata": {"type": "rack", "basename": "rack", "name": "rack0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0/rack0"}}},
            {"id": "2", "metadata": {"type": "rack", "basename": "rack", "name": "rack1", "id": 1, "rank": -1, "size": 1, "paths": {"containment": "/tiny0/rack1"}}},
            {"id": "3", "metadata": {"type": "node", "basename": "node", "name": "node0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/rack0/node0"}}},
            {"id": "4", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/rack0/node0/core0"}}},
            {"id": "5", "metadata": {"type": "node", "basename": "node", "name": "node1", "id": 1, "rank": 1, "size": 1, "paths": {"containment": "/tiny0/rack0/node1"}}},
            {"id": "6", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 1, "size": 1, "paths": {"containment": "/tiny0/rack0/node1/core0"}}},
            {"id": "7", "metadata": {"type": "node", "basename": "node", "name": "node2", "id": 2, "rank": 2, "size": 1, "paths": {"containment": "/tiny0/rack0/node2"}}},
            {"id": "8", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 2, "size": 1, "paths": {"containment": "/tiny0/rack0/node2/core0"}}},
            {"id": "9", "metadata": {"type": "node", "basename": "node", "name": "node3", "id": 3, "rank": 3, "size": 1, "paths": {"containment": "/tiny0/rack1/node3"}}},
            {"id": "10", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 3, "size": 1, "paths": {"containment": "/tiny0/rack1/node3/core0"}}}
        ],
        "edges": [
            {"source": "0", "target": "1"},
            {"source": "0", "target": "2"},
            {"source": "1", "target": "3"},
            {"source": "3", "target": "4"},
            {"source": "1", "target": "5"},
            {"source": "5", "target": "6"},
            {"source": "1", "target": "7"},
            {"source": "7", "target": "8"},
            {"source": "2", "target": "9"},
            {"source": "9", "target": "10"}
        ]
    }
})";

// One rack with three nodes, where the core of node2 has no broker rank.
// A shrink of rank 2 names node2 only, thus the core of node2 stays in
// the graph with the entry of its job.
static const char *rankless_core_jgf = R"({
    "graph": {
        "nodes": [
            {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0"}}},
            {"id": "1", "metadata": {"type": "rack", "basename": "rack", "name": "rack0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0/rack0"}}},
            {"id": "2", "metadata": {"type": "node", "basename": "node", "name": "node0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/rack0/node0"}}},
            {"id": "3", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/rack0/node0/core0"}}},
            {"id": "4", "metadata": {"type": "node", "basename": "node", "name": "node1", "id": 1, "rank": 1, "size": 1, "paths": {"containment": "/tiny0/rack0/node1"}}},
            {"id": "5", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 1, "size": 1, "paths": {"containment": "/tiny0/rack0/node1/core0"}}},
            {"id": "6", "metadata": {"type": "node", "basename": "node", "name": "node2", "id": 2, "rank": 2, "size": 1, "paths": {"containment": "/tiny0/rack0/node2"}}},
            {"id": "7", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0/rack0/node2/core0"}}}
        ],
        "edges": [
            {"source": "0", "target": "1"},
            {"source": "1", "target": "2"},
            {"source": "2", "target": "3"},
            {"source": "1", "target": "4"},
            {"source": "4", "target": "5"},
            {"source": "1", "target": "6"},
            {"source": "6", "target": "7"}
        ]
    }
})";

// An exclusive rack with one node, for 10 seconds
static const char *excl_rack_jobspec = R"({
    "version": 1,
    "resources": [
        {
            "type": "rack",
            "count": 1,
            "exclusive": true,
            "with": [
                {
                    "type": "node",
                    "count": 1,
                    "with": [
                        {
                            "type": "slot",
                            "count": 1,
                            "label": "task",
                            "with": [{"type": "core", "count": 1}]
                        }
                    ]
                }
            ]
        }
    ],
    "tasks": [{"command": ["sleep", "0"], "slot": "task", "count": {"per_slot": 1}}],
    "attributes": {"system": {"duration": 10.0}}
})";

// One core on one node, not exclusive, for 10 seconds
static const char *core_jobspec = R"({
    "version": 1,
    "resources": [
        {
            "type": "node",
            "count": 1,
            "with": [
                {
                    "type": "slot",
                    "count": 1,
                    "label": "task",
                    "with": [{"type": "core", "count": 1}]
                }
            ]
        }
    ],
    "tasks": [{"command": ["sleep", "0"], "slot": "task", "count": {"per_slot": 1}}],
    "attributes": {"system": {"duration": 10.0}}
})";

// Two cores on one node, not exclusive, for 10 seconds
static const char *two_core_jobspec = R"({
    "version": 1,
    "resources": [
        {
            "type": "node",
            "count": 1,
            "with": [
                {
                    "type": "slot",
                    "count": 2,
                    "label": "task",
                    "with": [{"type": "core", "count": 1}]
                }
            ]
        }
    ],
    "tasks": [{"command": ["sleep", "0"], "slot": "task", "count": {"per_slot": 1}}],
    "attributes": {"system": {"duration": 10.0}}
})";

// One exclusive node, for 10 seconds
static const char *excl_node_jobspec = R"({
    "version": 1,
    "resources": [
        {
            "type": "node",
            "count": 1,
            "exclusive": true,
            "with": [
                {
                    "type": "slot",
                    "count": 1,
                    "label": "task",
                    "with": [{"type": "core", "count": 1}]
                }
            ]
        }
    ],
    "tasks": [{"command": ["sleep", "0"], "slot": "task", "count": {"per_slot": 1}}],
    "attributes": {"system": {"duration": 10.0}}
})";

// One node with two cores, for the shadow tests. A job that holds one
// core of the node leaves the other core free.
static const char *node_jgf = R"({
    "graph": {
        "nodes": [
            {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0"}}},
            {"id": "1", "metadata": {"type": "node", "basename": "node", "name": "node0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/node0"}}},
            {"id": "2", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/node0/core0"}}},
            {"id": "3", "metadata": {"type": "core", "basename": "core", "name": "core1", "id": 1, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/node0/core1"}}}
        ],
        "edges": [
            {"source": "0", "target": "1"},
            {"source": "1", "target": "2"},
            {"source": "1", "target": "3"}
        ]
    }
})";

// One node with two cores, where core1 has no broker rank. A partial
// release of rank 0 names node0 and core0 only, thus core1 keeps the
// entry of its job.
static const char *rankless_node_jgf = R"({
    "graph": {
        "nodes": [
            {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0"}}},
            {"id": "1", "metadata": {"type": "node", "basename": "node", "name": "node0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/node0"}}},
            {"id": "2", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/node0/core0"}}},
            {"id": "3", "metadata": {"type": "core", "basename": "core", "name": "core1", "id": 1, "rank": -1, "size": 1, "paths": {"containment": "/tiny0/node0/core1"}}}
        ],
        "edges": [
            {"source": "0", "target": "1"},
            {"source": "1", "target": "2"},
            {"source": "1", "target": "3"}
        ]
    }
})";

// One rack with two nodes. node0 holds one core, node1 holds one core and
// one gpu.
static const char *rack_gpu_jgf = R"({
    "graph": {
        "nodes": [
            {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0"}}},
            {"id": "1", "metadata": {"type": "rack", "basename": "rack", "name": "rack0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0/rack0"}}},
            {"id": "2", "metadata": {"type": "node", "basename": "node", "name": "node0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/rack0/node0"}}},
            {"id": "3", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/rack0/node0/core0"}}},
            {"id": "4", "metadata": {"type": "node", "basename": "node", "name": "node1", "id": 1, "rank": 1, "size": 1, "paths": {"containment": "/tiny0/rack0/node1"}}},
            {"id": "5", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 1, "size": 1, "paths": {"containment": "/tiny0/rack0/node1/core0"}}},
            {"id": "6", "metadata": {"type": "gpu", "basename": "gpu", "name": "gpu0", "id": 0, "rank": 1, "size": 1, "paths": {"containment": "/tiny0/rack0/node1/gpu0"}}}
        ],
        "edges": [
            {"source": "0", "target": "1"},
            {"source": "1", "target": "2"},
            {"source": "2", "target": "3"},
            {"source": "1", "target": "4"},
            {"source": "4", "target": "5"},
            {"source": "4", "target": "6"}
        ]
    }
})";

// Two nodes with two cores each, for the partial release tests
static const char *two_node_jgf = R"({
    "graph": {
        "nodes": [
            {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0"}}},
            {"id": "1", "metadata": {"type": "node", "basename": "node", "name": "node0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/node0"}}},
            {"id": "2", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/node0/core0"}}},
            {"id": "3", "metadata": {"type": "core", "basename": "core", "name": "core1", "id": 1, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/node0/core1"}}},
            {"id": "4", "metadata": {"type": "node", "basename": "node", "name": "node1", "id": 1, "rank": 1, "size": 1, "paths": {"containment": "/tiny0/node1"}}},
            {"id": "5", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 1, "size": 1, "paths": {"containment": "/tiny0/node1/core0"}}},
            {"id": "6", "metadata": {"type": "core", "basename": "core", "name": "core1", "id": 1, "rank": 1, "size": 1, "paths": {"containment": "/tiny0/node1/core1"}}}
        ],
        "edges": [
            {"source": "0", "target": "1"},
            {"source": "1", "target": "2"},
            {"source": "1", "target": "3"},
            {"source": "0", "target": "4"},
            {"source": "4", "target": "5"},
            {"source": "4", "target": "6"}
        ]
    }
})";

// One core, with no node level in the request, for 10 seconds. by_excl ()
// never runs at the node for this request.
static const char *slot_core_jobspec = R"({
    "version": 1,
    "resources": [
        {
            "type": "slot",
            "count": 1,
            "label": "task",
            "with": [{"type": "core", "count": 1}]
        }
    ],
    "tasks": [{"command": ["sleep", "0"], "slot": "task", "count": {"per_slot": 1}}],
    "attributes": {"system": {"duration": 10.0}}
})";

// One core on each of two nodes, not exclusive, for 10 seconds
static const char *shared_two_node_jobspec = R"({
    "version": 1,
    "resources": [
        {
            "type": "node",
            "count": 2,
            "with": [
                {
                    "type": "slot",
                    "count": 1,
                    "label": "task",
                    "with": [{"type": "core", "count": 1}]
                }
            ]
        }
    ],
    "tasks": [{"command": ["sleep", "0"], "slot": "task", "count": {"per_slot": 1}}],
    "attributes": {"system": {"duration": 10.0}}
})";

// Two exclusive nodes, for 10 seconds
static const char *excl_two_node_jobspec = R"({
    "version": 1,
    "resources": [
        {
            "type": "node",
            "count": 2,
            "exclusive": true,
            "with": [
                {
                    "type": "slot",
                    "count": 1,
                    "label": "task",
                    "with": [{"type": "core", "count": 1}]
                }
            ]
        }
    ],
    "tasks": [{"command": ["sleep", "0"], "slot": "task", "count": {"per_slot": 1}}],
    "attributes": {"system": {"duration": 10.0}}
})";

static const char *rank0_R =
    R"({"version": 1, "execution": {"R_lite": [{"rank": "0", "children": {"core": "0"}}], "starttime": 0, "expiration": 0, "nodelist": ["node0"]}})";
static const char *rank1_R =
    R"({"version": 1, "execution": {"R_lite": [{"rank": "1", "children": {"core": "0"}}], "starttime": 0, "expiration": 0, "nodelist": ["node1"]}})";
static const char *rank2_R =
    R"({"version": 1, "execution": {"R_lite": [{"rank": "2", "children": {"core": "0"}}], "starttime": 0, "expiration": 0, "nodelist": ["node2"]}})";
static const char *rank3_R =
    R"({"version": 1, "execution": {"R_lite": [{"rank": "3", "children": {"core": "0"}}], "starttime": 0, "expiration": 0, "nodelist": ["node3"]}})";

// An R of the jgf writer for rack_gpu_jgf: one job holds core0 of node0
// (rank 0) and gpu0 of node1 (rank 1). The two leaves are exclusive, the
// ancestors are shared.
static const char *rack_gpu_mixed_R = R"({
    "version": 1,
    "execution": {
        "R_lite": [{"rank": "0", "children": {"core": "0"}}, {"rank": "1", "children": {"gpu": "0"}}],
        "starttime": 0,
        "expiration": 10,
        "nodelist": ["node[0-1]"]
    },
    "scheduling": {
        "writer": "fluxion:jgf",
        "graph": {
            "nodes": [
                {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "id": 0, "rank": -1, "size": 1, "exclusive": false, "paths": {"containment": "/tiny0"}}},
                {"id": "1", "metadata": {"type": "rack", "basename": "rack", "name": "rack0", "id": 0, "rank": -1, "size": 1, "exclusive": false, "paths": {"containment": "/tiny0/rack0"}}},
                {"id": "2", "metadata": {"type": "node", "basename": "node", "name": "node0", "id": 0, "rank": 0, "size": 1, "exclusive": false, "paths": {"containment": "/tiny0/rack0/node0"}}},
                {"id": "3", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 0, "size": 1, "exclusive": true, "paths": {"containment": "/tiny0/rack0/node0/core0"}}},
                {"id": "4", "metadata": {"type": "node", "basename": "node", "name": "node1", "id": 1, "rank": 1, "size": 1, "exclusive": false, "paths": {"containment": "/tiny0/rack0/node1"}}},
                {"id": "6", "metadata": {"type": "gpu", "basename": "gpu", "name": "gpu0", "id": 0, "rank": 1, "size": 1, "exclusive": true, "paths": {"containment": "/tiny0/rack0/node1/gpu0"}}}
            ],
            "edges": [
                {"source": "0", "target": "1"},
                {"source": "1", "target": "2"},
                {"source": "2", "target": "3"},
                {"source": "1", "target": "4"},
                {"source": "4", "target": "6"}
            ]
        }
    }
})";

// The same R without the part of rank 0: the job holds gpu0 of node1 only
static const char *rack_gpu_only_R = R"({
    "version": 1,
    "execution": {
        "R_lite": [{"rank": "1", "children": {"gpu": "0"}}],
        "starttime": 0,
        "expiration": 10,
        "nodelist": ["node1"]
    },
    "scheduling": {
        "writer": "fluxion:jgf",
        "graph": {
            "nodes": [
                {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "id": 0, "rank": -1, "size": 1, "exclusive": false, "paths": {"containment": "/tiny0"}}},
                {"id": "1", "metadata": {"type": "rack", "basename": "rack", "name": "rack0", "id": 0, "rank": -1, "size": 1, "exclusive": false, "paths": {"containment": "/tiny0/rack0"}}},
                {"id": "4", "metadata": {"type": "node", "basename": "node", "name": "node1", "id": 1, "rank": 1, "size": 1, "exclusive": false, "paths": {"containment": "/tiny0/rack0/node1"}}},
                {"id": "6", "metadata": {"type": "gpu", "basename": "gpu", "name": "gpu0", "id": 0, "rank": 1, "size": 1, "exclusive": true, "paths": {"containment": "/tiny0/rack0/node1/gpu0"}}}
            ],
            "edges": [
                {"source": "0", "target": "1"},
                {"source": "1", "target": "4"},
                {"source": "4", "target": "6"}
            ]
        }
    }
})";

// An R of the jgf writer for node_jgf: one job holds both cores of node0
// (rank 0). The two cores are exclusive, the node and the cluster are
// shared.
static const char *node_both_cores_R = R"({
    "version": 1,
    "execution": {
        "R_lite": [{"rank": "0", "children": {"core": "0-1"}}],
        "starttime": 0,
        "expiration": 10,
        "nodelist": ["node0"]
    },
    "scheduling": {
        "writer": "fluxion:jgf",
        "graph": {
            "nodes": [
                {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "id": 0, "rank": -1, "size": 1, "exclusive": false, "paths": {"containment": "/tiny0"}}},
                {"id": "1", "metadata": {"type": "node", "basename": "node", "name": "node0", "id": 0, "rank": 0, "size": 1, "exclusive": false, "paths": {"containment": "/tiny0/node0"}}},
                {"id": "2", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 0, "size": 1, "exclusive": true, "paths": {"containment": "/tiny0/node0/core0"}}},
                {"id": "3", "metadata": {"type": "core", "basename": "core", "name": "core1", "id": 1, "rank": 0, "size": 1, "exclusive": true, "paths": {"containment": "/tiny0/node0/core1"}}}
            ],
            "edges": [
                {"source": "0", "target": "1"},
                {"source": "1", "target": "2"},
                {"source": "1", "target": "3"}
            ]
        }
    }
})";

static const char *params_nosched =
    "{\"load_format\": \"jgf\", \"matcher_policy\": \"first\", "
    "\"match_format\": \"rv1_nosched\", \"matcher_name\": \"CA\"}";
static const char *params_rv1 =
    "{\"load_format\": \"jgf\", \"matcher_policy\": \"first\", "
    "\"match_format\": \"rv1\", \"matcher_name\": \"CA\"}";
// The nodex policies make every node exclusive for every request, thus
// by_shadow () examines each node of the walk.
static const char *params_nodex =
    "{\"load_format\": \"jgf\", \"matcher_policy\": \"firstnodex\", "
    "\"match_format\": \"rv1_nosched\", \"matcher_name\": \"CA\"}";
static const char *params_nodex_rv1 =
    "{\"load_format\": \"jgf\", \"matcher_policy\": \"firstnodex\", "
    "\"match_format\": \"rv1\", \"matcher_name\": \"CA\"}";
// A rack pruning filter, for the tests with two racks
static const char *params_prune =
    "{\"load_format\": \"jgf\", \"matcher_policy\": \"first\", "
    "\"match_format\": \"rv1\", \"matcher_name\": \"CA\", "
    "\"prune_filters\": \"ALL:core,ALL:node,cluster:rack\"}";
// The same filter with the policy high, which takes the highest id
// first and keeps the order of by_outedges fixed. The policy first
// stops at the first match, thus it reweights the out-edge that it
// takes and moves that edge to the end of the map of the parent.
static const char *params_prune_high =
    "{\"load_format\": \"jgf\", \"matcher_policy\": \"high\", "
    "\"match_format\": \"rv1\", \"matcher_name\": \"CA\", "
    "\"prune_filters\": \"ALL:core,ALL:node,cluster:rack\"}";
// The rack filter replaced by a filter on the cluster only: a rack and a
// node have no pruning filter.
static const char *params_prune_cluster_core =
    "{\"load_format\": \"jgf\", \"matcher_policy\": \"first\", "
    "\"match_format\": \"rv1\", \"matcher_name\": \"CA\", "
    "\"prune_filters\": \"cluster:core\"}";
// Under this filter a node has no pruning filter, so the aggregate spans
// record nothing on the node.
static const char *params_cluster_core =
    "{\"load_format\": \"jgf\", \"matcher_policy\": \"first\", "
    "\"match_format\": \"rv1_nosched\", \"matcher_name\": \"CA\", "
    "\"prune_filters\": \"cluster:core\"}";
static const char *params_nodex_cluster_core =
    "{\"load_format\": \"jgf\", \"matcher_policy\": \"firstnodex\", "
    "\"match_format\": \"rv1_nosched\", \"matcher_name\": \"CA\", "
    "\"prune_filters\": \"cluster:core\"}";

// A node in two subsystems. In containment, the cluster holds the node
// and the node holds one core. In power, the pdu supplies the node, and
// the node supplies two power units. Each edge names its subsystem, as
// in t/data/resource/jgfs/power.json.
static const char *power_jgf = R"({
    "graph": {
        "nodes": [
            {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "id": 0, "rank": -1, "size": 1, "paths": {"containment": "/tiny0"}}},
            {"id": "1", "metadata": {"type": "pdu", "basename": "pdu", "name": "pdu0", "id": 0, "rank": -1, "size": 1, "paths": {"power": "/pdu0"}}},
            {"id": "2", "metadata": {"type": "node", "basename": "node", "name": "node0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/node0", "power": "/pdu0/node0"}}},
            {"id": "3", "metadata": {"type": "core", "basename": "core", "name": "core0", "id": 0, "rank": 0, "size": 1, "paths": {"containment": "/tiny0/node0/core0"}}},
            {"id": "4", "metadata": {"type": "power", "basename": "power", "name": "power0", "id": 0, "rank": 0, "size": 1, "paths": {"power": "/pdu0/node0/power0"}}},
            {"id": "5", "metadata": {"type": "power", "basename": "power", "name": "power1", "id": 1, "rank": 0, "size": 1, "paths": {"power": "/pdu0/node0/power1"}}}
        ],
        "edges": [
            {"source": "0", "target": "2", "metadata": {"subsystem": "containment"}},
            {"source": "2", "target": "3", "metadata": {"subsystem": "containment"}},
            {"source": "1", "target": "2", "metadata": {"subsystem": "power"}},
            {"source": "2", "target": "4", "metadata": {"subsystem": "power"}},
            {"source": "2", "target": "5", "metadata": {"subsystem": "power"}}
        ]
    }
})";

// One power unit, with no node level in the request, for 10 seconds
static const char *slot_power_jobspec = R"({
    "version": 9999,
    "resources": [
        {
            "type": "slot",
            "count": 1,
            "label": "task",
            "with": [{"type": "power", "count": 1}]
        }
    ],
    "tasks": [{"command": ["sleep", "0"], "slot": "task", "count": {"per_slot": 1}}],
    "attributes": {"system": {"duration": 10.0}}
})";

// The power subsystem is the dominant subsystem
static const char *params_power =
    "{\"load_format\": \"jgf\", \"matcher_policy\": \"first\", "
    "\"match_format\": \"rv1_nosched\", \"matcher_name\": \"PA\", "
    "\"prune_filters\": \"ALL:power\"}";

static resource_query_t *make_rq (const char *graph, const char *params)
{
    resource_query_t *rq = nullptr;
    try {
        rq = new resource_query_t (graph, params);
    } catch (...) {
        BAIL_OUT ("couldn't create resource_query_t");
    }
    return rq;
}

// Run the traverser for jobspec at the time at. The match API of the
// CLI binding always matches at time 0, so use the traverser directly,
// and record the job as the match API does, so that cancel () finds it.
static int run_at (resource_query_t *rq,
                   const char *jobspec,
                   match_op_t op,
                   int64_t jobid,
                   int64_t &at,
                   std::string &R)
{
    Flux::Jobspec::Jobspec job{jobspec};
    std::stringstream o;
    int64_t now = at;
    int rc = rq->traverser_run (job, op, jobid, at);
    int saved_errno = errno;
    rq->writers->emit (o);
    R = o.str ();
    if (rc == 0 && (op == MATCH_ALLOCATE || op == MATCH_ALLOCATE_ORELSE_RESERVE)) {
        if (at == now)
            rq->set_allocation (jobid);
        else
            rq->set_reservation (jobid);
    }
    errno = saved_errno;
    return rc;
}

// Expand an idset such as "0-2,5" into ranks. Return false if the string
// is not an idset of this form.
static bool expand_idset (const char *s, std::set<int64_t> &ranks)
{
    if (!s)
        return false;
    std::string in{s};
    if (in.empty ())
        return true;
    for (size_t pos = 0;;) {
        size_t comma = in.find (',', pos);
        std::string item =
            in.substr (pos, comma == std::string::npos ? std::string::npos : comma - pos);
        if (item.empty ())
            return false;
        size_t dash = item.find ('-');
        try {
            if (dash == std::string::npos) {
                ranks.insert (std::stoll (item));
            } else {
                int64_t lo = std::stoll (item.substr (0, dash));
                int64_t hi = std::stoll (item.substr (dash + 1));
                if (hi < lo)
                    return false;
                for (int64_t i = lo; i <= hi; ++i)
                    ranks.insert (i);
            }
        } catch (...) {
            return false;
        }
        if (comma == std::string::npos)
            break;
        pos = comma + 1;
    }
    return true;
}

// Parse R and compare the ranks of execution.R_lite with want. A
// substring match cannot do this: the idset "0-1" contains "0" and "1".
static bool R_ranks_are (const std::string &R, const std::set<int64_t> &want)
{
    json_error_t err;
    json_t *o = json_loads (R.c_str (), 0, &err);
    if (!o)
        return false;
    bool good = true;
    std::set<int64_t> got;
    size_t i = 0;
    json_t *entry = NULL;
    json_t *r_lite = json_object_get (json_object_get (o, "execution"), "R_lite");
    if (!json_is_array (r_lite))
        good = false;
    json_array_foreach (r_lite, i, entry) {
        if (!expand_idset (json_string_value (json_object_get (entry, "rank")), got))
            good = false;
    }
    json_decref (o);
    return good && got == want;
}

// Find the vertex at a containment path. resource_query_t::db is the
// graph that the traverser uses, thus this is the live state.
static vtx_t vertex_at (resource_query_t *rq, const char *path)
{
    auto it = rq->db->metadata.by_path.find (path);
    if (it == rq->db->metadata.by_path.end () || it->second.empty ())
        BAIL_OUT ("the graph has no %s", path);
    return it->second.front ();
}

// Return the count of resources in the schedule span of the job on the
// vertex at a containment path. Return -2 if the vertex holds no entry
// for the job.
static int64_t alloc_span_count (resource_query_t *rq, const char *path, int64_t jobid)
{
    vtx_t v = vertex_at (rq, path);
    auto &sched = rq->db->resource_graph[v].schedule;
    auto it = sched.allocations.find (jobid);
    if (it == sched.allocations.end ())
        return -2;
    return planner_span_resource_count (sched.plans, it->second);
}

// Return true if the vertex at a containment path holds a reservation
// entry for the job.
static bool has_reservation (resource_query_t *rq, const char *path, int64_t jobid)
{
    auto &sched = rq->db->resource_graph[vertex_at (rq, path)].schedule;
    return sched.reservations.find (jobid) != sched.reservations.end ();
}

// Return true if find () reports no vertex for the criteria.
static bool find_is_empty (void *h, const char *criteria)
{
    json_t *o = nullptr;
    if (reapi_cli_t::find (h, criteria, o, std::string ("jgf")) != 0)
        return false;
    json_t *nodes = json_object_get (json_object_get (o, "graph"), "nodes");
    bool empty = (o == nullptr) || (json_array_size (nodes) == 0);
    json_decref (o);
    return empty;
}

// Return true if v or a descendant of v in the dominant subsystem holds an
// allocation entry of a job. This is the ground truth of what is held.
static bool subtree_has_allocation (const resource_graph_t &g, vtx_t v, subsystem_t dom)
{
    if (!g[v].schedule.allocations.empty ())
        return true;
    auto [ei, ei_end] = boost::out_edges (v, g);
    for (; ei != ei_end; ++ei)
        if (g[*ei].subsystem == dom && subtree_has_allocation (g, boost::target (*ei, g), dom))
            return true;
    return false;
}

// The count idata.occupied must equal the number of out-edges of v in the
// dominant subsystem whose target is busy. busy () reads the count, not
// the out-edges.
static bool occupied_exact (const resource_graph_t &g, vtx_t v, subsystem_t dom)
{
    uint32_t n = 0;
    auto [ei, ei_end] = boost::out_edges (v, g);
    for (; ei != ei_end; ++ei)
        if (g[*ei].subsystem == dom && busy (g, boost::target (*ei, g)))
            n++;
    return g[v].idata.occupied == n;
}

// Return true if a job holds the vertex at a containment path or a
// descendant of it. This is the same test that the traverser does.
static bool held_below_at (resource_query_t *rq, const char *path)
{
    return busy (rq->db->resource_graph, vertex_at (rq, path));
}

// Examine every vertex of the graph. For each vertex, busy () must be true
// exactly when an allocation entry is on the vertex or on a descendant of
// the vertex in the dominant subsystem, and the count of busy children
// must be exact. A shrink cuts the edges of each removed vertex and sets
// its count to 0, but the vertex stays in the graph and can keep its
// allocation entries, thus the two checks also apply to it.
static void check_held_below (resource_query_t *rq, const char *fmt, ...)
    __attribute__ ((format (printf, 2, 3)));

static void check_held_below (resource_query_t *rq, const char *fmt, ...)
{
    resource_graph_t &g = rq->db->resource_graph;
    subsystem_t dom = rq->matcher->dom_subsystem ();
    int mismatches = 0;
    std::string first;
    char desc[256];
    va_list ap;

    auto [vi, vi_end] = boost::vertices (g);
    for (; vi != vi_end; ++vi) {
        vtx_t v = *vi;
        bool want = subtree_has_allocation (g, v, dom);
        bool got = busy (g, v);
        if (!occupied_exact (g, v, dom)) {
            if (mismatches == 0)
                first = g[v].name + ": occupied differs from the count of busy children";
            mismatches++;
        } else if (want != got) {
            if (mismatches == 0)
                first =
                    g[v].name
                    + (got ? ": held, but no allocation below" : ": free, but an allocation below");
            mismatches++;
        }
    }
    va_start (ap, fmt);
    vsnprintf (desc, sizeof (desc), fmt, ap);
    va_end (ap);
    ok (mismatches == 0, "%s", desc);
    if (mismatches != 0)
        diag ("%d vertices disagree, the first is %s", mismatches, first.c_str ());
}

// A job holds one core of a node without exclusivity. The node itself
// holds no entry, thus by_excl () at the node sees nothing. An exclusive
// request for the node must still be refused while the first job runs
// past its planned end, because the update walk would give every core of
// the node to the new job.
static void test_shared_node_overrun ()
{
    resource_query_t *rq = make_rq (node_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0,
        "shared node: job 1 gets one core at t=0");
    // The policy first takes the highest id first, thus core1.
    ok (alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1, "shared node: job 1 holds core1");
    ok (alloc_span_count (rq, "/tiny0/node0/core0", 1) == -2, "shared node: core0 stays free");
    ok (alloc_span_count (rq, "/tiny0/node0", 1) == -2,
        "shared node: the node holds no entry of job 1");
    ok (held_below_at (rq, "/tiny0/node0") && held_below_at (rq, "/tiny0"),
        "shared node: the node and the cluster are held by job 1");
    ok (!held_below_at (rq, "/tiny0/node0/core0"), "shared node: the free core0 is not held");
    check_held_below (rq, "shared node: the held state agrees after the match of job 1");

    errno = 0;
    at = 5;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc < 0 && errno == EBUSY, "shared node: an exclusive node request at t=5 is refused");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "shared node: an exclusive node request at t=20 is refused while job 1 holds core1");
    ok (alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 2) == -2
            && alloc_span_count (rq, "/tiny0/node0/core0", 2) == -2
            && alloc_span_count (rq, "/tiny0/node0", 2) == -2,
        "shared node: the refused request changes no entry");
    ok (find_is_empty (h, "jobid-tag=2"), "shared node: no vertex keeps a tag of job 2");
    check_held_below (rq, "shared node: the held state agrees after the refused request");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_WITHOUT_ALLOCATING, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "shared node: an exclusive node request without allocation at t=20 is refused");
    ok (alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1
            && alloc_span_count (rq, "/tiny0/node0/core0", 2) == -2
            && alloc_span_count (rq, "/tiny0/node0", 2) == -2,
        "shared node: the request without allocation changes no entry");
    check_held_below (rq, "shared node: the held state agrees after the probe");

    // A reservation is optimistic about a job that overruns, but the
    // planner of the free core still holds the span of job 1 up to its
    // planned end. At t=20 that end is in the past, thus the planner
    // offers no later point, and the request is refused.
    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE_ORELSE_RESERVE, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "shared node: an exclusive node request with reservation at t=20 is refused");
    ok (reapi_cli_t::cancel (rq, 2, true) == 0, "shared node: the reservation, if any, is removed");
    check_held_below (rq, "shared node: the held state agrees after the reservation attempt");

    // A request at t=5 still ends before the planned end of job 1, thus
    // the planner offers the node from t=10 on. The new check must let
    // that reservation through: it is not an immediate request.
    errno = 0;
    at = 5;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE_ORELSE_RESERVE, 2, at, R);
    ok (rc == 0 && at == 10, "shared node: an exclusive node request at t=5 is reserved for t=10");
    ok (has_reservation (rq, "/tiny0/node0", 2) && has_reservation (rq, "/tiny0/node0/core0", 2)
            && has_reservation (rq, "/tiny0/node0/core1", 2),
        "shared node: the node and both cores hold a reservation of job 2");
    ok (alloc_span_count (rq, "/tiny0/node0", 2) == -2
            && alloc_span_count (rq, "/tiny0/node0/core0", 2) == -2
            && alloc_span_count (rq, "/tiny0/node0/core1", 2) == -2,
        "shared node: the reservation leaves no allocation of job 2");
    ok (held_below_at (rq, "/tiny0/node0") && !held_below_at (rq, "/tiny0/node0/core0"),
        "shared node: the node stays held by job 1, and the reservation does not hold core0");
    check_held_below (rq, "shared node: the held state agrees after the reservation");

    ok (reapi_cli_t::cancel (rq, 2, true) == 0, "shared node: the reservation is removed");
    ok (!has_reservation (rq, "/tiny0/node0", 2) && !has_reservation (rq, "/tiny0/node0/core0", 2)
            && !has_reservation (rq, "/tiny0/node0/core1", 2),
        "shared node: the cancel of the reservation removes each entry of job 2");
    ok (held_below_at (rq, "/tiny0/node0"), "shared node: the node stays held by job 1");
    check_held_below (rq, "shared node: the held state agrees after the cancel of the reservation");

    // A probe of a future match writes nothing at all.
    errno = 0;
    at = 5;
    rc = run_at (rq, excl_node_jobspec, MATCH_WITHOUT_ALLOCATING_FUTURE, 2, at, R);
    ok (rc == 0 && at == 10,
        "shared node: a future probe of an exclusive node request at t=5 finds t=10");
    ok (!has_reservation (rq, "/tiny0/node0", 2) && !has_reservation (rq, "/tiny0/node0/core0", 2)
            && !has_reservation (rq, "/tiny0/node0/core1", 2)
            && alloc_span_count (rq, "/tiny0/node0", 2) == -2,
        "shared node: the future probe leaves no entry of job 2");
    ok (held_below_at (rq, "/tiny0/node0") && !held_below_at (rq, "/tiny0/node0/core0"),
        "shared node: the future probe changes no held state");
    check_held_below (rq, "shared node: the held state agrees after the future probe");

    errno = 0;
    at = 20;
    rc = run_at (rq, core_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 3) == 1,
        "shared node: a core request at t=20 gets the free core0");
    check_held_below (rq, "shared node: the held state agrees after the match of job 3");
    ok (reapi_cli_t::cancel (rq, 3, true) == 0, "shared node: the core job is removed");
    check_held_below (rq, "shared node: the held state agrees after the cancel of job 3");

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "shared node: the full cancel of job 1 succeeds");
    check_held_below (rq, "shared node: the held state agrees after the cancel of job 1");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 4, at, R);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 4) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 4) == 1,
        "shared node: an exclusive node request at t=20 gets both cores after the cancel");
    ok (alloc_span_count (rq, "/tiny0/node0", 4) == 1 && held_below_at (rq, "/tiny0"),
        "shared node: job 4 holds the node, thus the cluster is held");
    check_held_below (rq, "shared node: the held state agrees after the match of job 4");

    ok (reapi_cli_t::cancel (rq, 4, true) == 0 && !held_below_at (rq, "/tiny0"),
        "shared node: after the cancel of job 4 the cluster is not held");
    check_held_below (rq, "shared node: the held state agrees after the cancel of job 4");
    delete rq;
}

// The refusal must not hide a free node: a second node that holds no job
// still takes an exclusive request.
static void test_alternative_node ()
{
    resource_query_t *rq = make_rq (two_node_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && R_ranks_are (R, {1}),
        "alt node: job 1 gets one core of node1 at t=0");
    check_held_below (rq, "alt node: the held state agrees after the match of job 1");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc == 0 && R_ranks_are (R, {0}),
        "alt node: an exclusive node request at t=20 gets the free node0");
    ok (alloc_span_count (rq, "/tiny0/node1/core1", 1) == 1
            && alloc_span_count (rq, "/tiny0/node1", 2) == -2
            && alloc_span_count (rq, "/tiny0/node1/core0", 2) == -2
            && alloc_span_count (rq, "/tiny0/node1/core1", 2) == -2,
        "alt node: node1 keeps the state of job 1 only");
    check_held_below (rq, "alt node: the held state agrees after the match of job 2");
    delete rq;
}

// A job holds one node of a rack exclusively. An exclusive rack request
// must be refused while that job runs past its planned end, because the
// update walk would give every node of the rack to the new job.
static void test_excl_rack_over_held_node ()
{
    resource_query_t *rq = make_rq (rack_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, excl_node_jobspec, 1, reserved, R, at, ov)
            == 0,
        "shadow: job 1 gets one exclusive node at t=0");
    check_held_below (rq, "shadow: the held state agrees after the match of job 1");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "shadow: an exclusive rack request at t=20 is refused while job 1 holds a node");
    ok (alloc_span_count (rq, "/tiny0/rack0", 2) == -2
            && alloc_span_count (rq, "/tiny0/rack0/node0", 2) == -2
            && alloc_span_count (rq, "/tiny0/rack0/node1", 2) == -2,
        "shadow: the refused rack request leaves no entry of job 2");
    check_held_below (rq, "shadow: the held state agrees after the refused request");

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "shadow: the full cancel of job 1 succeeds");
    check_held_below (rq, "shadow: the held state agrees after the cancel of job 1");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc == 0 && R_ranks_are (R, {0, 1}),
        "shadow: an exclusive rack request at t=20 gets both nodes after the cancel");
    check_held_below (rq, "shadow: the held state agrees after the match of job 3");
    delete rq;
}

// The refusal of a rack must not hide the other rack.
static void test_excl_rack_alternative ()
{
    resource_query_t *rq = make_rq (two_rack_jgf, params_prune);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && R_ranks_are (R, {3}),
        "alt rack: job 1 gets the core of node3 in rack1 at t=0");
    check_held_below (rq, "alt rack: the held state agrees after the match of job 1");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc == 0 && R_ranks_are (R, {0, 1, 2}),
        "alt rack: an exclusive rack request at t=20 gets the free rack0");
    check_held_below (rq, "alt rack: the held state agrees after the match of job 2");
    delete rq;
}

// The same state after a reload. The rv1exec reader replays an R with no
// scheduling key, and the jgf reader replays an R that carries one. Both
// must leave a span of the job on the node, so that the refusal holds.
static void test_reload_shared_node (bool rv1_scheduling)
{
    const char *label = rv1_scheduling ? "reload rv1" : "reload nosched";
    const char *params = rv1_scheduling ? params_rv1 : params_nosched;
    resource_query_t *rq = make_rq (node_jgf, params);
    void *h = static_cast<void *> (rq);
    std::string R;
    std::string R_out;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    if (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) != 0)
        BAIL_OUT ("the core match for the reload failed");
    delete rq;

    rq = make_rq (node_jgf, params);
    h = static_cast<void *> (rq);
    at = 0;
    ok (reapi_cli_t::update_allocate (h, 1, R, at, ov, R_out) == 0,
        "%s: job 1 is reloaded with one core of the node",
        label);
    ok (alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1
            && alloc_span_count (rq, "/tiny0/node0/core0", 1) == -2
            && alloc_span_count (rq, "/tiny0/node0", 1) == -2,
        "%s: the reloaded job holds core1 and the node holds no entry",
        label);
    ok (held_below_at (rq, "/tiny0/node0"), "%s: the node is held by job 1", label);
    check_held_below (rq, "%s: the held state agrees after the reload", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R_out);
    ok (rc < 0 && errno == EBUSY, "%s: an exclusive node request at t=20 is refused", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_WITHOUT_ALLOCATING, 2, at, R_out);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node request without allocation at t=20 is refused",
        label);
    check_held_below (rq, "%s: the held state agrees after the refused requests", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, core_jobspec, MATCH_ALLOCATE, 3, at, R_out);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 3) == 1,
        "%s: a core request at t=20 gets the free core0",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    ok (reapi_cli_t::cancel (rq, 3, true) == 0, "%s: the core job is removed", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 4, at, R_out);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 4) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 4) == 1,
        "%s: an exclusive node request at t=20 gets both cores after the cancel",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 4", label);
    delete rq;
}

// The nodex policies make every node exclusive, also for a request that
// names no node. A job that took one core under another policy and that
// a nodex instance reloads must still block the whole node.
static void test_reload_nodex_slot_core (bool rv1_scheduling)
{
    const char *label = rv1_scheduling ? "nodex reload rv1" : "nodex reload nosched";
    const char *params = rv1_scheduling ? params_rv1 : params_nosched;
    const char *params_x = rv1_scheduling ? params_nodex_rv1 : params_nodex;
    resource_query_t *rq = make_rq (node_jgf, params);
    void *h = static_cast<void *> (rq);
    std::string R;
    std::string R_out;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    // A nodex instance cannot create a job that holds one core only, thus
    // the job comes from an instance with the policy first.
    if (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) != 0)
        BAIL_OUT ("the core match for the nodex reload failed");
    delete rq;

    rq = make_rq (node_jgf, params_x);
    h = static_cast<void *> (rq);
    at = 0;
    ok (reapi_cli_t::update_allocate (h, 1, R, at, ov, R_out) == 0,
        "%s: job 1 is reloaded with one core of the node",
        label);
    ok (alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1
            && alloc_span_count (rq, "/tiny0/node0/core0", 1) == -2
            && alloc_span_count (rq, "/tiny0/node0", 1) == -2,
        "%s: the reloaded job holds core1 and the node holds no entry",
        label);
    check_held_below (rq, "%s: the held state agrees after the reload", label);

    // The request names no node, thus by_excl () never runs at the node.
    errno = 0;
    at = 20;
    rc = run_at (rq, slot_core_jobspec, MATCH_ALLOCATE, 2, at, R_out);
    ok (rc < 0 && errno == EBUSY, "%s: a core request at t=20 is refused", label);
    ok (alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1
            && alloc_span_count (rq, "/tiny0/node0/core0", 2) == -2
            && alloc_span_count (rq, "/tiny0/node0", 2) == -2,
        "%s: the refused core request changes no entry",
        label);

    errno = 0;
    at = 20;
    rc = run_at (rq, slot_core_jobspec, MATCH_WITHOUT_ALLOCATING, 2, at, R_out);
    ok (rc < 0 && errno == EBUSY, "%s: a core probe at t=20 is refused", label);
    ok (find_is_empty (h, "jobid-tag=2"), "%s: no vertex keeps a tag of job 2", label);
    check_held_below (rq, "%s: the held state agrees after the probe", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R_out);
    ok (rc < 0 && errno == EBUSY, "%s: an exclusive node request at t=20 is refused", label);
    check_held_below (rq, "%s: the held state agrees after the refused requests", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, slot_core_jobspec, MATCH_ALLOCATE, 3, at, R_out);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 3) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 3) == 1
            && alloc_span_count (rq, "/tiny0/node0", 3) == 1,
        "%s: a core request at t=20 takes the whole node after the cancel",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    delete rq;
}

// A job holds one core of each of two nodes. A partial release frees one
// node. The other node keeps the held core, thus an exclusive request for
// the two nodes must be refused while the job runs past its planned end,
// and the released node must be available.
static void test_partial_release_shared_then_overrun ()
{
    resource_query_t *rq = make_rq (two_node_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    bool full_removal = true;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h,
                                     MATCH_ALLOCATE,
                                     shared_two_node_jobspec,
                                     1,
                                     reserved,
                                     R,
                                     at,
                                     ov)
                == 0
            && R_ranks_are (R, {0, 1}),
        "partial shared: job 1 gets one core of each node at t=0");
    ok (held_below_at (rq, "/tiny0/node0") && held_below_at (rq, "/tiny0/node1"),
        "partial shared: each node is held by job 1");
    check_held_below (rq, "partial shared: the held state agrees after the match of job 1");

    full_removal = true;
    ok (reapi_cli_t::cancel (h, 1, rank1_R, false, full_removal) == 0 && !full_removal,
        "partial shared: the release of rank 1 is not a full removal");
    ok (alloc_span_count (rq, "/tiny0/node1/core0", 1) == -2
            && alloc_span_count (rq, "/tiny0/node1/core1", 1) == -2,
        "partial shared: node1 holds no entry of job 1");
    ok (!held_below_at (rq, "/tiny0/node1"), "partial shared: node1 is not held after the release");
    ok (held_below_at (rq, "/tiny0/node0") && held_below_at (rq, "/tiny0"),
        "partial shared: node0 and the cluster stay held by job 1");
    check_held_below (rq, "partial shared: the held state agrees after the release of rank 1");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_two_node_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "partial shared: an exclusive request for both nodes at t=20 is refused");
    ok (find_is_empty (h, "jobid-tag=2"), "partial shared: no vertex keeps a tag of job 2");
    check_held_below (rq, "partial shared: the held state agrees after the refused request");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc == 0 && R_ranks_are (R, {1}),
        "partial shared: an exclusive node request at t=20 gets the released node1");
    check_held_below (rq, "partial shared: the held state agrees after the match of job 2");
    ok (reapi_cli_t::cancel (rq, 2, true) == 0, "partial shared: job 2 is removed");

    full_removal = false;
    ok (reapi_cli_t::cancel (h, 1, rank0_R, false, full_removal) == 0 && full_removal,
        "partial shared: the release of rank 0 completes the cancel of job 1");
    check_held_below (rq, "partial shared: the held state agrees after the release of rank 0");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_two_node_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc == 0 && R_ranks_are (R, {0, 1}),
        "partial shared: an exclusive request for both nodes at t=20 succeeds after the release");
    check_held_below (rq, "partial shared: the held state agrees after the match of job 3");
    delete rq;
}

// The same shape with an exclusive job: the new check must not change the
// state that by_excl () already protects.
static void test_partial_release_excl_then_overrun ()
{
    resource_query_t *rq = make_rq (two_node_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    bool full_removal = true;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h,
                                     MATCH_ALLOCATE,
                                     excl_two_node_jobspec,
                                     1,
                                     reserved,
                                     R,
                                     at,
                                     ov)
                == 0
            && R_ranks_are (R, {0, 1}),
        "partial excl: job 1 gets both nodes exclusively at t=0");
    check_held_below (rq, "partial excl: the held state agrees after the match of job 1");

    full_removal = true;
    ok (reapi_cli_t::cancel (h, 1, rank1_R, false, full_removal) == 0 && !full_removal,
        "partial excl: the release of rank 1 is not a full removal");
    check_held_below (rq, "partial excl: the held state agrees after the release of rank 1");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_two_node_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "partial excl: an exclusive request for both nodes at t=20 is refused");
    check_held_below (rq, "partial excl: the held state agrees after the refused request");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc == 0 && R_ranks_are (R, {1}),
        "partial excl: an exclusive node request at t=20 gets the released node1");
    ok (reapi_cli_t::cancel (rq, 2, true) == 0, "partial excl: job 2 is removed");

    errno = 0;
    at = 20;
    rc = run_at (rq, core_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc == 0 && R_ranks_are (R, {1}),
        "partial excl: a core request at t=20 gets the released node1");
    ok (reapi_cli_t::cancel (rq, 3, true) == 0, "partial excl: job 3 is removed");
    check_held_below (rq, "partial excl: the held state agrees after the released node is used");

    full_removal = false;
    ok (reapi_cli_t::cancel (h, 1, rank0_R, false, full_removal) == 0 && full_removal,
        "partial excl: the release of rank 0 completes the cancel of job 1");
    check_held_below (rq, "partial excl: the held state agrees after the release of rank 0");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_two_node_jobspec, MATCH_ALLOCATE, 4, at, R);
    ok (rc == 0 && R_ranks_are (R, {0, 1}),
        "partial excl: an exclusive request for both nodes at t=20 succeeds after the release");
    check_held_below (rq, "partial excl: the held state agrees after the match of job 4");
    delete rq;
}

// The same state as the partial release of a shared job, but after a
// reload: the R of job 1 names rank 1 in free_ranks. Only the jgf reader
// can express a freed rank, thus this case uses the rv1 match format.
static void test_reload_partial_then_overrun ()
{
    resource_query_t *rq = make_rq (two_node_jgf, params_rv1);
    void *h = static_cast<void *> (rq);
    std::string R;
    std::string R_out;
    bool reserved = false;
    bool full_removal = true;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    if (reapi_cli_t::match_allocate (h,
                                     MATCH_ALLOCATE,
                                     shared_two_node_jobspec,
                                     1,
                                     reserved,
                                     R,
                                     at,
                                     ov)
        != 0)
        BAIL_OUT ("the two-node match for the partial reload failed");
    delete rq;

    json_error_t err;
    json_t *o = json_loads (R.c_str (), 0, &err);
    json_t *scheduling = o ? json_object_get (o, "scheduling") : nullptr;
    if (!scheduling)
        BAIL_OUT ("the two-node R has no scheduling key");
    json_object_set_new (scheduling, "free_ranks", json_string ("1"));
    char *s = json_dumps (o, JSON_COMPACT);
    std::string R_free1 = s;
    free (s);
    json_decref (o);

    rq = make_rq (two_node_jgf, params_rv1);
    h = static_cast<void *> (rq);
    at = 0;
    ok (reapi_cli_t::update_allocate (h, 1, R_free1, at, ov, R_out) == 0
            && R_ranks_are (R_out, {0}),
        "reload partial: job 1 is reloaded with rank 1 in free_ranks");
    ok (alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1
            && alloc_span_count (rq, "/tiny0/node1/core0", 1) == -2
            && alloc_span_count (rq, "/tiny0/node1/core1", 1) == -2,
        "reload partial: the reloaded job holds one core of node0 only");
    ok (held_below_at (rq, "/tiny0/node0") && !held_below_at (rq, "/tiny0/node1"),
        "reload partial: node0 is held by job 1 and node1 is not held");
    check_held_below (rq, "reload partial: the held state agrees after the reload");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_two_node_jobspec, MATCH_ALLOCATE, 2, at, R_out);
    ok (rc < 0 && errno == EBUSY,
        "reload partial: an exclusive request for both nodes at t=20 is refused");
    check_held_below (rq, "reload partial: the held state agrees after the refused request");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R_out);
    ok (rc == 0 && R_ranks_are (R_out, {1}),
        "reload partial: an exclusive node request at t=20 gets the released node1");
    ok (reapi_cli_t::cancel (rq, 2, true) == 0, "reload partial: job 2 is removed");
    check_held_below (rq, "reload partial: the held state agrees after the match of job 2");

    full_removal = false;
    ok (reapi_cli_t::cancel (h, 1, rank0_R, false, full_removal) == 0 && full_removal,
        "reload partial: the release of rank 0 completes the cancel of job 1");
    check_held_below (rq, "reload partial: the held state agrees after the release of rank 0");

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_two_node_jobspec, MATCH_ALLOCATE, 3, at, R_out);
    ok (rc == 0 && R_ranks_are (R_out, {0, 1}),
        "reload partial: an exclusive request for both nodes at t=20 succeeds after the release");
    check_held_below (rq, "reload partial: the held state agrees after the match of job 3");
    delete rq;
}

// A shrink by path removes the subtree that holds a job. The removal by
// path does not reduce the aggregate spans of the ancestors, but it takes
// the busy child away from each ancestor, thus the cluster is free after
// the shrink. The other rack is not held, thus an exclusive request for
// it succeeds.
static void test_shrink_frees_ancestors ()
{
    const char *label = "shrink";
    const char *target = "/tiny0/rack1";
    resource_query_t *rq = make_rq (two_rack_jgf, params_prune);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && R_ranks_are (R, {3}),
        "%s: job 1 gets the core of node3 in rack1 at t=0",
        label);
    ok (held_below_at (rq, "/tiny0") && held_below_at (rq, "/tiny0/rack1")
            && !held_below_at (rq, "/tiny0/rack0"),
        "%s: the cluster and rack1 are held by job 1, and rack0 is not held",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 1", label);

    // The removal by path does not reduce the aggregate spans of the
    // ancestors, thus the cluster keeps the aggregate span of job 1 until
    // the cancel of job 1. No vertex below the cluster holds job 1, thus
    // the cluster is not held: the aggregate span is not a record of what
    // the job holds.
    ok (reapi_cli_t::remove_subgraph (h, target) == 0, "%s: the subgraph is removed", label);
    ok (rq->db->resource_graph[vertex_at (rq, "/tiny0")].idata.job2span.contains (1),
        "%s: the cluster keeps the aggregate span of job 1 after the shrink",
        label);
    ok (!held_below_at (rq, "/tiny0") && !held_below_at (rq, "/tiny0/rack0"),
        "%s: the cluster and rack0 are not held after the shrink",
        label);
    check_held_below (rq, "%s: the held state agrees after the shrink", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc == 0 && R_ranks_are (R, {0, 1, 2}),
        "%s: an exclusive rack request at t=20 gets the three nodes of rack0",
        label);
    ok (held_below_at (rq, "/tiny0"), "%s: the cluster is held by job 2", label);
    check_held_below (rq, "%s: the held state agrees after the match of job 2", label);

    // The cancel of job 1 finds the removed vertices through the by_jobid
    // index and removes the aggregate span of job 1 from the cluster.
    ok (reapi_cli_t::cancel (h, 1, false) == 0,
        "%s: the full cancel of job 1 succeeds after the shrink",
        label);
    ok (!rq->db->resource_graph[vertex_at (rq, "/tiny0")].idata.job2span.contains (1),
        "%s: the cluster holds no aggregate span of job 1",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);
    ok (reapi_cli_t::cancel (h, 2, false) == 0 && !held_below_at (rq, "/tiny0"),
        "%s: after the cancel of job 2 the cluster is not held",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancels", label);
    delete rq;
}

// A shrink by rank removes the vertices of the rank only. A descendant
// with no rank of its own stays in the graph with the entry of its job,
// but the shrink cuts every edge of the removed node, thus the descendant
// is no longer below the rack. The removal takes the busy child away
// from each ancestor, thus the rack is free after the shrink, and an
// exclusive rack request gets the remaining nodes.
static void test_rank_shrink_rankless_descendant (const char *params, const char *policy)
{
    std::string lbl = std::string ("rank shrink ") + policy;
    const char *label = lbl.c_str ();
    resource_query_t *rq = make_rq (rankless_core_jgf, params);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    // The policies high and first take the highest id first, thus node2,
    // the node with the core that has no rank. The test removes the
    // first out-edge of the rack, because the removal of the last
    // out-edge reaches a defect of remove_metadata_outedges (), which
    // another change corrects.
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/rack0/node2/core0", 1) == 1,
        "%s: job 1 gets the core of node2, which has no rank",
        label);
    ok (held_below_at (rq, "/tiny0/rack0"), "%s: rack0 is held by job 1", label);
    check_held_below (rq, "%s: the held state agrees after the match of job 1", label);

    // Keep the vertices of node2 and its core: the shrink removes their
    // paths from the metadata.
    vtx_t node2 = vertex_at (rq, "/tiny0/rack0/node2");
    vtx_t core = vertex_at (rq, "/tiny0/rack0/node2/core0");

    // The module shrinks a rank with these three calls, in this order.
    ok (rq->traverser->remove (std::set<int64_t>{2}) == 0
            && rq->traverser->remove_subgraph (std::set<int64_t>{2}) == 0
            && rq->traverser->initialize () == 0,
        "%s: the shrink of rank 2 succeeds",
        label);
    // The core of node2 has no rank, thus the removal of rank 2 frees no
    // count of job 1: node2 holds no entry of job 1, and the core is not a
    // vertex of rank 2. The aggregate span of job 1 on rack0 and on the
    // cluster stays until the cancel of job 1. The core keeps its entry,
    // but it has no in-edge, thus no allocation of job 1 is below rack0,
    // and rack0 and the cluster are free.
    ok (rq->db->resource_graph[vertex_at (rq, "/tiny0/rack0")].idata.job2span.contains (1)
            && rq->db->resource_graph[vertex_at (rq, "/tiny0")].idata.job2span.contains (1),
        "%s: rack0 and the cluster keep the aggregate span of job 1 after the shrink",
        label);
    ok (rq->db->resource_graph[core].schedule.allocations.contains (1)
            && boost::in_degree (core, rq->db->resource_graph) == 0
            && boost::in_degree (node2, rq->db->resource_graph) == 0
            && boost::out_degree (node2, rq->db->resource_graph) == 0,
        "%s: the cut-off core keeps the entry of job 1, and node2 and the core have no edge",
        label);
    ok (!held_below_at (rq, "/tiny0/rack0") && !held_below_at (rq, "/tiny0"),
        "%s: rack0 and the cluster are not held after the shrink",
        label);
    check_held_below (rq, "%s: the held state agrees after the shrink", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_WITHOUT_ALLOCATING, 2, at, R);
    ok (rc == 0 && R_ranks_are (R, {0, 1}),
        "%s: an exclusive rack probe at t=20 finds the two remaining nodes after the shrink",
        label);
    ok (find_is_empty (h, "jobid-tag=2"), "%s: the probe leaves no tag of job 2", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc == 0 && R_ranks_are (R, {0, 1}),
        "%s: an exclusive rack request at t=20 gets the two remaining nodes after the shrink",
        label);
    ok (alloc_span_count (rq, "/tiny0/rack0", 2) == 1 && held_below_at (rq, "/tiny0/rack0"),
        "%s: job 2 holds rack0",
        label);
    ok (rq->db->resource_graph[core].schedule.allocations.size () == 1,
        "%s: the cut-off core keeps the entry of job 1 only",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 2", label);

    // The cancel of job 1 finds its vertices through the by_jobid index
    // and removes each aggregate span of job 1, also the span of rack0.
    ok (reapi_cli_t::cancel (h, 1, false) == 0,
        "%s: the full cancel of job 1 succeeds after the shrink",
        label);
    ok (!rq->db->resource_graph[vertex_at (rq, "/tiny0/rack0")].idata.job2span.contains (1)
            && rq->db->resource_graph[core].schedule.allocations.empty (),
        "%s: the cancel of job 1 removes its aggregate span and the entry of the core",
        label);
    ok (held_below_at (rq, "/tiny0/rack0") && alloc_span_count (rq, "/tiny0/rack0", 2) == 1,
        "%s: after the cancel of job 1 rack0 stays held by job 2",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    ok (reapi_cli_t::cancel (rq, 2, true) == 0 && !held_below_at (rq, "/tiny0/rack0")
            && !held_below_at (rq, "/tiny0"),
        "%s: after the cancel of job 2 rack0 and the cluster are not held",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 2", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc == 0 && R_ranks_are (R, {0, 1}),
        "%s: an exclusive rack request at t=20 gets the two remaining nodes after the cancels",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    delete rq;
}

// A shrink of rank 2 cuts the held core of node2 off the rack, as in the
// case above. Then a regrow of rank 2 adds the graph again. The reader
// finds rack0 and the core by path and rank, thus it adds a new node2
// only, with the edges rack0 -> node2 and node2 -> core. The core holds
// the entry of job 1 before the edge node2 -> core exists, thus no change
// of an allocation entry sets the counts. The insertion of the edge must
// count the busy core on the new node2, and the new busy node2 on rack0,
// and rack0 on the cluster, thus the count of each of the three is 1.
// Without these counts rack0 is free, and an exclusive rack request gets
// the core of job 1 a second time.
static void test_regrow_reconnects_held_core (const char *params, const char *policy)
{
    std::string lbl = std::string ("regrow ") + policy;
    const char *label = lbl.c_str ();
    resource_query_t *rq = make_rq (rankless_core_jgf, params);
    void *h = static_cast<void *> (rq);
    const resource_graph_t &g = rq->db->resource_graph;
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    // The policies high and first take the highest id first, thus node2,
    // the node with the core that has no rank.
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/rack0/node2/core0", 1) == 1,
        "%s: job 1 gets the core of node2, which has no rank",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 1", label);

    // Keep the vertices of node2 and its core: the shrink removes the
    // path of node2 from the metadata.
    vtx_t node2_old = vertex_at (rq, "/tiny0/rack0/node2");
    vtx_t core = vertex_at (rq, "/tiny0/rack0/node2/core0");
    vtx_t rack0 = vertex_at (rq, "/tiny0/rack0");
    vtx_t cluster = vertex_at (rq, "/tiny0");

    // The module shrinks a rank with these three calls, in this order.
    ok (rq->traverser->remove (std::set<int64_t>{2}) == 0
            && rq->traverser->remove_subgraph (std::set<int64_t>{2}) == 0
            && rq->traverser->initialize () == 0,
        "%s: the shrink of rank 2 succeeds",
        label);
    ok (!held_below_at (rq, "/tiny0/rack0") && !held_below_at (rq, "/tiny0"),
        "%s: rack0 and the cluster are not held after the shrink",
        label);
    ok (g[core].schedule.allocations.contains (1) && boost::in_degree (core, g) == 0,
        "%s: the cut-off core keeps the entry of job 1 and has no in-edge",
        label);
    check_held_below (rq, "%s: the held state agrees after the shrink", label);

    ok (reapi_cli_t::add_subgraph (h, rankless_core_jgf) == 0,
        "%s: the regrow of rank 2 succeeds",
        label);
    vtx_t node2_new = vertex_at (rq, "/tiny0/rack0/node2");
    ok (node2_new != node2_old && vertex_at (rq, "/tiny0/rack0/node2/core0") == core,
        "%s: the regrow adds a new node2 and keeps the core",
        label);
    ok (boost::in_degree (core, g) == 1
            && boost::source (*boost::in_edges (core, g).first, g) == node2_new,
        "%s: the core has one in-edge, from the new node2",
        label);
    ok (g[core].schedule.allocations.size () == 1 && g[core].schedule.allocations.contains (1),
        "%s: the core keeps exactly the entry of job 1",
        label);
    ok (g[node2_new].idata.occupied == 1 && g[rack0].idata.occupied == 1
            && g[cluster].idata.occupied == 1,
        "%s: the new node2, rack0 and the cluster each count one busy child",
        label);
    ok (held_below_at (rq, "/tiny0/rack0/node2") && held_below_at (rq, "/tiny0/rack0")
            && held_below_at (rq, "/tiny0"),
        "%s: the new node2, rack0 and the cluster are held by job 1",
        label);
    ok (boost::in_degree (node2_old, g) == 0 && boost::out_degree (node2_old, g) == 0
            && g[node2_old].idata.occupied == 0,
        "%s: the old node2 has no edge and a count of 0",
        label);
    check_held_below (rq, "%s: the held state agrees after the regrow", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_WITHOUT_ALLOCATING, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive rack probe at t=20 is refused while job 1 holds the core",
        label);
    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive rack request at t=20 is refused while job 1 holds the core",
        label);
    ok (g[core].schedule.allocations.size () == 1 && g[core].schedule.allocations.contains (1),
        "%s: the refused requests leave the core with the entry of job 1 only",
        label);
    ok (find_is_empty (h, "jobid-tag=2"), "%s: no vertex keeps a tag of job 2", label);
    check_held_below (rq, "%s: the held state agrees after the refused requests", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
    ok (g[core].schedule.allocations.empty (),
        "%s: the core holds no entry after the cancel",
        label);
    ok (!held_below_at (rq, "/tiny0/rack0") && !held_below_at (rq, "/tiny0"),
        "%s: rack0 and the cluster are not held after the cancel of job 1",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc == 0 && R_ranks_are (R, {0, 1, 2}),
        "%s: an exclusive rack request at t=20 gets the three nodes after the cancel",
        label);
    ok (g[core].schedule.allocations.size () == 1 && g[core].schedule.allocations.contains (3),
        "%s: the core holds exactly one entry, of job 3",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    delete rq;
}

// A shrink of two ranks while a third job holds a node that stays. The
// removal by rank reduces the aggregate spans of the ancestors, thus the
// rack keeps the aggregate span of the third job only. Note: the removal
// reduces the span of each job of the two ranks by the count that the
// two ranks free together. The core of node2 has no rank, thus only the
// core of node1 is counted, and that count also drains the span of job 1.
static void test_two_rank_shrink_other_holder ()
{
    const char *label = "two-rank shrink";
    resource_query_t *rq = make_rq (rankless_core_jgf, params_prune);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    // The policy first takes the highest id first, thus node2, then
    // node1, then node0. The test removes the first two out-edges of
    // the rack, because the removal of the last out-edge reaches a
    // defect of remove_metadata_outedges (), which another change
    // corrects.
    at = 0;
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/rack0/node2/core0", 1) == 1,
        "%s: job 1 gets the core of node2, which has no rank",
        label);
    at = 0;
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 2, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/rack0/node1/core0", 2) == 1,
        "%s: job 2 gets the core of node1",
        label);
    at = 0;
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 3, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/rack0/node0/core0", 3) == 1,
        "%s: job 3 gets the core of node0",
        label);
    ok (held_below_at (rq, "/tiny0/rack0"), "%s: rack0 is held", label);
    check_held_below (rq, "%s: the held state agrees after the three matches", label);

    ok (rq->traverser->remove (std::set<int64_t>{1, 2}) == 0
            && rq->traverser->remove_subgraph (std::set<int64_t>{1, 2}) == 0
            && rq->traverser->initialize () == 0,
        "%s: the shrink of rank 1 and rank 2 succeeds",
        label);
    {
        auto &j2s = rq->db->resource_graph[vertex_at (rq, "/tiny0/rack0")].idata.job2span;
        ok (j2s.size () == 1 && j2s.contains (3),
            "%s: rack0 keeps the aggregate span of job 3 only",
            label);
    }
    ok (held_below_at (rq, "/tiny0/rack0"), "%s: rack0 stays held by job 3", label);
    check_held_below (rq, "%s: the held state agrees after the shrink", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 4, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive rack request at t=20 is refused while job 3 holds node0",
        label);
    check_held_below (rq, "%s: the held state agrees after the refused request", label);

    ok (reapi_cli_t::cancel (h, 3, false) == 0, "%s: the full cancel of job 3 succeeds", label);
    ok (!held_below_at (rq, "/tiny0/rack0"), "%s: rack0 is not held after the cancel", label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 3", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 4, at, R);
    ok (rc == 0 && R_ranks_are (R, {0}),
        "%s: an exclusive rack request at t=20 gets node0 after the cancel of job 3",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 4", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
    ok (reapi_cli_t::cancel (h, 2, false) == 0, "%s: the full cancel of job 2 succeeds", label);
    check_held_below (rq, "%s: the held state agrees after the cancels of job 1 and job 2", label);
    delete rq;
}

// A job holds one core of a node in each of two racks. A partial release
// of the node in rack1 frees rack1: the release takes the last entry of
// the job below rack1, thus rack1 has no busy child. With a rack filter,
// the release also reduces the aggregate span of the job on rack1 to
// zero and removes it. The tag and the x_checker span of the job stay on
// rack1 until the final cancel, but they do not hold the rack. rack0
// stays held by the job. The outcomes must not depend on the filters.
static void test_partial_release_frees_rack (const char *params, const char *filter)
{
    std::string lbl = std::string ("released rack ") + filter;
    const char *label = lbl.c_str ();
    resource_query_t *rq = make_rq (two_rack_jgf, params);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    bool full_removal = true;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h,
                                     MATCH_ALLOCATE,
                                     shared_two_node_jobspec,
                                     1,
                                     reserved,
                                     R,
                                     at,
                                     ov)
                == 0
            && R_ranks_are (R, {2, 3}),
        "%s: job 1 gets one core of node2 in rack0 and of node3 in rack1",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 1", label);

    full_removal = true;
    ok (reapi_cli_t::cancel (h, 1, rank3_R, false, full_removal) == 0 && !full_removal,
        "%s: the release of rank 3 is not a full removal",
        label);
    ok (!held_below_at (rq, "/tiny0/rack1") && held_below_at (rq, "/tiny0/rack0"),
        "%s: rack1 is not held and rack0 stays held by job 1",
        label);
    check_held_below (rq, "%s: the held state agrees after the release of rank 3", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc == 0 && R_ranks_are (R, {3}),
        "%s: an exclusive rack request at t=20 gets the released rack1",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 2", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: a second exclusive rack request at t=20 is refused while job 1 holds rack0",
        label);
    ok (find_is_empty (h, "jobid-tag=3"), "%s: no vertex keeps a tag of job 3", label);
    check_held_below (rq, "%s: the held state agrees after the refused request", label);

    ok (reapi_cli_t::cancel (rq, 2, true) == 0, "%s: job 2 is removed", label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 2", label);

    full_removal = false;
    ok (reapi_cli_t::cancel (h, 1, rank2_R, false, full_removal) == 0 && full_removal,
        "%s: the release of rank 2 completes the cancel of job 1",
        label);
    check_held_below (rq, "%s: the held state agrees after the release of rank 2", label);
    ok (!held_below_at (rq, "/tiny0/rack0") && !held_below_at (rq, "/tiny0/rack1"),
        "%s: rack0 and rack1 are not held after the cancel of job 1",
        label);

    // Both racks are free. The policy first takes them in an order that
    // depends on the filters, thus two requests must get one rack each.
    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 3, at, R);
    bool got_rack0 = (rc == 0 && R_ranks_are (R, {0, 1, 2}));
    ok (got_rack0 || (rc == 0 && R_ranks_are (R, {3})),
        "%s: an exclusive rack request at t=20 gets a rack after the cancel of job 1",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    errno = 0;
    at = 20;
    rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 4, at, R);
    ok (rc == 0 && R_ranks_are (R, got_rack0 ? std::set<int64_t>{3} : std::set<int64_t>{0, 1, 2}),
        "%s: a second exclusive rack request at t=20 gets the other rack",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 4", label);
    delete rq;
}

// A reservation has no allocation entry, thus it does not hold the node
// at the current time. An immediate request in the window of the
// reservation is refused by the planner. After the window, the expired
// reservation does not refuse the request. The outcomes must not depend
// on the filters.
static void test_expired_reservation_frees_node (const char *params, const char *filter)
{
    std::string lbl = std::string ("expired reservation ") + filter;
    const char *label = lbl.c_str ();
    resource_query_t *rq = make_rq (node_jgf, params);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, excl_node_jobspec, 1, reserved, R, at, ov)
            == 0,
        "%s: job 1 gets the node exclusively at t=0",
        label);
    errno = 0;
    at = 0;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE_ORELSE_RESERVE, 2, at, R);
    ok (rc == 0 && at == 10, "%s: job 2 reserves the node exclusively for t=10", label);
    ok (has_reservation (rq, "/tiny0/node0", 2),
        "%s: the node holds a reservation of job 2",
        label);
    check_held_below (rq, "%s: the held state agrees after the reservation", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
    ok (!held_below_at (rq, "/tiny0/node0") && !held_below_at (rq, "/tiny0"),
        "%s: the reservation of job 2 does not hold the node or the cluster",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    errno = 0;
    at = 5;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node request at t=5 is refused, because it overlaps the reservation",
        label);
    errno = 0;
    at = 15;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node request at t=15 is refused in the window of the reservation",
        label);
    ok (find_is_empty (h, "jobid-tag=3"), "%s: no vertex keeps a tag of job 3", label);
    check_held_below (rq, "%s: the held state agrees after the refused requests", label);

    errno = 0;
    at = 30;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 3) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 3) == 1,
        "%s: an exclusive node request at t=30 gets both cores after the reservation expires",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    delete rq;

    // The same with a reservation that is not exclusive. Two jobs fill
    // the node, and a third job reserves one core.
    rq = make_rq (node_jgf, params);
    h = static_cast<void *> (rq);
    at = 0;
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1,
        "%s: shared: job 1 gets core1",
        label);
    at = 0;
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 3, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/node0/core0", 3) == 1,
        "%s: shared: job 3 gets core0",
        label);
    errno = 0;
    at = 0;
    rc = run_at (rq, core_jobspec, MATCH_ALLOCATE_ORELSE_RESERVE, 2, at, R);
    ok (rc == 0 && at == 10, "%s: shared: job 2 reserves one core for t=10", label);
    check_held_below (rq, "%s: shared: the held state agrees after the reservation", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0 && reapi_cli_t::cancel (h, 3, false) == 0,
        "%s: shared: the full cancel of job 1 and job 3 succeeds",
        label);
    ok (!held_below_at (rq, "/tiny0/node0"),
        "%s: shared: the reservation of job 2 does not hold the node",
        label);
    check_held_below (rq, "%s: shared: the held state agrees after the cancels", label);

    errno = 0;
    at = 30;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 4, at, R);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 4) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 4) == 1,
        "%s: shared: an exclusive node request at t=30 gets both cores",
        label);
    check_held_below (rq, "%s: shared: the held state agrees after the match of job 4", label);
    delete rq;
}

// The dominant subsystem is power. A job holds one power unit of a node.
// When the node is an exclusive type, the update walk of a request would
// give every power unit of the node to the new job, thus by_shadow ()
// must refuse the node in the power subsystem.
static void test_power_dominant_overrun ()
{
    const char *label = "power";
    resource_query_t *rq = make_rq (power_jgf, params_power);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, slot_power_jobspec, 1, reserved, R, at, ov)
            == 0,
        "%s: job 1 gets one power unit at t=0",
        label);
    // The policy first takes the highest id first, thus power1.
    ok (alloc_span_count (rq, "/pdu0/node0/power1", 1) == 1
            && alloc_span_count (rq, "/pdu0/node0/power0", 1) == -2
            && alloc_span_count (rq, "/pdu0/node0", 1) == -2,
        "%s: job 1 holds power1, and the node holds no entry of job 1",
        label);
    ok (held_below_at (rq, "/pdu0/node0") && held_below_at (rq, "/pdu0")
            && !held_below_at (rq, "/pdu0/node0/power0"),
        "%s: the node and the pdu are held by job 1, and power0 is not held",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 1", label);

    // The node is not an exclusive type yet, thus the free power0 serves
    // a probe at t=20.
    errno = 0;
    at = 20;
    rc = run_at (rq, slot_power_jobspec, MATCH_WITHOUT_ALLOCATING, 2, at, R);
    ok (rc == 0, "%s: a power probe at t=20 succeeds while the node is not exclusive", label);

    // Make the node an exclusive type, as the nodex policies do.
    rq->matcher->add_exclusive_resource_type (
        rq->db->resource_graph[vertex_at (rq, "/pdu0/node0")].type);
    errno = 0;
    at = 20;
    rc = run_at (rq, slot_power_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: a power request at t=20 is refused while job 1 holds power1 below the node",
        label);
    ok (alloc_span_count (rq, "/pdu0/node0/power0", 2) == -2
            && alloc_span_count (rq, "/pdu0/node0/power1", 2) == -2
            && alloc_span_count (rq, "/pdu0/node0", 2) == -2
            && alloc_span_count (rq, "/pdu0/node0/power1", 1) == 1,
        "%s: the refused request leaves no entry of job 2",
        label);
    ok (find_is_empty (h, "jobid-tag=2"), "%s: no vertex keeps a tag of job 2", label);
    check_held_below (rq, "%s: the held state agrees after the refused request", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, slot_power_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc == 0 && alloc_span_count (rq, "/pdu0/node0", 3) == 1
            && alloc_span_count (rq, "/pdu0/node0/power0", 3) == 1
            && alloc_span_count (rq, "/pdu0/node0/power1", 3) == 1,
        "%s: a power request at t=20 gets the whole node after the cancel",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    delete rq;
}

// The count idata.occupied of each vertex is exact in the recorded
// dominant subsystem only. A matcher with another dominant subsystem
// would read counts of the wrong edges, thus the traverser refuses it
// with ENOTSUP while a job holds state, and keeps the recorded subsystem
// and the counts. With no job state, each count is 0 in each subsystem,
// thus the change is allowed.
static void test_dom_subsystem_change_refused ()
{
    const char *label = "dom change";
    resource_query_t *rq = make_rq (power_jgf, params_power);
    void *h = static_cast<void *> (rq);
    const resource_graph_t &g = rq->db->resource_graph;
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;

    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, slot_power_jobspec, 1, reserved, R, at, ov)
                == 0
            && alloc_span_count (rq, "/pdu0/node0/power1", 1) == 1,
        "%s: job 1 gets power1 at t=0",
        label);
    ok (held_below_at (rq, "/pdu0/node0") && held_below_at (rq, "/pdu0"),
        "%s: the node and the pdu are held by job 1",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 1", label);

    subsystem_t dom = rq->db->metadata.dom_subsystem;
    vtx_t node = vertex_at (rq, "/pdu0/node0");
    vtx_t pdu = vertex_at (rq, "/pdu0");
    uint32_t node_count = g[node].idata.occupied;
    uint32_t pdu_count = g[pdu].idata.occupied;
    ok (dom == rq->matcher->dom_subsystem () && node_count == 1 && pdu_count == 1,
        "%s: power is the recorded subsystem, and the node and the pdu count one busy child",
        label);

    // A second matcher with containment as its dominant subsystem. The
    // subsystem comes from the edge of the cluster, as the type of the
    // node does in the shadow test: this test does not link the library
    // that defines containment_sub.
    const subsystem_t containment =
        g[*boost::out_edges (vertex_at (rq, "/tiny0"), g).first].subsystem;
    std::shared_ptr<dfu_match_cb_t> m2 = create_match_cb ("first");
    ok (m2 && m2->add_subsystem (containment, "contains") == 0,
        "%s: a matcher for containment is made",
        label);

    errno = 0;
    ok (rq->traverser->initialize (rq->db, m2) != 0 && errno == ENOTSUP,
        "%s: the traverser refuses the containment matcher while job 1 holds state",
        label);
    ok (rq->db->metadata.dom_subsystem == dom,
        "%s: the recorded subsystem stays power after the refusal",
        label);
    ok (g[node].idata.occupied == node_count && g[pdu].idata.occupied == pdu_count,
        "%s: the counts of the node and the pdu do not change",
        label);
    ok (!rq->traverser->is_initialized () && !rq->traverser->err_message ().empty (),
        "%s: the traverser is not initialized and gives an error message",
        label);

    ok (rq->traverser->initialize (rq->db, rq->matcher) == 0,
        "%s: the traverser accepts the power matcher again",
        label);
    check_held_below (rq, "%s: the held state agrees after the refused change", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
    ok (!held_below_at (rq, "/pdu0/node0") && !held_below_at (rq, "/pdu0")
            && !held_below_at (rq, "/tiny0/node0") && !held_below_at (rq, "/tiny0"),
        "%s: no vertex is held in either subsystem after the cancel",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    ok (rq->traverser->initialize (rq->db, m2) == 0
            && rq->db->metadata.dom_subsystem == containment,
        "%s: with no job state, the traverser accepts the containment matcher",
        label);
    ok (rq->traverser->initialize (rq->db, rq->matcher) == 0
            && rq->db->metadata.dom_subsystem == dom,
        "%s: with no job state, the traverser accepts the power matcher again",
        label);
    check_held_below (rq, "%s: the held state agrees after the two changes", label);
    delete rq;
}

// The rv1exec reader installs the vertices of an R one by one. A core
// that another job holds stops it, and undo_vertices () takes back the
// entries that it already wrote. No span of the failed job must stay in
// an x_checker.
static void test_reader_rollback_keeps_spans ()
{
    const char *label = "rollback";
    // An R for job 2 that names both cores of node1, one of which job 1
    // holds. The reader reaches the held core and fails.
    const char *R_bad =
        R"({"version":1,"execution":{"R_lite":[{"rank":"1","children":{"core":"0-1"}}],"starttime":0,"expiration":10,"nodelist":["node1"]}})";
    // The same shape on node0, which no job holds.
    const char *R_good =
        R"({"version":1,"execution":{"R_lite":[{"rank":"0","children":{"core":"0-1"}}],"starttime":0,"expiration":10,"nodelist":["node0"]}})";
    resource_query_t *rq = make_rq (two_node_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    std::string R;
    std::string R_out;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    // The policy first takes the highest id first, thus core1 of node1.
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/node1/core1", 1) == 1,
        "%s: job 1 holds core1 of node1",
        label);
    ok (held_below_at (rq, "/tiny0/node1") && held_below_at (rq, "/tiny0")
            && !held_below_at (rq, "/tiny0/node0"),
        "%s: node1 and the cluster are held by job 1, node0 is not held",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 1", label);

    at = 0;
    rc = reapi_cli_t::update_allocate (h, 2, R_bad, at, ov, R_out);
    ok (rc != 0, "%s: an R for job 2 over the held core of node1 fails", label);
    ok (find_is_empty (h, "jobid-alloc=2"), "%s: no vertex holds an entry of job 2", label);
    ok (find_is_empty (h, "jobid-tag=2"), "%s: no vertex keeps a tag of job 2", label);
    ok (alloc_span_count (rq, "/tiny0/node0/core0", 2) == -2
            && alloc_span_count (rq, "/tiny0/node0/core1", 2) == -2
            && alloc_span_count (rq, "/tiny0/node1/core0", 2) == -2
            && alloc_span_count (rq, "/tiny0/node1/core1", 2) == -2,
        "%s: no core holds an entry of job 2",
        label);
    ok (held_below_at (rq, "/tiny0/node1") && held_below_at (rq, "/tiny0")
            && !held_below_at (rq, "/tiny0/node0"),
        "%s: the failed call leaves the held state as it was",
        label);
    check_held_below (rq, "%s: the held state agrees after the failed call", label);

    at = 0;
    ok (reapi_cli_t::update_allocate (h, 2, R_good, at, ov, R_out) == 0,
        "%s: an R for job 2 on the free node0 succeeds",
        label);
    ok (alloc_span_count (rq, "/tiny0/node0/core0", 2) != -2
            && alloc_span_count (rq, "/tiny0/node0/core1", 2) != -2
            && held_below_at (rq, "/tiny0/node0"),
        "%s: job 2 holds the two cores of node0, thus node0 is held",
        label);
    ok (held_below_at (rq, "/tiny0"), "%s: the cluster is held", label);
    check_held_below (rq, "%s: the held state agrees after the match of job 2", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R_out);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node request at t=20 is refused while both nodes are held",
        label);
    check_held_below (rq, "%s: the held state agrees after the refused request", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0 && reapi_cli_t::cancel (h, 2, false) == 0,
        "%s: the full cancel of job 1 and job 2 succeeds",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancels", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R_out);
    ok (rc == 0 && R_ranks_are (R_out, {1}),
        "%s: an exclusive node request at t=20 succeeds after the cancels",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    delete rq;
}

// The jgf reader also installs the vertices of an R one by one. The R
// of job 2 names both cores of the node, and job 1 holds core1. The
// reader records core0 for job 2 through set_allocation (), then
// planner_add_span () refuses core1, and undo_vertices () erases the
// entry on core0 through erase_allocation (). Thus the count of the node
// goes back to 1, the busy core1 of job 1. The reader writes no tag: the
// walk that writes the tags runs only after the reader succeeds.
static void test_jgf_rollback_keeps_counts ()
{
    const char *label = "jgf rollback";
    resource_query_t *rq = make_rq (node_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    const resource_graph_t &g = rq->db->resource_graph;
    std::string R;
    std::string R_out;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    // The policy first takes the highest id first, thus core1.
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1,
        "%s: job 1 holds core1",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 1", label);

    at = 0;
    rc = reapi_cli_t::update_allocate (h, 2, node_both_cores_R, at, ov, R_out);
    ok (rc != 0, "%s: an R for job 2 over the held core1 fails", label);
    ok (find_is_empty (h, "jobid-alloc=2"), "%s: no vertex holds an entry of job 2", label);
    ok (find_is_empty (h, "jobid-tag=2"), "%s: no vertex keeps a tag of job 2", label);
    ok (alloc_span_count (rq, "/tiny0/node0/core0", 2) == -2
            && alloc_span_count (rq, "/tiny0/node0/core1", 2) == -2,
        "%s: no core holds an entry of job 2",
        label);
    ok (planner_avail_resources_during (g[vertex_at (rq, "/tiny0/node0/core0")].schedule.plans,
                                        0,
                                        10)
            == 1,
        "%s: the plan of core0 keeps no span of job 2",
        label);
    ok (!rq->db->metadata.by_jobid.contains (2), "%s: the index has no record of job 2", label);
    ok (held_below_at (rq, "/tiny0/node0") && held_below_at (rq, "/tiny0")
            && !held_below_at (rq, "/tiny0/node0/core0"),
        "%s: the node and the cluster stay held by job 1, and core0 is not held",
        label);
    ok (g[vertex_at (rq, "/tiny0/node0")].idata.occupied == 1,
        "%s: the node counts one busy child, the core1 of job 1",
        label);
    check_held_below (rq, "%s: the held state agrees after the failed call", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R_out);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node request at t=20 is refused while job 1 holds core1",
        label);
    check_held_below (rq, "%s: the held state agrees after the refused request", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R_out);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 3) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 3) == 1,
        "%s: an exclusive node request at t=20 gets both cores after the cancel",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    delete rq;
}

// Two jobs hold one core each of the same node. The node must stay
// refused until both jobs are gone, thus each cancel must remove the
// span of its own job only.
static void test_two_tenants ()
{
    const char *label = "two tenants";
    resource_query_t *rq = make_rq (node_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    at = 0;
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1,
        "%s: job 1 gets core1",
        label);
    at = 0;
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 2, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/node0/core0", 2) == 1,
        "%s: job 2 gets core0",
        label);
    ok (held_below_at (rq, "/tiny0/node0"), "%s: the node is held", label);
    check_held_below (rq, "%s: the held state agrees after the two matches", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node request at t=20 is refused while both jobs run",
        label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0 && held_below_at (rq, "/tiny0/node0")
            && alloc_span_count (rq, "/tiny0/node0/core0", 2) == 1,
        "%s: after the cancel of job 1 the node stays held by job 2",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node request at t=20 is still refused while job 2 runs",
        label);
    check_held_below (rq, "%s: the held state agrees after the second refused request", label);

    ok (reapi_cli_t::cancel (h, 2, false) == 0 && !held_below_at (rq, "/tiny0/node0"),
        "%s: after the cancel of job 2 the node is not held",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 2", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 3) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 3) == 1,
        "%s: an exclusive node request at t=20 gets both cores after the cancels",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    delete rq;
}

// The copy constructor of resource_query_t deep-copies the graph. The
// copy must carry the spans of the x_checker, and a change on one graph
// must not reach the other.
static void test_clone_keeps_spans ()
{
    const char *label = "clone";
    resource_query_t *rq = make_rq (node_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1,
        "%s: job 1 holds core1",
        label);

    resource_query_t copy (*rq);
    ok (held_below_at (&copy, "/tiny0/node0")
            && alloc_span_count (&copy, "/tiny0/node0/core1", 1) == 1,
        "%s: the node of the copy is held by job 1",
        label);
    check_held_below (&copy, "%s: the held state of the copy agrees", label);

    ok (reapi_cli_t::cancel (&copy, 1, false) == 0, "%s: the cancel on the copy succeeds", label);
    ok (!held_below_at (&copy, "/tiny0/node0"),
        "%s: the node of the copy is not held after the cancel",
        label);
    ok (held_below_at (rq, "/tiny0/node0") && alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1,
        "%s: the cancel on the copy leaves the original as it was",
        label);
    check_held_below (&copy, "%s: the held state of the copy agrees after the cancel", label);
    check_held_below (rq, "%s: the held state of the original agrees after the cancel", label);

    errno = 0;
    at = 20;
    rc = run_at (&copy, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc == 0 && R_ranks_are (R, {0}),
        "%s: an exclusive node request at t=20 succeeds on the copy",
        label);
    check_held_below (&copy, "%s: the held state of the copy agrees after the match", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node request at t=20 is refused on the original",
        label);
    check_held_below (rq, "%s: the held state of the original agrees after the request", label);
    delete rq;
}

// The filter cluster:core gives a node no pruning filter, thus no
// aggregate span of a job lands on the node. A job that holds one core of
// the node must still block an exclusive request for the node. The count
// of busy children does not depend on the pruning filter, thus the node
// is refused as with a covering filter.
static void test_no_filter_on_node (bool nodex)
{
    const char *label = nodex ? "no filter nodex" : "no filter";
    const char *params = nodex ? params_nodex_cluster_core : params_cluster_core;
    const char *excl_jobspec = nodex ? slot_core_jobspec : excl_node_jobspec;
    const char *what = nodex ? "a core request" : "an exclusive node request";
    resource_query_t *rq = nullptr;
    void *h = nullptr;
    std::string R;
    std::string R_out;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    if (nodex) {
        // A nodex instance cannot create a job that holds one core only,
        // thus the job comes from an instance with the policy first.
        rq = make_rq (node_jgf, params_cluster_core);
        h = static_cast<void *> (rq);
        if (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov)
            != 0)
            BAIL_OUT ("the core match for the no filter reload failed");
        delete rq;
        rq = make_rq (node_jgf, params);
        h = static_cast<void *> (rq);
        at = 0;
        ok (reapi_cli_t::update_allocate (h, 1, R, at, ov, R_out) == 0,
            "%s: job 1 is reloaded with one core of the node",
            label);
    } else {
        rq = make_rq (node_jgf, params);
        h = static_cast<void *> (rq);
        ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov)
                == 0,
            "%s: job 1 gets one core at t=0",
            label);
    }
    // The policy first takes the highest id first, thus core1.
    ok (alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1
            && alloc_span_count (rq, "/tiny0/node0/core0", 1) == -2
            && alloc_span_count (rq, "/tiny0/node0", 1) == -2,
        "%s: job 1 holds core1 and the node holds no entry",
        label);
    boost::optional<planner_multi_t *&> sp =
        rq->db->resource_graph[vertex_at (rq, "/tiny0/node0")].idata.subplans.try_at (
            rq->matcher->dom_subsystem ());
    ok (!(sp && *sp), "%s: the node has no pruning filter", label);
    // The node has no aggregate span of job 1, but its count of busy
    // children shows that job 1 holds a core below it.
    ok (rq->db->resource_graph[vertex_at (rq, "/tiny0/node0")].idata.job2span.empty ()
            && held_below_at (rq, "/tiny0/node0"),
        "%s: the node has no aggregate span and is held through its busy core",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 1", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_jobspec, MATCH_ALLOCATE, 2, at, R_out);
    ok (rc < 0 && errno == EBUSY, "%s: %s at t=20 is refused", label, what);
    ok (alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 2) == -2
            && alloc_span_count (rq, "/tiny0/node0/core0", 2) == -2
            && alloc_span_count (rq, "/tiny0/node0", 2) == -2,
        "%s: the refused request changes no entry",
        label);
    ok (find_is_empty (h, "jobid-tag=2"), "%s: no vertex keeps a tag of job 2", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_jobspec, MATCH_WITHOUT_ALLOCATING, 2, at, R_out);
    ok (rc < 0 && errno == EBUSY, "%s: %s without allocation at t=20 is refused", label, what);
    ok (find_is_empty (h, "jobid-tag=2"), "%s: the probe leaves no tag of job 2", label);
    check_held_below (rq, "%s: the held state agrees after the refused requests", label);

    if (!nodex) {
        // A shared request does not check the node for exclusivity, thus
        // the free core still serves it.
        errno = 0;
        at = 20;
        rc = run_at (rq, core_jobspec, MATCH_ALLOCATE, 3, at, R_out);
        ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 3) == 1,
            "%s: a core request at t=20 gets the free core0",
            label);
        check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
        ok (reapi_cli_t::cancel (rq, 3, true) == 0, "%s: the core job is removed", label);
        check_held_below (rq, "%s: the held state agrees after the cancel of job 3", label);
    }

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_jobspec, MATCH_ALLOCATE, nodex ? 3 : 4, at, R_out);
    if (nodex)
        ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 3) == 1
                && alloc_span_count (rq, "/tiny0/node0/core1", 3) == 1
                && alloc_span_count (rq, "/tiny0/node0", 3) == 1,
            "%s: a core request at t=20 takes the whole node after the cancel",
            label);
    else
        ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 4) == 1
                && alloc_span_count (rq, "/tiny0/node0/core1", 4) == 1,
            "%s: an exclusive node request at t=20 gets both cores after the cancel",
            label);
    check_held_below (rq, "%s: the held state agrees after the last match", label);
    delete rq;
}

// A job holds both cores of a node, and core1 has no broker rank. A
// partial release of rank 0 names node0 and core0 only, thus core1 keeps
// the entry of the job. The node holds the busy core1, thus an exclusive
// node request must be refused until the full cancel of the job.
static void test_rankless_core_partial_release ()
{
    const char *label = "rankless core";
    resource_query_t *rq = make_rq (rankless_node_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    bool full_removal = true;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, two_core_jobspec, 1, reserved, R, at, ov)
            == 0,
        "%s: job 1 gets both cores of node0 at t=0",
        label);
    ok (alloc_span_count (rq, "/tiny0/node0/core0", 1) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1,
        "%s: core0 and core1 hold an entry of job 1",
        label);
    // The request is not exclusive, thus the node holds a tag of job 1
    // but no allocation entry. The node is held through its cores.
    ok (alloc_span_count (rq, "/tiny0/node0", 1) == -2
            && rq->db->resource_graph[vertex_at (rq, "/tiny0/node0")].idata.tags.contains (1),
        "%s: the node holds a tag of job 1 and no allocation entry",
        label);
    ok (held_below_at (rq, "/tiny0/node0") && held_below_at (rq, "/tiny0"),
        "%s: the node and the cluster are held by job 1",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 1", label);

    full_removal = true;
    ok (reapi_cli_t::cancel (h, 1, rank0_R, false, full_removal) == 0 && !full_removal,
        "%s: the release of rank 0 is not a full removal",
        label);
    ok (alloc_span_count (rq, "/tiny0/node0/core0", 1) == -2
            && alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1,
        "%s: core0 holds no entry of job 1, and core1 keeps its entry",
        label);
    ok (held_below_at (rq, "/tiny0/node0") && held_below_at (rq, "/tiny0"),
        "%s: the node and the cluster stay held by job 1 through core1",
        label);
    check_held_below (rq, "%s: the held state agrees after the release of rank 0", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node request at t=20 is refused while job 1 holds core1",
        label);
    ok (alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 2) == -2,
        "%s: core1 keeps exactly the entry of job 1",
        label);
    check_held_below (rq, "%s: the held state agrees after the refused request", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_WITHOUT_ALLOCATING, 2, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node request without allocation at t=20 is refused",
        label);
    ok (find_is_empty (h, "jobid-tag=2"), "%s: no vertex keeps a tag of job 2", label);
    check_held_below (rq, "%s: the held state agrees after the probe", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
    ok (!held_below_at (rq, "/tiny0/node0") && !held_below_at (rq, "/tiny0"),
        "%s: after the cancel of job 1 the node and the cluster are not held",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

    errno = 0;
    at = 20;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE, 3, at, R);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0/core0", 3) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 3) == 1,
        "%s: an exclusive node request at t=20 gets both cores after the cancel",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
    delete rq;
}

// A job holds core0 of node0 (rank 0) and gpu0 of node1 (rank 1), and the
// jgf reader records it. A partial release of rank 0 leaves gpu0 held.
// Whether the aggregate span of the job on the rack drains depends on the
// pruning filters, but the count of busy children does not, thus each
// filter must refuse an exclusive rack request while gpu0 is held.
static void test_mixed_release_each_filter ()
{
    const char *params_low_rv1_prefix =
        "{\"load_format\": \"jgf\", \"matcher_policy\": \"low\", "
        "\"match_format\": \"rv1\", \"matcher_name\": \"CA\", \"prune_filters\": \"";
    const char *filters[] = {"ALL:core,ALL:gpu,ALL:node,cluster:rack",
                             "ALL:core,ALL:node",
                             "ALL:core",
                             "rack:core,cluster:core"};

    for (const char *filter : filters) {
        std::string params = std::string (params_low_rv1_prefix) + filter + "\"}";
        std::string lbl = std::string ("mixed release ") + filter;
        const char *label = lbl.c_str ();
        resource_query_t *rq = make_rq (rack_gpu_jgf, params.c_str ());
        void *h = static_cast<void *> (rq);
        std::string R;
        std::string R_out;
        bool full_removal = true;
        int64_t at = 0;
        double ov = 0.0;
        int rc = 0;

        at = 0;
        ok (reapi_cli_t::update_allocate (h, 1, rack_gpu_mixed_R, at, ov, R_out) == 0,
            "%s: job 1 is recorded with core0 of node0 and gpu0 of node1",
            label);
        ok (alloc_span_count (rq, "/tiny0/rack0/node0/core0", 1) == 1
                && alloc_span_count (rq, "/tiny0/rack0/node1/gpu0", 1) == 1,
            "%s: core0 of node0 and gpu0 each hold an entry of job 1",
            label);
        check_held_below (rq, "%s: the held state agrees after the record of job 1", label);

        full_removal = true;
        ok (reapi_cli_t::cancel (h, 1, rank0_R, false, full_removal) == 0 && !full_removal,
            "%s: the release of rank 0 is not a full removal",
            label);
        ok (alloc_span_count (rq, "/tiny0/rack0/node0/core0", 1) == -2
                && alloc_span_count (rq, "/tiny0/rack0/node1/gpu0", 1) == 1,
            "%s: core0 of node0 holds no entry of job 1, and gpu0 keeps its entry",
            label);
        ok (held_below_at (rq, "/tiny0/rack0") && !held_below_at (rq, "/tiny0/rack0/node0"),
            "%s: rack0 stays held through gpu0, and node0 is not held",
            label);
        check_held_below (rq, "%s: the held state agrees after the release of rank 0", label);

        errno = 0;
        at = 20;
        rc = run_at (rq, excl_rack_jobspec, MATCH_WITHOUT_ALLOCATING, 2, at, R);
        ok (rc < 0 && errno == EBUSY,
            "%s: an exclusive rack request without allocation at t=20 is refused",
            label);
        errno = 0;
        at = 20;
        rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 2, at, R);
        ok (rc < 0 && errno == EBUSY,
            "%s: an exclusive rack request at t=20 is refused while job 1 holds gpu0",
            label);
        ok (alloc_span_count (rq, "/tiny0/rack0/node1/gpu0", 1) == 1
                && alloc_span_count (rq, "/tiny0/rack0/node1/gpu0", 2) == -2,
            "%s: gpu0 keeps exactly the entry of job 1",
            label);
        ok (find_is_empty (h, "jobid-tag=2"), "%s: no vertex keeps a tag of job 2", label);
        check_held_below (rq, "%s: the held state agrees after the refused requests", label);

        ok (reapi_cli_t::cancel (h, 1, false) == 0, "%s: the full cancel of job 1 succeeds", label);
        ok (!held_below_at (rq, "/tiny0/rack0") && !held_below_at (rq, "/tiny0"),
            "%s: after the cancel of job 1 rack0 and the cluster are not held",
            label);
        check_held_below (rq, "%s: the held state agrees after the cancel of job 1", label);

        errno = 0;
        at = 20;
        rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 3, at, R);
        ok (rc == 0 && alloc_span_count (rq, "/tiny0/rack0", 3) == 1
                && alloc_span_count (rq, "/tiny0/rack0/node1/gpu0", 3) == 1,
            "%s: an exclusive rack request at t=20 gets the rack after the cancel",
            label);
        check_held_below (rq, "%s: the held state agrees after the match of job 3", label);
        delete rq;

        // The control: a job that holds gpu0 only, with no release.
        rq = make_rq (rack_gpu_jgf, params.c_str ());
        h = static_cast<void *> (rq);
        at = 0;
        ok (reapi_cli_t::update_allocate (h, 1, rack_gpu_only_R, at, ov, R_out) == 0
                && alloc_span_count (rq, "/tiny0/rack0/node1/gpu0", 1) == 1,
            "%s: control: job 1 is recorded with gpu0 only",
            label);
        ok (held_below_at (rq, "/tiny0/rack0"), "%s: control: rack0 is held by job 1", label);
        check_held_below (rq, "%s: control: the held state agrees after the record", label);

        errno = 0;
        at = 20;
        rc = run_at (rq, excl_rack_jobspec, MATCH_WITHOUT_ALLOCATING, 2, at, R);
        ok (rc < 0 && errno == EBUSY,
            "%s: control: an exclusive rack request without allocation at t=20 is refused",
            label);
        errno = 0;
        at = 20;
        rc = run_at (rq, excl_rack_jobspec, MATCH_ALLOCATE, 2, at, R);
        ok (rc < 0 && errno == EBUSY,
            "%s: control: an exclusive rack request at t=20 is refused",
            label);
        ok (alloc_span_count (rq, "/tiny0/rack0/node1/gpu0", 1) == 1
                && alloc_span_count (rq, "/tiny0/rack0/node1/gpu0", 2) == -2,
            "%s: control: gpu0 keeps exactly the entry of job 1",
            label);
        check_held_below (rq, "%s: control: the held state agrees after the refusals", label);
        delete rq;
    }
}

// A reservation holds no vertex, but its window is in the x_checker of
// each vertex that it tags. When the node is an exclusive type, by_shadow
// () examines the node for every request, thus a request that names no
// node is refused within the window of the reservation, also the probe.
// After the window, the request gets the node.
static void test_shadow_reservation_window ()
{
    const char *label = "shadow window";
    resource_query_t *rq = make_rq (node_jgf, params_nosched);
    void *h = static_cast<void *> (rq);
    std::string R;
    bool reserved = false;
    int64_t at = 0;
    double ov = 0.0;
    int rc = 0;

    at = 0;
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 1, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/node0/core1", 1) == 1,
        "%s: job 1 gets core1",
        label);
    at = 0;
    ok (reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, core_jobspec, 2, reserved, R, at, ov) == 0
            && alloc_span_count (rq, "/tiny0/node0/core0", 2) == 1,
        "%s: job 2 gets core0",
        label);
    errno = 0;
    at = 0;
    rc = run_at (rq, core_jobspec, MATCH_ALLOCATE_ORELSE_RESERVE, 3, at, R);
    ok (rc == 0 && at == 10, "%s: job 3 reserves one core for t=10", label);
    check_held_below (rq, "%s: the held state agrees after the reservation", label);

    ok (reapi_cli_t::cancel (h, 1, false) == 0 && reapi_cli_t::cancel (h, 2, false) == 0,
        "%s: the full cancel of job 1 and job 2 succeeds",
        label);
    ok (!held_below_at (rq, "/tiny0/node0") && !held_below_at (rq, "/tiny0"),
        "%s: the reservation of job 3 does not hold the node or the cluster",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancels", label);

    // Make the node an exclusive type, as the nodex policies do. The
    // type comes from the vertex: this test does not link the library
    // that defines node_rt.
    std::set<resource_type_t> x{rq->db->resource_graph[vertex_at (rq, "/tiny0/node0")].type};
    ok (rq->matcher->reset_exclusive_resource_types (x) == 0,
        "%s: the node is an exclusive type",
        label);

    errno = 0;
    at = 5;
    rc = run_at (rq, excl_node_jobspec, MATCH_WITHOUT_ALLOCATING, 4, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: an exclusive node probe at t=5 is refused in the window of the reservation",
        label);
    check_held_below (rq, "%s: the held state agrees after the exclusive node probe", label);

    // A probe of a future match and a reservation are not immediate
    // requests. They get the first time at which the whole node is free
    // for the 10 s of the request: t=20, the end of the window of job 3,
    // [10, 20). The probe writes nothing, and the reservation does not
    // make a vertex busy.
    errno = 0;
    at = 5;
    rc = run_at (rq, excl_node_jobspec, MATCH_WITHOUT_ALLOCATING_FUTURE, 5, at, R);
    ok (rc == 0 && at == 20,
        "%s: a future probe of an exclusive node at t=5 finds t=20, after the window",
        label);
    ok (find_is_empty (h, "jobid-tag=5") && !has_reservation (rq, "/tiny0/node0", 5),
        "%s: the future probe leaves no tag and no reservation of job 5",
        label);
    check_held_below (rq, "%s: the held state agrees after the future probe", label);

    errno = 0;
    at = 5;
    rc = run_at (rq, excl_node_jobspec, MATCH_ALLOCATE_ORELSE_RESERVE, 5, at, R);
    ok (rc == 0 && at == 20,
        "%s: an exclusive node request at t=5 is reserved for t=20, after the window",
        label);
    ok (has_reservation (rq, "/tiny0/node0", 5) && has_reservation (rq, "/tiny0/node0/core0", 5)
            && has_reservation (rq, "/tiny0/node0/core1", 5),
        "%s: the node and both cores hold a reservation of job 5",
        label);
    ok (alloc_span_count (rq, "/tiny0/node0", 5) == -2
            && alloc_span_count (rq, "/tiny0/node0/core0", 5) == -2
            && alloc_span_count (rq, "/tiny0/node0/core1", 5) == -2,
        "%s: the reservation leaves no allocation entry of job 5",
        label);
    ok (!held_below_at (rq, "/tiny0/node0") && !held_below_at (rq, "/tiny0"),
        "%s: the reservation of job 5 does not hold the node or the cluster",
        label);
    check_held_below (rq, "%s: the held state agrees after the reservation of job 5", label);

    ok (reapi_cli_t::cancel (h, 5, false) == 0, "%s: the reservation of job 5 is removed", label);
    ok (!has_reservation (rq, "/tiny0/node0", 5) && !has_reservation (rq, "/tiny0/node0/core0", 5)
            && !has_reservation (rq, "/tiny0/node0/core1", 5),
        "%s: the cancel removes each reservation entry of job 5",
        label);
    check_held_below (rq, "%s: the held state agrees after the cancel of job 5", label);

    errno = 0;
    at = 5;
    rc = run_at (rq, slot_core_jobspec, MATCH_WITHOUT_ALLOCATING, 4, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: a core probe at t=5 is refused in the window of the reservation",
        label);
    check_held_below (rq, "%s: the held state agrees after the core probe", label);

    errno = 0;
    at = 5;
    rc = run_at (rq, slot_core_jobspec, MATCH_ALLOCATE, 4, at, R);
    ok (rc < 0 && errno == EBUSY,
        "%s: a core request at t=5 is refused in the window of the reservation",
        label);
    ok (alloc_span_count (rq, "/tiny0/node0", 4) == -2
            && alloc_span_count (rq, "/tiny0/node0/core0", 4) == -2
            && alloc_span_count (rq, "/tiny0/node0/core1", 4) == -2,
        "%s: the refused core request leaves no entry of job 4",
        label);
    ok (find_is_empty (h, "jobid-tag=4"), "%s: no vertex keeps a tag of job 4", label);
    check_held_below (rq, "%s: the held state agrees after the refused core request", label);

    errno = 0;
    at = 25;
    rc = run_at (rq, slot_core_jobspec, MATCH_ALLOCATE, 4, at, R);
    ok (rc == 0 && alloc_span_count (rq, "/tiny0/node0", 4) == 1
            && alloc_span_count (rq, "/tiny0/node0/core0", 4) == 1
            && alloc_span_count (rq, "/tiny0/node0/core1", 4) == 1,
        "%s: a core request at t=25 takes the whole node after the window",
        label);
    check_held_below (rq, "%s: the held state agrees after the match of job 4", label);
    delete rq;
}

int main (int argc, char *argv[])
{
    plan (NO_PLAN);
    test_shared_node_overrun ();
    test_alternative_node ();
    test_excl_rack_over_held_node ();
    test_excl_rack_alternative ();
    test_reload_shared_node (false);
    test_reload_shared_node (true);
    test_reload_nodex_slot_core (false);
    test_reload_nodex_slot_core (true);
    test_partial_release_shared_then_overrun ();
    test_partial_release_excl_then_overrun ();
    test_reload_partial_then_overrun ();
    test_shrink_frees_ancestors ();
    test_rank_shrink_rankless_descendant (params_prune_high, "high");
    test_rank_shrink_rankless_descendant (params_prune, "first");
    test_regrow_reconnects_held_core (params_prune_high, "high");
    test_regrow_reconnects_held_core (params_prune, "first");
    test_two_rank_shrink_other_holder ();
    test_partial_release_frees_rack (params_prune, "ALL:core,ALL:node,cluster:rack");
    test_partial_release_frees_rack (params_prune_cluster_core, "cluster:core");
    test_expired_reservation_frees_node (params_nosched, "default filters");
    test_expired_reservation_frees_node (params_cluster_core, "cluster:core");
    test_power_dominant_overrun ();
    test_dom_subsystem_change_refused ();
    test_reader_rollback_keeps_spans ();
    test_jgf_rollback_keeps_counts ();
    test_two_tenants ();
    test_clone_keeps_spans ();
    test_no_filter_on_node (false);
    test_no_filter_on_node (true);
    test_rankless_core_partial_release ();
    test_mixed_release_each_filter ();
    test_shadow_reservation_window ();

    done_testing ();
    return 0;
}
