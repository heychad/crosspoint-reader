#include <SDCardManager.h>

#include <cassert>
#include <string>

class Sink : public Print {
 public:
  size_t write(const uint8_t* data, size_t count) override {
    bytes.append(reinterpret_cast<const char*>(data), count);
    return count;
  }
  std::string bytes;
};

int main() {
  SDCardManager card;
  assert(card.begin());
  fakeSd::filesMode = true;
  for (const std::string path : {"/book.epub", "/plugin/key", "/plugin/events.jsonl", "/.crosspoint/state.json"}) {
    const auto backup = path + ".bak";
    const auto staged = path + ".part";
    fakeSd::files = {{backup, "independent backup"}};
    Sink sink;
    char buffer[16] = "old buffer";
    assert(card.readFile(path.c_str()).length() == 0);
    assert(!card.readFileToStream(path.c_str(), sink) && sink.bytes.empty());
    assert(card.readFileToBuffer(path.c_str(), buffer, sizeof(buffer)) == 0 && buffer[0] == 0);
    assert(card.readFile(backup.c_str()) == "independent backup");

    assert(card.writeFile(path.c_str(), "old"));
    fakeSd::fileSyncFails = true;
    assert(!card.writeFile(path.c_str(), "partial"));
    fakeSd::fileSyncFails = false;
    assert(card.readFile(path.c_str()) == "old");
    assert(!card.replaceFile(staged.c_str(), path.c_str()));
    assert(card.readFile(path.c_str()) == "old");

    fakeSd::files[staged] = "new";
    assert(card.replaceFile(staged.c_str(), path.c_str()));
    assert(card.readFile(path.c_str()) == "new");
    assert(card.readFileToStream(path.c_str(), sink) && sink.bytes == "new");
    assert(card.readFileToBuffer(path.c_str(), buffer, sizeof(buffer)) == 3 && std::string(buffer) == "new");
    assert(card.writeFile(path.c_str(), "replaced"));
    assert(card.readFile(path.c_str()) == "replaced");
    assert(card.readFile(backup.c_str()) == "independent backup");
  }
}
