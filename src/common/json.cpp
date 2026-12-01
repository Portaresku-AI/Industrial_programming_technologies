#include "json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace tsch {

namespace {

const Json& nullJson() {
    static const Json n;
    return n;
}

const char* typeName(Json::Type t) {
    switch (t) {
        case Json::Type::Null: return "null";
        case Json::Type::Bool: return "boolean";
        case Json::Type::Number: return "number";
        case Json::Type::String: return "string";
        case Json::Type::Array: return "array";
        case Json::Type::Object: return "object";
    }
    return "?";
}

// ---------------------------------------------------------------------------
// Рекурсивный разборщик JSON (RFC 8259)
// ---------------------------------------------------------------------------
class Parser {
public:
    explicit Parser(const std::string& s) : s_(s) {}

    Json parseDocument() {
        skipWs();
        Json v = parseValue(0);
        skipWs();
        if (pos_ != s_.size()) fail("лишние символы после JSON-значения");
        return v;
    }

private:
    [[noreturn]] void fail(const std::string& msg) const {
        // Вычисляем строку и столбец для понятного сообщения
        size_t line = 1, col = 1;
        for (size_t i = 0; i < pos_ && i < s_.size(); ++i) {
            if (s_[i] == '\n') { ++line; col = 1; } else { ++col; }
        }
        throw JsonError("ошибка JSON (строка " + std::to_string(line) + ", столбец " +
                        std::to_string(col) + "): " + msg);
    }

    void skipWs() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r'))
            ++pos_;
    }

    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }

    void expect(char c) {
        if (peek() != c) fail(std::string("ожидался символ '") + c + "'");
        ++pos_;
    }

    Json parseValue(int depth) {
        if (depth > 200) fail("слишком глубокая вложенность");
        char c = peek();
        if (c == '{') return parseObject(depth);
        if (c == '[') return parseArray(depth);
        if (c == '"') return Json(parseString());
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        if (s_.compare(pos_, 4, "true") == 0) { pos_ += 4; return Json(true); }
        if (s_.compare(pos_, 5, "false") == 0) { pos_ += 5; return Json(false); }
        if (s_.compare(pos_, 4, "null") == 0) { pos_ += 4; return Json(); }
        if (pos_ >= s_.size()) fail("неожиданный конец данных");
        fail(std::string("неожиданный символ '") + c + "'");
    }

    Json parseObject(int depth) {
        expect('{');
        Json obj = Json::object();
        skipWs();
        if (peek() == '}') { ++pos_; return obj; }
        while (true) {
            skipWs();
            if (peek() != '"') fail("ожидался ключ-строка");
            std::string key = parseString();
            if (obj.has(key)) fail("повторяющийся ключ \"" + key + "\"");
            skipWs();
            expect(':');
            skipWs();
            obj[key] = parseValue(depth + 1);
            skipWs();
            if (peek() == ',') { ++pos_; continue; }
            if (peek() == '}') { ++pos_; return obj; }
            fail("ожидалась ',' или '}'");
        }
    }

    Json parseArray(int depth) {
        expect('[');
        Json arr = Json::array();
        skipWs();
        if (peek() == ']') { ++pos_; return arr; }
        while (true) {
            skipWs();
            arr.push(parseValue(depth + 1));
            skipWs();
            if (peek() == ',') { ++pos_; continue; }
            if (peek() == ']') { ++pos_; return arr; }
            fail("ожидалась ',' или ']'");
        }
    }

    static void appendUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    unsigned parseHex4() {
        if (pos_ + 4 > s_.size()) fail("неполная escape-последовательность \\u");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else fail("неверная шестнадцатеричная цифра в \\u");
        }
        return v;
    }

    std::string parseString() {
        expect('"');
        std::string out;
        while (true) {
            if (pos_ >= s_.size()) fail("незакрытая строка");
            char c = s_[pos_++];
            if (c == '"') break;
            if (static_cast<unsigned char>(c) < 0x20) fail("управляющий символ внутри строки");
            if (c != '\\') { out += c; continue; }
            if (pos_ >= s_.size()) fail("незакрытая строка");
            char e = s_[pos_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp = parseHex4();
                    if (cp >= 0xD800 && cp <= 0xDBFF) {  // суррогатная пара
                        if (s_.compare(pos_, 2, "\\u") != 0) fail("ожидалась вторая половина суррогатной пары");
                        pos_ += 2;
                        unsigned lo = parseHex4();
                        if (lo < 0xDC00 || lo > 0xDFFF) fail("неверная суррогатная пара");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: fail(std::string("неизвестная escape-последовательность \\") + e);
            }
        }
        return out;
    }

    Json parseNumber() {
        size_t start = pos_;
        if (peek() == '-') ++pos_;
        if (peek() == '0') {
            ++pos_;
        } else if (peek() >= '1' && peek() <= '9') {
            while (peek() >= '0' && peek() <= '9') ++pos_;
        } else {
            fail("неверное число");
        }
        if (peek() == '.') {
            ++pos_;
            if (!(peek() >= '0' && peek() <= '9')) fail("неверное число");
            while (peek() >= '0' && peek() <= '9') ++pos_;
        }
        if (peek() == 'e' || peek() == 'E') {
            ++pos_;
            if (peek() == '+' || peek() == '-') ++pos_;
            if (!(peek() >= '0' && peek() <= '9')) fail("неверное число");
            while (peek() >= '0' && peek() <= '9') ++pos_;
        }
        return Json(std::strtod(s_.substr(start, pos_ - start).c_str(), nullptr));
    }

    const std::string& s_;
    size_t pos_ = 0;
};

void escapeString(std::string& out, const std::string& s) {
    out += '"';
    for (char ch : s) {
        auto c = static_cast<unsigned char>(ch);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += ch;  // UTF-8 выводится как есть
                }
        }
    }
    out += '"';
}

}  // namespace

Json::Json(const std::vector<std::string>& v) : type_(Type::Array) {
    for (const auto& s : v) arr_.emplace_back(s);
}

Json Json::array() {
    Json j;
    j.type_ = Type::Array;
    return j;
}

Json Json::object() {
    Json j;
    j.type_ = Type::Object;
    return j;
}

bool Json::asBool() const {
    if (type_ != Type::Bool) throw JsonError(std::string("ожидался boolean, получен ") + typeName(type_));
    return bool_;
}

double Json::asNumber() const {
    if (type_ != Type::Number) throw JsonError(std::string("ожидалось число, получен ") + typeName(type_));
    return num_;
}

long long Json::asInt() const {
    double d = asNumber();
    if (std::floor(d) != d) throw JsonError("ожидалось целое число");
    return static_cast<long long>(d);
}

const std::string& Json::asString() const {
    if (type_ != Type::String) throw JsonError(std::string("ожидалась строка, получен ") + typeName(type_));
    return str_;
}

std::vector<std::string> Json::asStringList() const {
    if (type_ != Type::Array) throw JsonError(std::string("ожидался массив строк, получен ") + typeName(type_));
    std::vector<std::string> out;
    for (const auto& item : arr_) {
        if (!item.isString()) throw JsonError("ожидался массив строк, найден элемент типа " + std::string(typeName(item.type_)));
        out.push_back(item.str_);
    }
    return out;
}

const std::vector<Json>& Json::items() const {
    if (type_ != Type::Array) throw JsonError(std::string("ожидался массив, получен ") + typeName(type_));
    return arr_;
}

void Json::push(Json v) {
    if (type_ == Type::Null) type_ = Type::Array;
    if (type_ != Type::Array) throw JsonError("push() применим только к массиву");
    arr_.push_back(std::move(v));
}

size_t Json::size() const {
    if (type_ == Type::Array || type_ == Type::Object) return arr_.size();
    return 0;
}

bool Json::has(const std::string& key) const {
    if (type_ != Type::Object) return false;
    for (const auto& k : keys_)
        if (k == key) return true;
    return false;
}

const Json& Json::operator[](const std::string& key) const {
    if (type_ != Type::Object) return nullJson();
    for (size_t i = 0; i < keys_.size(); ++i)
        if (keys_[i] == key) return arr_[i];
    return nullJson();
}

Json& Json::operator[](const std::string& key) {
    if (type_ == Type::Null) type_ = Type::Object;
    if (type_ != Type::Object) throw JsonError("operator[] применим только к объекту");
    for (size_t i = 0; i < keys_.size(); ++i)
        if (keys_[i] == key) return arr_[i];
    keys_.push_back(key);
    arr_.emplace_back();
    return arr_.back();
}

std::string Json::getString(const std::string& key, const std::string& def) const {
    const Json& v = (*this)[key];
    return v.isString() ? v.str_ : def;
}

long long Json::getInt(const std::string& key, long long def) const {
    const Json& v = (*this)[key];
    return v.isNumber() ? static_cast<long long>(v.num_) : def;
}

bool Json::getBool(const std::string& key, bool def) const {
    const Json& v = (*this)[key];
    return v.isBool() ? v.bool_ : def;
}

void Json::dumpTo(std::string& out, int indent, int level) const {
    auto newline = [&](int lvl) {
        if (indent < 0) return;
        out += '\n';
        out.append(static_cast<size_t>(indent * lvl), ' ');
    };
    switch (type_) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += bool_ ? "true" : "false"; break;
        case Type::Number: {
            if (std::isfinite(num_) && std::floor(num_) == num_ && std::fabs(num_) < 1e15) {
                out += std::to_string(static_cast<long long>(num_));
            } else if (std::isfinite(num_)) {
                char buf[32];
                std::snprintf(buf, sizeof buf, "%.17g", num_);
                out += buf;
            } else {
                out += "null";
            }
            break;
        }
        case Type::String: escapeString(out, str_); break;
        case Type::Array: {
            out += '[';
            if (arr_.empty()) { out += ']'; break; }
            // Массивы простых значений печатаем в одну строку — так компактнее
            bool simple = true;
            for (const auto& v : arr_)
                if (v.isArray() || v.isObject()) simple = false;
            for (size_t i = 0; i < arr_.size(); ++i) {
                if (i) out += simple && indent >= 0 ? ", " : ",";
                if (!simple) newline(level + 1);
                arr_[i].dumpTo(out, indent, level + 1);
            }
            if (!simple) newline(level);
            out += ']';
            break;
        }
        case Type::Object: {
            out += '{';
            if (arr_.empty()) { out += '}'; break; }
            for (size_t i = 0; i < arr_.size(); ++i) {
                if (i) out += ',';
                newline(level + 1);
                escapeString(out, keys_[i]);
                out += indent >= 0 ? ": " : ":";
                arr_[i].dumpTo(out, indent, level + 1);
            }
            newline(level);
            out += '}';
            break;
        }
    }
}

std::string Json::dump(int indent) const {
    std::string out;
    dumpTo(out, indent, 0);
    return out;
}

Json Json::parse(const std::string& text) {
    // Пропускаем BOM, если файл сохранён «UTF-8 с BOM»
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF) {
        std::string stripped = text.substr(3);
        return Parser(stripped).parseDocument();
    }
    return Parser(text).parseDocument();
}

}  // namespace tsch
