package app.ebac.ebachat.blood;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.ConnectException;
import java.net.HttpURLConnection;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.Proxy;
import java.net.ProxySelector;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.net.URI;
import java.net.URL;
import java.net.UnknownHostException;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Map;
import javax.net.ssl.HttpsURLConnection;
import javax.net.ssl.SSLException;
import javax.net.ssl.SSLParameters;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.SSLSocketFactory;
import android.os.ParcelFileDescriptor;

/** The connections behind ../../curl.c. Every number below zero is one of curl's errors. */
final class Net {
    private Net() {}
    static native void begun(long at, Object connection);
    static native int out(long at, byte[] to);
    static native boolean head(long at, byte[] line);
    static native boolean body(long at, byte[] from, int n);
    static native void moved(long at, String url);
    static native boolean may(long at, byte[] address);

    private static final int NO_HOST = -6, NO_CONNECTION = -7, GIVEN_UP = -42, TIMEOUT = -28, TLS = -35, CERTIFICATE = -60, BROKEN = -56, BAD_URL = -1;

    private static int why(Throwable e) {
        if (e instanceof UnknownHostException) return NO_HOST;
        if (e instanceof SocketTimeoutException) return TIMEOUT;
        if (e instanceof ConnectException || e instanceof java.net.NoRouteToHostException) return NO_CONNECTION;
        if (e instanceof SSLException) {
            for (Throwable t = e; t != null; t = t.getCause()) if (t instanceof java.security.cert.CertificateException || t instanceof java.security.cert.CertPathValidatorException) return CERTIFICATE;
            return e instanceof javax.net.ssl.SSLPeerUnverifiedException ? CERTIFICATE : TLS;
        }
        return BROKEN;
    }
    private static boolean direct(URL u) {
        try {
            for (Proxy p : ProxySelector.getDefault().select(u.toURI())) if (p.type() != Proxy.Type.DIRECT) return false;
        } catch (Exception e) { /* no word of a proxy */ }
        return true;
    }

    /** One request of a link from outside: its connection goes only where the app lets it, whatever the name says by then. */
    private static final class Guard extends SSLSocketFactory {
        final SSLSocketFactory to = HttpsURLConnection.getDefaultSSLSocketFactory(); final long at;
        Guard(long at) { this.at = at; }
        @Override public Socket createSocket(Socket s, String host, int port, boolean close) throws IOException {
            if (!may(at, s.getInetAddress().getAddress())) throw new ConnectException("an address inside");
            return to.createSocket(s, host, port, close);
        }
        @Override public String[] getDefaultCipherSuites() { return to.getDefaultCipherSuites(); }
        @Override public String[] getSupportedCipherSuites() { return to.getSupportedCipherSuites(); }
        // The connections of HttpURLConnection never come this way, and nothing else may.
        @Override public Socket createSocket(String host, int port) throws IOException { throw new ConnectException(); }
        @Override public Socket createSocket(String host, int port, InetAddress local, int localPort) throws IOException { throw new ConnectException(); }
        @Override public Socket createSocket(InetAddress host, int port) throws IOException { throw new ConnectException(); }
        @Override public Socket createSocket(InetAddress host, int port, InetAddress local, int localPort) throws IOException { throw new ConnectException(); }
    }

    /** Runs a request; answers its status. size -1: it has no body. */
    static int run(long at, byte[] url, String method, byte[] headers, long size, boolean packed, boolean outside, int connectMs, int silentMs) {
        HttpURLConnection c = null; boolean whole = false;
        try {
            URL u = new URL(new String(url, StandardCharsets.UTF_8)), to = u;
            if (!u.getProtocol().equals("http") && !u.getProtocol().equals("https")) return BAD_URL;
            if (outside && !direct(u)) outside = false; // the proxy goes there, not this phone
            if (outside && u.getProtocol().equals("http")) {
                InetAddress good = null;
                for (InetAddress a : InetAddress.getAllByName(u.getHost())) if (may(at, a.getAddress())) { good = a; break; }
                if (good == null) return NO_CONNECTION;
                String host = good.getHostAddress();
                to = new URL("http", good instanceof java.net.Inet6Address ? "[" + host + "]" : host, u.getPort(), u.getFile());
            }
            c = (HttpURLConnection) to.openConnection();
            begun(at, c);
            if (outside && c instanceof HttpsURLConnection) ((HttpsURLConnection) c).setSSLSocketFactory(new Guard(at));
            c.setInstanceFollowRedirects(false);
            c.setUseCaches(false);
            c.setConnectTimeout(connectMs);
            c.setReadTimeout(silentMs);
            c.setRequestMethod(method);
            if (to != u) c.setRequestProperty("Host", u.getAuthority());
            if (!packed) c.setRequestProperty("Accept-Encoding", "identity");
            for (String l : new String(headers, StandardCharsets.UTF_8).split("\n")) {
                int k = l.indexOf(':');
                String v = l.substring(k + 1).trim(); // curl's "Name:" is a header not to be sent
                if (k > 0 && !v.isEmpty()) c.setRequestProperty(l.substring(0, k).trim(), v);
            }
            byte[] b = new byte[65536];
            if (size >= 0) {
                c.setDoOutput(true);
                c.setFixedLengthStreamingMode(size);
                try (OutputStream o = c.getOutputStream()) {
                    for (long left = size; left > 0; ) {
                        int n = out(at, b);
                        if (n <= 0) return GIVEN_UP;
                        n = (int) Math.min(n, left);
                        o.write(b, 0, n);
                        left -= n;
                    }
                }
            }
            int status = c.getResponseCode();
            if (status < 0) return -8;
            StringBuilder first = new StringBuilder("HTTP/1.1 ").append(status).append(' ').append(c.getResponseMessage() == null ? "" : c.getResponseMessage()).append("\r\n");
            if (!head(at, first.toString().getBytes(StandardCharsets.UTF_8))) return GIVEN_UP;
            for (Map.Entry<String, List<String>> e : c.getHeaderFields().entrySet()) {
                if (e.getKey() == null || e.getKey().startsWith("X-Android-")) continue;
                for (String v : e.getValue()) if (!head(at, (e.getKey() + ": " + v + "\r\n").getBytes(StandardCharsets.UTF_8))) return GIVEN_UP;
            }
            if (!head(at, new byte[] {'\r', '\n'})) return GIVEN_UP;
            String next = c.getHeaderField("Location");
            if (status >= 300 && status < 400 && next != null) {
                String all = new URL(u, next).toString();
                try { all = new URI(all).toASCIIString(); } catch (Exception e) { /* as it is */ }
                moved(at, all);
            }
            InputStream in = status >= 400 ? c.getErrorStream() : c.getInputStream();
            if (in != null) {
                try (InputStream i = in) {
                    for (int n; (n = i.read(b)) >= 0; ) if (n > 0 && !body(at, b, n)) return GIVEN_UP;
                }
            }
            whole = true;
            return status;
        } catch (java.net.MalformedURLException e) {
            return BAD_URL;
        } catch (Exception e) {
            return why(e);
        } finally {
            if (c != null && !whole) stop(c); // read to its end it is kept for the next request
        }
    }
    /** From another thread: whatever the request waits for ends at once. */
    static void stop(Object connection) {
        try { ((HttpURLConnection) connection).disconnect(); } catch (RuntimeException e) { /* it has just ended */ }
    }

    /** A connection for the websocket, its bytes going through `fd` in both directions from here on; 0 when it is there. */
    static int connect(byte[] url, int fd, int ms) {
        final ParcelFileDescriptor end = ParcelFileDescriptor.adoptFd(fd);
        Socket s = new Socket();
        try {
            URL u = new URL(new String(url, StandardCharsets.UTF_8));
            boolean tls = u.getProtocol().equals("https");
            int port = u.getPort() < 0 ? u.getDefaultPort() : u.getPort();
            IOException last = null;
            for (InetAddress a : InetAddress.getAllByName(u.getHost())) {
                try { s.connect(new InetSocketAddress(a, port), ms); last = null; break; } catch (IOException e) { last = e; s.close(); s = new Socket(); }
            }
            if (last != null) throw last;
            s.setTcpNoDelay(true);
            s.setKeepAlive(true);
            if (tls) {
                s.setSoTimeout(ms);
                SSLSocket t = (SSLSocket) HttpsURLConnection.getDefaultSSLSocketFactory().createSocket(s, u.getHost(), port, true);
                s = t;
                SSLParameters p = t.getSSLParameters();
                p.setEndpointIdentificationAlgorithm("HTTPS");
                t.setSSLParameters(p);
                t.startHandshake();
                s.setSoTimeout(0);
            }
            final Socket on = s;
            final InputStream from = on.getInputStream(), here = new ParcelFileDescriptor.AutoCloseInputStream(end.dup());
            final OutputStream to = on.getOutputStream(), back = new ParcelFileDescriptor.AutoCloseOutputStream(end);
            pump(from, back, on, end);
            pump(here, to, on, end);
            return 0;
        } catch (Exception e) {
            try { s.close(); } catch (IOException x) { /* it is over anyway */ }
            try { end.close(); } catch (IOException x) { /* the same */ }
            return why(e);
        }
    }
    private static void pump(final InputStream in, final OutputStream out, final Socket s, final ParcelFileDescriptor end) {
        Thread t = new Thread(() -> {
            byte[] b = new byte[16384];
            try { for (int n; (n = in.read(b)) >= 0; ) { out.write(b, 0, n); out.flush(); } } catch (IOException e) { /* one side is gone, the other goes with it */ }
            try { android.system.Os.shutdown(end.getFileDescriptor(), android.system.OsConstants.SHUT_RDWR); } catch (Exception e) { /* gone */ }
            try { s.close(); } catch (IOException e) { /* gone */ }
            try { out.close(); } catch (IOException e) { /* gone */ }
            try { in.close(); } catch (IOException e) { /* gone */ }
        }, "websocket");
        t.setDaemon(true);
        t.start();
    }
}
