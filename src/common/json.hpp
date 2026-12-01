// Минимальная собственная реализация JSON (разбор и сериализация).
// Используется для файлов конфигурации, протокола клиент–демон
// и хранения снимков графа в базе данных.
#pragma once

#include <stdexcept>
#include <string>
#include <vector>

namespace tsch {

class JsonError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool v) : type_(Type::Bool), bool_(v) {}
    Json(int v) : type_(Type::Number), num_(v) {}
    Json(long v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Json(long long v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Json(unsigned int v) : type_(Type::Number), num_(v) {}
    Json(unsigned long v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Json(unsigned long long v) : type_(Type::Number), num_(static_cast<double>(v)) {}
    Json(double v) : type_(Type::Number), num_(v) {}
    Json(const char* v) : type_(Type::String), str_(v) {}
    Json(std::string v) : type_(Type::String), str_(std::move(v)) {}
    Json(const std::vector<std::string>& v);

    static Json array();
    static Json object();

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    bool asBool() const;
    double asNumber() const;
    long long asInt() const;
    const std::string& asString() const;
    std::vector<std::string> asStringList() const;

    // Массив
    const std::vector<Json>& items() const;
    void push(Json v);
    size_t size() const;

    // Объект (порядок ключей сохраняется)
    bool has(const std::string& key) const;
    const Json& operator[](const std::string& key) const;  // отсутствующий ключ -> null
    Json& operator[](const std::string& key);              // создаёт ключ
    const std::vector<std::string>& keys() const { return keys_; }

    // Удобные геттеры со значением по умолчанию
    std::string getString(const std::string& key, const std::string& def = "") const;
    long long getInt(const std::string& key, long long def = 0) const;
    bool getBool(const std::string& key, bool def = false) const;

    std::string dump(int indent = -1) const;
    static Json parse(const std::string& text);

private:
    void dumpTo(std::string& out, int indent, int level) const;

    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0;
    std::string str_;
    std::vector<Json> arr_;           // элементы массива / значения объекта
    std::vector<std::string> keys_;   // ключи объекта (параллельно arr_)
};

}  // namespace tsch
