package io.github.shmargus.gsrecomp;

import android.graphics.Color;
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
        Target(Surface surface, int generation, int w, int h, float density, float fontScale) {
            this.surface = surface;
            this.generation = generation;
            width = w;
            height = h;
            this.density = density;
            this.fontScale = fontScale;
        }
    }

    // Both callbacks enqueue SDL events. The engine acquires the latest
    // target on its rendering thread, including after a pause or resize.
    private static native void notifyMenuEvent(int action, int generation, int x, int y);
    private static volatile Target current;
    private static int sequence;
    private final View content;
    private final float density, fontScale; // The attachment's (CompanionActivity).
    private Target target;
    private Surface surface;
    private int pointer = -1;

    // A pane built while the menu is open shows it or nothing, never the content first.
    CompanionMenu(View content, float density, float fontScale, boolean menuOpen) {
        super(content.getContext());
        this.content = content;
        this.density = density;
        this.fontScale = fontScale;
        if (menuOpen) content.setVisibility(INVISIBLE);
        TextureView menu = new TextureView(getContext());
        menu.setSurfaceTextureListener(this);
        menu.setOnTouchListener((v, event) -> touch(event));
        addView(menu);
        addView(content);
        setBackgroundColor(Color.BLACK); // Blank, not the window theme, until the first frame.
    }

    static Target target() { return current; }

    // Any id but 0 means the menu is open (-1: no frame here yet, android_menu::show),
    // including a late one meant for the pane this one replaced.
    void showMenu(int generation) {
        content.setVisibility(generation != 0 ? INVISIBLE : VISIBLE);
    }

    // The collection waits briefly for a pane it asked for; none is coming.
    static void refuse() { notifyMenuEvent(-1, -1, 0, 0); }

    private void publish(int width, int height) {
        pointer = -1;
        target = new Target(surface, ++sequence, width, height, density, fontScale);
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
