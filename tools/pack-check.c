// The packed files come out as they went in: `pack-check <assets>` beside itself packed (tools/pack-check.sh).
#include <stdio.h>
#include "../app/native/pack.c"
int main(int n, char **a) {
    char line[1024], path[2048]; int bad = 0, all = 0;
    if (n < 2 || !pack_there()) { puts("no pack"); return 1; }
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0; all++;
        int64_t k = pack_get(line, strlen(line), NULL, 0); uint8_t *p = malloc(k > 0 ? (size_t)k : 1), *q = malloc(k > 0 ? (size_t)k + 1 : 1);
        snprintf(path, sizeof path, "%s/%s", a[1], line); FILE *f = fopen(path, "rb");
        if (k < 0 || !f || (int64_t)fread(q, 1, (size_t)k + 1, f) != k || pack_get(line, strlen(line), p, (size_t)k) != k || memcmp(p, q, (size_t)k)) { printf("differs: %s\n", line); bad++; }
        if (f) fclose(f);
        free(p); free(q);
    }
    if (pack_get("nothing", 7, NULL, 0) != -1) bad++;
    printf("%d files, %d bad\n", all, bad);
    return bad || !all;
}
