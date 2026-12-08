#pragma once

// A small, dependency-free dynamically typed value used as the interchange
// format between parsers, evaluators and the task runner.  Everything is
// inline so that plugins can use it without linking against the core library.

#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <ostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace postprover {

class Value {
 public:
  enum class Type { Null, Boolean, Integer, Unsigned, Number, String, Array, Object };

  using Array = std::vector<Value>;
  using Object = std::vector<std::pair<std::string, Value>>;

  Value() = default;

  static Value New_NullValue() { return Value(); }

  static Value New_BooleanValue(bool v) {
    Value out;
    out.type_ = Type::Boolean;
    out.bool_ = v;
    return out;
  }

  static Value New_IntegerValue(std::int64_t v) {
    Value out;
    out.type_ = Type::Integer;
    out.int_ = v;
    return out;
  }

  static Value New_UnsignedValue(std::uint64_t v) {
    Value out;
    out.type_ = Type::Unsigned;
    out.uint_ = v;
    return out;
  }

  static Value New_NumberValue(double v) {
    Value out;
    out.type_ = Type::Number;
    out.number_ = v;
    return out;
  }

  static Value New_StringValue(std::string v) {
    Value out;
    out.type_ = Type::String;
    out.string_ = std::move(v);
    return out;
  }

  static Value New_ArrayValue(Array items = {}) {
    Value out;
    out.type_ = Type::Array;
    out.array_ = std::move(items);
    return out;
  }

  static Value New_ObjectValue(Object members = {}) {
    Value out;
    out.type_ = Type::Object;
    out.object_ = std::move(members);
    return out;
  }

  Type Get_ValueType() const { return type_; }
  bool Test_Null() const { return type_ == Type::Null; }
  bool Test_Boolean() const { return type_ == Type::Boolean; }
  bool Test_Integer() const { return type_ == Type::Integer; }
  bool Test_Unsigned() const { return type_ == Type::Unsigned; }
  bool Test_Number() const { return type_ == Type::Number; }
  bool Test_String() const { return type_ == Type::String; }
  bool Test_Array() const { return type_ == Type::Array; }
  bool Test_Object() const { return type_ == Type::Object; }

  bool ConvertTo_Boolean(bool fallback = false) const {
    return type_ == Type::Boolean ? bool_ : fallback;
  }
  std::int64_t ConvertTo_Integer(std::int64_t fallback = 0) const {
    if (type_ == Type::Integer) return int_;
    if (type_ == Type::Unsigned) return static_cast<std::int64_t>(uint_);
    if (type_ == Type::Number) return static_cast<std::int64_t>(number_);
    if (type_ == Type::Boolean) return bool_ ? 1 : 0;
    return fallback;
  }
  std::uint64_t ConvertTo_Unsigned(std::uint64_t fallback = 0) const {
    if (type_ == Type::Unsigned) return uint_;
    if (type_ == Type::Integer) return static_cast<std::uint64_t>(int_);
    if (type_ == Type::Number) return static_cast<std::uint64_t>(number_);
    return fallback;
  }
  double ConvertTo_Number(double fallback = 0.0) const {
    if (type_ == Type::Number) return number_;
    if (type_ == Type::Integer) return static_cast<double>(int_);
    if (type_ == Type::Unsigned) return static_cast<double>(uint_);
    return fallback;
  }
  const std::string& ConvertTo_String() const { return string_; }

  Value& Add_Item(Value v) {
    if (type_ != Type::Array) {
      Clear_Value();
      type_ = Type::Array;
    }
    array_.push_back(std::move(v));
    return *this;
  }

  Value& Set_Member(std::string key, Value v) {
    if (type_ != Type::Object) {
      Clear_Value();
      type_ = Type::Object;
    }
    for (auto& member : object_) {
      if (member.first == key) {
        member.second = std::move(v);
        return *this;
      }
    }
    object_.emplace_back(std::move(key), std::move(v));
    return *this;
  }

  const Value* Find_Member(const std::string& key) const {
    if (type_ != Type::Object) return nullptr;
    for (const auto& member : object_) {
      if (member.first == key) return &member.second;
    }
    return nullptr;
  }

  const Array& Get_Item() const { return array_; }
  Array& Get_Item() { return array_; }
  const Object& Get_Member() const { return object_; }
  Object& Get_Member() { return object_; }

  std::string ConvertTo_Json(int indent = 2) const {
    std::ostringstream stream;
    Write_Json(stream, indent);
    return stream.str();
  }

  // Streaming JSON writer; avoids materializing the whole document.
  void Write_Json(std::ostream& out, int indent = 2) const { Write_JsonStream(out, indent, 0); }

 private:
  void Clear_Value() {
    type_ = Type::Null;
    bool_ = false;
    int_ = 0;
    uint_ = 0;
    number_ = 0.0;
    string_.clear();
    array_.clear();
    object_.clear();
  }

  static void Write_Indent(std::string& out, int indent, int depth) {
    if (indent <= 0) return;
    out.append(static_cast<std::size_t>(indent * depth), ' ');
  }

  static void Write_EscapedText(std::string& out, const std::string& s) {
    out.push_back('"');
    for (unsigned char c : s) {
      switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
          if (c < 0x20) {
            static const char* hex = "0123456789abcdef";
            out += "\\u00";
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
          } else {
            out.push_back(static_cast<char>(c));
          }
      }
    }
    out.push_back('"');
  }

  void Write_Json(std::string& out, int indent, int depth) const {
    switch (type_) {
      case Type::Null:
        out += "null";
        break;
      case Type::Boolean:
        out += bool_ ? "true" : "false";
        break;
      case Type::Integer:
        out += std::to_string(int_);
        break;
      case Type::Unsigned:
        out += std::to_string(uint_);
        break;
      case Type::Number: {
        if (!std::isfinite(number_)) {
          out += "null";
          break;
        }
        std::ostringstream oss;
        oss << std::setprecision(17) << number_;
        out += oss.str();
        break;
      }
      case Type::String:
        Write_EscapedText(out, string_);
        break;
      case Type::Array: {
        out.push_back('[');
        if (!array_.empty()) {
          bool pretty = indent > 0;
          for (std::size_t i = 0; i < array_.size(); ++i) {
            if (i != 0) out.push_back(',');
            if (pretty) {
              out.push_back('\n');
              Write_Indent(out, indent, depth + 1);
            }
            array_[i].Write_Json(out, indent, depth + 1);
          }
          if (pretty) {
            out.push_back('\n');
            Write_Indent(out, indent, depth);
          }
        }
        out.push_back(']');
        break;
      }
      case Type::Object: {
        out.push_back('{');
        if (!object_.empty()) {
          bool pretty = indent > 0;
          for (std::size_t i = 0; i < object_.size(); ++i) {
            if (i != 0) out.push_back(',');
            if (pretty) {
              out.push_back('\n');
              Write_Indent(out, indent, depth + 1);
            }
            Write_EscapedText(out, object_[i].first);
            out.push_back(':');
            if (pretty) out.push_back(' ');
            object_[i].second.Write_Json(out, indent, depth + 1);
          }
          if (pretty) {
            out.push_back('\n');
            Write_Indent(out, indent, depth);
          }
        }
        out.push_back('}');
        break;
      }
    }
  }

  Type type_ = Type::Null;
  bool bool_ = false;
  std::int64_t int_ = 0;
  std::uint64_t uint_ = 0;
  double number_ = 0.0;
  std::string string_;
  Array array_;
  Object object_;

  static void Write_Indent(std::ostream& out, int indent, int depth) {
    if (indent <= 0) return;
    out << std::string(static_cast<std::size_t>(indent * depth), ' ');
  }

  static void Write_EscapedText(std::ostream& out, const std::string& s) {
    out.put('"');
    for (unsigned char c : s) {
      switch (c) {
        case '"': out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\b': out << "\\b"; break;
        case '\f': out << "\\f"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default:
          if (c < 0x20) {
            static const char* hex = "0123456789abcdef";
            out << "\\u00";
            out.put(hex[(c >> 4) & 0xF]);
            out.put(hex[c & 0xF]);
          } else {
            out.put(static_cast<char>(c));
          }
      }
    }
    out.put('"');
  }

  void Write_JsonStream(std::ostream& out, int indent, int depth) const {
    switch (type_) {
      case Type::Null:
        out << "null";
        break;
      case Type::Boolean:
        out << (bool_ ? "true" : "false");
        break;
      case Type::Integer:
        out << int_;
        break;
      case Type::Unsigned:
        out << uint_;
        break;
      case Type::Number:
        if (!std::isfinite(number_)) {
          out << "null";
        } else {
          out << std::setprecision(17) << number_;
        }
        break;
      case Type::String:
        Write_EscapedText(out, string_);
        break;
      case Type::Array: {
        out.put('[');
        if (!array_.empty()) {
          const bool pretty = indent > 0;
          for (std::size_t i = 0; i < array_.size(); ++i) {
            if (i != 0) out.put(',');
            if (pretty) {
              out.put('\n');
              Write_Indent(out, indent, depth + 1);
            }
            array_[i].Write_JsonStream(out, indent, depth + 1);
          }
          if (pretty) {
            out.put('\n');
            Write_Indent(out, indent, depth);
          }
        }
        out.put(']');
        break;
      }
      case Type::Object: {
        out.put('{');
        if (!object_.empty()) {
          const bool pretty = indent > 0;
          for (std::size_t i = 0; i < object_.size(); ++i) {
            if (i != 0) out.put(',');
            if (pretty) {
              out.put('\n');
              Write_Indent(out, indent, depth + 1);
            }
            Write_EscapedText(out, object_[i].first);
            out.put(':');
            if (pretty) out.put(' ');
            object_[i].second.Write_JsonStream(out, indent, depth + 1);
          }
          if (pretty) {
            out.put('\n');
            Write_Indent(out, indent, depth);
          }
        }
        out.put('}');
        break;
      }
    }
  }
};

}  // namespace postprover
