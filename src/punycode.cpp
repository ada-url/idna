#include "ada/idna/punycode.h"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace ada::idna {

constexpr int32_t base = 36;
constexpr int32_t tmin = 1;
constexpr int32_t tmax = 26;
constexpr int32_t skew = 38;
constexpr int32_t damp = 700;
constexpr int32_t initial_bias = 72;
constexpr uint32_t initial_n = 128;

static constexpr int32_t char_to_digit_value(char value) {
  if (value >= 'a' && value <= 'z') return value - 'a';
  if (value >= '0' && value <= '9') return value - '0' + 26;
  return -1;
}

static constexpr char digit_to_char(int32_t digit) {
  return digit < 26 ? char(digit + 97) : char(digit + 22);
}

static constexpr int32_t adapt(int32_t d, int32_t n, bool firsttime) {
  if (firsttime) {
    d = d / damp;
  } else {
    d = d / 2;
  }
  d += d / n;
  int32_t k = 0;
  while (d > ((base - tmin) * tmax) / 2) {
    d /= base - tmin;
    k += base;
  }
  return k + (((base - tmin + 1) * d) / (d + skew));
}

bool punycode_to_utf32(std::string_view input, std::u32string &out) {
  int32_t written_out{0};
  out.reserve(out.size() + input.size());
  uint32_t n = initial_n;
  int32_t i = 0;
  int32_t bias = initial_bias;
  // grab ascii content
  // RFC 3492 section 6.2: copy the code points before the last delimiter,
  // then consume the delimiter only "if more than zero code points were
  // consumed". With a leading delimiter, b == 0, decoding starts at the
  // delimiter itself, which is not a digit, and fails. This matches the
  // reference implementation in appendix C (`in = b > 0 ? b + 1 : 0`).
  size_t end_of_ascii = input.find_last_of('-');
  if (end_of_ascii != std::string_view::npos && end_of_ascii > 0) {
    for (uint8_t c : input.substr(0, end_of_ascii)) {
      if (c >= 0x80) {
        return false;
      }
      out.push_back(c);
      written_out++;
    }
    input.remove_prefix(end_of_ascii + 1);
  }
  while (!input.empty()) {
    int32_t oldi = i;
    int32_t w = 1;
    for (int32_t k = base;; k += base) {
      if (input.empty()) {
        return false;
      }
      uint8_t code_point = input.front();
      input.remove_prefix(1);
      int32_t digit = char_to_digit_value(code_point);
      if (digit < 0) {
        return false;
      }
      if (digit > (0x7fffffff - i) / w) {
        return false;
      }
      i = i + digit * w;
      int32_t t = k <= bias ? tmin : k >= bias + tmax ? tmax : k - bias;
      if (digit < t) {
        break;
      }
      if (w > 0x7fffffff / (base - t)) {
        return false;
      }
      w = w * (base - t);
    }
    bias = adapt(i - oldi, written_out + 1, oldi == 0);
    if (i / (written_out + 1) > int32_t(0x7fffffff - n)) {
      return false;
    }
    n = n + i / (written_out + 1);
    i = i % (written_out + 1);
    if (n < 0x80) {
      return false;
    }
    out.insert(out.begin() + i, n);
    written_out++;
    ++i;
  }
  // See https://github.com/whatwg/url/issues/803
  // Reject labels whose decoded form begins with "xn--" (double-encoded ACE).
  if (out.size() >= 4 && out[0] == U'x' && out[1] == U'n' && out[2] == U'-' &&
      out[3] == U'-') {
    return false;
  }
  return true;
}

bool verify_punycode(std::string_view input) {
  // Track only the first 4 decoded code points to check for the "xn--" prefix.
  // This avoids heap allocation while still detecting double-encoded ACE
  // labels.
  uint32_t first4[4]{};
  size_t written_out{0};
  uint32_t n = initial_n;
  int32_t i = 0;
  int32_t bias = initial_bias;
  // grab ascii content
  // RFC 3492 section 6.2 consumes the delimiter only "if more than zero code
  // points were consumed", which punycode_to_utf32 above spells the same way.
  // With a leading delimiter nothing precedes it, so decoding starts at the
  // delimiter itself, which is not a digit, and fails.
  size_t end_of_ascii = input.find_last_of('-');
  if (end_of_ascii != std::string_view::npos && end_of_ascii > 0) {
    for (uint8_t c : input.substr(0, end_of_ascii)) {
      if (c >= 0x80) {
        return false;
      }
      if (written_out < 4) {
        first4[written_out] = c;
      }
      written_out++;
    }
    input.remove_prefix(end_of_ascii + 1);
  }
  while (!input.empty()) {
    int32_t oldi = i;
    int32_t w = 1;
    for (int32_t k = base;; k += base) {
      if (input.empty()) {
        return false;
      }
      uint8_t code_point = input.front();
      input.remove_prefix(1);
      int32_t digit = char_to_digit_value(code_point);
      if (digit < 0) {
        return false;
      }
      if (digit > (0x7fffffff - i) / w) {
        return false;
      }
      i = i + digit * w;
      int32_t t = k <= bias ? tmin : k >= bias + tmax ? tmax : k - bias;
      if (digit < t) {
        break;
      }
      if (w > 0x7fffffff / (base - t)) {
        return false;
      }
      w = w * (base - t);
    }
    bias = adapt(i - oldi, int32_t(written_out + 1), oldi == 0);
    if (i / (written_out + 1) > 0x7fffffff - n) {
      return false;
    }
    n = n + i / int32_t(written_out + 1);
    i = i % int32_t(written_out + 1);
    if (n < 0x80) {
      return false;
    }
    // Simulate insert at position i, maintaining only the first 4 slots.
    size_t insert_pos = size_t(i);
    if (insert_pos < 4) {
      for (size_t j = 3; j > insert_pos; j--) {
        first4[j] = first4[j - 1];
      }
      first4[insert_pos] = n;
    }
    written_out++;
    ++i;
  }
  // See https://github.com/whatwg/url/issues/803
  // Reject labels whose decoded form begins with "xn--" (double-encoded ACE).
  if (written_out >= 4 && first4[0] == U'x' && first4[1] == U'n' &&
      first4[2] == U'-' && first4[3] == U'-') {
    return false;
  }
  return true;
}

// Appends the generalized variable-length integer for `delta` (RFC 3492
// section 6.3).
static void encode_delta(int32_t delta, int32_t bias, std::string &out) {
  int32_t q = delta;
  for (int32_t k = base;; k += base) {
    int32_t t = k <= bias ? tmin : k >= bias + tmax ? tmax : k - bias;
    if (q < t) {
      break;
    }
    out.push_back(digit_to_char(t + ((q - t) % (base - t))));
    q = (q - t) / (base - t);
  }
  out.push_back(digit_to_char(q));
}

// Labels with more than this many non-basic code points are encoded by
// encode_long_label instead of the RFC 3492 loop in utf32_to_punycode.
constexpr size_t long_label_threshold = 64;

// Encodes the non-basic code points of `input`, with the same output as the
// loop in utf32_to_punycode. That loop scans the label once per distinct
// non-basic code point, which is quadratic on long labels. This function takes
// O(n log n): it sorts the non-basic code points and gets each delta from the
// decoder state <n, i> of RFC 3492 section 6.2. The decoder inserts code point
// n at index i of the string decoded so far, and a delta is the number of
// states from just after the previous insertion to the next one. The first `b`
// characters written to `out` are the basic code points.
static bool encode_long_label(std::u32string_view input, std::string &out,
                              size_t b) {
  const size_t length = input.size();
  // The decoder inserts in order of code point, then of position.
  std::vector<std::pair<char32_t, size_t>> order;
  order.reserve(length - b);
  for (size_t position = 0; position < length; position++) {
    if (input[position] >= 0x80) {
      order.emplace_back(input[position], position);
    }
  }
  std::sort(order.begin(), order.end());

  // Fenwick tree over the positions of `input`, counting the code points the
  // decoder has so far: at first the basic ones. `x & (~x + 1)` is the lowest
  // set bit of x.
  std::vector<size_t> tree(length + 1, 0);
  for (size_t x = 1; x <= length; x++) {
    if (input[x - 1] < 0x80) {
      tree[x]++;
    }
    size_t parent = x + (x & (~x + 1));
    if (parent <= length) {
      tree[parent] += tree[x];
    }
  }

  uint32_t n = initial_n;
  size_t i = 0;
  int32_t bias = initial_bias;
  size_t h = b;
  for (const auto &[code_point, position] : order) {
    // The decoder's string holds h code points. This one goes at the index
    // equal to the number of them that come before `position` in `input`.
    size_t index = 0;
    for (size_t x = position; x > 0; x -= x & (~x + 1)) {
      index += tree[x];
    }
    // A state <n, i> has rank n * (h + 1) + i. Neither step wraps: `index` is
    // at least `i` when the code point repeats, and otherwise the product is
    // at least h + 1, which is more than `i`.
    uint64_t delta = uint64_t(code_point - n) * (h + 1) + index - i;
    if (delta > 0x7fffffff) {
      return false;
    }
    encode_delta(int32_t(delta), bias, out);
    bias = adapt(int32_t(delta), int32_t(h + 1), h == b);
    n = code_point;
    i = index + 1;
    ++h;
    for (size_t x = position + 1; x <= length; x += x & (~x + 1)) {
      tree[x]++;
    }
  }
  return true;
}

bool utf32_to_punycode(std::u32string_view input, std::string &out) {
  out.reserve(input.size() + out.size());
  uint32_t n = initial_n;
  int32_t d = 0;
  int32_t bias = initial_bias;
  size_t h = 0;
  // first push the ascii content
  for (uint32_t c : input) {
    if (c < 0x80) {
      ++h;
      out.push_back(char(c));
    }
    if (c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) {
      return false;
    }
  }
  size_t b = h;
  if (b > 0) {
    out.push_back('-');
  }
  if (input.size() - b > long_label_threshold) {
    return encode_long_label(input, out, b);
  }
  while (h < input.size()) {
    uint32_t m = 0x10FFFF;
    for (auto code_point : input) {
      if (code_point >= n && code_point < m) m = code_point;
    }

    if ((m - n) > (0x7fffffff - d) / (h + 1)) {
      return false;
    }
    d = d + int32_t((m - n) * (h + 1));
    n = m;
    for (auto c : input) {
      if (c < n) {
        if (d == 0x7fffffff) {
          return false;
        }
        ++d;
      }
      if (c == n) {
        int32_t q = d;
        for (int32_t k = base;; k += base) {
          int32_t t = k <= bias ? tmin : k >= bias + tmax ? tmax : k - bias;

          if (q < t) {
            break;
          }
          out.push_back(digit_to_char(t + ((q - t) % (base - t))));
          q = (q - t) / (base - t);
        }
        out.push_back(digit_to_char(q));
        bias = adapt(d, int32_t(h + 1), h == b);
        d = 0;
        ++h;
      }
    }
    ++d;
    ++n;
  }
  return true;
}

}  // namespace ada::idna