#pragma once

//Scoped guards for Dear ImGUI, which automatically call the matching End/Pop function:
//
//    IMGUI_with_Child("Box", ImVec2(0, 0), ImGuiChildFlags_Borders)
//    {
//        IMGUI_set_ItemWidth(80);
//        ImGui::SliderFloat("Density", &density, 0, 1);
//    }
//
//"IMGUI_with_X" applies to the block following it, which is skipped if ImGui says it isn't visible.
//"IMGUI_set_X" applies to the rest of the current block.
//
//Each "IMGUI_with_X" is an 'if' statement under the hood, so it can be followed by an 'else'.
//This also means that if you nest one directly in your own if/else, you should put braces around it!
//You can't put two "IMGUI_set_X" on the same line.
//
//This is a modified copy of "imgui_sugar" by Frank D. Martinez M.; see his license below.
//    https://github.com/mnesarco/imgui_sugar

// The MIT License (MIT)
//
// Copyright (c) 2021 Frank D. Martinez M. <aka mnesarco>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include <utility>

#include <imgui.h>

// clang-format off

// ----------------------------------------------------------------------------
// [SECTION] RAII guard implementations
// ----------------------------------------------------------------------------

namespace ImGuiSugar
{
    using ScopeEndCallback = void(*)();

    // RAII scope guard for ImGui Begin* functions returning bool.
    template<bool AlwaysCallEnd>
    struct BooleanGuard
    {
        BooleanGuard(const bool state, const ScopeEndCallback end) noexcept
            : m_state(state), m_end(end) {}

        BooleanGuard(const BooleanGuard<AlwaysCallEnd>&) = delete;
        BooleanGuard(BooleanGuard<AlwaysCallEnd>&&) = delete;
        BooleanGuard<AlwaysCallEnd>& operator=(const BooleanGuard<AlwaysCallEnd>&) = delete; // NOLINT
        BooleanGuard<AlwaysCallEnd>& operator=(BooleanGuard<AlwaysCallEnd>&&) = delete; // NOLINT

        ~BooleanGuard() noexcept;

        operator bool() const & noexcept { return m_state; } // (Implicit) NOLINT

        private:
            const bool m_state;
            const ScopeEndCallback m_end;
    };

    template<>
    inline BooleanGuard<true>::~BooleanGuard() noexcept { m_end(); }

    template<>
    inline BooleanGuard<false>::~BooleanGuard() noexcept
    {
        if (m_state) { m_end(); }
    }

    // For special cases, transform void(*)(int) to void(*)()
    inline void PopStyleColor() { ImGui::PopStyleColor(1); };
    inline void PopStyleVar()   { ImGui::PopStyleVar(1); };

    // Tooltip auto triggered on hover
    inline auto BeginTooltip() -> bool
    {
        return ImGui::IsItemHovered() && ImGui::BeginTooltip();
    }

    // Remembers the indent amount, so that it can be undone exactly.
    struct IndentGuard
    {
        explicit IndentGuard(const float width = 0.0f) : m_width(width) { ImGui::Indent(m_width); }
        ~IndentGuard() { ImGui::Unindent(m_width); }

        IndentGuard(const IndentGuard&) = delete;
        IndentGuard& operator=(const IndentGuard&) = delete;

        operator bool() const & noexcept { return true; } // (Implicit) NOLINT

        private:
            const float m_width;
    };

    // Multi-select provides a list of requests at both the beginning and end, which you must apply to your selection.
    // The first argument is a function to do that, of the form '(ImGuiMultiSelectIO*) -> void'.
    // The other arguments are for 'ImGui::BeginMultiSelect()'.
    template<typename TApplyRequests>
    struct MultiSelectGuard
    {
        explicit MultiSelectGuard(TApplyRequests applyRequests, const ImGuiMultiSelectFlags flags = 0,
                                  const int selectionSize = -1, const int itemsCount = -1)
            : m_applyRequests(std::move(applyRequests))
        {
            m_applyRequests(ImGui::BeginMultiSelect(flags, selectionSize, itemsCount));
        }
        ~MultiSelectGuard() { m_applyRequests(ImGui::EndMultiSelect()); }

        MultiSelectGuard(const MultiSelectGuard&) = delete;
        MultiSelectGuard& operator=(const MultiSelectGuard&) = delete;

        operator bool() const & noexcept { return true; } // (Implicit) NOLINT

        private:
            TApplyRequests m_applyRequests;
    };

} // namespace ImGuiSugar

// ----------------------------------------------------------------------------
// [SECTION] Utility macros
// ----------------------------------------------------------------------------

// Portable Expression Statement, calls void function and returns true
#define IMGUI_SUGAR_ES(FN, ...) ([&]() -> bool { FN(__VA_ARGS__); return true; }())
#define IMGUI_SUGAR_ES_0(FN) ([&]() -> bool { FN(); return true; }())

// Concatenating symbols with __LINE__ requires two levels of indirection
#define IMGUI_SUGAR_CONCAT0(A, B) A ## B
#define IMGUI_SUGAR_CONCAT1(A, B) IMGUI_SUGAR_CONCAT0(A, B)

// ----------------------------------------------------------------------------
// [SECTION] Generic macros to simplify repetitive declarations
// ----------------------------------------------------------------------------
//
// +----------------------+-------------------+-----------------+---------------------+
// | BEGIN                | END               | ALWAYS          | __VA_ARGS__         |
// +----------------------+-------------------+-----------------+---------------------+
// | Begin*/Push*         | End*/Pop*         | Is call to END  | Begin*/Push*        |
// | function name        | function name     | unconditional?  | function arguments  |
// +----------------------+-------------------+-----------------+---------------------+

#define IMGUI_SUGAR_SCOPED_BOOL(BEGIN, END, ALWAYS, ...) \
    if (const ImGuiSugar::BooleanGuard<ALWAYS> IMGUI_SUGAR_CONCAT1( _ui_scope_guard, __LINE__ ) = {BEGIN(__VA_ARGS__), &END})

#define IMGUI_SUGAR_SCOPED_BOOL_0(BEGIN, END, ALWAYS) \
    if (const ImGuiSugar::BooleanGuard<ALWAYS> IMGUI_SUGAR_CONCAT1( _ui_scope_guard, __LINE__ ) = {BEGIN(), &END})

#define IMGUI_SUGAR_SCOPED_VOID_N(BEGIN, END, ...) \
    if (const ImGuiSugar::BooleanGuard<true> IMGUI_SUGAR_CONCAT1( _ui_scope_guard, __LINE__ ) = {IMGUI_SUGAR_ES(BEGIN, __VA_ARGS__), &END})

#define IMGUI_SUGAR_SCOPED_VOID_0(BEGIN, END) \
    if (const ImGuiSugar::BooleanGuard<true> IMGUI_SUGAR_CONCAT1( _ui_scope_guard, __LINE__ ) = {IMGUI_SUGAR_ES_0(BEGIN), &END})

#define IMGUI_SUGAR_PARENT_SCOPED_VOID_N(BEGIN, END, ...) \
    const ImGuiSugar::BooleanGuard<true> IMGUI_SUGAR_CONCAT1(_ui_scope_, __LINE__) = {IMGUI_SUGAR_ES(BEGIN, __VA_ARGS__), &END}

// For guards which need their own type
#define IMGUI_SUGAR_SCOPED_CUSTOM(GUARD, ...) \
    if (const auto IMGUI_SUGAR_CONCAT1( _ui_scope_guard, __LINE__ ) = ImGuiSugar::GUARD(__VA_ARGS__))

#define IMGUI_SUGAR_PARENT_SCOPED_CUSTOM(GUARD, ...) \
    const auto IMGUI_SUGAR_CONCAT1(_ui_scope_, __LINE__) = ImGuiSugar::GUARD(__VA_ARGS__)

// ---------------------------------------------------------------------------
// [SECTION] ImGui DSL
// ----------------------------------------------------------------------------

// Self scoped blocks

#define IMGUI_with_Window(...)              IMGUI_SUGAR_SCOPED_BOOL(ImGui::Begin,                   ImGui::End,               true,  __VA_ARGS__)
#define IMGUI_with_Child(...)               IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginChild,              ImGui::EndChild,          true,  __VA_ARGS__)
#define IMGUI_with_Combo(...)               IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginCombo,              ImGui::EndCombo,          false, __VA_ARGS__)
#define IMGUI_with_ListBox(...)             IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginListBox,            ImGui::EndListBox,        false, __VA_ARGS__)
#define IMGUI_with_Menu(...)                IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginMenu,               ImGui::EndMenu,           false, __VA_ARGS__)
#define IMGUI_with_Popup(...)               IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginPopup,              ImGui::EndPopup,          false, __VA_ARGS__)
#define IMGUI_with_PopupModal(...)          IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginPopupModal,         ImGui::EndPopup,          false, __VA_ARGS__)
#define IMGUI_with_PopupContextItem(...)    IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginPopupContextItem,   ImGui::EndPopup,          false, __VA_ARGS__)
#define IMGUI_with_PopupContextWindow(...)  IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginPopupContextWindow, ImGui::EndPopup,          false, __VA_ARGS__)
#define IMGUI_with_PopupContextVoid(...)    IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginPopupContextVoid,   ImGui::EndPopup,          false, __VA_ARGS__)
#define IMGUI_with_Table(...)               IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginTable,              ImGui::EndTable,          false, __VA_ARGS__)
#define IMGUI_with_TabBar(...)              IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginTabBar,             ImGui::EndTabBar,         false, __VA_ARGS__)
#define IMGUI_with_TabItem(...)             IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginTabItem,            ImGui::EndTabItem,        false, __VA_ARGS__)
#define IMGUI_with_DragDropSource(...)      IMGUI_SUGAR_SCOPED_BOOL(ImGui::BeginDragDropSource,     ImGui::EndDragDropSource, false, __VA_ARGS__)
#define IMGUI_with_TreeNode(...)            IMGUI_SUGAR_SCOPED_BOOL(ImGui::TreeNode,                ImGui::TreePop,           false, __VA_ARGS__)
#define IMGUI_with_TreeNodeV(...)           IMGUI_SUGAR_SCOPED_BOOL(ImGui::TreeNodeV,               ImGui::TreePop,           false, __VA_ARGS__)
#define IMGUI_with_TreeNodeEx(...)          IMGUI_SUGAR_SCOPED_BOOL(ImGui::TreeNodeEx,              ImGui::TreePop,           false, __VA_ARGS__)
#define IMGUI_with_TreeNodeExV(...)         IMGUI_SUGAR_SCOPED_BOOL(ImGui::TreeNodeExV,             ImGui::TreePop,           false, __VA_ARGS__)

#define IMGUI_with_Tooltip                  IMGUI_SUGAR_SCOPED_BOOL_0(ImGui::BeginTooltip,          ImGui::EndTooltip,        false)
#define IMGUI_with_ItemTooltip              IMGUI_SUGAR_SCOPED_BOOL_0(ImGui::BeginItemTooltip,      ImGui::EndTooltip,        false)
#define IMGUI_with_TooltipOnHover           IMGUI_SUGAR_SCOPED_BOOL_0(ImGuiSugar::BeginTooltip,     ImGui::EndTooltip,        false)
#define IMGUI_with_DragDropTarget           IMGUI_SUGAR_SCOPED_BOOL_0(ImGui::BeginDragDropTarget,   ImGui::EndDragDropTarget, false)
#define IMGUI_with_MainMenuBar              IMGUI_SUGAR_SCOPED_BOOL_0(ImGui::BeginMainMenuBar,      ImGui::EndMainMenuBar,    false)
#define IMGUI_with_MenuBar                  IMGUI_SUGAR_SCOPED_BOOL_0(ImGui::BeginMenuBar,          ImGui::EndMenuBar,        false)

#define IMGUI_with_Group                    IMGUI_SUGAR_SCOPED_VOID_0(ImGui::BeginGroup,            ImGui::EndGroup)

#define IMGUI_with_Font(...)                IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushFont,               ImGui::PopFont,               __VA_ARGS__)
#define IMGUI_with_ItemWidth(...)           IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushItemWidth,          ImGui::PopItemWidth,          __VA_ARGS__)
#define IMGUI_with_TextWrapPos(...)         IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushTextWrapPos,        ImGui::PopTextWrapPos,        __VA_ARGS__)
#define IMGUI_with_ID(...)                  IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushID,                 ImGui::PopID,                 __VA_ARGS__)
#define IMGUI_with_ClipRect(...)            IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushClipRect,           ImGui::PopClipRect,           __VA_ARGS__)
#define IMGUI_with_Disabled(...)            IMGUI_SUGAR_SCOPED_VOID_N(ImGui::BeginDisabled,          ImGui::EndDisabled,           __VA_ARGS__)
#define IMGUI_with_TreePush(...)            IMGUI_SUGAR_SCOPED_VOID_N(ImGui::TreePush,               ImGui::TreePop,               __VA_ARGS__)
#define IMGUI_with_ItemFlag(...)            IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushItemFlag,           ImGui::PopItemFlag,           __VA_ARGS__)
#define IMGUI_with_ButtonRepeat(...)        IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushItemFlag,           ImGui::PopItemFlag,           ImGuiItemFlags_ButtonRepeat, __VA_ARGS__)

// Non self scoped guards (managed by parent scope)

#define IMGUI_set_Font(...)                 IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushFont,               ImGui::PopFont,               __VA_ARGS__)
#define IMGUI_set_ItemWidth(...)            IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushItemWidth,          ImGui::PopItemWidth,          __VA_ARGS__)
#define IMGUI_set_TextWrapPos(...)          IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushTextWrapPos,        ImGui::PopTextWrapPos,        __VA_ARGS__)
#define IMGUI_set_ID(...)                   IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushID,                 ImGui::PopID,                 __VA_ARGS__)
#define IMGUI_set_ClipRect(...)             IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushClipRect,           ImGui::PopClipRect,           __VA_ARGS__)
#define IMGUI_set_Disabled(...)             IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::BeginDisabled,          ImGui::EndDisabled,           __VA_ARGS__)
#define IMGUI_set_ItemFlag(...)             IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushItemFlag,           ImGui::PopItemFlag,           __VA_ARGS__)
#define IMGUI_set_ButtonRepeat(...)         IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushItemFlag,           ImGui::PopItemFlag,           ImGuiItemFlags_ButtonRepeat, __VA_ARGS__)

// Special case (functions which are overloaded and/or need special cleanup)

#define IMGUI_set_StyleColor(...)           IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushStyleColor,  ImGuiSugar::PopStyleColor,           __VA_ARGS__)
#define IMGUI_set_StyleVar(...)             IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushStyleVar,    ImGuiSugar::PopStyleVar,             __VA_ARGS__)
#define IMGUI_set_StyleVarX(...)            IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushStyleVarX,   ImGuiSugar::PopStyleVar,             __VA_ARGS__)
#define IMGUI_set_StyleVarY(...)            IMGUI_SUGAR_PARENT_SCOPED_VOID_N(ImGui::PushStyleVarY,   ImGuiSugar::PopStyleVar,             __VA_ARGS__)
#define IMGUI_set_Indent(...)               IMGUI_SUGAR_PARENT_SCOPED_CUSTOM(IndentGuard, __VA_ARGS__)

#define IMGUI_with_StyleColor(...)          IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushStyleColor,         ImGuiSugar::PopStyleColor,           __VA_ARGS__)
#define IMGUI_with_StyleVar(...)            IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushStyleVar,           ImGuiSugar::PopStyleVar,             __VA_ARGS__)
#define IMGUI_with_StyleVarX(...)           IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushStyleVarX,          ImGuiSugar::PopStyleVar,             __VA_ARGS__)
#define IMGUI_with_StyleVarY(...)           IMGUI_SUGAR_SCOPED_VOID_N(ImGui::PushStyleVarY,          ImGuiSugar::PopStyleVar,             __VA_ARGS__)
#define IMGUI_with_Indent(...)              IMGUI_SUGAR_SCOPED_CUSTOM(IndentGuard, __VA_ARGS__)
#define IMGUI_with_MultiSelect(...)         IMGUI_SUGAR_SCOPED_CUSTOM(MultiSelectGuard, __VA_ARGS__)

// Non RAII

#define IMGUI_with_CollapsingHeader(...)    if (ImGui::CollapsingHeader(__VA_ARGS__))
#define IMGUI_with_MenuItem(...)            if (ImGui::MenuItem(__VA_ARGS__))

// clang-format on
