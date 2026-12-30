#pragma once
// A small stand-in for ArduinoJson: enough for the apps that tools/screens.cpp runs. Reading something that is not there leaves no trace.
#include <memory>
#include <vector>
#include "Arduino.h"
#include "FS.h"
struct JsonNode {
  enum { NUL, RAW, TEXT, LIST, MAP } kind = NUL;
  bool real = false;  // somebody put it there, and not only looked for it
  std::string s;
  std::vector<std::shared_ptr<JsonNode>> list;
  std::vector<std::pair<std::string, std::shared_ptr<JsonNode>>> map;
  bool alive() const { if (real) return true; for (auto& e : map) if (e.second->alive()) return true; return false; }
  static void quote(std::string& o, const std::string& s) {  // the real one leaves the other bytes below 32 as they are, too
    static const char FROM[] = "\"\\\b\f\n\r\t", TO[] = "\"\\bfnrt";
    o += '"';
    for (char c : s) if (!c) o += "\\u0000"; else if (const char* p = strchr(FROM, c)) { o += '\\'; o += TO[p - FROM]; } else o += c;
    o += '"';
  }
  void print(std::string& o) const {
    if (kind == NUL) o += "null";
    if (kind == RAW) o += s;
    if (kind == TEXT) quote(o, s);
    if (kind == LIST) { o += '['; for (size_t i = 0; i < list.size(); i++) { if (i) o += ','; list[i]->print(o); } o += ']'; }
    if (kind == MAP) { o += '{'; bool first = true; for (auto& e : map) { if (!e.second->alive()) continue; if (!first) o += ','; first = false; quote(o, e.first); o += ':'; e.second->print(o); } o += '}'; }
  }
};
struct Raw { String s; };
inline Raw serialized(const String& s) { return {s}; }
struct JsonObject;
struct JsonArray;
struct JsonVariant {
  std::shared_ptr<JsonNode> n = std::make_shared<JsonNode>();
  void put(decltype(JsonNode::NUL) k, const std::string& s) { n->kind = k; n->s = s; n->real = true; n->list.clear(); n->map.clear(); }
  bool set(const Raw& r) { put(JsonNode::RAW, r.s.s); return true; }
  bool set(const String& v) { put(JsonNode::TEXT, v.s); return true; }
  bool set(const char* v) { put(v ? JsonNode::TEXT : JsonNode::NUL, v ? v : ""); return true; }
  bool set(bool v) { set(Raw{v ? "true" : "false"}); return true; }
  bool set(std::nullptr_t) { put(JsonNode::NUL, ""); return true; }
  template <class T, class = std::enable_if_t<std::is_arithmetic<T>::value>> bool set(T v) { if (!std::isfinite((double)v)) return set(nullptr); char b[40]; if (std::is_floating_point<T>::value) snprintf(b, sizeof b, "%.7g", (double)v); else snprintf(b, sizeof b, "%lld", (long long)v); put(JsonNode::RAW, b); return true; }
  template <class T, class = std::enable_if_t<!std::is_base_of<JsonVariant, std::decay_t<T>>::value>> JsonVariant& operator=(const T& v) { set(v); return *this; }
  JsonVariant() {}
  JsonVariant(const JsonVariant&) = default;
  JsonVariant& operator=(const JsonVariant&) = default;
  JsonVariant operator[](const char* k) const {
    JsonVariant v;
    if (n->kind == JsonNode::NUL) n->kind = JsonNode::MAP;
    if (n->kind != JsonNode::MAP) return v;
    for (auto& e : n->map) if (e.first == k) { v.n = e.second; return v; }
    n->map.push_back({k, v.n});
    return v;
  }
  JsonVariant operator[](const String& k) const { return (*this)[k.c_str()]; }
  JsonVariant operator[](int i) const { JsonVariant v; if (n->kind == JsonNode::LIST && i >= 0 && i < (int)n->list.size()) v.n = n->list[i]; return v; }
  size_t size() const { return n->kind == JsonNode::LIST ? n->list.size() : n->kind == JsonNode::MAP ? n->map.size() : 0; }
  template <class T> void add(const T& v) const { JsonVariant x; x.set(v); n->kind = JsonNode::LIST; n->real = true; n->list.push_back(x.n); }
  template <class T> T add() const { T x; if (T::KIND != JsonNode::NUL) x.n->kind = JsonNode::MAP; x.n->real = true; n->kind = JsonNode::LIST; n->real = true; n->list.push_back(x.n); return x; }
  template <class T> T to() const { T x; x.n = n; n->kind = T::KIND; n->real = true; n->list.clear(); n->map.clear(); return x; }
  template <class T> static constexpr bool PLAIN = std::is_arithmetic<T>::value || std::is_same<T, const char*>::value;
  template <class T> T as() const {
    if constexpr (std::is_same<T, bool>::value) return n->s == "true";
    else if constexpr (std::is_same<T, const char*>::value) return n->kind == JsonNode::TEXT ? n->s.c_str() : nullptr;
    else if constexpr (std::is_floating_point<T>::value) return atof(n->s.c_str());
    else if constexpr (std::is_arithmetic<T>::value) return atoll(n->s.c_str());
    else { T x; x.n = n; return x; }
  }
  template <class T> bool is() const {
    const bool word = n->s == "true" || n->s == "false";
    if constexpr (std::is_same<T, bool>::value) return n->kind == JsonNode::RAW && word;
    else if constexpr (std::is_same<T, const char*>::value) return n->kind == JsonNode::TEXT;
    else if constexpr (std::is_floating_point<T>::value) return n->kind == JsonNode::RAW && !word;
    else if constexpr (std::is_arithmetic<T>::value) return n->kind == JsonNode::RAW && !word && n->s.find_first_of(".eEn") == std::string::npos;
    else return n->kind == T::KIND && n->alive();
  }
  bool isNull() const { return !n->alive() || n->kind == JsonNode::NUL; }
  void remove(const char* k) const { auto& m = n->map; for (size_t i = 0; i < m.size(); i++) if (m[i].first == k) { m.erase(m.begin() + i); break; } }
  static constexpr auto KIND = JsonNode::NUL;
};
using JsonVariantConst = JsonVariant;
struct JsonPairConst { struct Key { std::string s; const char* c_str() const { return s.c_str(); } } k; JsonVariant v; const Key& key() const { return k; } JsonVariant value() const { return v; } };
struct JsonObject : JsonVariant {
  JsonObject() {}
  JsonObject(const JsonVariant& v) : JsonVariant(v) {}
  static constexpr auto KIND = JsonNode::MAP;
  struct It { const JsonObject* a; size_t i; JsonPairConst operator*() const { JsonPairConst p; p.k.s = a->n->map[i].first; p.v.n = a->n->map[i].second; return p; } It& operator++() { i++; return *this; } bool operator!=(const It& o) const { return i != o.i; } };
  It begin() const { return {this, 0}; }
  It end() const { return {this, n->map.size()}; }
};
using JsonObjectConst = JsonObject;
struct JsonArray : JsonVariant {
  JsonArray() {}
  JsonArray(const JsonVariant& v) : JsonVariant(v) {}
  static constexpr auto KIND = JsonNode::LIST;
  struct It { const JsonArray* a; int i; JsonVariant operator*() const { return (*a)[i]; } It& operator++() { i++; return *this; } bool operator!=(const It& o) const { return i != o.i; } };
  It begin() const { return {this, 0}; }
  It end() const { return {this, (int)size()}; }
};
using JsonArrayConst = JsonArray;
struct JsonDocument : JsonVariant { void clear() { put(JsonNode::NUL, ""); } };
inline bool operator|(const JsonVariant& v, bool d) { return v.n->kind == JsonNode::RAW ? v.n->s == "true" : d; }
template <class T, class = std::enable_if_t<std::is_arithmetic<T>::value && !std::is_same<T, bool>::value>> T operator|(const JsonVariant& v, T d) { return v.n->kind == JsonNode::RAW && v.n->s != "true" && v.n->s != "false" ? (T)atof(v.n->s.c_str()) : d; }
inline const char* operator|(const JsonVariant& v, const char* d) { return v.n->kind == JsonNode::TEXT ? v.n->s.c_str() : d; }

struct DeserializationError { enum Code { Ok, InvalidInput } code; operator bool() const { return code != Ok; } bool operator==(Code c) const { return code == c; } };
struct JsonReader {
  const char* p;
  int depth = 0;
  void space() { while (*p && strchr(" \t\r\n", *p)) p++; }
  bool text(std::string& o) {
    if (*p++ != '"') return false;
    while (*p && *p != '"') {
      if (*p == '\\') { p++; if (*p == 'n') o += '\n'; else if (*p == 'u') { o += '?'; for (int i = 0; i < 4 && p[1]; i++) p++; } else if (*p) o += *p; else return false; p++; }
      else o += *p++;
    }
    return *p++ == '"';
  }
  bool value(JsonNode& n) {
    if (++depth > 20) return false;
    n.real = true;
    space();
    bool ok = true;
    if (*p == '"') { n.kind = JsonNode::TEXT; ok = text(n.s); }
    else if (*p == '[' || *p == '{') {
      const char end = *p == '[' ? ']' : '}';
      n.kind = end == ']' ? JsonNode::LIST : JsonNode::MAP;
      p++;
      space();
      if (*p == end) p++;
      else for (;;) {
        auto c = std::make_shared<JsonNode>();
        std::string k;
        if (end == '}') { space(); if (!text(k)) return false; space(); if (*p++ != ':') return false; }
        if (!value(*c)) return false;
        if (end == ']') n.list.push_back(c); else n.map.push_back({k, c});
        space();
        if (*p == ',') { p++; continue; }
        if (*p++ != end) return false;
        break;
      }
    } else {
      while (*p && !strchr(",]} \t\r\n", *p)) n.s += *p++;
      if (n.s == "null") { n.kind = JsonNode::NUL; n.s.clear(); }
      else { n.kind = JsonNode::RAW; ok = n.s == "true" || n.s == "false" || (n.s.size() && strspn(n.s.c_str(), "0123456789+-.eE") == n.s.size()); }
    }
    depth--;
    return ok;
  }
};
inline DeserializationError deserializeJson(JsonDocument& d, const String& s) {
  d.n = std::make_shared<JsonNode>();
  JsonReader r{s.c_str()};
  return {r.value(*d.n) ? DeserializationError::Ok : DeserializationError::InvalidInput};
}
inline DeserializationError deserializeJson(JsonDocument& d, fs::File& f) {
  std::string s(f.size(), 0);
  f.read((uint8_t*)&s[0], s.size());
  return deserializeJson(d, String(s));
}
inline DeserializationError deserializeJson(JsonDocument& d, const char* s, size_t n) { return deserializeJson(d, String(std::string(s, n))); }
inline size_t serializeJson(const JsonDocument& d, String& s) { d.n->print(s.s); return s.length(); }
inline size_t measureJson(const JsonDocument& d) { std::string o; d.n->print(o); return o.size(); }
inline size_t serializeJson(const JsonDocument& d, fs::File& f) { std::string o; d.n->print(o); return f.write((const uint8_t*)o.data(), o.size()); }
