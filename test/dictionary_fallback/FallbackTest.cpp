#include <Memory.h>

#include <cassert>
#include <fstream>

#include "DictZip.h"
#include "Dictionary.h"

// These fixtures exercise plain StarDict files. A corrupt compressed secondary
// must not mask a usable dictionary that follows it.
bool DictZip::extractEntry(const char*, uint32_t, uint32_t, HalFile&, ExtractError* error) {
  *error = ExtractError::Decompress;
  return false;
}

void bigEndian(std::ostream& out, uint32_t n) {
  for (const auto shift : {24, 16, 8, 0}) out.put(static_cast<char>(n >> shift));
}

void install(const std::string& folder, const char* word, const char* definition, char type = 'm') {
  fs::create_directories(folder);
  const auto stem = folder + "/words";
  std::ofstream index(stem + ".idx", std::ios::binary);
  index << word << '\0';
  bigEndian(index, 0);
  bigEndian(index, std::strlen(definition));
  std::ofstream(stem + ".dict", std::ios::binary) << definition;
  std::ofstream(stem + ".ifo") << "StarDict's dict ifo file\nsametypesequence=" << type << "\n";
}

int main() {
  fs::create_directory(".crosspoint");
  install("dictionaries/Primary", "bird", "primary");
  install("dictionaries/Zeta", "book", "late");
  install(".dictionaries/Alpha", "book", "early", 'h');
  install("dictionaries/Alpha", "horse", "visible root");
  for (char letter = 'B'; letter <= 'M'; ++letter) install(std::string("dictionaries/") + letter, "train", "train");
  {
    std::ofstream synonym(".dictionaries/Alpha/words.syn", std::ios::binary);
    synonym << "volume" << '\0';
    bigEndian(synonym, 0);
  }

  Dictionary dictionary;
  assert(dictionary.open("Primary"));
  assert(dictionary.buildIndex());
  const std::string primary = dictionary.sourcePath();
  std::string definition, headword;
  auto result = Dictionary::LookupResult::NotFound;
  auto find = [&](const std::string& path, const char* word, bool fallback = true) {
    return dictionary.lookupFrom(path, word, definition, headword, result, fallback);
  };
  assert(find(primary, "bird") && dictionary.sourcePath() == primary);
  using lookuphistory::Status;
  assert(dictionary.matchStatus() == Status::Direct);
  assert(find(primary, "birds") && dictionary.matchStatus() == Status::Stem);
  assert(!fs::exists(".dictionaries/Alpha/words.qidx"));
  assert(find(primary, "book") && definition.find("early") != std::string::npos && dictionary.definitionsAreHtml());
  const auto secondary = dictionary.sourcePath();
  assert(find(primary, "volume") && headword == "volume" && definition.find("early") != std::string::npos &&
         dictionary.sourcePath() == secondary);
  assert(dictionary.matchStatus() == Status::AltForm);
  assert(find(primary, "horse") && dictionary.sourcePath() == "/dictionaries/Alpha/words");
  assert(find(secondary, "book", false) && dictionary.sourcePath() == secondary);
  assert(!find(secondary, "bird", false) && result == Dictionary::LookupResult::NotFound);
  fs::rename(".dictionaries/Alpha/words.dict", ".dictionaries/Alpha/words.dict.dz");
  assert(find(primary, "book") && definition.find("late") != std::string::npos);
  assert(!find(primary, "volume") && result == Dictionary::LookupResult::Decompress);
  assert(!find(primary, "absent") && result == Dictionary::LookupResult::NotFound);
  assert(find(primary, "bird"));
  failNextTestAllocation = true;
  assert(!find(primary, "absent") && result == Dictionary::LookupResult::LowMemory);
  HalFile::faultDirectory = "dictionaries";
  assert(!find(primary, "absent") && result == Dictionary::LookupResult::ReadError);
  assert(find(primary, "book") && definition.find("late") != std::string::npos);
  fs::remove("dictionaries/Primary/words.idx");
  assert(!find(primary, "book") && result == Dictionary::LookupResult::ReadError);
  const std::string cache = "/books/one";
  const fs::path file = "books/one/dictionary_history.txt";
  fs::create_directories(file.parent_path());
  const auto contents = [&] {
    std::ifstream stream(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), {});
  };
  const std::string old = "old|T\r\nword|with|pipe|D\n";
  std::ofstream(file.string() + ".bak") << old << std::string(400, 'a');
  assert(lookuphistory::append(cache, "volume", Status::AltForm, secondary));
  const auto good = old + "volume|Y\t" + secondary + "\n";
  assert(contents() == good);
  assert(!lookuphistory::append(cache, "two\nwords", Status::Direct, primary));
  assert(!lookuphistory::append(cache, "alias", Status::AltForm, "broken|path"));
  assert(contents() == good);
  for (int count = 0; count < 5; ++count) {
    HalFile::failWriteAfter = count;
    assert(!lookuphistory::append(cache, "alias", Status::AltForm, secondary));
    assert(contents() == good);
  }
  HalFile::failWriteAfter = -1;
  HalFile::failNextSync = true;
  assert(!lookuphistory::append(cache, "unsynced", Status::NotFound, {}));
  assert(contents() == good);
  HalFile::faultRead = true;
  assert(!lookuphistory::append(cache, "lost", Status::NotFound, {}));
  assert(contents() == good);
  HalFile::faultRead = false;
  assert(lookuphistory::append(cache, "lost", Status::NotFound, {}));
  assert(contents() == good + "lost|X\n");
  std::ofstream(file, std::ios::binary | std::ios::trunc) << "unfinished first entry";
  assert(lookuphistory::append(cache, "lost", Status::NotFound, {}));
  assert(contents() == "lost|X\n");
  fs::create_directories("books/two/dictionary_history.txt.bak");
  assert(!lookuphistory::append("/books/two", "bird", Status::Direct, primary));
  assert(fs::is_directory("books/two/dictionary_history.txt.bak") && !fs::exists("books/two/dictionary_history.txt"));
  fs::remove("books/two/dictionary_history.txt.bak");
  assert(lookuphistory::append("/books/two", "bird", Status::Direct, primary));
  assert(contents() == "lost|X\n");
}
