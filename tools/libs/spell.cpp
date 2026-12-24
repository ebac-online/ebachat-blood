// Hunspell behind four calls: assets/linux/libspell.so, built by tools/libs.sh.
#include "hunspell.hxx"
#include "filemgr.hxx"
#include <stdlib.h>
#include <string.h>
#define API extern "C" __attribute__((visibility("default")))
thread_local SpellText spell_text[2];
// The texts are read here and not kept.
API void *spell_open(const char *aff, size_t an, const char *dic, size_t dn) {
    spell_text[0] = { aff, aff + an }; spell_text[1] = { dic, dic + dn };
    return new Hunspell("affixes", "words");
}
API int spell_ok(void *h, const char *word) { return ((Hunspell *)h)->spell(std::string(word)); }
// At most `most` words, a line each; free() it.
API char *spell_suggest(void *h, const char *word, int most) {
    std::string all;
    for (auto &s : ((Hunspell *)h)->suggest(word)) { if (most-- <= 0) break; all += s; all += '\n'; }
    return strdup(all.c_str());
}
API void spell_add(void *h, const char *word) { ((Hunspell *)h)->add(word); }
