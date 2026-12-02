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
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>

#include "qmanager/modules/qmanager_callbacks.hpp"
#include "qmanager/policies/queue_policy_easy.hpp"
#include "qmanager/policies/queue_policy_easy_impl.hpp"

using namespace Flux::queue_manager;
using namespace Flux::queue_manager::detail;

// Resources released in one queue can let a blocked job of any other
// queue run. The free callback records the release and the prepare
// callback reconsiders the blocked jobs of every queue, one time per
// reactor turn. These tests drive both callbacks directly.

// Stand-in for the resource API. The backfill policy template calls
// these static methods only, so no base class is needed.
struct fake_reapi_t {
    static inline int match_calls = 0;
    static inline flux_jobid_t last_jobid = 0;
    static inline int cancel_rc = 0;
    // True if a partial release gives back the last resources of the job.
    static inline bool full_removal_result = false;

    static void reset ()
    {
        match_calls = 0;
        last_jobid = 0;
        cancel_rc = 0;
        full_removal_result = false;
    }

    // Return without a response, like the streaming match RPC of the
    // resource module. The scheduling loop therefore stays active until
    // the test reports a match success or failure.
    static int match_allocate_multi (void *,
                                     bool,
                                     json_t *jobs,
                                     Flux::resource_model::queue_adapter_base_t *)
    {
        int64_t id = 0;
        match_calls++;
        if (json_unpack (jobs, "[{s:I}]", "jobid", &id) < 0) {
            errno = EPROTO;
            return -1;
        }
        last_jobid = static_cast<flux_jobid_t> (id);
        return 0;
    }
    static int cancel (void *, flux_jobid_t, bool)
    {
        return cancel_rc;
    }
    static int cancel (void *, flux_jobid_t, const char *, bool, bool &full_removal)
    {
        full_removal = full_removal_result;
        return cancel_rc;
    }
    static int update_allocate (void *,
                                uint64_t,
                                const std::string &,
                                int64_t &,
                                double &,
                                std::string &)
    {
        return 0;
    }
};

using easy_queue_t = queue_policy_easy_t<fake_reapi_t>;
using queue_ptr_t = std::shared_ptr<queue_policy_base_t>;

struct msg_deleter_t {
    void operator() (flux_msg_t *msg) const
    {
        flux_msg_destroy (msg);
    }
};
using msg_ptr_t = std::unique_ptr<flux_msg_t, msg_deleter_t>;

struct reactor_deleter_t {
    void operator() (flux_reactor_t *r) const
    {
        flux_reactor_destroy (r);
    }
};

struct watcher_deleter_t {
    void operator() (flux_watcher_t *w) const
    {
        flux_watcher_destroy (w);
    }
};

static void submit (queue_ptr_t &queue, flux_jobid_t id)
{
    auto job = std::make_shared<job_t> (job_state_kind_t::INIT, id, 0, 0, 0.0, "");
    // An empty object is enough: the fake resource API never reads the
    // jobspec, but the policy still parses it as JSON.
    job->jobspec = "{}";
    REQUIRE (queue->insert (job) == 0);
}

static void start_loop (queue_ptr_t &queue)
{
    // Moves the newly inserted jobs into the pending queue and sends the
    // first match request.
    REQUIRE (queue->run_sched_loop (nullptr, true) == 0);
}

static void allocate_job (queue_ptr_t &queue, flux_jobid_t id)
{
    REQUIRE (queue->handle_match_success (id, "ALLOCATED", "{}", 0, 0.0) == 0);
}

static void block_job (queue_ptr_t &queue)
{
    // EBUSY while the policy tries to reserve moves the job in progress
    // to the blocked queue. The failure carries no jobid; the queue
    // identifies the job by its own iterator.
    REQUIRE (queue->handle_match_failure (static_cast<flux_jobid_t> (-1), EBUSY) == 0);
}

// Read one pending queue from the JSON that the stats-get RPC reports, so
// the test and the operator read the same oracle. jv owns the result.
static json_t *queue_array (queue_ptr_t &queue, const char *name, json::value &jv)
{
    queue->to_json_value (jv);
    json_t *arr = json_object_get (json_object_get (jv.get (), "pending_queues"), name);
    REQUIRE (json_is_array (arr));
    return arr;
}

static size_t queue_size (queue_ptr_t &queue, const char *name)
{
    json::value jv;
    return json_array_size (queue_array (queue, name, jv));
}

static bool queue_has (queue_ptr_t &queue, const char *name, flux_jobid_t id)
{
    // The JSON reports each jobid in F58 form.
    char f58[64];
    REQUIRE (flux_job_id_encode (id, "f58plain", f58, sizeof (f58)) == 0);
    json::value jv;
    json_t *arr = queue_array (queue, name, jv);
    size_t index;
    json_t *entry;
    json_array_foreach (arr, index, entry) {
        const char *s = json_string_value (entry);
        if (s != nullptr && std::strcmp (s, f58) == 0)
            return true;
    }
    return false;
}

static size_t blocked (queue_ptr_t &queue)
{
    return queue_size (queue, "blocked");
}

static size_t pending (queue_ptr_t &queue)
{
    return queue_size (queue, "pending");
}

static bool blocked_has (queue_ptr_t &queue, flux_jobid_t id)
{
    return queue_has (queue, "blocked", id);
}

static bool pending_has (queue_ptr_t &queue, flux_jobid_t id)
{
    return queue_has (queue, "pending", id);
}

// Callback context with the reactor that owns the idle watcher. The
// prepare callback starts that watcher, so it must exist. The flux
// handle stays unset: it is used on error paths only, where flux_log
// falls back to stderr.
struct cb_fixture_t {
    qmanager_cb_ctx_t ctx;
    std::unique_ptr<flux_reactor_t, reactor_deleter_t> reactor;
    // Declared after the reactor, so it is destroyed before the reactor.
    std::unique_ptr<flux_watcher_t, watcher_deleter_t> idle;

    cb_fixture_t ()
    {
        fake_reapi_t::reset ();
        reactor.reset (flux_reactor_create (0));
        REQUIRE (reactor != nullptr);
        idle.reset (flux_idle_watcher_create (reactor.get (), nullptr, nullptr));
        REQUIRE (idle != nullptr);
        ctx.idle = idle.get ();
    }

    queue_ptr_t queue (const std::string &name)
    {
        return ctx.queues.at (name);
    }

    queue_ptr_t add_queue (const std::string &name)
    {
        queue_ptr_t queue = std::make_shared<easy_queue_t> ();
        ctx.queues[name] = queue;
        return queue;
    }

    // Add a queue that holds the given jobs in the running state.
    queue_ptr_t add_running_queue (const std::string &name, const std::vector<flux_jobid_t> &ids)
    {
        queue_ptr_t queue = add_queue (name);
        for (auto id : ids)
            submit (queue, id);
        start_loop (queue);
        for (auto id : ids)
            allocate_job (queue, id);
        // The pending queue is empty, so the loop has ended.
        REQUIRE (!queue->is_sched_loop_active ());
        // Collect the allocated jobs and clear the per-loop state, as the
        // module does after every loop.
        while (queue->alloced_pop () != nullptr) {
        }
        queue->reset_scheduled ();
        queue->set_schedulability (false);
        return queue;
    }

    // Add a queue that holds one job in the blocked state.
    queue_ptr_t add_blocked_queue (const std::string &name, flux_jobid_t id)
    {
        queue_ptr_t queue = add_queue (name);
        submit (queue, id);
        start_loop (queue);
        block_job (queue);
        REQUIRE (blocked (queue) == 1);
        REQUIRE (pending (queue) == 0);
        REQUIRE (!queue->is_sched_loop_active ());
        queue->set_schedulability (false);
        return queue;
    }

    void prep ()
    {
        qmanager_safe_cb_t::prep_watcher_cb (reactor.get (), nullptr, 0, &ctx);
    }

    // Run one prepare callback so that every test starts with the flags
    // down and with nothing left to schedule.
    void settle ()
    {
        prep ();
        REQUIRE (ctx.pls_sched_loop == false);
        REQUIRE (ctx.reconsider_after_free == false);
        // Record the match requests of the test only, not of the setup.
        fake_reapi_t::match_calls = 0;
        fake_reapi_t::last_jobid = 0;
    }

    // One job runs in "batch" and one job waits in "debug" for the
    // resources that the running job holds.
    void hold_and_block ()
    {
        add_running_queue ("batch", {1});
        add_blocked_queue ("debug", 2);
        settle ();
    }

    // Deliver a .free RPC. The R argument of the callback is unused on
    // this path: the callback reads R from the request payload.
    void free_payload (const char *payload)
    {
        msg_ptr_t msg (flux_request_encode ("sched.free", payload));
        REQUIRE (msg != nullptr);
        qmanager_safe_cb_t::jobmanager_free_cb (nullptr, msg.get (), nullptr, &ctx);
    }

    void free_resources (flux_jobid_t id, bool final)
    {
        char payload[128];
        snprintf (payload,
                  sizeof (payload),
                  "{\"id\":%ju,\"R\":{},\"final\":%s}",
                  static_cast<uintmax_t> (id),
                  final ? "true" : "false");
        free_payload (payload);
    }
};

TEST_CASE ("a final free in one queue unblocks the other queue at the next prepare callback",
           "[qmanager_callbacks]")
{
    cb_fixture_t f;
    f.hold_and_block ();
    queue_ptr_t batch = f.queue ("batch");
    queue_ptr_t debug = f.queue ("debug");

    f.free_resources (1, true);
    // The free callback records the release only. It reconsiders the
    // blocked jobs of the queue that held the resources, not of the
    // other queues.
    CHECK (f.ctx.reconsider_after_free == true);
    CHECK (blocked (debug) == 1);

    f.prep ();
    CHECK (f.ctx.reconsider_after_free == false);
    CHECK (blocked (debug) == 0);
    CHECK (pending (debug) == 1);
    CHECK (debug->is_schedulable ());
    CHECK (f.ctx.pls_sched_loop == true);
    // The queue that released the resources has no blocked job of its own.
    CHECK (blocked (batch) == 0);

    // The reconsidered job is matched before a later job. Same priority
    // and submit time: the insertion counter puts job 2 first.
    submit (debug, 3);
    start_loop (debug);
    CHECK (fake_reapi_t::match_calls == 1);
    CHECK (fake_reapi_t::last_jobid == 2);
}

TEST_CASE ("a prepare callback without a free does not reconsider blocked jobs",
           "[qmanager_callbacks]")
{
    cb_fixture_t f;
    f.hold_and_block ();
    queue_ptr_t debug = f.queue ("debug");

    // A blocked job must wait for an event. A move back to the pending
    // queue on every reactor turn would retry it on every scheduling
    // loop, which is what the blocked queue exists to prevent.
    for (int i = 0; i < 3; i++)
        f.prep ();

    CHECK (blocked (debug) == 1);
    CHECK (!debug->is_schedulable ());
    CHECK (f.ctx.pls_sched_loop == false);
}

TEST_CASE ("a free during an active scheduling loop is applied when the loop ends",
           "[qmanager_callbacks]")
{
    cb_fixture_t f;
    f.hold_and_block ();
    queue_ptr_t debug = f.queue ("debug");

    // A third job starts a new loop in "debug" and waits for a match
    // response that never comes.
    submit (debug, 3);
    start_loop (debug);
    REQUIRE (debug->is_sched_loop_active ());

    f.free_resources (1, true);
    f.prep ();
    CHECK (f.ctx.reconsider_after_free == false);
    // The move out of the blocked queue waits for the end of the loop,
    // because the loop iterates over the pending queue.
    CHECK (blocked (debug) == 1);
    CHECK (pending (debug) == 1);

    block_job (debug);
    REQUIRE (!debug->is_sched_loop_active ());
    CHECK (blocked (debug) == 0);
    CHECK (pending (debug) == 2);
    CHECK (debug->is_schedulable ());
}

TEST_CASE ("a partial free unblocks the other queue", "[qmanager_callbacks]")
{
    cb_fixture_t f;
    f.hold_and_block ();
    queue_ptr_t batch = f.queue ("batch");
    queue_ptr_t debug = f.queue ("debug");

    f.free_resources (1, false);
    CHECK (f.ctx.reconsider_after_free == true);
    // The job gave back part of its allocation and keeps running.
    CHECK (batch->lookup (1) != nullptr);

    f.prep ();
    CHECK (f.ctx.reconsider_after_free == false);
    CHECK (blocked (debug) == 0);
    CHECK (pending (debug) == 1);
}

TEST_CASE ("a reconsidered job that blocks again waits for a new free", "[qmanager_callbacks]")
{
    cb_fixture_t f;
    queue_ptr_t batch = f.add_running_queue ("batch", {1, 4});
    queue_ptr_t debug = f.add_blocked_queue ("debug", 2);
    f.settle ();

    // Two frees in one reactor turn.
    f.free_resources (1, true);
    f.free_resources (4, true);
    CHECK (f.ctx.reconsider_after_free == true);
    CHECK (blocked_has (debug, 2));
    CHECK (fake_reapi_t::match_calls == 0);

    f.prep ();
    CHECK (f.ctx.reconsider_after_free == false);
    CHECK (pending_has (debug, 2));
    CHECK (blocked (debug) == 0);
    // A prepare callback sends no match request.
    CHECK (fake_reapi_t::match_calls == 0);
    CHECK (debug->is_schedulable ());

    // The check callback runs the loop of every queue. The job is matched
    // one time and blocks again.
    start_loop (batch);
    start_loop (debug);
    CHECK (fake_reapi_t::match_calls == 1);
    CHECK (fake_reapi_t::last_jobid == 2);
    block_job (debug);
    CHECK (blocked_has (debug, 2));
    CHECK (!debug->is_sched_loop_active ());

    // Without a new free, no queue asks for a loop, so the job is not
    // matched again.
    f.prep ();
    f.prep ();
    CHECK (f.ctx.reconsider_after_free == false);
    CHECK (blocked_has (debug, 2));
    CHECK (fake_reapi_t::match_calls == 1);
    CHECK (!debug->is_schedulable ());
    CHECK (f.ctx.pls_sched_loop == false);

    // A new job runs and ends in "batch".
    submit (batch, 6);
    start_loop (batch);
    allocate_job (batch, 6);
    while (batch->alloced_pop () != nullptr) {
    }
    f.free_resources (6, true);
    f.prep ();
    CHECK (pending_has (debug, 2));
    CHECK (blocked (debug) == 0);
    CHECK (debug->is_schedulable ());
}

TEST_CASE ("a free wakes blocked jobs of every other queue", "[qmanager_callbacks]")
{
    cb_fixture_t f;
    f.hold_and_block ();
    queue_ptr_t extra = f.add_blocked_queue ("extra", 5);
    queue_ptr_t debug = f.queue ("debug");

    f.free_resources (1, true);
    f.prep ();
    CHECK (blocked (debug) == 0);
    CHECK (blocked (extra) == 0);
    CHECK (pending (debug) == 1);
    CHECK (pending (extra) == 1);
}

TEST_CASE ("a free whose cancel fails still reconsiders the other queues", "[qmanager_callbacks]")
{
    cb_fixture_t f;
    f.hold_and_block ();
    queue_ptr_t batch = f.queue ("batch");
    queue_ptr_t debug = f.queue ("debug");

    // remove () reports the error and keeps the job.
    fake_reapi_t::cancel_rc = -1;
    f.free_resources (1, true);
    CHECK (f.ctx.reconsider_after_free == true);
    std::shared_ptr<job_t> job = batch->lookup (1);
    REQUIRE (job != nullptr);
    CHECK (
        (job->state == job_state_kind_t::RUNNING || job->state == job_state_kind_t::ALLOC_RUNNING));

    f.prep ();
    CHECK (pending_has (debug, 2));

    // The job blocks again and waits: the error does not cause a retry on
    // every reactor turn.
    start_loop (debug);
    CHECK (fake_reapi_t::match_calls == 1);
    block_job (debug);
    f.prep ();
    f.prep ();
    CHECK (blocked_has (debug, 2));
    CHECK (fake_reapi_t::match_calls == 1);
    CHECK (!debug->is_schedulable ());
    CHECK (f.ctx.pls_sched_loop == false);
}

TEST_CASE ("a partial free that removes the last resources still reconsiders the other queues",
           "[qmanager_callbacks]")
{
    cb_fixture_t f;
    f.hold_and_block ();
    queue_ptr_t debug = f.queue ("debug");

    // remove () reports an error, because the final free has not arrived.
    fake_reapi_t::full_removal_result = true;
    f.free_resources (1, false);
    CHECK (f.ctx.reconsider_after_free == true);

    f.prep ();
    CHECK (pending_has (debug, 2));
}

TEST_CASE ("a free for an unknown job does not reconsider", "[qmanager_callbacks]")
{
    cb_fixture_t f;
    f.hold_and_block ();
    queue_ptr_t debug = f.queue ("debug");

    f.free_resources (99, true);
    CHECK (f.ctx.reconsider_after_free == false);

    f.prep ();
    CHECK (blocked_has (debug, 2));
    CHECK (!debug->is_schedulable ());
}

TEST_CASE ("an invalid free after a valid free does not clear the record", "[qmanager_callbacks]")
{
    cb_fixture_t f;
    f.hold_and_block ();
    queue_ptr_t debug = f.queue ("debug");

    f.free_resources (1, true);
    // No id and no R: the request does not unpack.
    f.free_payload ("{}");
    f.free_resources (99, true);
    CHECK (f.ctx.reconsider_after_free == true);

    f.prep ();
    CHECK (pending_has (debug, 2));
}

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */
