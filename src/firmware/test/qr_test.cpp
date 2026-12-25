// QR codes, compared with those of another encoder: golden/qr.txt, written by dump_qr.py.
#include <fstream>
#include <string>

#include "check.hpp"
#include "golden.hpp"
#include "prometheus/qr.hpp"

using prometheus::QrCode;

namespace {

void test_golden(const char* path) {
  std::ifstream file(path);
  std::string line;
  int codes = 0;
  while (std::getline(file, line)) {
    if (line.compare(0, 5, "text ") != 0) continue;
    const std::string text = unescape(line.substr(5));
    QrCode code;
    CHECK(code.encode(text.data(), text.size()));
    int wrong = 0;
    for (int y = 0; y < code.size(); ++y) {
      std::getline(file, line);
      CHECK_EQ(line.size(), static_cast<size_t>(code.size()));
      for (int x = 0; x < code.size() && x < static_cast<int>(line.size()); ++x) {
        wrong += code.dark(x, y) == (line[static_cast<size_t>(x)] == '#') ? 0 : 1;
      }
    }
    if (wrong != 0) printf("wrong modules: %d in the code for %s\n", wrong, text.c_str());
    CHECK_EQ(wrong, 0);
    ++codes;
  }
  CHECK(codes >= 10);
}

void test_limits() {
  QrCode code;
  CHECK_EQ(code.size(), 0);
  CHECK(!code.dark(0, 0));
  const std::string text(107, 'a');
  // The last length that fits in each version, and one more
  const size_t limits[] = {17, 32, 53, 78, 106};
  for (int i = 0; i < 5; ++i) {
    CHECK(code.encode(text.data(), limits[i]));
    CHECK_EQ(code.size(), 21 + 4 * i);
    CHECK_EQ(code.encode(text.data(), limits[i] + 1), i < 4);
  }
  CHECK_EQ(code.size(), 0);
  CHECK(code.encode("", 0));
  CHECK_EQ(code.size(), 21);
  // Outside it is light, also next to a dark corner
  CHECK(code.dark(0, 0) && code.dark(20, 0) && code.dark(0, 20));
  CHECK(!code.dark(-1, 0) && !code.dark(0, -1) && !code.dark(21, 0) && !code.dark(0, 21));
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  test_golden(argv[1]);
  test_limits();
  return check::report();
}
