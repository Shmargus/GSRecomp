package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Rect;
import android.view.View;

// Collection window. Runs in its own process (see GsrActivity).
public class LauncherActivity extends CompanionActivity {
    @Override
    protected String part() { return "launcher"; }

    @Override
    protected boolean canUsePane(Rect bounds) {
        // Two title targets across. Vertically the form needs its heading,
        // a scrollable target and Done, plus the modal margins and padding.
        float density = getResources().getDisplayMetrics().density;
        float text = 16 * getResources().getConfiguration().fontScale;
        float row = Math.max(48, text + 6);
        return bounds.width() >= (2 * 48 + 64) * density
                && bounds.height() >= (text + 2 * row + 64) * density;
    }

    @Override
    protected View createCompanionContent(Context context) { return new View(context); }

    @Override
    protected boolean onUnhandledMessage(int command, Object param) {
        if (command == COMMAND_USER + 2) {
            requestCompanion((Integer)param != 0);
            return true;
        }
        return super.onUnhandledMessage(command, param);
    }
}
