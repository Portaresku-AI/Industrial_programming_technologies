#include "common/json.hpp"
#include "test_framework.hpp"

using namespace tsch;

TEST("JSON: разбор и сериализация сохраняют данные") {
    Json j = Json::parse(R"({"a": 1, "b": [true, false, null], "c": "текст \"в кавычках\"", "d": -2.5})");
    CHECK_EQ(j["a"].asInt(), 1);
    CHECK(j["b"].items()[0].asBool());
    CHECK(j["b"].items()[2].isNull());
    CHECK_EQ(j["c"].asString(), std::string("текст \"в кавычках\""));
    CHECK_EQ(j["d"].asNumber(), -2.5);
    Json again = Json::parse(j.dump());
    CHECK_EQ(again.dump(), j.dump());
    CHECK_EQ(again.keys().front(), std::string("a"));  // порядок ключей сохраняется
}

TEST("JSON: escape-последовательности и \\u") {
    Json j = Json::parse(R"(["\n\t\\", "Ж", "😀"])");
    CHECK_EQ(j.items()[0].asString(), std::string("\n\t\\"));
    CHECK_EQ(j.items()[1].asString(), std::string("Ж"));
    CHECK_EQ(j.items()[2].asString().size(), static_cast<size_t>(4));  // эмодзи — 4 байта UTF-8
}

TEST("JSON: ошибки синтаксиса отклоняются с указанием позиции") {
    CHECK_THROWS(Json::parse("{\"a\": }"), JsonError);
    CHECK_THROWS(Json::parse("[1, 2"), JsonError);
    CHECK_THROWS(Json::parse("{\"a\":1} лишнее"), JsonError);
    CHECK_THROWS(Json::parse("{\"a\":1, \"a\":2}"), JsonError);
    try {
        Json::parse("{\n  \"a\": tru\n}");
        CHECK(false);
    } catch (const JsonError& e) {
        CHECK(std::string(e.what()).find("строка 2") != std::string::npos);
    }
}

TEST("JSON: строгая типизация") {
    Json j = Json::parse(R"({"n": 1.5, "s": "x"})");
    CHECK_THROWS(j["n"].asInt(), JsonError);
    CHECK_THROWS(j["s"].asInt(), JsonError);
    CHECK_THROWS(Json::parse("[1, \"a\"]").asStringList(), JsonError);
}
