"""Run the firmware's OPDS response adapter against scripted HTTP responses."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / "src/network/HttpDownloader.cpp").read_text()
start = source.index("bool HttpDownloader::fetchUrl(const std::string& url, const DataCallback& onData, const FetchOptions& options)")
fetch = source[start:source.index("\n}", start) + 2]

fixture = r'''
#include <cassert>
#include "network/HttpDownloader.h"
#include "network/OpdsHttpTransport.h"
#include "util/UrlUtils.h"
#include "FetchOrigin.h"
#define LOG_ERR(...) ((void)0)
#define LOG_DBG(...) ((void)0)
struct WifiPowerSaveGuard {};
constexpr int MAX_REDIRECTS = 5;
int g_lastStatus = 0;
bool g_lastRedirected = false;
bool HttpDownloader::lastAnswerRedirected() { return g_lastRedirected; }
bool HttpDownloader::postForm(const std::string&, const std::string&, std::string&, int*) { return false; }

namespace freeink {
struct SecureHttpClient {
  std::string url;
  bool credentials = false;
  bool begin(const std::string& request) { url = request; return true; }
  void setBasicAuth(const std::string&, const std::string&) { credentials = true; }
  void setBearerToken(const std::string&) { credentials = true; }
  void addHeader(const std::string&, const std::string&) {}
  static bool resolveUrl(const std::string&, const std::string& ref, std::string& out) { out = ref; return true; }
  int getStatus() const { return url == "https://catalog.test/moved" ? 302 : 401; }
  std::string getHeader(const std::string& key) const {
    if (getStatus() == 302 && key == "location") return "https://other.test/book";
    if (key == "www-authenticate" && getStatus() == 401) return "Basic realm=books";
    return {};
  }
  std::string getCombinedHeader(const std::string& key) const { return getHeader(key); }
  template<class Sink> int GET(Sink) {
    assert(credentials == (url != "https://other.test/book"));
    return getStatus();
  }
};
}
void applyCommonClientSetup(freeink::SecureHttpClient&) {}
''' + fetch + r'''
int main() {
  using namespace freeink::opds;
  OpdsHttpTransport transport;
  HttpAuth auth;
  auth.username = "reader";
  auth.password = "fixture";
  auto sink = [](const uint8_t*, size_t) { return true; };
  auto direct = transport.get("https://catalog.test/feed", auth, nullptr, nullptr, true, sink);
  assert(!direct.ok && direct.status == 401 && !direct.redirected && direct.wwwAuthenticate == "Basic realm=books");
  auto redirected = transport.get("https://catalog.test/moved", auth, nullptr, nullptr, true, sink);
  assert(!redirected.ok && redirected.status == 401 && redirected.redirected);
  auto unrequested = transport.get("https://catalog.test/feed", auth, nullptr, nullptr, false, sink);
  assert(!unrequested.redirected && unrequested.wwwAuthenticate.empty());
  assert(freeink::fetchOrigin(UrlUtils::ensureProtocol("library.test:8080/opds")) ==
         freeink::fetchOrigin("http://library.test:8080/opds/feed"));
}
'''
with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    (tmp / "HalStorage.h").write_text("#pragma once\nclass Stream;\n")
    cpp = tmp / "test.cpp"
    cpp.write_text(fixture)
    binary = tmp / "opds-transport"
    sdk = root / "freeink-sdk/libs/network"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", *shlex.split(os.environ.get("CXXFLAGS", "")),
                    "-I", str(tmp), "-I", str(root / "src"), "-I", str(sdk / "Opds/include"),
                    "-I", str(sdk / "SecureNet/include"), str(cpp), str(root / "src/network/OpdsHttpTransport.cpp"),
                    str(root / "src/util/UrlUtils.cpp"), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
