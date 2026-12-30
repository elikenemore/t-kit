// Saved data: small JSON files in the flash. A file is replaced only when the new one is complete.
#include "core.h"
#include <LittleFS.h>

namespace store {
bool load(const char* path, JsonDocument& doc) {
  File f = LittleFS.open(path, "r");
  if (!f) return false;
  bool good = deserializeJson(doc, f) == DeserializationError::Ok;
  f.close();
  return good;
}
bool save(const char* path, const JsonDocument& doc) {
  String tmp = String(path) + ".tmp";
  File f = LittleFS.open(tmp, "w");
  if (!f) return false;
  size_t want = measureJson(doc), got = serializeJson(doc, f);
  f.close();
  if (got != want) { LittleFS.remove(tmp); return false; }
  return swap(tmp.c_str(), path, want);
}
// A full storage often shows only when the file is closed, and closing does not say so. So look at what arrived.
bool swap(const char* tmp, const char* path, size_t size) {
  File f = LittleFS.open(tmp, "r");
  const bool whole = f && f.size() == size;
  if (f) f.close();
  if (whole && LittleFS.rename(tmp, path)) return true;
  LittleFS.remove(tmp);
  return false;
}
}  // namespace store
