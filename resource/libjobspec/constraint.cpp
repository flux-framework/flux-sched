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
#include <charconv>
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

// Numeric comparison against the value of a named property (RFC 31).
// Each operator (lt/le/gt/ge/eq/ne) takes one {property, value} object;
// a resource with no value for the property does not match.
class ComparisonConstraint : public Constraint {
   public:
    ComparisonConstraint (const std::string &, const YAML::Node &);
    ComparisonConstraint () = default;
    ~ComparisonConstraint () = default;

    static bool is_comparison_operator (const std::string &op);

   private:
    enum class comp_op_t { LT, LE, GT, GE, EQ, NE };
    std::string property;
    comp_op_t op = comp_op_t::LT;
    double target = 0.;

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
    else if (ComparisonConstraint::is_comparison_operator (operation))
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

bool ComparisonConstraint::is_comparison_operator (const std::string &op)
{
    return op == "lt" || op == "le" || op == "gt" || op == "ge" || op == "eq"
           || op == "ne";
}

ComparisonConstraint::ComparisonConstraint (const std::string &operation, const YAML::Node &vals)
{
    if (operation == "lt")
        op = comp_op_t::LT;
    else if (operation == "le")
        op = comp_op_t::LE;
    else if (operation == "gt")
        op = comp_op_t::GT;
    else if (operation == "ge")
        op = comp_op_t::GE;
    else if (operation == "eq")
        op = comp_op_t::EQ;
    else if (operation == "ne")
        op = comp_op_t::NE;

    if (vals.size () != 1)
        throw parse_error (
            vals,
            ("comparison operator '" + operation
             + "' SHALL list exactly one conforming object")
                .c_str ());

    const YAML::Node &obj = vals[0];
    if (!obj.IsMap ())
        throw parse_error (
            vals,
            ("comparison operator '" + operation
             + "' SHALL list exactly one conforming object")
                .c_str ());
    if (obj.size () != 2 || !obj["property"] || !obj["value"])
        throw parse_error (
            vals,
            ("comparison operator '" + operation
             + "' SHALL list exactly one conforming object")
                .c_str ());

    if (!obj["property"].IsScalar () || !obj["value"].IsScalar ())
        throw parse_error (vals, "comparison value SHALL be a JSON number");

    property = obj["property"].as<std::string> ();
    if (property.empty ()
        || property.find_first_of ("!&\'\"^`|()<>=") != std::string::npos)
        throw parse_error (vals, ("invalid character in property '" + property + "'").c_str ());

    {
        std::string s = obj["value"].Scalar ();
        auto [ptr, ec] = std::from_chars (s.data (), s.data () + s.size (), target);
        if (ec != std::errc {} || ptr != s.data () + s.size () || !std::isfinite (target))
            throw parse_error (vals, "comparison value SHALL be a JSON number");
    }
}

bool ComparisonConstraint::match (const Flux::resource_model::resource_t &r) const
{
    auto it = r.properties.find (property);
    if (it == r.properties.end ())
        return false;

    double value;
    auto [ptr, ec] = std::from_chars (
        it->second.data (), it->second.data () + it->second.size (), value);
    if (ec != std::errc {} || ptr != it->second.data () + it->second.size ())
        return false;
    if (!std::isfinite (value))
        return false;

    switch (op) {
        case comp_op_t::LT:
            return value < target;
        case comp_op_t::LE:
            return value <= target;
        case comp_op_t::GT:
            return value > target;
        case comp_op_t::GE:
            return value >= target;
        case comp_op_t::EQ:
            return value == target;
        case comp_op_t::NE:
            return value != target;
    }
    return false;
}

YAML::Node ComparisonConstraint::as_yaml () const
{
    YAML::Node node;
    YAML::Node obj;
    obj["property"] = property;
    obj["value"] = target;
    std::string op_str;
    switch (op) {
        case comp_op_t::LT: op_str = "lt"; break;
        case comp_op_t::LE: op_str = "le"; break;
        case comp_op_t::GT: op_str = "gt"; break;
        case comp_op_t::GE: op_str = "ge"; break;
        case comp_op_t::EQ: op_str = "eq"; break;
        case comp_op_t::NE: op_str = "ne"; break;
    }
    node[op_str].push_back (obj);
    return node;
}
