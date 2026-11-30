#include <Memory.h>

#include <algorithm>
#include <cassert>
#include <fstream>
#include <vector>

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

void checkSuggestions() {
  const std::string folder = "dictionaries/Spelling";
  install(folder, "book", "definition");
  const auto stem = folder + "/words";
  std::vector<std::string> words = {"book", "book", "books", "brook", "cook", "hook", "look", "rook", "took"};
  for (int i = 1000; i < 1600; ++i) words.push_back("a" + std::to_string(i));
  for (int i = 1000; i < 1600; ++i) words.push_back("z" + std::to_string(i));
  words.emplace_back(300, 'b');
  std::sort(words.begin(), words.end());
  std::ofstream index(stem + ".idx", std::ios::binary);
  for (const auto& word : words) {
    index << word << '\0';
    bigEndian(index, 0);
    bigEndian(index, 10);
  }
  index.close();
  Dictionary dictionary;
  assert(dictionary.open("Spelling") && dictionary.buildIndex());
  const auto primary = dictionary.sourcePath();
  assert(dictionary.open("Zeta"));
  Dictionary::Suggestions results;
  using Result = Dictionary::LookupResult;
  assert(dictionary.findSimilar(primary, " boook! ", results) == Result::Found);
  assert(dictionary.sourcePath() == primary && results.count == 6);
  const char* expected[] = {"book", "brook", "books", "cook", "hook", "look"};
  for (size_t i = 0; i < results.count; ++i) {
    assert(std::string(results.items[i].word) == expected[i]);
    assert(results.items[i].distance == (i < 2 ? 1 : 2));
  }
  assert(dictionary.findSimilar(primary, "a1000x", results) == Result::Found &&
         std::string(results.items[0].word) == "a1000");
  assert(dictionary.findSimilar(primary, "z1599x", results) == Result::Found &&
         std::string(results.items[0].word) == "z1599");
  assert(dictionary.findSimilar(primary, "BOOK", results) == Result::Found);
  for (size_t i = 0; i < results.count; ++i) assert(std::string(results.items[i].word) != "book");
  assert(dictionary.findSimilar(primary, std::string(1000, 'b'), results) == Result::NotFound && results.count == 0);
  failNextTestAllocation = true;
  assert(dictionary.findSimilar(primary, "boook", results) == Result::LowMemory);
  HalFile::faultRead = true;
  assert(dictionary.findSimilar(primary, "boook", results) == Result::ReadError);
  HalFile::faultRead = false;
  fs::remove(stem + ".qidx");
  assert(dictionary.findSimilar(primary, "boook", results) == Result::NotFound);
}

static void checkPreparedDictionary() {
  Dictionary dictionary;
  assert(dictionary.open("Prepared"));
  assert(!dictionary.needsIndex());
  std::string definition, headword;
  assert(dictionary.lookup("entry0512", definition, headword) &&
         definition.find("Definition 512") != std::string::npos);
  assert(dictionary.lookup("alias0512", definition, headword) &&
         definition.find("Definition 512") != std::string::npos);

  const std::string base = "dictionaries/Prepared/english.words";
  for (const char* suffix : {".qidx", ".sidx"}) fs::rename(base + suffix, base + suffix + ".desktop");
  unsigned checks = 0;
  DictionaryCancel stopIndex{[](void* ctx) { return ++*static_cast<unsigned*>(ctx) == 3; }, &checks};
  Dictionary::IndexResult indexResult;
  assert(!dictionary.buildIndex(nullptr, nullptr, &indexResult, &stopIndex));
  assert(indexResult == Dictionary::IndexResult::Cancelled && !fs::exists(base + ".qidx"));
  assert(dictionary.needsIndex() && dictionary.buildIndex() && !dictionary.needsIndex());
  for (const char* suffix : {".qidx", ".sidx"}) {
    std::ifstream native(base + suffix, std::ios::binary);
    std::ifstream desktop(base + suffix + ".desktop", std::ios::binary);
    assert(std::string(std::istreambuf_iterator<char>(native), {}) ==
           std::string(std::istreambuf_iterator<char>(desktop), {}));
  }
  fs::remove(base + ".sidx");
  checks = 0;
  stopIndex.stopped = false;
  assert(!dictionary.buildIndex(nullptr, nullptr, &indexResult, &stopIndex));
  assert(indexResult == Dictionary::IndexResult::Cancelled && fs::exists(base + ".qidx") &&
         !fs::exists(base + ".sidx"));
  assert(dictionary.needsIndex() && dictionary.buildIndex() && dictionary.lookup("alias0512", definition, headword));
}

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--check-merged") {
    Dictionary dictionary;
    assert(dictionary.open("Merged") && !dictionary.needsIndex());
    std::string text, word;
    assert(dictionary.lookup("entry0512", text, word) && text.find("Definition 512") != std::string::npos &&
           text.find("<b>Second definition</b>") != std::string::npos);
    assert(dictionary.lookup("other", text, word) && text.find("<b>Second definition</b>") != std::string::npos &&
           text.find("Definition 512") == std::string::npos);
    assert(dictionary.lookup("alias0512", text, word) && text.find("Definition 512") != std::string::npos &&
           text.find("<b>Second definition</b>") == std::string::npos);
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--check-prepared") {
    checkPreparedDictionary();
    return 0;
  }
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
  DictionaryCancel cancelSecondary{
      [](void* ctx) { return static_cast<Dictionary*>(ctx)->sourcePath() == "/.dictionaries/Alpha/words"; },
      &dictionary};
  assert(!dictionary.lookupFrom(primary, "book", definition, headword, result, true, &cancelSecondary));
  assert(result == Dictionary::LookupResult::Cancelled && !fs::exists(".dictionaries/Alpha/words.qidx"));
  assert(find("/.dictionaries/Alpha/words", "volume", false) && definition.find("early") != std::string::npos);
  fs::remove(".dictionaries/Alpha/words.qidx");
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
  HalFile::faultDirectory.clear();
  checkSuggestions();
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
  lookuphistory::Recent recent;
  const std::string legacy = "/books/legacy";
  fs::create_directories("books/legacy");
  const fs::path oldFile = "books/legacy/dictionary_history.txt.bak";
  std::ofstream(oldFile) << "bare legacy word\r\nold|with|pipe|T\r\n";
  std::ofstream(file, std::ios::trunc) << "same|D\t" << primary << "\nsame|Y\t" << secondary << "\r\nmiss|X\npartial";
  assert(lookuphistory::load(cache, legacy, recent) && recent.count == 5);
  assert(std::string(recent.rows[0].label) == "miss" && recent.rows[0].status == Status::NotFound);
  assert(!recent.rows[2].legacy && recent.rows[3].legacy && recent.rows[3].status == Status::Stem);
  std::string word, recorded;
  assert(lookuphistory::readEntry(cache, recent.rows[1], word, recorded) && word == "same" && recorded == secondary);
  assert(lookuphistory::readEntry(legacy, recent.rows[3], word, recorded) && word == "old|with|pipe" &&
         recorded.empty());
  const auto before = contents();
  for (int failure : {0, 1}) {
    HalStorage::failRenameAfter = failure;
    assert(!lookuphistory::removeEntry(cache, recent.rows[1]));
    assert(contents() == before);
  }
  HalFile::failWriteAfter = 0;
  assert(!lookuphistory::removeEntry(cache, recent.rows[1]) && contents() == before);
  HalFile::failWriteAfter = -1;
  assert(lookuphistory::removeEntry(cache, recent.rows[1]));
  assert(contents() == "same|D\t" + primary + "\nmiss|X\npartial");
  assert(!lookuphistory::removeEntry(cache, recent.rows[2]));  // stale row
  assert(lookuphistory::removeEntry(legacy, recent.rows[4]));  // backup-only older cache
  assert(lookuphistory::load(cache, legacy, recent) && recent.count == 3);
  assert(std::string(recent.rows[2].label) == "old|with|pipe");
  assert(lookuphistory::load(cache, cache, recent) && recent.count == 2);
  assert(dictionary.openRecordedSource("/dictionaries/Alpha/words"));
  assert(!dictionary.openRecordedSource("/dictionaries/../Alpha/words"));
  assert(!dictionary.openRecordedSource("/dictionaries/Alpha/../../books/one"));
  assert(!dictionary.openRecordedSource("/books/one/dictionary_history"));
  assert(!dictionary.openRecordedSource("/dictionaries/Alpha/absent"));
  fs::create_hard_link(file, file.string() + ".tmp");
  assert(!lookuphistory::removeEntry(cache, recent.rows[0]));
  assert(contents() == "same|D\t" + primary + "\nmiss|X\npartial");
  fs::remove(file.string() + ".tmp");
  std::ofstream longHistory(file, std::ios::trunc);
  for (int i = 0; i < 300; ++i) longHistory << "entry" << i << "|D\n";
  const auto longWord = std::string(77, 'a') + "日本語" + std::string(230, 'e');
  longHistory << longWord << "|Y\t" << secondary << "\n" << std::string(350, 'x');
  longHistory.close();
  assert(lookuphistory::load(cache, legacy, recent) && recent.count == 50);
  assert(std::string(recent.rows[0].label) == std::string(77, 'a'));
  assert(lookuphistory::readEntry(cache, recent.rows[0], word, recorded) && word == longWord && recorded == secondary);
  assert(std::string(recent.rows[49].label) == "entry251");
  HalFile::faultRead = true;
  assert(!lookuphistory::load(cache, legacy, recent) && recent.count == 0);
  HalFile::faultRead = false;
  assert(lookuphistory::load("/absent", "", recent) && recent.count == 0);
}
