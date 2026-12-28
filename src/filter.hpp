// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace logx {

/// The columns a query uses. Each gets a slot, and only these are read from the file.
class Columns {
public:
    std::size_t slot(std::string_view name);
    const std::vector<std::string>& names() const { return names_; }

private:
    std::vector<std::string> names_;
};

/// A condition such as: status >= 500 and (path contains "/api" or not level = INFO)
///
/// Compared with a number, a column is read as a number, and anything else in it does
/// not match. Compared with other text, it is compared as text. != is the opposite of =.
class Filter {
public:
    /// Accepts everything.
    Filter() = default;
    /// Throws std::invalid_argument, with an explanation, if the condition is invalid.
    Filter(std::string_view condition, Columns& columns);

    bool matches(std::span<const std::string_view> fields) const {
        return root_ == nullptr || matches(*root_, fields);
    }
    /// Text that every matching record has in one of its columns; empty if none is known.
    const std::string& required_text() const { return required_; }

private:
    enum class Kind { both, either, negate, equal, less, less_equal, contains };
    struct Node {
        Kind kind{};
        std::unique_ptr<Node> left, right;
        std::size_t slot = 0;
        std::string text;
        double number = 0;
        bool numeric = false;
    };
    class Parser;

    static bool matches(const Node& node, std::span<const std::string_view> fields);
    void find_required(const Node& node);

    std::unique_ptr<Node> root_;
    std::string required_;
};

}  // namespace logx
