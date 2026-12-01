#include <AssetPackStore.h>
#include <HalStorage.h>
#include <SecureHttpClient.h>

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace assettransport;
using namespace faketransport;

std::string bytes(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  assert(input);
  return {std::istreambuf_iterator<char>(input), {}};
}
void supply(const std::vector<std::string>& bodies) {
  requests.clear();
  responses.clear();
  for (const auto& data : bodies) {
    responses.emplace_back();
    responses.back().body = data;
    responses.back().width = 1024;
  }
}
}  // namespace

int checkPackStore(const char* fixtures, const char* group, const char* code) {
  const fs::path input(fixtures), sd(std::getenv("CROSSINK_TEST_SD"));
  const bool menu = std::string(group) == "translation";
  supply({bytes(input / "catalog.json")});
  std::unique_ptr<AssetCatalog::Catalog> catalog;
  const auto kind = menu ? AssetCatalog::Kind::Translation : AssetCatalog::Kind::Hyphenation;
  assert(fetchCatalog(kind, AssetCatalog::Channel::Stable, false, catalog) == Result::Ok);
  AssetCatalog::Selection selected{};
  static_cast<AssetCatalog::Metadata&>(selected) = *catalog;
  for (size_t i = 0; i < catalog->count; ++i)
    if (std::string(code) == catalog->entries[i].code) selected.entry = catalog->entries[i];
  assert(selected.entry.bytes);
  const auto filename = menu ? std::string(code) + ".yaml" : std::string("hyph-") + code + ".cphyph";
  const std::string root =
      std::string("/.crosspoint/asset-downloads/") + selected.entry.sha256 + "/" + selected.revision + "/";
  auto cache = [&](const std::string& name) { return sd / (root.substr(1) + name); };
  std::vector<std::string> names{"notices.json", "sources.json"};
  std::ifstream manifest(input / "references.txt");
  assert(manifest);
  for (std::string path; std::getline(manifest, path);) names.push_back(path);
  names.push_back(filename);
  std::vector<std::string> bodies;
  for (const auto& name : names) bodies.push_back(bytes(input / name));
  assert(names.size() >= 5);
  std::ofstream(sd / "manual-pack") << "untouched";
  std::string completed = "prior selection";
  auto attempt = [&](Result expected, Cancel cancel = {}) {
    assert(assetstore::prepare(selected, completed, cancel) == expected);
    assert(!fs::exists(cache("incoming.tmp")));
    assert(!HalFile::liveFiles && !instances);
    if (expected != Result::Ok) assert(completed == "prior selection");
    assert(bytes(sd / "manual-pack") == "untouched");
  };
  supply(bodies);
  setenv("CROSSINK_TEST_ALLOC_FAIL", "1", 1);
  attempt(Result::Memory);
  assert(requests.empty());
  unsetenv("CROSSINK_TEST_ALLOC_FAIL");
  HalStorage::failLookup = true;
  attempt(Result::WriteFailed);
  assert(requests.empty());
  HalStorage::failLookup = false;
  HalFile::failSync = true;
  attempt(Result::WriteFailed);
  HalFile::failSync = false;
  supply(bodies);
  HalStorage::failRename = true;
  attempt(Result::WriteFailed);
  HalStorage::failRename = false;
  supply(bodies);
  // Across two valid indexes, the same FAT entry cannot describe different bytes,
  // spellings, or both a file and a directory.
  auto indexWith = [&](const std::string& path, size_t size) {
    return std::string("{\"") + group + "\":{\"" + code + "\":{\"files\":[{\"path\":\"snapshots/" + selected.revision +
           "/source/" + path + "\",\"bytes\":" + std::to_string(size) + ",\"sha256\":\"" + selected.entry.sha256 +
           "\"}]}}}";
  };
  for (const char* conflicting : {"license", "License", "license/details"}) {
    supply({indexWith("license", 1), indexWith(conflicting, 2)});
    attempt(Result::Invalid);
    assert(requests.size() == 2 && !fs::exists(cache(filename)));
  }
  supply(bodies);
  attempt(Result::Cancelled, {[](void*) { return requests.size() >= 3; }, nullptr});
  assert(!fs::exists(cache(names[2])));
  supply(bodies);
  responses[3].body.back() ^= 1;
  attempt(Result::Invalid);
  assert(bytes(cache(names[2])) == bodies[2] && !fs::exists(cache(names[3])));
  auto remaining = bodies;
  remaining.erase(remaining.begin() + 2);  // First companion survived and is reused.
  supply(remaining);
  attempt(Result::Ok);
  assert(requests.size() == remaining.size() && completed == root + filename);
  for (size_t i = 0; i < names.size(); ++i) assert(bytes(cache(names[i])) == bodies[i]);
  // Refetch the immutable indexes without replacing the verified copies.
  supply({bodies[0], bodies[1]});
  HalStorage::failRename = true;
  attempt(Result::Ok);
  HalStorage::failRename = false;
  assert(requests.size() == 2);
  completed = "prior selection";
  std::ofstream(cache(filename), std::ios::binary) << "broken cached payload";
  supply({bodies[0], bodies[1], bodies.back()});
  attempt(Result::Ok);
  assert(bytes(cache(filename)) == bodies.back());
  // Corrupt a verified companion after its last network write, just as the payload arrives.
  completed = "prior selection";
  fs::remove(cache(filename));
  supply({bodies[0], bodies[1], bodies.back()});
  struct Mutation {
    fs::path path;
    bool done = false;
  } mutation{cache(names[2])};
  attempt(Result::Invalid, {[](void* ctx) {
                              auto& state = *static_cast<Mutation*>(ctx);
                              if (requests.size() == 3 && !state.done) {
                                std::ofstream(state.path, std::ios::binary) << "damaged companion";
                                state.done = true;
                              }
                              return false;
                            },
                            &mutation});
  assert(mutation.done);
  return 0;
}
