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
#include "config.h"
#endif
#include <flux/idset.h>
}

#include <cerrno>
#include <climits>
#include <string>

#include "resource/writers/rfc20_slots.hpp"

namespace Flux {
namespace resource_model {

namespace {

int decode_ids (const char *s, std::vector<int64_t> &ids)
{
    struct idset *set;
    unsigned int id;
    if (!s || !(set = idset_decode (s)))
        return -1;
    id = idset_first (set);
    while (id != IDSET_INVALID_ID) {
        ids.push_back (static_cast<int64_t> (id));
        id = idset_next (set, id);
    }
    idset_destroy (set);
    return 0;
}

int fail (std::string &err, const std::string &msg)
{
    err = "invalid RFC 20 slots: " + msg;
    errno = EINVAL;
    return -1;
}

}  // namespace

int replay_slots_parse (json_t *R, replay_slots_t &rs, std::string &err)
{
    json_t *execution;
    json_t *rlite;
    json_t *nslots;
    json_t *entry;
    size_t index;
    size_t with_slots = 0;
    int64_t total = 0;

    rs = replay_slots_t{};
    if (!R || !(execution = json_object_get (R, "execution"))
        || !(rlite = json_object_get (execution, "R_lite")) || !json_is_array (rlite))
        return 0;
    try {
        json_array_foreach (rlite, index, entry) {
            const char *ranks_str = json_string_value (json_object_get (entry, "rank"));
            json_t *children = json_object_get (entry, "children");
            json_t *slots = json_object_get (entry, "slots");
            std::vector<int64_t> ranks;
            std::map<std::string, std::set<int64_t>> entry_children;
            const char *type;
            json_t *ids;

            if (!ranks_str || decode_ids (ranks_str, ranks) < 0 || ranks.empty ()
                || !json_is_object (children))
                return fail (err, "malformed R_lite entry");
            json_object_foreach (children, type, ids) {
                std::vector<int64_t> v;
                if (decode_ids (json_string_value (ids), v) < 0)
                    return fail (err, "malformed children");
                entry_children[type].insert (v.begin (), v.end ());
            }
            for (auto r : ranks) {
                if (rs.children.find (r) != rs.children.end ())
                    return fail (err, "rank in more than one R_lite entry");
                rs.children[r] = entry_children;
            }
            if (!slots)
                continue;
            with_slots++;
            if (!json_is_array (slots))
                return fail (err, "slots must be an array");
            std::map<std::string, std::set<int64_t>> used;
            size_t gi;
            json_t *group;
            json_array_foreach (slots, gi, group) {
                const char *label = json_string_value (json_object_get (group, "label"));
                json_t *count = json_object_get (group, "count");
                const char *key;
                json_t *val;
                if (!json_is_object (group) || !label || *label == '\0' || !json_is_integer (count)
                    || json_integer_value (count) <= 0)
                    return fail (err, "group needs a label and a count > 0");
                int64_t group_count = json_integer_value (count);
                json_object_foreach (group, key, val) {
                    std::string k = key;
                    if (k == "label" || k == "count")
                        continue;
                    std::string t = key;
                    std::vector<int64_t> v;
                    if (decode_ids (json_string_value (val), v) < 0 || v.empty ())
                        return fail (err, "malformed group idset");
                    auto ch = entry_children.find (t);
                    for (auto id : v) {
                        if (ch == entry_children.end () || ch->second.count (id) == 0)
                            return fail (err, "group resources must be in children");
                        if (!used[t].insert (id).second)
                            return fail (err, "resource in more than one group");
                    }
                    if (static_cast<int64_t> (v.size ()) % group_count != 0)
                        return fail (err, "count must divide the resources of a group");
                }
                // An entry's groups are on each of its ranks
                if (group_count > (INT_MAX - total) / static_cast<int64_t> (ranks.size ()))
                    return fail (err, "too many slots");
                total += group_count * static_cast<int64_t> (ranks.size ());
            }
        }
    } catch (std::bad_alloc &) {
        errno = ENOMEM;
        err = "out of memory";
        return -1;
    }
    if (with_slots != 0 && with_slots != json_array_size (rlite))
        return fail (err, "slots must be on every R_lite entry or none");
    rs.present = with_slots != 0;
    if ((nslots = json_object_get (execution, "nslots"))) {
        // The job shell keeps nslots in an int, so the writers and
        // replay both cap it at INT_MAX (a shell limit, not RFC 20)
        if (!json_is_integer (nslots) || json_integer_value (nslots) < 0
            || json_integer_value (nslots) > INT_MAX)
            return fail (err, "nslots must be an integer from 0 to INT_MAX");
        rs.has_nslots = true;
        rs.nslots = json_integer_value (nslots);
        if (rs.present && rs.nslots != total)
            return fail (err, "nslots does not equal the number of slots");
    } else {
        rs.nslots = total;
    }
    return 0;
}

int replay_slots_parse (const std::string &R, replay_slots_t &rs, std::string &err)
{
    json_t *o = json_loads (R.c_str (), 0, nullptr);
    if (!o) {
        rs = replay_slots_t{};
        return 0;
    }
    int rc = replay_slots_parse (o, rs, err);
    int saved_errno = errno;
    json_decref (o);
    errno = saved_errno;
    return rc;
}

int replay_slots_apply (const replay_slots_t &rs,
                        const std::string &R_in,
                        const std::string &R_out,
                        std::string &R_final,
                        std::string &err)
{
    int rc = -1;
    int saved_errno;
    json_t *in = nullptr;
    json_t *out = nullptr;
    json_t *out_exec;
    json_t *in_rlite;
    char *s = nullptr;
    replay_slots_t generated;
    std::string gen_err;
    bool newline = !R_out.empty () && R_out.back () == '\n';

    if (!rs.present && !rs.has_nslots) {
        R_final = R_out;
        return 0;
    }
    if (!(out = json_loads (R_out.c_str (), 0, nullptr))
        || !(out_exec = json_object_get (out, "execution"))
        || !json_object_get (out_exec, "R_lite")) {
        // No execution section to carry placement
        json_decref (out);
        R_final = R_out;
        return 0;
    }
    if (!(in = json_loads (R_in.c_str (), 0, nullptr))
        || !(in_rlite = json_object_get (json_object_get (in, "execution"), "R_lite"))) {
        err = "replayed R has no R_lite";
        errno = EINVAL;
        goto done;
    }
    if (replay_slots_parse (out, generated, gen_err) < 0) {
        err = "reconstructed R: " + gen_err;
        errno = EPROTO;
        goto done;
    }
    // The resources of every rank must survive reconstruction exactly
    {
        auto leaf = [] (const std::map<int64_t, std::map<std::string, std::set<int64_t>>> &c) {
            std::map<int64_t, std::map<std::string, std::set<int64_t>>> r;
            for (const auto &[rank, types] : c) {
                for (const auto &[t, ids] : types) {
                    if ((t == "core" || t == "gpu") && !ids.empty ())
                        r[rank][t] = ids;
                }
            }
            return r;
        };
        if (leaf (generated.children) != leaf (rs.children)) {
            err =
                "reconstructed resources differ from the replayed R, so its task slots "
                "cannot be preserved";
            errno = EPROTO;
            goto done;
        }
    }
    if (rs.present && json_object_set (out_exec, "R_lite", in_rlite) < 0) {
        errno = ENOMEM;
        goto done;
    }
    if (rs.has_nslots && json_object_set_new (out_exec, "nslots", json_integer (rs.nslots)) < 0) {
        errno = ENOMEM;
        goto done;
    }
    if (!(s = json_dumps (out, JSON_INDENT (0)))) {
        errno = ENOMEM;
        goto done;
    }
    R_final = s;
    if (newline)
        R_final += "\n";
    rc = 0;
done:
    saved_errno = errno;
    free (s);
    json_decref (in);
    json_decref (out);
    errno = saved_errno;
    return rc;
}

}  // namespace resource_model
}  // namespace Flux

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */
