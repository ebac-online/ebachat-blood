package app.ebac.ebachat.blood;

import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorMatrix;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffXfermode;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.util.Xml;
import java.io.ByteArrayInputStream;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.xmlpull.v1.XmlPullParser;

/**
 * Draws an SVG: Android has nothing that reads one while it runs. Shapes, groups, clips, masks, gradients, `use`, plain text.
 * ponytail: no style sheets, filters, patterns or markers, and pictures inside are left out on purpose (a small file could unpack
 * into gigabytes); the app's own drawings use none of them.
 */
final class Svg {
    private static final class Node { String tag; Map<String, String> a = new HashMap<>(); List<Node> in = new ArrayList<>(); StringBuilder text = new StringBuilder(); }
    /** What is handed down from a group to what is in it. */
    private static final class Look implements Cloneable {
        String fill = "black", stroke = "none", color = "black", cap = "butt", join = "miter", rule = "nonzero", clipRule = "nonzero", anchor = "start", weight = "400", family = "", dash = "none";
        float fillA = 1, strokeA = 1, width = 1, miter = 4, size = 16;
        Look copy() { try { return (Look) clone(); } catch (CloneNotSupportedException e) { throw new AssertionError(e); } }
    }
    private static final int MAX_NODES = 50000, MAX_DEPTH = 64;
    final float width, height;
    private final Node root;
    private final float[] box;
    private final Map<String, Node> ids = new HashMap<>();
    private int drawn;

    private Svg(Node root) {
        this.root = root;
        float[] b = numbers(root.a.get("viewBox"));
        float w = length(root.a.get("width"), 0), h = length(root.a.get("height"), 0);
        boolean own = w > 0 && h > 0, view = b.length == 4 && b[2] > 0 && b[3] > 0;
        width = own ? w : view ? b[2] : 300;
        height = own ? h : view ? b[3] : 150;
        box = view ? b : new float[] {0, 0, width, height};
        name(root);
    }
    private void name(Node n) { String id = n.a.get("id"); if (id != null && !ids.containsKey(id)) ids.put(id, n); for (Node k : n.in) name(k); }

    /** null: not an SVG. */
    static Svg read(byte[] bytes) {
        if (bytes.length > 2 << 20) return null;
        try {
            XmlPullParser p = Xml.newPullParser();
            p.setFeature(XmlPullParser.FEATURE_PROCESS_NAMESPACES, false);
            p.setInput(new ByteArrayInputStream(bytes), null);
            ArrayList<Node> open = new ArrayList<>(); Node root = null; int count = 0;
            for (int t = p.getEventType(); t != XmlPullParser.END_DOCUMENT; t = p.nextToken()) {
                if (t == XmlPullParser.START_TAG) {
                    if (++count > MAX_NODES || open.size() > MAX_DEPTH) return null;
                    Node n = new Node();
                    String tag = p.getName();
                    n.tag = tag.substring(tag.indexOf(':') + 1);
                    for (int i = 0; i < p.getAttributeCount(); i++) { String k = p.getAttributeName(i); n.a.put(k.equals("xlink:href") ? "href" : k, p.getAttributeValue(i).trim()); }
                    String style = n.a.get("style");
                    if (style != null) for (String s : style.split(";")) { int k = s.indexOf(':'); if (k > 0) n.a.put(s.substring(0, k).trim(), s.substring(k + 1).trim()); }
                    if (open.isEmpty()) { if (root == null) root = n; } else open.get(open.size() - 1).in.add(n);
                    open.add(n);
                } else if (t == XmlPullParser.END_TAG) open.remove(open.size() - 1);
                else if ((t == XmlPullParser.TEXT || t == XmlPullParser.ENTITY_REF) && !open.isEmpty() && p.getText() != null) open.get(open.size() - 1).text.append(p.getText());
            }
            return root == null || !root.tag.equals("svg") ? null : new Svg(root);
        } catch (Exception e) {
            return null;
        }
    }
    /** Fitted into w×h, in the middle. */
    void draw(Canvas c, int w, int h) {
        float k = Math.min(w / box[2], h / box[3]);
        c.save();
        c.translate((w - box[2] * k) / 2, (h - box[3] * k) / 2);
        c.scale(k, k);
        c.translate(-box[0], -box[1]);
        c.clipRect(box[0], box[1], box[0] + box[2], box[1] + box[3]);
        Look l = look(new Look(), root);
        for (Node n : root.in) node(c, n, l, 0);
        c.restore();
    }

    // ---------------------------------------------------------------- words into numbers

    private static float[] numbers(String s) {
        if (s == null) return new float[0];
        float[] out = new float[8]; int n = 0;
        Scan p = new Scan(s);
        while (p.number()) { if (n == out.length) out = java.util.Arrays.copyOf(out, n * 2); out[n++] = p.value; }
        return java.util.Arrays.copyOf(out, n);
    }
    private static float length(String s, float none) {
        if (s == null || s.endsWith("%")) return none;
        Scan p = new Scan(s);
        if (!p.number()) return none;
        String u = s.substring(p.at).trim();
        return p.value * (u.equals("pt") ? 4 / 3f : u.equals("pc") ? 16 : u.equals("mm") ? 96 / 25.4f : u.equals("cm") ? 96 / 2.54f : u.equals("in") ? 96 : u.equals("em") ? 16 : 1);
    }
    private float side(Node n, String k, float whole, float none) {
        String s = n.a.get(k);
        if (s == null) return none;
        if (s.endsWith("%")) { Scan p = new Scan(s); return p.number() ? p.value / 100 * whole : none; }
        return length(s, none);
    }
    /** Numbers as SVG writes them: "1.5.5-2" are three. */
    private static final class Scan {
        final String s; int at; float value;
        Scan(String s) { this.s = s; }
        void skip() { while (at < s.length() && (s.charAt(at) <= ' ' || s.charAt(at) == ',')) at++; }
        boolean number() {
            skip();
            int from = at, digits = 0; boolean dot = false;
            if (at < s.length() && (s.charAt(at) == '-' || s.charAt(at) == '+')) at++;
            for (; at < s.length(); at++) { char c = s.charAt(at); if (c >= '0' && c <= '9') digits++; else if (c == '.' && !dot) dot = true; else break; }
            if (digits == 0) { at = from; return false; }
            if (at + 1 < s.length() && (s.charAt(at) == 'e' || s.charAt(at) == 'E')) {
                int e = at + 1;
                if (s.charAt(e) == '-' || s.charAt(e) == '+') e++;
                if (e < s.length() && Character.isDigit(s.charAt(e))) { while (e < s.length() && Character.isDigit(s.charAt(e))) e++; at = e; }
            }
            try { value = Float.parseFloat(s.substring(from, at)); } catch (NumberFormatException e) { return false; }
            return true;
        }
        /** The flags of an arc may stand without anything between them. */
        boolean flag() { skip(); if (at < s.length() && (s.charAt(at) == '0' || s.charAt(at) == '1')) { value = s.charAt(at++) - '0'; return true; } return false; }
    }
    private static int color(String s, String current) {
        s = s.trim().toLowerCase(java.util.Locale.ROOT);
        if (s.equals("currentcolor")) return current.equalsIgnoreCase("currentcolor") ? Color.BLACK : color(current, "black");
        if (s.equals("transparent")) return 0;
        try {
            if (s.startsWith("#")) {
                String h = s.substring(1);
                if (h.length() == 3 || h.length() == 4) { StringBuilder b = new StringBuilder(); for (char c : h.toCharArray()) b.append(c).append(c); h = b.toString(); }
                long v = Long.parseLong(h, 16);
                return h.length() == 8 ? (int) (v >> 8 | (v & 255) << 24) : 0xFF000000 | (int) v;
            }
            if (s.startsWith("rgb")) {
                float[] v = numbers(s.substring(s.indexOf('(') + 1).replace('%', ' ').replace('/', ' '));
                float k = s.contains("%") ? 2.55f : 1;
                return Color.argb(v.length > 3 ? Math.round(v[3] * 255) : 255, Math.round(v[0] * k), Math.round(v[1] * k), Math.round(v[2] * k));
            }
            return Color.parseColor(s.equals("orange") ? "#ffa500" : s.equals("gold") ? "#ffd700" : s.equals("pink") ? "#ffc0cb" : s.equals("brown") ? "#a52a2a" : s.equals("whitesmoke") ? "#f5f5f5" : s);
        } catch (RuntimeException e) { return Color.BLACK; }
    }
    private static float part(String s, float none) {
        if (s == null) return none;
        Scan p = new Scan(s);
        return p.number() ? Math.max(0, Math.min(1, s.endsWith("%") ? p.value / 100 : p.value)) : none;
    }
    private static Look look(Look up, Node n) {
        Look l = up.copy(); Map<String, String> a = n.a; String v;
        if ((v = a.get("color")) != null && !v.equals("inherit")) l.color = v;
        if ((v = a.get("fill")) != null && !v.equals("inherit")) l.fill = v;
        if ((v = a.get("stroke")) != null && !v.equals("inherit")) l.stroke = v;
        if ((v = a.get("stroke-linecap")) != null) l.cap = v;
        if ((v = a.get("stroke-linejoin")) != null) l.join = v;
        if ((v = a.get("stroke-dasharray")) != null) l.dash = v;
        if ((v = a.get("fill-rule")) != null) l.rule = v;
        if ((v = a.get("clip-rule")) != null) l.clipRule = v;
        if ((v = a.get("text-anchor")) != null) l.anchor = v;
        if ((v = a.get("font-weight")) != null) l.weight = v;
        if ((v = a.get("font-family")) != null) l.family = v;
        l.fillA = part(a.get("fill-opacity"), l.fillA);
        l.strokeA = part(a.get("stroke-opacity"), l.strokeA);
        l.width = length(a.get("stroke-width"), l.width);
        l.miter = length(a.get("stroke-miterlimit"), l.miter);
        l.size = length(a.get("font-size"), l.size);
        return l;
    }
    private static Matrix matrix(String s) {
        Matrix m = new Matrix();
        if (s == null) return m;
        for (String part : s.split("\\)")) {
            int k = part.indexOf('(');
            if (k < 0) continue;
            float[] v = numbers(part.substring(k + 1)); Matrix t = new Matrix(); String what = part.substring(0, k).replace(',', ' ').trim();
            if (v.length == 0) continue;
            switch (what) {
                case "matrix": if (v.length == 6) t.setValues(new float[] {v[0], v[2], v[4], v[1], v[3], v[5], 0, 0, 1}); break;
                case "translate": t.setTranslate(v[0], v.length > 1 ? v[1] : 0); break;
                case "scale": t.setScale(v[0], v.length > 1 ? v[1] : v[0]); break;
                case "rotate": if (v.length > 2) t.setRotate(v[0], v[1], v[2]); else t.setRotate(v[0]); break;
                case "skewX": t.setSkew((float) Math.tan(Math.toRadians(v[0])), 0); break;
                case "skewY": t.setSkew(0, (float) Math.tan(Math.toRadians(v[0]))); break;
                default: break;
            }
            m.preConcat(t);
        }
        return m;
    }

    // ---------------------------------------------------------------- drawing

    private Node ref(String url) {
        if (url == null) return null;
        int k = url.indexOf('#');
        return k < 0 ? null : ids.get(url.substring(k + 1).replace(")", "").replace("\"", "").replace("'", "").trim());
    }
    private static final class None { static final java.util.Set<String> TAGS = new java.util.HashSet<>(java.util.Arrays.asList("defs", "clipPath", "mask", "linearGradient", "radialGradient", "symbol", "title", "desc", "metadata", "style", "script", "image", "filter", "pattern", "marker", "foreignObject")); }
    private void node(Canvas c, Node n, Look up, int depth) {
        if (depth > MAX_DEPTH || ++drawn > MAX_NODES || None.TAGS.contains(n.tag) || "none".equals(n.a.get("display")) || "hidden".equals(n.a.get("visibility"))) return;
        Look l = look(up, n);
        int saved = c.save();
        c.concat(matrix(n.a.get("transform")));
        Node clip = ref(n.a.get("clip-path")), mask = ref(n.a.get("mask"));
        if (clip != null) {
            Path all = new Path();
            for (Node k : clip.in) {
                Look s = look(look(new Look(), clip), k); Path p = shape(k);
                if (p == null) continue;
                p.setFillType(s.clipRule.equals("evenodd") ? Path.FillType.EVEN_ODD : Path.FillType.WINDING);
                p.transform(matrix(k.a.get("transform")));
                all.op(p, Path.Op.UNION);
            }
            all.transform(matrix(clip.a.get("transform")));
            c.clipPath(all);
        }
        float a = part(n.a.get("opacity"), 1);
        if (mask != null || a < 1) { Paint p = new Paint(); p.setAlpha(Math.round(a * 255)); c.saveLayer(null, p); }
        if (n.tag.equals("g") || n.tag.equals("a") || n.tag.equals("svg") || n.tag.equals("switch")) {
            if (n.tag.equals("svg")) c.translate(side(n, "x", box[2], 0), side(n, "y", box[3], 0));
            for (Node k : n.in) node(c, k, l, depth + 1);
        } else if (n.tag.equals("use")) {
            Node to = ref(n.a.get("href"));
            c.translate(side(n, "x", box[2], 0), side(n, "y", box[3], 0));
            if (to != null && to.tag.equals("symbol")) { Look s = look(l, to); for (Node k : to.in) node(c, k, s, depth + 1); } else if (to != null) node(c, to, l, depth + 1);
        } else if (n.tag.equals("text")) words(c, n, l);
        else { Path p = shape(n); if (p != null) paint(c, p, l); }
        if (mask != null) {
            Paint p = new Paint();
            p.setXfermode(new PorterDuffXfermode(PorterDuff.Mode.DST_IN));
            // Its light is what lets through.
            p.setColorFilter(new ColorMatrixColorFilter(new ColorMatrix(new float[] {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.2126f, 0.7152f, 0.0722f, 0, 0})));
            c.saveLayer(null, p);
            c.drawColor(Color.BLACK); // outside of what it draws nothing goes through
            Look s = look(new Look(), mask);
            for (Node k : mask.in) node(c, k, s, depth + 1);
            c.restore();
        }
        c.restoreToCount(saved);
    }
    private void paint(Canvas c, Path p, Look l) {
        p.setFillType(l.rule.equals("evenodd") ? Path.FillType.EVEN_ODD : Path.FillType.WINDING);
        Paint f = ink(l.fill, l.fillA, l, p);
        if (f != null) c.drawPath(p, f);
        Paint s = l.width > 0 ? ink(l.stroke, l.strokeA, l, p) : null;
        if (s == null) return;
        s.setStyle(Paint.Style.STROKE);
        s.setStrokeWidth(l.width);
        s.setStrokeMiter(l.miter);
        s.setStrokeCap(l.cap.equals("round") ? Paint.Cap.ROUND : l.cap.equals("square") ? Paint.Cap.SQUARE : Paint.Cap.BUTT);
        s.setStrokeJoin(l.join.equals("round") ? Paint.Join.ROUND : l.join.equals("bevel") ? Paint.Join.BEVEL : Paint.Join.MITER);
        float[] d = numbers(l.dash); float sum = 0;
        for (float v : d) sum += v;
        if (sum > 0) { if (d.length % 2 == 1) { float[] t = java.util.Arrays.copyOf(d, d.length * 2); System.arraycopy(d, 0, t, d.length, d.length); d = t; } s.setPathEffect(new android.graphics.DashPathEffect(d, 0)); }
        c.drawPath(p, s);
    }
    private Paint ink(String what, float a, Look l, Path on) {
        if (what.equals("none")) return null;
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        if (what.startsWith("url")) {
            Node g = ref(what);
            Shader s = g == null ? null : gradient(g, on, l);
            if (s == null) { int k = what.indexOf(')'); String other = k < 0 ? "" : what.substring(k + 1).trim(); return other.isEmpty() ? null : ink(other, a, l, on); }
            p.setShader(s);
            p.setAlpha(Math.round(a * 255));
            return p;
        }
        int c = color(what, l.color);
        p.setColor(c);
        p.setAlpha(Math.round(Color.alpha(c) * a));
        return p;
    }
    private String inherited(Node g, String k) { for (int i = 0; g != null && i < 8; i++, g = ref(g.a.get("href"))) if (g.a.containsKey(k)) return g.a.get(k); return null; }
    private float along(Node g, String k, float none, boolean user) { String s = inherited(g, k); if (s == null) return none; Scan p = new Scan(s); return !p.number() ? none : s.endsWith("%") ? p.value / 100 * (user ? (k.contains("y") ? box[3] : box[2]) : 1) : p.value; }
    private Shader gradient(Node g, Path on, Look l) {
        Node from = g;
        for (int i = 0; i < 8 && from != null && from.in.isEmpty(); i++) from = ref(from.a.get("href"));
        if (from == null) return null;
        List<Node> stops = new ArrayList<>();
        for (Node n : from.in) if (n.tag.equals("stop")) stops.add(n);
        if (stops.isEmpty()) return null;
        if (stops.size() == 1) stops.add(stops.get(0));
        int[] colors = new int[stops.size()]; float[] at = new float[colors.length]; float last = 0;
        for (int i = 0; i < colors.length; i++) {
            Node n = stops.get(i); int c = color(n.a.containsKey("stop-color") ? n.a.get("stop-color") : "black", l.color);
            colors[i] = Color.argb(Math.round(Color.alpha(c) * part(n.a.get("stop-opacity"), 1)), Color.red(c), Color.green(c), Color.blue(c));
            at[i] = last = Math.max(last, part(n.a.get("offset"), 0));
        }
        boolean user = "userSpaceOnUse".equals(inherited(g, "gradientUnits"));
        String spread = inherited(g, "spreadMethod");
        Shader.TileMode t = "repeat".equals(spread) ? Shader.TileMode.REPEAT : "reflect".equals(spread) ? Shader.TileMode.MIRROR : Shader.TileMode.CLAMP;
        Shader s;
        if (g.tag.equals("radialGradient")) {
            float r = along(g, "r", user ? box[2] / 2 : 0.5f, user);
            if (r <= 0) return null;
            s = new RadialGradient(along(g, "cx", user ? box[2] / 2 : 0.5f, user), along(g, "cy", user ? box[3] / 2 : 0.5f, user), r, colors, at, t);
        } else s = new LinearGradient(along(g, "x1", 0, user), along(g, "y1", 0, user), along(g, "x2", user ? box[2] : 1, user), along(g, "y2", 0, user), colors, at, t);
        Matrix m = matrix(inherited(g, "gradientTransform"));
        if (!user) { RectF b = new RectF(); on.computeBounds(b, true); Matrix k = new Matrix(); k.setScale(b.width(), b.height()); k.postTranslate(b.left, b.top); m.postConcat(k); }
        s.setLocalMatrix(m);
        return s;
    }
    private void words(Canvas c, Node n, Look l) {
        float x = side(n, "x", box[2], 0), y = side(n, "y", box[3], 0);
        float[] at = {x, y};
        piece(c, n.text.toString(), l, at, n);
        for (Node k : n.in) if (k.tag.equals("tspan")) { if (k.a.containsKey("x")) at[0] = side(k, "x", box[2], 0); if (k.a.containsKey("y")) at[1] = side(k, "y", box[3], 0); at[1] += length(k.a.get("dy"), 0); piece(c, k.text.toString(), look(l, k), at, k); }
    }
    private void piece(Canvas c, String s, Look l, float[] at, Node n) {
        s = s.replaceAll("\\s+", " ").trim();
        if (s.isEmpty()) return;
        boolean bold = l.weight.equals("bold") || l.weight.equals("bolder") || length(l.weight, 400) >= 600;
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
        p.setTextSize(l.size);
        p.setTypeface(Typeface.create(l.family.contains("mono") || l.family.contains("Courier") ? Typeface.MONOSPACE : l.family.contains("serif") && !l.family.contains("sans") ? Typeface.SERIF : Typeface.SANS_SERIF, bold ? Typeface.BOLD : Typeface.NORMAL));
        float w = p.measureText(s), want = length(n.a.get("textLength"), 0);
        if (want > 0 && w > 0) { p.setTextScaleX(want / w); w = want; }
        Path out = new Path();
        p.getTextPath(s, 0, s.length(), at[0] - (l.anchor.equals("middle") ? w / 2 : l.anchor.equals("end") ? w : 0), at[1], out);
        paint(c, out, l);
        at[0] += w;
    }

    // ---------------------------------------------------------------- shapes

    private Path shape(Node n) {
        Path p = new Path();
        switch (n.tag) {
            case "path": return n.a.containsKey("d") ? path(n.a.get("d")) : null;
            case "rect": {
                float x = side(n, "x", box[2], 0), y = side(n, "y", box[3], 0), w = side(n, "width", box[2], 0), h = side(n, "height", box[3], 0), rx = side(n, "rx", box[2], -1), ry = side(n, "ry", box[3], -1);
                if (w <= 0 || h <= 0) return null;
                if (rx < 0) rx = Math.max(ry, 0);
                if (ry < 0) ry = rx;
                p.addRoundRect(new RectF(x, y, x + w, y + h), Math.min(rx, w / 2), Math.min(ry, h / 2), Path.Direction.CW);
                return p; }
            case "circle": { float r = side(n, "r", box[2], 0); if (r <= 0) return null; p.addCircle(side(n, "cx", box[2], 0), side(n, "cy", box[3], 0), r, Path.Direction.CW); return p; }
            case "ellipse": { float x = side(n, "cx", box[2], 0), y = side(n, "cy", box[3], 0), rx = side(n, "rx", box[2], 0), ry = side(n, "ry", box[3], 0); if (rx <= 0 || ry <= 0) return null; p.addOval(new RectF(x - rx, y - ry, x + rx, y + ry), Path.Direction.CW); return p; }
            case "line": p.moveTo(side(n, "x1", box[2], 0), side(n, "y1", box[3], 0)); p.lineTo(side(n, "x2", box[2], 0), side(n, "y2", box[3], 0)); return p;
            case "polygon": case "polyline": {
                float[] v = numbers(n.a.get("points"));
                if (v.length < 4) return null;
                p.moveTo(v[0], v[1]);
                for (int i = 2; i + 1 < v.length; i += 2) p.lineTo(v[i], v[i + 1]);
                if (n.tag.equals("polygon")) p.close();
                return p; }
            default: return null;
        }
    }
    /** Drawn up to the first mistake, as browsers do. */
    private static Path path(String d) {
        Path p = new Path(); Scan s = new Scan(d);
        float x = 0, y = 0, sx = 0, sy = 0, cx = 0, cy = 0; char cmd = 0, was = 0; float[] v = new float[7];
        for (;;) {
            s.skip();
            if (s.at >= d.length()) return p;
            char c = d.charAt(s.at);
            if (Character.isLetter(c)) { cmd = c; s.at++; } else if (cmd == 0 || cmd == 'Z' || cmd == 'z') return p; else if (cmd == 'M') cmd = 'L'; else if (cmd == 'm') cmd = 'l';
            char u = Character.toUpperCase(cmd);
            int need = u == 'M' || u == 'L' || u == 'T' ? 2 : u == 'H' || u == 'V' ? 1 : u == 'C' ? 6 : u == 'S' || u == 'Q' ? 4 : u == 'A' ? 7 : u == 'Z' ? 0 : -1;
            if (need < 0) return p;
            for (int i = 0; i < need; i++) { if (u == 'A' && (i == 3 || i == 4) ? !s.flag() : !s.number()) return p; v[i] = s.value; }
            boolean rel = cmd != u;
            if (rel && u != 'A') for (int i = 0; i < need; i++) v[i] += u == 'H' ? x : u == 'V' ? y : i % 2 == 0 ? x : y;
            if (rel && u == 'A') { v[5] += x; v[6] += y; }
            switch (u) {
                case 'M': p.moveTo(v[0], v[1]); x = sx = v[0]; y = sy = v[1]; break;
                case 'L': p.lineTo(v[0], v[1]); x = v[0]; y = v[1]; break;
                case 'H': p.lineTo(v[0], y); x = v[0]; break;
                case 'V': p.lineTo(x, v[0]); y = v[0]; break;
                case 'C': p.cubicTo(v[0], v[1], v[2], v[3], v[4], v[5]); cx = v[2]; cy = v[3]; x = v[4]; y = v[5]; break;
                case 'S': { boolean on = was == 'C' || was == 'S'; p.cubicTo(on ? 2 * x - cx : x, on ? 2 * y - cy : y, v[0], v[1], v[2], v[3]); cx = v[0]; cy = v[1]; x = v[2]; y = v[3]; break; }
                case 'Q': p.quadTo(v[0], v[1], v[2], v[3]); cx = v[0]; cy = v[1]; x = v[2]; y = v[3]; break;
                case 'T': { boolean on = was == 'Q' || was == 'T'; cx = on ? 2 * x - cx : x; cy = on ? 2 * y - cy : y; p.quadTo(cx, cy, v[0], v[1]); x = v[0]; y = v[1]; break; }
                case 'A': arc(p, x, y, v[0], v[1], v[2], v[3] != 0, v[4] != 0, v[5], v[6]); x = v[5]; y = v[6]; break;
                default: p.close(); x = sx; y = sy; p.moveTo(x, y); break;
            }
            was = u;
        }
    }
    /** The specification's way from two ends to a middle (SVG 1.1, F.6.5), then a curve for each quarter. */
    private static void arc(Path p, double x0, double y0, double rx, double ry, double turn, boolean large, boolean sweep, double x, double y) {
        rx = Math.abs(rx); ry = Math.abs(ry);
        if (rx == 0 || ry == 0) { p.lineTo((float) x, (float) y); return; }
        if (x0 == x && y0 == y) return;
        double f = Math.toRadians(turn), cos = Math.cos(f), sin = Math.sin(f), dx = (x0 - x) / 2, dy = (y0 - y) / 2, a = cos * dx + sin * dy, b = cos * dy - sin * dx;
        double over = a * a / (rx * rx) + b * b / (ry * ry);
        if (over > 1) { rx *= Math.sqrt(over); ry *= Math.sqrt(over); }
        double q = rx * rx * b * b + ry * ry * a * a, k = Math.sqrt(Math.max(0, (rx * rx * ry * ry - q) / q)) * (large == sweep ? -1 : 1);
        double mx = k * rx * b / ry, my = -k * ry * a / rx, cx = cos * mx - sin * my + (x0 + x) / 2, cy = sin * mx + cos * my + (y0 + y) / 2;
        double from = Math.atan2((b - my) / ry, (a - mx) / rx), way = Math.atan2((-b - my) / ry, (-a - mx) / rx) - from;
        if (sweep && way < 0) way += 2 * Math.PI; else if (!sweep && way > 0) way -= 2 * Math.PI;
        int n = (int) Math.ceil(Math.abs(way) / (Math.PI / 2) - 1e-9);
        double step = way / Math.max(n, 1), t = 4.0 / 3 * Math.tan(step / 4);
        for (int i = 0; i < n; i++) {
            double u = from + i * step, w = u + step;
            double[] e = {Math.cos(u) - t * Math.sin(u), Math.sin(u) + t * Math.cos(u), Math.cos(w) + t * Math.sin(w), Math.sin(w) - t * Math.cos(w), Math.cos(w), Math.sin(w)};
            float[] o = new float[6];
            for (int j = 0; j < 6; j += 2) { o[j] = (float) (cx + cos * rx * e[j] - sin * ry * e[j + 1]); o[j + 1] = (float) (cy + sin * rx * e[j] + cos * ry * e[j + 1]); }
            p.cubicTo(o[0], o[1], o[2], o[3], i == n - 1 ? (float) x : o[4], i == n - 1 ? (float) y : o[5]);
        }
    }
}
