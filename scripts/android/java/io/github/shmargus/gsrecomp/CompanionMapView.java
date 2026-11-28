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
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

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
    }

    private TextView mapButton(LinearLayout header, String label, String description, OnClickListener action) {
        TextView button = skin.label(getContext(), 22, true);
        skin.text(button, label, false);
        button.setContentDescription(description);
        header.addView(button, CompanionSkin.dp(getContext(), 48), -2);
        button.setOnClickListener(action);
        return button;
    }

    void show(String name, Bitmap art, int x, int y) {
        if (!name.contentEquals(area.getText())) skin.text(area, name, false);
        image = art;
        markerX = x;
        markerY = y;
        updateButtons();
        chart.updateBounds();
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

        @Override protected void onDraw(Canvas canvas) {
            if (bounds.isEmpty()) return;
            paint.setColor(0xffffffff);
            canvas.drawBitmap(image, null, bounds, paint);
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
