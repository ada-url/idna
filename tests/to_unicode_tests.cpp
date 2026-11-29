#include "gtest/gtest.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "ada/idna/to_ascii.h"
#include "ada/idna/to_unicode.h"

// Global variables for file paths that can be set via environment variables
std::string GetUnicodeFilename() {
  const char* env_file = std::getenv("IDNA_UNICODE_FILE");
  return env_file ? std::string(env_file)
                  : "fixtures/to_unicode_alternating.txt";
}

class IdnaToUnicodeTest : public ::testing::Test {
 protected:
  // Helper function to read a file
  static std::string ReadFile(const std::string& filename) {
    constexpr auto read_size = std::size_t(4096);
    auto stream = std::ifstream(filename.c_str());
    stream.exceptions(std::ios_base::badbit);
    auto out = std::string();
    auto buf = std::string(read_size, '\0');
    while (stream.read(&buf[0], read_size)) {
      out.append(buf, 0, size_t(stream.gcount()));
    }
    out.append(buf, 0, size_t(stream.gcount()));
    return out;
  }

  // Helper function to split a string by newlines
  static std::vector<std::string> SplitString(const std::string& str) {
    auto result = std::vector<std::string>{};
    auto ss = std::stringstream{str};
    for (std::string line; std::getline(ss, line, '\n');) {
      result.push_back(line);
    }
    return result;
  }
};

// Labels whose punycode decodes to pure ASCII (e.g. "xn--abc-" -> "abc") must
// NOT be emitted as the decoded form — they should stay in their original
// xn-- form. Per UTS #46, the decoded label must round-trip through mapping,
// normalization, and validity; an ASCII-only decoding implies a malformed
// xn-- label.
TEST(IdnaToUnicodeValidation, PunycodeDecodingToAsciiIsRejected) {
  EXPECT_EQ(ada::idna::to_unicode("xn--abc-"), "xn--abc-");
}

// A genuine non-ASCII punycode label should still decode normally.
TEST(IdnaToUnicodeValidation, ValidPunycodeStillDecodes) {
  // xn--maana-pta -> mañana
  EXPECT_EQ(ada::idna::to_unicode("xn--maana-pta"), "mañana");
}

// Test for Unicode conversions from file
TEST_F(IdnaToUnicodeTest, AlternatingFileConversions) {
  std::string filename = GetUnicodeFilename();

  // Skip test if file doesn't exist
  if (!std::filesystem::exists(filename)) {
    GTEST_SKIP() << "Test file not found: " << filename;
  }

  std::string buffer = ReadFile(filename);
  std::vector<std::string> lines = SplitString(buffer);

  ASSERT_GE(lines.size(), 2) << "File must contain at least 2 lines";

  for (size_t i = 0; i + 1 < lines.size(); i += 2) {
    const std::string& input = lines[i];
    const std::string& output = lines[i + 1];

    SCOPED_TRACE("Line " + std::to_string(i) + ": " + input);
    ASSERT_EQ(ada::idna::to_unicode(input), output);
  }
}

TEST_F(IdnaToUnicodeTest, BidiDomainKeepsOriginalWhenAsciiLabelFails) {
  // "1.xn--mgb" decodes to "1." + U+0627. The digit label violates RFC 5893
  // rule 1 because the domain is a Bidi domain, so ToUnicode keeps the input.
  EXPECT_EQ(ada::idna::to_unicode("1.xn--mgb"), "1.xn--mgb");
  EXPECT_EQ(ada::idna::to_unicode("xn--mgb.1a"), "xn--mgb.1a");
  // "example" satisfies the LTR Bidi rules, so the RTL label is converted.
  EXPECT_EQ(ada::idna::to_unicode("example.xn--mgb"), "example.\u0627");
  EXPECT_EQ(ada::idna::to_unicode("xn--mgb.example"), "\u0627.example");
}

TEST_F(IdnaToUnicodeTest, BidiDomainDecidedByLaterLabel) {
  // "xn----qga" is "ñ-": valid on its own, but RFC 5893 rule 6 requires an LTR
  // label in a Bidi domain to end with L or EN. Whether the domain is a Bidi
  // domain can depend on a label after it, so the label stays encoded then.
  EXPECT_EQ(ada::idna::to_unicode("xn----qga.com"), "\u00F1-.com");
  EXPECT_EQ(ada::idna::to_unicode("xn----qga.xn--mgb"), "xn----qga.\u0627");
  EXPECT_EQ(ada::idna::to_unicode("xn--mgb.xn----qga"), "\u0627.xn----qga");
  EXPECT_EQ(ada::idna::to_unicode("xn----qga.\u0627"), "xn----qga.\u0627");
  EXPECT_EQ(ada::idna::to_unicode("example.xn--mgb.xn--zca"),
            "example.\u0627.\u00DF");
  EXPECT_EQ(ada::idna::to_unicode("xn--zca.xn--4db"), "\u00DF.\u05D0");
}

TEST_F(IdnaToUnicodeTest, UnicodeRtlLabelMakesBidiDomain) {
  // A label that is not ACE is kept as is, but an RTL one still makes the
  // domain a Bidi domain, so "1" (rule 1) fails ToUnicode for the whole input.
  EXPECT_EQ(ada::idna::to_unicode("1.xn--zca.\u05D0"), "1.xn--zca.\u05D0");
  EXPECT_EQ(ada::idna::to_unicode("a.xn--zca.\u05D0"), "a.\u00DF.\u05D0");
  const std::string long_rtl = "1.xn--zca." + std::string(70, 'a') + "\u05D0";
  EXPECT_EQ(ada::idna::to_unicode(long_rtl), long_rtl);
  // CJK, Latin and Cyrillic labels are not RTL.
  EXPECT_EQ(ada::idna::to_unicode("1.xn--zca.\u65E5\u672C"),
            "1.\u00DF.\u65E5\u672C");
  EXPECT_EQ(ada::idna::to_unicode("1.xn--zca.\u00FC\u0436"),
            "1.\u00DF.\u00FC\u0436");
  // A truncated U+05D0 is invalid UTF-8, which has no RTL character.
  EXPECT_EQ(ada::idna::to_unicode("1.xn--zca.\xD7"), "1.\u00DF.\xD7");
}

TEST_F(IdnaToUnicodeTest, InvalidRtlLabelMakesBidiDomain) {
  // "xn--lsa62n" is U+0301 U+0627: it begins with a combining mark, so it is
  // not decoded, but it is still an RTL label.
  EXPECT_EQ(ada::idna::to_unicode("1.xn--lsa62n.xn--zca"),
            "1.xn--lsa62n.xn--zca");
  EXPECT_EQ(ada::idna::to_unicode("xn--zca.1.xn--lsa62n"),
            "xn--zca.1.xn--lsa62n");
  EXPECT_EQ(ada::idna::to_unicode("a.xn--lsa62n.xn--zca"),
            "a.xn--lsa62n.\u00DF");
}
