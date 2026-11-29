// to_ascii / to_unicode throughput by script, so a regression that only hits
// one kind of domain (e.g. a Bidi pre-pass slowing down Latin input) shows up
// in its own row.
//
//   ./build/benchmarks/domains
//   ./build/benchmarks/domains --benchmark_filter=ToUnicode/
#include <iostream>
#include <string>
#include <vector>

#include "idna.h"
#include "performancecounters/event_counter.h"

#include <benchmark/benchmark.h>

namespace {

event_collector collector;
constexpr size_t kCounterRounds = 1000;

const std::vector<std::string> ascii_domains = {
    "example.com",
    "www.google.com",
    "nodejs.org",
    "api.github.com",
    "en.wikipedia.org",
    "sub.domain.example.co.uk",
    "localhost",
    "a.b.c.d.e.f",
    "cdn.jsdelivr.net",
    "mail.example.org",
    "x.com",
    "docs.python.org",
    "1.2.3.example.test",
    "my-site.io",
    "Example.COM",
    "www.ada-url.com",
};

const std::vector<std::string> latin_domains = {
    "meßagefactory.ca", "münchen.de",    "bücher.example", "ñandú.com.ar",
    "café.fr",          "straße.de",     "københavn.dk",   "zürich.ch",
    "łódź.pl",          "čeština.cz",    "ελλάδα.gr",      "россия.рф",
    "español.es",       "naïve.example", "fußball.de",     "äöü.example",
};

const std::vector<std::string> cjk_domains = {
    "例え.テスト", "日本語.jp",   "한국.kr",     "中文网.com",
    "测试.公司",   "東京.jp",     "北京大学.cn", "検索.example",
    "ドメイン.jp", "인터넷.kr",   "香港.hk",     "台灣.tw",
    "网络.中国",   "サーバー.jp", "대한민국.kr", "漢字.example",
};

const std::vector<std::string> rtl_domains = {
    "مثال.إختبار", "اختبار.com", "עברית.co.il",  "مصر.eg",
    "السعودية.sa", "ایران.ir",   "example.مثال", "פרויקט.org",
    "דוגמה.טעסט",  "موقع.وزارة", "عربي.example", "پاکستان.pk",
    "ישראל.il",    "قطر.qa",     "امارات.ae",    "الجزائر.dz",
};

std::vector<std::string> to_ace(const std::vector<std::string>& domains) {
  std::vector<std::string> out;
  for (const std::string& domain : domains) {
    std::string ace = ada::idna::to_ascii(domain);
    if (ace.empty()) {
      std::cerr << "to_ascii failed for " << domain << std::endl;
      std::exit(EXIT_FAILURE);
    }
    out.push_back(ace);
  }
  return out;
}

// Mixed inputs for to_ascii: Unicode labels next to labels that are already
// ACE, so to_ascii has to decode and re-validate the xn-- labels.
std::vector<std::string> mixed_ace_domains(
    const std::vector<std::string>& ace) {
  const std::vector<std::string> unicode_labels = {"münchen", "日本", "ñandú",
                                                   "中文"};
  std::vector<std::string> out;
  for (size_t i = 0; i < ace.size(); i++) {
    out.push_back(unicode_labels[i % unicode_labels.size()] + "." + ace[i]);
  }
  return out;
}

double total_bytes(const std::vector<std::string>& domains) {
  size_t bytes = 0;
  for (const std::string& domain : domains) {
    bytes += domain.size();
  }
  return double(bytes);
}

template <typename Fn>
void run(benchmark::State& state, const std::vector<std::string>& domains,
         Fn fn) {
  for (auto _ : state) {
    for (const std::string& domain : domains) {
      benchmark::DoNotOptimize(fn(domain));
    }
  }
  const double count = double(domains.size());
  if (collector.has_events()) {
    event_aggregate aggregate{};
    for (size_t i = 0; i < kCounterRounds; i++) {
      std::atomic_thread_fence(std::memory_order_acquire);
      collector.start();
      for (const std::string& domain : domains) {
        benchmark::DoNotOptimize(fn(domain));
      }
      std::atomic_thread_fence(std::memory_order_release);
      aggregate << collector.end();
    }
    state.counters["instructions/domain"] =
        aggregate.best.instructions() / count;
    state.counters["cycles/domain"] = aggregate.best.cycles() / count;
    state.counters["ns/domain"] = aggregate.best.elapsed_ns() / count;
  }
  state.counters["time/domain"] =
      benchmark::Counter(count, benchmark::Counter::kIsIterationInvariantRate |
                                    benchmark::Counter::kInvert);
  state.counters["speed"] = benchmark::Counter(
      total_bytes(domains), benchmark::Counter::kIsIterationInvariantRate);
}

std::string ascii(const std::string& domain) {
  return ada::idna::to_ascii(domain);
}

std::string unicode(const std::string& domain) {
  return ada::idna::to_unicode(domain);
}

}  // namespace

int main(int argc, char** argv) {
  static const std::vector<std::string> latin_ace = to_ace(latin_domains);
  static const std::vector<std::string> cjk_ace = to_ace(cjk_domains);
  static const std::vector<std::string> rtl_ace = to_ace(rtl_domains);
  static const std::vector<std::string> mixed_ace =
      mixed_ace_domains(to_ace(latin_domains));

  struct entry {
    const char* name;
    const std::vector<std::string>* domains;
  };
  const entry to_ascii_sets[] = {{"ascii", &ascii_domains},
                                 {"latin", &latin_domains},
                                 {"cjk", &cjk_domains},
                                 {"rtl", &rtl_domains},
                                 {"mixed_ace", &mixed_ace}};
  const entry to_unicode_sets[] = {
      {"ascii", &ascii_domains}, {"latin", &latin_domains},
      {"cjk", &cjk_domains},     {"rtl", &rtl_domains},
      {"latin_ace", &latin_ace}, {"cjk_ace", &cjk_ace},
      {"rtl_ace", &rtl_ace},
  };
  for (const entry& e : to_ascii_sets) {
    benchmark::RegisterBenchmark(
        (std::string("ToAscii/") + e.name).c_str(),
        [d = e.domains](benchmark::State& s) { run(s, *d, ascii); });
  }
  for (const entry& e : to_unicode_sets) {
    benchmark::RegisterBenchmark(
        (std::string("ToUnicode/") + e.name).c_str(),
        [d = e.domains](benchmark::State& s) { run(s, *d, unicode); });
  }

  if (collector.has_events()) {
    benchmark::AddCustomContext("performance counters", "Enabled");
  } else {
    benchmark::AddCustomContext("performance counters",
                                "Unavailable (sudo may help).");
  }
  benchmark::Initialize(&argc, argv);
  benchmark::RunSpecifiedBenchmarks();
  benchmark::Shutdown();
}
