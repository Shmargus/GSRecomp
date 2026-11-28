package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.View;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.Arrays;

final class CompanionMapView extends LinearLayout {
    private static final float MAX_ZOOM = 8;

    // The activity retains the inspected point in chart pixels across display changes.
    static final class Viewport {
        float zoom = 1;
        float offsetX, offsetY;

        void reset() {
            zoom = 1;
            offsetX = offsetY = 0;
        }
    }

    private final CompanionSkin skin;
    private final Viewport viewport;
    private final TextView area, locateParty, zoomOut, zoomIn;
    private final Chart chart;
    private final HorizontalScrollView pinScroll;
    private final LinearLayout pinChoices;
    private int[] pins = {};
    private String[] pinLabels = {};
    private static final int CHEST = 0, ENTRANCE = 2, CROSSED = 3, CROSSED_ENTRANCE = 4;
    private int doorCount, location;
    private boolean padBrowsing;
    private int selectedDoor = -1;
    private int axisDirection;
    private final TextView browse;
    static native void requestDoorway(int location, int route);
    private Bitmap image;
    private int markerX, markerY;

    CompanionMapView(Context context, CompanionSkin skin, Viewport viewport) {
        super(context);
        this.skin = skin;
        this.viewport = viewport;
        setOrientation(VERTICAL);

        LinearLayout header = new LinearLayout(context);
        header.setGravity(Gravity.CENTER_VERTICAL);
        addView(header, -1, -2);
        area = skin.label(context, 22, false);
        int inset = CompanionSkin.dp(context, 12);
        area.setPadding(inset, inset, inset, inset);
        area.setAccessibilityHeading(true);
        ScrollView names = new ScrollView(context);
        names.addView(area);
        header.addView(names, new LayoutParams(0, -2, 1));

        chart = new Chart(context);
        locateParty = mapButton(header, "◎", "Center on party", v -> {
            if (isPreview()) { returnToParty(); return; }
            centerViewportOnParty();
            chart.updateBounds();
        });
        zoomOut = mapButton(header, "-", "Zoom out", v -> chart.stepZoom(.5f));
        zoomIn = mapButton(header, "+", "Zoom in", v -> chart.stepZoom(2));
        addView(chart, new LayoutParams(-1, 0, 1));
        pinScroll = new HorizontalScrollView(context);
        pinChoices = new LinearLayout(context);
        pinScroll.addView(pinChoices);
        pinScroll.setVisibility(GONE);
        LinearLayout routes = new LinearLayout(context);
        browse = mapButton(routes, "R3", skin.browseDoorways, v -> toggleSelection());
        routes.addView(pinScroll, new LayoutParams(0, -2, 1));
        addView(routes, -1, -2);
    }

    private TextView mapButton(LinearLayout header, String label, String description, OnClickListener action) {
        TextView button = skin.label(getContext(), 22, true);
        skin.text(button, label, false);
        button.setContentDescription(description);
        header.addView(button, CompanionSkin.dp(getContext(), 48), -2);
        button.setOnClickListener(action);
        return button;
    }

    void show(String name, int key, Bitmap art, int x, int y, int[] markers, String[] labels) {
        if (!name.contentEquals(area.getText())) skin.text(area, name, false);
        boolean changedRoom = key != location;
        boolean wasSelecting = padBrowsing;
        if (changedRoom || art == null) clearSelection();
        location = key;
        image = art;
        markerX = x;
        markerY = y;
        pins = markers;
        int doors = 0;
        while (doors < labels.length && kind(doors) != CHEST) ++doors;
        boolean newChoices = changedRoom || doorCount != doors || !Arrays.equals(labels, pinLabels);
        if (newChoices) {
            doorCount = doors;
            pinLabels = labels;
            pinChoices.removeAllViews();
            for (int i = 0; i < labels.length; ++i) {
                final int index = i;
                TextView choice = skin.label(getContext(), 16, true);
                String tag = pinTag(index);
                skin.text(choice, tag.isEmpty() ? labels[index] : tag + ". " + labels[index], false);
                choice.setOnClickListener(v -> { clearSelection(); activatePin(index); });
                pinChoices.addView(choice);
            }
            pinScroll.scrollTo(0, 0);
            pinScroll.setVisibility(labels.length == 0 ? GONE : VISIBLE);
        }
        browse.setVisibility(doorCount > 0 ? VISIBLE : GONE);
        if (selectedDoor >= doorCount) clearSelection();
        if (changedRoom && isPreview() && wasSelecting) {
            padBrowsing = true;
            if (doorCount > 0) selectDoor(0);
        }
        if (newChoices) updateSelection();
        String locateLabel = isPreview() ? skin.liveMap : "◎";
        if (!locateLabel.contentEquals(locateParty.getText())) {
            skin.text(locateParty, locateLabel, false);
            locateParty.setContentDescription(isPreview() ? skin.liveMap : "Center on party");
            locateParty.setLayoutParams(new LayoutParams(isPreview() ? -2 : CompanionSkin.dp(getContext(), 48), -2));
        }
        updateButtons();
        chart.updateBounds();
    }

    private boolean isPreview() { return location < 0 && image != null; }

    private void returnToParty() {
        clearSelection();
        if (isPreview()) requestDoorway(location, 0);
    }

    private void toggleSelection() {
        if (padBrowsing) returnToParty();
        else if (doorCount > 0) selectDoor(0);
    }

    private void selectDoor(int index) {
        padBrowsing = true;
        selectedDoor = index;
        updateSelection();
        View row = pinChoices.getChildAt(index);
        row.post(() -> row.requestRectangleOnScreen(new Rect(0, 0, row.getWidth(), row.getHeight()), true));
    }

    void clearSelection() {
        axisDirection = 0;
        if (!padBrowsing) return;
        padBrowsing = false;
        selectedDoor = -1;
        updateSelection();
    }

    private void updateSelection() {
        browse.setSelected(padBrowsing);
        for (int i = 0; i < pinChoices.getChildCount(); ++i)
            pinChoices.getChildAt(i).setSelected(i == selectedDoor);
        chart.invalidate();
    }

    boolean controllerKey(int key) {
        if (key == KeyEvent.KEYCODE_BUTTON_THUMBR && (doorCount > 0 || isPreview())) {
            if (doorCount == 0) returnToParty();
            else toggleSelection();
            return true;
        }
        if (!padBrowsing) return false;
        switch (key) {
        case KeyEvent.KEYCODE_DPAD_LEFT: case KeyEvent.KEYCODE_DPAD_UP:
            if (doorCount > 0) selectDoor((selectedDoor + doorCount - 1) % doorCount);
            return true;
        case KeyEvent.KEYCODE_DPAD_RIGHT: case KeyEvent.KEYCODE_DPAD_DOWN:
            if (doorCount > 0) selectDoor((selectedDoor + 1) % doorCount);
            return true;
        case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_DPAD_CENTER:
            if (selectedDoor >= 0) activatePin(selectedDoor);
            else returnToParty();
            return true;
        case KeyEvent.KEYCODE_BUTTON_B:
            returnToParty();
            return true;
        default: return false;
        }
    }

    boolean controllerMotion(MotionEvent event) {
        if (!padBrowsing) return false;
        float x = event.getAxisValue(MotionEvent.AXIS_HAT_X), y = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        if (x == 0 && y == 0) {
            x = event.getAxisValue(MotionEvent.AXIS_X);
            y = event.getAxisValue(MotionEvent.AXIS_Y);
        }
        float axis = Math.abs(x) >= Math.abs(y) ? x : y;
        int direction = axis > .55f ? 1 : axis < -.55f ? -1 : 0;
        if (doorCount > 0 && direction != axisDirection && direction != 0)
            selectDoor((selectedDoor + direction + doorCount) % doorCount);
        axisDirection = direction;
        // SDL may have received a held axis before the player pressed R3.
        // Let its release reach the game while the doorway list has focus.
        return x != 0 || y != 0;
    }

    private int kind(int index) { return pins[4 * index + 2]; }

    private String pinTag(int index) {
        if (index >= doorCount) {
            return pinLabels.length - doorCount > 1 ? Integer.toString(index - doorCount + 1) : "";
        }
        if (doorCount == 1) return "";
        return index < 26 ? Character.toString((char) ('A' + index)) : Integer.toString(index + 1);
    }

    private void activatePin(int index) {
        if (image == null || index >= pinLabels.length) return;
        if (index < doorCount) {
            requestDoorway(location, pins[4 * index + 3]);
            return;
        }
        viewport.zoom = Math.max(2, viewport.zoom);
        viewport.offsetX = pins[4 * index] + .5f - image.getWidth() / 2f;
        viewport.offsetY = pins[4 * index + 1] + .5f - image.getHeight() / 2f;
        chart.updateBounds();
        updateButtons();
    }

    private boolean hasPartyMarker() {
        return image != null && markerX >= 0 && markerY >= 0;
    }

    private void centerViewportOnParty() {
        if (!hasPartyMarker()) return;
        viewport.offsetX = markerX + .5f - image.getWidth() / 2f;
        viewport.offsetY = markerY + .5f - image.getHeight() / 2f;
    }

    private void updateButtons() {
        enable(locateParty, isPreview() || (hasPartyMarker() && viewport.zoom > 1));
        enable(zoomOut, image != null && viewport.zoom > 1);
        enable(zoomIn, image != null && viewport.zoom < MAX_ZOOM);
    }

    private void enable(TextView button, boolean enabled) {
        button.setEnabled(enabled);
        button.setAlpha(enabled ? 1f : .4f);
    }

    private final class Chart extends View {
        private final RectF bounds = new RectF();
        private final Paint paint = new Paint();
        private final GestureDetector drag;
        private final ScaleGestureDetector pinch;
        private float fit, scale;

        Chart(Context context) {
            super(context);
            paint.setFilterBitmap(false);
            drag = new GestureDetector(context, new GestureDetector.SimpleOnGestureListener() {
                @Override public boolean onDown(MotionEvent event) { return true; }

                @Override public boolean onSingleTapUp(MotionEvent event) {
                    float nearest = CompanionSkin.dp(context, 24);
                    int hit = -1;
                    for (int i = 0; i < pinLabels.length; ++i) {
                        float distance = (float) Math.hypot(pinX(i) - event.getX(), pinY(i) - event.getY());
                        if (distance < nearest) {
                            nearest = distance;
                            hit = i;
                        }
                    }
                    if (hit >= 0) { clearSelection(); activatePin(hit); }
                    return hit >= 0;
                }

                @Override public boolean onScroll(MotionEvent down, MotionEvent move, float dx, float dy) {
                    viewport.offsetX += dx / scale;
                    viewport.offsetY += dy / scale;
                    updateBounds();
                    return true;
                }
            });
            drag.setIsLongpressEnabled(false);
            drag.setOnDoubleTapListener(null);
            pinch = new ScaleGestureDetector(context, new ScaleGestureDetector.SimpleOnScaleGestureListener() {
                @Override public boolean onScale(ScaleGestureDetector detector) {
                    zoom(detector.getScaleFactor(), detector.getFocusX(), detector.getFocusY());
                    return true;
                }
            });
            pinch.setQuickScaleEnabled(false);
            pinch.setStylusScaleEnabled(false);
        }

        @Override public boolean onTouchEvent(MotionEvent event) {
            if (scale > 0) {
                drag.onTouchEvent(event);
                pinch.onTouchEvent(event);
            }
            return true;
        }

        void stepZoom(float factor) {
            if (scale <= 0) return;
            if (viewport.zoom == 1) centerViewportOnParty();
            zoom(factor, getWidth() / 2f, getHeight() / 2f);
        }

        private void zoom(float factor, float focusX, float focusY) {
            float next = Math.max(1, Math.min(MAX_ZOOM, viewport.zoom * factor));
            // Keep the chart pixel under the gesture's focus there after scaling.
            float delta = 1 / scale - 1 / (fit * next);
            viewport.offsetX += (focusX - getWidth() / 2f) * delta;
            viewport.offsetY += (focusY - getHeight() / 2f) * delta;
            viewport.zoom = next;
            updateBounds();
            updateButtons();
        }

        private float clampOffset(float offset, float size, int available) {
            float limit = Math.max(0, (size - available) / (2 * scale));
            return Math.max(-limit, Math.min(limit, offset));
        }

        @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
            updateBounds();
        }

        void updateBounds() {
            int w = getWidth(), h = getHeight();
            if (image == null || w == 0 || h == 0) {
                scale = 0;
                bounds.setEmpty();
            } else {
                fit = Math.min((float) w / image.getWidth(), (float) h / image.getHeight());
                scale = fit * viewport.zoom;
                float width = image.getWidth() * scale, height = image.getHeight() * scale;
                viewport.offsetX = clampOffset(viewport.offsetX, width, w);
                viewport.offsetY = clampOffset(viewport.offsetY, height, h);
                float left = (w - width) / 2 - viewport.offsetX * scale;
                float top = (h - height) / 2 - viewport.offsetY * scale;
                bounds.set(left, top, left + width, top + height);
            }
            invalidate();
        }

        // Keep a visible edge doorway's letter and selection ring inside the
        // touch surface. Hit testing uses the same center as the drawing.
        private float pinX(int i) {
            float x = bounds.left + (pins[4 * i] + .5f) * scale;
            if (i >= doorCount || x < 0 || x >= getWidth()) return x;
            float margin = 6 * CompanionSkin.dp(getContext(), 2);
            return Math.max(margin, Math.min(x, getWidth() - margin));
        }

        private float pinY(int i) {
            float y = bounds.top + (pins[4 * i + 1] + .5f) * scale;
            if (i >= doorCount || y < 0 || y >= getHeight()) return y;
            float unit = CompanionSkin.dp(getContext(), 2);
            return Math.max(9 * unit, Math.min(y, getHeight() - 3 * unit));
        }

        private void drawChests(Canvas canvas) {
            float u = CompanionSkin.dp(getContext(), 2);
            for (int i = doorCount; i < pinLabels.length; ++i) {
                float x = pinX(i), y = pinY(i);
                paint.setColor(0xff22190e);
                canvas.drawRect(x - 6 * u, y - 5 * u, x + 6 * u, y + 4 * u, paint);
                paint.setColor(0xffedbc61);
                canvas.drawRect(x - 5 * u, y - 4 * u, x + 5 * u, y - 1 * u, paint);
                canvas.drawRect(x - 5 * u, y, x + 5 * u, y + 3 * u, paint);
                paint.setColor(0xffffffff);
                canvas.drawRect(x - u, y - 2 * u, x + u, y + u, paint);
                if (pinLabels.length - doorCount > 1) {
                    paint.setTextSize(6 * u);
                    paint.setTextAlign(Paint.Align.CENTER);
                    String number = pinTag(i);
                    paint.setColor(0xff22190e);
                    canvas.drawRect(x - 3 * u, y - 11 * u, x + 3 * u, y - 5 * u, paint);
                    paint.setColor(0xffffffff);
                    canvas.drawText(number, x, y - 5 * u, paint);
                }
            }
        }

        private void drawDoorways(Canvas canvas) {
            float u = CompanionSkin.dp(getContext(), 2);
            for (int i = 0; i < doorCount; ++i) {
                float x = pinX(i), y = pinY(i);
                if (i == selectedDoor) {
                    paint.setColor(0xffffdd74);
                    canvas.drawRect(x - 6 * u, y - 9 * u, x + 6 * u, y + 3 * u, paint);
                }
                int kind = kind(i);
                boolean entry = kind == ENTRANCE || kind == CROSSED_ENTRANCE;
                boolean crossed = kind == CROSSED || kind == CROSSED_ENTRANCE;
                // A lintel and two jambs, with the threshold on the event tile.
                paint.setColor(0xff10202a);
                canvas.drawRect(x - 5 * u, y - 8 * u, x + 5 * u, y + 2 * u, paint);
                paint.setColor(entry ? 0xff9cf3ae : crossed ? 0xffccbddc : 0xff83d9f3);
                canvas.drawRect(x - 4 * u, y - 7 * u, x + 4 * u, y + u, paint);
                paint.setColor(0xff10202a);
                canvas.drawRect(x - 2.75f * u, y - 5.5f * u, x + 2.75f * u, y + u, paint);
                if (crossed) {
                    // Close the sill, with a tick beside the letter.
                    paint.setColor(0xffffffff);
                    canvas.drawRect(x - 4 * u, y, x + 4 * u, y + u, paint);
                    paint.setStrokeWidth(1.3f * u);
                    canvas.drawLine(x + u, y - 7 * u, x + 2.5f * u, y - 5.5f * u, paint);
                    canvas.drawLine(x + 2.5f * u, y - 5.5f * u, x + 5.5f * u, y - 8.5f * u, paint);
                }
                String tag = pinTag(i);
                if (!tag.isEmpty()) {
                    paint.setColor(0xffffffff);
                    paint.setTextSize(5.5f * u);
                    paint.setTextAlign(Paint.Align.CENTER);
                    canvas.drawText(tag, x, y - u / 2, paint);
                }
            }
        }

        @Override protected void onDraw(Canvas canvas) {
            if (bounds.isEmpty()) return;
            paint.setColor(0xffffffff);
            canvas.drawBitmap(image, null, bounds, paint);
            drawDoorways(canvas);
            drawChests(canvas);
            if (!hasPartyMarker()) return;
            float x = bounds.left + (markerX + .5f) * scale;
            float y = bounds.top + (markerY + .5f) * scale;
            float unit = Math.max(1, fit);
            paint.setColor(0xff000000);
            canvas.drawCircle(x, y, 3 * unit, paint);
            paint.setColor(0xffffdf80);
            canvas.drawCircle(x, y, 2 * unit, paint);
            paint.setColor(0xffffffff);
            canvas.drawCircle(x, y, unit, paint);
        }
    }
}
