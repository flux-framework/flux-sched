/*****************************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

#ifndef RFC20_SLOTS_HPP
#define RFC20_SLOTS_HPP

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

extern "C" {
#include <jansson.h>
}

namespace Flux {
namespace resource_model {

/*! RFC 20 task slot groups of an R being replayed, e.g. for a job
 *  allocated before the scheduler was reloaded. They are owned
 *  independently of the reader input so that replay output keeps the
 *  task placement the scheduler originally chose.
 */
struct replay_slots_t {
    bool present = false;     //!< R_lite entries have slots
    bool has_nslots = false;  //!< execution.nslots is present
    int64_t nslots = 0;       //!< total task slots
    //! one record per (rank, group). Types are kept as strings, so that
    //! parsing never interns resource types that are not in the graph.
    struct group_t {
        int64_t rank = -1;
        std::string label;
        int64_t count = 1;
        std::map<std::string, std::vector<int64_t>> ids;
    };
    std::vector<group_t> groups;
    //! allocated children of each rank from the R_lite entries
    std::map<int64_t, std::map<std::string, std::set<int64_t>>> children;
};

/*! Parse and validate the RFC 20 slots of R (a parsed R object).
 *  Absent slots leave rs.present false and succeed. Validation does not
 *  depend on a jobspec: slots must be on every entry or none, counts
 *  positive and dividing each type, groups disjoint subsets of children,
 *  and nslots, if present, equal to the sum of counts over ranks.
 *
 *  \return 0 on success, -1 on error with errno = EINVAL and err set.
 */
int replay_slots_parse (json_t *R, replay_slots_t &rs, std::string &err);

/*! Same as above for an R string. A string that is not RFC 20 R (e.g.
 *  bare JGF) has no slots and succeeds.
 */
int replay_slots_parse (const std::string &R, replay_slots_t &rs, std::string &err);

/*! Make the replay output R_out keep the task placement of the input R.
 *
 *  If R_in has slots or nslots, check that the allocated core and gpu
 *  children of each rank in R_out equal those of R_in, independent of
 *  compression and order, then replace the R_lite of R_out with the
 *  validated original R_lite (its groups and partition) and copy nslots.
 *  Output without an execution section (e.g. JGF) is returned unchanged.
 *  Input without slots or nslots returns R_out unchanged.
 *
 *  \return 0 on success with the result in R_final; -1 with errno set
 *          (EPROTO if the reconstructed resources disagree) and err set.
 */
int replay_slots_apply (const replay_slots_t &rs,
                        const std::string &R_in,
                        const std::string &R_out,
                        std::string &R_final,
                        std::string &err);

}  // namespace resource_model
}  // namespace Flux

#endif  // RFC20_SLOTS_HPP

/*
 * vi:tabstop=4 shiftwidth=4 expandtab
 */
