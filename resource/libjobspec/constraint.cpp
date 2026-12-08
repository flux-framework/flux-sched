/*****************************************************************************\
 * Copyright 2023 Lawrence Livermore National Security, LLC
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
}

#include <cerrno>
#include <cstdlib>
#include <iostream>
#include <string>

#include "jobspec.hpp"
#include "constraint.hpp"
#include "hostlist_constraint.hpp"
#include "rank_constraint.hpp"

using namespace Flux::Jobspec;

// Derived Constraint classes:
//
class PropertyConstraint : public Constraint {
   public:
    PropertyConstraint (const YAML::Node &);
    PropertyConstraint ();
    ~PropertyConstraint () = default;

   private:
    std::vector<std::string> values;

   public:
    virtual bool match (const Flux::resource_model::resource_t &resource) const;
    virtual YAML::Node as_yaml () const;
};

class ConditionalConstraint : public Constraint {
   public:
    ConditionalConstraint (std::string &, const YAML::Node &);
    ConditionalConstraint () = default;
    ~ConditionalConstraint () {};

   private:
    std::string op;
    std::vector<std::unique_ptr<Constraint>> values;

   public:
    virtual bool match (const Flux::resource_model::resource_t &resource) const;
    bool match_and (const Flux::resource_model::resource_t &resource) const;
    bool match_or (const Flux::resource_model::resource_t &resource) const;

    virtual YAML::Node as_yaml () const;
};

// Numeric comparison against a named resource attribute, following the
// RFC 43 convention: the attribute name is the constraint operator and the
// single value is a comparison-prefixed string, e.g. { "power": [ "<400" ] }.
// A resource with no value for the attribute does not match.
class ComparisonConstraint : public Constraint {
   public:
    ComparisonConstraint (const std::string &, const YAML::Node &);
    ComparisonConstraint () = default;
    ~ComparisonConstraint () = default;

    static bool is_comparison (const YAML::Node &operands);

   private:
    enum class comp_op_t { GTE, LTE, GT, LT };
    std::string attribute;
    comp_op_t op = comp_op_t::LT;
    double target = 0.;
    std::string raw;

   public:
    virtual bool match (const Flux::resource_model::resource_t &resource) const;
    virtual YAML::Node as_yaml () const;
};

std::unique_ptr<Constraint> Flux::Jobspec::constraint_parser (const YAML::Node &constraint)
{
    YAML::const_iterator it;
    YAML::Node operands;

    if (!constraint.IsMap ())
        throw parse_error (constraint, "constraint is not a mapping");
    if (constraint.size () > 1)
        throw parse_error (constraint, "constraint map may not contain > 1 operation");
    if (constraint.size () == 0)
        return std::unique_ptr<Constraint> (new Constraint ());

    it = constraint.begin ();
    std::string operation = it->first.as<std::string> ();
    operands = it->second;

    if (!operands.IsSequence ()) {
        std::string msg = operation + " operator value must be an array";
        throw parse_error (operands, msg.c_str ());
    }

    if (operation == "properties")
        return std::unique_ptr<PropertyConstraint> (new PropertyConstraint (operands));
    else if (operation == "hostlist")
        return std::unique_ptr<HostlistConstraint> (new HostlistConstraint (operands));
    else if (operation == "ranks")
        return std::unique_ptr<RankConstraint> (new RankConstraint (operands));
    else if (operation == "and" || operation == "or" || operation == "not")
        return std::unique_ptr<ConditionalConstraint> (
            new ConditionalConstraint (operation, operands));
    else if (ComparisonConstraint::is_comparison (operands))
        return std::unique_ptr<ComparisonConstraint> (
            new ComparisonConstraint (operation, operands));

    std::string msg = "unknown constraint operator: " + operation;
    throw parse_error (constraint, msg.c_str ());
}

// base Constraint implementation
//

// Base Constraint returns an empty map
YAML::Node Constraint::as_yaml () const
{
    return YAML::Node (YAML::NodeType::Map);
}

// Base Constraint always matches
bool Constraint::match (const Flux::resource_model::resource_t &r) const
{
    return true;
}

// PropertyConstraint implementation
//

PropertyConstraint::PropertyConstraint (const YAML::Node &properties)
{
    for (auto &&property : properties) {
        // YAML::Node::as<std:string> will work on a non-string YAML node.
        //  use Tag() instead to determine if the scalar is a quoted string,
        //   in which case "!" is returned.
        //
        //  Ref: https://yaml.org/spec/1.2-old/spec.html#id2804923
        if (!property.IsScalar () || property.Tag () != "!")
            throw parse_error (properties, "non-string property specified");

        std::string prop = property.as<std::string> ();
        if (prop[0] == '^')
            prop = prop.substr (1);
        if (prop.find_first_of ("!&\'\"^`|()") != std::string::npos) {
            std::string errmsg = property.as<std::string> () + " is invalid";
            throw parse_error (properties, errmsg.c_str ());
        }
        values.push_back (property.as<std::string> ());
    }
}

bool PropertyConstraint::match (const Flux::resource_model::resource_t &r) const
{
    for (auto &&value : values) {
        std::string property = value;
        bool negate = false;

        if (property[0] == '^') {
            negate = true;
            property = property.substr (1);
        }
        bool found = r.properties.find (property) != r.properties.end ();
        if (negate)
            found = !found;
        if (!found)
            return false;
    }
    return true;
}

YAML::Node PropertyConstraint::as_yaml () const
{
    YAML::Node node;
    for (auto &&property : values)
        node["properties"].push_back (property);
    return node;
}

// ConditionalConstraint implementation

ConditionalConstraint::ConditionalConstraint (std::string &operation, const YAML::Node &vals)
{
    op = operation;
    for (auto &&constraint : vals)
        values.emplace_back (constraint_parser (constraint));
}

bool ConditionalConstraint::match_and (const Flux::resource_model::resource_t &r) const
{
    for (auto &&constraint : values) {
        if (!constraint->match (r))
            return false;
    }
    return true;
}

bool ConditionalConstraint::match_or (const Flux::resource_model::resource_t &r) const
{
    for (auto &&constraint : values) {
        if (constraint->match (r))
            return true;
    }
    return false;
}

bool ConditionalConstraint::match (const Flux::resource_model::resource_t &r) const
{
    if (op == "and")
        return match_and (r);
    if (op == "or")
        return match_or (r);
    if (op == "not")
        return !match_and (r);
    return false;
}

YAML::Node ConditionalConstraint::as_yaml () const
{
    YAML::Node node;
    for (auto &&constraint : values)
        node[op].push_back (constraint->as_yaml ());
    return node;
}

// ComparisonConstraint implementation
//

// An operand list is treated as a comparison iff its first element is a scalar
// starting with a comparison operator prefix. Arity is checked by the
// constructor, so a misused comparison gets a specific error. This keeps
// misspelled known operators (e.g. "propertis") as hard parse errors.
bool ComparisonConstraint::is_comparison (const YAML::Node &operands)
{
    if (operands.size () == 0 || !operands[0].IsScalar ())
        return false;
    std::string v = operands[0].as<std::string> ();
    return !v.empty () && (v[0] == '<' || v[0] == '>');
}

ComparisonConstraint::ComparisonConstraint (const std::string &operation, const YAML::Node &vals)
{
    if (operation.find_first_of ("!&\'\"^`|()<>=") != std::string::npos)
        throw parse_error (vals, "invalid attribute name in comparison constraint");
    if (vals.size () != 1 || !vals[0].IsScalar ())
        throw parse_error (vals, "comparison constraint requires a single string value");

    attribute = operation;
    raw = vals[0].as<std::string> ();

    std::size_t off = 0;
    if (raw.rfind (">=", 0) == 0) {
        op = comp_op_t::GTE;
        off = 2;
    } else if (raw.rfind ("<=", 0) == 0) {
        op = comp_op_t::LTE;
        off = 2;
    } else if (raw.rfind (">", 0) == 0) {
        op = comp_op_t::GT;
        off = 1;
    } else if (raw.rfind ("<", 0) == 0) {
        op = comp_op_t::LT;
        off = 1;
    } else {
        throw parse_error (vals, "comparison operator (>, >=, <, <=) not specified");
    }

    std::string operand = raw.substr (off);
    char *endptr = nullptr;
    errno = 0;
    target = strtod (operand.c_str (), &endptr);
    if (errno != 0 || endptr == operand.c_str () || *endptr != '\0')
        throw parse_error (vals, "comparison value is not a number");
}

bool ComparisonConstraint::match (const Flux::resource_model::resource_t &r) const
{
    auto it = r.properties.find (attribute);
    if (it == r.properties.end ())
        return false;

    char *endptr = nullptr;
    errno = 0;
    double value = strtod (it->second.c_str (), &endptr);
    if (errno != 0 || endptr == it->second.c_str () || *endptr != '\0')
        return false;

    switch (op) {
        case comp_op_t::GTE:
            return value >= target;
        case comp_op_t::LTE:
            return value <= target;
        case comp_op_t::GT:
            return value > target;
        case comp_op_t::LT:
            return value < target;
    }
    return false;
}

YAML::Node ComparisonConstraint::as_yaml () const
{
    YAML::Node node;
    node[attribute].push_back (raw);
    return node;
}
