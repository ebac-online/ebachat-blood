package app.ebac.ebachat.blood;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorSpace;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.pdf.PdfRenderer;
import android.media.MediaMetadataRetriever;
import android.os.ParcelFileDescriptor;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Map;

/** What ../../draw.c asks of the system: pictures out of files and into them, SVG, emoji, PDF, videos' posters. Any thread. */
final class Pics {
    private Pics() {}

    /** Its width | height << 32, 0 when it is no picture. */
    static long size(byte[] p) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeByteArray(p, 0, p.length, o);
        return o.outWidth > 0 && o.outHeight > 0 ? o.outWidth | (long) o.outHeight << 32 : 0;
    }
    /** Straight colours, `less` (a power of two) times smaller. */
    static Bitmap open(byte[] p, int less) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inSampleSize = less;
        o.inPremultiplied = false;
        o.inPreferredConfig = Bitmap.Config.ARGB_8888;
        o.inPreferredColorSpace = ColorSpace.get(ColorSpace.Named.SRGB);
        Bitmap b = BitmapFactory.decodeByteArray(p, 0, p.length, o);
        return b == null || b.getConfig() == Bitmap.Config.ARGB_8888 ? b : b.copy(Bitmap.Config.ARGB_8888, false); // 16 bits a colour come as halves
    }
    static void drop(Bitmap b) { b.recycle(); }
    /** w×h straight RGBA as a PNG or a JPEG. */
    static byte[] pack(ByteBuffer rgba, int w, int h, boolean jpeg) {
        Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        b.setPremultiplied(false);
        b.copyPixelsFromBuffer(rgba);
        return packed(b, jpeg);
    }
    private static byte[] packed(Bitmap b, boolean jpeg) {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        boolean ok = b.compress(jpeg ? Bitmap.CompressFormat.JPEG : Bitmap.CompressFormat.PNG, 80, o);
        b.recycle();
        return ok ? o.toByteArray() : null;
    }

    static float[] svgSize(byte[] svg) { Svg s = Svg.read(svg); return s == null ? null : new float[] {s.width, s.height}; }
    static Bitmap svg(byte[] svg, int w, int h) {
        Svg s = Svg.read(svg);
        if (s == null) return null;
        Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        s.draw(new Canvas(b), w, h);
        return b;
    }

    /** An emoji by the system's font from the left edge, its baseline at `base`; narrower where it would not fit. */
    static Bitmap emoji(byte[] text, float em, int w, int h, float base, int ink) {
        String s = new String(text, StandardCharsets.UTF_8);
        Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(b);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG | Paint.FILTER_BITMAP_FLAG);
        p.setColor(0xFF000000 | ink);
        p.setTextSize(em);
        float k = Math.min(1, w / Math.max(1, p.measureText(s)));
        c.translate(0, base);
        c.scale(k, k);
        c.drawText(s, 0, 0, p);
        return b;
    }

    /** The PDF at path; null when it can't be read. One call at a time for it and what comes out of it. */
    static PdfRenderer pdf(byte[] path) {
        try {
            return new PdfRenderer(ParcelFileDescriptor.open(new File(new String(path, StandardCharsets.UTF_8)), ParcelFileDescriptor.MODE_READ_ONLY));
        } catch (IOException | RuntimeException e) { // a password, a file that is something else
            return null;
        }
    }
    static int pdfPages(PdfRenderer d) { return d.getPageCount(); }
    static void pdfClose(PdfRenderer d) { d.close(); }
    static float[] pdfSize(PdfRenderer d, int page) { try (PdfRenderer.Page p = d.openPage(page)) { return new float[] {p.getWidth(), p.getHeight()}; } }
    static Bitmap pdfPage(PdfRenderer d, int page, int w, int h) {
        Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        b.eraseColor(Color.WHITE);
        try (PdfRenderer.Page p = d.openPage(page)) {
            Matrix m = new Matrix();
            m.setScale((float) w / p.getWidth(), (float) h / p.getHeight());
            p.render(b, null, m, PdfRenderer.Page.RENDER_MODE_FOR_DISPLAY);
        }
        return b;
    }

    /** A frame of the video cut to fill w×h, as a JPEG; its length in ms goes into ms[0]. */
    static byte[] poster(byte[] url, byte[] headers, int w, int h, long[] ms) {
        MediaMetadataRetriever r = new MediaMetadataRetriever();
        try {
            r.setDataSource(new String(url, StandardCharsets.UTF_8), headers(headers));
            String t = r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION);
            ms[0] = t == null ? 0 : Long.parseLong(t);
            Bitmap f = r.getFrameAtTime();
            if (f == null) return null;
            Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
            float k = Math.max((float) w / f.getWidth(), (float) h / f.getHeight());
            Matrix m = new Matrix();
            m.setScale(k, k);
            m.postTranslate((w - f.getWidth() * k) / 2, (h - f.getHeight() * k) / 2);
            new Canvas(b).drawBitmap(f, m, new Paint(Paint.FILTER_BITMAP_FLAG));
            f.recycle();
            return packed(b, true);
        } catch (RuntimeException e) { // nothing the system can play
            return null;
        } finally {
            try { r.release(); } catch (Exception e) { /* it is let go in any case */ }
        }
    }
    static Map<String, String> headers(byte[] lines) {
        Map<String, String> m = new HashMap<>();
        for (String l : new String(lines, StandardCharsets.UTF_8).split("\n")) {
            int k = l.indexOf(':');
            if (k > 0) m.put(l.substring(0, k).trim(), l.substring(k + 1).trim());
        }
        return m;
    }
}
