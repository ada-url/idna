#include "ada/idna/to_unicode.h"

#include <algorithm>
#include <iterator>
#include <string>

#include "ada/idna/mapping.h"
#include "ada/idna/normalization.h"
#include "ada/idna/punycode.h"
#include "ada/idna/to_ascii.h"
#include "ada/idna/unicode_transcoding.h"
#include "ada/idna/validity.h"
#include "idna.h"

#ifdef ADA_USE_SIMDUTF
#include "simdutf.h"
#endif

namespace ada::idna {

// True when an all-ASCII label is valid on its own but violates RFC 5893
// because the domain contains an RTL label (for example a label starting
// with a digit). ToUnicode then returns the original input (UTS #46).
static bool ascii_label_fails_bidi_domain(std::string_view label,
                                          std::u32string& buffer) {
  buffer.resize(label.size());
  for (size_t i = 0; i < label.size(); i++) {
    buffer[i] = static_cast<unsigned char>(label[i]);
  }
  const label_check check = check_label(buffer);
  return check.ok(false) && !check.ok(true);
}

// Whether `byte` starts the UTF-8 encoding of some R, AL or AN code point.
// Checked by scripts/unicode_data_table.py (RTL_UTF8_LEAD_BYTES).
constexpr bool is_rtl_lead_byte(char byte) noexcept {
  const auto b = static_cast<uint8_t>(byte);
  return b >= 0xD6 && (b <= 0xE0 || b == 0xE2 || b == 0xEF || b == 0xF0);
}

// Whether a non-ASCII UTF-8 label has an R, AL or AN character. Invalid UTF-8
// has none. Labels without an RTL lead byte, such as Latin, Greek, Cyrillic,
// CJK and Hangul ones, are not decoded.
static bool utf8_label_contains_rtl(std::string_view label,
                                    std::u32string& buffer) {
  if (std::ranges::none_of(label, is_rtl_lead_byte)) {
    return false;
  }
  // A label decodes to at most one code point per byte.
  char32_t stack_buffer[64];
  char32_t* decoded = stack_buffer;
  if (label.size() > std::size(stack_buffer)) {
    buffer.resize(label.size());
    decoded = buffer.data();
  }
  const size_t written = utf8_to_utf32(label.data(), label.size(), decoded);
  return written != 0 && label_contains_rtl({decoded, written});
}

struct conversion {
  // Some label is RTL, so the domain is a Bidi domain name (RFC 5893).
  bool bidi_domain = false;
  // An ACE label was decoded before the domain was known to be a Bidi domain
  // name and does not satisfy the Bidi rule, so it must stay encoded.
  bool needs_bidi_pass = false;
};

// Appends the labels of `input` to `output`, decoding the ACE labels that are
// valid. `bidi_domain` says whether the caller already knows that the domain
// is a Bidi domain name; without it the Bidi rule is applied from the first
// RTL label on.
static conversion convert_labels(std::string_view input, std::string& output,
                                 bool bidi_domain) {
  conversion result{bidi_domain, false};
  size_t label_start = 0;
  std::u32string tmp_buffer;
  std::u32string post_map;
  while (label_start < input.size()) {
    size_t loc_dot = input.find('.', label_start);
    bool is_last_label = (loc_dot == std::string_view::npos);
    size_t label_size =
        is_last_label ? input.size() - label_start : loc_dot - label_start;
    auto label_view = std::string_view(input.data() + label_start, label_size);

    if (label_view.starts_with("xn--") && ada::idna::is_ascii(label_view)) {
      label_view.remove_prefix(4);
      tmp_buffer.clear();
      if (ada::idna::punycode_to_utf32(label_view, tmp_buffer)) {
        // Per UTS #46, the decoded label must be re-validated. Reject decodings
        // that are pure ASCII (xn-- encoding of an ASCII-only label), or whose
        // mapping/normalization is not stable, or that fail label validity.
        // A rejected label still makes the domain a Bidi domain name when it
        // decodes to an RTL label.
        bool accept_decoded = false;
        bool rtl = false;
        if (ada::idna::is_ascii(tmp_buffer)) {
          // ASCII has no R, AL or AN character.
        } else {
          post_map.clear();
          if (!ada::idna::map(tmp_buffer, post_map) || post_map != tmp_buffer ||
              !ada::idna::normalize(post_map) || post_map != tmp_buffer ||
              post_map.empty()) {
            rtl = label_contains_rtl(tmp_buffer);
          } else {
            const label_check check = check_label(post_map);
            rtl = check.rtl;
            accept_decoded = check.ok(result.bidi_domain);
            if (accept_decoded && !check.ok(true)) {
              result.needs_bidi_pass = true;
            }
          }
        }
        result.bidi_domain = result.bidi_domain || rtl;

        if (accept_decoded) {
#ifdef ADA_USE_SIMDUTF
          auto utf8_size = simdutf::utf8_length_from_utf32(tmp_buffer.data(),
                                                           tmp_buffer.size());
          size_t old_size = output.size();
          output.resize(old_size + utf8_size);
          size_t written = simdutf::convert_utf32_to_utf8(
              tmp_buffer.data(), tmp_buffer.size(), output.data() + old_size);
          if (written != utf8_size) {
            output.resize(old_size);
            output.append(
                std::string_view(input.data() + label_start, label_size));
          }
#else
          auto utf8_size = ada::idna::utf8_length_from_utf32(tmp_buffer.data(),
                                                             tmp_buffer.size());
          size_t old_size = output.size();
          output.resize(old_size + utf8_size);
          size_t written = ada::idna::utf32_to_utf8(
              tmp_buffer.data(), tmp_buffer.size(), output.data() + old_size);
          if (written != utf8_size) {
            output.resize(old_size);
            output.append(
                std::string_view(input.data() + label_start, label_size));
          }
#endif
        } else {
          // ToUnicode never fails. If any step fails, return the original
          // input sequence for the label.
          output.append(
              std::string_view(input.data() + label_start, label_size));
        }
      } else {
        output.append(std::string_view(input.data() + label_start, label_size));
      }
    } else {
      if (!result.bidi_domain && !ada::idna::is_ascii(label_view) &&
          utf8_label_contains_rtl(label_view, tmp_buffer)) {
        result.bidi_domain = true;
      }
      output.append(label_view);
    }

    if (!is_last_label) {
      output.push_back('.');
    }

    label_start += label_size + 1;
  }
  return result;
}

[[nodiscard]] bool to_unicode(std::string_view input, std::string& output) {
  output.clear();
  if (input.size() > max_domain_input_bytes) {
    return false;
  }
  // Without an ACE label or a non-ASCII character, every label is kept as is.
  if (is_ascii(input) && input.find("xn--") == std::string_view::npos) {
    output.assign(input);
    return true;
  }
  output.reserve(input.size());

  const conversion result = convert_labels(input, output, false);
  if (!result.bidi_domain) {
    return true;
  }

  // An ASCII label that is only illegal because the domain is a Bidi domain
  // fails ToUnicode for the whole input (UTS #46), not just that label.
  std::u32string buffer;
  size_t label_start = 0;
  while (label_start < input.size()) {
    const size_t loc_dot = input.find('.', label_start);
    const bool is_last_label = (loc_dot == std::string_view::npos);
    const size_t label_size =
        is_last_label ? input.size() - label_start : loc_dot - label_start;
    const std::string_view label = input.substr(label_start, label_size);
    if (!label.empty() && is_ascii(label) && !label.starts_with("xn--") &&
        ascii_label_fails_bidi_domain(label, buffer)) {
      output.assign(input);
      return true;
    }
    if (is_last_label) {
      break;
    }
    label_start += label_size + 1;
  }

  // Labels before the first RTL label were checked without the Bidi rule.
  if (result.needs_bidi_pass) {
    output.clear();
    convert_labels(input, output, true);
  }
  return true;
}

std::string to_unicode(std::string_view input) {
  std::string output;
  if (!to_unicode(input, output)) {
    // Over-limit input: return original (ToUnicode never fails in the sense of
    // producing no answer for valid-length inputs).
    return std::string(input);
  }
  return output;
}
}  // namespace ada::idna
