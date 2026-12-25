#pragma once

#include <algorithm>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>

#include <anitomy/detail/container.hpp>
#include <anitomy/detail/element.hpp>
#include <anitomy/detail/token.hpp>
#include <anitomy/detail/util.hpp>
#include <anitomy/element.hpp>

namespace anitomy::detail {

inline std::optional<Element> parse_part(std::span<Token> tokens) noexcept {
  static constexpr auto is_part_keyword = [](const Token& token) {
    return token.keyword && token.keyword->kind == KeywordKind::Part;
  };

  // A dash with other delimiters around it, as in `Part 2 - 03`
  static constexpr auto has_separator = [](auto first, auto last) {
    return std::distance(first, last) > 2 && std::any_of(std::next(first), last, is_dash_token);
  };

  auto view = tokens | std::views::filter(is_part_keyword);

  for (auto it = view.begin(); it != view.end(); ++it) {
    const auto next_token = find_next_token(tokens, it.base(), is_not_delimiter_token);
    const bool is_followed = next_token != tokens.end() && is_free_token(*next_token) &&
                             !has_separator(it.base(), next_token);

    // Check next token for a number (e.g. `Part 2`)
    if (is_followed && is_numeric_token(*next_token)) {
      it->element_kind = ElementKind::Part;
      next_token->element_kind = ElementKind::Part;
      return element_from_token(ElementKind::Part, *next_token);
    }

    // Check previous token for a number (e.g. `2nd Cour`, but not `The Second Part` or
    // `Lupin the 3rd Part IV`)
    if (auto prev_token = find_prev_token(tokens, it.base(), is_not_delimiter_token);
        !is_followed && prev_token != tokens.end() && is_free_token(*prev_token) &&
        is_digit(prev_token->value.front())) {
      if (const auto number = from_ordinal_number(prev_token->value); !number.empty()) {
        prev_token->element_kind = ElementKind::Part;
        it->element_kind = ElementKind::Part;
        return element_from_token(ElementKind::Part, *prev_token, number);
      }
    }
  }

  // Abbreviated part, which is certain only after the season or before a separated number
  // (e.g. `S3 P2`, `Title P2 - 01`)
  {
    static constexpr auto is_abbreviated_part = [](const Token& token) {
      return token.value.size() == 2 && token.value.front() == 'P' && '0' < token.value.back() &&
             token.value.back() <= '9';
    };

    for (auto it = tokens.begin(); it != tokens.end(); ++it) {
      if (!is_free_token(*it) || !is_abbreviated_part(*it)) continue;

      const auto prev_token = find_prev_token(tokens, it, is_not_delimiter_token);
      const auto next_token = find_next_token(tokens, it, is_not_delimiter_token);

      if (prev_token == tokens.end()) continue;
      const bool after_season = prev_token->element_kind == ElementKind::Season;
      const bool before_number = is_free_token(*prev_token) && next_token != tokens.end() &&
                                 is_numeric_token(*next_token) && has_separator(it, next_token);
      if (!after_season && !before_number) continue;

      it->element_kind = ElementKind::Part;

      return element_from_token(ElementKind::Part, *it, it->value.substr(1), it->position + 1);
    }
  }

  return {};
}

}  // namespace anitomy::detail
