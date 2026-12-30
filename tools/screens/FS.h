#pragma once
#include <memory>
#include "Arduino.h"
namespace fs {
// Like on the device: up to 4 KB wait in a buffer, so a full storage shows only after closing, and nobody is told
struct File {
  struct State { std::string path, waiting; bool good = false, dir = false; size_t at = 0; ~State(); void flush(); };
  std::shared_ptr<State> s = std::make_shared<State>();
  operator bool() const { return s->good; }
  size_t size() const;
  size_t read(uint8_t* b, size_t n);
  size_t write(const uint8_t* b, size_t n);
  void close();
  const char* path() const { return s->path.c_str(); }
  bool isDirectory() const { return s->dir; }
  File openNextFile();  // of a folder
};
}  // namespace fs
struct Files {  // in memory
  bool begin(bool = false, const char* = "", int = 0, const char* = "");  // brings the history from the run before
  void end() {}
  bool exists(const char* p);
  bool exists(const String& p) { return exists(p.c_str()); }
  fs::File open(const char* p, const char* mode = "r");
  fs::File open(const String& p, const char* mode = "r") { return open(p.c_str(), mode); }
  bool remove(const char* p);
  bool remove(const String& p) { return remove(p.c_str()); }
  bool rename(const char* a, const char* b);
  bool rename(const String& a, const char* b) { return rename(a.c_str(), b); }
  size_t usedBytes() { return 412 * 1024; }
  size_t totalBytes() { return 3520 * 1024; }
};
extern Files LittleFS;
