// The copies of the program and what one leaves behind: one main window a session, the windows of their own process, the words
// they say to each other (datagram sockets in run_dir), the file after a crash.
#include "unix.h"
#include <dirent.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>

static uint64_t fnv(const void *p, size_t n) { uint64_t h = 0xcbf29ce484222325ull; for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 0x100000001b3ull; return h; }

static char g_key[64] = "ebachat-blood";  // its files in the runtime folder; a copy on a session file of its own has its own
static bool g_main_copy = true;           // of the user, not one on a session file of its own (EBACHAT_SESSION)
static bool g_speaks = true;              // has a tray icon, notifications and sounds; a hidden test run (EB_HIDDEN) asks for them with EBACHAT_SHELL=1
bool g_popout;
static int g_inbox[2] = { -1, -1 };       // sockets: of this process, and of the session's main window

static void run_path(char *out, size_t cap, const char *what) { snprintf(out, cap, "%s/%s%s", run_dir(), g_key, what); }
static bool address(struct sockaddr_un *a, const char *what) { *a = (struct sockaddr_un){ .sun_family = AF_UNIX }; char p[4096]; run_path(p, sizeof p, what); return strlen(p) < sizeof a->sun_path && strcpy(a->sun_path, p); }
static int own_socket(void) {
    int f = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (f >= 0) fcntl(f, F_SETFD, FD_CLOEXEC);
#ifdef __APPLE__
    int room = 32768; // the Mac's own is 2 KB a message
    if (f >= 0) { setsockopt(f, SOL_SOCKET, SO_SNDBUF, &room, sizeof room); setsockopt(f, SOL_SOCKET, SO_RCVBUF, &room, sizeof room); }
#endif
    return f;
}
static int listen_at(const char *what) {
    struct sockaddr_un a; int f = own_socket();
    if (f < 0 || !address(&a, what)) { if (f >= 0) close(f); return -1; }
    unlink(a.sun_path);
    if (bind(f, (struct sockaddr *)&a, sizeof a) || fcntl(f, F_SETFL, O_NONBLOCK)) { close(f); return -1; }
    return f;
}
// No text: only asks whether anyone is there.
static bool say(const char *what, const void *p, size_t n) {
    struct sockaddr_un a; int f = own_socket(); struct timeval t = { 2, 0 };
    if (f < 0) return false;
    setsockopt(f, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
    bool ok = address(&a, what) && !connect(f, (struct sockaddr *)&a, sizeof a) && (!n || send(f, p, n, 0) == (ssize_t)n);
    close(f);
    return ok;
}
// Held for as long as the process lives, whatever ends it.
static bool hold(const char *what, int *f) {
    char p[4096]; run_path(p, sizeof p, what);
    if (*f < 0) *f = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    return *f < 0 || !flock(*f, LOCK_EX | LOCK_NB);
}
static void own_name(char out[32]) { snprintf(out, 32, "-%d.sock", (int)getpid()); }

// Before the first window. 0: another copy runs, it has been called to the front and this one is to end.
int32_t eb_shell_identity(int32_t popout) {
    char own[32];
    const char *session = getenv("EBACHAT_SESSION");
    if (!session || !session[0]) session = getenv("EBAC_MESSENGER_SESSION");
    const char *hidden = getenv("EB_HIDDEN"), *shell = getenv("EBACHAT_SHELL");
    g_speaks = !hidden || !hidden[0] || (shell && shell[0]);
    g_popout = popout != 0;
    g_main_copy = !session || !session[0];
    if (!g_main_copy) snprintf(g_key, sizeof g_key, "ebachat-blood-%016llx", (unsigned long long)fnv(session, strlen(session)));
    own_name(own);
    g_inbox[0] = listen_at(own);
    char *show = copy_words();
    if (!show || popout || !g_speaks) { free(show); return 1; }
    // A copy that is just ending still holds the lock for a moment; one that is starting does not listen yet.
    static int only = -1;
    bool first = false;
    for (int i = 0; i < 30 && !(first = hold(".lock", &only)); i++) {
        if (say(".sock", show, strlen(show))) { free(show); if (g_inbox[0] >= 0) { char p[4096]; run_path(p, sizeof p, own); unlink(p); } return 0; }
        usleep(100000);
    }
    free(show);
    if (first) g_inbox[1] = listen_at(".sock");
    return 1;
}
int32_t eb_is_main_copy(void) { return g_main_copy; }
int32_t eb_speaks(void) { return g_speaks; }
// One window of the session tells the news: the main one, and once it is gone the first pop-out that asks.
int32_t eb_is_teller(void) { static int f = -1; static bool mine; if (!mine) mine = hold(".news", &f); return mine; }

void copies_watch(void (*watch)(int fd)) { for (int i = 0; i < 2; i++) if (g_inbox[i] >= 0) watch(g_inbox[i]); }
bool inbox_read(int fd, char *b, size_t cap) { ssize_t n = recv(fd, b, cap - 1, 0); b[n > 0 ? n : 0] = 0; return n > 0; }
void copies_stop(void) {
    char p[4096], own[32]; own_name(own);
    if (g_inbox[0] >= 0) { run_path(p, sizeof p, own); unlink(p); }
    if (g_inbox[1] >= 0) { run_path(p, sizeof p, ".sock"); unlink(p); }
}
// Says something to the app's window in that process; 0 when there is none any more.
int32_t eb_tell(int64_t pid, const uint8_t *s, size_t n) {
    char to[32]; snprintf(to, sizeof to, "-%d.sock", (int)pid);
    return pid > 0 && n <= 4096 && say(to, s, n);
}

// ---------------------------------------------------------------- what a crash leaves behind

static char g_crash[4200]; static struct sigaction g_was[32];
static size_t stamp(char *b, size_t n, time_t at) { struct tm t; localtime_r(&at, &t); return strftime(b, n, "Time: %Y-%m-%d %H:%M:%S\n", &t); }
static void crashed(int sig, siginfo_t *i, void *u) {
    // The memory may be broken: nothing but the stack from here on.
    static atomic_int once; (void)u;
    if (!atomic_exchange(&once, 1)) {
        int f = open(g_crash, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); char b[256]; void *fr[32];
        size_t n = stamp(b, sizeof b, time(NULL)); n += (size_t)snprintf(b + n, sizeof b - n, "signal %d at %p\nbacktrace:\n", sig, i ? i->si_addr : NULL);
        if (f >= 0) { if (write(f, b, n) > 0) backtrace_symbols_fd(fr, backtrace(fr, 32), f); close(f); }
    }
    sigaction(sig, &g_was[sig], NULL); // the fault comes again, to whoever was there before
}
// A trap writes its words to stderr and ends the process: with nobody reading it, they go to a file here,
// and the next start makes `last-panic.txt` of what an ended copy left.
void eb_crash_file(const uint8_t *dir, size_t n) {
    char *d = dup8(dir, n), p[4400];
    if (!d) return;
    snprintf(g_crash, sizeof g_crash, "%.4000s/last-panic.txt", d);
    make_parent(g_crash);
    void *warm[2]; backtrace(warm, 2); // loads what it needs now, not in the middle of a crash
    static const int sig[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    struct sigaction s = { .sa_sigaction = crashed, .sa_flags = SA_SIGINFO | SA_ONSTACK };
    for (size_t i = 0; i < 5; i++) sigaction(sig[i], &s, &g_was[sig[i]]);
    DIR *l = opendir(d);
    for (struct dirent *e; l && (e = readdir(l));) {
        if (strncmp(e->d_name, "stderr-", 7)) continue;
        snprintf(p, sizeof p, "%.4000s/%.255s", d, e->d_name);
        int f = open(p, O_RDONLY | O_CLOEXEC); char b[8300]; struct stat st;
        if (f < 0) continue;
        if (!flock(f, LOCK_EX | LOCK_NB) && !fstat(f, &st)) { // held while its owner lives
            size_t k = stamp(b, 100, st.st_mtime); ssize_t got = read(f, b + k, 8192); b[k + (size_t)(got > 0 ? got : 0)] = 0;
            if (strstr(b, "blood trap")) file_put(g_crash, (uint8_t *)b, strlen(b));
            unlink(p);
        }
        close(f);
    }
    if (l) closedir(l);
    struct stat st, null;
    // A terminal, a pipe or a file is read by somebody; the journal's socket and /dev/null are not.
    if (!fstat(2, &st) && !S_ISSOCK(st.st_mode) && !(S_ISCHR(st.st_mode) && !stat("/dev/null", &null) && st.st_rdev == null.st_rdev)) { free(d); return; }
    snprintf(p, sizeof p, "%.4000s/stderr-%d.txt", d, (int)getpid());
    int f = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (f >= 0) { flock(f, LOCK_EX | LOCK_NB); dprintf(f, "program at %p\n", (void *)&g_was); dup2(f, 2); } // left open: it holds the lock
    free(d);
}
