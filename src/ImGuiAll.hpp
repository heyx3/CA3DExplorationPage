//NOTE: This is the main file you should include to get access to
//       this project's available Dear ImGUI code.
//      NOT including the backends.

#pragma once

#include <glm/glm.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <ImGuiSugar.hpp>
#include <imgui-knobs.h>

namespace ImGui
{
    //Centers text across the current item width if one was pushed (see IMGUI_with_ItemWidth),
    //   or else the current content's full horizontal extent.
    //You can also provide an explicit width.
    inline void TextCentered(const char* text, float width = 0.0f)
    {
        if (width <= 0.0f)
        {
            //There's no public way to ask whether an item width was pushed.
            bool hasItemWidth = !ImGui::GetCurrentWindow()->DC.ItemWidthStack.empty();
            width = hasItemWidth ? ImGui::CalcItemWidth() : ImGui::GetContentRegionAvail().x;
        }

        float textWidth = ImGui::CalcTextSize(text).x,
              leftoverSpace = width - textWidth;

        if (leftoverSpace > 0.0f)
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (leftoverSpace * 0.5f));
        ImGui::TextUnformatted(text);
    }

    //Displays a text tooltip with automatic word-wrapping.
    //You can optionally specify the length of each line as the first argument.
    inline void SetItemTooltipWrappedV(float widthInFontSizes, const char* format, va_list args)
    {
        IMGUI_with_ItemTooltip
        {
            IMGUI_with_TextWrapPos(ImGui::GetFontSize() * widthInFontSizes)
            {
                ImGui::TextV(format, args);
            }
        }
    }
    inline void SetItemTooltipWrapped(float widthInFontSizes, const char* format, ...) IM_FMTARGS(2);
    inline void SetItemTooltipWrapped(float widthInFontSizes, const char* format, ...)
    {
        va_list args;
        va_start(args, format);
        SetItemTooltipWrappedV(widthInFontSizes, format, args);
        va_end(args);
    }

    inline void SetItemTooltipWrapped(const char* format, ...) IM_FMTARGS(1);
    inline void SetItemTooltipWrapped(const char* format, ...)
    {
        va_list args;
        va_start(args, format);
        SetItemTooltipWrappedV(35.0f, format, args);
        va_end(args);
    }
}