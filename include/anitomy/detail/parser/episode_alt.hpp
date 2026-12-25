#pragma once

#include <algorithm>
#include <iterator>
#include <span>
#include <vector>

#include <anitomy/detail/delimiter.hpp>
#include <anitomy/detail/element.hpp>
#include <anitomy/detail/token.hpp>
#include <anitomy/detail/util.hpp>
#include <anitomy/element.hpp>

namespace anitomy::detail {

// Finds the number in parentheses right after the episode, which is the same episode in another
// numbering (e.g. `01 (176)`, `29 (04)`, `S04E10 (46)`).
inline void parse_episode_alt(std::span<Token> tokens, std::vector<Element>& elements) noexcept {
  static constexpr auto is_episode = [](const Element& element) {
    return element.kind == ElementKind::Episode;
  };

  static constexpr auto is_episode_token = [](const Token& token) {
    return token.element_kind == ElementKind::Episode;
  };

  static constexpr auto is_space_token = [](const Token& token) {
    return is_delimiter_token(token) && (is_space(token.value.front()) || token.value == "_");
  };

  // A range has no single number to compare with
  if (std::ranges::count_if(elements, is_episode) != 1) return;

  const auto episode_token = std::ranges::find_if(tokens, is_episode_token);
  const auto episode_end = std::find_if_not(episode_token, tokens.end(), is_episode_token);
  const auto open = std::find_if_not(episode_end, tokens.end(), is_space_token);

  if (std::distance(open, tokens.end()) < 3) return;
  auto& number = *std::next(open);
  if (open->value != "(" || std::next(open, 2)->value != ")") return;
  if (!is_free_token(number) || !is_numeric_token(number)) return;

  // A single digit is more likely to count the copies of a file (e.g. `Title - 10 (1).mkv`)
  if (number.value.size() < 2 || number.value.size() > 4) return;

  // The number outside stays the episode in `29 (04)`, where the season of `04` is not known
  number.element_kind = ElementKind::EpisodeAlt;
  if (to_int(std::ranges::find_if(elements, is_episode)->value) != to_int(number.value)) {
    elements.emplace_back(element_from_token(ElementKind::EpisodeAlt, number));
  }
}

}  // namespace anitomy::detail
