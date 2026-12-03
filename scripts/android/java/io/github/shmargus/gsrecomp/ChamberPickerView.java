package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Point;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.InsetDrawable;
import android.graphics.drawable.StateListDrawable;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.function.Consumer;

// One visited chamber in the chest or exit picker. Each destination is a button
// over its chart position so touch, controller focus and accessibility agree.
final class ChamberPickerView extends LinearLayout {
    private final Picture picture;
    private final TextView heading, focus;
    private View focusedPin, currentPin;
    private final LinearLayout caption;
    private final CompanionSkin skin;
    private final String name;
    private final boolean chests;
    private final ArrayList<TextView> chestLabels = new ArrayList<>();
    private static final int WIDTH = 128, HEIGHT = 96;

    ChamberPickerView(Context context, CompanionSkin skin, short[] pictures, int index, String name, boolean chests) {
        super(context);
        this.skin = skin;
        this.name = name;
        this.chests = chests;
        setGravity(Gravity.CENTER_VERTICAL);
        int inset = CompanionSkin.dp(context, 8);
        setPadding(inset, inset / 2, inset, inset / 2);
        int start = index * WIDTH * HEIGHT;
        Bitmap art = null;
        if (pictures != null && start + WIDTH * HEIGHT <= pictures.length) {
            short[] pixels = Arrays.copyOfRange(pictures, start, start + WIDTH * HEIGHT);
            art = Bitmap.createBitmap(CompanionSkin.colors(pixels), WIDTH, HEIGHT, Bitmap.Config.ARGB_8888);
        }
        picture = new Picture(context, art);
        addView(picture);
        caption = new LinearLayout(context);
        caption.setOrientation(VERTICAL);
        caption.setPadding(inset, inset / 2, inset, inset / 2);
        heading = skin.label(context, 16, false);
        skin.text(heading, name, false);
        caption.addView(heading);
        // The rest of the row (the heading, the caption's padding, the space beside a short heading) picks the
        // chamber's destination: its sole pin, the current one, else the first. The picture and pins keep their own.
        setOnTouchListener((v, e) -> picture.forward(v, e,
                currentPin != null ? currentPin : picture.getChildCount() > 0 ? picture.getChildAt(0) : null));
        focus = skin.label(context, 16, false);
        focus.setVisibility(GONE);
        caption.addView(focus);
        addView(caption);
        // A second finger reaches the held row and cancels it, as everywhere on the panel.
        for (ViewGroup group : new ViewGroup[]{this, picture, caption}) group.setMotionEventSplittingEnabled(false);
    }

    @Override protected void onMeasure(int w, int h) {
        boolean narrow = MeasureSpec.getSize(w) < CompanionSkin.dp(getContext(), 340);
        setOrientation(narrow ? VERTICAL : HORIZONTAL);
        LayoutParams art = (LayoutParams) picture.getLayoutParams();
        art.width = narrow ? LayoutParams.MATCH_PARENT : 0;
        art.height = LayoutParams.WRAP_CONTENT;
        art.weight = narrow ? 0 : 1;
        LayoutParams label = (LayoutParams) caption.getLayoutParams();
        label.width = narrow ? LayoutParams.MATCH_PARENT : 0;
        label.height = LayoutParams.WRAP_CONTENT;
        label.weight = narrow ? 0 : 1;
        super.onMeasure(w, h);
    }

    View addDestination(int x, int y, int ordinal, boolean current, String label, Consumer<View> bind) {
        String destination = label;
        int ink = current ? CompanionSkin.YELLOW : CompanionSkin.WHITE; // the route's current destination
        // Chest names can include the reward. Keep them visible and selectable beside the numbered pins.
        TextView chestLabel = chests ? skin.label(getContext(), 16, true) : null;
        String said = current ? "→ " + label : label; // the current destination, as its yellow ink shows it
        if (chestLabel != null) {
            skin.text(chestLabel, destination, ink);
            chestLabel.setContentDescription(said);
            bind.accept(chestLabel); // the name beside the picture chooses as its pin does
            caption.addView(chestLabel);
            chestLabels.add(chestLabel);
        }
        Button button = new Button(getContext()) {
            @Override public void setSelected(boolean selected) {
                if (selected == isSelected()) return;
                super.setSelected(selected);
                if (chestLabel != null) {
                    skin.text(chestLabel, destination, selected ? CompanionSkin.GOLDEN : ink);
                    return;
                }
                if (current) skin.text(heading, selected ? name : name + "\n" + destination, false);
                if (selected) {
                    focusedPin = this;
                    skin.text(focus, label, true);
                    focus.setVisibility(VISIBLE);
                } else if (focusedPin == this) {
                    focusedPin = null;
                    focus.setVisibility(GONE);
                }
            }
        };
        String tag = chests ? Integer.toString(Math.max(1, ordinal)) : ordinal > 26 ? Integer.toString(ordinal) :
                ordinal > 0 ? Character.toString((char) ('A' + ordinal - 1)) : "1";
        button.setTextSize(14);
        skin.text(button, tag, false);
        if (current && !chests) skin.text(heading, name + "\n" + destination, false);
        button.setContentDescription(name + ", " + said);
        button.setFocusable(false);
        button.setStateListAnimator(null);
        button.setPadding(0, 0, 0, 0);
        button.setMinWidth(0);
        button.setMinHeight(0);
        button.setGravity(Gravity.CENTER);
        button.setTextColor(new ColorStateList(new int[][]{{android.R.attr.state_selected}, {}},
                new int[]{0xff281b0c, 0xffffffff}));
        StateListDrawable marker = new StateListDrawable();
        marker.addState(new int[]{android.R.attr.state_selected}, badge(0xffffc650, 0xff402218));
        marker.addState(new int[]{android.R.attr.state_pressed}, badge(0xff47788b, 0xffffffff));
        marker.addState(new int[]{}, badge(0xff102632, current ? 0xffffbf47 : 0xff83d9f3));
        button.setBackground(marker);
        bind.accept(button);
        if (current) currentPin = button;
        button.setTag(new Point(x, y));
        picture.addView(button);
        return button;
    }

    void revealDestination(View pin, ScrollView scroll) {
        post(() -> {
            Rect bounds = new Rect();
            if (getHeight() <= scroll.getHeight()) {
                getDrawingRect(bounds);
            } else {
                pin.getDrawingRect(bounds);
                offsetDescendantRectToMyCoords(pin, bounds);
                if (chests) {
                    View label = chestLabels.get(picture.indexOfChild(pin));
                    Rect text = new Rect();
                    label.getDrawingRect(text);
                    offsetDescendantRectToMyCoords(label, text);
                    bounds.union(text);
                    if (bounds.height() > scroll.getHeight()) bounds.set(text);
                }
            }
            requestRectangleOnScreen(bounds, true);
        });
    }

    private InsetDrawable badge(int fill, int edge) {
        GradientDrawable shape = new GradientDrawable();
        shape.setCornerRadius(CompanionSkin.dp(getContext(), 5));
        shape.setStroke(CompanionSkin.dp(getContext(), 2), edge);
        shape.setColor(fill);
        return new InsetDrawable(shape, CompanionSkin.dp(getContext(), 11));
    }

    private static final class Picture extends ViewGroup {
        private final Bitmap art;
        private final int hit;
        private final Paint paint = new Paint();
        private final RectF bounds = new RectF();

        Picture(Context context, Bitmap art) {
            super(context);
            this.art = art;
            hit = CompanionSkin.dp(context, 48);
            setBackgroundColor(0xff000000);
            paint.setFilterBitmap(false);
        }

        // A press anywhere on the picture, off every hit box, is its nearest pin's press.
        @Override public boolean onTouchEvent(MotionEvent e) {
            View nearest = null;
            float best = Float.POSITIVE_INFINITY;
            for (int i = 0; i < getChildCount(); ++i) {
                View pin = getChildAt(i);
                float distance = (float) Math.hypot(pinX(pin) - e.getX(), pinY(pin) - e.getY());
                if (distance < best) {
                    best = distance;
                    nearest = pin;
                }
            }
            return forward(this, e, nearest);
        }

        // Replays a press on `source` as the pin's own, so the pin's press rule decides: it is held
        // while the finger stays on `source`, confirms on finger up there, and slides off or a
        // second finger cancel it. The pin is chosen at finger down.
        private View target;

        boolean forward(View source, MotionEvent e, View pin) {
            int action = e.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN) target = pin;
            if (target == null) return action == MotionEvent.ACTION_DOWN && pin != null;
            boolean on = CompanionTouch.stays(e, (x, y) -> CompanionTouch.inside(source, x, y));
            int replay = action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE
                    || action == MotionEvent.ACTION_UP ? action : MotionEvent.ACTION_CANCEL;
            MotionEvent copy = MotionEvent.obtain(e.getDownTime(), e.getEventTime(), replay,
                    on ? target.getWidth() / 2f : -1, on ? target.getHeight() / 2f : -1, e.getMetaState());
            target.dispatchTouchEvent(copy);
            copy.recycle();
            if (replay == MotionEvent.ACTION_UP || replay == MotionEvent.ACTION_CANCEL) target = null;
            return true;
        }

        @Override protected void onMeasure(int w, int h) {
            int width = MeasureSpec.getSize(w);
            int columns = Math.max(1, width / hit);
            int rows = Math.max(3, (getChildCount() + columns - 1) / columns);
            setMeasuredDimension(width, rows * hit);
            int exact = MeasureSpec.makeMeasureSpec(hit, MeasureSpec.EXACTLY);
            for (int i = 0; i < getChildCount(); ++i) getChildAt(i).measure(exact, exact);
        }

        private float pinX(View pin) {
            return bounds.left + (((Point) pin.getTag()).x + .5f) * bounds.width() / WIDTH;
        }

        private float pinY(View pin) {
            return bounds.top + (((Point) pin.getTag()).y + .5f) * bounds.height() / HEIGHT;
        }

        @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
            int w = r - l, h = b - t;
            float scale = Math.min((float) w / WIDTH, (float) h / HEIGHT);
            float left = (w - WIDTH * scale) / 2, top = (h - HEIGHT * scale) / 2;
            bounds.set(left, top, w - left, h - top);

            // Place each hit box as close as possible to its pin in a free cell.
            // Crowded pins stay individually tappable. A leader shows any offset.
            int cols = Math.max(1, w / hit), rows = h / hit;
            boolean[] used = new boolean[cols * rows];
            for (int i = 0; i < getChildCount(); ++i) {
                View pin = getChildAt(i);
                int x = Math.round(pinX(pin)) - hit / 2, y = Math.round(pinY(pin)) - hit / 2;
                double best = Double.POSITIVE_INFINITY;
                int cell = 0, px = 0, py = 0;
                for (int j = 0; j < used.length; ++j) {
                    if (used[j]) continue;
                    int col = j % cols, row = j / cols;
                    int cx = Math.max(col * w / cols, Math.min(x, (col + 1) * w / cols - hit));
                    int cy = Math.max(row * h / rows, Math.min(y, (row + 1) * h / rows - hit));
                    double distance = Math.hypot(cx - x, cy - y);
                    if (distance < best) {
                        best = distance;
                        cell = j;
                        px = cx;
                        py = cy;
                    }
                }
                used[cell] = true;
                pin.layout(px, py, px + hit, py + hit);
            }
            // Release the grid alignment wherever the exact chart position fits.
            Rect target = new Rect(), other = new Rect();
            for (int i = 0; i < getChildCount(); ++i) {
                View pin = getChildAt(i);
                int x = Math.max(0, Math.min(Math.round(pinX(pin)) - hit / 2, w - hit));
                int y = Math.max(0, Math.min(Math.round(pinY(pin)) - hit / 2, h - hit));
                target.set(x, y, x + hit, y + hit);
                boolean fits = true;
                for (int j = 0; j < getChildCount() && fits; ++j) {
                    if (j == i) continue;
                    getChildAt(j).getHitRect(other);
                    fits = !Rect.intersects(target, other);
                }
                if (fits) pin.layout(target.left, target.top, target.right, target.bottom);
            }
        }

        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            paint.setColor(0xffffffff);
            if (art != null) canvas.drawBitmap(art, null, bounds, paint);
            int unit = CompanionSkin.dp(getContext(), 2);
            for (int i = 0; i < getChildCount(); ++i) {
                View pin = getChildAt(i);
                float x = pinX(pin), y = pinY(pin);
                float cx = pin.getLeft() + hit / 2f, cy = pin.getTop() + hit / 2f;
                paint.setColor(0xff102632);
                paint.setStrokeWidth(3 * unit);
                canvas.drawLine(x, y, cx, cy, paint);
                canvas.drawCircle(x, y, 2 * unit, paint);
                paint.setColor(0xff83d9f3);
                paint.setStrokeWidth(unit);
                canvas.drawLine(x, y, cx, cy, paint);
                canvas.drawCircle(x, y, unit, paint);
            }
        }
    }
}
