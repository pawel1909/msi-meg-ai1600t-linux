/* The minimal JSON reader used by psuctl. */
#include "json_reader.h"
#include "test_harness.h"

#include <math.h>
#include <string.h>

static json_value_t *parse(const char *text)
{
    return json_parse(text, strlen(text), NULL, 0u);
}

static void expect_invalid(const char *text)
{
    char error[128];
    json_value_t *value = json_parse(text, strlen(text), error, sizeof(error));

    if (value != NULL) {
        (void)fprintf(stderr, "accepted invalid JSON: %s\n", text);
        exit(EXIT_FAILURE);
    }
    TEST_CHECK(error[0] != '\0');
}

int main(void)
{
    static const char sample[] =
        "{\"status\":\"ok\",\"reasons\":[],\"connected\":true,"
        "\"last_sample\":{\"timestamp_utc\":1705322095,\"age_seconds\":1},"
        "\"last_error\":null,\"value\":-1.25e2,\"text\":\"a\\\"b\\\\c\\n\\u0105\\ud83d\\ude00\","
        "\"nested\":[1,[2,[3]],{\"x\":false}]}";
    json_value_t *root = parse(sample);
    const json_value_t *nested;
    char deep[400];
    size_t index;

    TEST_CHECK(root != NULL);
    TEST_CHECK(strcmp(json_string(json_get(root, "status"), ""), "ok") == 0);
    TEST_CHECK(json_get(root, "reasons")->type == JSON_ARRAY);
    TEST_CHECK(json_get(root, "reasons")->count == 0u);
    TEST_CHECK(json_is_true(json_get(root, "connected")));
    TEST_CHECK(json_number_or(json_path(root, "last_sample.timestamp_utc"), 0) == 1705322095.0);
    TEST_CHECK(json_get(root, "last_error")->type == JSON_NULL);
    TEST_CHECK(json_number_or(json_get(root, "value"), 0) == -125.0);
    TEST_CHECK(strcmp(json_get(root, "value")->text, "-1.25e2") == 0);
    /* a"b\c, newline, U+0105 (C4 85), U+1F600 (F0 9F 98 80). */
    TEST_CHECK(strcmp(json_string(json_get(root, "text"), ""),
                      "a\"b\\c\n\xc4\x85\xf0\x9f\x98\x80") == 0);
    nested = json_get(root, "nested");
    TEST_CHECK(nested->count == 3u);
    TEST_CHECK(nested->items[1]->items[1]->items[0]->number == 3.0);
    TEST_CHECK(!json_is_true(json_get(nested->items[2], "x")));
    TEST_CHECK(json_path(root, "missing.value") == NULL);
    TEST_CHECK(json_number_or(NULL, 7.0) == 7.0);
    TEST_CHECK(strcmp(json_string(NULL, "x"), "x") == 0);
    json_free(root);

    root = parse("  [ ]\n");
    TEST_CHECK(root != NULL && root->type == JSON_ARRAY && root->count == 0u);
    json_free(root);
    root = parse("0");
    TEST_CHECK(root != NULL && root->number == 0.0);
    json_free(root);

    expect_invalid("");
    expect_invalid("{");
    expect_invalid("{\"a\":}");
    expect_invalid("{\"a\":1,}");
    expect_invalid("[1 2]");
    expect_invalid("01");
    expect_invalid("1.");
    expect_invalid("nan");
    expect_invalid("\"abc");
    expect_invalid("\"a\x01\"");
    expect_invalid("\"\\x\"");
    expect_invalid("{} x");
    expect_invalid("tru");

    /* The nesting limit (64) protects the stack. */
    for (index = 0u; index < 200u; ++index) {
        deep[index] = '[';
        deep[399u - index] = ']';
    }
    root = json_parse(deep, sizeof(deep), NULL, 0u);
    TEST_CHECK(root == NULL);

    (void)puts("test_json_reader: OK");
    return 0;
}
