/// @file
/// Internal: conversion between the model's kept material (comments and
/// Unrecognized forms) and S-expression nodes.
#pragma once

#include <string>
#include <utility>
#include <variant>

#include "Detail/SExpression.hpp"
#include "QiCad/Drawing.hpp"
#include "QiCad/Unrecognized.hpp"

namespace qicad {

    /// The form kept, and its name.
    struct Unrecognized::Form {
        sexpr::Node node;
        std::string name;
    };

}  // namespace qicad

namespace qicad::detail {

    /// Reaches the form an Unrecognized keeps.
    struct UnrecognizedAccess {
        /// Keep a form (an atom or a list; not a comment).
        [[nodiscard]] static Unrecognized make(sexpr::Node node) {
            std::string name = node.isList() ? node.list().head : node.isAtom() ? node.atom().value : std::string();
            return Unrecognized(std::make_shared<const Unrecognized::Form>(Unrecognized::Form{std::move(node), std::move(name)}));
        }

        /// The form `u` keeps.
        [[nodiscard]] static const sexpr::Node& node(const Unrecognized& u) noexcept { return u._form->node; }
    };

    /// `node` kept as it is.
    [[nodiscard]] inline Unrecognized unrecognized(sexpr::Node node) {
        return UnrecognizedAccess::make(std::move(node));
    }

    /// The form `u` keeps.
    [[nodiscard]] inline const sexpr::Node& nodeOf(const Unrecognized& u) noexcept {
        return UnrecognizedAccess::node(u);
    }

    /// `c` as a node.
    [[nodiscard]] inline sexpr::Node nodeOf(const Comment& c) {
        return sexpr::Node(sexpr::Comment{c.text, {}});
    }

    /// A comment node as a Comment; any other node as an Unrecognized form.
    [[nodiscard]] inline ExtraItem keep(sexpr::Node node) {
        if (node.isComment()) {
            return Comment{node.comment().text};
        }
        return unrecognized(std::move(node));
    }

}  // namespace qicad::detail
