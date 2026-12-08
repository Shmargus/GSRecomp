#include "collection_companion.h"
#include <jni.h>
#include <algorithm>
#include <cfloat>
#include <cstring>
#include <string>
#include "imgui.h"
#include "imgui_internal.h"
#include "../engine/src/runtime/touch_ui.h"

namespace collection_companion {
namespace {
// ImGui uses one item ID for a checkbox and its caption. Keep that ID stable
// when the companion gets narrower and the caption needs another line.
std::string wrap_setting(const char* label, float width) {
    ImFont* font = ImGui::GetFont();
    const float scale = ImGui::GetFontSize() / font->FontSize;
    const char* end = label + std::strlen(label);
    std::string result;
    for (const char* line = label; line < end;) {
        const char* next = font->CalcWordWrapPositionA(scale, line, end, std::max(1.0f, width));
        result.append(line, next);
        while (next < end && *next == ' ') ++next;
        if (next < end) result += '\n';
        line = next;
    }
    return result + "###" + label;
}

// The fitted list the form last came to rest for (adventure_open) and the frame it was last submitted open in;
// while that is this frame, the form ends with room to rest it.
ImGuiID adventure_landed = 0;
int adventure_listed = -1;
} // namespace

bool adventure_checkbox(const char* label, bool* value, bool fit) {
    if (!fit) return ImGui::Checkbox(label, value);
    const float width = ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                        ImGui::GetStyle().ItemInnerSpacing.x;
    return ImGui::Checkbox(wrap_setting(label, width).c_str(), value);
}

int adventure_tabs(const char* const titles[2], int chosen, float height) {
    const float tab_width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
    int pressed = -1;
    for (int game = 0; game < 2; ++game) {
        if (game) ImGui::SameLine();
        const std::string label = wrap_setting(titles[game], tab_width);
        if (ImGui::Selectable(label.c_str(), chosen == game, ImGuiSelectableFlags_DontClosePopups,
                              {tab_width, std::max(height, ImGui::CalcTextSize(label.c_str(), nullptr, true).y)}))
            chosen = pressed = game; // the next tab draws the new choice this frame, as before the move
    }
    return pressed;
}

bool adventure_open(const char* label, const char* value, bool fit) {
    // One ID in both layouts, so an open list survives the companion's arrival.
    const std::string id = std::string("###") + label;
    if (!fit) return ImGui::BeginCombo((label + id).c_str(), value);
    ImGuiWindow* child = ImGui::GetCurrentWindow();
    const float head = ImGui::GetCursorScreenPos().y;
    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    // If a resize puts this open choice outside the child's clip rectangle, keep
    // submitting it (else ImGui drops the list) and bring its anchor back into view.
    const float top = ImGui::GetCursorScreenPos().y;
    const ImGuiID list = ImHashStr("##ComboPopup", 0, ImGui::GetID(id.c_str()));
    const bool listed = ImGui::IsPopupOpen(list, 0);
    ImGuiContext& ui = *ImGui::GetCurrentContext();
    ui.ItemUnclipByLog = listed;
    gbarecomp::touch_ui::fit_list();
    const bool open = ImGui::BeginCombo(id.c_str(), value);
    ui.ItemUnclipByLog = false;
    // An opened (or displaced) list rests the form on whole lines: from its start when the
    // whole choice shows there, else with the choice's label line at the top.
    const ImRect& view = child->InnerClipRect;
    if (listed) adventure_listed = ImGui::GetFrameCount();
    if (!listed) {
        if (adventure_landed == list) adventure_landed = 0;
    } else if (adventure_landed != list || head < view.Min.y || top + ImGui::GetFrameHeight() > view.Max.y) {
        const float from_start = top + ImGui::GetFrameHeight() - view.Min.y + child->Scroll.y;
        ImGui::SetScrollY(child, from_start <= view.GetHeight() ? 0.0f : child->Scroll.y + head - view.Min.y);
        adventure_landed = list;
    }
    return open;
}
bool adventure_row(const char* label, bool chosen, float height) {
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, {ImGui::GetStyle().SelectableTextAlign.x, 0.5f});
    const bool picked = ImGui::Selectable(label, chosen, 0, {0, height});
    ImGui::PopStyleVar();
    return picked;
}

bool adventure_combo(const char* label, int* value, const char* const choices[], int count,
                     bool fit, float target) {
    if (!adventure_open(label, choices[*value], fit)) return false;
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i); // Row IDs as ImGui::Combo's, so a highlighted row survives the switch.
        const bool selected = *value == i;
        if (adventure_row(choices[i], selected, fit ? target : 0) && !selected) { // as ImGui::Combo: a change only
            *value = i;
            changed = true;
        }
        if (selected) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
    }
    ImGui::EndCombo();
    return changed;
}

void adventure_tail(bool fit) {
    // Room past the end while a list is open, so even the last choice's label can rest at the top
    // (none once the chooser is gone, e.g. its display left with the list open).
    if (adventure_listed != ImGui::GetFrameCount()) adventure_landed = 0;
    if (fit && adventure_landed)
        ImGui::Dummy({0, ImGui::GetCurrentWindow()->InnerClipRect.GetHeight()});
}
} // namespace collection_companion

// Whether the Settings form (run, "Settings") fits a companion pane of this size: two title tabs across; down, its
// heading, a scrollable row and Done, each a touch target or a line of its text at the pane's font scale.
extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_shmargus_gsrecomp_LauncherActivity_settingsFit(JNIEnv*, jclass, jint width_px, jint height_px,
                                                              jfloat density, jfloat font_scale) {
    using gbarecomp::touch_ui::kTextDp, gbarecomp::touch_ui::kTouchTargetDp;
    constexpr float kChromeDp = 64;  // the modal's margins (a quarter target each side), padding and spacing
    const float text = kTextDp * font_scale;
    const float row = std::max(kTouchTargetDp, text + 2 * ImGuiStyle().FramePadding.y);
    // Thresholds scaled to pixels, not pixels to dp: the order Java used, so a pane on the boundary decides the same.
    return width_px >= (2 * kTouchTargetDp + kChromeDp) * density &&
           height_px >= (text + 2 * row + kChromeDp) * density;
}
