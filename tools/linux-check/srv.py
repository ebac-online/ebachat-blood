# The server net.c talks to: files of /t (or $EB_T), redirects, errors, a websocket.
import http.server,socketserver,hashlib,base64,os,struct,time
T=os.environ.get('EB_T','/t')+'/'
def f(n):
    return open(T+n,'rb').read()
class H(http.server.BaseHTTPRequestHandler):
    protocol_version='HTTP/1.1'
    def log_message(s,*a): pass
    def out(s,c,b,h={}):
        s.send_response(c)
        for k,v in h.items(): s.send_header(k,v)
        s.send_header('Content-Length',str(len(b))); s.end_headers()
        if s.command!='HEAD': s.wfile.write(b)
    def do_GET(s):
        p=s.path
        if p=='/hello': return s.out(200,b'hi '+s.headers.get('X-T','-').encode('latin-1'),{'X-Answer':'42'})
        if p=='/redir': return s.out(302,b'',{'Location':'/hello'})
        if p=='/away': return s.out(302,b'',{'Location':'http://localhost:%d/tok'%s.server.server_port})
        if p=='/tok': return s.out(200,('auth=%s'%s.headers.get('Authorization')).encode())
        if p=='/cookie': return s.out(200,b'<meta charset=utf-8><body style="font:40px sans-serif">'+s.headers.get('Cookie','none').encode()+b'<p id=j></p>',{'Content-Type':'text/html'})
        if p=='/loop': return s.out(302,b'',{'Location':'/loop'})
        if p=='/slow': time.sleep(5); return s.out(200,b'late')
        if p=='/404': return s.out(404,b'{"message":"no"}')
        if p=='/ws':
            k=s.headers['Sec-WebSocket-Key']+'258EAFA5-E914-47DA-95CA-C5AB0DC85B11'
            s.send_response(101); s.send_header('Upgrade','websocket'); s.send_header('Connection','Upgrade')
            s.send_header('Sec-WebSocket-Accept',base64.b64encode(hashlib.sha1(k.encode()).digest()).decode()); s.end_headers(); s.wfile.flush()
            def send(op,b,fin=1):
                h=bytes([fin<<7|op]); n=len(b)
                h+=bytes([n]) if n<126 else (b'\x7e'+struct.pack('>H',n) if n<65536 else b'\x7f'+struct.pack('>Q',n))
                s.wfile.write(h+b); s.wfile.flush()
            send(9,b'pp'); send(1,b'big:',0); send(0,b'x'*200000)
            while 1:
                a=s.rfile.read(2)
                if len(a)<2: return
                op=a[0]&15; n=a[1]&127; assert a[1]&128
                if n==126: n=struct.unpack('>H',s.rfile.read(2))[0]
                elif n==127: n=struct.unpack('>Q',s.rfile.read(8))[0]
                m=s.rfile.read(4); b=bytes(c^m[i&3] for i,c in enumerate(s.rfile.read(n)))
                if op==10: send(1,b'pong:'+b)
                if op==1: send(1,b'echo:'+b)
                if op==1 and b=='пока'.encode(): send(8,b'\x03\xe8'); s.close_connection=True; return
                if op==8: s.close_connection=True; return
        far=p.startswith('/far/') # a server at the other end of the world: 250 ms there and back, 3 MB a second
        if far: p=p[4:]; time.sleep(0.25)
        try: b=f(p[1:])
        except OSError: return s.out(404,b'')
        r=s.headers.get('Range')
        if r:
            x,y=r[6:].split('-'); x=int(x); y=min(int(y),len(b)-1)
            if far: time.sleep((y+1-x)/3e6)
            return s.out(206,b[x:y+1],{'Content-Range':'bytes %d-%d/%d'%(x,y,len(b))})
        s.out(200,b)
    def do_POST(s):
        b=s.rfile.read(int(s.headers['Content-Length'])); s.out(201,('%d %s %s'%(len(b),hashlib.md5(b).hexdigest(),s.headers.get('Content-Type'))).encode())
    do_PUT=do_DELETE=do_POST
class Srv(socketserver.ThreadingMixIn,http.server.HTTPServer): daemon_threads=True
Srv(('127.0.0.1',8099),H).serve_forever()
