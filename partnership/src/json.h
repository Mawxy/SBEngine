// Minimal JSON writer.
#pragma once
#include <cmath>
#include <cstdio>
#include <string>

namespace pd {

class Json {
 public:
  Json& obj() { sep(); s_ += '{'; first_ = true; return *this; }
  Json& end_obj() { s_ += '}'; first_ = false; return *this; }
  Json& arr() { sep(); s_ += '['; first_ = true; return *this; }
  Json& end_arr() { s_ += ']'; first_ = false; return *this; }
  Json& key(const char* k) { sep(); str_raw(k); s_ += ':'; first_ = true; return *this; }
  Json& v(const std::string& x) { sep(); str_raw(x); return *this; }
  Json& v(const char* x) { return v(std::string(x)); }
  Json& v(int x) { sep(); s_ += std::to_string(x); return *this; }
  Json& v(long long x) { sep(); s_ += std::to_string(x); return *this; }
  Json& v(bool x) { sep(); s_ += x ? "true" : "false"; return *this; }
  Json& v(double x, int prec = 4) {
    sep();
    if (!std::isfinite(x)) { s_ += "null"; return *this; }
    char b[48];
    std::snprintf(b, sizeof b, "%.*f", prec, x);
    s_ += b;
    return *this;
  }
  Json& null() { sep(); s_ += "null"; return *this; }
  Json& raw(const std::string& x) { sep(); s_ += x; return *this; }
  template <class T>
  Json& kv(const char* k, T x) { key(k); return v(x); }
  Json& kd(const char* k, double x, int prec = 4) { key(k); return v(x, prec); }
  const std::string& str() const { return s_; }

 private:
  void sep() {
    if (!first_) s_ += ',';
    first_ = false;
  }
  void str_raw(const std::string& x) {
    s_ += '"';
    for (char c : x) {
      if (c == '"' || c == '\\') { s_ += '\\'; s_ += c; }
      else if (c == '\n') s_ += "\\n";
      else if ((unsigned char)c < 0x20) s_ += ' ';
      else s_ += c;
    }
    s_ += '"';
  }
  std::string s_;
  bool first_ = true;
};

}  // namespace pd
