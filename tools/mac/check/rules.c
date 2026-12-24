// Tries app/native/mac/rules.h: tools/mac/check.sh builds and runs it here.
#include "../../../app/native/mac/rules.h"
#include <stdio.h>
#define OK(x) do { if (!(x)) { printf("rules.c:%d: %s\n", __LINE__, #x); bad = 1; } } while (0)
static bool is(const char *h, uint64_t from, uint64_t to) { uint64_t a, b; return asked_range(h, &a, &b) && a == from && b == to; }
static bool no(const char *h) { uint64_t a, b; return !asked_range(h, &a, &b); }
int main(void) {
    int bad = 0;
    OK(is(NULL, 0, UINT64_MAX)); OK(is("bytes=0-", 0, UINT64_MAX)); OK(is(" bytes=5-9 ", 5, 9)); OK(is("bytes=0-1", 0, 1));
    OK(no("bytes=-500")); OK(no("bytes=0-1,5-6")); OK(no("bytes=9-5")); OK(no("items=0-")); OK(no("")); OK(no("bytes=99999999999999999999999-")); OK(no("bytes=1-x")); OK(no("byte"));
    OK(on_server("https://c.example.com/admin_console/x", "https://c.example.com")); OK(on_server("https://c.example.com/mm?x", "https://c.example.com/mm")); OK(on_server("about:blank", "https://c"));
    OK(!on_server("https://c.example.com.evil.com/", "https://c.example.com")); OK(!on_server("https://c.example.com@evil.com/", "https://c.example.com")); OK(!on_server("https://c.example.com:8443/", "https://c.example.com"));
    OK(!on_server("http://c.example.com/", "https://c.example.com")); OK(!on_server("https://c.example.com/mmx", "https://c.example.com/mm")); OK(!on_server("javascript:1", "https://c")); OK(!on_server("about:blankx", "https://c")); OK(!on_server("https://evil.com/", ""));
    OK(stays("about:blank#a", "about:blank")); OK(stays("about:blank", "about:blank")); OK(!stays("https://x/", "about:blank")); OK(!stays("about:blan", "about:blank"));
    OK(plain_media("video/mp4")); OK(plain_media("audio/mpeg")); OK(!plain_media("text/html")); OK(!plain_media("video/mp4\r\nX: 1")); OK(!plain_media(""));
    return bad;
}
