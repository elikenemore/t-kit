#pragma once
// A small stand-in for ArduinoJson: enough for the answers and settings of the apps that tools/screens.cpp runs.
#include <map>
#include <memory>
#include <vector>
#include "Arduino.h"
struct JsonNode {
  enum { NUL, RAW, TEXT, LIST, MAP } kind = NUL;
  std::string s;
  std::vector<std::shared_ptr<JsonNode>> list;
  std::vector<std::pair<std::string, std::shared_ptr<JsonNode>>> map;
  void print(std::string& o) const {
    if (kind == NUL) o += "null";
    if (kind == RAW) o += s;
    if (kind == TEXT) { o += '"'; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; o += c; } o += '"'; }
    if (kind == LIST) { o += '['; for (size_t i = 0; i < list.size(); i++) { if (i) o += ','; list[i]->print(o); } o += ']'; }
    if (kind == MAP) { o += '{'; for (size_t i = 0; i < map.size(); i++) { if (i) o += ','; o += '"' + map[i].first + "\":"; map[i].second->print(o); } o += '}'; }
  }
};
struct Raw { String s; };
inline Raw serialized(const String& s) { return {s}; }
struct JsonVariant {
  std::shared_ptr<JsonNode> n = std::make_shared<JsonNode>();
  void set(const Raw& r) { n->kind = JsonNode::RAW; n->s = r.s.s; }
  void set(const String& v) { n->kind = JsonNode::TEXT; n->s = v.s; }
  void set(const char* v) { n->kind = v ? JsonNode::TEXT : JsonNode::NUL; n->s = v ? v : ""; }
  void set(bool v) { set(Raw{v ? "true" : "false"}); }
  void set(std::nullptr_t) { n->kind = JsonNode::NUL; }
  template <class T, class = std::enable_if_t<std::is_arithmetic<T>::value>> void set(T v) { if (std::is_floating_point<T>::value) set(Raw{String((double)v, 4)}); else set(Raw{String((long)v)}); }
  template <class T> JsonVariant& operator=(const T& v) { set(v); return *this; }
  JsonVariant operator[](const char* k) const {
    n->kind = JsonNode::MAP;
    for (auto& e : n->map) if (e.first == k) { JsonVariant v; v.n = e.second; return v; }
    JsonVariant v;
    n->map.push_back({k, v.n});
    return v;
  }
  template <class T> void add(const T& v) const { JsonVariant x; x.set(v); n->kind = JsonNode::LIST; n->list.push_back(x.n); }
  template <class T> T add() const { T x; n->kind = JsonNode::LIST; n->list.push_back(x.n); return x; }
  template <class T> T to() const { T x; x.n = n; n->kind = JsonNode::NUL; n->list.clear(); n->map.clear(); return x; }
};
struct JsonObject : JsonVariant {};
struct JsonArray : JsonVariant {};
struct JsonDocument : JsonVariant {};
inline bool operator|(const JsonVariant& v, bool d) { return v.n->kind == JsonNode::RAW ? v.n->s == "true" : d; }
inline int operator|(const JsonVariant& v, int d) { return v.n->kind == JsonNode::RAW ? atoi(v.n->s.c_str()) : d; }
inline float operator|(const JsonVariant& v, float d) { return v.n->kind == JsonNode::RAW ? atof(v.n->s.c_str()) : d; }
