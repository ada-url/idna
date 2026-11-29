#include "table_store.hpp"

#include <algorithm>
#include <span>
#include <string_view>

namespace ada::idna {

// Values stored in dir_block; keep in sync with BIDI_CLASSES in
// scripts/unicode_data_table.py.
enum direction : uint8_t {
  NONE,
  BN,
  CS,
  ES,
  ON,
  EN,
  L,
  R,
  NSM,
  AL,
  AN,
  ET,
  WS,
  RLO,
  LRO,
  PDF,
  RLE,
  RLI,
  FSI,
  PDI,
  LRI,
  B,
  S,
  LRE
};

// Values stored in joining_value; keep in sync with JOINING_TYPES in
// scripts/unicode_data_table.py. Code points without a range are U.
enum class joining_type : uint8_t { U, C, D, L, R, T };

// The Bidi_Class of every code point is a two-stage table (dir_index and
// dir_block); Joining_Type ranges are const SoA arrays (joining_*). Both live
// in the compressed blob. See table_store.hpp layout asserts.
// Regenerate with: python3 scripts/unicode_data_table.py --write

// No code point below this is R, AL or AN. Checked by
// scripts/unicode_data_table.py (FIRST_RTL_CODE_POINT).
constexpr char32_t first_rtl_code_point = 0x0590;

constexpr uint32_t rtl_directions =
    (1u << direction::R) | (1u << direction::AL) | (1u << direction::AN);

// Defined in normalization.cpp.
uint8_t get_ccc(char32_t c) noexcept;

// CheckJoiners and CheckBidi are true for URL specification.

// Returns the index of the range [start[i], last[i]] that contains code_point,
// or count if there is none. `last` must be sorted.
inline static size_t find_range(const uint32_t* start, const uint32_t* last,
                                size_t count, uint32_t code_point) noexcept {
  size_t lo = 0, hi = count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (last[mid] < code_point) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo < count && code_point >= start[lo] ? lo : count;
}

// Assumes ensure_tables() has already been called.
inline static direction find_direction(uint32_t code_point) noexcept {
  if (code_point >= 0x110000) {
    return direction::NONE;
  }
  return static_cast<direction>(
      dir_block_row(dir_index[code_point >> 8])[code_point & 0xFF]);
}

// Assumes ensure_tables() has already been called by is_label_valid().
inline static joining_type find_joining_type(uint32_t code_point) noexcept {
  size_t i =
      find_range(joining_start, joining_final, joining_table_count, code_point);
  return i == joining_table_count ? joining_type::U
                                  : static_cast<joining_type>(joining_value[i]);
}

// The ContextJ rules for U+200C and U+200D from RFC 5892 Appendix A.
inline static bool is_contextj_valid(std::u32string_view label) noexcept {
  constexpr uint8_t virama_ccc = 9;
  for (size_t i = 0; i < label.size(); i++) {
    if (label[i] != 0x200C && label[i] != 0x200D) {
      continue;
    }
    // If Canonical_Combining_Class(Before(cp)) .eq. Virama Then True;
    if (i > 0 && get_ccc(label[i - 1]) == virama_ccc) {
      continue;
    }
    if (label[i] == 0x200D) {
      return false;
    }
    // If RegExpMatch((Joining_Type:{L,D})(Joining_Type:T)*\u200C
    //    (Joining_Type:T)*(Joining_Type:{R,D})) Then True;
    joining_type before = joining_type::U;
    for (size_t j = i; j > 0;) {
      before = find_joining_type(label[--j]);
      if (before != joining_type::T) {
        break;
      }
    }
    if (before != joining_type::L && before != joining_type::D) {
      return false;
    }
    joining_type after = joining_type::U;
    for (size_t j = i + 1; j < label.size(); j++) {
      after = find_joining_type(label[j]);
      if (after != joining_type::T) {
        break;
      }
    }
    if (after != joining_type::R && after != joining_type::D) {
      return false;
    }
  }
  return true;
}

// An RTL label is a label that contains at least one character of type R, AL,
// or AN. A domain containing one is a Bidi domain name: RFC 5893 then applies
// to every label, including labels that are themselves all LTR.
// https://www.rfc-editor.org/rfc/rfc5893#section-2
//
// Loads the tables itself. Visible to to_unicode, which is part of this
// translation unit.
inline static bool label_contains_rtl(std::u32string_view label) noexcept {
  if (label.empty() || !ensure_tables() || dir_index == nullptr ||
      dir_block_flat == nullptr) {
    return false;
  }
  for (char32_t c : label) {
    if (c >= first_rtl_code_point &&
        ((1u << find_direction(c)) & rtl_directions) != 0) {
      return true;
    }
  }
  return false;
}

// The validity criteria of one label, split by whether they depend on the rest
// of the domain name: whether it is a Bidi domain name is only known once
// every label has been seen. to_ascii and to_unicode check each label once and
// combine the parts with ok() when they know the answer.
struct label_check {
  // Every criterion other than CheckBidi holds.
  bool valid = false;
  // The label is an RTL label, so the domain name is a Bidi domain name.
  bool rtl = false;
  // The label satisfies the six conditions of RFC 5893 Section 2.
  bool bidi = false;

  [[nodiscard]] bool ok(bool bidi_domain) const noexcept {
    return valid && (bidi || !(bidi_domain || rtl));
  }
};

// Visible to to_ascii and to_unicode, which are part of this translation unit.
static label_check check_label(const std::u32string_view label) {
  if (label.empty()) {
    return {true, false, true};
  }
  if (!ensure_tables() || combining_ranges == nullptr || dir_index == nullptr ||
      dir_block_flat == nullptr || joining_start == nullptr ||
      joining_final == nullptr || joining_value == nullptr) {
    return {};
  }

  // An invalid RTL label still makes the domain a Bidi domain name, so `rtl`
  // is reported even when another criterion fails.
  uint32_t directions = 0;
  direction last = direction::NSM;  // last direction that is not NSM
  for (char32_t c : label) {
    const direction d = find_direction(c);
    directions |= 1u << d;
    if (d != direction::NSM) {
      last = d;
    }
  }
  const bool rtl = (directions & rtl_directions) != 0;

  ///////////////
  // We have a normalization step which ensures that we are in NFC.
  // If we receive punycode, we normalize and check that the normalized
  // version matches the original.
  // --------------------------------------
  // The label must be in Unicode Normalization Form NFC.

  // Current URL standard indicatest that CheckHyphens is set to false.
  // ---------------------------------------
  // If CheckHyphens, the label must not contain a U+002D HYPHEN-MINUS character
  // in both the third and fourth positions. If CheckHyphens, the label must
  // neither begin nor end with a U+002D HYPHEN-MINUS character.

  // This is not necessary because we segment the
  // labels by '.'.
  // ---------------------------------------
  // The label must not contain a U+002E ( . ) FULL STOP.
  // if (label.find('.') != std::string_view::npos) return false;

  // The label must not begin with a combining mark.
  // Range membership via lower_bound on range end.
  const std::span<const uint32_t[2]> comb_span{combining_ranges,
                                               combining_range_count};
  const auto comb_it = std::ranges::lower_bound(
      comb_span, label.front(), {}, [](const auto& range) { return range[1]; });
  if (comb_it != comb_span.end() && label.front() >= (*comb_it)[0]) {
    return {false, rtl, false};
  }
  // We verify this next step as part of the mapping:
  // ---------------------------------------------
  // Each code point in the label must only have certain status values
  // according to Section 5, IDNA Mapping Table:
  // - For Transitional Processing, each value must be valid.
  // - For Nontransitional Processing, each value must be either valid or
  // deviation.

  // If CheckJoiners, the label must satisfy the ContextJ rules from Appendix
  // A, in The Unicode Code Points and Internationalized Domain Names for
  // Applications (IDNA) [IDNA2008].
  if (!is_contextj_valid(label)) {
    return {false, rtl, false};
  }

  // If CheckBidi, and if the domain name is a  Bidi domain name, then the label
  // must satisfy all six of the numbered conditions in [IDNA2008] RFC 5893,
  // Section 2.

  // The following rule, consisting of six conditions, applies to labels
  // in Bidi domain names.  The requirements that this rule satisfies are
  // described in Section 3.  All of the conditions must be satisfied for
  // the rule to be satisfied.
  //
  //  1.  The first character must be a character with Bidi property L, R,
  //     or AL.  If it has the R or AL property, it is an RTL label; if it
  //     has the L property, it is an LTR label.
  //
  //  2.  In an RTL label, only characters with the Bidi properties R, AL,
  //      AN, EN, ES, CS, ET, ON, BN, or NSM are allowed.
  //
  //   3.  In an RTL label, the end of the label must be a character with
  //       Bidi property R, AL, EN, or AN, followed by zero or more
  //       characters with Bidi property NSM.
  //
  //   4.  In an RTL label, if an EN is present, no AN may be present, and
  //       vice versa.
  //
  //  5.  In an LTR label, only characters with the Bidi properties L, EN,
  //       ES, CS, ET, ON, BN, or NSM are allowed.
  //
  //   6.  In an LTR label, the end of the label must be a character with
  //       Bidi property L or EN, followed by zero or more characters with
  //       Bidi property NSM.
  //
  // Every character after the last non-NSM character is NSM, which both the
  // LTR and the RTL rules allow, so conditions 2, 4 and 5 only depend on the
  // set of directions in the whole label.
  if (last == direction::NSM) {
    return {false, rtl, false};
  }

  label_check result{true, rtl, false};
  const direction first = find_direction(label[0]);
  if (first == direction::L) {
    constexpr uint32_t ltr_allowed =
        (1u << direction::L) | (1u << direction::EN) | (1u << direction::ES) |
        (1u << direction::CS) | (1u << direction::ET) | (1u << direction::ON) |
        (1u << direction::BN) | (1u << direction::NSM);
    result.bidi = (directions & ~ltr_allowed) == 0 &&
                  (last == direction::L || last == direction::EN);
  } else if (first == direction::R || first == direction::AL) {
    constexpr uint32_t rtl_allowed =
        rtl_directions | (1u << direction::EN) | (1u << direction::ES) |
        (1u << direction::CS) | (1u << direction::ET) | (1u << direction::ON) |
        (1u << direction::BN) | (1u << direction::NSM);
    constexpr uint32_t en_and_an =
        (1u << direction::EN) | (1u << direction::AN);
    result.bidi = (directions & ~rtl_allowed) == 0 &&
                  (directions & en_and_an) != en_and_an &&
                  (last == direction::R || last == direction::AL ||
                   last == direction::AN || last == direction::EN);
  }
  return result;
}

bool is_label_valid(const std::u32string_view label) {
  return check_label(label).ok(false);
}

}  // namespace ada::idna
