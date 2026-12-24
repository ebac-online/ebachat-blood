// What the web views decide by: plain C, tried by tools/mac/check/rules.c on any system.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// The part a Range header asks for: its first byte and its last (UINT64_MAX: to the end). False for what isn't served: a
// suffix, several ranges, nonsense.
static inline bool range_number(const char **s, uint64_t *v) {
    if (**s < '0' || **s > '9') return false;
    for (*v = 0; **s >= '0' && **s <= '9'; (*s)++) { if (*v > (UINT64_MAX - 9) / 10) return false; *v = *v * 10 + (uint64_t)(**s - '0'); }
    return true;
}
static inline bool asked_range(const char *h, uint64_t *from, uint64_t *to) {
    *from = 0; *to = UINT64_MAX;
    if (!h) return true;
    while (*h == ' ') h++;
    if (strncmp(h, "bytes=", 6)) return false;
    h += 6;
    if (!range_number(&h, from) || *h++ != '-' || (*h && *h != ' ' && !range_number(&h, to))) return false;
    while (*h == ' ') h++;
    return !*h && *to >= *from;
}
// Past its first navigation (ours) an HTML page may only move within itself.
static inline bool stays(const char *to, const char *page) { size_t a = strcspn(to, "#"), b = strcspn(page, "#"); return a == b && !strncmp(to, page, a); }
// Is this address the server's, or under its folder? Both as the browser writes them: lower case, no usual port.
static inline bool on_server(const char *to, const char *base) {
    size_t n = strlen(base);
    return !strcmp(to, "about:blank") || (n && !strncmp(to, base, n) && (!to[n] || strchr("/?#", to[n])));
}
// The server's type when it is a plain video or audio one.
static inline bool plain_media(const char *mime) {
    if ((strncmp(mime, "video/", 6) && strncmp(mime, "audio/", 6)) || strlen(mime) > 100) return false;
    for (; *mime; mime++) if (*mime <= ' ' || *mime >= 127) return false;
    return true;
}
