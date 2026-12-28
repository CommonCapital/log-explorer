// SPDX-License-Identifier: MIT
#include "filter.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "text.hpp"

namespace logx {

std::size_t Columns::slot(std::string_view name) {
    const auto found = std::find(names_.begin(), names_.end(), name);
    if (found != names_.end()) return static_cast<std::size_t>(found - names_.begin());
    names_.emplace_back(name);
    return names_.size() - 1;
}

class Filter::Parser {
public:
    Parser(std::string_view text, Columns& columns) : text_(text), columns_(columns) { advance(); }

    std::unique_ptr<Node> parse() {
        auto node = either(0);
        if (type_ != Type::end) fail("expected 'and' or 'or'");
        return node;
    }

private:
    enum class Type { word, quoted, symbol, end };

    [[noreturn]] void fail(const std::string& what) const {
        throw std::invalid_argument(
            "invalid condition: " + what +
            (type_ == Type::end ? " at the end" : " at '" + token_ + "'"));
    }

    void advance() {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t')) ++at_;
        token_.clear();
        if (at_ == text_.size()) {
            type_ = Type::end;
            return;
        }
        const char c = text_[at_];
        if (c == '"' || c == '\'' || c == '`') {
            type_ = c == '`' ? Type::word : Type::quoted;
            is_name_ = c == '`';
            for (++at_; at_ < text_.size() && text_[at_] != c; ++at_) {
                if (text_[at_] == '\\' && at_ + 1 < text_.size() &&
                    (text_[at_ + 1] == c || text_[at_ + 1] == '\\')) {
                    ++at_;
                }
                token_ += text_[at_];
            }
            if (at_ == text_.size()) fail("a quote is not closed");
            ++at_;
            return;
        }
        constexpr std::string_view symbols = "()=!<>";
        is_name_ = false;
        if (symbols.find(c) != std::string_view::npos) {
            type_ = Type::symbol;
            token_ = c;
            ++at_;
            if (c != '(' && c != ')' && at_ < text_.size() && text_[at_] == '=') {
                token_ += '=';
                ++at_;
            }
            return;
        }
        type_ = Type::word;
        while (at_ < text_.size() && text_[at_] != ' ' && text_[at_] != '\t' &&
               symbols.find(text_[at_]) == std::string_view::npos) {
            token_ += text_[at_++];
        }
    }

    bool keyword(std::string_view word) const {
        return type_ == Type::word && !is_name_ && token_.size() == word.size() &&
               std::equal(token_.begin(), token_.end(), word.begin(), [](char a, char b) {
                   return (a >= 'A' && a <= 'Z' ? static_cast<char>(a + 32) : a) == b;
               });
    }
    bool take_keyword(std::string_view word) {
        if (!keyword(word)) return false;
        advance();
        return true;
    }
    bool take_symbol(std::string_view symbol) {
        if (type_ != Type::symbol || token_ != symbol) return false;
        advance();
        return true;
    }

    static std::unique_ptr<Node> join(Kind kind, std::unique_ptr<Node> a, std::unique_ptr<Node> b) {
        auto node = std::make_unique<Node>();
        node->kind = kind;
        node->left = std::move(a);
        node->right = std::move(b);
        return node;
    }

    std::unique_ptr<Node> either(int depth) {
        auto node = both(depth);
        while (take_keyword("or")) node = join(Kind::either, std::move(node), both(depth));
        return node;
    }
    std::unique_ptr<Node> both(int depth) {
        auto node = single(depth);
        while (take_keyword("and")) node = join(Kind::both, std::move(node), single(depth));
        return node;
    }
    std::unique_ptr<Node> single(int depth) {
        if (depth > 100) fail("too many levels");
        if (take_keyword("not")) return join(Kind::negate, single(depth + 1), nullptr);
        if (take_symbol("(")) {
            auto node = either(depth + 1);
            if (!take_symbol(")")) fail("expected ')'");
            return node;
        }
        return comparison();
    }

    std::unique_ptr<Node> comparison() {
        if (type_ != Type::word || keyword("and") || keyword("or") || keyword("contains")) {
            fail("expected a column name");
        }
        auto node = std::make_unique<Node>();
        node->slot = columns_.slot(token_);
        advance();
        bool opposite = false;
        if (take_symbol("=") || take_symbol("==")) node->kind = Kind::equal;
        else if (take_symbol("!=")) node->kind = Kind::equal, opposite = true;
        else if (take_symbol("<")) node->kind = Kind::less;
        else if (take_symbol("<=")) node->kind = Kind::less_equal;
        else if (take_symbol(">")) node->kind = Kind::less, swapped_ = true;
        else if (take_symbol(">=")) node->kind = Kind::less_equal, swapped_ = true;
        else if (take_keyword("contains")) node->kind = Kind::contains;
        else fail("expected =, !=, <, <=, >, >= or contains");

        if (type_ != Type::word && type_ != Type::quoted) fail("expected a value");
        node->text = token_;
        if (type_ == Type::word && node->kind != Kind::contains) {
            if (const auto number = parse_number(token_)) {
                node->number = *number;
                node->numeric = true;
            }
        }
        advance();
        // "a > b" is stored as "b < a", told apart by having something on the right.
        if (std::exchange(swapped_, false)) node->right = std::make_unique<Node>();
        return opposite ? join(Kind::negate, std::move(node), nullptr) : std::move(node);
    }

    std::string_view text_;
    Columns& columns_;
    std::size_t at_ = 0;
    Type type_ = Type::end;
    std::string token_;
    bool is_name_ = false;
    bool swapped_ = false;
};

Filter::Filter(std::string_view condition, Columns& columns)
    : root_(Parser(condition, columns).parse()) {
    find_required(*root_);
}

void Filter::find_required(const Node& node) {
    if (node.kind == Kind::both) {
        find_required(*node.left);
        find_required(*node.right);
    } else if (node.kind == Kind::contains || (node.kind == Kind::equal && !node.numeric)) {
        if (node.text.size() > required_.size()) required_ = node.text;
    }
}

bool Filter::matches(const Node& node, std::span<const std::string_view> fields) {
    switch (node.kind) {
        case Kind::both: return matches(*node.left, fields) && matches(*node.right, fields);
        case Kind::either: return matches(*node.left, fields) || matches(*node.right, fields);
        case Kind::negate: return !matches(*node.left, fields);
        case Kind::contains:
            return find_text(fields[node.slot], node.text) != std::string_view::npos;
        case Kind::equal:
        case Kind::less:
        case Kind::less_equal: break;
    }
    const std::string_view field = fields[node.slot];
    const bool swapped = node.right != nullptr;
    const auto compare = [&](const auto& a, const auto& b) {
        if (node.kind == Kind::equal) return a == b;
        if (node.kind == Kind::less) return swapped ? b < a : a < b;
        return swapped ? b <= a : a <= b;
    };
    if (!node.numeric) return compare(field, std::string_view(node.text));
    const auto number = parse_number(field);
    return number && compare(*number, node.number);
}

}  // namespace logx
