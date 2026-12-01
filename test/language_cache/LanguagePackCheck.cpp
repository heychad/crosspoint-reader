#include <I18nPackSchema.h>

#include <cstdio>
#include <cstring>
#include <vector>

using namespace language_cache;

namespace {
bool fits(size_t offset, size_t size) { return offset <= 2 * SLOT_SIZE && size <= 2 * SLOT_SIZE - offset; }
}  // namespace

int main(int argc, char** argv) {
  if (argc != 5) return 2;
  FILE* file = std::fopen(argv[1], "rb");
  if (!file) return 2;
  Input source{file, [](void* context, void* buffer, size_t count) {
                 auto* stream = static_cast<FILE*>(context);
                 const size_t n = std::fread(buffer, 1, count, stream);
                 return std::ferror(stream) ? -1 : static_cast<int>(n);
               }};
  ValidationOptions options{argv[2], argv[3], argv[4]};
  Metadata metadata;
  auto result = validate(source, i18n_packs::schema, metadata, options);
  if (result == Result::Ok && std::fseek(file, 0, SEEK_SET) == 0) {
    std::vector<uint8_t> bytes(2 * SLOT_SIZE, 0xff);
    Flash flash{bytes.data(), bytes.size(),
                [](void* p, size_t o, void* b, size_t n) {
                  if (!fits(o, n)) return false;
                  std::memcpy(b, static_cast<uint8_t*>(p) + o, n);
                  return true;
                },
                [](void* p, size_t o, const void* b, size_t n) {
                  if (!fits(o, n)) return false;
                  std::memcpy(static_cast<uint8_t*>(p) + o, b, n);
                  return true;
                },
                [](void* p, size_t o, size_t n) {
                  if (!fits(o, n)) return false;
                  std::memset(static_cast<uint8_t*>(p) + o, 0xff, n);
                  return true;
                }};
    Installed pack;
    result = install(source, i18n_packs::schema, flash, -1, pack);
    if (result == Result::Ok) {
      std::vector<uint16_t> offsets(i18n_packs::schema.count);
      Installed loaded;
      const auto* slot = bytes.data() + slotOffset(bytes.size(), pack.slot);
      if (!open(slot, SLOT_SIZE, i18n_packs::schema, loaded, offsets.data()) ||
          std::strcmp(loaded.metadata.code, argv[2]) || loaded.checksum != pack.checksum)
        result = Result::Invalid;
      else {
        for (const auto& key : i18n_packs::keys) {
          const uint16_t offset = offsets[key.id];
          if (offset == MISSING) continue;
          std::fputs(key.name, stdout);
          std::fputc(0, stdout);
          std::fputs(reinterpret_cast<const char*>(slot + offset), stdout);
          std::fputc(0, stdout);
        }
      }
    }
  } else if (result == Result::Ok) {
    result = Result::Io;
  }
  std::fclose(file);
  if (result != Result::Ok) std::fprintf(stderr, "%s: %s\n", argv[2], resultName(result));
  return result == Result::Ok ? 0 : 1;
}
