#pragma once
// Just enough of Arduino to run the drawing code of the firmware on a PC. Only for tools/screens.cpp and tools/cmd_test.cpp.
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <type_traits>
#include "esp_heap_caps.h"
#include "esp_system.h"
using std::isnan; using std::max; using std::min; using std::abs;
#define PI 3.1415926535897932384626433832795
#define TWO_PI 6.283185307179586476925286766559
#define RAD_TO_DEG 57.295779513082320876798154814105
#define DEG_TO_RAD 0.017453292519943295769236907684886
#define constrain(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define PROGMEM
#define RTC_NOINIT_ATTR __attribute__((section("rtcmem")))  // screens.cpp keeps this part when it pretends to sleep
#ifdef SOAK
#define RTC_DATA_ATTR __attribute__((section("rtcdata")))  // tools/soak.cpp also restarts it: then this part begins anew, the other one does not
#else
#define RTC_DATA_ATTR RTC_NOINIT_ATTR
#endif
#define F(s) s
#define IRAM_ATTR
#define FALLING 2
#define digitalPinToInterrupt(p) (p)
void attachInterrupt(int pin, void (*f)(), int);  // tools/screens.cpp calls them now and then
void detachInterrupt(int pin);
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
typedef void* TaskHandle_t;
int xTaskCreatePinnedToCore(void (*f)(void*), const char*, int, void* p, int, TaskHandle_t*, int);  // runs it for a moment
inline void vTaskDelete(TaskHandle_t) {}
inline unsigned uxTaskGetStackHighWaterMark(TaskHandle_t) { return 9000; }
#define HIGH 1
#define LOW 0
#define OUTPUT 1
#define INPUT 0
#define HEX 16
#define pgm_read_byte(p) (*(const uint8_t*)(p))
#define pgm_read_word(p) (*(p))
// TFT_eSPI reads pointers with this too and keeps them in 32 bits, so tools/screens.sh links the program to low addresses (-no-pie)
template <class T> uintptr_t readDword(const T* p) { if constexpr (std::is_pointer<T>::value) return (uintptr_t)*p; else return *(const uint32_t*)p; }
inline uintptr_t readDword(const void* p) { return *(const uintptr_t*)p; }
#define pgm_read_dword(p) readDword(p)
inline size_t strlcpy_(char* to, const char* from, size_t n) { snprintf(to, n, "%s", from); return strlen(from); }
#define strlcpy strlcpy_
inline char* ltoa(long v, char* b, int) { sprintf(b, "%ld", v); return b; }
#define digitalPinToBitMask(p) 0
typedef uint8_t byte;
typedef bool boolean;
uint32_t millis();
inline uint32_t micros() { return millis() * 1000; }
void delay(int ms);  // time passes
inline void yield() {}
inline void delayMicroseconds(int) {}
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}
inline int digitalRead(int) { return 1; }
inline long random(long n) { return n > 0 ? rand() % n : 0; }
inline long random(long a, long b) { return a + random(b - a); }
inline uint32_t esp_random() { return rand(); }
inline void* ps_malloc(size_t n) { return malloc(n); }
inline void* ps_realloc(void* p, size_t n) { return realloc(p, n); }

class String {
 public:
  std::string s;
  String() {}
  String(const char* c) : s(c ? c : "") {}
  String(const std::string& c) : s(c) {}
  explicit String(char c) : s(1, c) {}
  String(const char* p, size_t n) : s(p, n) {}
  String(int v, int base = 10) { number(v, base); }
  String(unsigned v, int base = 10) { number(v, base); }
  String(long v, int base = 10) { number(v, base); }
  String(unsigned long v, int base = 10) { number(v, base); }
  String(float v, int digits = 2) { real(v, digits); }
  String(double v, int digits = 2) { real(v, digits); }
  const char* c_str() const { return s.c_str(); }
  size_t length() const { return s.size(); }
  void reserve(size_t) {}
  char operator[](size_t i) const { return i < s.size() ? s[i] : 0; }
  char& operator[](size_t i) { return s[i]; }
  char charAt(size_t i) const { return (*this)[i]; }
  String substring(int a) const { return a >= (int)s.size() ? String() : String(s.substr(a)); }
  String substring(unsigned a, unsigned b) const { if (a > b) std::swap(a, b); return a >= s.size() ? String() : String(s.substr(a, b - a)); }  // -1 is the end, and the two may be the wrong way round
  int indexOf(char c, unsigned from = 0) const { const char* p = from < s.size() ? strchr(s.c_str() + from, c) : nullptr; return p ? p - s.c_str() : -1; }  // a zero byte ends the search
  int indexOf(const String& o, unsigned from = 0) const { const char* p = from < s.size() ? strstr(s.c_str() + from, o.c_str()) : nullptr; return p ? p - s.c_str() : -1; }
  bool concat(const char* p, size_t n) { s.append(p, n); return true; }
  int lastIndexOf(char c) const { return (int)s.rfind(c); }
  void remove(int i, int n = 1 << 30) { if (i < (int)s.size()) s.erase(i, n); }
  void replace(const String& a, const String& b) { for (size_t i = 0; a.s.size() && (i = s.find(a.s, i)) != std::string::npos; i += b.s.size()) s.replace(i, a.s.size(), b.s); }
  void toLowerCase() { for (char& c : s) c = tolower(c); }
  void toUpperCase() { for (char& c : s) c = toupper(c); }
  void trim() { while (s.size() && isspace((uint8_t)s.back())) s.pop_back(); while (s.size() && isspace((uint8_t)s[0])) s.erase(0, 1); }
  long toInt() const { return constrain(atol(s.c_str()), (long)INT32_MIN, (long)INT32_MAX); }  // a long has 32 bits there
  float toFloat() const { return atof(s.c_str()); }
  bool startsWith(const String& o) const { return s.rfind(o.s, 0) == 0; }
  bool endsWith(const String& o) const { return s.size() >= o.s.size() && s.compare(s.size() - o.s.size(), o.s.size(), o.s) == 0; }
  bool equalsIgnoreCase(const String& o) const { return s.size() == o.s.size() && !strcasecmp(s.c_str(), o.s.c_str()); }
  void toCharArray(char* b, unsigned n) const { snprintf(b, n, "%s", s.c_str()); }
  String& operator+=(const String& o) { s += o.s; return *this; }
  String& operator+=(const char* o) { s += o; return *this; }
  String& operator+=(char c) { s += c; return *this; }
  bool operator==(const String& o) const { return s.size() == o.s.size() && !strcmp(c_str(), o.c_str()); }
  bool operator==(const char* o) const { return !strcmp(c_str(), o); }  // only up to a zero byte
  bool operator!=(const String& o) const { return !(*this == o); }
  bool operator!=(const char* o) const { return !(*this == o); }
  bool operator<(const String& o) const { return s < o.s; }
  char* begin() { return &s[0]; }
  char* end() { return &s[0] + s.size(); }
  std::string::const_iterator begin() const { return s.begin(); }
  std::string::const_iterator end() const { return s.end(); }
 private:
  void number(long v, int base) { char b[32]; snprintf(b, sizeof b, base == 16 ? "%lx" : "%ld", v); s = b; }
  void real(double v, int digits) { char b[48]; snprintf(b, sizeof b, "%.*f", digits, v); s = b; }
};
inline String operator+(const String& a, const String& b) { return String(a.s + b.s); }
inline String operator+(const String& a, const char* b) { return String(a.s + b); }
inline String operator+(const char* a, const String& b) { return String(a + b.s); }
inline String operator+(const String& a, char b) { return String(a.s + b); }
#include "Print.h"
struct Chip { uint32_t getHeapSize() { return 320 * 1024; } uint32_t getFreeHeap() { return 141 * 1024; } uint32_t getFreePsram() { return 7000 * 1024; } uint32_t getMinFreeHeap() { return 98 * 1024; } uint32_t getMaxAllocHeap() { return 90 * 1024; } void restart(); };
extern Chip ESP;
struct Port { int available(); int read(); };  // USB. Only tools/cmd_test.cpp has one
extern Port Serial;

// ---- Words that Arduino takes for itself. A function called degrees() builds here and breaks on the ESP32, so these are taken here too.
#define HALF_PI 1.5707963267948966192313216916398
#define EULER 2.718281828459045235360287471352
#define SERIAL 0x0
#define DISPLAY 0x1
#define LSBFIRST 0
#define MSBFIRST 1
#define RISING 0x01
#define CHANGE 0x03
#define DEFAULT 1
#define EXTERNAL 0
#define PULLUP 0x04
#define PULLDOWN 0x08
#define OPEN_DRAIN 0x10
#define ANALOG 0xC0
#define radians(deg) ((deg) * DEG_TO_RAD)
#define degrees(rad) ((rad) * RAD_TO_DEG)
#define sq(x) ((x) * (x))
#define lowByte(w) ((uint8_t)((w) & 0xff))
#define highByte(w) ((uint8_t)((w) >> 8))
#define bitRead(value, b) (((value) >> (b)) & 0x01)
#define bitSet(value, b) ((value) |= (1UL << (b)))
#define bitClear(value, b) ((value) &= ~(1UL << (b)))
#define bitToggle(value, b) ((value) ^= (1UL << (b)))
#define bitWrite(value, b, v) ((v) ? bitSet(value, b) : bitClear(value, b))
#define bit(b) (1UL << (b))
#define _BV(b) (1UL << (b))
#define interrupts() ((void)0)
#define noInterrupts() ((void)0)
// and B0 to B11111111 for numbers in twos
#define B0 0
#define B1 1
#define B10 2
#define B11 3
#define B100 4
#define B101 5
#define B110 6
#define B111 7
#define B1000 8
#define B1010 10
#define B1100 12
#define B1111 15
#define B10000 16
#define B100000 32
#define B1000000 64
#define B10000000 128
#define B11111111 255
