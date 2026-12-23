#include "gtest/gtest.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "ada/idna/punycode.h"
#include "ada/idna/unicode_transcoding.h"

// Global function to get filename from environment or use default
std::string GetPunycodeFilename() {
  const char* env_file = std::getenv("IDNA_PUNYCODE_FILE");
  return env_file ? std::string(env_file)
                  : "fixtures/utf8_punycode_alternating.txt";
}

class PunycodeTest : public ::testing::Test {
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

// Test for Punycode transcoding from file
TEST_F(PunycodeTest, AlternatingFileTranscoding) {
  std::string filename = GetPunycodeFilename();

  // Skip test if file doesn't exist
  if (!std::filesystem::exists(filename)) {
    GTEST_SKIP() << "Test file not found: " << filename;
    return;
  }

  std::string buffer = ReadFile(filename);
  std::vector<std::string> lines = SplitString(buffer);

  ASSERT_GE(lines.size(), 2) << "File must contain at least 2 lines";

  for (size_t i = 0; i + 1 < lines.size(); i += 2) {
    std::string utf8_string = lines[i];
    std::string puny_string = lines[i + 1];

    SCOPED_TRACE("Line " + std::to_string(i) + ": UTF-8 = '" + utf8_string +
                 "', Punycode = '" + puny_string + "'");

    std::cout << "processing " << puny_string << std::endl;

    // Test UTF-8 <=> UTF-32 roundtrip
    size_t utf32_length = ada::idna::utf32_length_from_utf8(utf8_string.data(),
                                                            utf8_string.size());
    std::u32string utf32(utf32_length, '\0');
    ada::idna::utf8_to_utf32(utf8_string.data(), utf8_string.size(),
                             utf32.data());

    std::string tmp(utf8_string.size(), '\0');
    ada::idna::utf32_to_utf8(utf32.data(), utf32_length, tmp.data());

    EXPECT_EQ(tmp, utf8_string) << "bad utf-8 <==> utf-32 transcoding";

    // Test UTF-32 => Punycode
    std::string puny;
    bool is_ok1 = ada::idna::utf32_to_punycode(utf32, puny);

    EXPECT_TRUE(is_ok1) << "bad utf-32 => punycode transcoding";
    EXPECT_EQ(puny, puny_string) << "punycode mismatch";

    // Test Punycode => UTF-32
    std::u32string utf32back;
    bool is_ok2 = ada::idna::punycode_to_utf32(puny, utf32back);

    EXPECT_TRUE(is_ok2) << "bad punycode => utf-32 transcoding";

    // Test roundtrip Punycode
    std::string punyback;
    bool is_ok3 = ada::idna::utf32_to_punycode(utf32back, punyback);

    EXPECT_TRUE(is_ok3) << "bad utf-32 => punycode transcoding (second time)";
    EXPECT_EQ(punyback, puny)
        << "bad punycode => utf-32 => punycode transcoding";

    // Test full roundtrip back to UTF-8
    size_t utf8_length =
        ada::idna::utf8_length_from_utf32(utf32back.data(), utf32back.size());
    std::string finalutf8(utf8_length, '\0');
    ada::idna::utf32_to_utf8(utf32back.data(), utf32back.size(),
                             finalutf8.data());

    EXPECT_EQ(finalutf8, utf8_string)
        << "bad roundtrip utf8 => utf8 transcoding";
  }
}

TEST(punycode_tests, leading_delimiter_is_invalid) {
  // RFC 3492 section 6.2 / appendix C: the delimiter is only consumed if at
  // least one basic code point precedes it. A leading "-" therefore starts
  // the encoded part, is not a digit, and the input is invalid.
  std::u32string out;
  EXPECT_FALSE(ada::idna::punycode_to_utf32("-dddddddd", out));
  EXPECT_FALSE(ada::idna::punycode_to_utf32("-a", out));
  EXPECT_FALSE(ada::idna::punycode_to_utf32("-", out));
  // Without the leading delimiter these are valid.
  out.clear();
  EXPECT_TRUE(ada::idna::punycode_to_utf32("dddddddd", out));
  EXPECT_EQ(out, std::u32string(U"\u0F4C\u0F49\u0F4B\u0F4A\u0F4C\u0F47"));
  out.clear();
  EXPECT_TRUE(ada::idna::punycode_to_utf32("a", out));
  EXPECT_EQ(out, std::u32string(U"\u0080"));
  // Basic code points, then delimiter, then encoded part.
  out.clear();
  EXPECT_TRUE(ada::idna::punycode_to_utf32("-q----jra", out));
  EXPECT_EQ(out, std::u32string(U"-q--\u00E4-"));
}

// Labels with more than 64 non-basic code points take the sorted encoder.
// Its output must be the RFC 3492 reference encoding.
TEST(punycode_tests, long_label_matches_reference_encoding) {
  std::u32string label;
  for (char32_t i = 0; i < 100; i++) {
    label.push_back(U'a' + i % 26);
    label.push_back(0x4E00 + (i * 37) % 200);
  }
  // Produced by the reference loop (one pass per distinct code point).
  const std::string expected =
      "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijkl"
      "mnopqrstuvwxyzabcdefghijklmnopqrstuv-v194nkoanczdxdv6aqczdu7aqc1"
      "d2d63avc4d5d39awc4d5dx4a1c7d8du0b2cres1b4cteue15a7csete01bedvewe"
      "07ahdyeze53bkd1e24bmdze0e63bmd2e24bod4e5et0bud7e8e56bodpf25bqd8e"
      "9e36btdpfy7bvdrfsf22b4dufvfz9b1dxfu0c3dzf0fu9b6dxfo0c8dzf0f74bce"
      "2f3fn2cfe5f";
  std::string out;
  ASSERT_TRUE(ada::idna::utf32_to_punycode(label, out));
  EXPECT_EQ(out, expected);
}

TEST(punycode_tests, long_labels_round_trip) {
  const size_t lengths[] = {65, 200, 1000, 5000};
  for (size_t length : lengths) {
    std::u32string distinct, repeated, mixed;
    for (size_t i = 0; i < length; i++) {
      distinct.push_back(char32_t(0x4E00 + i));
      repeated.push_back(char32_t(0x00E9 + i % 3));
      mixed.push_back(i % 3 == 0 ? char32_t(U'a' + i % 26)
                                 : char32_t(0x10000 + (i * 7919) % 50000));
    }
    for (const std::u32string& label : {distinct, repeated, mixed}) {
      std::string puny;
      ASSERT_TRUE(ada::idna::utf32_to_punycode(label, puny)) << length;
      std::u32string back;
      ASSERT_TRUE(ada::idna::punycode_to_utf32(puny, back)) << length;
      EXPECT_EQ(back, label) << length;
    }
  }
}

TEST(punycode_tests, long_label_rejects_surrogates_and_overflow) {
  std::u32string label(100, char32_t(0x4E00));
  label[70] = 0xD800;
  std::string out;
  EXPECT_FALSE(ada::idna::utf32_to_punycode(label, out));
  // The first delta is (0x10007F - 0x80) * (basic + 1) + basic. With 2047
  // basic code points that is 0x7fffffff, the largest delta RFC 3492 allows.
  const std::u32string high(65, char32_t(0x10007F));
  const std::u32string largest_delta = std::u32string(2047, U'a') + high;
  out.clear();
  ASSERT_TRUE(ada::idna::utf32_to_punycode(largest_delta, out));
  std::u32string back;
  ASSERT_TRUE(ada::idna::punycode_to_utf32(out, back));
  EXPECT_EQ(back, largest_delta);
  out.clear();
  EXPECT_FALSE(
      ada::idna::utf32_to_punycode(std::u32string(2048, U'a') + high, out));
}

// Regression test for the Punycode delimiter rule of RFC 3492 section 6.2: the
// delimiter is consumed only "if more than zero code points were consumed", so
// a label body whose only '-' is its first byte is not valid Punycode.
// verify_punycode used to skip that leading delimiter and report such input as
// valid, disagreeing with punycode_to_utf32, which rejects it: an ACE label
// such as "xn---kva" passed the allocation-free check and then failed to
// decode.
TEST(punycode_tests, verify_punycode_leading_delimiter) {
  const std::string_view rejected[] = {"-",    "-a",      "-ba",     "-kva",
                                       "-11b", "-wgbh1c", "-mgbh0fb"};
  for (const std::string_view input : rejected) {
    std::u32string decoded;
    ASSERT_FALSE(ada::idna::punycode_to_utf32(input, decoded)) << input;
    ASSERT_FALSE(ada::idna::verify_punycode(input)) << input;
  }
  // A delimiter that is not the first byte still separates the basic code
  // points from the extended part.
  const std::string_view accepted[] = {"--", "--a", "-a--", "a", "kva"};
  for (const std::string_view input : accepted) {
    std::u32string decoded;
    ASSERT_TRUE(ada::idna::punycode_to_utf32(input, decoded)) << input;
    ASSERT_TRUE(ada::idna::verify_punycode(input)) << input;
  }
}
