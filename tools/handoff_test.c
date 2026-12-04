// Console check of the pure helpers of the PC <-> phone tools (aimon_handoff.h): link detection, cutting at a character,
// the relay message's size. Build and run: `mingw32-make handoff-test` (or gcc -I. -o tools/handoff_test.exe tools/handoff_test.c).
#include <stdio.h>
#include <string.h>
#include "../aimon_handoff.h"

static int fails, checks;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

int main(void)
{
    char out[512], msg[1024];
    size_t len, i;
    const char *s;

    // links: one http(s) address, nothing else
    CHECK(ho_is_url("https://example.com"));
    CHECK(ho_is_url("http://example.com/a?b=c#d"));
    CHECK(ho_is_url("  HTTPS://Example.com/Path  \r\n"));
    CHECK(ho_is_url("https://sub.example.co.kr:8080/한글"));
    CHECK(ho_is_url("http://192.168.0.1/"));
    CHECK(!ho_is_url("example.com"));
    CHECK(!ho_is_url("ftp://example.com/x"));
    CHECK(!ho_is_url("javascript:alert(1)"));
    CHECK(!ho_is_url("file:///C:/Windows/System32/calc.exe"));
    CHECK(!ho_is_url("https://"));
    CHECK(!ho_is_url("https:///x"));
    CHECK(!ho_is_url("https://?x"));
    CHECK(!ho_is_url("https://example.com and more"));
    CHECK(!ho_is_url("see https://example.com"));
    CHECK(!ho_is_url("https://example.com\nhttps://example.org"));
    CHECK(!ho_is_url("https://exa\"mple.com"));
    CHECK(!ho_is_url("https://exa<mple.com"));
    CHECK(!ho_is_url(""));
    CHECK(!ho_is_url("http:/example.com"));
    CHECK(!ho_is_url("httpx://example.com"));
    {
        static char big[HO_URL_MAX + 64];
        memset(big, 'a', sizeof(big));
        memcpy(big, "https://", 8);
        big[HO_URL_MAX + 1] = 0;
        CHECK(!ho_is_url(big));
        big[HO_URL_MAX] = 0;
        CHECK(ho_is_url(big));
    }
    CHECK(ho_url_span("  https://a.b/c \n", &s) == 13 && strncmp(s, "https://a.b/c", 13) == 0);

    // cutting at a character, never in the middle of one
    CHECK(ho_utf8_cut("abc", 10) == 3);
    CHECK(ho_utf8_cut("abc", 2) == 2);
    CHECK(ho_utf8_cut("가나다", 4) == 3);   // 3 bytes a letter: 4 bytes holds one
    CHECK(ho_utf8_cut("가나다", 6) == 6);
    CHECK(ho_utf8_cut("가나다", 2) == 0);
    CHECK(ho_utf8_len("가a나") == 3);
    CHECK(ho_fit("가나다라마", 3, 100, out, sizeof(out)) == 1 && strcmp(out, "가나다") == 0);
    CHECK(ho_fit("가나다라마", 100, 7, out, sizeof(out)) == 1 && strcmp(out, "가나") == 0);
    CHECK(ho_fit("abc", 10, 100, out, sizeof(out)) == 0 && strcmp(out, "abc") == 0);
    CHECK(ho_fit("😀😀😀", 2, 100, out, sizeof(out)) == 1 && strcmp(out, "😀😀") == 0);   // 4 bytes a code point
    CHECK(ho_fit("가나다", 3, 100, out, 5) == 1 && strcmp(out, "가") == 0);                   // the buffer too small for two

    // JSON: escapes, size, the literal that fits or not
    CHECK(ho_json_len("a\"b\\c\n") == 9);
    len = 0;
    CHECK(ho_json_put(msg, sizeof(msg), &len, "a\"b\\c\n\x01") && strcmp(msg, "\"a\\\"b\\\\c\\n\\u0001\"") == 0 && len == strlen(msg));
    len = 0;
    CHECK(!ho_json_put(msg, 5, &len, "abcdef"));
    len = 0;
    CHECK(ho_json_put(msg, 10, &len, "abcdef") && strcmp(msg, "\"abcdef\"") == 0);   // quotes + 6 + the end = 9 of 10

    // the relay message of a 400-byte clipboard text: {"t":"clip","x":"...","to":...,"by":...,"k":...} must stay under 508 bytes
    {
        char text[HO_CLIP_MAX + 1];
        const char *to = "android:0123456789ab", *by = "pc:0123456789ab", *k = "0123456789abcdef0123";
        size_t n;
        for (i = 0; i + 3 <= HO_CLIP_MAX - 1; i += 3) memcpy(text + i, "가", 3);   // 399 bytes: 133 letters
        text[i] = 0;
        n = strlen(text);
        CHECK(n == 399 && n <= HO_CLIP_MAX);
        len = 0;
        strcpy(msg, "{\"t\":\"clip\",\"x\":");
        len = strlen(msg);
        CHECK(ho_json_put(msg, sizeof(msg), &len, text));
        len += (size_t)sprintf(msg + len, ",\"to\":\"%s\",\"by\":\"%s\",\"k\":\"%s\"}", to, by, k);
        CHECK(len <= HO_MSG_MAX);
        // the same text full of quotes grows past the limit: the sender must notice (and send a parcel instead)
        for (i = 0; i < 300; ++i) text[i] = '"';
        text[300] = 0;
        len = strlen("{\"t\":\"clip\",\"x\":") + ho_json_len(text) + 2 + 90;
        CHECK(len > HO_MSG_MAX);
    }

    // a notification: app 24, title 60, text 160 characters, cut to the bytes that are left
    {
        char app[64], title[256], body[512];
        ho_fit("카카오톡 아주 긴 이름의 앱이라서 잘려야 해요 정말로", HO_APP_MAX, 90, app, sizeof(app));
        CHECK(ho_utf8_len(app) <= HO_APP_MAX);
        ho_fit("가나다라마바사아자차카타파하가나다라마바사아자차카타파하가나다라마바사아자차카타파하가나다라마바사아자차카타파하가나다라마바사아자차카타파하", HO_TITLE_MAX, 200, title, sizeof(title));
        CHECK(ho_utf8_len(title) == HO_TITLE_MAX);
        ho_fit("가나다라마바사아자차카타파하가나다라마바사아자차카타파하가나다라마바사아자차카타파하가나다라마바사아자차카타파하가나다라마바사아자차카타파하가나다라마바사아자차카타파하가나다라마바사아자차카타파하", HO_TEXT_MAX, 100, body, sizeof(body));
        CHECK(strlen(body) <= 100 && (strlen(body) % 3) == 0);
    }

    printf("handoff test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
