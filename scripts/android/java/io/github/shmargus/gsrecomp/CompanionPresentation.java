package io.github.shmargus.gsrecomp;

import android.app.Presentation;
import android.content.Context;
import android.graphics.drawable.ColorDrawable;
import android.os.Bundle;
import android.view.Display;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;

// The window on the second display, filled by CompanionView. It never takes
// key focus, so the controller keeps playing the game while the screen is
// touched. Android closes it by itself (cancels it) when the display goes away
// or changes size; GameActivity then looks again.
final class CompanionPresentation extends Presentation {
    private final CompanionView.Host host;

    CompanionPresentation(Context outer, Display display, CompanionView.Host host) {
        super(outer, display);
        this.host = host;
    }

    @Override
    @SuppressWarnings("deprecation")
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Window window = getWindow();
        window.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS);
        window.setBackgroundDrawable(new ColorDrawable(CompanionView.BACKGROUND));
        window.setLayout(WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT);
        CompanionView view = new CompanionView(getContext(), host);
        view.setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        setContentView(view);
    }
}
