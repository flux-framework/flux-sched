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
#include <flux/hostlist.h>
#include <flux/idset.h>
}

#include <new>
#include <climits>
#include <cerrno>
#include <algorithm>
#include <iterator>

#include "resource/writers/match_writers.hpp"

namespace Flux {
namespace resource_model {

////////////////////////////////////////////////////////////////////////////////
// Base Writers Class Public Method Definitions
////////////////////////////////////////////////////////////////////////////////

int match_writers_t::compress_ids (std::stringstream &o, const std::vector<int64_t> &ids)
{
    char *encoded_idset = NULL;
    struct idset *idset = idset_create (0, IDSET_FLAG_AUTOGROW);
    if (!idset) {
        return -1;
    }
    for (auto &id : ids) {
        if (id < 0) {
            errno = EINVAL;
            idset_destroy (idset);
            return -1;
        }
        if (idset_set (idset, id) < 0) {
            idset_destroy (idset);
            return -1;
        }
    }
    if (!(encoded_idset = idset_encode (idset, IDSET_FLAG_RANGE))) {
        idset_destroy (idset);
        return -1;
    }
    idset_destroy (idset);
    try {
        o << encoded_idset;
    } catch (std::bad_alloc &) {
        errno = ENOMEM;
        free (encoded_idset);
        return -1;
    }
    free (encoded_idset);
    return 0;
}

int match_writers_t::compress_hosts (const std::vector<std::string> &hosts,
                                     const char *hostlist_init,
                                     char **hostlist_out)
{
    int rc = 0;
    hostlist *hl = NULL;

    if (!hostlist_out) {
        rc = -1;
        errno = EINVAL;
        goto ret;
    }
    if (hostlist_init) {
        if (!(hl = hostlist_decode (hostlist_init))) {
            rc = -1;
            goto ret;
        }
    } else {
        if (!(hl = hostlist_create ())) {
            rc = -1;
            goto ret;
        }
    }
    for (auto &hn : hosts) {
        if ((rc = hostlist_append (hl, hn.c_str ())) < 0)
            goto ret;
    }

    if (!(*hostlist_out = hostlist_encode (hl))) {
        rc = -1;
        goto ret;
    }

ret:
    hostlist_destroy (hl);
    return rc;
}

////////////////////////////////////////////////////////////////////////////////
// Simple Writers Class Public Method Definitions
////////////////////////////////////////////////////////////////////////////////

bool sim_match_writers_t::empty ()
{
    return m_out.str ().empty ();
}

int sim_match_writers_t::emit_json (json_t **j_o, json_t **aux)
{
    int rc = 0;
    json_t *o = NULL;
    std::string str = m_out.str ();

    if (!str.empty ()) {
        if (!(o = json_string (str.c_str ()))) {
            errno = ENOMEM;
            rc = -1;
            goto done;
        }
    }
    *j_o = o;

done:
    m_out.str ("");
    m_out.clear ();
    return rc;
}

int sim_match_writers_t::emit (std::stringstream &out)
{
    out << m_out.str ();
    m_out.str ("");
    m_out.clear ();
    return 0;
}

int sim_match_writers_t::emit_vtx (const std::string &prefix,
                                   const resource_graph_t &g,
                                   const vtx_t &u,
                                   unsigned int needs,
                                   const std::map<std::string, std::string> &agfilter_data,
                                   bool exclusive,
                                   bool)
{
    std::string mode = (exclusive) ? "x" : "s";
    m_out << prefix << g[u].name << "[" << needs << ":" << mode << "]" << std::endl;
    return 0;
}

////////////////////////////////////////////////////////////////////////////////
// JSON Graph Format (JGF) Writers Class Public Definitions
////////////////////////////////////////////////////////////////////////////////

jgf_match_writers_t::jgf_match_writers_t ()
{
    if (!(m_vout = json_array ()))
        throw std::bad_alloc ();
    if (!(m_eout = json_array ())) {
        json_decref (m_vout);
        m_vout = NULL;
        throw std::bad_alloc ();
    }
}

jgf_match_writers_t::jgf_match_writers_t (const jgf_match_writers_t &w)
{
    if (!(m_vout = json_deep_copy (w.m_vout)))
        throw std::bad_alloc ();
    if (!(m_eout = json_deep_copy (w.m_eout))) {
        json_decref (m_vout);
        m_vout = NULL;
        throw std::bad_alloc ();
    }
}

jgf_match_writers_t &jgf_match_writers_t::operator= (const jgf_match_writers_t &w)
{
    if (!(m_vout = json_deep_copy (w.m_vout)))
        throw std::bad_alloc ();
    if (!(m_eout = json_deep_copy (w.m_eout))) {
        json_decref (m_vout);
        m_vout = NULL;
        throw std::bad_alloc ();
    }
    return *this;
}

jgf_match_writers_t::~jgf_match_writers_t ()
{
    json_decref (m_vout);
    json_decref (m_eout);
}

bool jgf_match_writers_t::empty ()
{
    size_t v_size = json_array_size (m_vout);
    size_t e_size = json_array_size (m_eout);
    return (v_size == 0) && (e_size == 0);
}

int jgf_match_writers_t::emit_json (json_t **o, json_t **aux)
{
    int rc = 0;

    if ((rc = check_array_sizes ()) <= 0)
        goto ret;
    if (!(*o = json_pack ("{s:{s:o s:o} s:s*}",
                          "graph",
                          "nodes",
                          m_vout,
                          "edges",
                          m_eout,
                          "writer",
                          get_uri ()))) {
        json_decref (m_vout);
        json_decref (m_eout);
        m_vout = NULL;
        m_eout = NULL;
        rc = -1;
        errno = ENOMEM;
        goto ret;
    }
    m_vout = NULL;
    m_eout = NULL;
    if ((alloc_json_arrays ()) < 0) {
        json_decref (*o);
        rc = -1;
        *o = NULL;
        goto ret;
    }

ret:
    return rc;
}

int jgf_match_writers_t::emit (std::stringstream &out)
{
    int rc = 0;
    json_t *o = NULL;
    if ((rc = emit_json (&o)) > 0) {
        char *json_str = NULL;
        if (!(json_str = json_dumps (o, JSON_INDENT (0)))) {
            json_decref (o);
            o = NULL;
            rc = -1;
            errno = ENOMEM;
            goto ret;
        }
        out << json_str << std::endl;
        free (json_str);
        json_decref (o);
    }
ret:
    return (rc == -1) ? -1 : 0;
}

int jgf_match_writers_t::emit_vtx (const std::string &prefix,
                                   const resource_graph_t &g,
                                   const vtx_t &u,
                                   unsigned int needs,
                                   const std::map<std::string, std::string> &agfilter_data,
                                   bool exclusive,
                                   bool)
{
    int rc = 0;
    json_t *o = NULL;
    json_t *b = NULL;
    auto &ephemeral = g[u].idata.ephemeral;
    auto &eph_map = ephemeral.to_map ();

    if (!m_vout || !m_eout) {
        rc = -1;
        errno = EINVAL;
        goto out;
    }
    if (!(b = emit_vtx_base (g, u, needs, exclusive))) {
        rc = -1;
        goto out;
    }
    if ((rc = map2json (b, g[u].properties, "properties") < 0)) {
        json_decref (b);
        goto out;
    }
    if ((rc = map2json (b, g[u].paths, "paths") < 0)) {
        json_decref (b);
        goto out;
    }
    if ((rc = map2json (b, eph_map, "ephemeral") < 0)) {
        json_decref (b);
        goto out;
    }
    if (!agfilter_data.empty ()) {
        if ((rc = map2json (b, agfilter_data, "agfilter") < 0)) {
            json_decref (b);
            goto out;
        }
    }
    if ((o = json_pack ("{s:s s:o}", "id", std::to_string (g[u].uniq_id).c_str (), "metadata", b))
        == NULL) {
        json_decref (b);
        rc = -1;
        errno = ENOMEM;
        goto out;
    }
    if ((rc = json_array_append_new (m_vout, o)) < 0) {
        errno = ENOMEM;
        goto out;
    }

out:
    return rc;
}

int jgf_match_writers_t::emit_edg (const std::string &prefix,
                                   const resource_graph_t &g,
                                   const edg_t &e,
                                   bool)
{
    int rc = 0;
    json_t *o = NULL;
    json_t *m = NULL;

    if (!m_eout || !m_eout) {
        rc = -1;
        errno = EINVAL;
        goto out;
    }
    if (g[e].subsystem != containment_sub) {
        if (!(m = json_object ())) {
            rc = -1;
            errno = ENOMEM;
            goto out;
        }
        if ((rc = emit_edg_meta (m, g, e)) < 0) {
            json_decref (m);
            goto out;
        }
    }
    if (!(o = json_pack ("{s:s s:s s:o*}",
                         "source",
                         std::to_string (g[source (e, g)].uniq_id).c_str (),
                         "target",
                         std::to_string (g[target (e, g)].uniq_id).c_str (),
                         "metadata",
                         m))) {
        json_decref (m);
        rc = -1;
        errno = ENOMEM;
        goto out;
    }
    if ((rc = json_array_append_new (m_eout, o)) == -1) {
        errno = ENOMEM;
        goto out;
    }

out:
    return rc;
}

////////////////////////////////////////////////////////////////////////////////
// JSON Graph Format (JGF) Writers Class Private Definitions
////////////////////////////////////////////////////////////////////////////////

int jgf_match_writers_t::alloc_json_arrays ()
{
    int rc = -1;

    if (m_vout || m_eout)
        goto ret;
    if (!(m_vout = json_array ())) {
        errno = ENOMEM;
        goto ret;
    }
    if (!(m_eout = json_array ())) {
        json_decref (m_vout);
        errno = ENOMEM;
        goto ret;
    }
    rc = 0;
ret:
    return rc;
}

int jgf_match_writers_t::check_array_sizes ()
{
    int rc = 0;
    int s1 = 0;
    int s2 = 0;

    if (!m_vout || !m_eout) {
        rc = -1;
        errno = EINVAL;
        goto ret;
    }

    s1 = json_array_size (m_vout);
    s2 = json_array_size (m_eout);
    rc = s1 + s2;
    if (s1 == 0 && s2 == 0)
        goto ret;
    if (s1 == 0 || s2 == 0) {
        rc = -1;
        errno = ENOENT;
        goto ret;
    }
ret:
    return rc;
}

json_t *jgf_match_writers_t::emit_vtx_base (const resource_graph_t &g,
                                            const vtx_t &u,
                                            unsigned int needs,
                                            bool exclusive)
{
    json_t *o = NULL;
    json_t *prop = nullptr;
    const char *basename = NULL, *unit = NULL, *name = NULL;
    if (g[u].basename != g[u].type.get ()) {
        basename = g[u].basename.c_str ();
    }
    if (g[u].name != g[u].basename + std::to_string (g[u].id)) {
        name = g[u].name.c_str ();
    }
    if (g[u].unit != "") {
        unit = g[u].unit.c_str ();
    }

    if (!g[u].properties.empty ()) {
        if (!(prop = json_object ())) {
            errno = ENOMEM;
            return nullptr;
        }
        for (auto &kv : g[u].properties) {
            json_t *value = nullptr;
            if (!(value = json_string (kv.second.c_str ()))
                || json_object_set_new (prop, kv.first.c_str (), value) < 0) {
                json_decref (prop);
                errno = EINVAL;
                return nullptr;
            }
        }
    }
    if (!(o = json_pack ("{s:s s:s* s:s* s:I s:i s:o* s:s*}",
                         "type",
                         g[u].type.c_str (),
                         "basename",
                         basename,
                         "name",
                         name,
                         "id",
                         g[u].id,
                         "rank",
                         g[u].rank,
                         "properties",
                         prop,
                         "unit",
                         unit))) {
        errno = EINVAL;
    } else {
        if (exclusive) {
            if (json_object_set_new (o, "exclusive", json_true ()) < 0) {
                json_decref (o);
                errno = ENOMEM;
                return nullptr;
            }
        }
        if (needs != 1) {
            if (json_object_set_new (o, "size", json_integer (needs)) < 0) {
                json_decref (o);
                errno = ENOMEM;
                return nullptr;
            }
        }
    }
    return o;
}

int jgf_match_writers_t::emit_edg_meta (json_t *o, const resource_graph_t &g, const edg_t &e)
{
    int rc = 0;
    if (!o) {
        rc = -1;
        errno = EINVAL;
        goto out;
    }
    if ((rc = json_object_set_new (o,
                                   "subsystem",
                                   json_stringn (g[e].subsystem.c_str (),
                                                 g[e].subsystem.get ().length ())))
        == -1) {
        errno = ENOMEM;
        goto out;
    }

out:
    return rc;
}

const char *jgf_match_writers_t::get_uri ()
{
    return NULL;
}

////////////////////////////////////////////////////////////////////////////////
// JGF_shorthand Writers Class Public Method Definitions
////////////////////////////////////////////////////////////////////////////////

jgf_shorthand_match_writers_t &jgf_shorthand_match_writers_t::operator= (
    const jgf_shorthand_match_writers_t &w)
{
    jgf_match_writers_t::operator= (w);
    return *this;
}

int jgf_shorthand_match_writers_t::emit_vtx (
    const std::string &prefix,
    const resource_graph_t &g,
    const vtx_t &u,
    unsigned int needs,
    const std::map<std::string, std::string> &agfilter_data,
    bool exclusive,
    bool excl_parent)
{
    if (excl_parent) {
        m_complete = false;
        return 0;
    }
    return jgf_match_writers_t::emit_vtx (prefix,
                                          g,
                                          u,
                                          needs,
                                          agfilter_data,
                                          exclusive,
                                          excl_parent);
}

int jgf_shorthand_match_writers_t::emit_edg (const std::string &prefix,
                                             const resource_graph_t &g,
                                             const edg_t &e,
                                             bool excl_parent)
{
    if (excl_parent) {
        m_complete = false;
        return 0;
    }
    return jgf_match_writers_t::emit_edg (prefix, g, e, excl_parent);
}

const char *jgf_shorthand_match_writers_t::get_uri ()
{
    if (m_complete) {
        return jgf_match_writers_t::get_uri ();
    }
    return m_uri.c_str ();
}

////////////////////////////////////////////////////////////////////////////////
// RLITE Writers Class Public Method Definitions
////////////////////////////////////////////////////////////////////////////////

rlite_match_writers_t::rlite_match_writers_t ()
{
    m_reducer[core_rt] = std::vector<int64_t> ();
    m_reducer[gpu_rt] = std::vector<int64_t> ();
    m_gatherer.insert (node_rt);
    // as a temporary workaround to rabbit scheduling on el cap, add
    // the storage node type here. To be removed when rv2 is ready.
    m_gatherer.insert (storage_node_rt);
}

rlite_match_writers_t::rlite_match_writers_t (const rlite_match_writers_t &w)
{
    m_reducer = w.m_reducer;
    m_gatherer = w.m_gatherer;
    m_gl_gatherer = w.m_gl_gatherer;
    m_gl_prop_gatherer = w.m_gl_prop_gatherer;
    m_slots_present = w.m_slots_present;
    m_slots_error = w.m_slots_error;
    m_nslots = w.m_nslots;
    m_slots = w.m_slots;
    m_slots_emitted = w.m_slots_emitted;
}

rlite_match_writers_t &rlite_match_writers_t::operator= (const rlite_match_writers_t &w)
{
    m_reducer = w.m_reducer;
    m_gatherer = w.m_gatherer;
    m_gl_gatherer = w.m_gl_gatherer;
    m_gl_prop_gatherer = w.m_gl_prop_gatherer;
    m_slots_present = w.m_slots_present;
    m_slots_error = w.m_slots_error;
    m_nslots = w.m_nslots;
    m_slots = w.m_slots;
    m_slots_emitted = w.m_slots_emitted;
    return *this;
}

void rlite_match_writers_t::reset_slots ()
{
    m_slots_present = false;
    m_slots_error = false;
    m_nslots = 0;
    m_slots.clear ();
    m_slots_emitted.clear ();
}

bool rlite_match_writers_t::slots_present () const
{
    return m_slots_present;
}

int64_t rlite_match_writers_t::nslots () const
{
    return m_nslots;
}

int rlite_match_writers_t::emit_slots (const std::vector<task_slot_t> &slots)
{
    reset_slots ();
    try {
        for (const auto &ts : slots) {
            if (ts.rank < 0 || ts.count <= 0 || ts.label.empty ()) {
                errno = EINVAL;
                goto error;
            }
            for (const auto &kv : ts.ids) {
                if (kv.second.empty ()) {
                    errno = EINVAL;
                    goto error;
                }
                // count MUST divide the number of resources of each type
                if (static_cast<int64_t> (kv.second.size ()) % ts.count != 0) {
                    errno = EINVAL;
                    goto error;
                }
            }
            // nslots is the sum of group counts over all execution targets;
            // the job shell takes it as an int
            if (ts.count > INT_MAX - m_nslots) {
                errno = EOVERFLOW;
                goto error;
            }
            m_nslots += ts.count;
            task_slot_t copy = ts;
            for (auto &kv : copy.ids)
                std::sort (kv.second.begin (), kv.second.end ());
            m_slots[ts.rank].push_back (std::move (copy));
        }
        // A resource SHALL NOT be in more than one group of its rank
        for (const auto &[rank, groups] : m_slots) {
            std::map<resource_type_t, std::set<int64_t>> seen;
            for (const auto &g : groups) {
                for (const auto &kv : g.ids) {
                    for (auto id : kv.second) {
                        if (id < 0 || !seen[kv.first].insert (id).second) {
                            errno = EINVAL;
                            goto error;
                        }
                    }
                }
            }
        }
    } catch (std::bad_alloc &) {
        errno = ENOMEM;
        goto error;
    }
    m_slots_present = true;
    return 0;
error: {
    int saved_errno = errno;
    reset_slots ();
    errno = saved_errno;
}
    return -1;
}

int rlite_match_writers_t::finish_slots ()
{
    if (!m_slots_present)
        return 0;
    if (m_slots_error) {
        errno = EPROTO;
        return -1;
    }
    // Every rank with groups must have been emitted as an execution target
    for (const auto &kv : m_slots) {
        if (m_slots_emitted.find (kv.first) == m_slots_emitted.end ()) {
            errno = EPROTO;
            return -1;
        }
    }
    return 0;
}

rlite_match_writers_t::~rlite_match_writers_t ()
{
}

bool rlite_match_writers_t::empty ()
{
    return m_gl_gatherer.empty ();
}

int rlite_match_writers_t::emit_json (json_t **o, json_t **aux)
{
    int rc = 0;
    int saved_errno;
    json_t *rlite_array = NULL;
    json_t *host_array = NULL;
    json_t *props = nullptr;

    if (m_gl_gatherer.empty ()) {
        reset_slots ();
        errno = EINVAL;
        rc = -1;
        goto ret;
    }
    if (!(rlite_array = json_array ())) {
        rc = -1;
        errno = ENOMEM;
        goto ret;
    }
    if (aux && !(host_array = json_array ())) {
        json_decref (rlite_array);
        rc = -1;
        errno = ENOMEM;
        goto ret;
    }
    if (!m_gl_prop_gatherer.empty () && !(props = json_object ())) {
        json_decref (rlite_array);
        json_decref (host_array);
        rc = -1;
        errno = ENOMEM;
        goto ret;
    }
    if ((rc = fill (rlite_array, host_array, props)) < 0) {
        saved_errno = errno;
        json_decref (rlite_array);
        if (host_array)
            json_decref (host_array);
        if (props)
            json_decref (props);
        reset_slots ();
        errno = saved_errno;
        goto ret;
    }

    m_gl_gatherer.clear ();

    m_gl_prop_gatherer.clear ();

    reset_slots ();

    if ((rc = json_array_size (rlite_array)) != 0) {
        *o = rlite_array;
        if (aux) {
            if (!(*aux = json_pack ("{ s:o }", "nodelist", host_array))) {
                rc = -1;
                errno = EINVAL;
                goto ret;
            }
            if (props) {
                if (json_object_set_new (*aux, "properties", props)) {
                    rc = -1;
                    errno = EINVAL;
                    goto ret;
                }
            }
        }
    }
ret:
    return rc;
}

int rlite_match_writers_t::emit (std::stringstream &out, bool newline)
{
    int rc = 0;
    json_t *o = NULL;
    if ((rc = emit_json (&o)) > 0) {
        char *json_str = NULL;
        if (!(json_str = json_dumps (o, JSON_INDENT (0)))) {
            json_decref (o);
            rc = -1;
            errno = ENOMEM;
            goto ret;
        }
        out << json_str;
        if (newline)
            out << std::endl;
        free (json_str);
        json_decref (o);
    }
ret:
    return (rc == -1) ? -1 : 0;
}

int rlite_match_writers_t::emit (std::stringstream &out)
{
    return emit (out, true);
}

int rlite_match_writers_t::emit_vtx (const std::string &prefix,
                                     const resource_graph_t &g,
                                     const vtx_t &u,
                                     unsigned int needs,
                                     const std::map<std::string, std::string> &agfilter_data,
                                     bool exclusive,
                                     bool)
{
    int rc = 0;

    if (m_reducer.find (g[u].type) != m_reducer.end ()) {
        try {
            m_reducer[g[u].type].push_back (g[u].id);
        } catch (std::bad_alloc &) {
            rc = -1;
            errno = ENOMEM;
            goto ret;
        }
    } else if (m_gatherer.find (g[u].type) != m_gatherer.end ()) {
        if ((rc = emit_gatherer (g, u)) < 0)
            goto ret;
    }
ret:
    return rc;
}

////////////////////////////////////////////////////////////////////////////////
// RLITE Writers Class Private Method Definitions
////////////////////////////////////////////////////////////////////////////////

bool rlite_match_writers_t::m_reducer_set ()
{
    bool set = false;
    for (auto &kv : m_reducer) {
        if (!kv.second.empty ()) {
            set = true;
            break;
        }
    }
    return set;
}

int rlite_match_writers_t::get_gatherer_children (std::string &children)
{
    int rc = 0;
    int saved_errno;
    json_t *co = NULL;
    char *co_dump = NULL;

    if (!(co = json_object ())) {
        rc = -1;
        errno = ENOMEM;
        goto ret;
    }
    for (auto &kv : m_reducer) {
        json_t *vo = NULL;
        std::stringstream s;
        if (kv.second.empty ())
            continue;

        std::sort (kv.second.begin (), kv.second.end ());
        if ((rc = compress_ids (s, kv.second)) < 0)
            goto memfree_ret;
        if (!(vo = json_string (s.str ().c_str ()))) {
            rc = -1;
            errno = ENOMEM;
            goto memfree_ret;
        }
        if ((rc = json_object_set_new (co, kv.first.c_str (), vo)) < 0) {
            errno = ENOMEM;
            goto memfree_ret;
        }
        kv.second.clear ();
    }
    if (!(co_dump = json_dumps (co, JSON_INDENT (0)))) {
        rc = -1;
        errno = ENOMEM;
        goto memfree_ret;
    }

    children = co_dump;

memfree_ret:
    saved_errno = errno;
    free (co_dump);
    json_decref (co);
    errno = saved_errno;
ret:
    return rc;
}

/* Encode the slot groups of rank as a JSON array, check that their
 * resources are among the children gathered for the rank, and return the
 * encoding, which is also the slots part of the gatherer key. Groups are
 * ordered by lowest core id (groups without cores last, by label), so
 * equivalent ranks get equal signatures.
 */
int rlite_match_writers_t::get_gatherer_slots (int64_t rank, std::string &slots)
{
    int rc = -1;
    int saved_errno;
    json_t *array = NULL;
    char *dump = NULL;
    std::vector<const task_slot_t *> groups;
    // Children of each type, built once for all groups of the rank
    std::map<resource_type_t, std::set<int64_t>> children;
    auto it = m_slots.find (rank);

    if (!(array = json_array ())) {
        errno = ENOMEM;
        goto ret;
    }
    if (it != m_slots.end ()) {
        for (const auto &g : it->second)
            groups.push_back (&g);
    }
    std::sort (groups.begin (), groups.end (), [] (const task_slot_t *a, const task_slot_t *b) {
        auto ac = a->ids.find (core_rt);
        auto bc = b->ids.find (core_rt);
        bool ah = ac != a->ids.end ();
        bool bh = bc != b->ids.end ();
        if (ah != bh)
            return ah;
        if (ah && ac->second.front () != bc->second.front ())
            return ac->second.front () < bc->second.front ();
        return a->label < b->label;
    });
    for (const auto *g : groups) {
        json_t *o = NULL;
        if (!(o = json_pack ("{s:s s:I}",
                             "label",
                             g->label.c_str (),
                             "count",
                             (json_int_t)g->count))
            || json_array_append_new (array, o) < 0) {
            json_decref (o);
            errno = ENOMEM;
            goto ret;
        }
        // core first, then gpu, then any other type
        std::vector<resource_type_t> types;
        if (g->ids.find (core_rt) != g->ids.end ())
            types.push_back (core_rt);
        if (g->ids.find (gpu_rt) != g->ids.end ())
            types.push_back (gpu_rt);
        for (const auto &kv : g->ids) {
            if (kv.first != core_rt && kv.first != gpu_rt)
                types.push_back (kv.first);
        }
        for (const auto &type : types) {
            const auto &ids = g->ids.at (type);
            std::stringstream ss;
            json_t *v = NULL;
            // Group resources SHALL be in children
            auto ch = children.find (type);
            if (ch == children.end ()) {
                auto red = m_reducer.find (type);
                if (red == m_reducer.end ()) {
                    m_slots_error = true;
                    errno = EPROTO;
                    goto ret;
                }
                ch = children
                         .emplace (type,
                                   std::set<int64_t> (red->second.begin (), red->second.end ()))
                         .first;
            }
            for (auto id : ids) {
                if (ch->second.find (id) == ch->second.end ()) {
                    m_slots_error = true;
                    errno = EPROTO;
                    goto ret;
                }
            }
            if (compress_ids (ss, ids) < 0)
                goto ret;
            if (!(v = json_string (ss.str ().c_str ()))
                || json_object_set_new (o, type.c_str (), v) < 0) {
                errno = ENOMEM;
                goto ret;
            }
        }
    }
    if (!(dump = json_dumps (array, JSON_COMPACT))) {
        errno = ENOMEM;
        goto ret;
    }
    slots = dump;
    m_slots_emitted.insert (rank);
    rc = 0;
ret:
    saved_errno = errno;
    free (dump);
    json_decref (array);
    errno = saved_errno;
    return rc;
}

int rlite_match_writers_t::emit_gatherer (const resource_graph_t &g, const vtx_t &u)
{
    int rc = 0;
    std::string children;
    std::string slots;

    try {
        if (!m_reducer_set ())
            goto ret;

        // Before get_gatherer_children () consumes the reducer
        if (m_slots_present) {
            if (m_slots_emitted.find (g[u].rank) != m_slots_emitted.end ()) {
                // a rank must be one execution target
                m_slots_error = true;
                errno = EPROTO;
                rc = -1;
                goto ret;
            }
            if ((rc = get_gatherer_slots (g[u].rank, slots)) < 0)
                goto ret;
        }

        if ((rc = get_gatherer_children (children)) < 0)
            goto ret;

        auto key = std::make_pair (children, slots);
        if (m_gl_gatherer.find (key) == m_gl_gatherer.end ())
            m_gl_gatherer[key] = std::vector<rank_host_t> ();

        m_gl_gatherer[key].push_back ({g[u].rank, g[u].name});

        // emit properties
        for (auto &kv : g[u].properties) {
            std::string prop = kv.first;
            if (kv.second != "")
                prop = prop + "=" + kv.second;
            if (m_gl_prop_gatherer.find (prop) == m_gl_prop_gatherer.end ()) {
                auto ret = m_gl_prop_gatherer.insert (
                    std::pair<std::string, std::vector<int64_t>> (prop, std::vector<int64_t> ()));
                if (!ret.second) {
                    errno = ENOMEM;
                    rc = -1;
                    goto ret;
                }
            }
            m_gl_prop_gatherer[prop].push_back (g[u].rank);
        }
    } catch (std::bad_alloc &) {
        rc = -1;
        errno = ENOMEM;
    }

ret:
    return rc;
}

int rlite_match_writers_t::fill (json_t *rlite_array, json_t *host_array, json_t *props)
{
    int rc = 0;
    int saved_errno;
    char *hl_out = nullptr;
    std::vector<rank_host_t> rankhosts_vec;

    // m_gl_gatherer is keyed by the "children" signature of each node
    // the value is the set of ranks that have the same signature.
    for (auto &kv : m_gl_gatherer) {
        json_error_t err;
        std::stringstream s;
        std::vector<int64_t> ranks_vec;
        json_t *robj, *ranks, *cobj = NULL;

        // The primary sorting order for compression is rank
        std::sort (kv.second.begin (),
                   kv.second.end (),
                   [] (const rank_host_t &a, const rank_host_t &b) { return a.rank < b.rank; });
        std::transform (kv.second.begin (),
                        kv.second.end (),
                        std::back_inserter (ranks_vec),
                        [] (rank_host_t &o) { return o.rank; });
        if ((rc = compress_ids (s, ranks_vec)) < 0)
            goto ret;
        if (host_array)
            std::copy (kv.second.begin (), kv.second.end (), std::back_inserter (rankhosts_vec));
        if (!(robj = json_object ())) {
            rc = -1;
            errno = ENOMEM;
            goto ret;
        }
        if (!(ranks = json_string (s.str ().c_str ()))) {
            json_decref (robj);
            rc = -1;
            errno = EINVAL;
            goto ret;
        }
        if ((rc = json_object_set_new (robj, "rank", ranks)) < 0) {
            json_decref (robj);
            errno = EINVAL;
            goto ret;
        }
        if (!(cobj = json_loads (kv.first.first.c_str (), 0, &err))) {
            json_decref (robj);
            rc = -1;
            errno = ENOMEM;
            goto ret;
        }
        if ((rc = json_object_set_new (robj, "children", cobj)) < 0) {
            json_decref (robj);
            errno = EINVAL;
            goto ret;
        }
        if (!kv.first.second.empty ()) {
            json_t *sobj = NULL;
            if (!(sobj = json_loads (kv.first.second.c_str (), 0, &err))) {
                json_decref (robj);
                rc = -1;
                errno = ENOMEM;
                goto ret;
            }
            if ((rc = json_object_set_new (robj, "slots", sobj)) < 0) {
                json_decref (robj);
                errno = EINVAL;
                goto ret;
            }
        }
        if ((rc = json_array_append_new (rlite_array, robj)) < 0) {
            errno = EINVAL;
            goto ret;
        }
    }

    if (props) {
        for (auto &kv : m_gl_prop_gatherer) {
            std::stringstream s;
            json_t *ranks = nullptr;

            // kv.second is a std::vector with ranks
            std::sort (kv.second.begin (), kv.second.end ());
            if ((rc = compress_ids (s, kv.second)) < 0)
                goto ret;
            if (!(ranks = json_string (s.str ().c_str ()))) {
                rc = -1;
                errno = EINVAL;
                goto ret;
            }
            if (json_object_set_new (props, kv.first.c_str (), ranks) < 0) {
                rc = -1;
                errno = EINVAL;
                goto ret;
            }
        }
    }

    if (host_array) {
        // The primary sorting order for compression is rank
        std::sort (rankhosts_vec.begin (),
                   rankhosts_vec.end (),
                   [] (const rank_host_t &a, const rank_host_t &b) { return a.rank < b.rank; });
        std::vector<std::string> hosts_vec;
        std::transform (rankhosts_vec.begin (),
                        rankhosts_vec.end (),
                        std::back_inserter (hosts_vec),
                        [] (rank_host_t &o) { return o.host; });
        if ((rc = compress_hosts (hosts_vec, nullptr, &hl_out)) < 0)
            goto ret;
        if (hl_out) {
            if ((rc = json_array_append_new (host_array, json_string (hl_out))) < 0) {
                json_decref (rlite_array);
                errno = EINVAL;
                goto ret;
            }
        }
    }

ret:
    saved_errno = errno;
    free (hl_out);
    errno = saved_errno;
    return rc;
}

////////////////////////////////////////////////////////////////////////////////
// RV1 Writers Class Method Definitions
////////////////////////////////////////////////////////////////////////////////

bool rv1_match_writers_t::empty ()
{
    return (rlite.empty () && get_jgf ().empty ());
}

int rv1_match_writers_t::attrs_json (json_t **o)
{
    int rc = 0;
    json_t *sys = NULL;
    json_t *attrs = json_object ();
    for (const auto &kv : m_attrs) {
        json_t *stro = NULL;
        if (!(stro = json_string (kv.second.c_str ()))) {
            json_decref (attrs);
            rc = -1;
            errno = ENOMEM;
            goto ret;
        }
        if ((rc = json_object_set_new (attrs, kv.first.c_str (), stro)) == -1) {
            json_decref (attrs);
            rc = -1;
            errno = ENOMEM;
            goto ret;
        }
    }
    if (!(sys = json_pack ("{s:{s:o}}", "system", "scheduler", attrs))) {
        json_decref (attrs);
        rc = -1;
        errno = ENOMEM;
        goto ret;
    }
    *o = sys;

ret:
    return rc;
}

/* Return the nslots to write. With slot groups, it is the sum of their
 * counts, and a count supplied by emit_nslots () must agree with it.
 * Without groups, it is the supplied count. 0 means none.
 */
static int writer_nslots (bool slots_present, int64_t group_nslots, int64_t nslots, int64_t &out)
{
    if (slots_present) {
        if (nslots != 0 && nslots != group_nslots) {
            errno = EPROTO;
            return -1;
        }
        out = group_nslots;
        return 0;
    }
    out = nslots;
    return 0;
}

int rv1_match_writers_t::emit_json (json_t **j_o, json_t **aux)
{
    int rc = 0;
    int saved_errno;
    bool slots_present = false;
    int64_t nslots = 0;
    json_t *o = NULL;
    json_t *rlite_o = NULL;
    json_t *rlite_aux_o = nullptr;
    json_t *jgf_o = NULL;
    json_t *attrs_o = NULL;

    if (rlite.empty () || get_jgf ().empty ()) {
        reset_slots ();
        goto ret;
    }
    // Read before rlite.emit_json () resets the slot state
    slots_present = rlite.slots_present ();
    if ((rc = writer_nslots (slots_present, rlite.nslots (), m_nslots, nslots)) < 0) {
        reset_slots ();
        goto ret;
    }
    m_nslots = 0;
    if ((rc = rlite.emit_json (&rlite_o, &rlite_aux_o)) < 0)
        goto ret;
    if ((rc = get_jgf ().emit_json (&jgf_o)) < 0) {
        saved_errno = errno;
        json_decref (rlite_aux_o);
        errno = saved_errno;
        goto ret;
    }
    if (json_object_get (rlite_aux_o, "properties")) {
        if (!(o = json_pack ("{s:i s:{s:o s:O s:O s:I s:I} s:o}",
                             "version",
                             1,
                             "execution",
                             "R_lite",
                             rlite_o,
                             "nodelist",
                             json_object_get (rlite_aux_o, "nodelist"),
                             "properties",
                             json_object_get (rlite_aux_o, "properties"),
                             "starttime",
                             m_starttime,
                             "expiration",
                             m_expiration,
                             "scheduling",
                             jgf_o))) {
            json_decref (rlite_o);
            json_decref (jgf_o);
            json_decref (rlite_aux_o);
            rc = -1;
            errno = EINVAL;
            goto ret;
        }
    } else {
        if (!(o = json_pack ("{s:i s:{s:o s:O s:I s:I} s:o}",
                             "version",
                             1,
                             "execution",
                             "R_lite",
                             rlite_o,
                             "nodelist",
                             json_object_get (rlite_aux_o, "nodelist"),
                             "starttime",
                             m_starttime,
                             "expiration",
                             m_expiration,
                             "scheduling",
                             jgf_o))) {
            json_decref (rlite_o);
            json_decref (jgf_o);
            json_decref (rlite_aux_o);
            rc = -1;
            errno = EINVAL;
            goto ret;
        }
    }

    json_decref (rlite_aux_o);

    if (nslots > 0
        && json_object_set_new (json_object_get (o, "execution"), "nslots", json_integer (nslots))
               < 0) {
        json_decref (o);
        rc = -1;
        errno = ENOMEM;
        goto ret;
    }

    if (!m_attrs.empty ()) {
        if ((rc = attrs_json (&attrs_o)) < 0) {
            saved_errno = errno;
            json_decref (o);
            errno = saved_errno;
            goto ret;
        }
        if ((rc = json_object_set_new (o, "attributes", attrs_o)) == -1) {
            json_decref (o);
            errno = EINVAL;
            goto ret;
        }
    }
    *j_o = o;

ret:
    return rc;
}

int rv1_match_writers_t::emit (std::stringstream &out)
{
    int rc = 0;
    json_t *o = NULL;
    char *json_str = NULL;

    if (rlite.empty () || get_jgf ().empty ())
        goto ret;
    if ((rc = emit_json (&o)) < 0)
        goto ret;
    if (!(json_str = json_dumps (o, JSON_INDENT (0)))) {
        json_decref (o);
        o = NULL;
        rc = -1;
        errno = ENOMEM;
        goto ret;
    }
    out << json_str << std::endl;
    free (json_str);
    json_decref (o);

ret:
    return rc;
}

int rv1_match_writers_t::emit_vtx (const std::string &prefix,
                                   const resource_graph_t &g,
                                   const vtx_t &u,
                                   unsigned int needs,
                                   const std::map<std::string, std::string> &agfilter_data,
                                   bool exclusive,
                                   bool excl_parent)
{
    int rc = 0;
    if ((rc = rlite.emit_vtx (prefix, g, u, needs, agfilter_data, exclusive, excl_parent)) == 0)
        rc = get_jgf ().emit_vtx (prefix, g, u, needs, agfilter_data, exclusive, excl_parent);
    return rc;
}

int rv1_match_writers_t::emit_edg (const std::string &prefix,
                                   const resource_graph_t &g,
                                   const edg_t &e,
                                   bool excl_parent)
{
    int rc = 0;
    if ((rc = rlite.emit_edg (prefix, g, e, excl_parent)) == 0)
        rc = get_jgf ().emit_edg (prefix, g, e, excl_parent);
    return rc;
}

int rv1_match_writers_t::emit_tm (int64_t start_tm, int64_t end_tm)
{
    m_starttime = start_tm;
    m_expiration = end_tm;
    return 0;
}

int rv1_match_writers_t::emit_attrs (const std::string &k, const std::string &v)
{
    m_attrs[k] = v;
    return 0;
}

int rv1_match_writers_t::emit_slots (const std::vector<task_slot_t> &slots)
{
    return rlite.emit_slots (slots);
}

int rv1_match_writers_t::finish_slots ()
{
    return rlite.finish_slots ();
}

void rv1_match_writers_t::reset_slots ()
{
    rlite.reset_slots ();
    m_nslots = 0;
}

int rv1_match_writers_t::emit_nslots (int64_t nslots)
{
    if (nslots < 0 || nslots > INT_MAX) {
        errno = EINVAL;
        return -1;
    }
    m_nslots = nslots;
    return 0;
}

jgf_match_writers_t &rv1_match_writers_t::get_jgf ()
{
    return jgf_writer;
}

////////////////////////////////////////////////////////////////////////////////
// RV1 Nosched Writers Class Method Definitions
////////////////////////////////////////////////////////////////////////////////

bool rv1_nosched_match_writers_t::empty ()
{
    return rlite.empty ();
}

int rv1_nosched_match_writers_t::emit_json (json_t **j_o, json_t **aux)
{
    int rc = 0;
    json_t *rlite_o = NULL;
    json_t *rlite_aux_o = nullptr;
    bool slots_present = false;
    int64_t nslots = 0;

    if (rlite.empty ()) {
        reset_slots ();
        goto ret;
    }
    // Read before rlite.emit_json () resets the slot state
    slots_present = rlite.slots_present ();
    if ((rc = writer_nslots (slots_present, rlite.nslots (), m_nslots, nslots)) < 0) {
        reset_slots ();
        goto ret;
    }
    m_nslots = 0;
    if ((rc = rlite.emit_json (&rlite_o, &rlite_aux_o)) < 0)
        goto ret;
    if (json_object_get (rlite_aux_o, "properties")) {
        if (!(*j_o = json_pack ("{s:i s:{s:o s:O s:O s:I s:I}}",
                                "version",
                                1,
                                "execution",
                                "R_lite",
                                rlite_o,
                                "nodelist",
                                json_object_get (rlite_aux_o, "nodelist"),
                                "properties",
                                json_object_get (rlite_aux_o, "properties"),
                                "starttime",
                                m_starttime,
                                "expiration",
                                m_expiration))) {
            json_decref (rlite_o);
            json_decref (rlite_aux_o);
            rc = -1;
            errno = EINVAL;
            goto ret;
        }
    } else {
        if (!(*j_o = json_pack ("{s:i s:{s:o s:O s:I s:I}}",
                                "version",
                                1,
                                "execution",
                                "R_lite",
                                rlite_o,
                                "nodelist",
                                json_object_get (rlite_aux_o, "nodelist"),
                                "starttime",
                                m_starttime,
                                "expiration",
                                m_expiration))) {
            json_decref (rlite_o);
            json_decref (rlite_aux_o);
            rc = -1;
            errno = EINVAL;
            goto ret;
        }
    }

    json_decref (rlite_aux_o);

    if (nslots > 0
        && json_object_set_new (json_object_get (*j_o, "execution"),
                                "nslots",
                                json_integer (nslots))
               < 0) {
        json_decref (*j_o);
        *j_o = NULL;
        rc = -1;
        errno = ENOMEM;
        goto ret;
    }

ret:
    return rc;
}

int rv1_nosched_match_writers_t::emit (std::stringstream &out)
{
    int rc = 0;
    json_t *o = NULL;
    char *json_str = NULL;

    if (rlite.empty ())
        goto ret;
    if ((rc = emit_json (&o)) < 0)
        goto ret;
    if (!(json_str = json_dumps (o, JSON_INDENT (0)))) {
        json_decref (o);
        o = NULL;
        rc = -1;
        errno = ENOMEM;
        goto ret;
    }
    out << json_str << std::endl;
    free (json_str);
    json_decref (o);

ret:
    return rc;
}

int rv1_nosched_match_writers_t::emit_vtx (const std::string &prefix,
                                           const resource_graph_t &g,
                                           const vtx_t &u,
                                           unsigned int needs,
                                           const std::map<std::string, std::string> &agfilter_data,
                                           bool exclusive,
                                           bool excl_parent)
{
    return rlite.emit_vtx (prefix, g, u, needs, agfilter_data, exclusive, excl_parent);
}

int rv1_nosched_match_writers_t::emit_slots (const std::vector<task_slot_t> &slots)
{
    return rlite.emit_slots (slots);
}

int rv1_nosched_match_writers_t::finish_slots ()
{
    return rlite.finish_slots ();
}

void rv1_nosched_match_writers_t::reset_slots ()
{
    rlite.reset_slots ();
    m_nslots = 0;
}

int rv1_nosched_match_writers_t::emit_nslots (int64_t nslots)
{
    if (nslots < 0 || nslots > INT_MAX) {
        errno = EINVAL;
        return -1;
    }
    m_nslots = nslots;
    return 0;
}

int rv1_nosched_match_writers_t::emit_tm (int64_t start_tm, int64_t end_tm)
{
    m_starttime = start_tm;
    m_expiration = end_tm;
    return 0;
}

////////////////////////////////////////////////////////////////////////////////
// RV1 Nosched Writers Class Method Definitions
////////////////////////////////////////////////////////////////////////////////

jgf_match_writers_t &rv1_shorthand_match_writers_t::get_jgf ()
{
    return jgf_writer;
}

////////////////////////////////////////////////////////////////////////////////
// PRETTY Simple Writers Class Public Method Definitions
////////////////////////////////////////////////////////////////////////////////

bool pretty_sim_match_writers_t::empty ()
{
    bool empty = true;
    for (auto &s : m_out) {
        if (!s.empty ()) {
            empty = false;
            break;
        }
    }
    return empty;
}

int pretty_sim_match_writers_t::emit_json (json_t **j_o, json_t **aux)
{
    json_t *o = NULL;
    std::string str = "";

    for (auto &s : m_out)
        str += s;
    m_out.clear ();
    if (!str.empty ()) {
        if (!(o = json_string (str.c_str ()))) {
            errno = ENOMEM;
            return -1;
        }
    }
    *j_o = o;
    return 0;
}

int pretty_sim_match_writers_t::emit (std::stringstream &out)
{
    for (auto &s : m_out)
        out << s;
    m_out.clear ();
    return 0;
}

int pretty_sim_match_writers_t::emit_vtx (const std::string &prefix,
                                          const resource_graph_t &g,
                                          const vtx_t &u,
                                          unsigned int needs,
                                          const std::map<std::string, std::string> &agfilter_data,
                                          bool exclusive,
                                          bool)
{
    std::stringstream out;
    std::string mode = (exclusive) ? "exclusive" : "shared";
    out << prefix << g[u].name << "[" << needs << ":" << mode << "]" << std::endl;
    m_out.push_front (out.str ());
    return 0;
}

////////////////////////////////////////////////////////////////////////////////
// Match Writers Factory Class Method Definitions
////////////////////////////////////////////////////////////////////////////////

std::shared_ptr<match_writers_t> match_writers_factory_t::create (match_format_t f)
{
    std::shared_ptr<match_writers_t> w = nullptr;

    try {
        switch (f) {
            case match_format_t::SIMPLE:
                w = std::make_shared<sim_match_writers_t> ();
                break;
            case match_format_t::JGF:
                w = std::make_shared<jgf_match_writers_t> ();
                break;
            case match_format_t::JGF_SHORTHAND:
                w = std::make_shared<jgf_shorthand_match_writers_t> ();
                break;
            case match_format_t::RLITE:
                w = std::make_shared<rlite_match_writers_t> ();
                break;
            case match_format_t::RV1_NOSCHED:
                w = std::make_shared<rv1_nosched_match_writers_t> ();
                break;
            case match_format_t::RV1_SHORTHAND:
                w = std::make_shared<rv1_shorthand_match_writers_t> ();
                break;
            case match_format_t::PRETTY_SIMPLE:
                w = std::make_shared<pretty_sim_match_writers_t> ();
                break;
            case match_format_t::RV1:
            default:
                w = std::make_shared<rv1_match_writers_t> ();
                break;
        }
    } catch (std::bad_alloc &e) {
        errno = ENOMEM;
        w = nullptr;
    }

    return w;
}

match_format_t match_writers_factory_t::get_writers_type (const std::string &n)
{
    match_format_t format = match_format_t::SIMPLE;
    if (n == "jgf")
        format = match_format_t::JGF;
    else if (n == "jgf_shorthand")
        format = match_format_t::JGF_SHORTHAND;
    else if (n == "rlite")
        format = match_format_t::RLITE;
    else if (n == "rv1")
        format = match_format_t::RV1;
    else if (n == "rv1_nosched")
        format = match_format_t::RV1_NOSCHED;
    else if (n == "rv1_shorthand")
        format = match_format_t::RV1_SHORTHAND;
    else if (n == "pretty_simple")
        format = match_format_t::PRETTY_SIMPLE;
    return format;
}

bool known_match_format (const std::string &format)
{
    return (format == "simple" || format == "jgf" || format == "jgf_shorthand" || format == "rlite"
            || format == "rv1" || format == "rv1_nosched" || format == "rv1_shorthand"
            || format == "pretty_simple");
}

}  // namespace resource_model
}  // namespace Flux

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */
