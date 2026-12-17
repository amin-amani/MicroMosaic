// Tiny JSON writer (no external dependency).
#pragma once
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace pcb {
class JsonWriter {
  std::ostringstream os_;
  std::vector<bool> first_;
  bool afterKey_ = false;
  void sep() {
    if (afterKey_) { afterKey_ = false; return; }
    if (!first_.empty()) {
      if (first_.back()) first_.back() = false; else os_ << ",";
      os_ << "\n" << std::string(first_.size() * 2, ' ');
    }
  }
  static std::string quote(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
      switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\t': o += "\\t"; break;
        default:
          if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; } else o += char(c);
      }
    }
    return o + "\"";
  }
  static std::string num(double v) {
    if (!std::isfinite(v)) return "0";
    char b[40]; std::snprintf(b, sizeof b, "%.10g", v); return b;
  }
 public:
  JsonWriter& beginObject() { sep(); os_ << "{"; first_.push_back(true); return *this; }
  JsonWriter& endObject() { bool e = first_.back(); first_.pop_back(); if (!e) os_ << "\n" << std::string(first_.size() * 2, ' '); os_ << "}"; return *this; }
  JsonWriter& beginArray() { sep(); os_ << "["; first_.push_back(true); return *this; }
  JsonWriter& endArray() { bool e = first_.back(); first_.pop_back(); if (!e) os_ << "\n" << std::string(first_.size() * 2, ' '); os_ << "]"; return *this; }
  JsonWriter& key(const std::string& k) { sep(); os_ << quote(k) << ": "; afterKey_ = true; return *this; }
  JsonWriter& value(double v) { sep(); os_ << num(v); return *this; }
  JsonWriter& value(int v) { sep(); os_ << v; return *this; }
  JsonWriter& value(long long v) { sep(); os_ << v; return *this; }
  JsonWriter& value(bool v) { sep(); os_ << (v ? "true" : "false"); return *this; }
  JsonWriter& value(const std::string& v) { sep(); os_ << quote(v); return *this; }
  JsonWriter& value(const char* v) { return value(std::string(v)); }
  JsonWriter& null() { sep(); os_ << "null"; return *this; }
  // number or null when the quantity could not be computed
  JsonWriter& opt(const std::string& k, bool has, double v) { key(k); return has ? value(v) : null(); }
  JsonWriter& numbers(const std::vector<double>& v) {
    sep(); os_ << "[";
    for (size_t i = 0; i < v.size(); ++i) os_ << (i ? ", " : "") << num(v[i]);
    os_ << "]"; return *this;
  }
  template <class T> JsonWriter& kv(const std::string& k, const T& v) { key(k); return value(v); }
  std::string str() const { return os_.str() + "\n"; }
};
}  // namespace pcb
