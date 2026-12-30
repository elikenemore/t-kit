#pragma once
#include "Arduino.h"
namespace fs {
struct File {
  std::string path;
  bool good = false, writing = false;
  size_t at = 0;
  operator bool() const { return good; }
  size_t size() const;
  size_t read(uint8_t* b, size_t n);
  size_t write(const uint8_t* b, size_t n);
  void close() { good = false; }
};
}  // namespace fs
struct Files {  // in memory
  bool exists(const char* p);
  fs::File open(const char* p, const char* mode = "r");
  bool remove(const char* p);
  bool rename(const char* a, const char* b);
};
extern Files LittleFS;
