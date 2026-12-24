package app.ebac.ebachat.blood;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.Rect;
import android.graphics.Typeface;

/** Letters for vendor/ui/android/text_android.c, measured and drawn by the system. From the program's own thread. */
final class Text {
    private Text() {}
    static final int W = 1024, H = 256;
    static final Bitmap sheet = Bitmap.createBitmap(W, H, Bitmap.Config.ALPHA_8);
    private static final Canvas canvas = new Canvas(sheet);
    private static final Paint[] paints = new Paint[256];
    private static final Typeface[] faces = new Typeface[256], others = new Typeface[256];
    private static final Rect ink = new Rect();

    private static Typeface load(String file) { return file == null ? Typeface.MONOSPACE : Typeface.createFromAsset(Host.app.getAssets(), file); }
    private static Paint paint(int slot, float px, String s) {
        Paint p = paints[slot];
        p.setTextSize(px);
        // The second font is for the letters the first one lacks.
        if (others[slot] != null) p.setTypeface(s.isEmpty() || s.codePointAt(0) < 0x370 ? faces[slot] : others[slot]);
        return p;
    }
    /** One em's ascent, descent, line and height of the capitals; null when there is no such font. */
    static float[] face(int slot, String file, String other, boolean bold, boolean slant) {
        try {
            faces[slot] = load(file);
            others[slot] = other == null ? null : load(other);
        } catch (RuntimeException e) {
            return null;
        }
        Paint p = paints[slot] = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG | Paint.LINEAR_TEXT_FLAG);
        p.setHinting(Paint.HINTING_OFF);
        p.setTypeface(faces[slot]);
        p.setFakeBoldText(bold);
        if (slant) p.setTextSkewX(-0.21f);
        p.setColor(0xFF808080); // the system thickens dark letters and thins light ones: in between it leaves them alone
        p.setTextSize(1000);
        Paint.FontMetrics m = p.getFontMetrics();
        p.getTextBounds("H", 0, 1, ink);
        return new float[] {-m.ascent / 1000, m.descent / 1000, (m.descent - m.ascent + m.leading) / 1000, -ink.top / 1000f};
    }
    static float advance(int slot, float px, String s) { return paint(slot, px, s).measureText(s); }
    /** Draws onto the sheet's corner: width | height << 16 | left << 32 | top from the baseline << 48. 0: nothing to see. */
    static long draw(int slot, float px, String s, float frac) {
        Paint p = paint(slot, px, s);
        p.getTextBounds(s, 0, s.length(), ink);
        if (ink.isEmpty()) return 0;
        int left = ink.left - 2, top = ink.top - 2, w = Math.min(ink.width() + 5, W), h = Math.min(ink.height() + 4, H);
        canvas.save();
        canvas.clipRect(0, 0, w, h);
        canvas.drawColor(0, PorterDuff.Mode.CLEAR);
        canvas.drawText(s, frac - left, -top, p);
        canvas.restore();
        return w | (long) h << 16 | (long) (left & 0xFFFF) << 32 | (long) (top & 0xFFFF) << 48;
    }
}
