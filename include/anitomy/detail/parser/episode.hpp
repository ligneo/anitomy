#pragma once

#include <algorithm>
#include <format>
#include <functional>
#include <iterator>
#include <optional>
#include <ranges>
#include <regex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <anitomy/detail/container.hpp>
#include <anitomy/detail/element.hpp>
#include <anitomy/detail/token.hpp>
#include <anitomy/detail/util.hpp>
#include <anitomy/element.hpp>

namespace anitomy::detail {

inline std::vector<Element> parse_episode(std::span<Token> tokens) noexcept {
  using namespace std::views;

  std::vector<Element> elements;

  const auto add_element_from_token = [&elements](ElementKind kind, Token& token,
                                                  std::string_view value = {},
                                                  size_t position = std::string::npos) {
    token.element_kind = kind;
    elements.emplace_back(element_from_token(kind, token, value, position));
  };

  // A number that belongs to a word of the title has a separated episode number after it, as in
  // `Ranma 1-2 - 03` or `Memories Off 3.5 - 04`.
  const auto is_number_in_title = [&tokens](std::span<Token>::iterator it) {
    const auto word = find_prev_token(tokens, it, is_not_delimiter_token);
    if (word == tokens.end() || !is_free_token(*word)) return false;
    if (std::any_of(word, it, is_dash_token)) return false;

    for (; it != tokens.end(); ++it) {
      if (!is_dash_token(*it) || is_enclosed_token(*it)) continue;
      if (is_not_delimiter_token(*std::prev(it))) continue;  // a joined number, e.g. `1-2`
      const auto number = std::find_if(it, tokens.end(), is_not_delimiter_token);
      if (number == tokens.end()) break;
      if (!is_free_token(*number) || !is_numeric_token(*number)) continue;
      const auto next = std::find_if(std::next(number), tokens.end(), is_not_delimiter_token);
      if (next == tokens.end() || !is_free_token(*next)) return true;
      if (std::any_of(number, next, is_dash_token)) return true;
    }

    return false;
  };

  {
    static constexpr auto match_episode_token = [](const Token& token, std::smatch& matches) {
      static const std::regex pattern{
          "(?:S(\\d{1,2})|(\\d{1,2})x)?"  // season
          "[E#]?(\\d{1,4})"               // episode
          "(?:[vV](\\d))?"                // version
      };
      return std::regex_match(token.value, matches, pattern);
    };

    static constexpr auto parse_matches = [](const std::smatch& matches, Token& token,
                                             std::vector<Element>& elements) {
      if (matches[1].matched) {
        elements.emplace_back(ElementKind::Season, matches.str(1),
                              token.position + matches.position(1));
      } else if (matches[2].matched) {
        elements.emplace_back(ElementKind::Season, matches.str(2),
                              token.position + matches.position(2));
      }

      token.element_kind = ElementKind::Episode;
      elements.emplace_back(element_from_token(ElementKind::Episode, token, matches.str(3),
                                               token.position + matches.position(3)));

      if (matches[4].matched) {
        elements.emplace_back(ElementKind::ReleaseVersion, matches.str(4),
                              token.position + matches.position(4));
      }
    };

    static constexpr auto is_episode_keyword = [](const Token& token) {
      return token.keyword && token.keyword->kind == KeywordKind::Episode;
    };

    static constexpr auto is_type_keyword = [](const Token& token) {
      return token.keyword && (token.keyword->kind == KeywordKind::Type ||
                               token.keyword->kind == KeywordKind::EpisodeType);
    };

    static constexpr auto is_episode_delimiter = [](const Token& token) {
      static const std::set<char> delimiters{'-', '~', '&', '+'};
      return is_delimiter_token(token) && delimiters.contains(token.value.front());
    };

    static constexpr auto starts_with_episode_or_type_keyword = [](std::span<Token>& tokens,
                                                                   std::span<Token>::iterator& it) {
      if (it == tokens.end()) return false;
      if (is_episode_keyword(*it)) return true;
      if (is_type_keyword(*it)) return it->value != "Movie";
      return false;
    };

    static constexpr auto is_episode_range = [](std::span<Token>& tokens,
                                                std::span<Token>::iterator& it,
                                                std::pair<std::smatch, std::smatch>& matches) {
      if (it == tokens.end()) return false;
      if (!is_episode_delimiter(*it)) return false;
      if (++it == tokens.end()) return false;
      if (!match_episode_token(*it, matches.second)) return false;
      if (to_int(matches.first.str(3)) >= to_int(matches.second.str(3))) {
        return false;  // avoid matching `009-1`, `5-2`, etc.
      }
      return true;
    };

    // Takes the fraction along (e.g. `EP07.5`, `S01E11.5`, `Episode 11.5`), unless the number
    // starts the episode title (e.g. `S01E05.5.Years.Later`).
    const auto take_fraction = [&tokens](std::span<Token>::iterator it, Element& element) {
      if (std::distance(it, tokens.end()) < 3) return;
      auto& delimiter = *std::next(it);
      auto& fraction = *std::next(it, 2);
      if (delimiter.value != "." || !is_free_token(fraction) || fraction.value != "5") return;
      if (std::distance(it, tokens.end()) > 4 && std::next(it, 3)->value == "." &&
          is_free_token(*std::next(it, 4))) {
        return;
      }
      delimiter.element_kind = it->element_kind;
      fraction.element_kind = it->element_kind;
      element.value.append(delimiter.value).append(fraction.value);
    };

    // Numbers in another numbering, kept only if they differ from the episode
    std::vector<Element> alternatives;

    // A number set apart by a dash before `S01E07` is the same episode, or its absolute number,
    // as in `Title - 07 (S01E07)`, `Title - 46 (S04E10)` or `Title - 18.5 - S00E05`. Marking it
    // keeps it out of the title, while the episode is taken from the season and episode.
    const auto mark_separated_numbers_before = [&tokens, &alternatives](size_t position) {
      for (auto it = tokens.begin(); it != tokens.end(); ++it) {
        if (!is_dash_token(*it)) continue;
        auto next = std::find_if(std::next(it), tokens.end(), is_not_delimiter_token);
        if (next == tokens.end() || next->position >= position) break;
        // A dash right after a number that stays in the title is not a separator (e.g. `Ranma 1-2`)
        if (it != tokens.begin() && is_free_token(*std::prev(it)) &&
            is_numeric_token(*std::prev(it))) {
          continue;
        }
        if (is_free_token(*next) && is_numeric_token(*next)) {
          next->element_kind = ElementKind::EpisodeAlt;
          alternatives.emplace_back(element_from_token(ElementKind::EpisodeAlt, *next));
          // Take the fraction along (e.g. `- 18.5 - S00E05`)
          auto dot = std::next(next);
          if (dot != tokens.end() && dot->value == "." && std::next(dot) != tokens.end() &&
              is_free_token(*std::next(dot)) && is_numeric_token(*std::next(dot))) {
            dot->element_kind = ElementKind::EpisodeAlt;
            std::next(dot)->element_kind = ElementKind::EpisodeAlt;
            alternatives.back().value.append(dot->value).append(std::next(dot)->value);
          }
        }
      }
    };

    auto view = tokens | filter(is_free_token);
    std::optional<size_t> season_episode_position;
    std::optional<int> outer_season;  // season of the first `S01E07`, if it is not enclosed

    for (const auto& token : view) {
      std::smatch matches;
      if (!match_episode_token(token, matches)) continue;
      if (matches[1].matched || matches[2].matched) {
        season_episode_position = token.position;
        if (!is_enclosed_token(token)) {
          outer_season = to_int(matches[1].matched ? matches.str(1) : matches.str(2));
        }
        break;
      }
    }

    for (auto token = view.begin(); token != view.end(); ++token) {
      std::pair<std::smatch, std::smatch> matches;

      if (!match_episode_token(*token, matches.first)) continue;

      auto prev_token = find_prev_token(tokens, token.base(), is_not_delimiter_token);
      auto next_token = std::next(token.base());

      // `S01E07` already tells the episode. Any other number after a keyword is the same episode
      // in another numbering (e.g. `S06E32 [Episode 83]`, `S00E09 (OVA 3)`), and a range is a part
      // of the title (e.g. `Ranma 1-2 S03E12`).
      if (season_episode_position && is_numeric_token(*token)) {
        if (starts_with_episode_or_type_keyword(tokens, prev_token)) {
          token->element_kind = ElementKind::EpisodeAlt;
          alternatives.emplace_back(element_from_token(ElementKind::EpisodeAlt, *token));
          take_fraction(token.base(), alternatives.back());
        }
        continue;
      }

      // Another season in brackets is the same episode in another numbering as well
      // (e.g. `S00E12 (S02E14.5)`), and not the end of a range.
      if (outer_season && is_enclosed_token(*token) &&
          (matches.first[1].matched || matches.first[2].matched) &&
          to_int(matches.first[1].matched ? matches.first.str(1) : matches.first.str(2)) !=
              *outer_season) {
        token->element_kind = ElementKind::EpisodeAlt;
        alternatives.emplace_back(element_from_token(ElementKind::EpisodeAlt, *token,
                                                     matches.first.str(3),
                                                     token->position + matches.first.position(3)));
        take_fraction(token.base(), alternatives.back());
        continue;
      }

      // A numeric token (e.g. `1`) is valid only if preceded by a keyword
      // (e.g. `Episode 1`, `OVA1`) or is part of a range (e.g. `1-12`).
      bool valid = !is_numeric_token(*token);
      valid = starts_with_episode_or_type_keyword(tokens, prev_token) || valid;
      if (!is_numeric_token(*token) || !is_number_in_title(token.base())) {
        valid = is_episode_range(tokens, next_token, matches) || valid;
      }
      if (!valid) continue;

      parse_matches(matches.first, *token, elements);
      if (!matches.second.empty()) {
        parse_matches(matches.second, *next_token, elements);
      } else if (!matches.first[4].matched) {
        take_fraction(token.base(), elements.back());
      }
    }

    if (season_episode_position) {
      mark_separated_numbers_before(*season_episode_position);

      // A versioned number there (e.g. `Title - 46v2 (S04E10)`) was read as an episode of its
      // own, which made a range out of `46` and `10`.
      static const std::regex versioned_number{R"(\d{1,4}[vV]\d)"};
      for (auto it = tokens.begin(); it != tokens.end(); ++it) {
        if (!is_dash_token(*it)) continue;
        auto next = std::find_if(std::next(it), tokens.end(), is_not_delimiter_token);
        if (next == tokens.end() || next->position >= *season_episode_position) break;
        if (next->element_kind != ElementKind::Episode) continue;
        if (!std::regex_match(next->value, versioned_number)) continue;
        const auto element = std::ranges::find_if(elements, [&next](const Element& element) {
          return element.kind == ElementKind::Episode && element.position == next->position;
        });
        if (element == elements.end()) continue;
        next->element_kind = ElementKind::EpisodeAlt;
        alternatives.emplace_back(ElementKind::EpisodeAlt, element->value, element->position);
        elements.erase(element);
      }

      const auto is_known = [&elements](const Element& alternative) {
        return std::ranges::any_of(elements, [&alternative](const Element& element) {
          return element.kind == ElementKind::Episode && !alternative.value.contains('.') &&
                 to_int(element.value) == to_int(alternative.value);
        });
      };
      std::ranges::copy_if(alternatives, std::back_inserter(elements), std::not_fn(is_known));
    }

    if (!elements.empty()) return elements;
  }

  // Separated episodes (e.g. `8 & 10`, `1 ~ 12`, `01 of 24`)
  {
    static constexpr auto is_separator = [](const Token& token) {
      return token.value == "&" || token.value == "~" || token.value == "of";
    };

    auto view = tokens | filter(is_free_token) | filter(is_numeric_token);

    for (auto it = view.begin(); it != view.end(); ++it) {
      auto next_token = std::next(it.base().base());
      auto token = std::ranges::find_if(next_token, tokens.end(), is_separator);
      if (token == tokens.end()) continue;
      if (std::ranges::any_of(next_token, token, is_not_delimiter_token)) continue;

      next_token = find_next_token(tokens, token, is_not_delimiter_token);
      if (next_token == tokens.end()) continue;
      if (!is_numeric_token(*next_token)) continue;

      add_element_from_token(ElementKind::Episode, *it);
      if (token->value != "of") {
        add_element_from_token(ElementKind::Episode, *next_token);
      }
      return elements;
    }
  }

  // Fractional episode (e.g. `07.5`)
  {
    for (auto [i, window] : tokens | adjacent<3> | enumerate) {
      auto& [number, delimiter, fraction] = window;
      if (is_free_token(number) && is_numeric_token(number)) {
        if (is_delimiter_token(delimiter) && delimiter.value == ".") {
          // We don't allow any fractional part other than `.5`, because there are cases
          // where such a number is a part of the title (e.g. `Evangelion: 1.11`,
          // `Tokyo Magnitude 8.0`) or a keyword (e.g. `5.1`).
          if (is_free_token(fraction) && fraction.value == "5") {
            if (is_number_in_title(tokens.begin() + i)) continue;
            add_element_from_token(
                ElementKind::Episode, number,
                std::format("{}{}{}", number.value, delimiter.value, fraction.value));
            delimiter.element_kind = ElementKind::Episode;
            fraction.element_kind = ElementKind::Episode;
            return elements;
          }
        }
      }
    }
  }

  // Japanese counter (e.g. `第01話`)
  {
    static constexpr auto match_japanese_counter = [](const Token& token, std::smatch& matches) {
      static const std::regex pattern{"(?:第)?(\\d{1,4})話"};
      return std::regex_match(token.value, matches, pattern);
    };

    std::smatch matches;

    for (auto& token : tokens | filter(is_free_token)) {
      if (match_japanese_counter(token, matches)) {
        add_element_from_token(ElementKind::Episode, token, matches.str(1),
                               token.position + matches.position(1));
        return elements;
      }
    }
  }

  // Separated number (e.g. ` - 08`)
  {
    // The leading brackets hold the release group, whose name can end in a number (e.g. `Y-467`)
    const auto leading_group_end = [&tokens]() {
      if (tokens.empty() || !is_open_bracket_token(tokens.front())) return tokens.begin();
      return std::ranges::find_if(tokens, is_close_bracket_token);
    }();

    auto view = tokens | reverse | filter(is_dash_token);

    for (auto it = view.begin(); it != view.end(); ++it) {
      auto next_token =
          std::ranges::find_if(it.base().base(), tokens.end(), is_not_delimiter_token);
      if (next_token < leading_group_end) continue;
      if (next_token != tokens.end() && is_free_token(*next_token) &&
          is_numeric_token(*next_token)) {
        add_element_from_token(ElementKind::Episode, *next_token);
        return elements;
      }
    }
  }

  // Isolated number (e.g. `[12]`, `(2006)`)
  {
    using window_t = std::tuple<Token&, Token&, Token&>;

    static constexpr auto is_isolated = [](window_t tokens) {
      return std::get<0>(tokens).kind == TokenKind::OpenBracket &&
             std::get<2>(tokens).kind == TokenKind::CloseBracket;
    };

    static constexpr auto is_free_number = [](window_t tokens) {
      auto& token = std::get<1>(tokens);
      return is_free_token(token) && is_numeric_token(token);
    };

    auto view = tokens | adjacent<3> | filter(is_isolated) | filter(is_free_number) | take(1);

    if (!view.empty()) {
      add_element_from_token(ElementKind::Episode, std::get<1>(view.front()));
      return elements;
    }
  }

  // Partial episode (e.g. `4a`, `111C`)
  {
    static constexpr auto is_partial_episode = [](const Token& token) {
      static const std::regex pattern{R"(\d{1,4}[ABCabc])"};
      return std::regex_match(token.value, pattern);
    };

    static constexpr auto _ = [](auto pred) {
      return [pred](const auto& tuple) { return pred(std::get<1>(tuple)); };
    };

    auto view = tokens | enumerate | filter(_(is_free_token)) | filter(_(is_partial_episode));

    for (auto [i, token] : view) {
      if (i > 1 && tokens[i - 2].value == "Ver1" && token.value == "1a") {
        continue;  // `NieR:Automata Ver1.1a`
      }

      add_element_from_token(ElementKind::Episode, token);
      return elements;
    }
  }

  // First number
  {
    static constexpr auto starts_with_episode_number = [](std::span<Token>& tokens) {
      if (tokens.empty()) return false;

      const auto& token = tokens.front();
      if (!is_free_token(token) || !is_numeric_token(token)) return false;

      if (tokens.size() <= 2) return true;
      if (is_dash_token(tokens[1]) || is_dash_token(tokens[2])) return true;
      if (tokens[1].value == ".") {
        if (is_space(tokens[2].value.front())) return true;
        if (tokens[2].element_kind == ElementKind::FileExtension) return true;
      }

      return false;
    };

    if (starts_with_episode_number(tokens)) {
      add_element_from_token(ElementKind::Episode, tokens.front());
      return elements;
    }
  }

  // Last number
  {
    static constexpr auto is_version_number = [](auto token) {
      if (!is_numeric_token(*token)) return false;
      const auto it = std::prev(token);
      return is_delimiter_token(*it) && it->value == ".";  // e.g. `1.1`, `3.33`
    };

    auto view = tokens | reverse | filter(is_free_token) | filter(is_numeric_token);

    for (auto token = view.begin(); token != view.end(); ++token) {
      if (token->is_enclosed) continue;
      if (token->position == 0) continue;

      const auto prev_token =
          find_next_token(token.base().base(), tokens.rend(), is_not_delimiter_token);
      const auto next_token =
          find_next_token(token.base().base().base(), tokens.end(), is_not_delimiter_token);

      if (prev_token != tokens.rend()) {
        auto& value = prev_token->value;
        if (equal(value, "Cour") || equal(value, "Part")) continue;  // e.g. `Cour 2`, `Part 2`
        if (equal(value, "Movie")) continue;                         // e.g. `Movie 9`
        if (equal(value, "No")) continue;                            // e.g. `No.6`
        if (is_version_number(prev_token)) continue;
        if (is_close_bracket_token(*prev_token) && value == "]") continue;
      }
      if (next_token != tokens.end()) {
        if (is_version_number(next_token)) continue;
      }
      if (prev_token != tokens.rend() && next_token != tokens.end()) {
        if (is_free_token(*prev_token) && is_free_token(*next_token)) continue;
      }

      add_element_from_token(ElementKind::Episode, *token);
      return elements;
    }
  }

  return elements;
}

}  // namespace anitomy::detail
