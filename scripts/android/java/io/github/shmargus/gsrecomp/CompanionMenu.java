package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.Configuration;
import android.graphics.SurfaceTexture;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.TextureView;
import android.view.View;
import android.widget.FrameLayout;

// The SDL window keeps the controller. Only the stock menu's drawing surface
// and single-pointer gestures cross to the other display or hinge pane.
final class CompanionMenu extends FrameLayout implements TextureView.SurfaceTextureListener {
    static final class Target {
        final Surface surface;
        final int generation, width, height;
        final float density, fontScale;
        Target(Surface surface, int generation, int w, int h, Context context) {
            this.surface = surface;
            this.generation = generation;
            width = w;
            height = h;
            density = context.getResources().getDisplayMetrics().density;
            fontScale = context.getResources().getConfiguration().fontScale;
        }
    }

    // Both callbacks enqueue SDL events. The engine acquires the latest
    // target on its rendering thread, including after a pause or resize.
    private static native void notifyMenuEvent(int action, int generation, int x, int y);
    private static volatile Target current;
    private static int sequence;
    private final View content;
    private Target target;
    private Surface surface;
    private int pointer = -1;

    CompanionMenu(View content) {
        super(content.getContext());
        this.content = content;
        TextureView menu = new TextureView(getContext());
        menu.setSurfaceTextureListener(this);
        menu.setOnTouchListener((v, event) -> touch(event));
        addView(menu);
        addView(content);
    }

    static Target target() { return current; }

    void showMenu(int generation) {
        content.setVisibility(target != null && target.generation == generation ? INVISIBLE : VISIBLE);
    }

    private void publish(int width, int height) {
        pointer = -1;
        target = new Target(surface, ++sequence, width, height, getContext());
        current = target;
        notifyMenuEvent(-1, target.generation, 0, 0);
    }

    @Override public void onSurfaceTextureAvailable(SurfaceTexture texture, int width, int height) {
        surface = new Surface(texture);
        publish(width, height);
    }

    @Override public void onSurfaceTextureSizeChanged(SurfaceTexture texture, int width, int height) {
        publish(width, height);
    }

    @Override protected void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        if (surface != null) publish(getWidth(), getHeight());
    }

    @Override public boolean onSurfaceTextureDestroyed(SurfaceTexture texture) {
        if (current == target) {
            current = null;
            notifyMenuEvent(-1, 0, 0, 0);
        }
        surface.release();
        surface = null;
        target = null;
        showMenu(0);
        return true;
    }

    @Override public void onSurfaceTextureUpdated(SurfaceTexture texture) {}

    private boolean touch(MotionEvent event) {
        if (target == null || content.getVisibility() == VISIBLE) return true;
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) pointer = event.getPointerId(0);
        int index = event.findPointerIndex(pointer);
        if (index < 0) return true;
        if (action == MotionEvent.ACTION_POINTER_UP && index == event.getActionIndex())
            action = MotionEvent.ACTION_UP;
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE ||
                action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            notifyMenuEvent(action, target.generation, Math.round(event.getX(index)), Math.round(event.getY(index)));
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) pointer = -1;
        }
        return true;
    }
}
