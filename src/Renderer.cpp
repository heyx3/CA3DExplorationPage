#include "Renderer.hpp"

#include <numbers>
#include <numeric>
#include "ImGuiAll.hpp"

using namespace CALevelGen;
using namespace CALevelGen::Rendering;


void Settings::RunGUI()
{
    //Edit the camera's position.
    //TODO: Cam index math is borked
    int camYawSetting = std::to_array({
        0, 1,
        3, 2
    })[CamCorner.x + (CamCorner.y * 2)];
    ImGuiKnobs::KnobInt("Cam Yaw", &camYawSetting, 0, 3,
                        0, "%i", ImGuiKnobVariant_Tick,
                        0, ImGuiKnobFlags_AlwaysClamp,
                        16);
    CamCorner = { camYawSetting > 1, camYawSetting == 1 || camYawSetting == 2 };
    ImGui::SameLine(0, 30);
    ImGui::SliderFloat("Zoom", &ZoomOutT, 0.01f, 5.0f, "%.3f", ImGuiSliderFlags_Logarithmic);
    auto camBasis = CalcCamera({ 1, 1, 1 });
    
    //Edit sun dir in terms of pitch/yaw relative to the camera.
    float camYaw = std::atan2(camBasis.Forward.y, camBasis.Forward.x),
          sunYaw = AngleDelta(camYaw,
                              std::atan2(-DirTowardsSun.y, -DirTowardsSun.x),
                              std::numbers::pi * 2);
    ImGuiKnobs::Knob("Sun Angle", &sunYaw, -std::numbers::pi, std::numbers::pi,
                     0, "", ImGuiKnobVariant_Tick,
                     0, ImGuiKnobFlags_AlwaysClamp,
                     20);
    float sunHorzLen = glm::length(DirTowardsSun.xy());
    DirTowardsSun = {
        -std::cos(sunYaw + camYaw) * sunHorzLen,
        -std::sin(sunYaw + camYaw) * sunHorzLen,
        DirTowardsSun.z
    };

    ImGui::SameLine(0, 20);
    IMGUI_with_Group
        IMGUI_with_ItemWidth(100.0f)
    {
        ImGui::TextCentered("Light");

        IMGUI_with_Table("##Light", 3, ImGuiTableFlags_SizingFixedSame |
                                         ImGuiTableFlags_NoHostExtendX)
        {
            ImGui::TableNextColumn();
            ImGui::Text("Ambient");
            ImGui::TableNextColumn();
            ImGui::Text("Diffuse");
            ImGui::TableNextColumn();
            ImGui::Text("Shadows");

            ImGui::TableNextColumn();
            ImGui::VSliderFloat("##SliderAmbient", { 40, 50 }, &AmbientStrength,
                                0, 1, "%.2f",
                                ImGuiSliderFlags_Logarithmic |
                                  ImGuiSliderFlags_NoRoundToFormat);
            ImGui::TableNextColumn();
            ImGui::VSliderFloat("##SliderDiffuse", { 40, 50 }, &DiffuseStrength,
                                0, 1, "%.2f",
                                ImGuiSliderFlags_Logarithmic |
                                  ImGuiSliderFlags_NoRoundToFormat);
            ImGui::TableNextColumn();
            ImGui::VSliderFloat("##SliderShadows", { 40, 50 }, &ShadowedStrength,
                                0, 1, "%.2f",
                                ImGuiSliderFlags_Logarithmic |
                                  ImGuiSliderFlags_NoRoundToFormat);
        }
    }

    ImGui::Dummy({ 0, 20 });
    //To prevent abuse of the anti-alising values,
    //  offer one widget for normal tweaks and a second that appears at the max value for more.
    constexpr int MaxNormalAA = 4;
    int normalAA = std::min(AntiAliasing, MaxNormalAA);
    ImGuiKnobs::KnobInt("AntiAlias", &normalAA, 0, MaxNormalAA,
                        0, "%i", ImGuiKnobVariant_Stepped,
                        0, ImGuiKnobFlags_AlwaysClamp,
                        MaxNormalAA);
    ImGui::SetItemTooltip("Significantly increases both quality and processing time.");
    //Either apply the simpler knob or offer the advanced slider.
    if (normalAA < MaxNormalAA)
    {
        AntiAliasing = normalAA;
        ImGui::SameLine();
        ImGui::Dummy({ 50, 0 });
    }
    else
    {
        AntiAliasing = std::max(AntiAliasing, normalAA); //Needed when entering this branch for the first time
        ImGui::SameLine(0, 15);
        IMGUI_with_StyleColor(ImGuiCol_FrameBg, ImVec4(1, 0.25, 0.25, 1))
            IMGUI_with_Group
        {
            ImGui::Dummy({0, 10});
            ImGui::VSliderInt("##SuperAA", { 30, 75 }, &AntiAliasing,
                              MaxNormalAA, MaxNormalAA * MaxNormalAA,
                              "%i", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetItemTooltip("Use this secret slider for unreasonably-high antialiasing!");
        }
    }

    //Edit gamma.
    ImGui::SameLine(0, 20);
    ImGui::SetNextItemWidth(100);
    ImGui::SliderFloat("Gamma", &Gamma, 1.0f, 5.0f, "%.3f",
                       ImGuiSliderFlags_NoRoundToFormat);
}