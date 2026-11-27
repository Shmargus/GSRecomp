package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.view.Gravity;
import android.view.MotionEvent;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;

import java.util.function.Consumer;

// The host owns the settings. A drag previews the percentage and commits
// on release. Accessibility progress actions commit without a touch gesture.
final class CompanionSettingsView extends ScrollView {
    private static native void requestVolume(int percent);
    private static native void toggleMute();

    // Native command order in android_display.cpp.
    private enum Control { Fps, Sharp, Vsync, Mode, Aspect }
    private static native void requestDisplay(int control, int value);

    enum Page {
        Root, Video, Display, ViewSize, AspectRatio;

        Page parent() {
            switch (this) {
                case ViewSize: case AspectRatio: return Display;
                case Display: return Video;
                default: return Root;
            }
        }
    }

    static final class DisplayState {
        final boolean fps, sharp, sharpLocked, vsync, aspectEnabled;
        final int mode, aspect;
        final String[] modes, aspects;

        DisplayState(boolean fps, boolean sharp, boolean sharpLocked, boolean vsync,
                     int mode, int aspect, boolean aspectEnabled, String[] modes, String[] aspects) {
            this.fps = fps;
            this.sharp = sharp;
            this.sharpLocked = sharpLocked;
            this.vsync = vsync;
            this.mode = mode;
            this.aspect = aspect;
            this.aspectEnabled = aspectEnabled;
            this.modes = modes;
            this.aspects = aspects;
        }
    }

    private final CompanionSkin skin;
    private final Consumer<Page> navigate;
    private Page page = Page.Root;
    private final LinearLayout home, video, display, choices, header;
    private final TextView heading, mode, aspect;
    private final CheckBox fps, sharp, vsync;
    private DisplayState state;
    private final TextView level;
    private final SeekBar slider;
    private final CheckBox mute;
    private int appliedVolume = -1;
    private boolean tracking, cancelled;

    CompanionSettingsView(Context c, CompanionSkin skin, Consumer<Page> navigate, Runnable chooseScreen) {
        super(c);
        this.skin = skin;
        this.navigate = navigate;
        LinearLayout rows = column(c);
        int inset = CompanionSkin.dp(c, 12);
        int target = CompanionSkin.dp(c, 48);
        rows.setPadding(inset, inset, inset, inset);
        addView(rows);

        header = new LinearLayout(c);
        rows.addView(header);
        button(header, skin.back, () -> navigate.accept(page.parent()));
        heading = skin.label(c, 20, false);
        heading.setAccessibilityHeading(true);
        header.addView(heading);
        home = column(c);
        rows.addView(home);
        level = skin.label(c, 20, false);
        home.addView(level, -1, -2);
        slider = new SeekBar(c);
        slider.setFocusable(false);
        slider.setContentDescription(skin.volume);
        // Match the Audio page's bordered track and silver rectangular handle.
        GradientDrawable rail = new GradientDrawable();
        rail.setColor(skin.palette[7]);
        rail.setStroke(CompanionSkin.dp(c, 1), skin.palette[12]);
        LayerDrawable track = new LayerDrawable(new Drawable[]{rail});
        track.setLayerHeight(0, CompanionSkin.dp(c, 8));
        track.setLayerGravity(0, Gravity.CENTER_VERTICAL | Gravity.FILL_HORIZONTAL);
        slider.setProgressDrawable(track);
        GradientDrawable thumb = new GradientDrawable();
        thumb.setSize(CompanionSkin.dp(c, 16), CompanionSkin.dp(c, 8));
        thumb.setColor(skin.palette[12]);
        slider.setThumb(thumb);
        slider.setSplitTrack(false);
        home.addView(slider, -1, target);
        slider.setOnTouchListener((v, event) -> {
            cancelled = event.getActionMasked() == MotionEvent.ACTION_CANCEL;
            return false;
        });
        slider.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onStartTrackingTouch(SeekBar bar) { tracking = true; }
            @Override public void onProgressChanged(SeekBar bar, int value, boolean fromUser) {
                showLevel(value);
                if (fromUser && !tracking) requestVolume(value);
            }
            @Override public void onStopTrackingTouch(SeekBar bar) {
                tracking = false;
                if (cancelled) bar.setProgress(appliedVolume);
                else requestVolume(bar.getProgress());
            }
        });

        mute = checkbox(home, skin.mute, () -> toggleMute());
        button(home, skin.video, () -> navigate.accept(Page.Video));
        video = column(c);
        rows.addView(video);
        button(video, skin.display, () -> navigate.accept(Page.Display));
        display = column(c);
        rows.addView(display);
        button(display, skin.companionScreen, chooseScreen);
        fps = checkbox(display, skin.showFps, () -> requestDisplay(Control.Fps.ordinal(), 0));
        sharp = checkbox(display, skin.sharpPixels, () -> requestDisplay(Control.Sharp.ordinal(), 0));
        vsync = checkbox(display, skin.vsync, () -> requestDisplay(Control.Vsync.ordinal(), 0));
        mode = button(display, skin.viewSize, () -> navigate.accept(Page.ViewSize));
        aspect = button(display, skin.aspectRatio, () -> navigate.accept(Page.AspectRatio));
        choices = column(c);
        rows.addView(choices);
        page(Page.Root);
    }

    private static LinearLayout column(Context c) {
        LinearLayout result = new LinearLayout(c);
        result.setOrientation(LinearLayout.VERTICAL);
        return result;
    }

    private TextView button(LinearLayout row, String label, Runnable action) {
        TextView button = skin.label(getContext(), 18, true);
        skin.text(button, label, false);
        button.setOnClickListener(v -> action.run());
        row.addView(button);
        return button;
    }

    private CheckBox checkbox(LinearLayout row, String label, Runnable action) {
        Context c = getContext();
        CheckBox box = new CheckBox(c);
        box.setFocusable(false);
        box.setTextSize(20);
        box.setTextColor(skin.palette[1]);
        box.setButtonTintList(ColorStateList.valueOf(skin.palette[1]));
        box.setMinimumHeight(CompanionSkin.dp(c, 48));
        int inset = CompanionSkin.dp(c, 12);
        box.setPadding(inset, 0, inset, 0);
        skin.text(box, label, false);
        box.setOnClickListener(v -> action.run());
        row.addView(box, -1, -2);
        return box;
    }

    void page(Page next) {
        page = next;
        header.setVisibility(page == Page.Root ? GONE : VISIBLE);
        home.setVisibility(page == Page.Root ? VISIBLE : GONE);
        video.setVisibility(page == Page.Video ? VISIBLE : GONE);
        display.setVisibility(page == Page.Display ? VISIBLE : GONE);
        choices.setVisibility(page == Page.ViewSize || page == Page.AspectRatio ? VISIBLE : GONE);
        switch (page) {
            case Video: skin.text(heading, skin.video, false); break;
            case Display: skin.text(heading, skin.display, false); break;
            case ViewSize: skin.text(heading, skin.viewSize, false); break;
            case AspectRatio: skin.text(heading, skin.aspectRatio, false); break;
            default: break;
        }
        showDisplay(state);
        scrollTo(0, 0);
    }

    private static void enabled(TextView control, boolean enabled) {
        control.setEnabled(enabled);
        control.setAlpha(enabled ? 1f : .5f);
    }

    void showDisplay(DisplayState value) {
        state = value;
        if (page == Page.Display) {
            enabled(fps, value != null);
            enabled(vsync, value != null);
            enabled(sharp, value != null && !value.sharpLocked);
            enabled(aspect, value != null && value.aspectEnabled);
            mode.setVisibility(value != null && value.modes.length > 0 ? VISIBLE : GONE);
            if (value == null) return;
            fps.setChecked(value.fps);
            sharp.setChecked(value.sharp);
            vsync.setChecked(value.vsync);
            if (value.modes.length > 0)
                skin.text(mode, skin.viewSize + "  " + value.modes[value.mode], false);
            skin.text(aspect, skin.aspectRatio + "  " + value.aspects[value.aspect], false);
        } else if (page == Page.ViewSize || page == Page.AspectRatio) {
            choices.removeAllViews();
            if (value == null) return;
            boolean size = page == Page.ViewSize;
            String[] labels = size ? value.modes : value.aspects;
            for (int i = 0; i < labels.length; i++) {
                final int index = i;
                TextView choice = button(choices, labels[i], () -> {
                    requestDisplay((size ? Control.Mode : Control.Aspect).ordinal(), index);
                    navigate.accept(Page.Display);
                });
                boolean selected = i == (size ? value.mode : value.aspect);
                choice.setSelected(selected);
                skin.text(choice, labels[i], selected);
                enabled(choice, size || value.aspectEnabled);
            }
        }
    }

    private void showLevel(int value) {
        skin.text(level, skin.volume + "  " + value + "%", false);
    }

    void show(int volume, boolean muted, int maxVolume) {
        boolean ready = volume >= 0;
        slider.setEnabled(ready);
        mute.setEnabled(ready);
        if (!ready) return;
        slider.setMax(maxVolume);
        if (!tracking) {
            slider.setProgress(volume);
            if (appliedVolume < 0) showLevel(volume); // also covers an initial zero
        }
        appliedVolume = volume;
        mute.setChecked(muted);
    }
}
