// In place of Hunspell's own: its dictionaries come out of the program, not out of files.
#ifndef FILEMGR_HXX_
#define FILEMGR_HXX_
#include <string>
#include <string.h>
struct SpellText { const char *p, *end; };
extern thread_local SpellText spell_text[2]; // the affixes, the words (spell.cpp)
// std::getline without the C++ library's streams, which weigh more than Hunspell.
inline bool spell_part(SpellText &t, std::string &to, char cut) {
    if (t.p >= t.end) return false;
    const char *e = (const char *)memchr(t.p, cut, (size_t)(t.end - t.p));
    if (!e) e = t.end;
    to.assign(t.p, e); t.p = e + (e < t.end);
    return true;
}
class FileMgr {
    SpellText t; int line = 0;
public:
    FileMgr(const char *name, const char * = nullptr) : t(spell_text[*name == 'w']) {}
    FileMgr(const FileMgr &) = delete;
    bool getline(std::string &to) { return spell_part(t, to, '\n') && ++line; }
    int getlinenum() { return line; }
};
#endif
