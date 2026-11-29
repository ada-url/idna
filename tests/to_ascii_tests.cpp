#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "ada/idna/punycode.h"
#include "ada/idna/to_ascii.h"
#include "ada/idna/unicode_transcoding.h"
#include "gtest/gtest.h"

class IdnaFileTest : public ::testing::Test {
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

  // Set default filenames that can be overridden in tests
  std::string alternating_filename = "fixtures/to_ascii_alternating.txt";
  std::string invalid_filename = "fixtures/to_ascii_invalid.txt";
};

// Test for valid ASCII conversions from file
TEST_F(IdnaFileTest, AlternatingFileConversions) {
  // Skip test if file doesn't exist
  if (!std::filesystem::exists(alternating_filename)) {
    GTEST_SKIP() << "Test file not found: " << alternating_filename;
  }

  std::string buffer = ReadFile(alternating_filename);
  std::vector<std::string> lines = SplitString(buffer);

  ASSERT_GT(lines.size(), 1) << "File must contain at least 2 lines";

  for (size_t i = 0; i + 1 < lines.size(); i += 2) {
    const std::string& utf8_string = lines[i];
    const std::string& puny_string = lines[i + 1];

    SCOPED_TRACE("Line " + std::to_string(i) + ": " + utf8_string);

    std::string processed = ada::idna::to_ascii(utf8_string);
    EXPECT_EQ(processed, puny_string)
        << "Conversion failed for '" << utf8_string << "'"
        << "\nExpected: " << puny_string << "\nGot: " << processed;
  }
}

// Test for invalid conversions from file
TEST_F(IdnaFileTest, InvalidFileConversions) {
  // Skip test if file doesn't exist
  if (!std::filesystem::exists(invalid_filename)) {
    GTEST_SKIP() << "Test file not found: " << invalid_filename;
  }

  std::string buffer = ReadFile(invalid_filename);
  std::vector<std::string> lines = SplitString(buffer);

  for (size_t i = 0; i < lines.size(); i++) {
    const std::string& utf8_string = lines[i];

    SCOPED_TRACE("Line " + std::to_string(i) + ": " + utf8_string);

    EXPECT_TRUE(ada::idna::to_ascii(utf8_string).empty())
        << "Should have failed for invalid input: " << utf8_string;
  }
}
#define UNICODE16 0
TEST(to_ascii_tests, special_cases) {
  // Test case for Tangut ideograph U+17E68 (𗹨)
#if UNICODE16
  // This test needs to be reviewed for Unicode 16.
  ASSERT_TRUE(ada::idna::to_ascii("\xf0\xaf\xa1\xa8").empty())
      << "Tangut ideograph should result in empty string";
#endif
  // Test case for German capital sharp S (ẞ)
  // We would prefer "\u1E9E" but Visual Studio complains.
  ASSERT_EQ(ada::idna::to_ascii("\xe1\xba\x9e"), "xn--zca")
      << "German capital sharp S should convert to expected Punycode";

  // Test case for soft hyphen (U+00AD)
  ASSERT_TRUE(ada::idna::to_ascii("\u00AD").empty())
      << "Soft hyphen should result in empty string";

  // Test case for replacement character (U+FFFD)
  ASSERT_TRUE(ada::idna::to_ascii("\xef\xbf\xbd.com").empty())
      << "Replacement character in domain should result in empty string";
}

TEST(to_ascii_tests, nfc_reorders_precomposed_starter) {
  // A precomposed starter followed by a combining mark of lower combining class
  // is not in NFC: normalization decomposes the starter and reorders the marks.
  // U+00E1 (a + acute, class 230) then U+0323 (dot below, class 220) normalizes
  // to U+1EA1 (a + dot below) with the acute floating -> xn--lsa752l.
  ASSERT_EQ(ada::idna::to_ascii("\xc3\xa1\xcc\xa3"), "xn--lsa752l")
      << "acute+dot-below should reorder to NFC before punycode";
  // U+015A (S + acute, class 230) then U+0327 (cedilla, class 202).
  ASSERT_EQ(ada::idna::to_ascii("\xc5\x9a\xcc\xa7"), "xn--nga05f")
      << "acute+cedilla should reorder to NFC before punycode";
}

TEST(to_ascii_tests, comma_test) {
  ASSERT_FALSE(ada::idna::to_ascii("128.0,0.1").empty());
}

// Unicode 17 test cases - CJK Extension J code points (U+323B0..U+33479)
TEST(to_ascii_tests, unicode17_cjk_extension_j) {
  // Test case: U+32931 (𲤱) - CJK Extension J character
  // Input: "𲤱20.音.ꡦ1." (U+32931, ASCII, U+97F3, U+A866)
  ASSERT_EQ(ada::idna::to_ascii("\xf0\xb2\xa4\xb1"
                                "20.\xe9\x9f\xb3.\xea\xa1\xa6"
                                "1."),
            "xn--20-9802c.xn--0w5a.xn--1-eg4e.")
      << "CJK Extension J character should be valid in Unicode 17";

  // Test case: Already punycode-encoded version should pass through
  ASSERT_EQ(ada::idna::to_ascii("xn--20-9802c.xn--0w5a.xn--1-eg4e."),
            "xn--20-9802c.xn--0w5a.xn--1-eg4e.")
      << "Punycode version should remain unchanged";

  // Test case: U+32B9A (𲮚) - CJK Extension J with combining marks
  // Input: "𲮚9ꍩ៓.ss" (U+32B9A, ASCII 9, U+A369, U+17D3)
  ASSERT_EQ(ada::idna::to_ascii("\xf0\xb2\xae\x9a"
                                "9\xea\x8d\xa9\xe1\x9f\x93.ss"),
            "xn--9-i0j5967eg3qz.ss")
      << "CJK Extension J with combining marks should convert correctly";

  // Test case: Same as above but with uppercase SS - should normalize to
  // lowercase
  ASSERT_EQ(ada::idna::to_ascii("\xf0\xb2\xae\x9a"
                                "9\xea\x8d\xa9\xe1\x9f\x93.SS"),
            "xn--9-i0j5967eg3qz.ss")
      << "Uppercase SS should normalize to lowercase ss";
}

// Unicode 18 test cases - Small Seal characters (U+3D000..U+3FC3F)
TEST(to_ascii_tests, unicode18_small_seal) {
  EXPECT_EQ(ada::idna::to_ascii("\U0003D000"), "xn--d47r");
  EXPECT_EQ(ada::idna::to_ascii("\U0003FC3F"), "xn--zd7s");
  // U+3FC40 is unassigned.
  EXPECT_TRUE(ada::idna::to_ascii("\U0003FC40").empty());
  // IdnaTestV2.txt 18.0.0: a Small Seal character in a multi-label domain.
  EXPECT_EQ(ada::idna::to_ascii("\U0003E8AC.\u0729.\uCBD95"),
            "xn--t92s.xn--znb.xn--5-y88f");
}

// Regression test for https://github.com/whatwg/url/issues/803
// A label like U+33FF U+33FD followed by ASCII "xn--" encodes to a punycode
// payload starting with "xn--", but the decoded form begins with non-ASCII
// characters -- it is NOT a double-encoded ACE label and must be accepted.
TEST(to_ascii_tests, mixed_label_xn_prefix_regression) {
  // U+33FF = \xe3\x8f\xbf, U+33FD = \xe3\x8f\xbd in UTF-8
  const std::string input = "\xe3\x8f\xbf\xe3\x8f\xbdxn--.example";
  std::string first = ada::idna::to_ascii(input);
  ASSERT_FALSE(first.empty()) << "Mixed IDNA label whose punycode starts with "
                                 "'xn--' must not be rejected";
  // Idempotency: to_ascii applied twice must give the same result.
  std::string second = ada::idna::to_ascii(first);
  ASSERT_EQ(first, second) << "to_ascii must be idempotent";
}

TEST(to_ascii_tests, bidi_regression) {
  // LTR label ending in RTL/AL/AN should fail (Rule 6)
  EXPECT_TRUE(ada::idna::to_ascii("a\u05D0").empty())
      << "LTR + RTL should fail";
  EXPECT_TRUE(ada::idna::to_ascii("a\u0627").empty()) << "LTR + AL should fail";
  EXPECT_TRUE(ada::idna::to_ascii("a\u0661").empty()) << "LTR + AN should fail";

  // RTL + trailing NSM
  EXPECT_TRUE(ada::idna::to_ascii("a\u05D0\u0301").empty())
      << "RTL + trailing NSM should fail";

  // NSM before RTL
  EXPECT_TRUE(ada::idna::to_ascii("a\u0301\u05D0").empty())
      << "NSM before RTL should fail";

  // multiple RTL
  EXPECT_TRUE(ada::idna::to_ascii("a\u05D0\u05D1").empty())
      << "multiple RTL should fail";

  // multi-label
  EXPECT_TRUE(ada::idna::to_ascii("a\u05D0.b").empty())
      << "multi-label should fail";
}

TEST(to_ascii_tests, contextj_joiner_does_not_bypass_bidi) {
  // A ZWNJ preceded by a virama satisfies the ContextJ rule, but that must not
  // short-circuit the Bidi validity check for the rest of the label. Here the
  // label starts with L (U+0915) so it is an LTR label, and the trailing AL
  // (U+0627) violates Rule 5. It must be rejected.
  EXPECT_TRUE(ada::idna::to_ascii("\u0915\u094D\u200C\u0627").empty())
      << "valid ZWNJ must not bypass Bidi rule 5";
  // Same with ZWJ (U+200D).
  EXPECT_TRUE(ada::idna::to_ascii("\u0915\u094D\u200D\u0627").empty())
      << "valid ZWJ must not bypass Bidi rule 5";
  // A contextually valid joiner in an otherwise valid label still converts.
  EXPECT_EQ(ada::idna::to_ascii("\u0915\u094D\u200C\u0916"), "xn--11bc8nw90g")
      << "valid ZWNJ label must still convert";
}

TEST(to_ascii_tests, contextj_checks_every_joiner_and_bidi_rule_1) {
  // Ported from ada-url/ada#1276 and ada-url/ada#1277. A virama before a joiner
  // settles only that joiner: later joiners in the label still need their own
  // ContextJ check, and the RFC 5893 Bidi rule must still run on the label.
  // 'a' (L) + virama + ZWNJ + ZWJ: the ZWJ has no virama before it.
  EXPECT_TRUE(ada::idna::to_ascii("a\u094D\u200C\u200D.example").empty())
      << "a joiner after a valid virama+ZWNJ must still be checked";
  // '1' (EN) + U+05D0 (R) + virama + ZWNJ: the ZWNJ is valid, but Bidi rule 1
  // requires the first character to be L, R or AL.
  EXPECT_TRUE(ada::idna::to_ascii("1\u05D0\u094D\u200C.example").empty())
      << "valid ZWNJ must not bypass Bidi rule 1";
  // Devanagari KA + virama + ZWNJ + KA is valid.
  EXPECT_EQ(ada::idna::to_ascii("\u0915\u094D\u200C\u0915.example"),
            "xn--11ba1ow90g.example")
      << "valid ZWNJ label must still convert";

  // Regression tests from ada-url/ada#1277:
  // 1) U+0644 U+200C U+0073 U+06EF ("\u0644\u200Cs\u06EF"):
  //    ZWNJ is between U+0644 (LAM, D) and U+0073 ('s', U).
  //    Before is D, but after is U (not R or D), violating ContextJ.
  EXPECT_TRUE(ada::idna::to_ascii("\u0644\u200Cs\u06EF").empty())
      << "ZWNJ followed by latin 's' violates ContextJ";
  // 2) U+0061 U+0644 U+200C U+06EF ("a\u0644\u200C\u06EF"):
  //    Label starts with 'a' (L), but contains U+0644 (AL) and U+06EF (AL),
  //    violating Bidi rule 5.
  EXPECT_TRUE(ada::idna::to_ascii("a\u0644\u200C\u06EF").empty())
      << "LTR label containing Arabic letters violates Bidi rule 5";
  // 3) U+0627 U+0BCD U+200D ("\u0627\u0BCD\u200D"):
  //    U+0627 (AL) + U+0BCD (TAMIL SIGN VIRAMA) + U+200D (ZWJ).
  //    ZWJ preceded by virama satisfies ContextJ, but Bidi rule 3 requires
  //    the RTL label to end with R, AL, EN, or AN followed by zero or more NSM.
  //    ZWJ (U+200D) has Bidi property BN, not NSM/R/AL/EN/AN, so it violates
  //    Bidi rule 3.
  EXPECT_TRUE(ada::idna::to_ascii("\u0627\u0BCD\u200D").empty())
      << "RTL label ending with ZWJ violates Bidi rule 3";

  // Hangul LV + T composition regression test from ada-url/idna#104:
  // U+AC00 (가, LV) + U+11A8 (ᆨ, T) -> U+AC01 (각) under NFC.
  // Must produce xn--p39a, not xn--rud7310f.
  EXPECT_EQ(ada::idna::to_ascii("\uAC00\u11A8.example"), "xn--p39a.example");
}

TEST(to_ascii_tests, bidi_domain_checks_every_label) {
  // RFC 5893 applies to every label of a domain that contains an RTL label,
  // including labels that have no R, AL, or AN character of their own.
  // ada-url/ada#1277.
  EXPECT_TRUE(ada::idna::to_ascii("1.\u0627").empty())
      << "EN-leading label in a Bidi domain violates rule 1";
  EXPECT_TRUE(ada::idna::to_ascii("\u0627.1a").empty())
      << "EN-leading label in a Bidi domain violates rule 1";
  EXPECT_TRUE(ada::idna::to_ascii("1a.\u0627").empty());
  // An LTR label that starts with L and ends with L or EN is allowed.
  EXPECT_EQ(ada::idna::to_ascii("example.\u0627"), "example.xn--mgb");
  EXPECT_EQ(ada::idna::to_ascii("a1.\u0627"), "a1.xn--mgb");
  EXPECT_EQ(ada::idna::to_ascii("\u0627.example"), "xn--mgb.example");
  // Not a Bidi domain, so a leading digit is fine.
  EXPECT_EQ(ada::idna::to_ascii("1.example"), "1.example");
  // All-ASCII input, including punycode, stays on the WHATWG fast path.
  EXPECT_EQ(ada::idna::to_ascii("1.xn--mgb"), "1.xn--mgb");
  // The label that breaks the Bidi rule can come before or after the RTL
  // label, and can be Unicode, ASCII or ACE. "\u00F1-" ends with ES (rule 6).
  EXPECT_EQ(ada::idna::to_ascii("\u00F1-.com"), "xn----qga.com");
  EXPECT_TRUE(ada::idna::to_ascii("\u00F1-.\u0627").empty());
  EXPECT_TRUE(ada::idna::to_ascii("\u0627.\u00F1-").empty());
  EXPECT_TRUE(ada::idna::to_ascii("a-.\u0627").empty());
  EXPECT_TRUE(ada::idna::to_ascii("xn----qga.\u0627").empty());
  EXPECT_TRUE(ada::idna::to_ascii("\u0627.xn----qga").empty());
  EXPECT_EQ(ada::idna::to_ascii("\u00F1.xn--zca.\u0627"),
            "xn--ida.xn--zca.xn--mgb");
  // An RTL ACE label makes the domain a Bidi domain too.
  EXPECT_TRUE(ada::idna::to_ascii("\u00F1-.xn--mgb").empty());
  EXPECT_EQ(ada::idna::to_ascii("\u00F1.xn--mgb"), "xn--ida.xn--mgb");
}

TEST(to_ascii_tests, contextj_viramas_from_newer_unicode) {
  // Any Canonical_Combining_Class=Virama (9) character allows a following
  // ZWNJ or ZWJ (RFC 5892 Appendix A). Each label is letter + virama + joiner
  // + letter.
  struct virama_case {
    const char* zwnj_input;
    const char* zwnj_output;
    const char* zwj_input;
    const char* zwj_output;
  };
  const virama_case cases[] = {
      // U+1715 TAGALOG SIGN PAMUDPOD
      {"\u1703\u1715\u200C\u1703", "xn--xyea7c825c", "\u1703\u1715\u200D\u1703",
       "xn--xyea7cv35c"},
      // U+11070 BRAHMI SIGN OLD TAMIL VIRAMA
      {"\U00011013\U00011070\u200C\U00011013", "xn--0ug4565gba48a",
       "\U00011013\U00011070\u200D\U00011013", "xn--1ug2565gba48a"},
      // U+113CE TULU-TIGALARI SIGN VIRAMA
      {"\U00011392\U000113CE\u200C\U00011392", "xn--0ug0307gba2v",
       "\U00011392\U000113CE\u200D\U00011392", "xn--1ugy307gba2v"},
      // U+113CF TULU-TIGALARI SIGN LOOPED VIRAMA
      {"\U00011392\U000113CF\u200C\U00011392", "xn--0ug0307gba6v",
       "\U00011392\U000113CF\u200D\U00011392", "xn--1ugy307gba6v"},
      // U+113D0 TULU-TIGALARI CONJOINER
      {"\U00011392\U000113D0\u200C\U00011392", "xn--0ug0307gba0w",
       "\U00011392\U000113D0\u200D\U00011392", "xn--1ugy307gba0w"},
      // U+11F41 KAWI SIGN KILLER
      {"\U00011F12\U00011F41\u200C\U00011F12", "xn--0ugz651hba0q",
       "\U00011F12\U00011F41\u200D\U00011F12", "xn--1ugx651hba0q"},
      // U+11F42 KAWI CONJOINER
      {"\U00011F12\U00011F42\u200C\U00011F12", "xn--0ugz651hba4q",
       "\U00011F12\U00011F42\u200D\U00011F12", "xn--1ugx651hba4q"},
      // U+1612F GURUNG KHEMA SIGN THOLHOMA
      {"\U00016101\U0001612F\u200C\U00016101", "xn--0ug9257jba6p",
       "\U00016101\U0001612F\u200D\U00016101", "xn--1ug7257jba6p"},
  };
  for (const virama_case& c : cases) {
    EXPECT_EQ(ada::idna::to_ascii(c.zwnj_input), c.zwnj_output);
    EXPECT_EQ(ada::idna::to_ascii(c.zwj_input), c.zwj_output);
  }
}

TEST(to_ascii_tests, contextj_joining_types) {
  // ZWNJ between a Joining_Type L or D character and an R or D character.
  EXPECT_EQ(ada::idna::to_ascii("\u07CA\u200C\u07CB"), "xn--lsbc047p")
      << "N'Ko";
  EXPECT_EQ(ada::idna::to_ascii("\U00010AC0\u200C\U00010AC1"), "xn--0ug8553gea")
      << "Manichaean";
  EXPECT_EQ(ada::idna::to_ascii("\U00010D01\u200C\U00010D02"), "xn--0ug5444gea")
      << "Hanifi Rohingya";
  EXPECT_EQ(ada::idna::to_ascii("\U00010F30\u200C\U00010F31"), "xn--0ug5035gea")
      << "Sogdian";
  EXPECT_EQ(ada::idna::to_ascii("\U00010F70\u200C\U00010F71"), "xn--0ug3045gea")
      << "Old Uyghur";
  EXPECT_EQ(ada::idna::to_ascii("\U00010FB0\u200C\U00010FB0"), "xn--0ug1055gba")
      << "Chorasmian";
  EXPECT_EQ(ada::idna::to_ascii("\U0001E922\u200C\U0001E923"), "xn--0ug1411pea")
      << "Adlam";
  EXPECT_EQ(ada::idna::to_ascii("\u0886\u200C\u0886"), "xn--yxba971p")
      << "Arabic Extended-B";
  // U+10ED9 ARABIC CROWN LETTER BEH (Unicode 18) is left-joining: it may come
  // before a ZWNJ but not after one.
  EXPECT_EQ(ada::idna::to_ascii("\U00010ED9\u200C\u0628"), "xn--ngb963k752o");
  EXPECT_TRUE(ada::idna::to_ascii("\u0628\u200C\U00010ED9").empty());
}

TEST(to_ascii_tests, contextj_transparent_characters) {
  // Only Joining_Type T characters may come between the ZWNJ and the joining
  // characters around it: (L|D) T* ZWNJ T* (R|D).
  EXPECT_EQ(ada::idna::to_ascii("\u0628\u064E\u200C\u0628"), "xn--ngba7iz95i");
  EXPECT_EQ(ada::idna::to_ascii("\u0628\u200C\u064E\u0628"), "xn--ngba7iy95i");
  EXPECT_EQ(ada::idna::to_ascii("\u0628\u064E\u0651\u200C\u0628"),
            "xn--ngba7im9404a");
  // U+0627 ALEF (R) directly before the ZWNJ.
  EXPECT_TRUE(ada::idna::to_ascii("\u0628\u0627\u200C\u0628").empty());
  // U+0621 HAMZA (U) directly after the ZWNJ.
  EXPECT_TRUE(ada::idna::to_ascii("\u0628\u200C\u0621\u0628").empty());
}

// Helper: domain-to-ASCII as URL Standard callers use it (to_ascii + forbidden
// domain code point filter). Empty string means failure.
static std::string domain_to_ascii(std::string_view input) {
  std::string out = ada::idna::to_ascii(input);
  if (ada::idna::contains_forbidden_domain_code_point(out)) {
    return "";
  }
  return out;
}

// Regression tests for the WHATWG URL "domain to ASCII" web-compatibility
// carve-out: when the input domain is an ASCII string (beStrict = false), the
// result is the input lowercased, regardless of Unicode ToASCII's outcome. An
// ACE ("xn--") label may decode yet still fail IDNA validity criteria and must
// nevertheless be accepted as-is.
// See https://url.spec.whatwg.org/#concept-domain-to-ascii
//
// Cases below are drawn from:
// - WPT toascii.json (vendored as fixtures/toascii.json)
// - WPT IdnaTestV2.json carve-out flips (null -> pass-through)
// - WPT urltestdata.json hostnames that flipped failure -> success in Ada
// - WPT setters_tests.json host/hostname "xn--" acceptance
// - Ada URLPattern hostname unit tests (xn--a / XN--A)
TEST(to_ascii_tests, ascii_xn_carveout) {
  // --- Bare / empty ACE payload ---
  // Bare ACE prefix: the Punycode payload is empty. Previously rejected.
  // WPT setters_tests / urltestdata: host "xn--" is accepted.
  EXPECT_EQ(ada::idna::to_ascii("xn--"), "xn--");
  EXPECT_EQ(domain_to_ascii("xn--"), "xn--");
  EXPECT_EQ(ada::idna::to_ascii("XN--"), "xn--");
  // Trailing hyphen only in the ACE payload.
  EXPECT_EQ(ada::idna::to_ascii("xn---"), "xn---");

  // --- Invalid Punycode (decode failure) ---
  // WPT toascii.json "Invalid Punycode": the ACE segment does not decode.
  // Ada URLPattern hostname "xn--a" must be accepted as "xn--a".
  EXPECT_EQ(ada::idna::to_ascii("xn--a"), "xn--a");
  EXPECT_EQ(domain_to_ascii("xn--a"), "xn--a");
  EXPECT_EQ(ada::idna::to_ascii("XN--A"), "xn--a");
  EXPECT_EQ(ada::idna::to_ascii("Xn--a"), "xn--a");
  // Same invalid ACE as a label of a larger domain (IdnaTestV2 V7 / toascii).
  EXPECT_EQ(ada::idna::to_ascii("xn--a.pt"), "xn--a.pt");
  EXPECT_EQ(ada::idna::to_ascii("xn--a.xn--zca"), "xn--a.xn--zca");
  // Invalid ACE with trailing junk that remains ASCII (toascii.json).
  EXPECT_EQ(ada::idna::to_ascii("xn--ls8h="), "xn--ls8h=");
  // Invalid ACE that is pure digits after prefix (IdnaTestV2 / toascii).
  EXPECT_EQ(ada::idna::to_ascii("xn--0"), "xn--0");
  EXPECT_EQ(ada::idna::to_ascii("xn--0.com"), "xn--0.com");
  EXPECT_EQ(ada::idna::to_ascii("xn--0.pt"), "xn--0.pt");

  // --- Decode succeeds but IDNA validity fails (ContextJ / mapped / etc.) ---
  // ContextJ (C1): xn--ab-j1t decodes to "a\u200Cb" (ZWNJ not preceded by a
  // virama). Previously rejected; now accepted as-is.
  EXPECT_EQ(ada::idna::to_ascii("xn--ab-j1t"), "xn--ab-j1t");
  // ContextJ (C2): ZWJ variant.
  EXPECT_EQ(ada::idna::to_ascii("xn--ab-m1t"), "xn--ab-m1t");
  // V1 / other validity failures that remain pure-ASCII ACE forms.
  EXPECT_EQ(ada::idna::to_ascii("xn--u-ccb"), "xn--u-ccb");
  EXPECT_EQ(ada::idna::to_ascii("xn--acom-0w1b"), "xn--acom-0w1b");
  EXPECT_EQ(ada::idna::to_ascii("xn--a-ecp.ru"), "xn--a-ecp.ru");
  EXPECT_EQ(ada::idna::to_ascii("xn--xn--a--gua.pt"), "xn--xn--a--gua.pt");
  // Joiners ACE still accepted when input is pure ASCII (toascii CheckJoiners).
  EXPECT_EQ(ada::idna::to_ascii("xn--1ug.example"), "xn--1ug.example");
  EXPECT_EQ(ada::idna::to_ascii("xn--1ug"), "xn--1ug");
  // Bidi ACE form accepted as ASCII (toascii CheckBidi counterpart).
  EXPECT_EQ(ada::idna::to_ascii("xn--a-yoc"), "xn--a-yoc");
  // U+FFFD encoded in Punycode is pure ASCII input -> accepted (toascii).
  EXPECT_EQ(ada::idna::to_ascii("xn--zn7c.com"), "xn--zn7c.com");

  // Decoded label has code points with "mapped" status (enclosed CJK), so the
  // ACE form is non-canonical. Previously rejected; now accepted as-is.
  // From Ada WPT urltestdata.json (failure -> success under carve-out).
  EXPECT_EQ(ada::idna::to_ascii("a.b.c.xn--pokxncvks"), "a.b.c.xn--pokxncvks");
  EXPECT_EQ(ada::idna::to_ascii("10.0.0.xn--pokxncvks"),
            "10.0.0.xn--pokxncvks");

  // The URL spec's own example: xn--8i7caa decodes to fullwidth "www", whose
  // code points have "mapped" status.
  EXPECT_EQ(ada::idna::to_ascii("xn--8i7caa"), "xn--8i7caa");

  // Double-encoded ACE prefix forms that remain pure ASCII (IdnaTestV2 flips).
  EXPECT_EQ(ada::idna::to_ascii("xn--xn--bss-7z6ccid"), "xn--xn--bss-7z6ccid");
  EXPECT_EQ(ada::idna::to_ascii("xn--xn---epa"), "xn--xn---epa");
  EXPECT_EQ(ada::idna::to_ascii("xn--ASCII-"), "xn--ascii-");
  EXPECT_EQ(ada::idna::to_ascii("xn--unicode-.org"), "xn--unicode-.org");

  // Long ACE labels that previously failed validity (IdnaTestV2 C1/C2/A4).
  EXPECT_EQ(
      ada::idna::to_ascii(
          "1.xn--"
          "assbcssssssssdssssssssssssssssessssssssssssssssssssxssssssssssss"
          "ssssssssysssssssssssssssssz-pxq1419aa69989dba9gc"),
      "1.xn--"
      "assbcssssssssdssssssssssssssssessssssssssssssssssssxssssssssssssssss"
      "ssssysssssssssssssssssz-pxq1419aa69989dba9gc");
  EXPECT_EQ(
      ada::idna::to_ascii(
          "1.xn--abcdexyz-qyacaaabaaaaaaabaaaaaaaaabaaaaaaaaabaaaaaaaa010ze"
          "2isb1140zba8cc"),
      "1.xn--abcdexyz-qyacaaabaaaaaaabaaaaaaaaabaaaaaaaaabaaaaaaaa010ze2isb"
      "1140zba8cc");

  // --- Case folding of ACE prefixes (urltestdata mixed-case hostnames) ---
  EXPECT_EQ(ada::idna::to_ascii("a.b.c.XN--pokxncvks"), "a.b.c.xn--pokxncvks");
  EXPECT_EQ(ada::idna::to_ascii("a.b.c.Xn--pokxncvks"), "a.b.c.xn--pokxncvks");
  EXPECT_EQ(ada::idna::to_ascii("10.0.0.XN--pokxncvks"),
            "10.0.0.xn--pokxncvks");
  EXPECT_EQ(ada::idna::to_ascii("10.0.0.xN--pokxncvks"),
            "10.0.0.xn--pokxncvks");

  // --- Ordinary pure-ASCII domains ---
  EXPECT_EQ(ada::idna::to_ascii("EXAMPLE.COM"), "example.com");
  EXPECT_EQ(ada::idna::to_ascii("gOoGle.com"), "google.com");
  // Labels with hyphens in 3rd/4th position (toascii.json, UseSTD3=false).
  EXPECT_EQ(ada::idna::to_ascii("aa--"), "aa--");
  EXPECT_EQ(ada::idna::to_ascii("ab--c"), "ab--c");
  EXPECT_EQ(ada::idna::to_ascii("ab--cd.com"), "ab--cd.com");
  // Leading / trailing hyphen labels (toascii.json).
  EXPECT_EQ(ada::idna::to_ascii("-x"), "-x");
  EXPECT_EQ(ada::idna::to_ascii("-foo.bar.com"), "-foo.bar.com");
  EXPECT_EQ(ada::idna::to_ascii("foo-.bar.com"), "foo-.bar.com");
  // Empty labels between dots (toascii.json).
  EXPECT_EQ(ada::idna::to_ascii("x..xn--zca"), "x..xn--zca");
  EXPECT_EQ(ada::idna::to_ascii("-x.xn--zca"), "-x.xn--zca");
  EXPECT_EQ(ada::idna::to_ascii("x-.xn--zca"), "x-.xn--zca");
  EXPECT_EQ(ada::idna::to_ascii("ab--c.xn--zca"), "ab--c.xn--zca");
  EXPECT_EQ(ada::idna::to_ascii("xn--zca.xn--zca"), "xn--zca.xn--zca");

  // Overlong labels / domains (toascii.json): still pure ASCII -> accepted.
  EXPECT_EQ(
      ada::idna::to_ascii(
          "x01234567890123456789012345678901234567890123456789012345678901"
          "x"),
      "x01234567890123456789012345678901234567890123456789012345678901x");
  EXPECT_EQ(
      ada::idna::to_ascii(
          "x01234567890123456789012345678901234567890123456789012345678901x."
          "xn--zca"),
      "x01234567890123456789012345678901234567890123456789012345678901x.xn--"
      "zca");

  // --- Idempotency ---
  const std::string once = ada::idna::to_ascii("xn--ab-j1t");
  EXPECT_EQ(ada::idna::to_ascii(once), once);
  EXPECT_EQ(ada::idna::to_ascii("xn--a"), "xn--a");
  EXPECT_EQ(ada::idna::to_ascii(ada::idna::to_ascii("a.b.c.XN--pokxncvks")),
            "a.b.c.xn--pokxncvks");
  EXPECT_EQ(ada::idna::to_ascii(ada::idna::to_ascii("XN--")), "xn--");
}

// Table-driven mirror of the Ada urltestdata / setters carve-out hostnames:
// every entry was previously failure (or rejected by set_host) and must now
// round-trip through to_ascii as a lowercased ASCII domain.
TEST(to_ascii_tests, ada_wpt_urltestdata_carveout_hosts) {
  static constexpr std::pair<const char*, const char*> kCases[] = {
      // urltestdata.json: mapped-status ACE labels
      {"a.b.c.xn--pokxncvks", "a.b.c.xn--pokxncvks"},
      {"10.0.0.xn--pokxncvks", "10.0.0.xn--pokxncvks"},
      {"a.b.c.XN--pokxncvks", "a.b.c.xn--pokxncvks"},
      {"a.b.c.Xn--pokxncvks", "a.b.c.xn--pokxncvks"},
      {"10.0.0.XN--pokxncvks", "10.0.0.xn--pokxncvks"},
      {"10.0.0.xN--pokxncvks", "10.0.0.xn--pokxncvks"},
      // urltestdata.json / setters_tests.json: bare xn--
      {"xn--", "xn--"},
      {"XN--", "xn--"},
      // file:// and https:// hosts that flipped failure -> success
      {"xn--", "xn--"},
  };
  for (const auto& [input, expected] : kCases) {
    SCOPED_TRACE(input);
    EXPECT_EQ(domain_to_ascii(input), expected);
    // Second application is a no-op (already lowercased ASCII).
    EXPECT_EQ(domain_to_ascii(domain_to_ascii(input)), expected);
  }
}

// The ASCII carve-out must NOT relax validation for non-ASCII inputs: those go
// through full UTS#46 validation. Contrast xn--ab-j1t (ASCII, accepted above)
// with its decoded form "a\u200Cb" supplied directly (non-ASCII, rejected).
// Also covers toascii.json cases that remain failures for non-ASCII input.
TEST(to_ascii_tests, non_ascii_inputs_still_validated) {
  // ZWNJ (U+200C) without a preceding virama: ContextJ (C1) violation.
  EXPECT_TRUE(ada::idna::to_ascii("a\u200Cb").empty())
      << "non-ASCII ContextJ violation should still fail";

  // LTR label containing an RTL code point: Bidi rule violation.
  EXPECT_TRUE(ada::idna::to_ascii("a\u05D0").empty())
      << "non-ASCII Bidi violation should still fail";

  // toascii.json: CheckJoiners is true — bare ZWJ label fails.
  EXPECT_TRUE(ada::idna::to_ascii("\u200D.example").empty())
      << "non-ASCII ZWJ joiner should still fail";

  // toascii.json: CheckBidi is true — Arabic + Latin fails.
  EXPECT_TRUE(ada::idna::to_ascii("يa").empty())
      << "non-ASCII Bidi (Arabic+Latin) should still fail";

  // toascii.json: U+FFFD literal fails; contrast ACE form xn--zn7c.com above.
  EXPECT_TRUE(ada::idna::to_ascii("\uFFFD.com").empty())
      << "U+FFFD in domain should still fail";

  // toascii.json: Invalid Punycode containing non-ASCII (xn--tešla) fails.
  // UTF-8 for "xn--tešla" (š = U+0161 = C5 A1).
  EXPECT_TRUE(ada::idna::to_ascii("xn--te\xc5\xa1la").empty())
      << "invalid punycode with non-ASCII must not use the ASCII carve-out";

  // toascii.json: xn--a.ß mixes invalid ACE with non-ASCII sharp-s -> fail.
  EXPECT_TRUE(ada::idna::to_ascii("xn--a.\xc3\x9f").empty())
      << "mixed invalid ACE + non-ASCII label should still fail";
}

// The combining mark, Bidi and normalization tables must cover the same
// Unicode version as the mapping table (ada-url/idna#97).
TEST(to_ascii_tests, leading_combining_mark_from_newer_unicode) {
  // A label must not begin with a combining mark (General_Category M).
  EXPECT_TRUE(ada::idna::to_ascii("\u0301a").empty()) << "Unicode 1.1 mark";
  EXPECT_TRUE(ada::idna::to_ascii("\u08CBa").empty()) << "Unicode 14 mark";
  EXPECT_TRUE(ada::idna::to_ascii("\u0897a").empty()) << "Unicode 16 mark";
  EXPECT_TRUE(ada::idna::to_ascii("\u1AE0a").empty()) << "Unicode 17 mark";
  EXPECT_TRUE(ada::idna::to_ascii("\u1ADEa").empty()) << "Unicode 18 mark";
  // The same mark after a base character is valid.
  EXPECT_EQ(ada::idna::to_ascii("a\u08CB"), "xn--a-mqd");
  EXPECT_EQ(ada::idna::to_ascii("a\u1ADE"), "xn--a-09k");
}

TEST(to_ascii_tests, rtl_characters_from_newer_unicode) {
  // An RTL label must not contain an L character such as 'a'.
  EXPECT_TRUE(ada::idna::to_ascii("\u0870a").empty()) << "Unicode 14 AL";
  EXPECT_TRUE(ada::idna::to_ascii("\U00010D4Aa").empty()) << "Unicode 16 R";
  EXPECT_TRUE(ada::idna::to_ascii("\U00010940a").empty()) << "Unicode 17 R";
  EXPECT_TRUE(ada::idna::to_ascii("\U00010ED9a").empty()) << "Unicode 18 AL";
  // An LTR label must not contain an R or AL character.
  EXPECT_TRUE(ada::idna::to_ascii("a\U00010940").empty()) << "Unicode 17 R";
  EXPECT_TRUE(ada::idna::to_ascii("a\U00010ED9").empty()) << "Unicode 18 AL";
  // RTL labels made of these characters are valid.
  EXPECT_EQ(ada::idna::to_ascii("\u0870\u0871"), "xn--cxbc");
  EXPECT_EQ(ada::idna::to_ascii("\U00010D4A\U00010D4B"), "xn--9f0dc");
  EXPECT_EQ(ada::idna::to_ascii("\U00010940\U00010941"), "xn--ql9cc");
  EXPECT_EQ(ada::idna::to_ascii("\U00010ED9\U00010EDA"), "xn--or0dc");
}

TEST(to_ascii_tests, bidi_class_changes_in_unicode18) {
  // Unicode 18 changes U+1B3A BALINESE VOWEL SIGN RA REPA from NSM to L, so it
  // may no longer follow an R character in an RTL label.
  EXPECT_TRUE(ada::idna::to_ascii("\u05D0\u1B3A").empty());
  EXPECT_EQ(ada::idna::to_ascii("\u1B13\u1B3A"), "xn--ntf8e");
}

TEST(to_ascii_tests, unicode18_canonical_ordering) {
  // U+05C8 (ccc 10) and U+05C9 (ccc 21) are new Hebrew points; NFC sorts them
  // by combining class.
  EXPECT_EQ(ada::idna::to_ascii("\u05D0\u05C8\u05C9"), "xn--wdbct");
  EXPECT_EQ(ada::idna::to_ascii("\u05D0\u05C9\u05C8"), "xn--wdbct");
}

TEST(to_ascii_tests, unicode16_canonical_composition) {
  // U+1611E U+1611E composes to U+16121 GURUNG KHEMA VOWEL SIGN U, so both
  // spellings are the same host.
  EXPECT_EQ(ada::idna::to_ascii("a\U0001611E\U0001611E"), "xn--a-rn1m");
  EXPECT_EQ(ada::idna::to_ascii("a\U00016121"), "xn--a-rn1m");
  // U+1611E U+16121 is U+1611E U+1611E U+1611E, which normalizes to
  // U+16121 U+1611E.
  EXPECT_EQ(ada::idna::to_ascii("a\U0001611E\U00016121"), "xn--a-ln1mia");
  EXPECT_EQ(ada::idna::to_ascii("a\U00016121\U0001611E"), "xn--a-ln1mia");
  // U+16D68 is U+16D67 U+16D67: U+16D63 U+16D68 normalizes to U+16D6A.
  EXPECT_EQ(ada::idna::to_ascii("a\U00016D63\U00016D68"), "xn--a-hs6m");
  EXPECT_EQ(ada::idna::to_ascii("a\U00016D6A"), "xn--a-hs6m");
}
