// The tray, notifications, dialogs, single copy, pop-outs and crash file against desktop.c; run.sh reads what it prints.
#include "eb.h"
#include <sys/wait.h>
#define S(x) (const uint8_t *)(x), strlen(x)
void eb_init(void); int32_t eb_next(int64_t *, size_t); uint64_t eb_data(uint64_t, uint8_t *, size_t); int64_t eb_idle_ms(void);
int32_t eb_shell_identity(int32_t); void eb_shell_start(const uint8_t *, size_t); void eb_shell_stop(void); int32_t eb_is_teller(void), eb_shortcut(int32_t), eb_autostart(int32_t), eb_tray_up(void), eb_animations(void);
void eb_badge(const uint8_t *, size_t, const uint8_t *, size_t, int32_t, int32_t); void eb_toast(const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t, const uint8_t *, size_t); void eb_toast_clear(const uint8_t *, size_t);
void eb_tray_menu(const uint8_t *, size_t); int64_t eb_spawn(const uint8_t *, size_t); int32_t eb_close_after(int64_t), eb_tell(int64_t, const uint8_t *, size_t); void eb_pick_files(int64_t, uint64_t, int32_t); void eb_save_as(int64_t, uint64_t, const uint8_t *, size_t, const uint8_t *, size_t);
int32_t eb_open(const uint8_t *, size_t, int32_t); void eb_crash_file(const uint8_t *, size_t); int32_t eb_cred_put(const uint8_t *, size_t, const uint8_t *, size_t); void eb_sound(const uint8_t *, size_t);
static void show(int ms) { int64_t v[8]; for (int64_t end = mono_ms() + ms; mono_ms() < end; usleep(2000)) while (eb_next(v, 8)) { char d[5000] = ""; uint64_t k = eb_data(0, (uint8_t *)d, sizeof d - 1); d[k] = 0; for (char *p = d; *p; p++) if (*p == '\n') *p = '|'; printf("  app %d: kind %d id %d a %d b %d c %d  %s\n", (int)getpid(), (int)v[0], (int)v[1], (int)v[2], (int)v[3], (int)v[4], d); fflush(stdout); } }
int main(int n, char **a) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    eb_init(); eb_crash_file(S("/tmp/cache"));
    if (n > 1 && !strcmp(a[1], "crash")) { *(volatile int *)0x40 = 1; }
    if (n > 1 && !strcmp(a[1], "trap")) { fprintf(stderr, "blood trap: test\n"); _exit(7); }
    int pop = n > 1 && !strcmp(a[1], "--popout"), me = eb_shell_identity(pop);
    printf("%s %d: identity %d\n", pop ? "popout" : "copy", (int)getpid(), me);
    if (!me) return 0;
    eb_shell_start(S("/tmp/cache/icon.png"));
    if (pop) { printf("popout: close_after %d teller %d tells main %d\n", eb_close_after(atoi(a[2])), eb_is_teller(), eb_tell(atoi(a[2]), S("post привет"))); show(6000); printf("popout: teller now %d\n", eb_is_teller()); eb_shell_stop(); return 0; }
    show(700); printf("tray %d dark %d anim %d teller %d idle %d\n", eb_tray_up(), eb_dark_system(), eb_animations(), eb_is_teller(), (int)eb_idle_ms());
    eb_tray_menu(S("Открыть\nНастройки\nВыход")); eb_badge(S("3"), S("Вас упомянули"), 2, 1); 
    eb_toast(S("post1"), S("ch1"), S("Аня <b>"), S("a < b & c")); eb_toast(S("post2"), S("ch2"), S("Боря"), S("click me")); eb_toast(S("post1"), S("ch1"), S("Аня"), S("edited")); show(500); eb_toast_clear(S("ch1"));
    eb_pick_files(70, 0, 1); eb_save_as(71, 0, S("/tmp"), S("отчёт.txt")); show(500);
    printf("open %d reveal %d\n", eb_open(S("https://example.com/"), 0), eb_open(S("/tmp/a b.txt"), 1));
    printf("autostart %d -> %d -> %d\n", eb_autostart(-1), eb_autostart(1), eb_autostart(-1)); fflush(stdout); system("cat ~/.config/autostart/*.desktop; ls -la ~/.local/share/applications; ls -la $XDG_RUNTIME_DIR"); printf("off %d\n", eb_autostart(0));
    printf("cred %d\n", eb_cred_put(S("x"), S("y"))); eb_sound(S("sounds/bing.mp3"));
    char arg[64]; snprintf(arg, 64, "--popout %d", (int)getpid()); int64_t p = eb_spawn(S(arg)); show(700); printf("tell popout %d, nobody %d\n", eb_tell(p, S("hello popout")), eb_tell(999999, S(""))); eb_spawn(S("second")); show(1500);
    eb_shell_stop(); return 0;
}
