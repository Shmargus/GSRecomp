package io.github.shmargus.gsrecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ScaleGestureDetector;
import android.view.View;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.Arrays;

final class CompanionMapView extends LinearLayout {
    private static final float MAX_ZOOM = 8;

    // The activity retains the inspected point in chart pixels across display changes.
    static final class Viewport {
        float zoom = 1;
        float offsetX, offsetY;

        int location;
        boolean framedEntrances;

        void enter(int key) {
            if (location == key) return;
            location = key;
            framedEntrances = false;
            zoom = 1;
            offsetX = offsetY = 0;
        }
    }

    static final class JunctionMenu {
        final String caption;
        final int[] actions;
        final String[] labels, chambers;
        final int[] destinations, walk;
        final short[] pictures;

        JunctionMenu(String caption, int[] actions, String[] labels, String[] chambers, int[] destinations, short[] pictures, int[] walk) {
            this.caption = caption;
            this.actions = actions;
            this.labels = labels;
            this.chambers = chambers;
            this.destinations = destinations;
            this.pictures = pictures;
            this.walk = walk;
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
    private static final int CHEST = 0, ENTRANCE = 2, CROSSED = 3, CROSSED_ENTRANCE = 4, WORLD_ENTRANCE = 5;
    private static final int GUIDE_PIN = 8, CHEST_BEARING = 16, GUIDED_EXIT = 32, PIN_KIND_MASK = GUIDE_PIN - 1;
    private int doorCount, location, guidePin = -1;
    private boolean padBrowsing;
    private int selectedChoice = -1;
    private int axisDirection;
    private final TextView browse, junctionButton, chestButton, unexploredButton, serviceButton, caption;
    private final ScrollView junctionScroll;
    private final LinearLayout guidance, guideButtons, junctionChoices, routes;
    private int[] actionIds = {}, walk = {};
    private String[] actionLabels = {}, chambers = {};
    private int[] chamberPins = {};
    private static final int PIN_FIELDS = 5;
    private static final int CURRENT_DESTINATION = 1, CHEST_DESTINATION = 2;
    private int currentDestination = -1;
    private short[] pickerPictures;
    private final ArrayList<View> pickerChoices = new ArrayList<>();
    private static final int OPEN_JUNCTIONS = -2, CLOSE_JUNCTIONS = -3, OPEN_CHESTS = -5, OPEN_UNEXPLORED = -6, OPEN_SERVICES = 3 << 16;
    static native void requestDoorway(int location, int route);
    private Bitmap image;
    private int markerX, markerY, markerFacing;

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

        guideButtons = new LinearLayout(context);
        caption = skin.label(context, 16, false);
        guidance = new LinearLayout(context) {
            @Override protected void onMeasure(int widthSpec, int heightSpec) {
                // Give multiple actions their own row when the labels or pad hints need it.
                int natural = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED);
                guideButtons.measure(natural, heightSpec);
                caption.measure(natural, heightSpec);
                boolean stack = (unexploredButton.getVisibility() == VISIBLE || chestButton.getVisibility() == VISIBLE || serviceButton.getVisibility() == VISIBLE) &&
                        caption.length() > 0 &&
                        caption.getMeasuredWidth() + guideButtons.getMeasuredWidth() > MeasureSpec.getSize(widthSpec);
                setOrientation(stack ? VERTICAL : HORIZONTAL);
                LayoutParams label = (LayoutParams) caption.getLayoutParams();
                label.width = stack ? LayoutParams.MATCH_PARENT : 0;
                label.weight = stack ? 0 : 1;
                super.onMeasure(widthSpec, heightSpec);
            }
        };
        guidance.setGravity(Gravity.CENTER_VERTICAL);
        addView(guidance, -1, -2);
        caption.setPadding(inset, 0, 0, 0);
        guidance.addView(caption, new LayoutParams(0, -2, 1));
        HorizontalScrollView guideScroll = new HorizontalScrollView(context);
        guideScroll.addView(guideButtons);
        guidance.addView(guideScroll, new LayoutParams(-2, -2));
        junctionButton = skin.label(context, 16, true);
        junctionButton.setOnClickListener(v -> {
            clearSelection();
            if (actionIds.length > 0) requestDoorway(location, actionIds[0]);
        });
        serviceButton = pickerButton();
        guideButtons.addView(junctionButton);
        chestButton = pickerButton();
        unexploredButton = pickerButton();
        guidance.setVisibility(GONE);
        junctionChoices = new LinearLayout(context);
        junctionChoices.setOrientation(VERTICAL);
        junctionScroll = new ScrollView(context);
        junctionScroll.addView(junctionChoices);
        junctionScroll.setVisibility(GONE);
        addView(junctionScroll, new LayoutParams(-1, 0, 1));
        chart = new Chart(context);
        locateParty = mapButton(header, "◎", "Center on party", v -> {
            if (isPreview()) { returnToParty(); return; }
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
        routes = new LinearLayout(context);
        browse = mapButton(routes, "R3", skin.browseDoorways, v -> toggleSelection());
        routes.addView(pinScroll, new LayoutParams(0, -2, 1));
        addView(routes, -1, -2);
    }

    private TextView pickerButton() {
        TextView button = skin.label(getContext(), 16, true);
        button.setOnClickListener(v -> { clearSelection(); requestDoorway(location, (int) button.getTag()); });
        guideButtons.addView(button);
        return button;
    }

    private TextView mapButton(LinearLayout header, String label, String description, OnClickListener action) {
        TextView button = skin.label(getContext(), 22, true);
        skin.text(button, label, false);
        button.setContentDescription(description);
        header.addView(button, CompanionSkin.dp(getContext(), 48), -2);
        button.setOnClickListener(action);
        return button;
    }

    void show(String name, int key, Bitmap art, int x, int y, int facing, int[] markers, String[] labels,
              JunctionMenu menu) {
        if (!name.contentEquals(area.getText())) skin.text(area, name, false);
        boolean changedRoom = key != location;
        boolean walked = !changedRoom && x >= 0 && markerX >= 0 && (x != markerX || y != markerY);
        boolean wasSelecting = padBrowsing;
        if (changedRoom || art == null) clearSelection();
        location = key;
        image = art;
        markerX = x;
        markerY = y;
        markerFacing = facing;
        pins = markers;
        int doors = 0;
        while (doors < labels.length && (kind(doors) & PIN_KIND_MASK) != CHEST) ++doors;
        boolean newChoices = changedRoom || doorCount != doors || !Arrays.equals(labels, pinLabels);
        if (newChoices) {
            doorCount = doors;
            pinLabels = labels;
            pinChoices.removeAllViews();
            for (int i = 0; i < labels.length; ++i) {
                final int index = i;
                TextView choice = skin.label(getContext(), 16, true);
                String tag = pinTag(index);
                skin.text(choice, tag.isEmpty() ? labels[index] : tag + ". " + labels[index], false);
                choice.setOnClickListener(v -> { clearSelection(); activatePin(index); });
                pinChoices.addView(choice);
            }
            pinScroll.scrollTo(0, 0);
            pinScroll.setVisibility(labels.length == 0 ? GONE : VISIBLE);
        }
        walk = menu.walk;
        browse.setVisibility(doorCount > 0 || menu.actions.length > 0 ? VISIBLE : GONE);
        if (!choosingJunction() && selectedChoice >= doorCount) clearSelection();
        if (changedRoom && isPreview() && wasSelecting) {
            padBrowsing = true;
            if (doorCount > 0) selectChoice(0);
        }
        if (newChoices) updateSelection();
        String locateLabel = isPreview() ? skin.liveMap : "◎";
        if (!locateLabel.contentEquals(locateParty.getText())) {
            skin.text(locateParty, locateLabel, false);
            locateParty.setContentDescription(isPreview() ? skin.liveMap : "Center on party");
            locateParty.setLayoutParams(new LayoutParams(isPreview() ? -2 : CompanionSkin.dp(getContext(), 48), -2));
        }
        boolean wasChoosing = choosingJunction();
        showJunctions(menu, changedRoom);
        int guided = -1;
        for (int i = 0; i < labels.length; ++i) {
            if ((kind(i) & GUIDE_PIN) != 0) guided = i;
        }
        if (guided >= 0 && (newChoices || wasChoosing || guided != guidePin) && !padBrowsing && !choosingJunction())
            reveal(pinChoices.getChildAt(guided));
        guidePin = guided;
        updateButtons();
        chart.updateBounds();
        boolean worldRoute = (location >>> 16) == 2 && walk.length >= 2;
        if (walked && (worldRoute || (guided >= 0 && (kind(guided) & PIN_KIND_MASK) == WORLD_ENTRANCE)))
            chart.keepPartyInView();
    }

    private void showJunctions(JunctionMenu menu, boolean changedRoom) {
        if (!menu.caption.contentEquals(caption.getText())) skin.text(caption, menu.caption, false);
        int[] actions = menu.actions;
        String[] choices = menu.labels;
        guidance.setVisibility(actions.length > 0 || !menu.caption.isEmpty() ? VISIBLE : GONE);
        if (!changedRoom && Arrays.equals(actions, actionIds) && Arrays.equals(choices, actionLabels) &&
                Arrays.equals(menu.chambers, chambers) && Arrays.equals(menu.destinations, chamberPins) &&
                menu.pictures == pickerPictures) return;
        boolean wasChoosing = choosingJunction();
        int focusedId = wasChoosing && selectedChoice >= 0 && selectedChoice + 1 < actionIds.length
                ? actionIds[selectedChoice + 1] : 0;
        actionIds = actions;
        actionLabels = choices;
        chambers = menu.chambers;
        chamberPins = menu.destinations;
        pickerPictures = menu.pictures;
        boolean choosing = choosingJunction();
        if (wasChoosing && !choosing) clearSelection();
        guideButtons.setVisibility(actions.length > 0 ? VISIBLE : GONE);
        if (actions.length > 0) {
            updateJunctionButton();
            junctionButton.setContentDescription(choices[0]);
        }
        junctionChoices.removeAllViews();
        pickerChoices.clear();
        int previousDestination = currentDestination;
        currentDestination = -1;
        ChamberPickerView chamber = null;
        for (int i = 1; choosing && i < choices.length; ++i) {
            final int id = actions[i];
            OnClickListener choose = v -> { clearSelection(); requestDoorway(location, id); };
            if (chamberPins.length > 0) {
                int offset = (i - 1) * PIN_FIELDS;
                int picture = chamberPins[offset];
                int flags = chamberPins[offset + 4];
                if (chamber == null || picture != chamberPins[offset - PIN_FIELDS]) {
                    chamber = new ChamberPickerView(getContext(), skin, menu.pictures, picture, chambers[picture],
                            (flags & CHEST_DESTINATION) != 0);
                    junctionChoices.addView(chamber, -1, -2);
                }
                boolean current = (flags & CURRENT_DESTINATION) != 0;
                if (current) currentDestination = i - 1;
                pickerChoices.add(chamber.addDestination(chamberPins[offset + 1], chamberPins[offset + 2],
                        chamberPins[offset + 3], current, choices[i], choose));
                continue;
            }
            TextView row = skin.label(getContext(), 18, true);
            skin.text(row, choices[i], false);
            final int w = 64, h = 48, start = (i - 1) * w * h;
            if (menu.pictures != null && start + w * h <= menu.pictures.length) {
                short[] tile = Arrays.copyOfRange(menu.pictures, start, start + w * h);
                Bitmap bitmap = Bitmap.createBitmap(CompanionSkin.colors(tile), w, h, Bitmap.Config.ARGB_8888);
                BitmapDrawable picture = new BitmapDrawable(getResources(), bitmap);
                picture.setFilterBitmap(false);
                picture.setBounds(0, 0, CompanionSkin.dp(getContext(), 96), CompanionSkin.dp(getContext(), 72));
                row.setCompoundDrawables(picture, null, null, null);
                row.setCompoundDrawablePadding(CompanionSkin.dp(getContext(), 12));
                row.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            }
            row.setOnClickListener(choose);
            pickerChoices.add(row);
            junctionChoices.addView(row, -1, -2);
        }
        if (!wasChoosing) junctionScroll.scrollTo(0, 0);
        if (choosing && padBrowsing) {
            selectedChoice = -1;
            for (int i = 1; i < actions.length; ++i)
                if (actions[i] == focusedId) selectedChoice = i - 1;
            if (choiceCount() > 0) selectChoice(selectedChoice >= 0 ? selectedChoice : Math.max(0, currentDestination));
        } else if (currentDestination >= 0 && previousDestination < 0) {
            revealChoice(currentDestination);
        }
        junctionScroll.setVisibility(choosing ? VISIBLE : GONE);
        chart.setVisibility(choosing ? GONE : VISIBLE);
        routes.setVisibility(choosing ? GONE : VISIBLE);
        for (View button : new View[]{locateParty, zoomIn, zoomOut})
            button.setVisibility(choosing ? GONE : VISIBLE);
    }

    private boolean choosingJunction() {
        return isPicker(actionIds);
    }

    static boolean isPicker(int[] actions) {
        return actions.length > 0 && actions[0] == CLOSE_JUNCTIONS;
    }

    private void updatePickerButton(TextView button, int action, String shortcut) {
        for (int i = 1; i < actionIds.length && !choosingJunction(); ++i) {
            int id = actionIds[i];
            if (id != action) continue;
            button.setTag(id);
            String label = actionLabels[i];
            String text = padBrowsing ? shortcut + " · " + label : label;
            if (!text.contentEquals(button.getText())) skin.text(button, text, false);
            button.setContentDescription(label);
            button.setVisibility(VISIBLE);
            return;
        }
        button.setVisibility(GONE);
    }

    private void updateJunctionButton() {
        if (actionLabels.length == 0) return;
        String text = (padBrowsing && !choosingJunction() ? "Y · " : "") + actionLabels[0];
        if (!text.contentEquals(junctionButton.getText())) skin.text(junctionButton, text, false);
        updatePickerButton(serviceButton, OPEN_SERVICES, "R1");
        updatePickerButton(chestButton, OPEN_CHESTS, "X");
        updatePickerButton(unexploredButton, OPEN_UNEXPLORED, "L1");
    }

    private int choiceCount() { return choosingJunction() ? pickerChoices.size() : doorCount; }

    private boolean isPreview() { return location < 0 && image != null; }

    private void returnToParty() {
        clearSelection();
        if (choosingJunction()) requestDoorway(location, CLOSE_JUNCTIONS);
        else if (isPreview()) requestDoorway(location, 0);
    }

    private void toggleSelection() {
        if (padBrowsing) returnToParty();
        else if (choiceCount() > 0) selectChoice(Math.max(0, currentDestination));
        else if (actionIds.length > 0) {
            padBrowsing = true;
            updateSelection();
        }
    }

    private void selectChoice(int index) {
        padBrowsing = true;
        selectedChoice = index;
        updateSelection();
        revealChoice(index);
    }

    private void revealChoice(int index) {
        View target = choosingJunction() ? pickerChoices.get(index) : pinChoices.getChildAt(index);
        if (chamberPins.length > 0) {
            ChamberPickerView room = (ChamberPickerView) junctionChoices.getChildAt(chamberPins[index * PIN_FIELDS]);
            room.revealDestination(target, junctionScroll);
        } else reveal(target);
    }

    private void reveal(View row) {
        row.post(() -> row.requestRectangleOnScreen(new Rect(0, 0, row.getWidth(), row.getHeight()), true));
    }

    void clearSelection() {
        axisDirection = 0;
        if (!padBrowsing) return;
        padBrowsing = false;
        selectedChoice = -1;
        updateSelection();
    }

    private void updateSelection() {
        updateJunctionButton();
        browse.setSelected(padBrowsing);
        for (int i = 0; i < pickerChoices.size(); ++i)
            pickerChoices.get(i).setSelected(i == selectedChoice);
        for (int i = 0; i < pinChoices.getChildCount(); ++i)
            pinChoices.getChildAt(i).setSelected(i == selectedChoice);
        chart.invalidate();
    }

    private void moveChoice(int direction, boolean vertical) {
        int count = choiceCount();
        if (count == 0) return;
        if (chamberPins.length == 0 || selectedChoice < 0) {
            selectChoice((selectedChoice + direction + count) % count);
            return;
        }
        int picture = chamberPins[selectedChoice * PIN_FIELDS];
        int first = selectedChoice, end = first + 1;
        while (first > 0 && chamberPins[(first - 1) * PIN_FIELDS] == picture) --first;
        while (end < count && chamberPins[end * PIN_FIELDS] == picture) ++end;
        if (vertical) {
            if (chambers.length == 1) return;
            int next = direction > 0 ? end % count : (first + count - 1) % count;
            while (next > 0 && chamberPins[(next - 1) * PIN_FIELDS] == chamberPins[next * PIN_FIELDS]) --next;
            selectChoice(next);
        } else {
            int size = end - first;
            selectChoice(first + (selectedChoice - first + direction + size) % size);
        }
    }

    boolean controllerKey(int key) {
        int count = choiceCount();
        if (key == KeyEvent.KEYCODE_BUTTON_THUMBR && (count > 0 || actionIds.length > 0 || isPreview())) {
            if (count == 0 && (isPreview() || choosingJunction())) returnToParty();
            else toggleSelection();
            return true;
        }
        if (!padBrowsing) return false;
        switch (key) {
        case KeyEvent.KEYCODE_BUTTON_R1:
            if (choosingJunction()) return false;
            for (int action : actionIds) {
                if (action == OPEN_SERVICES) {
                    requestDoorway(location, action);
                    return true;
                }
            }
            return false;
        case KeyEvent.KEYCODE_BUTTON_L1:
            if (!unexploredButton.isShown()) return false;
            requestDoorway(location, OPEN_UNEXPLORED);
            return true;
        case KeyEvent.KEYCODE_BUTTON_X:
            if (!chestButton.isShown()) return false;
            requestDoorway(location, OPEN_CHESTS);
            return true;
        case KeyEvent.KEYCODE_BUTTON_Y:
            if (actionIds.length == 0) return false;
            requestDoorway(location, actionIds[0]);
            if (!choosingJunction() && actionIds[0] != OPEN_JUNCTIONS && actionIds[0] != OPEN_SERVICES) clearSelection();
            return true;
        case KeyEvent.KEYCODE_DPAD_LEFT: case KeyEvent.KEYCODE_DPAD_UP:
            moveChoice(-1, key == KeyEvent.KEYCODE_DPAD_UP);
            return true;
        case KeyEvent.KEYCODE_DPAD_RIGHT: case KeyEvent.KEYCODE_DPAD_DOWN:
            moveChoice(1, key == KeyEvent.KEYCODE_DPAD_DOWN);
            return true;
        case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_DPAD_CENTER:
            if (choosingJunction() && selectedChoice >= 0) {
                requestDoorway(location, actionIds[1 + selectedChoice]);
                clearSelection();
            } else if (selectedChoice >= 0) activatePin(selectedChoice);
            else returnToParty();
            return true;
        case KeyEvent.KEYCODE_BUTTON_B:
            returnToParty();
            return true;
        default: return false;
        }
    }

    boolean controllerMotion(MotionEvent event) {
        if (!padBrowsing) return false;
        float x = event.getAxisValue(MotionEvent.AXIS_HAT_X), y = event.getAxisValue(MotionEvent.AXIS_HAT_Y);
        if (x == 0 && y == 0) {
            x = event.getAxisValue(MotionEvent.AXIS_X);
            y = event.getAxisValue(MotionEvent.AXIS_Y);
        }
        boolean vertical = Math.abs(y) > Math.abs(x);
        float axis = vertical ? y : x;
        int direction = axis > .55f ? 1 : axis < -.55f ? -1 : 0;
        int held = vertical && chamberPins.length > 0 ? 2 * direction : direction;
        if (held != axisDirection && direction != 0) moveChoice(direction, vertical);
        axisDirection = held;
        // SDL may have received a held axis before the player pressed R3.
        // Let its release reach the game while the doorway list has focus.
        return x != 0 || y != 0;
    }

    private int kind(int index) { return pins[4 * index + 2]; }

    private String pinTag(int index) {
        if (index >= doorCount) {
            return pinLabels.length - doorCount > 1 ? Integer.toString(index - doorCount + 1) : "";
        }
        if (doorCount == 1) return "";
        return index < 26 ? Character.toString((char) ('A' + index)) : Integer.toString(index + 1);
    }

    private void activatePin(int index) {
        if (image == null || index >= pinLabels.length) return;
        if ((kind(index) & PIN_KIND_MASK) == WORLD_ENTRANCE) clearSelection();
        requestDoorway(location, pins[4 * index + 3]);
        if (index < doorCount) return;
        chart.focusChest(index);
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
        enable(locateParty, isPreview() || (hasPartyMarker() && viewport.zoom > 1));
        enable(zoomOut, image != null && viewport.zoom > 1);
        enable(zoomIn, image != null && viewport.zoom < MAX_ZOOM);
    }

    private void enable(TextView button, boolean enabled) {
        button.setEnabled(enabled);
        button.setAlpha(enabled ? 1f : .4f);
    }

    private final class Chart extends View {
        private static final int CHEST_TIP_DP = 22;
        private final RectF bounds = new RectF();
        private final RectF visibleMap = new RectF();
        private final Paint paint = new Paint();
        private final Path heading = new Path();
        private final Path routeTick = new Path(), street = new Path();
        private final GestureDetector drag;
        private final ScaleGestureDetector pinch;
        private float fit, scale;

        Chart(Context context) {
            super(context);
            paint.setFilterBitmap(false);
            heading.moveTo(12, 0);
            heading.lineTo(-8, -8);
            heading.lineTo(-4, 0);
            heading.lineTo(-8, 8);
            heading.close();
            routeTick.moveTo(0, 0);
            routeTick.lineTo(-7, -4.5f);
            routeTick.lineTo(-7, 4.5f);
            routeTick.close();
            drag = new GestureDetector(context, new GestureDetector.SimpleOnGestureListener() {
                @Override public boolean onDown(MotionEvent event) { return true; }

                @Override public boolean onSingleTapUp(MotionEvent event) {
                    float nearest = CompanionSkin.dp(context, 24);
                    int hit = -1;
                    int hiddenExit = offscreenExit();
                    for (int i = 0; i < pinLabels.length; ++i) {
                        if (i == hiddenExit) continue;
                        float distance = (float) Math.hypot(pinX(i) - event.getX(), pinY(i) - event.getY());
                        if (distance < nearest) {
                            nearest = distance;
                            hit = i;
                        }
                    }
                    if (hit >= 0) { clearSelection(); activatePin(hit); }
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

        void focusChest(int index) {
            viewport.zoom = Math.max(2, viewport.zoom);
            float x = pins[4 * index], y = pins[4 * index + 1];
            if (hasPartyMarker() && fit > 0) {
                // Keep the party and its chest bearing visible when centering on the chest.
                float margin = CompanionSkin.dp(getContext(), CHEST_TIP_DP + 1);
                float zoomScale = fit * viewport.zoom;
                float halfW = Math.max(0, getWidth() / 2f - margin) / zoomScale;
                float halfH = Math.max(0, getHeight() / 2f - margin) / zoomScale;
                x = Math.max(markerX - halfW, Math.min(x, markerX + halfW));
                y = Math.max(markerY - halfH, Math.min(y, markerY + halfH));
            }
            viewport.offsetX = x + .5f - image.getWidth() / 2f;
            viewport.offsetY = y + .5f - image.getHeight() / 2f;
            updateBounds();
            updateButtons();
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

        private void keepPartyInView() {
            if (scale <= 0 || viewport.zoom <= 1) return;
            float x = chartX(markerX), y = chartY(markerY);
            float dx = x - Math.max(getWidth() * .15f, Math.min(x, getWidth() * .85f));
            float dy = y - Math.max(getHeight() * .15f, Math.min(y, getHeight() * .85f));
            if (dx == 0 && dy == 0) return;
            viewport.offsetX += dx / scale;
            viewport.offsetY += dy / scale;
            updateBounds();
        }

        private float clampOffset(float offset, float size, int available) {
            float limit = Math.max(0, (size - available) / (2 * scale));
            return Math.max(-limit, Math.min(limit, offset));
        }

        @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
            updateBounds();
        }

        // Start with the party and nearby destinations in view. Leave
        // subsequent zooming and panning to the player, including after battle.
        private void frameEntrances(int width, int height) {
            if (viewport.framedEntrances || !hasPartyMarker() || doorCount == 0 ||
                    (kind(0) & PIN_KIND_MASK) != WORLD_ENTRANCE) return;
            int left = markerX, right = markerX, top = markerY, bottom = markerY;
            for (int i = 0; i < doorCount; ++i) {
                left = Math.min(left, pins[4 * i]);
                right = Math.max(right, pins[4 * i]);
                top = Math.min(top, pins[4 * i + 1]);
                bottom = Math.max(bottom, pins[4 * i + 1]);
            }
            float spanX = width / ((right - left + 1) * fit);
            float spanY = height / ((bottom - top + 1) * fit);
            viewport.zoom = Math.max(1, Math.min(MAX_ZOOM, .7f * Math.min(spanX, spanY)));
            viewport.offsetX = (left + right + 1 - image.getWidth()) / 2f;
            viewport.offsetY = (top + bottom + 1 - image.getHeight()) / 2f;
            viewport.framedEntrances = true;
            updateButtons();
        }

        void updateBounds() {
            int w = getWidth(), h = getHeight();
            if (image == null || w == 0 || h == 0) {
                scale = 0;
                bounds.setEmpty();
            } else {
                fit = Math.min((float) w / image.getWidth(), (float) h / image.getHeight());
                frameEntrances(w, h);
                scale = fit * viewport.zoom;
                float width = image.getWidth() * scale, height = image.getHeight() * scale;
                viewport.offsetX = clampOffset(viewport.offsetX, width, w);
                viewport.offsetY = clampOffset(viewport.offsetY, height, h);
                float left = (w - width) / 2 - viewport.offsetX * scale;
                float top = (h - height) / 2 - viewport.offsetY * scale;
                bounds.set(left, top, left + width, top + height);
            }
            visibleMap.set(bounds);
            visibleMap.intersect(0, 0, w, h);
            invalidate();
        }

        private float chartX(int x) { return bounds.left + (x + .5f) * scale; }
        private float chartY(int y) { return bounds.top + (y + .5f) * scale; }

        private int offscreenExit() {
            if (guidePin < 0 || (kind(guidePin) & GUIDED_EXIT) == 0) return -1;
            return visibleMap.contains(chartX(pins[4 * guidePin]), chartY(pins[4 * guidePin + 1])) ? -1 : guidePin;
        }

        // Keep a visible edge doorway's letter and selection ring inside the
        // touch surface. Hit testing uses the same center as the drawing.
        private float pinX(int i) {
            float x = chartX(pins[4 * i]);
            if (i >= doorCount || x < 0 || x >= getWidth()) return x;
            float margin = 6 * CompanionSkin.dp(getContext(), 2);
            return Math.max(margin, Math.min(x, getWidth() - margin));
        }

        private float pinY(int i) {
            float y = chartY(pins[4 * i + 1]);
            if (i >= doorCount || y < 0 || y >= getHeight()) return y;
            float unit = CompanionSkin.dp(getContext(), 2);
            return Math.max(9 * unit, Math.min(y, getHeight() - 3 * unit));
        }

        private void drawChests(Canvas canvas) {
            float u = CompanionSkin.dp(getContext(), 2);
            for (int i = doorCount; i < pinLabels.length; ++i) {
                float x = pinX(i), y = pinY(i);
                if ((kind(i) & GUIDE_PIN) != 0) {
                    paint.setColor(0xff402218);
                    canvas.drawCircle(x, y, 9 * u, paint);
                    paint.setColor(0xffffbf47);
                    canvas.drawCircle(x, y, 8 * u, paint);
                }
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

        private void drawDoorways(Canvas canvas, int hiddenExit) {
            float u = CompanionSkin.dp(getContext(), 2);
            for (int i = 0; i < doorCount; ++i) {
                if (i == hiddenExit) continue;
                float x = pinX(i), y = pinY(i);
                boolean exit = (kind(i) & GUIDED_EXIT) != 0;
                if (i == guidePin && !exit) {
                    paint.setColor(0xff402218);
                    canvas.drawCircle(x, y - 3 * u, 8 * u, paint);
                    paint.setColor(0xffffbf47);
                    canvas.drawCircle(x, y - 3 * u, 7 * u, paint);
                }
                if (i == selectedChoice) {
                    paint.setColor(0xffffdd74);
                    canvas.drawRect(x - 6 * u, y - 9 * u, x + 6 * u, y + 3 * u, paint);
                }
                int kind = kind(i) & PIN_KIND_MASK;
                boolean entry = kind == ENTRANCE || kind == CROSSED_ENTRANCE;
                boolean crossed = kind == CROSSED || kind == CROSSED_ENTRANCE;
                // A lintel and two jambs, with the threshold on the event tile.
                paint.setColor(0xff10202a);
                canvas.drawRect(x - 5 * u, y - 8 * u, x + 5 * u, y + 2 * u, paint);
                paint.setColor(exit ? skin.palette[13] : entry ? 0xff9cf3ae : crossed ? 0xffccbddc : 0xff83d9f3);
                canvas.drawRect(x - 4 * u, y - 7 * u, x + 4 * u, y + u, paint);
                paint.setColor(0xff10202a);
                canvas.drawRect(x - 2.75f * u, y - 5.5f * u, x + 2.75f * u, y + u, paint);
                if (crossed) {
                    // Close the sill, with a tick beside the letter.
                    paint.setColor(0xffffffff);
                    canvas.drawRect(x - 4 * u, y, x + 4 * u, y + u, paint);
                    paint.setStrokeWidth(1.3f * u);
                    canvas.drawLine(x + u, y - 7 * u, x + 2.5f * u, y - 5.5f * u, paint);
                    canvas.drawLine(x + 2.5f * u, y - 5.5f * u, x + 5.5f * u, y - 8.5f * u, paint);
                }
                String tag = pinTag(i);
                if (!tag.isEmpty()) {
                    paint.setColor(0xffffffff);
                    paint.setTextSize(5.5f * u);
                    paint.setTextAlign(Paint.Align.CENTER);
                    canvas.drawText(tag, x, y - u / 2, paint);
                }
            }
        }

        private void drawChestBearing(Canvas canvas, float density) {
            if (guidePin < 0 || (kind(guidePin) & CHEST_BEARING) == 0) return;
            // Use the chart positions even when zoom clips the target or its icon is inset.
            int dx = pins[4 * guidePin] - markerX, dy = pins[4 * guidePin + 1] - markerY;
            if (dx == 0 && dy == 0) return;
            canvas.rotate((float) Math.toDegrees(Math.atan2(dy, dx)));
            // Draw closer to the party on the final steps.
            float distanceDp = (float) Math.hypot(dx, dy) * scale / density;
            canvas.translate(Math.max(12, Math.min(CHEST_TIP_DP, distanceDp / 2)), 0);
            drawMarker(canvas, routeTick, skin.palette[13]); // Window red
        }

        private void drawEdgeArrow(Canvas canvas, int exit, float density) {
            float cx = visibleMap.centerX(), cy = visibleMap.centerY();
            float dx = chartX(pins[4 * exit]) - cx, dy = chartY(pins[4 * exit + 1]) - cy;
            // Intersect the ray from the visible map's center with its inset edge.
            // The 12 dp arrow and its outline stay on the chart even near a corner.
            float inset = 14 * density;
            float halfW = Math.max(0, visibleMap.width() / 2 - inset);
            float halfH = Math.max(0, visibleMap.height() / 2 - inset);
            float t = Math.min(dx == 0 ? Float.POSITIVE_INFINITY : halfW / Math.abs(dx),
                               dy == 0 ? Float.POSITIVE_INFINITY : halfH / Math.abs(dy));
            canvas.save();
            canvas.translate(cx + t * dx, cy + t * dy);
            canvas.rotate((float) Math.toDegrees(Math.atan2(dy, dx)));
            canvas.scale(density, density);
            drawMarker(canvas, heading, skin.palette[13]);
            canvas.restore();
        }

        private void drawMarker(Canvas canvas, Path shape, int fill) {
            paint.setStyle(Paint.Style.FILL_AND_STROKE);
            paint.setStrokeJoin(Paint.Join.ROUND);
            paint.setStrokeWidth(2);
            paint.setColor(skin.palette[3]);
            canvas.drawPath(shape, paint);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(fill);
            canvas.drawPath(shape, paint);
        }

        @Override protected void onDraw(Canvas canvas) {
            if (bounds.isEmpty()) return;
            paint.setColor(0xffffffff);
            canvas.drawBitmap(image, null, bounds, paint);
            if (walk.length >= 4) {
                street.rewind();
                street.moveTo(chartX(walk[0]), chartY(walk[1]));
                for (int i = 2; i < walk.length; i += 2) street.lineTo(chartX(walk[i]), chartY(walk[i + 1]));
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeJoin(Paint.Join.ROUND);
                paint.setStrokeWidth(CompanionSkin.dp(getContext(), 5));
                paint.setColor(0xff402218);
                canvas.drawPath(street, paint);
                paint.setStrokeWidth(CompanionSkin.dp(getContext(), 3));
                paint.setColor(0xffffc15a);
                canvas.drawPath(street, paint);
                paint.setStyle(Paint.Style.FILL);
            }
            if (walk.length >= 2 && (guidePin < 0 || (kind(guidePin) & GUIDED_EXIT) == 0)) {
                float x = chartX(walk[walk.length - 2]), y = chartY(walk[walk.length - 1]);
                paint.setColor(0xff402218);
                canvas.drawCircle(x, y, CompanionSkin.dp(getContext(), 6), paint);
                paint.setColor(0xffffc15a);
                canvas.drawCircle(x, y, CompanionSkin.dp(getContext(), 4), paint);
            }
            int hiddenExit = offscreenExit();
            drawDoorways(canvas, hiddenExit);
            drawChests(canvas);
            float density = getResources().getDisplayMetrics().density;
            if (hasPartyMarker()) {
                canvas.save();
                canvas.translate(chartX(markerX), chartY(markerY));
                canvas.scale(density, density);
                canvas.save();
                canvas.rotate(markerFacing * (360f / 65536));
                drawMarker(canvas, heading, skin.palette[1]);
                canvas.restore();
                drawChestBearing(canvas, density);
                canvas.restore();
            }
            if (hiddenExit >= 0) drawEdgeArrow(canvas, hiddenExit, density);
        }
    }
}
