package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.GestureDetector;
import android.view.Gravity;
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
    private static final int CHEST = 0, ENTRANCE = 2;
    private int doorCount;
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
        addView(pinScroll, -1, -2);
    }

    private TextView mapButton(LinearLayout header, String label, String description, OnClickListener action) {
        TextView button = skin.label(getContext(), 22, true);
        skin.text(button, label, false);
        button.setContentDescription(description);
        header.addView(button, CompanionSkin.dp(getContext(), 48), -2);
        button.setOnClickListener(action);
        return button;
    }

    void show(String name, Bitmap art, int x, int y, int[] markers, String[] labels) {
        if (!name.contentEquals(area.getText())) skin.text(area, name, false);
        image = art;
        markerX = x;
        markerY = y;
        pins = markers;
        int doors = 0;
        while (doors < labels.length && kind(doors) != CHEST) ++doors;
        if (doorCount != doors || !Arrays.equals(labels, pinLabels)) {
            doorCount = doors;
            pinLabels = labels;
            pinChoices.removeAllViews();
            for (int i = 0; i < labels.length; ++i) {
                final int index = i;
                TextView choice = skin.label(getContext(), 16, true);
                String tag = pinTag(index);
                skin.text(choice, tag.isEmpty() ? labels[index] : tag + ". " + labels[index], false);
                choice.setOnClickListener(v -> focusPin(index));
                pinChoices.addView(choice);
            }
            pinScroll.scrollTo(0, 0);
            pinScroll.setVisibility(labels.length == 0 ? GONE : VISIBLE);
        }
        updateButtons();
        chart.updateBounds();
    }

    private int kind(int index) { return pins[3 * index + 2]; }

    private String pinTag(int index) {
        if (index >= doorCount) {
            return pinLabels.length - doorCount > 1 ? Integer.toString(index - doorCount + 1) : "";
        }
        if (doorCount == 1) return "";
        return index < 26 ? Character.toString((char) ('A' + index)) : Integer.toString(index + 1);
    }

    private void focusPin(int index) {
        if (image == null || index >= pinLabels.length) return;
        viewport.zoom = Math.max(2, viewport.zoom);
        viewport.offsetX = pins[3 * index] + .5f - image.getWidth() / 2f;
        viewport.offsetY = pins[3 * index + 1] + .5f - image.getHeight() / 2f;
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
        enable(locateParty, hasPartyMarker() && viewport.zoom > 1);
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
                    if (hit >= 0) focusPin(hit);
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

        private float pinX(int i) { return bounds.left + (pins[3 * i] + .5f) * scale; }
        private float pinY(int i) { return bounds.top + (pins[3 * i + 1] + .5f) * scale; }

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
                boolean entry = kind(i) == ENTRANCE;
                // A lintel and two jambs, with the threshold on the event tile.
                paint.setColor(0xff10202a);
                canvas.drawRect(x - 5 * u, y - 8 * u, x + 5 * u, y + 2 * u, paint);
                paint.setColor(entry ? 0xff9cf3ae : 0xff83d9f3);
                canvas.drawRect(x - 4 * u, y - 7 * u, x + 4 * u, y + u, paint);
                paint.setColor(0xff10202a);
                canvas.drawRect(x - 2.75f * u, y - 5.5f * u, x + 2.75f * u, y + u, paint);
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
