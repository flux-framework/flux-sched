/*****************************************************************************\
 * Copyright 2014 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

#ifndef MATCH_WRITERS_HPP
#define MATCH_WRITERS_HPP

#include <memory>
#include <string>
#include <sstream>
#include <set>
#include <map>
#include <vector>
#include <utility>

extern "C" {
#include <jansson.h>
}

#include "resource/schema/resource_data.hpp"
#include "resource/schema/resource_graph.hpp"

namespace Flux {
namespace resource_model {

enum class match_format_t {
    SIMPLE,
    JGF,
    JGF_SHORTHAND,
    RLITE,
    RV1,
    RV1_NOSCHED,
    RV1_SHORTHAND,
    PRETTY_SIMPLE
};

/*! An RFC 20 task slot group on one execution target: `count` task slots
 *  with label `label` whose resources are `ids` (logical IDs per type,
 *  sorted). The traverser produces one group with count 1 per selected
 *  task slot.
 */
struct task_slot_t {
    int64_t rank = -1;
    std::string label;
    int64_t count = 1;
    std::map<resource_type_t, std::vector<int64_t>> ids;
};

/*! Base match writers class for a matched resource set
 */
class match_writers_t {
   public:
    virtual ~match_writers_t ()
    {
    }
    virtual bool empty () = 0;
    virtual int emit_json (json_t **o, json_t **aux = nullptr) = 0;
    virtual int emit (std::stringstream &out) = 0;
    virtual int emit_vtx (const std::string &prefix,
                          const resource_graph_t &g,
                          const vtx_t &u,
                          unsigned int needs,
                          const std::map<std::string, std::string> &agfilter_data,
                          bool exclusive,
                          bool excl_parent) = 0;
    virtual int emit_edg (const std::string &prefix,
                          const resource_graph_t &g,
                          const edg_t &e,
                          bool excl_parent)
    {
        return 0;
    }
    virtual int emit_tm (int64_t starttime, int64_t expiration)
    {
        return 0;
    }
    virtual int emit_attrs (const std::string &k, const std::string &v)
    {
        return 0;
    }
    /*! Supply the complete RFC 20 task slot groups of the allocation being
     *  emitted, before its vertices are emitted. Writers without execution
     *  metadata ignore them.
     */
    virtual int emit_slots (const std::vector<task_slot_t> &slots)
    {
        return 0;
    }
    /*! After all vertices were emitted, check that the slot groups agree
     *  with the emitted resources. Returns -1 with errno set otherwise.
     */
    virtual int finish_slots ()
    {
        return 0;
    }
    //! Discard any slot groups and nslots supplied for the current operation
    virtual void reset_slots ()
    {
    }
    /*! Supply the number of task slots of the allocation being emitted
     *  (RFC 20 nslots), before its vertices are emitted. 0 means none.
     *  Writers without execution metadata ignore it.
     */
    virtual int emit_nslots (int64_t nslots)
    {
        return 0;
    }
    int compress_ids (std::stringstream &o, const std::vector<int64_t> &ids);
    int compress_hosts (const std::vector<std::string> &hosts,
                        const char *hostlist_init,
                        char **hostlist);
};

/*! Simple match writers class for a matched resource set
 */
class sim_match_writers_t : public match_writers_t {
   public:
    virtual ~sim_match_writers_t ()
    {
    }
    bool empty () override;
    int emit_json (json_t **o, json_t **aux = nullptr) override;
    int emit (std::stringstream &out) override;
    int emit_vtx (const std::string &prefix,
                  const resource_graph_t &g,
                  const vtx_t &u,
                  unsigned int needs,
                  const std::map<std::string, std::string> &agfilter_data,
                  bool exclusive,
                  bool) override;

   private:
    std::stringstream m_out;
};

template<typename T>
concept associative_cstr_key = requires (T h, std::string s) {
    { h.begin () };
    { h.end () };
    { h.begin ()->first.c_str () } -> std::convertible_to<const char *>;
    { h.begin ()->second.c_str () } -> std::convertible_to<const char *>;
};

/*! JGF match writers class for a matched resource set
 */
class jgf_match_writers_t : public match_writers_t {
   public:
    jgf_match_writers_t ();
    jgf_match_writers_t (const jgf_match_writers_t &w);
    jgf_match_writers_t &operator= (const jgf_match_writers_t &w);
    virtual ~jgf_match_writers_t ();

    bool empty () override;
    int emit_json (json_t **o, json_t **aux = nullptr) override;
    int emit (std::stringstream &out) override;
    int emit_vtx (const std::string &prefix,
                  const resource_graph_t &g,
                  const vtx_t &u,
                  unsigned int needs,
                  const std::map<std::string, std::string> &agfilter_data,
                  bool exclusive,
                  bool excl_parent) override;
    int emit_edg (const std::string &prefix,
                  const resource_graph_t &g,
                  const edg_t &e,
                  bool excl_parent) override;

   protected:
    virtual const char *get_uri ();

   private:
    json_t *emit_vtx_base (const resource_graph_t &g,
                           const vtx_t &u,
                           unsigned int needs,
                           bool exclusive);
    int emit_vtx_prop (json_t *o,
                       const resource_graph_t &g,
                       const vtx_t &u,
                       unsigned int needs,
                       bool exclusive);
    int emit_vtx_path (json_t *o,
                       const resource_graph_t &g,
                       const vtx_t &u,
                       unsigned int needs,
                       bool exclusive);

    int map2json (json_t *o, associative_cstr_key auto const &mp, const char *key)
    {
        int rc = 0;
        if (!mp.empty ()) {
            json_t *p = NULL;
            if (!(p = json_object ())) {
                rc = -1;
                errno = ENOMEM;
                goto out;
            }
            for (auto &kv : mp) {
                json_t *vo = NULL;
                if (!(vo = json_string (kv.second.c_str ()))) {
                    json_decref (p);
                    rc = -1;
                    errno = ENOMEM;
                    goto out;
                }
                if ((rc = json_object_set_new (p, kv.first.c_str (), vo)) == -1) {
                    json_decref (p);
                    errno = ENOMEM;
                    goto out;
                }
            }
            if ((rc = json_object_set_new (o, key, p)) == -1) {
                errno = ENOMEM;
                goto out;
            }
        }

    out:
        return rc;
    }

    int emit_edg_meta (json_t *o, const resource_graph_t &g, const edg_t &e);
    int alloc_json_arrays ();
    int check_array_sizes ();

    json_t *m_vout = NULL;
    json_t *m_eout = NULL;
};

/*! JGF_shorthand match writers class for a matched resource set
 */
class jgf_shorthand_match_writers_t : public jgf_match_writers_t {
   public:
    jgf_shorthand_match_writers_t () = default;
    jgf_shorthand_match_writers_t (const jgf_shorthand_match_writers_t &w) = default;
    jgf_shorthand_match_writers_t &operator= (const jgf_shorthand_match_writers_t &w);

    int emit_vtx (const std::string &prefix,
                  const resource_graph_t &g,
                  const vtx_t &u,
                  unsigned int needs,
                  const std::map<std::string, std::string> &agfilter_data,
                  bool exclusive,
                  bool excl_parent) override;
    int emit_edg (const std::string &prefix,
                  const resource_graph_t &g,
                  const edg_t &e,
                  bool excl_parent) override;

   private:
    const char *get_uri () override;

    bool m_complete = true;
    const std::string m_uri = "fluxion:jgf_shorthand";
};

/*! RLITE match writers class for a matched resource set
 */
class rlite_match_writers_t : public match_writers_t {
   public:
    rlite_match_writers_t ();
    rlite_match_writers_t (const rlite_match_writers_t &w);
    rlite_match_writers_t &operator= (const rlite_match_writers_t &w);
    virtual ~rlite_match_writers_t ();

    bool empty () override;
    int emit_json (json_t **o, json_t **aux = nullptr) override;
    virtual int emit (std::stringstream &out, bool newline);
    int emit (std::stringstream &out) override;
    int emit_vtx (const std::string &prefix,
                  const resource_graph_t &g,
                  const vtx_t &u,
                  unsigned int needs,
                  const std::map<std::string, std::string> &agfilter_data,
                  bool exclusive,
                  bool excl_parent) override;
    int emit_slots (const std::vector<task_slot_t> &slots) override;
    int finish_slots () override;
    void reset_slots () override;
    //! True if the current operation has slot groups to emit
    bool slots_present () const;
    //! Total task slots of the current operation (RFC 20 nslots)
    int64_t nslots () const;

   private:
    class rank_host_t {
       public:
        int64_t rank;
        std::string host;
    };
    bool m_reducer_set ();
    int emit_gatherer (const resource_graph_t &g, const vtx_t &u);
    int get_gatherer_children (std::string &children);
    int fill (json_t *rlite_array, json_t *host_array, json_t *props);
    int fill_hosts (std::vector<std::string> &hosts, json_t *host_array);
    int get_gatherer_slots (int64_t rank, std::string &slots);

    std::map<resource_type_t, std::vector<int64_t>> m_reducer;
    //! keyed by the (children, slots) signatures of each execution target;
    //! the slots signature is empty when no slot groups are emitted
    std::map<std::pair<std::string, std::string>, std::vector<rank_host_t>> m_gl_gatherer;
    //! RFC 20 slot groups of the current operation by rank
    bool m_slots_present = false;
    bool m_slots_error = false;
    int64_t m_nslots = 0;
    std::map<int64_t, std::vector<task_slot_t>> m_slots;
    std::set<int64_t> m_slots_emitted;  //!< ranks whose groups were emitted
    std::map<std::string, std::vector<int64_t>> m_gl_prop_gatherer;
    std::set<resource_type_t> m_gatherer;
};

/*! R Version 1 match writers class for a matched resource set
 */
class rv1_match_writers_t : public match_writers_t {
   public:
    bool empty () override;
    int emit_json (json_t **o, json_t **aux = nullptr) override;
    int emit (std::stringstream &out) override;
    int emit_vtx (const std::string &prefix,
                  const resource_graph_t &g,
                  const vtx_t &u,
                  unsigned int needs,
                  const std::map<std::string, std::string> &agfilter_data,
                  bool exclusive,
                  bool excl_parent) override;
    int emit_edg (const std::string &prefix,
                  const resource_graph_t &g,
                  const edg_t &e,
                  bool excl_parent) override;
    virtual int emit_tm (int64_t start_tm, int64_t end_tm);
    virtual int emit_attrs (const std::string &k, const std::string &v);
    int emit_slots (const std::vector<task_slot_t> &slots) override;
    int finish_slots () override;
    void reset_slots () override;
    int emit_nslots (int64_t nslots) override;

   protected:
    virtual jgf_match_writers_t &get_jgf ();

   private:
    int attrs_json (json_t **o);

    rlite_match_writers_t rlite;
    int64_t m_starttime = 0;
    int64_t m_expiration = 0;
    int64_t m_nslots = 0;
    std::map<std::string, std::string> m_attrs;
    jgf_match_writers_t jgf_writer;
};

/*! R Version 1 with no "scheduling" key match writers class
 */
class rv1_nosched_match_writers_t : public match_writers_t {
   public:
    bool empty () override;
    int emit_json (json_t **o, json_t **aux = nullptr) override;
    int emit (std::stringstream &out) override;
    int emit_vtx (const std::string &prefix,
                  const resource_graph_t &g,
                  const vtx_t &u,
                  unsigned int needs,
                  const std::map<std::string, std::string> &agfilter_data,
                  bool exclusive,
                  bool excl_parent) override;
    virtual int emit_tm (int64_t start_tm, int64_t end_tm);
    int emit_slots (const std::vector<task_slot_t> &slots) override;
    int finish_slots () override;
    void reset_slots () override;
    int emit_nslots (int64_t nslots) override;

   private:
    rlite_match_writers_t rlite;
    int64_t m_starttime = 0;
    int64_t m_expiration = 0;
    int64_t m_nslots = 0;
};

/*! R Version 1 with JGF shorthand writer
 */
class rv1_shorthand_match_writers_t : public rv1_match_writers_t {
   protected:
    jgf_match_writers_t &get_jgf () override;

   private:
    jgf_shorthand_match_writers_t jgf_writer;
};

/*! Human-friendly simple match writers class for a matched resource set
 */
class pretty_sim_match_writers_t : public match_writers_t {
   public:
    bool empty () override;
    int emit_json (json_t **o, json_t **aux = nullptr) override;
    int emit (std::stringstream &out) override;
    int emit_vtx (const std::string &prefix,
                  const resource_graph_t &g,
                  const vtx_t &u,
                  unsigned int needs,
                  const std::map<std::string, std::string> &agfilter_data,
                  bool exclusive,
                  bool excl_parent) override;

   private:
    std::list<std::string> m_out;
};

/*! Match writer factory-method class
 */
class match_writers_factory_t {
   public:
    static match_format_t get_writers_type (const std::string &n);
    static std::shared_ptr<match_writers_t> create (match_format_t f);
};

bool known_match_format (const std::string &format);

}  // namespace resource_model
}  // namespace Flux

#endif  // MATCH_WRITERS_HPP

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */
