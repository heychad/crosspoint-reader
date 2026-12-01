#include <cstring>
#include <fstream>
#include <iostream>
#include <string>

#include "AssetCatalog.h"
#include "AssetCompanionIndex.h"

template <typename Parser>
bool readIndex(const std::string& path, Parser& parser) {
  std::ifstream input(path, std::ios::binary);
  if (!input) return false;
  char chunk[127];
  while (input.read(chunk, sizeof(chunk)) || input.gcount()) {
    if (!parser.feed(chunk, input.gcount())) return false;
  }
  return input.eof() && parser.finish();
}

bool printReference(const AssetCompanionIndex::Reference& ref, void*) {
  std::cout << "ref\t" << ref.bytes << '\t' << ref.sha256 << '\t' << ref.path << '\n';
  return true;
}

int main(int argc, char** argv) {
  if (argc != 5) return 1;
  AssetCatalog::Options options;
  options.expectedKind = AssetCatalog::Kind::Translation;
  options.expectedChannel = std::strcmp(argv[2], "rc") == 0 ? AssetCatalog::Channel::Rc : AssetCatalog::Channel::Stable;
  options.expectedSource = argv[3];
  options.expectedKeyset = argv[4];
  options.supportedTranslation = [](const char*, void*) { return true; };
  char path[AssetCatalog::MAX_CATALOG_PATH];
  if (!AssetCatalog::catalogPath(options, path, sizeof(path))) return 1;
  AssetCatalog::Catalog catalog;
  AssetCatalog::Parser parser(catalog, options);
  if (!readIndex(std::string(argv[1]) + "/" + path, parser)) return 1;
  const auto snapshot = std::string(argv[1]) + "/snapshots/" + catalog.revision + "/";
  for (size_t i = 0; i < catalog.count; ++i) {
    const auto& entry = catalog.entries[i];
    if (!AssetCatalog::immutableAssetPath(catalog, entry, path, sizeof(path))) return 1;
    std::cout << "pack\t" << entry.code << '\t' << entry.name << '\t' << entry.bytes << '\t' << entry.sha256 << '\t'
              << path << '\n';
    for (const auto* index : {"notices.json", "sources.json"}) {
      AssetCompanionIndex::Parser companion({catalog.kind, entry.code, catalog.revision, printReference, nullptr});
      if (!readIndex(snapshot + index, companion)) return 1;
    }
  }
  return 0;
}
