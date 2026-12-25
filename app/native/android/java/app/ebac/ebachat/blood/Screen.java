package app.ebac.ebachat.blood;

import android.content.ClipDescription;
import android.content.Context;
import android.net.Uri;
import android.os.Bundle;
import android.text.Editable;
import android.text.InputType;
import android.text.Selection;
import android.text.SpannableStringBuilder;
import android.view.ActionMode;
import android.view.Choreographer;
import android.view.GestureDetector;
import android.view.HapticFeedbackConstants;
import android.view.KeyEvent;
import android.view.Menu;
import android.view.MenuItem;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.ExtractedText;
import android.view.inputmethod.ExtractedTextRequest;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputContentInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.OverScroller;

/** What the program draws on, what fingers do to it, and the keyboard's side of the field that is typed into. */
final class Screen extends SurfaceView implements SurfaceHolder.Callback2, GestureDetector.OnGestureListener {
    private static native void surface(Surface s, int w, int h, float scale);
    private static native void touch(int kind, int mods, float x, float y);
    private static native void key(int kind, int mods, int a, int b);
    private static native float caret();
    private static final int MOVE = 3, DOWN = 4, UP = 5, SCROLL = 6, KEY = 7; // vendor/ui/ui_inbox.h
    private static final int RIGHT = 1 << 16, FINE = 1 << 22, SIDEWAYS = 1 << 23; // the last is app/run.blood's
    private static final float AWAY = -10000;

    private final GestureDetector fingers;
    private final ScaleGestureDetector two;
    private final OverScroller fling;
    private final InputMethodManager keyboard;
    private Runnable finished; // the system waits for a picture of the new size

    Screen(Context c) {
        super(c);
        fingers = new GestureDetector(c, this);
        fingers.setOnDoubleTapListener(null); // two taps are two taps
        two = new ScaleGestureDetector(c, new ScaleGestureDetector.SimpleOnScaleGestureListener() {
            @Override public boolean onScaleBegin(ScaleGestureDetector d) { touch(MOVE, 0, d.getFocusX(), d.getFocusY()); return true; }
            @Override public boolean onScale(ScaleGestureDetector d) { touch(SCROLL, FINE | CTRL, 0, (float) Math.log(d.getScaleFactor()) * 100 * getResources().getDisplayMetrics().density); return true; }
        });
        two.setQuickScaleEnabled(false);
        fling = new OverScroller(c);
        keyboard = (InputMethodManager) c.getSystemService(Context.INPUT_METHOD_SERVICE);
        setFocusable(true);
        setFocusableInTouchMode(true);
        setDefaultFocusHighlightEnabled(false);
        getHolder().addCallback(this);
    }

    // ---------------------------------------------------------------- the surface

    @Override public void surfaceCreated(SurfaceHolder h) {}
    @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int hh) {
        surface(h.getSurface(), w, hh, getResources().getDisplayMetrics().density);
        given = true;
        Main.begin(); // the program wants to know the size of a point first
    }
    @Override public void surfaceDestroyed(SurfaceHolder h) { surface(null, 0, 0, 1); drawn(); }
    private boolean given; // since the last picture
    @Override public void surfaceRedrawNeeded(SurfaceHolder h) {}
    @Override public void surfaceRedrawNeededAsync(SurfaceHolder h, Runnable done) {
        drawn();
        finished = done;
        if (!given) surfaceChanged(h, 0, getWidth(), getHeight());
    }
    void drawn() {
        given = false;
        Runnable f = finished;
        finished = null;
        if (f != null) f.run();
        if (edit != null && caret() >= 0) { heldY = caret(); edit.invalidateContentRect(); } // the keyboard came or went, and the field moved
    }

    // ---------------------------------------------------------------- fingers

    private boolean stopped, sideways, moving, pinched, holding;
    private float lastX, lastY;

    @android.annotation.SuppressLint("ClickableViewAccessibility")
    @Override public boolean onTouchEvent(MotionEvent e) {
        int what = e.getActionMasked();
        if (what == MotionEvent.ACTION_DOWN) pinched = holding = false;
        if (holding) { // after a long press the finger is a pointer with its button down
            if (what == MotionEvent.ACTION_MOVE) touch(MOVE, 0, e.getX(), e.getY());
            else if (what == MotionEvent.ACTION_UP || what == MotionEvent.ACTION_CANCEL) { holding = false; heldX = e.getX(); heldY = e.getY(); touch(UP, RIGHT, heldX, heldY); touch(MOVE, 0, AWAY, AWAY); }
        } else two.onTouchEvent(e);
        if (two.isInProgress() && !pinched) {
            pinched = true;
            MotionEvent no = MotionEvent.obtain(e);
            no.setAction(MotionEvent.ACTION_CANCEL);
            fingers.onTouchEvent(no);
            no.recycle();
        }
        return pinched || fingers.onTouchEvent(e);
    }
    @Override public boolean onDown(MotionEvent e) {
        stopped = !fling.isFinished();
        fling.abortAnimation();
        moving = false;
        return true;
    }
    @Override public void onShowPress(MotionEvent e) { if (!stopped) touch(MOVE, 0, e.getX(), e.getY()); }
    @Override public boolean onSingleTapUp(MotionEvent e) {
        if (stopped) return true; // it only stopped what was rolling
        tap(e);
        return true;
    }
    @Override public void onLongPress(MotionEvent e) {
        performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
        closeEdit();
        holding = true;
        touch(MOVE, 0, e.getX(), e.getY());
        touch(DOWN, RIGHT, e.getX(), e.getY());
    }
    private void tap(MotionEvent e) {
        closeEdit();
        float x = e.getX(), y = e.getY();
        touch(MOVE, 0, x, y);
        touch(DOWN, 0, x, y);
        touch(UP, 0, x, y);
        touch(MOVE, 0, AWAY, AWAY); // nothing stays lit where no pointer is
    }
    @Override public boolean onScroll(MotionEvent from, MotionEvent e, float dx, float dy) {
        if (!moving) { // what is under the finger moves, one way at a time
            moving = true;
            sideways = Math.abs(dx) > Math.abs(dy);
            MotionEvent at = from == null ? e : from;
            touch(MOVE, 0, at.getX(), at.getY());
        }
        touch(SCROLL, way(), -dx, -dy);
        return true;
    }
    @Override public boolean onFling(MotionEvent from, MotionEvent e, float vx, float vy) {
        lastX = lastY = 0;
        int far = 1 << 24;
        fling.fling(0, 0, (int) vx, (int) vy, -far, far, -far, far);
        Choreographer.getInstance().postFrameCallback(this::roll);
        return true;
    }
    private int way() { return sideways ? FINE | SIDEWAYS : FINE; }
    private void roll(long now) {
        if (fling.isFinished() || !fling.computeScrollOffset()) return;
        float x = fling.getCurrX(), y = fling.getCurrY();
        if (x != lastX || y != lastY) touch(SCROLL, way(), x - lastX, y - lastY);
        lastX = x;
        lastY = y;
        Choreographer.getInstance().postFrameCallback(this::roll);
    }

    // ---------------------------------------------------------------- the field that is typed into

    // The keyboard works on a copy of the field's text; each change goes to the program, which answers with the text as it is when
    // that is not what the keyboard has. `seq` counts the changes: an answer to an older one is no news.
    private static final int FIELD = 1, MANY_LINES = 2, SECRET = 4, SHOW = 8, FIXED = 16, EDIT = 32, ASKS = SHOW | EDIT; // app/phone.blood
    private final SpannableStringBuilder text = new SpannableStringBuilder();
    private int kind, seq, batch, sentA, sentB, sentC = -1, sentD = -1;
    private long field;
    private String sent = "";

    void field(int kind, long field, int seen, int a, int b, String now) {
        boolean was = (this.kind & FIELD) != 0, other = field != this.field || ((kind ^ this.kind) & ~ASKS) != 0;
        if ((kind & FIELD) == 0) {
            closeEdit();
            this.kind = 0; this.field = 0; put("", 0, 0);
            if (was) { keyboard.hideSoftInputFromWindow(getWindowToken(), 0); keyboard.restartInput(this); }
            return;
        }
        if (other || seen == seq) {
            this.kind = kind & ~ASKS; this.field = field;
            int from = units(now, a), to = units(now, b);
            if (other || !now.contentEquals(text)) { put(now, from, to); keyboard.restartInput(this); }
            else if (from != Selection.getSelectionStart(text) || to != Selection.getSelectionEnd(text)) { Selection.setSelection(text, from, to); remember(); tell(); }
        }
        if ((kind & SHOW) != 0) { requestFocus(); keyboard.showSoftInput(this, 0); }
        if ((kind & EDIT) != 0) edit = startActionMode(over, ActionMode.TYPE_FLOATING);
    }

    // What can be done with the text the finger has rested on.
    private ActionMode edit;
    private float heldX, heldY;
    boolean closeEdit() { if (edit == null) return false; edit.finish(); return true; }
    private final ActionMode.Callback2 over = new ActionMode.Callback2() {
        @Override public boolean onCreateActionMode(ActionMode m, Menu menu) {
            boolean some = Selection.getSelectionStart(text) != Selection.getSelectionEnd(text) && (kind & SECRET) == 0, fixed = (kind & FIXED) != 0;
            if (some && !fixed) menu.add(0, android.R.id.cut, 0, android.R.string.cut);
            if (some) menu.add(0, android.R.id.copy, 1, android.R.string.copy);
            if (!fixed && Host.clipboard().hasPrimaryClip()) menu.add(0, android.R.id.paste, 2, android.R.string.paste);
            if (text.length() > 0) menu.add(0, android.R.id.selectAll, 3, android.R.string.selectAll);
            return menu.size() > 0;
        }
        @Override public boolean onPrepareActionMode(ActionMode m, Menu menu) { return false; }
        @Override public boolean onActionItemClicked(ActionMode m, MenuItem i) {
            int what = i.getItemId();
            m.finish();
            key(KEY, CTRL, what == android.R.id.cut ? 'x' : what == android.R.id.copy ? 'c' : what == android.R.id.paste ? 'v' : 'a', 0);
            return true;
        }
        @Override public void onDestroyActionMode(ActionMode m) { if (edit == m) edit = null; }
        @Override public void onGetContentRect(ActionMode m, View v, android.graphics.Rect r) {
            int line = (int) (24 * getResources().getDisplayMetrics().density);
            r.set((int) heldX, Math.max((int) heldY - line, 0), (int) heldX + 1, (int) heldY + line);
        }
    };
    private void put(String now, int a, int b) { text.clearSpans(); text.replace(0, text.length(), now); Selection.setSelection(text, a, b); remember(); }
    private void remember() {
        sent = text.toString();
        sentA = Selection.getSelectionStart(text); sentB = Selection.getSelectionEnd(text);
        sentC = BaseInputConnection.getComposingSpanStart(text); sentD = BaseInputConnection.getComposingSpanEnd(text);
    }
    private void tell() { keyboard.updateSelection(this, sentA, sentB, sentC, sentD); }
    private void changed() {
        if (batch > 0) return;
        int a = Selection.getSelectionStart(text), b = Selection.getSelectionEnd(text), c = BaseInputConnection.getComposingSpanStart(text), d = BaseInputConnection.getComposingSpanEnd(text);
        if (a == sentA && b == sentB && c == sentC && d == sentD && sent.contentEquals(text)) return;
        remember();
        closeEdit();
        seq++;
        Host.event(Host.PHONE, Host.TYPED, field << 32 | seq, both(a, b), c < 0 || d < 0 ? -1 : both(c, d), Host.bytes(sent));
        tell();
    }
    private long both(int a, int b) { return bytes(sent, Math.max(a, 0)) | (long) bytes(sent, Math.max(b, 0)) << 32; }
    /** How many bytes of UTF-8 the first `n` units of the text are. */
    private static int bytes(String s, int n) {
        int k = 0;
        for (int i = 0; i < n && i < s.length(); i++) { char c = s.charAt(i); k += c < 0x80 ? 1 : c < 0x800 ? 2 : Character.isSurrogate(c) ? 2 : 3; }
        return k;
    }
    private static int units(String s, int bytes) {
        int i = 0;
        for (int k = 0; i < s.length() && k < bytes; i++) { char c = s.charAt(i); k += c < 0x80 ? 1 : c < 0x800 ? 2 : Character.isSurrogate(c) ? 2 : 3; }
        return i;
    }

    @Override public boolean onCheckIsTextEditor() { return (kind & FIELD) != 0; }
    @Override public InputConnection onCreateInputConnection(EditorInfo o) {
        if ((kind & FIELD) == 0) return null;
        boolean many = (kind & MANY_LINES) != 0;
        o.inputType = InputType.TYPE_CLASS_TEXT | ((kind & SECRET) != 0 ? InputType.TYPE_TEXT_VARIATION_PASSWORD : many ? InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES | InputType.TYPE_TEXT_FLAG_AUTO_CORRECT : 0);
        o.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_FLAG_NO_EXTRACT_UI | (many ? EditorInfo.IME_FLAG_NO_ENTER_ACTION : EditorInfo.IME_ACTION_DONE);
        o.initialSelStart = Selection.getSelectionStart(text);
        o.initialSelEnd = Selection.getSelectionEnd(text);
        if (many) o.contentMimeTypes = new String[] {"image/*"};
        batch = 0;
        return new Typing(many);
    }
    private final class Typing extends BaseInputConnection {
        final boolean many;
        Typing(boolean many) { super(Screen.this, true); this.many = many; }
        @Override public Editable getEditable() { return text; }
        @Override public boolean beginBatchEdit() { batch++; return true; }
        @Override public boolean endBatchEdit() { if (batch > 0) batch--; changed(); return batch > 0; }
        private boolean done(boolean ok) { changed(); return ok; }
        @Override public boolean commitText(CharSequence s, int at) {
            if (!many && s.toString().equals("\n")) return performEditorAction(EditorInfo.IME_ACTION_DONE);
            return (kind & FIXED) != 0 || done(super.commitText(s.toString(), at)); // without the keyboard's own colours
        }
        @Override public boolean setComposingText(CharSequence s, int at) { return (kind & FIXED) != 0 || done(super.setComposingText(s.toString(), at)); }
        @Override public boolean setComposingRegion(int a, int b) { return done(super.setComposingRegion(a, b)); }
        @Override public boolean finishComposingText() { return done(super.finishComposingText()); }
        @Override public boolean deleteSurroundingText(int a, int b) { return (kind & FIXED) != 0 || done(super.deleteSurroundingText(a, b)); }
        @Override public boolean deleteSurroundingTextInCodePoints(int a, int b) { return (kind & FIXED) != 0 || done(super.deleteSurroundingTextInCodePoints(a, b)); }
        @Override public boolean setSelection(int a, int b) { return done(super.setSelection(a, b)); }
        @Override public boolean performEditorAction(int what) { press(13, 0); return true; }
        @Override public boolean performContextMenuAction(int what) {
            if (what == android.R.id.selectAll) { Selection.selectAll(text); return done(true); }
            press(what == android.R.id.copy ? 'c' : what == android.R.id.cut ? 'x' : 'v', CTRL);
            return true;
        }
        @Override public ExtractedText getExtractedText(ExtractedTextRequest r, int flags) {
            ExtractedText t = new ExtractedText();
            t.text = text.toString();
            t.partialStartOffset = t.partialEndOffset = -1;
            t.selectionStart = Selection.getSelectionStart(text);
            t.selectionEnd = Selection.getSelectionEnd(text);
            return t;
        }
        /** A picture out of the keyboard: a sticker, an animation. */
        @Override public boolean commitContent(InputContentInfo i, int flags, Bundle o) {
            final Uri u = i.getContentUri(); final ClipDescription d = i.getDescription();
            if ((flags & InputConnection.INPUT_CONTENT_GRANT_READ_URI_PERMISSION) != 0) try { i.requestPermission(); } catch (RuntimeException e) { return false; }
            new Thread(() -> {
                String path = Host.copied(u, d.getMimeTypeCount() > 0 ? d.getMimeType(0) : null);
                if (path != null) Host.event(Host.PHONE, Host.FILES, 0, 0, 0, Host.bytes(path + "\n"));
            }).start();
            return true;
        }
    }

    // ---------------------------------------------------------------- a keyboard with keys

    private static final int CTRL = 1, SHIFT = 2, ALT = 4; // UI_MOD_*, vendor/ui/ui_host_abi.h
    private static void press(int code, int mods) { key(KEY, mods, code, 0); }
    @Override public boolean onKeyDown(int code, KeyEvent e) {
        int mods = (e.isShiftPressed() ? SHIFT : 0) | (e.isCtrlPressed() ? CTRL : 0) | (e.isAltPressed() ? ALT : 0), k = 0;
        switch (code) {
            case KeyEvent.KEYCODE_ENTER: case KeyEvent.KEYCODE_NUMPAD_ENTER: k = 13; break;
            case KeyEvent.KEYCODE_TAB: k = 9; break;
            case KeyEvent.KEYCODE_ESCAPE: k = 27; break;
            case KeyEvent.KEYCODE_DPAD_LEFT: k = 63234; break;
            case KeyEvent.KEYCODE_DPAD_UP: k = 63232; break;
            case KeyEvent.KEYCODE_DPAD_RIGHT: k = 63235; break;
            case KeyEvent.KEYCODE_DPAD_DOWN: k = 63233; break;
            case KeyEvent.KEYCODE_PAGE_UP: k = 63276; break;
            case KeyEvent.KEYCODE_PAGE_DOWN: k = 63277; break;
            case KeyEvent.KEYCODE_MOVE_END: k = 63275; break;
            case KeyEvent.KEYCODE_MOVE_HOME: k = 63273; break;
            case KeyEvent.KEYCODE_DEL: k = 127; break;
            case KeyEvent.KEYCODE_FORWARD_DEL: k = 63272; break;
            default:
                if (e.isCtrlPressed() && code >= KeyEvent.KEYCODE_A && code <= KeyEvent.KEYCODE_Z) k = 'a' + code - KeyEvent.KEYCODE_A;
        }
        if (k == 13 && (kind & MANY_LINES) != 0 && mods == 0) { new Typing(true).commitText("\n", 1); return true; }
        if (k != 0) { press(k, mods); return true; }
        int c = e.getUnicodeChar();
        if (c == 0 || (c & android.view.KeyCharacterMap.COMBINING_ACCENT) != 0 || e.isCtrlPressed() || (kind & FIELD) == 0) return super.onKeyDown(code, e);
        new Typing((kind & MANY_LINES) != 0).commitText(new String(Character.toChars(c)), 1);
        return true;
    }
}
