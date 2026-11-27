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

// The host owns both settings. A drag previews the percentage and commits
// on release. Accessibility progress actions commit without a touch gesture.
final class CompanionSettingsView extends ScrollView {
    private static native void requestVolume(int percent);
    private static native void toggleMute();

    private final CompanionSkin skin;
    private final TextView level;
    private final SeekBar slider;
    private final CheckBox mute;
    private int appliedVolume = -1;
    private boolean tracking, cancelled;

    CompanionSettingsView(Context c, CompanionSkin skin) {
        super(c);
        this.skin = skin;
        LinearLayout rows = new LinearLayout(c);
        rows.setOrientation(LinearLayout.VERTICAL);
        int inset = CompanionSkin.dp(c, 12);
        int target = CompanionSkin.dp(c, 48);
        rows.setPadding(inset, inset, inset, inset);
        addView(rows);

        level = skin.label(c, 20, false);
        rows.addView(level, -1, -2);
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
        rows.addView(slider, -1, target);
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

        mute = new CheckBox(c);
        mute.setFocusable(false);
        mute.setTextSize(20);
        mute.setTextColor(skin.palette[1]);
        mute.setButtonTintList(ColorStateList.valueOf(skin.palette[1]));
        mute.setMinimumHeight(target);
        mute.setPadding(inset, 0, inset, 0);
        skin.text(mute, skin.mute, false);
        mute.setOnClickListener(v -> toggleMute());
        rows.addView(mute, -1, -2);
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
