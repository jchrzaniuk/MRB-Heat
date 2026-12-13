// Minimalny parser i porównywacz JSON do testów i narzędzi (nie jest częścią biblioteki).
#ifndef ATMOSFRAME_TOOLS_JSON_H
#define ATMOSFRAME_TOOLS_JSON_H

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace afjson {

struct Value {
  enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
  bool b = false;
  double num = 0;
  std::string str;
  std::vector<Value> arr;
  std::vector<std::pair<std::string, Value>> obj;

  const Value* get(const std::string& key) const {
    for (const auto& kv : obj)
      if (kv.first == key) return &kv.second;
    return nullptr;
  }
};

class Parser {
 public:
  Parser(const char* s, size_t n) : s_(s), n_(n) {}
  // Zwraca false i ustawia error() przy błędzie składni.
  bool parse(Value* out) {
    skip_ws();
    if (!value(out)) return false;
    skip_ws();
    if (i_ != n_) return fail("śmieci po wartości");
    return true;
  }
  const std::string& error() const { return err_; }

 private:
  bool fail(const char* m) {
    if (err_.empty()) err_ = std::string(m) + " @" + std::to_string(i_);
    return false;
  }
  void skip_ws() {
    while (i_ < n_ && (s_[i_] == ' ' || s_[i_] == '\n' || s_[i_] == '\t' || s_[i_] == '\r')) ++i_;
  }
  bool lit(const char* w) {
    size_t k = 0;
    while (w[k] != '\0') {
      if (i_ + k >= n_ || s_[i_ + k] != w[k]) return false;
      ++k;
    }
    i_ += k;
    return true;
  }
  bool value(Value* v) {
    if (i_ >= n_) return fail("koniec danych");
    char c = s_[i_];
    if (c == '{') return object(v);
    if (c == '[') return array(v);
    if (c == '"') {
      v->type = Value::Str;
      return string(&v->str);
    }
    if (c == 't') { v->type = Value::Bool; v->b = true; return lit("true") || fail("literał"); }
    if (c == 'f') { v->type = Value::Bool; v->b = false; return lit("false") || fail("literał"); }
    if (c == 'n') { v->type = Value::Null; return lit("null") || fail("literał"); }
    return number(v);
  }
  bool number(Value* v) {
    const char* start = s_ + i_;
    char* end = nullptr;
    double d = std::strtod(start, &end);
    if (end == start || static_cast<size_t>(end - s_) > n_) return fail("liczba");
    i_ = static_cast<size_t>(end - s_);
    v->type = Value::Num;
    v->num = d;
    return true;
  }
  static void put_utf8(std::string* o, unsigned cp) {
    if (cp < 0x80) *o += static_cast<char>(cp);
    else if (cp < 0x800) { *o += static_cast<char>(0xC0 | (cp >> 6)); *o += static_cast<char>(0x80 | (cp & 0x3F)); }
    else { *o += static_cast<char>(0xE0 | (cp >> 12)); *o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); *o += static_cast<char>(0x80 | (cp & 0x3F)); }
  }
  bool string(std::string* out) {
    ++i_;  // "
    out->clear();
    while (i_ < n_ && s_[i_] != '"') {
      char c = s_[i_++];
      if (c != '\\') { *out += c; continue; }
      if (i_ >= n_) return fail("ucięty escape");
      char e = s_[i_++];
      switch (e) {
        case 'n': *out += '\n'; break;
        case 't': *out += '\t'; break;
        case 'r': *out += '\r'; break;
        case 'b': *out += '\b'; break;
        case 'f': *out += '\f'; break;
        case '/': case '\\': case '"': *out += e; break;
        case 'u': {
          if (i_ + 4 > n_) return fail("ucięty \\u");
          unsigned cp = 0;
          for (int k = 0; k < 4; ++k) {
            char h = s_[i_++];
            cp <<= 4;
            if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
            else return fail("zły \\u");
          }
          put_utf8(out, cp);
          break;
        }
        default: return fail("zły escape");
      }
    }
    if (i_ >= n_) return fail("nieskończony napis");
    ++i_;
    return true;
  }
  bool array(Value* v) {
    v->type = Value::Arr;
    ++i_;
    skip_ws();
    if (i_ < n_ && s_[i_] == ']') { ++i_; return true; }
    for (;;) {
      Value e;
      skip_ws();
      if (!value(&e)) return false;
      v->arr.push_back(std::move(e));
      skip_ws();
      if (i_ < n_ && s_[i_] == ',') { ++i_; continue; }
      if (i_ < n_ && s_[i_] == ']') { ++i_; return true; }
      return fail("oczekiwano , lub ]");
    }
  }
  bool object(Value* v) {
    v->type = Value::Obj;
    ++i_;
    skip_ws();
    if (i_ < n_ && s_[i_] == '}') { ++i_; return true; }
    for (;;) {
      skip_ws();
      if (i_ >= n_ || s_[i_] != '"') return fail("oczekiwano klucza");
      std::string key;
      if (!string(&key)) return false;
      skip_ws();
      if (i_ >= n_ || s_[i_] != ':') return fail("oczekiwano :");
      ++i_;
      skip_ws();
      Value e;
      if (!value(&e)) return false;
      v->obj.emplace_back(std::move(key), std::move(e));
      skip_ws();
      if (i_ < n_ && s_[i_] == ',') { ++i_; continue; }
      if (i_ < n_ && s_[i_] == '}') { ++i_; return true; }
      return fail("oczekiwano , lub }");
    }
  }

  const char* s_;
  size_t n_;
  size_t i_ = 0;
  std::string err_;
};

inline bool nums_close(double a, double b) {
  if (a == b) return true;
  return std::fabs(a - b) <= 1e-6 * std::fmax(std::fabs(a), std::fabs(b)) + 1e-9;
}

// Porównanie strukturalne (kolejność kluczy bez znaczenia, liczby z tolerancją).
// Zwraca false i wpisuje ścieżkę pierwszej różnicy do *where.
inline bool equal(const Value& a, const Value& b, const std::string& path, std::string* where) {
  auto bad = [&](const std::string& why) { *where = path + ": " + why; return false; };
  if (a.type != b.type) return bad("różny typ");
  switch (a.type) {
    case Value::Null: return true;
    case Value::Bool: return a.b == b.b ? true : bad("różna wartość bool");
    case Value::Num:
      return nums_close(a.num, b.num) ? true
                                      : bad("oczekiwano " + std::to_string(a.num) + ", jest " + std::to_string(b.num));
    case Value::Str: return a.str == b.str ? true : bad("oczekiwano \"" + a.str + "\", jest \"" + b.str + "\"");
    case Value::Arr:
      if (a.arr.size() != b.arr.size())
        return bad("długość tablicy " + std::to_string(a.arr.size()) + " vs " + std::to_string(b.arr.size()));
      for (size_t i = 0; i < a.arr.size(); ++i)
        if (!equal(a.arr[i], b.arr[i], path + "[" + std::to_string(i) + "]", where)) return false;
      return true;
    case Value::Obj:
      if (a.obj.size() != b.obj.size()) {
        for (const auto& kv : a.obj)
          if (!b.get(kv.first)) return bad("brak klucza \"" + kv.first + "\" po stronie C++");
        for (const auto& kv : b.obj)
          if (!a.get(kv.first)) return bad("nadmiarowy klucz \"" + kv.first + "\" po stronie C++");
      }
      for (const auto& kv : a.obj) {
        const Value* o = b.get(kv.first);
        if (!o) return bad("brak klucza \"" + kv.first + "\" po stronie C++");
        if (!equal(kv.second, *o, path + "." + kv.first, where)) return false;
      }
      return true;
  }
  return false;
}

}  // namespace afjson

#endif
