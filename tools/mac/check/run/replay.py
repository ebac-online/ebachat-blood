"""A server out of what another one once answered: replay.py <folder> <port> [<address to record from>]. The Mac's check runs the
client against it; what it was asked and had no answer to goes to <folder>/missed.txt. Videos come as from a far-away server and
as big as people send them; what was asked of them goes to <folder>/asks.txt."""
import base64, hashlib, http.server, json, os, socketserver, struct, sys, time, urllib.error, urllib.request

folder, port, live = sys.argv[1], int(sys.argv[2]), sys.argv[3] if len(sys.argv) > 3 else ""
index = os.path.join(folder, "index.json")
kept = json.load(open(index, encoding="utf-8")) if os.path.exists(index) else {}


def boxes(b, at, end, path):
    """Where the boxes of an MP4 under this path lie: b"moov/trak"."""
    while at + 8 <= end:
        n = struct.unpack_from(">I", b, at)[0] or end - at
        if b[at + 4 : at + 8] == path[:4]:
            if len(path) == 4:
                yield at + 8, at + n
            else:
                yield from boxes(b, at + 8, at + n, path[5:])
        at += n


def spread(b, size):
    """The same video in a file of that size: its pieces moved apart, so that it takes that many bytes to play it."""
    tables = [(i + 8, struct.unpack_from(">I", b, i + 4)[0]) for i, _ in boxes(b, 0, len(b), b"moov/trak/mdia/minf/stbl/stco")]
    places = sorted((struct.unpack_from(">I", b, at + 4 * i)[0], at + 4 * i) for at, n in tables for i in range(n))
    end = max((e for _, e in boxes(b, 0, len(b), b"mdat")), default=0)
    if not places:
        return b
    out, step = bytearray(b), (size - len(b)) // len(places)
    out += struct.pack(">I4s", step * len(places) + 8, b"mdat")
    for (at, where), (after, _) in zip(places, places[1:] + [(end, 0)]):
        struct.pack_into(">I", out, where, len(out))
        out += b[at:after].ljust(step, b"\0")
    return bytes(out)


films, started = {}, time.time()
CONSOLE = "<!doctype html><title>System Console</title><p>the server sees: %s<p id=j></p><a href='/test/channels/dev'>Back</a><script>j.textContent = 'scripts see: ' + document.cookie</script>"


class One(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def out(self, status, kind, body):
        r = self.headers.get("Range", "")
        far = body[4:8] == b"ftyp"
        if far:
            body = films[self.path] = films.get(self.path) or spread(body, 5 << 20)
            open(os.path.join(folder, "asks.txt"), "a").write(f"{time.time() - started:.2f} {self.path[-40:]} {r}\n")
            time.sleep(0.25)
        self.send_response(206 if r and status == 200 else status)
        self.send_header("Content-Type", kind)
        if r and status == 200:
            a, b = r[6:].split("-")
            a, b, n = int(a), min(int(b or len(body)), len(body) - 1), len(body)
            body = body[a : b + 1]
            self.send_header("Content-Range", f"bytes {a}-{b}/{n}")
        if far:
            time.sleep(len(body) / 3e6)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def socket(self):
        key = self.headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
        self.send_response(101)
        for k, v in (("Upgrade", "websocket"), ("Connection", "Upgrade"), ("Sec-WebSocket-Accept", base64.b64encode(hashlib.sha1(key.encode()).digest()).decode())):
            self.send_header(k, v)
        self.end_headers()

        def send(op, b):
            self.wfile.write(bytes([128 | op]) + (bytes([len(b)]) if len(b) < 126 else b"\x7e" + struct.pack(">H", len(b))) + b)
            self.wfile.flush()

        send(1, json.dumps({"event": "hello", "data": {"connection_id": "replay", "server_version": "10.0.0"}, "broadcast": {}, "seq": 0}).encode())
        while True:
            a = self.rfile.read(2)
            if len(a) < 2 or a[0] & 15 == 8:
                return
            n = a[1] & 127
            n = struct.unpack(">H", self.rfile.read(2))[0] if n == 126 else struct.unpack(">Q", self.rfile.read(8))[0] if n == 127 else n
            m = self.rfile.read(4)
            b = bytes(c ^ m[i & 3] for i, c in enumerate(self.rfile.read(n)))
            if a[0] & 15 == 9:
                send(10, b)
            if a[0] & 15 == 1:
                send(1, json.dumps({"status": "OK", "seq_reply": json.loads(b).get("seq", 0)}).encode())

    def any(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        if self.path.endswith("/websocket"):
            self.close_connection = True
            return self.socket()
        name = self.command + " " + self.path
        if live:
            headers = {k: v for k, v in self.headers.items() if k.lower() not in ("host", "connection", "accept-encoding", "content-length")}
            try:
                r = urllib.request.urlopen(urllib.request.Request(live + self.path, body or None, headers, method=self.command), timeout=20)
            except urllib.error.HTTPError as e:
                r = e
            data, kind = r.read(), r.headers.get("Content-Type", "")
            file = hashlib.sha1(name.encode()).hexdigest()[:16]
            open(os.path.join(folder, file), "wb").write(data)
            kept[name] = [r.status, kind, file]
            json.dump(kept, open(index, "w", encoding="utf-8", newline="\n"), indent=0, sort_keys=True)
            return self.out(r.status, kind, data)
        if name == "PUT /api/v4/users/me/patch":  # a time zone other than the recorded one
            name = "GET /api/v4/users/me"
        if self.path == "/admin_console":
            return self.out(200, "text/html", (CONSOLE % self.headers.get("Cookie", "")).encode())
        hit = kept.get(name) or next((v for k, v in kept.items() if k.split("?")[0] == name.split("?")[0]), None)
        if hit:
            return self.out(hit[0], hit[1], open(os.path.join(folder, hit[2]), "rb").read())
        open(os.path.join(folder, "missed.txt"), "a").write(name + "\n")
        self.out(200 if self.command != "GET" else 404, "application/json", b"{}")

    do_GET = do_POST = do_PUT = do_DELETE = do_PATCH = any


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


Server(("127.0.0.1", port), One).serve_forever()
