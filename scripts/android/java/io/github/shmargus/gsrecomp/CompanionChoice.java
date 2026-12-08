package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.util.Log;
import android.view.Display;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;

// The player's choice of companion screen. The collection and each game run in
// their own process, so this file owns it and activities read it on resume.
final class CompanionChoice {
    enum Mode { Automatic, Single, Screen }

    static final CompanionChoice AUTOMATIC = new CompanionChoice(Mode.Automatic, "", Display.INVALID_DISPLAY, 0);
    static final CompanionChoice SINGLE = new CompanionChoice(Mode.Single, "", Display.INVALID_DISPLAY, 0);

    final Mode mode;
    // The name finds the screen again after it is reconnected. An ID lasts as long
    // as one attachment, and only tells apart attached screens that share a name.
    final String name;
    final int id;
    // The screen's role (CompanionActivity.Screens.OTHER or EXTERNAL), kept to label it while it is away.
    final int role;

    private CompanionChoice(Mode mode, String name, int id, int role) {
        this.mode = mode;
        this.name = name;
        this.id = id;
        this.role = role;
    }

    static CompanionChoice screen(Display display, int role) {
        return new CompanionChoice(Mode.Screen, display.getName(), display.getDisplayId(), role);
    }

    // The chosen screen if it is attached, whether or not it is on.
    Display find(Iterable<Display> attached) {
        Display found = null;
        if (mode != Mode.Screen) return null;
        for (Display display : attached) {
            if (display.getName().equals(name) && (found == null || display.getDisplayId() == id)) found = display;
        }
        return found;
    }

    private static Path file(Context context) {
        return new File(context.getFilesDir(), "companion-screen.txt").toPath();
    }

    // Returns the current choice when the file holds the same one, or nothing usable.
    static CompanionChoice load(Context context, CompanionChoice current) {
        try {
            String text = new String(Files.readAllBytes(file(context)), StandardCharsets.UTF_8);
            if (text.equals(current.text())) return current;
            String[] saved = text.split("\n", 4);
            switch (Mode.valueOf(saved[0])) {
                case Automatic: return AUTOMATIC;
                case Single: return SINGLE;
                default: return saved.length < 4 // saved before roles were kept: labelled Other while away
                        ? new CompanionChoice(Mode.Screen, saved[2], Integer.parseInt(saved[1]),
                                CompanionActivity.Screens.OTHER)
                        : new CompanionChoice(Mode.Screen, saved[3], Integer.parseInt(saved[1]),
                                Integer.parseInt(saved[2]));
            }
        } catch (NoSuchFileException e) {
            return current; // Nothing has been chosen yet.
        } catch (IOException | RuntimeException e) {
            Log.w(CompanionActivity.TAG, "Cannot read the companion screen choice", e);
            return current;
        }
    }

    boolean save(Context context) {
        Path file = file(context), part = file.resolveSibling(file.getFileName() + ".tmp");
        try {
            Files.write(part, text().getBytes(StandardCharsets.UTF_8));
            Files.move(part, file, StandardCopyOption.ATOMIC_MOVE);
            return true;
        } catch (IOException e) {
            Log.w(CompanionActivity.TAG, "Cannot save the companion screen choice", e);
            return false;
        }
    }

    private String text() { return mode + "\n" + id + "\n" + role + "\n" + name; }

    @Override public String toString() {
        return mode == Mode.Screen ? name + " (" + id + ")" : mode.toString();
    }
}
