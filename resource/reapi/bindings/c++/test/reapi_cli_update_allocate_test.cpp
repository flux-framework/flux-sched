/*****************************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

extern "C" {
#if HAVE_CONFIG_H
#include <config.h>
#endif
}

#include <cerrno>
#include <jansson.h>
#include "resource/reapi/bindings/c++/reapi_cli.hpp"
#include "resource/policies/base/match_op.h"
#include "src/common/libtap/tap.h"

using namespace Flux::resource_model;
using namespace Flux::resource_model::detail;

static int test_update_allocate_basic ()
{
    std::string jgf = R"({
        "graph": {
            "nodes": [
                {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "size": 1, "paths": {"containment": "/tiny0"}}},
                {"id": "1", "metadata": {"type": "node", "basename": "node", "name": "node0", "size": 1, "rank": 0, "paths": {"containment": "/tiny0/node0"}}},
                {"id": "2", "metadata": {"type": "core", "basename": "core", "name": "core0", "size": 1, "id": 0, "rank": 0, "paths": {"containment": "/tiny0/node0/core0"}}}
            ],
            "edges": [{"source": "0", "target": "1"}, {"source": "1", "target": "2"}]
        }
    })";

    std::string params =
        "{\"load_format\": \"jgf\", \"matcher_policy\": \"high\", "
        "\"match_format\": \"rv1\", \"matcher_name\": \"CA\"}";

    resource_query_t *rq = nullptr;
    try {
        rq = new resource_query_t (jgf, params);
    } catch (...) {
        ok (1, "# SKIP: couldn't create resource_query_t");
        return 0;
    }

    void *h = static_cast<void *> (rq);
    uint64_t jobid = 1;
    bool reserved = false;
    std::string R;
    int64_t at = 0;
    double ov = 0.0;

    std::string jobspec = R"({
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
        "attributes": {"system": {"duration": 60.0}}
    })";

    // Allocate a job to get an R string
    errno = 0;
    int rc = reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, jobspec, jobid, reserved, R, at, ov);
    if (rc != 0)
        BAIL_OUT ("match_allocate failed for jobid 1");

    ok (rc == 0, "match_allocate succeeded for jobid 1");

    // Cancel the job to free resources
    rc = reapi_cli_t::cancel (h, jobid, false);
    ok (rc == 0, "cancel succeeded for jobid 1");

    // Test update_allocate with a different jobid
    uint64_t jobid2 = 2;
    std::string R_out;
    int64_t at_out = 0;
    double ov_out = 0.0;

    errno = 0;
    rc = reapi_cli_t::update_allocate (h, jobid2, R, at_out, ov_out, R_out);
    ok (rc == 0, "update_allocate succeeded for jobid 2");
    ok (!R_out.empty (), "update_allocate returned non-empty R_out");

    delete rq;
    return 0;
}

static int test_update_allocate_duplicate_jobid ()
{
    std::string jgf = R"({
        "graph": {
            "nodes": [
                {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "size": 1, "paths": {"containment": "/tiny0"}}},
                {"id": "1", "metadata": {"type": "node", "basename": "node", "name": "node0", "size": 1, "rank": 0, "paths": {"containment": "/tiny0/node0"}}},
                {"id": "2", "metadata": {"type": "core", "basename": "core", "name": "core0", "size": 1, "id": 0, "rank": 0, "paths": {"containment": "/tiny0/node0/core0"}}}
            ],
            "edges": [{"source": "0", "target": "1"}, {"source": "1", "target": "2"}]
        }
    })";

    std::string params =
        "{\"load_format\": \"jgf\", \"matcher_policy\": \"high\", "
        "\"match_format\": \"rv1\", \"matcher_name\": \"CA\"}";

    resource_query_t *rq = nullptr;
    try {
        rq = new resource_query_t (jgf, params);
    } catch (...) {
        ok (1, "# SKIP: couldn't create resource_query_t");
        return 0;
    }

    void *h = static_cast<void *> (rq);
    uint64_t jobid = 1;
    bool reserved = false;
    std::string R;
    int64_t at = 0;
    double ov = 0.0;

    std::string jobspec = R"({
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
        "attributes": {"system": {"duration": 60.0}}
    })";

    // Allocate a job
    errno = 0;
    int rc = reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, jobspec, jobid, reserved, R, at, ov);
    if (rc != 0)
        BAIL_OUT ("match_allocate failed for jobid 1");

    // Try update_allocate with the same jobid - should fail with EEXIST
    std::string R_out;
    int64_t at_out = 0;
    double ov_out = 0.0;

    errno = 0;
    rc = reapi_cli_t::update_allocate (h, jobid, R, at_out, ov_out, R_out);
    ok (rc == -1 && errno == EEXIST,
        "update_allocate returns -1 with errno=EEXIST for duplicate jobid");

    delete rq;
    return 0;
}

static int test_update_allocate_no_expiration ()
{
    std::string jgf = R"({
        "graph": {
            "nodes": [
                {"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "size": 1, "paths": {"containment": "/tiny0"}}},
                {"id": "1", "metadata": {"type": "node", "basename": "node", "name": "node0", "size": 1, "rank": 0, "paths": {"containment": "/tiny0/node0"}}},
                {"id": "2", "metadata": {"type": "core", "basename": "core", "name": "core0", "size": 1, "id": 0, "rank": 0, "paths": {"containment": "/tiny0/node0/core0"}}}
            ],
            "edges": [{"source": "0", "target": "1"}, {"source": "1", "target": "2"}]
        }
    })";

    std::string params =
        "{\"load_format\": \"jgf\", \"matcher_policy\": \"high\", "
        "\"match_format\": \"rv1\", \"matcher_name\": \"CA\"}";

    resource_query_t *rq = nullptr;
    try {
        rq = new resource_query_t (jgf, params);
    } catch (...) {
        ok (1, "# SKIP: couldn't create resource_query_t");
        return 0;
    }

    void *h = static_cast<void *> (rq);
    uint64_t jobid = 1;
    bool reserved = false;
    std::string R;
    int64_t at = 0;
    double ov = 0.0;

    std::string jobspec = R"({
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
        "attributes": {"system": {"duration": 60.0}}
    })";

    // Allocate a job to get an R string, then free the resources
    errno = 0;
    int rc = reapi_cli_t::match_allocate (h, MATCH_ALLOCATE, jobspec, jobid, reserved, R, at, ov);
    if (rc != 0)
        BAIL_OUT ("match_allocate failed for jobid 1");
    rc = reapi_cli_t::cancel (h, jobid, false);
    if (rc != 0)
        BAIL_OUT ("cancel failed for jobid 1");

    // Strip execution.expiration so update_allocate sees R with no expiration
    json_t *o = json_loads (R.c_str (), 0, nullptr);
    if (!o)
        BAIL_OUT ("failed to parse R");
    json_t *execution = json_object_get (o, "execution");
    if (!execution || json_object_del (execution, "expiration") < 0)
        BAIL_OUT ("R has no execution.expiration to remove");
    char *s = json_dumps (o, JSON_COMPACT);
    if (!s)
        BAIL_OUT ("failed to re-encode R");
    std::string R_no_exp = s;
    free (s);
    json_decref (o);

    // update_allocate should succeed, defaulting duration to the system max
    uint64_t jobid2 = 2;
    std::string R_out;
    int64_t at_out = 0;
    double ov_out = 0.0;

    errno = 0;
    rc = reapi_cli_t::update_allocate (h, jobid2, R_no_exp, at_out, ov_out, R_out);
    ok (rc == 0, "update_allocate succeeded for R with no expiration key");
    ok (!R_out.empty (), "update_allocate returned non-empty R_out");

    delete rq;
    return 0;
}

static int test_update_allocate_null_ctx ()
{
    void *h = nullptr;
    uint64_t jobid = 1;
    std::string R = "{}";
    std::string R_out;
    int64_t at = 0;
    double ov = 0.0;

    errno = 0;
    int rc = reapi_cli_t::update_allocate (h, jobid, R, at, ov, R_out);

    ok (rc == -1 && errno == EINVAL,
        "update_allocate returns -1 with errno=EINVAL for NULL context");

    return 0;
}

// Two nodes, each with cores 0-3 and gpus 0-1
static std::string slots_jgf ()
{
    std::string nodes;
    std::string edges;
    int id = 1;
    nodes +=
        R"({"id": "0", "metadata": {"type": "cluster", "basename": "tiny", "name": "tiny0", "size": 1, "paths": {"containment": "/tiny0"}}})";
    for (int n = 0; n < 2; n++) {
        int nid = id++;
        std::string np = "/tiny0/node" + std::to_string (n);
        nodes += ", {\"id\": \"" + std::to_string (nid)
                 + "\", \"metadata\": {\"type\": \"node\", \"basename\": \"node\", \"name\": \"node"
                 + std::to_string (n) + "\", \"id\": " + std::to_string (n)
                 + ", \"size\": 1, \"rank\": " + std::to_string (n)
                 + ", \"paths\": {\"containment\": \"" + np + "\"}}}";
        edges += std::string (edges.empty () ? "" : ", ") + "{\"source\": \"0\", \"target\": \""
                 + std::to_string (nid) + "\"}";
        for (int c = 0; c < 6; c++) {
            bool gpu = c >= 4;
            int lid = gpu ? c - 4 : c;
            std::string t = gpu ? "gpu" : "core";
            int cid = id++;
            nodes += ", {\"id\": \"" + std::to_string (cid) + "\", \"metadata\": {\"type\": \"" + t
                     + "\", \"basename\": \"" + t + "\", \"name\": \"" + t + std::to_string (lid)
                     + "\", \"id\": " + std::to_string (lid) + ", \"size\": 1, \"rank\": "
                     + std::to_string (n) + ", \"paths\": {\"containment\": \"" + np + "/" + t
                     + std::to_string (lid) + "\"}}}";
            edges += ", {\"source\": \"" + std::to_string (nid) + "\", \"target\": \""
                     + std::to_string (cid) + "\"}";
        }
    }
    return "{\"graph\": {\"nodes\": [" + nodes + "], \"edges\": [" + edges + "]}}";
}

static const char *xor_jobspec = R"({
    "version": 1,
    "resources": [{
        "type": "node", "count": 1,
        "with": [
            {"type": "xor_slot", "count": 2, "label": "gpu_opt",
             "with": [{"type": "core", "count": 2}, {"type": "gpu", "count": 1}]},
            {"type": "xor_slot", "count": 2, "label": "cpu_opt",
             "with": [{"type": "core", "count": 2}]}
        ]
    }],
    "tasks": [
        {"command": ["a"], "slot": "gpu_opt", "count": {"per_slot": 2}},
        {"command": ["b"], "slot": "cpu_opt", "count": {"per_slot": 1}}
    ],
    "attributes": {"system": {"duration": 60.0}}
})";

static json_t *exec_of (const std::string &R)
{
    json_t *o = json_loads (R.c_str (), 0, nullptr);
    json_t *e = o ? json_incref (json_object_get (o, "execution")) : nullptr;
    json_decref (o);
    return e;
}

static resource_query_t *slots_rq (const char *fmt)
{
    std::string params = std::string ("{\"load_format\": \"jgf\", \"matcher_policy\": \"high\", ")
                         + "\"traverser_policy\": \"flexible\", \"match_format\": \"" + fmt
                         + "\", \"matcher_name\": \"CA\"}";
    try {
        return new resource_query_t (slots_jgf (), params);
    } catch (...) {
        return nullptr;
    }
}

static int test_update_allocate_slots (const char *fmt)
{
    resource_query_t *rq = slots_rq (fmt);
    resource_query_t *rq2 = slots_rq (fmt);
    if (!rq || !rq2)
        BAIL_OUT ("%s: couldn't create resource_query_t", fmt);
    bool reserved = false;
    std::string R;
    int64_t at = 0;
    double ov = 0.0;

    int rc = reapi_cli_t::match_allocate (rq, MATCH_ALLOCATE, xor_jobspec, 1, reserved, R, at, ov);
    ok (rc == 0, "%s: match_allocate of a two-label xor jobspec works", fmt);
    json_t *e1 = exec_of (R);
    ok (e1 && json_integer_value (json_object_get (e1, "nslots")) == 2,
        "%s: match emits nslots = 2",
        fmt);

    // Replay into a fresh graph, as for a scheduler reload
    std::string R_out;
    rc = reapi_cli_t::update_allocate (rq2, 1, R, at, ov, R_out);
    ok (rc == 0, "%s: update_allocate of R with slots works", fmt);
    json_t *e2 = exec_of (R_out);
    ok (e1 && e2 && json_equal (json_object_get (e1, "R_lite"), json_object_get (e2, "R_lite"))
            && json_equal (json_object_get (e1, "nslots"), json_object_get (e2, "nslots")),
        "%s: replayed R keeps slots and nslots",
        fmt);
    json_decref (e2);

    // Malformed slots are rejected before resources are allocated
    json_t *bad = json_loads (R.c_str (), 0, nullptr);
    json_object_set_new (json_object_get (bad, "execution"), "nslots", json_integer (3));
    char *bad_s = json_dumps (bad, JSON_COMPACT);
    json_decref (bad);
    errno = 0;
    rc = reapi_cli_t::update_allocate (rq2, 2, bad_s, at, ov, R_out);
    ok (rc < 0 && errno == EINVAL, "%s: update_allocate rejects a wrong nslots", fmt);
    free (bad_s);

    // node1 still has gpus 0-1 for a new job: the bad replay took nothing
    rc = reapi_cli_t::match_allocate (rq2, MATCH_ALLOCATE, xor_jobspec, 3, reserved, R_out, at, ov);
    json_t *e3 = exec_of (R_out);
    json_t *s3 = json_object_get (json_array_get (json_object_get (e3, "R_lite"), 0), "slots");
    ok (rc == 0 && s3
            && std::string (json_string_value (json_object_get (json_array_get (s3, 0), "label")))
                   == "gpu_opt",
        "%s: resources remain usable after a rejected replay",
        fmt);
    json_decref (e3);
    json_decref (e1);
    delete rq;
    delete rq2;
    return 0;
}

int main (int argc, char *argv[])
{
    plan (NO_PLAN);

    test_update_allocate_basic ();
    test_update_allocate_duplicate_jobid ();
    test_update_allocate_no_expiration ();
    test_update_allocate_null_ctx ();
    test_update_allocate_slots ("rv1");
    test_update_allocate_slots ("rv1_nosched");

    done_testing ();
    return EXIT_SUCCESS;
}

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */
