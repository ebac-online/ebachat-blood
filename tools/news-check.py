"""python tools/news-check.py [EXE]: is the badge right and do the notifications go away, whatever happens to the network? Windows.
Runs the client on a desktop nobody sees, against a small server of Mattermost's manners that posts, reads "on another device", drops
the connection, falls silent, comes late or answers 503. A client under EB_HIDDEN says on its stderr what badge and notifications
it would show. About three minutes; names of checks after EXE run only those."""
import base64, ctypes as C, ctypes.wintypes as W, hashlib, http.server, json, msvcrt, os, shutil, socket, socketserver, struct, sys, tempfile, threading, time
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); HOME = tempfile.mkdtemp(prefix="ebachat-news-"); PORT = 8096
A, B = "teamaaaaaaaaaaaaaaaaaaaaaa", "teambbbbbbbbbbbbbbbbbbbbbb"
ME, BOB = "meeeeeeeeeeeeeeeeeeeeeeeee", "bobbbbbbbbbbbbbbbbbbbbbbbb"
i = lambda s: (s + "x" * 26)[:26]
now = lambda: int(time.time() * 1000)
lock = threading.RLock()
chans, mine, posts, threads = {}, {}, {}, {}
for ch, team, kind in (("townaa", A, "O"), ("devaa", A, "O"), ("townbb", B, "O"), ("devbb", B, "O"), ("direct", "", "D")):
    c = i(ch); t = now() - 3600000
    name = "town-square" if ch[:4] == "town" else f"{ME}__{BOB}" if kind == "D" else ch
    chans[c] = dict(id=c, team_id=team, type=kind, name=name, display_name="" if kind == "D" else ch, create_at=1, delete_at=0, update_at=1, total_msg_count=1, total_msg_count_root=1, last_post_at=t, last_root_post_at=t, creator_id="", header="", purpose="")
    mine[c] = dict(channel_id=c, user_id=ME, roles="channel_user", msg_count=1, msg_count_root=1, mention_count=0, mention_count_root=0, urgent_mention_count=0, last_viewed_at=t, last_update_at=t, notify_props=dict(desktop="default", mark_unread="all", push="default", email="default", ignore_channel_mentions="default"))
    posts[c] = [dict(id=i("p" + ch), create_at=t, update_at=t, edit_at=0, delete_at=0, user_id=BOB, channel_id=c, root_id="", message="hello " + ch, type="", props={}, file_ids=[], reply_count=0, last_reply_at=0, participants=None)]
user = lambda u, n: dict(id=u, create_at=1, update_at=1, delete_at=0, username=n, email=n + "@example.com", nickname="", first_name="", last_name="", position="", roles="system_user", props={}, locale="en", notify_props=dict(desktop="mention", desktop_sound="false", desktop_threads="all", comments="never", channel="true", first_name="false", mention_keys="", push="mention"), timezone=dict(automaticTimezone="Pacific/Chatham", manualTimezone="", useAutomaticTimezone="true"))
users = {ME: user(ME, "alice"), BOB: user(BOB, "bob")}
team = lambda t, n: dict(id=t, create_at=1, update_at=1, delete_at=0, display_name=n, name=n.lower(), type="O", description="", email="", company_name="", allowed_domains="", invite_id="", allow_open_invite=True)
teams = [team(A, "Alpha"), team(B, "Beta")]
mode = ["down"]; ill = set(); asked = []; open_, wss, dead = set(), [], []


def tell(event, data, **cast):
    with lock:
        for w in list(wss):
            w[1] += 1
            try: w[0](1, json.dumps(dict(event=event, data=data, broadcast=dict(dict(omit_users=None, user_id="", channel_id="", team_id=""), **cast), seq=w[1])).encode())
            except OSError: wss.remove(w)


def post(ch, mention=False, quiet=False, kind=""):
    with lock:
        c = i(ch); t = now(); d = chans[c]; m = mine[c]; mention = mention or d["type"] == "D"
        p = dict(id=i("p%d" % t), create_at=t, update_at=t, edit_at=0, delete_at=0, user_id=BOB, channel_id=c, root_id="", message="@alice ping" if mention else "news", type=kind, props={}, file_ids=[], reply_count=0, last_reply_at=0, participants=None)
        posts[c].append(p); d["last_post_at"] = d["last_root_post_at"] = t
        if not kind: d["total_msg_count"] += 1; d["total_msg_count_root"] += 1
        if mention: m["mention_count"] += 1; m["mention_count_root"] += 1
        tell("posted", dict(channel_display_name=d["display_name"], channel_name=d["name"], channel_type=d["type"], mentions=json.dumps([ME] if mention else []), post=json.dumps(p), sender_name="@bob", team_id=d["team_id"], set_online=True), channel_id=c)
        time.sleep(0.01)


def view(ch, say=True):
    with lock:
        c = i(ch) if ch not in chans else ch; m = mine[c]; d = chans[c]
        m.update(msg_count=d["total_msg_count"], msg_count_root=d["total_msg_count_root"], mention_count=0, mention_count_root=0, last_viewed_at=max(m["last_viewed_at"], d["last_post_at"]))
        if say: tell("multiple_channels_viewed", dict(channel_times={c: m["last_viewed_at"]}), user_id=ME)


def thread(name, ch):
    c = i(ch); r = posts[c][0]
    threads[r["id"]] = dict(id=r["id"], reply_count=0, last_reply_at=r["create_at"], last_viewed_at=r["create_at"], participants=[users[BOB]], post=r, unread_replies=0, unread_mentions=0, is_urgent=False, delete_at=0)
    return r["id"]


def reply(th, mention=True):
    with lock:
        t = threads[th]; c = t["post"]["channel_id"]; was = (t["unread_replies"], t["unread_mentions"]); n = now()
        p = dict(t["post"], id=i("r%d" % n), create_at=n, update_at=n, root_id=th, message="@alice in a thread"); posts[c].append(p)
        t["reply_count"] += 1; t["last_reply_at"] = n; t["unread_replies"] += 1; t["unread_mentions"] += mention; d = chans[c]
        tell("posted", dict(channel_display_name=d["display_name"], channel_name=d["name"], channel_type=d["type"], mentions=json.dumps([ME]), followers=json.dumps([ME]), post=json.dumps(p), sender_name="@bob", team_id=d["team_id"], set_online=True), channel_id=c)
        tell("thread_updated", dict(thread=json.dumps(t), previous_unread_replies=was[0], previous_unread_mentions=was[1]), team_id=d["team_id"], user_id=ME)
        time.sleep(0.01)


def read_thread(th, team):
    with lock:
        t = threads[th]; was = (t["unread_replies"], t["unread_mentions"]); t.update(unread_replies=0, unread_mentions=0, last_viewed_at=now())
        tell("thread_read_changed", dict(thread_id=th, timestamp=now(), unread_mentions=0, unread_replies=0, previous_unread_mentions=was[1], previous_unread_replies=was[0], channel_id=t["post"]["channel_id"]), team_id=team, user_id=ME)


in_team = lambda t: [c for c, d in chans.items() if d["team_id"] in (t, "")]
team_of = lambda t: chans[t["post"]["channel_id"]]["team_id"]


def answer(method, path, body):
    p = path.split("?")[0].split("/api/v4")[-1]; s = p.strip("/").split("/"); j = json.loads(body) if body[:1] in (b"{", b"[") else {}
    if p == "/users/me": return users[ME]
    if p == "/users/me/patch": users[ME].update(j); return users[ME] # the computer's own time zone, told at the start
    if p == "/users/me/teams": return teams
    if p == "/users/me/teams/unread":
        out = []
        for t in teams:
            own = [c for c, d in chans.items() if d["team_id"] == t["id"]]; th = [x for x in threads.values() if team_of(x) == t["id"]]
            out.append(dict(team_id=t["id"], msg_count=0, mention_count=0, msg_count_root=sum(chans[c]["total_msg_count_root"] - mine[c]["msg_count_root"] for c in own), mention_count_root=sum(mine[c]["mention_count_root"] for c in own), thread_count=sum(x["unread_replies"] > 0 for x in th), thread_mention_count=sum(x["unread_mentions"] for x in th), thread_urgent_mention_count=0))
        return out
    if p.startswith("/config/client"): return dict(Version="11.0.0", CollapsedThreads="always_on", EnableChannelViewedMessages="true", TeammateNameDisplay="username", SiteName="Test", SendPushNotifications="false", DiagnosticId="x")
    if s[:3] == ["users", "me", "teams"] and len(s) > 4:
        t = s[3]; what = "/".join(s[4:])
        if what == "channels": return [chans[c] for c in in_team(t)]
        if what == "channels/members": return [mine[c] for c in in_team(t)]
        if what == "channels/categories":
            cat = lambda k, n, o, ids: dict(id=f"{k}_{ME}_{t}", user_id=ME, team_id=t, sort_order=o, sorting="", type=k, display_name=n, muted=False, collapsed=False, channel_ids=ids)
            return dict(categories=[cat("favorites", "Favorites", 0, []), cat("channels", "Channels", 10, [c for c in in_team(t) if chans[c]["team_id"]]), cat("direct_messages", "Direct Messages", 20, [i("direct")])], order=[])
        if what == "threads":
            l = sorted((x for x in threads.values() if team_of(x) in (t, "")), key=lambda x: -x["last_reply_at"])
            return dict(total=len(l), total_unread_threads=sum(x["unread_replies"] > 0 for x in l), total_unread_mentions=sum(x["unread_mentions"] for x in l), total_unread_urgent_mentions=0, threads=[] if "before=" in path else l)
        if s[4] == "threads" and s[6] == "read": read_thread(s[5], t); return threads[s[5]]
    if p == "/channels/members/me/view": view(j["channel_id"]); return dict(status="OK", last_viewed_at_times={})
    if s[0] == "channels" and len(s) == 3 and s[2] == "posts": l = [x for x in posts[s[1]] if not x["root_id"]]; return dict(order=[x["id"] for x in reversed(l)], posts={x["id"]: x for x in l}, next_post_id="", prev_post_id="")
    if s[0] == "channels" and len(s) == 2: return chans[s[1]]
    if s[0] == "posts" and s[-1] == "thread": l = [x for y in posts.values() for x in y if s[1] in (x["id"], x["root_id"])]; return dict(order=[x["id"] for x in l], posts={x["id"]: x for x in l})
    if p == "/users/ids": return [users[u] for u in j if u in users]
    if p == "/users/status/ids": return [dict(user_id=u, status="online", manual=False, last_activity_at=0) for u in j]
    if p.endswith("/image") or "/static/" in p: return None
    return {} if "client" in p or method != "GET" or p.endswith("/stats") else []


class One(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def setup(self): super().setup(); open_.add(self.connection)
    def finish(self):
        open_.discard(self.connection)
        try: super().finish()
        except OSError: pass
    def any(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        while mode[0] == "mute": time.sleep(0.1)
        if mode[0] == "down": self.close_connection = True; return
        if self.path.endswith("/websocket"): self.close_connection = True; return self.socket()
        asked.append((time.time(), self.command, self.path.split("/api/v4")[-1], body[:200].decode(errors="replace")))
        sick = any(x in self.path for x in ill)
        with lock: a = None if sick else answer(self.command, self.path, body)
        b = json.dumps(a if a is not None else dict(id="x", message="no", status_code=503 if sick else 404)).encode()
        self.send_response(503 if sick else 200 if a is not None else 404); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    do_GET = do_POST = do_PUT = do_DELETE = any
    def socket(self):
        key = self.headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"; self.send_response(101)
        for k, v in (("Upgrade", "websocket"), ("Connection", "Upgrade"), ("Sec-WebSocket-Accept", base64.b64encode(hashlib.sha1(key.encode()).digest()).decode())): self.send_header(k, v)
        self.end_headers()
        me = []
        def send(op, b):
            if mode[0] == "mute" or me in dead: return
            with lock: self.wfile.write(bytes([128 | op]) + (bytes([len(b)]) if len(b) < 126 else b"\x7e" + struct.pack(">H", len(b))) + b); self.wfile.flush()
        me.extend((send, 0))
        with lock: send(1, json.dumps(dict(event="hello", data=dict(connection_id="c", server_version="11"), broadcast={}, seq=0)).encode()); wss.append(me)
        asked.append((time.time(), "WS", "hello", ""))
        try:
            while True:
                a = self.rfile.read(2)
                if len(a) < 2 or a[0] & 15 == 8: return
                n = a[1] & 127; n = struct.unpack(">H", self.rfile.read(2))[0] if n == 126 else n
                m = self.rfile.read(4); b = bytes(c ^ m[k & 3] for k, c in enumerate(self.rfile.read(n)))
                if a[0] & 15 == 9: send(10, b)
                if a[0] & 15 == 1: send(1, json.dumps(dict(status="OK", seq_reply=json.loads(b).get("seq", 0))).encode())
        except OSError: pass
        finally:
            with lock:
                if me in wss: wss.remove(me)


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    def handle_error(self, *a): pass
    def process_request(self, sock, at):
        if mode[0] == "down": sock.close(); return
        super().process_request(sock, at)


def net(m):
    was = mode[0]; mode[0] = m
    if m == "down" or was == "mute":
        for s in list(open_):
            try: s.shutdown(socket.SHUT_RDWR)
            except OSError: pass
        with lock: wss.clear()
    print(f"  -- network {m}", flush=True)


# ---- The client on a desktop of its own
u, k = C.WinDLL("user32", use_last_error=True), C.WinDLL("kernel32", use_last_error=True)
u.CreateDesktopW.restype = W.HANDLE; u.CreateDesktopW.argtypes = [W.LPCWSTR, C.c_void_p, C.c_void_p, W.DWORD, W.DWORD, C.c_void_p]; u.SetThreadDesktop.argtypes = [W.HANDLE]
u.PostMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
CB = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM); u.EnumDesktopWindows.argtypes = [W.HANDLE, CB, W.LPARAM]
class SI(C.Structure): _fields_ = [("cb", W.DWORD), ("r", W.LPWSTR), ("desk", W.LPWSTR), ("title", W.LPWSTR)] + [(n, W.DWORD) for n in "x y xs ys xc yc fa fl".split()] + [("show", W.WORD), ("c2", W.WORD), ("r2", C.c_void_p), ("i", W.HANDLE), ("o", W.HANDLE), ("e", W.HANDLE)]
class PI(C.Structure): _fields_ = [("p", W.HANDLE), ("t", W.HANDLE), ("pid", W.DWORD), ("tid", W.DWORD)]
class COPY(C.Structure): _fields_ = [("what", C.c_size_t), ("n", W.DWORD), ("p", C.c_char_p)]
u.SendMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
k.CreateProcessW.argtypes = [W.LPCWSTR, W.LPWSTR, C.c_void_p, C.c_void_p, W.BOOL, W.DWORD, C.c_void_p, W.LPCWSTR, C.c_void_p, C.c_void_p]; k.TerminateProcess.argtypes = [W.HANDLE, W.UINT]; k.WaitForSingleObject.argtypes = [W.HANDLE, W.DWORD]
u.SetProcessDpiAwarenessContext(C.c_void_p(-4)); desk = u.CreateDesktopW("eb-hidden", None, None, 0, 0x10000000, None); assert desk and u.SetThreadDesktop(desk), C.get_last_error()
SAID = os.path.join(HOME, "said.txt")


class Client:
    def __init__(self, exe, *args):
        self.f = open(SAID, "wb"); h = msvcrt.get_osfhandle(self.f.fileno()); os.set_handle_inheritable(h, True)
        si = SI(); si.cb = C.sizeof(SI); si.desk = "winsta0\\eb-hidden"; si.fl = 0x100; si.o = si.e = h; self.pi = PI()
        assert k.CreateProcessW(exe, C.create_unicode_buffer(" ".join((f'"{exe}"', *args))), None, None, True, 0, None, os.path.dirname(exe), C.byref(si), C.byref(self.pi)), C.get_last_error()
        self.f.close()
        self.win = None
    def window(self, seen=True):
        found = []
        def one(h, _):
            p = W.DWORD(); u.GetWindowThreadProcessId(W.HWND(h), C.byref(p)); r = W.RECT(); u.GetWindowRect(W.HWND(h), C.byref(r))
            if p.value == self.pi.pid and (u.IsWindowVisible(W.HWND(h)) or not seen) and r.right - r.left > 300: found.append(h)
            return True
        u.EnumDesktopWindows(desk, CB(one), 0); return found[0] if found else None
    def click(self, x, y): # in points
        h = self.window(); d = u.GetDpiForWindow(W.HWND(h)) / 96; p = int(y * d) << 16 | int(x * d)
        for m, w in ((0x200, 0), (0x201, 1), (0x202, 0)): u.PostMessageW(h, m, w, p); time.sleep(0.1)
    def tell(self, h, text): b = text.encode(); d = COPY(0x45424143, len(b), b); u.SendMessageW(h, 0x4A, 0, C.addressof(d)) # EB_TELL, as a pop-out does
    def woke(self): u.PostMessageW(self.window(), 0x218, 0x12, 0)
    def close(self): u.PostMessageW(self.window(), 0x10, 0, 0); r = k.WaitForSingleObject(self.pi.p, 8000); (r != 0) and k.TerminateProcess(self.pi.p, 0); return r == 0
    def kill(self): k.TerminateProcess(self.pi.p, 0); k.WaitForSingleObject(self.pi.p, 5000)


def said(): return open(SAID, encoding="utf-8", errors="replace").read().splitlines()
def badge(): l = [x[7:] for x in said() if x.startswith("badge:")]; return l[-1] if l else ""
bad = []
def until(f, most):
    t = time.time()
    while time.time() - t < most:
        if f(): return time.time() - t
        time.sleep(0.1)
def ok(what, f, most=15):
    t = until(f, most); print(("ok   " if t is not None else "FAIL ") + what + (f" ({t:.1f} s)" if t is not None else f"  badge '{badge()}', said {said()[-4:]}"), flush=True); t is None and bad.append(what)

# ---- The checks
SESSION = os.path.join(HOME, "session.json")
def fresh(maximized=False):
    shutil.rmtree(os.path.join(HOME, "local"), ignore_errors=True)
    json.dump(dict(server=f"http://127.0.0.1:{PORT}", token="made-up", team_id=A, channel_id=i("townaa"), team_channels={A: i("townaa")}, user_id=ME, locale="en", no_status_prompt=True, window=dict(x=60, y=60, w=1280, h=820, maximized=maximized)), open(SESSION, "w"))
exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "dist", "ebachat-blood.exe")); only = sys.argv[2:]
views = lambda ch, t: [x for x in asked if x[0] > t and "members/me/view" in x[2] and i(ch) in x[3]]
hello = lambda t: any(x[1] == "WS" and x[0] > t for x in asked)
unread = lambda ch: mine[i(ch)]["mention_count_root"]
cleared = lambda what, n=0: any(x == "clear: " + what for x in said()[n:])
told = lambda what, n=0: any(x == "toast: " + what for x in said()[n:])
DEV, TOWN = (118, 172), (123, 204) # rows of the sidebar
def clean():
    for c in chans: view(c, False)
    for t in threads.values(): t.update(unread_replies=0, unread_mentions=0)
def start(up=True, *args, maximized=False):
    global c
    fresh(maximized); clean(); net("up" if up else "down"); c = Client(exe, *args)
    if up: until(lambda: hello(0), 20); time.sleep(1.5)

def live():
    start()
    post("devaa"); ok("a message somewhere: a dot", lambda: badge() == "•")
    post("devaa", True); ok("a mention: 1, and a notification", lambda: badge() == "1" and told(i("devaa")))
    post("devbb", True); ok("one more in another team: 2, and a notification", lambda: badge() == "2" and told(i("devbb")))
    view("devaa"); ok("read elsewhere: 1, the notification gone", lambda: badge() == "1" and cleared(i("devaa")))
    view("devbb"); ok("the other team's read elsewhere: none, the notification gone", lambda: badge() == "" and cleared(i("devbb")))
    post("devaa", kind="system_join_channel"); time.sleep(1.5); ok("who joined is no message", lambda: badge() == "")
    post("direct"); ok("a direct message: 1, and a notification", lambda: badge() == "1" and told(i("direct")))
    view("direct"); ok("read elsewhere: none", lambda: badge() == "" and cleared(i("direct")))
    a, b, d = thread("a", "devaa"), thread("b", "devbb"), thread("d", "direct")
    for t in (a, b, d): reply(t)
    ok("three replies in threads: 3", lambda: badge() == "3" and all(told(t) for t in (a, b, d)))
    read_thread(d, B); ok("the direct one read from the other team: 2", lambda: badge() == "2" and cleared(d))
    read_thread(b, B); ok("the other team's: 1", lambda: badge() == "1" and cleared(b))
    read_thread(a, A); ok("ours: none", lambda: badge() == "" and cleared(a))
    c.kill()

def lost():
    start(); post("devaa", True); post("devbb", True); ok("two mentions", lambda: badge() == "2")
    net("down"); time.sleep(1); view("devaa"); view("devbb"); time.sleep(3); net("up")
    ok("read elsewhere without a connection: none, notifications gone", lambda: badge() == "" and cleared(i("devaa")) and cleared(i("devbb")), 40)
    net("down"); time.sleep(1); n = len(said()); post("devaa", True); post("devaa"); post("townaa"); post("devbb", True); post("direct"); th, ta = thread("b2", "devbb"), thread("a2", "devaa"); reply(th); reply(ta); time.sleep(3); net("up")
    ok("mentions, a direct message and replies that came meanwhile: 5", lambda: badge() == "5", 40)
    ok("each with a notification", lambda: all(told(x, n) for x in (i("devaa"), i("devbb"), i("direct"), th, ta))); time.sleep(2)
    ok("and only they, once", lambda: sum(x.startswith("toast: ") for x in said()[n:]) == 5, 1)
    n = len(said()); net("down"); time.sleep(1); net("up"); time.sleep(12); ok("connected once more: nothing told twice", lambda: hello(time.time() - 12) and not any(x.startswith("toast: ") for x in said()[n:]) and badge() == "5", 1)
    c.kill()

def here():
    start(); post("devaa", True); ok("a mention", lambda: badge() == "1")
    net("down"); time.sleep(0.5); t = time.time(); c.click(*DEV); ok("read here without a connection: none", lambda: badge() == "", 4)
    time.sleep(6); ok("the server does not know", lambda: unread("devaa") == 1, 1); net("up")
    ok("it is told once there is one", lambda: views("devaa", t) and unread("devaa") == 0, 40); time.sleep(2); ok("still none", lambda: badge() == "", 1)
    c.click(*TOWN); time.sleep(1); post("devaa", True); ok("another mention", lambda: badge() == "1")
    net("down"); time.sleep(0.5); c.click(*DEV); time.sleep(0.5); c.click(*TOWN); ok("read here again", lambda: badge() == "", 4); time.sleep(5)
    post("devaa", True); net("up"); ok("more has come there meanwhile: the server's 2", lambda: badge() == "2", 40)
    c.kill()

def late():
    start(False); post("devaa", True); post("devbb", True); time.sleep(14); net("up")
    ok("started before the network: 2 once it is there", lambda: badge() == "2", 60); ok("and connected", lambda: hello(time.time() - 60), 5); n = len(said())
    view("devbb"); ok("events come", lambda: badge() == "1", 6); time.sleep(1); c.kill()

def ill_():
    start(); net("down"); time.sleep(1); post("devaa", True); post("devbb", True); ill.update(("/channels/members", "teams/unread")); net("up")
    until(lambda: hello(time.time() - 3), 40); time.sleep(5); ill.clear(); ok("counts that came to nothing are asked for again: 2", lambda: badge() == "2", 40); c.kill()

def sleep():
    start(); dead.extend(wss); post("devaa", True); time.sleep(6); ok("a connection dead without a word: nothing", lambda: badge() == "", 1); print("  -- the computer wakes"); c.woke()
    ok("awake: noticed and connected again, 1", lambda: badge() == "1", 25); c.kill()

def again():
    start(); post("devbb", True); th = thread("b3", "devbb"); reply(th); post("devaa", True); ok("three notifications", lambda: told(th) and told(i("devbb")) and told(i("devaa")) and badge() == "3"); time.sleep(1)
    print("   ended by itself:", c.close()); view("devbb"); view("devaa"); read_thread(th, B)
    c2 = Client(exe); globals().update(c=c2)
    ok("read while it was not running: gone at the next start", lambda: all(cleared(x) for x in (th, i("devbb"), i("devaa"))), 15); time.sleep(1); ok("no badge", lambda: badge() == "", 3); c2.kill()

def new():
    start(); ch = i("fresh"); t = now(); chans[ch] = dict(chans[i("direct")], id=ch, name=f"{ME}__{i('carol')}", last_post_at=t); users[i("carol")] = user(i("carol"), "carol"); mine[ch] = dict(mine[i("direct")], channel_id=ch, msg_count_root=chans[ch]["total_msg_count_root"]); posts[ch] = []
    post("fresh"); ok("somebody's first direct message: 1, and a notification", lambda: badge() == "1" and told(ch)); c.kill(); del chans[ch], mine[ch]

def tray():
    t = time.time(); os.environ["EB_HIDDEN"] = "tray"; start(True, "--autostart"); os.environ["EB_HIDDEN"] = "1"; post("townaa"); ok("started into the tray: the open channel is not read, a dot", lambda: badge() == "•"); post("townaa", True); ok("a mention there: 1, and a notification", lambda: badge() == "1" and told(i("townaa")))
    time.sleep(2); ok("the server has not been told it is read", lambda: not views("townaa", t), 1); c.kill()
    # Making the window as large as it was must not show it: the engine draws nothing in one it was told to hide, and it stood there empty.
    os.environ["EB_HIDDEN"] = "tray"; start(True, "--autostart", maximized=True); os.environ["EB_HIDDEN"] = "1"; time.sleep(1)
    ok("maximized the last time: no window either", lambda: c.window() is None, 1); time.sleep(1)
    ok("that is remembered", lambda: json.load(open(SESSION))["window"]["maximized"], 1)
    h = c.window(False); c.tell(h, "channel:" + i("devaa")); ok("asked for, it comes maximized", lambda: c.window() == h and u.IsZoomed(W.HWND(h)), 5); c.kill()

os.environ.update(EB_HIDDEN="1", EBACHAT_UPDATE="off", EBACHAT_SESSION=SESSION, LOCALAPPDATA=os.path.join(HOME, "local"))
threading.Thread(target=Server(("127.0.0.1", PORT), One).serve_forever, daemon=True).start()
for f in (live, lost, here, late, ill_, sleep, again, new, tray):
    if not only or f.__name__.strip("_") in only:
        print("==", f.__name__.strip("_"), flush=True)
        try: f()
        except Exception as e: bad.append(f.__name__); print("BROKE", repr(e)); c.kill()
        asked.clear()
C.WinDLL("advapi32").CredDeleteW("EBAChat/" + SESSION, 1, 0); shutil.rmtree(HOME, ignore_errors=True)
print("all well" if not bad else f"{len(bad)} went wrong"); sys.exit(bool(bad))
