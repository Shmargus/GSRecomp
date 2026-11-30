package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.drawable.ClipDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.view.Gravity;
import android.view.MotionEvent;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;

import java.util.Arrays;
import java.util.function.Consumer;

// The host owns the settings. A drag previews the percentage and commits
// on release. Accessibility progress actions commit without a touch gesture.
final class CompanionSettingsView extends CompanionScrollView {
    private static native void requestVolume(int percent);
    private static native void toggleMute();
    private static native void openSettingsMenu();
    private static native void setFieldPuzzleHints(boolean enabled);

    // Native command order in android_display.cpp.
    private enum Control { Fps, Sharp, Vsync, Mode, Aspect }
    private static native void requestDisplay(int control, int value);

    enum Page {
        Root, Display, AspectRatio;

        Page parent() {
            return this == AspectRatio ? Display : Root;
        }
    }

    static final class DisplayState {
        final boolean fps, sharp, sharpLocked, vsync, aspectEnabled, puzzleHints;
        final int mode, aspect;
        final String[] modes, aspects;

        DisplayState(boolean fps, boolean sharp, boolean sharpLocked, boolean vsync,
                     int mode, int aspect, boolean aspectEnabled, boolean puzzleHints, String[] modes, String[] aspects) {
            this.fps = fps;
            this.sharp = sharp;
            this.sharpLocked = sharpLocked;
            this.vsync = vsync;
            this.mode = mode;
            this.aspect = aspect;
            this.aspectEnabled = aspectEnabled;
            this.puzzleHints = puzzleHints;
            this.modes = modes;
            this.aspects = aspects;
        }
    }

    private final CompanionSkin skin;
    private final Consumer<Page> navigate;
    private Page page = Page.Root;
    private final LinearLayout audio, sizes, links, display, choices, header;
    private final LinearLayout sizeButtons;
    private final TextView heading, sizeHeading, aspect;
    private final CheckBox fps, sharp, vsync;
    private DisplayState state;
    private final TextView level;
    private final SeekBar slider;
    private final CheckBox mute, puzzleHints;
    private int appliedVolume = -1;
    private int sizeRowWidth;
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
        audio = column(c);
        rows.addView(audio);
        LinearLayout sound = new LinearLayout(c);
        sound.setGravity(Gravity.CENTER_VERTICAL);
        audio.addView(sound);
        level = skin.label(c, 20, false);
        sound.addView(level, new LinearLayout.LayoutParams(0, -2, 1));
        mute = checkbox(sound, skin.mute, () -> toggleMute());
        slider = new SeekBar(c);
        slider.setFocusable(false);
        slider.setContentDescription(skin.volume);
        // Match the Audio page's bordered track and silver rectangular handle.
        GradientDrawable rail = new GradientDrawable();
        rail.setColor(skin.palette[7]);
        rail.setStroke(CompanionSkin.dp(c, 1), skin.palette[12]);
        GradientDrawable fill = new GradientDrawable();
        fill.setColor(skin.palette[10]);
        LayerDrawable track = new LayerDrawable(new Drawable[]{rail,
                new ClipDrawable(fill, Gravity.LEFT, ClipDrawable.HORIZONTAL)});
        track.setId(1, android.R.id.progress);
        for (int i = 0; i < track.getNumberOfLayers(); i++) {
            track.setLayerHeight(i, CompanionSkin.dp(c, i == 0 ? 10 : 8));
            track.setLayerGravity(i, Gravity.CENTER_VERTICAL | Gravity.FILL_HORIZONTAL);
        }
        slider.setProgressDrawable(track);
        GradientDrawable thumb = new GradientDrawable();
        thumb.setSize(CompanionSkin.dp(c, 18), CompanionSkin.dp(c, 20));
        thumb.setColor(skin.palette[12]);
        slider.setThumb(thumb);
        slider.setSplitTrack(false);
        audio.addView(slider, -1, target);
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

        sizes = new LinearLayout(c) {
            @Override protected void onMeasure(int widthSpec, int heightSpec) {
                boolean across = sizeRowWidth <= MeasureSpec.getSize(widthSpec);
                // A stacked list can put the active size below the fold.
                String title = skin.viewSize;
                if (!across && state != null && state.modes.length > 0)
                    title += "  " + state.modes[state.mode];
                if (!title.contentEquals(sizeHeading.getText())) skin.text(sizeHeading, title, false);
                sizeButtons.setOrientation(across ? HORIZONTAL : VERTICAL);
                for (int i = 0; i < sizeButtons.getChildCount(); i++) {
                    LayoutParams cell = (LayoutParams) sizeButtons.getChildAt(i).getLayoutParams();
                    cell.width = across ? LayoutParams.WRAP_CONTENT : LayoutParams.MATCH_PARENT;
                    cell.weight = across ? 1 : 0;
                }
                super.onMeasure(widthSpec, heightSpec);
            }
        };
        sizes.setOrientation(LinearLayout.VERTICAL);
        sizes.setPadding(0, inset, 0, inset);
        rows.addView(sizes);
        sizeHeading = skin.label(c, 20, false);
        sizeHeading.setAccessibilityHeading(true);
        sizes.addView(sizeHeading);
        sizeButtons = new LinearLayout(c);
        sizeButtons.setBaselineAligned(false);
        sizes.addView(sizeButtons, -1, -2);
        links = column(c);
        rows.addView(links);
        puzzleHints = checkbox(links, skin.fieldPuzzleHints, this::savePuzzleHints);
        button(links, skin.display, () -> navigate.accept(Page.Display));
        button(links, skin.settingsMenu, CompanionSettingsView::openSettingsMenu);
        display = column(c);
        rows.addView(display);
        aspect = button(display, skin.aspectRatio, () -> navigate.accept(Page.AspectRatio));
        button(display, skin.companionScreen, chooseScreen);
        fps = checkbox(display, skin.showFps, () -> requestDisplay(Control.Fps.ordinal(), 0));
        sharp = checkbox(display, skin.sharpPixels, () -> requestDisplay(Control.Sharp.ordinal(), 0));
        vsync = checkbox(display, skin.vsync, () -> requestDisplay(Control.Vsync.ordinal(), 0));
        choices = column(c);
        rows.addView(choices);
        page(Page.Root);
    }

    private void savePuzzleHints() {
        setFieldPuzzleHints(puzzleHints.isChecked());
    }

    private static LinearLayout column(Context c) {
        LinearLayout result = new LinearLayout(c);
        result.setOrientation(LinearLayout.VERTICAL);
        return result;
    }

    private TextView button(LinearLayout row, String label, Runnable action) {
        TextView button = skin.label(getContext(), 18, true);
        skin.text(button, label, false);
        onTap(button, v -> action.run());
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
        onTap(box, v -> action.run());
        row.addView(box);
        return box;
    }

    void page(Page next) {
        page = next;
        cancelTap();
        header.setVisibility(page == Page.Root ? GONE : VISIBLE);
        audio.setVisibility(page == Page.Root ? VISIBLE : GONE);
        links.setVisibility(page == Page.Root ? VISIBLE : GONE);
        display.setVisibility(page == Page.Display ? VISIBLE : GONE);
        choices.setVisibility(page == Page.AspectRatio ? VISIBLE : GONE);
        skin.text(heading, page == Page.Display ? skin.display : skin.aspectRatio, false);
        showDisplay(state);
        scrollTo(0, 0);
    }

    private static void enabled(TextView control, boolean enabled) {
        control.setEnabled(enabled);
        control.setAlpha(enabled ? 1f : .5f);
    }

    private void showSizes(DisplayState value) {
        String[] modes = value == null ? null : value.modes;
        sizes.setVisibility(modes != null && modes.length > 0 && page != Page.AspectRatio ? VISIBLE : GONE);
        if (modes == null) {
            sizeButtons.removeAllViews();
            return;
        }
        if (!Arrays.equals(state == null ? null : state.modes, modes)) {
            sizeButtons.removeAllViews();
            sizeRowWidth = 0;
            for (int i = 0; i < modes.length; i++) {
                final int index = i;
                TextView choice = button(sizeButtons, modes[i], () -> requestDisplay(Control.Mode.ordinal(), index));
                choice.setMinWidth(CompanionSkin.dp(getContext(), 48));
                choice.measure(MeasureSpec.UNSPECIFIED, MeasureSpec.UNSPECIFIED);
                sizeRowWidth += choice.getMeasuredWidth();
            }
        }
        for (int i = 0; i < modes.length; i++) {
            TextView choice = (TextView) sizeButtons.getChildAt(i);
            boolean selected = i == value.mode;
            if (choice.isSelected() != selected) {
                choice.setSelected(selected);
                skin.text(choice, modes[i], selected);
            }
        }
    }

    void showDisplay(DisplayState value) {
        enabled(puzzleHints, value != null);
        if (value != null) puzzleHints.setChecked(value.puzzleHints);
        showSizes(value);
        // The selected button can change without resizing. Remeasure the
        // heading too so a stacked list always names the current mode.
        if (value != null && state != null && state.mode != value.mode) sizes.requestLayout();
        state = value;
        if (page == Page.Display) {
            enabled(fps, value != null);
            enabled(vsync, value != null);
            enabled(sharp, value != null && !value.sharpLocked);
            enabled(aspect, value != null && value.aspectEnabled);
            if (value == null) return;
            fps.setChecked(value.fps);
            sharp.setChecked(value.sharp);
            vsync.setChecked(value.vsync);
            skin.text(aspect, skin.aspectRatio + "  " + value.aspects[value.aspect], false);
        } else if (page == Page.AspectRatio) {
            choices.removeAllViews();
            if (value == null) return;
            String[] labels = value.aspects;
            for (int i = 0; i < labels.length; i++) {
                final int index = i;
                TextView choice = button(choices, labels[i], () -> {
                    requestDisplay(Control.Aspect.ordinal(), index);
                    navigate.accept(Page.Display);
                });
                boolean selected = i == value.aspect;
                choice.setSelected(selected);
                skin.text(choice, labels[i], selected);
                enabled(choice, value.aspectEnabled);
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
