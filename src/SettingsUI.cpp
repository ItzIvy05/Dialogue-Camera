#include "SettingsUI.h"

#include "DepthOfField.h"
#include "DialogueCamera.h"
#include "Letterbox.h"
#include "Settings.h"

namespace {
    void Slider(const char* a_label, float& a_value, float a_min, float a_max, const char* a_format, const char* a_help) {
        // no "-0"
        if (a_value == 0.0f) {
            a_value = 0.0f;
        }
        if (FUCK::SliderFloat(a_label, &a_value, a_min, a_max, a_format)) {
            Settings::Save();
        }
        FUCK::SetTooltip(a_help);
    }

    // spii's sections and its two-column table
    void BeginSection(const char* a_title) {
        FUCK::SeparatorText(a_title);
        FUCK::Indent();
    }

    void EndSection() {
        FUCK::Unindent();
    }

    // ### keeps the id, so the section stays open when the tag changes
    constexpr std::array FRAMING_LABELS{"Framing###Framing", "Framing (Child)###Framing", "Framing (Sitting)###Framing"};
    constexpr std::array STYLES{"Over the Shoulder", "Hard Cut", "Orbit", "Cinematic"};
    constexpr std::array STYLE_TIPS{"Keeps the camera over your shoulder on whoever is talking for the whole conversation.", "Stays over your shoulder on the speaker and cuts to you while you pick a reply.", "Stays over your shoulder on the speaker and swings round to you while you pick a reply.", "Cuts between two shots, mediums, close ups and over the shoulder shots of you both, like a film."};
    constexpr std::array LENS_LABELS{"Lens###Lens", "Lens (Child)###Lens", "Lens (Sitting)###Lens"};

    void DrawSettings() {
        auto& values = Settings::values;
        auto& framing = Settings::Get(values.profile);
        const auto profile = std::to_underlying(values.profile);

        // green on, red off, as in spii
        ImVec4 colour{0.8f, 0.2f, 0.2f, 1.0f};
        if (values.enabled) {
            colour = {0.2f, 0.8f, 0.2f, 1.0f};
        }
        FUCK::PushStyleColor(ImGuiCol_Text, colour);
        const bool toggled = FUCK::Checkbox("Enable", &values.enabled, false);
        FUCK::PopStyleColor();
        FUCK::SetTooltip("Films your conversations, in the style below in third person and with a zoom on the speaker in first person.");
        if (toggled) {
            Settings::Save();
        }

        FUCK::Spacing();

        if (FUCK::BeginTable("##Settings", 2, FUCK::TableFlags::kSizingStretchSame)) {
            FUCK::TableNextColumn();
            BeginSection("General");
            int style = std::to_underlying(values.style);
            if (FUCK::Combo("Camera Style", &style, STYLES.data(), static_cast<int>(STYLES.size()))) {
                values.style = static_cast<Settings::Style>(style);
                Settings::Save();
            }
            FUCK::SetTooltip(STYLE_TIPS[std::to_underlying(values.style)]);
            if (FUCK::Checkbox("Letterbox", &values.letterbox)) {
                Settings::Save();
            }
            FUCK::SetTooltip("Slides black bars in during conversations.");
            Slider("Letterbox Size", values.aspect, 1.78f, 2.76f, "%.2f", "Width to height of the shot between the bars. Higher makes the bars thicker.");

            // off with ENB, whose own depth of field would double it, or without the plugin
            const bool dofAvailable = DepthOfField::IsAvailable();
            FUCK::BeginDisabled(!dofAvailable);
            if (FUCK::Checkbox("Depth of Field", &values.depthOfField)) {
                Settings::Save();
            }
            FUCK::SetTooltip(dofAvailable ? "Blurs the background behind whoever's in shot." : "Unavailable with ENB, which has its own, or without DialogueCamera.esp.");
            FUCK::BeginDisabled(!values.depthOfField);
            Slider("Blur Strength", values.depthOfFieldStrength, 0.0f, 1.0f, "%.2f", "How strongly the background is blurred.");
            FUCK::EndDisabled();
            FUCK::EndDisabled();
            if (FUCK::Checkbox("Player Head Tracking", &values.headTracking)) {
                Settings::Save();
            }
            FUCK::SetTooltip("Turns your head to whoever's talking.");
            if (FUCK::Checkbox("Natural Gaze", &values.naturalGaze)) {
                Settings::Save();
            }
            FUCK::SetTooltip("Keeps heads level and backs straight while you and the speaker look each other in the eye.");
            EndSection();

            BeginSection(LENS_LABELS[profile]);
            Slider("Zoom", framing.zoom, 25.0f, 250.0f, "%.0f", "How much is framed around the speaker. Lower zooms in closer.");
            Slider("Talking Zoom", framing.talkZoom, 25.0f, 250.0f, "%.0f", "How much is framed while the speaker talks. Lower pushes in closer.");
            EndSection();

            FUCK::TableNextColumn();
            BeginSection("Adjust");
            if (FUCK::CollapsingHeader(FRAMING_LABELS[profile])) {
                FUCK::Indent();
                Slider("Shoulder", framing.shoulder, 0.0f, 100.0f, "%.0f", "How far to the side of your head the camera sits.");
                Slider("Distance Behind", framing.back, 0.0f, 200.0f, "%.0f", "How far behind your head the camera sits.");
                Slider("Height", framing.height, -50.0f, 50.0f, "%.0f", "How far above the speaker's eyes the camera sits.");
                Slider("Lead Room", framing.lead, -60.0f, 60.0f, "%.0f", "How far the speaker sits off centre, away from your shoulder.");
                FUCK::Unindent();
            }
            if (FUCK::CollapsingHeader("Timing")) {
                FUCK::Indent();
                Slider("Smoothness", values.smoothTime, 0.2f, 3.0f, "%.1f s", "Seconds the camera takes to settle on a new shot.");
                Slider("Orbit Time", values.orbitTime, 0.3f, 3.0f, "%.1f s", "Seconds the camera takes to swing round to the other shoulder.");
                Slider("Exit Time", values.exitTime, 0.1f, 3.0f, "%.1f s", "Seconds the camera takes to return to normal when the conversation ends.");
                Slider("Letterbox Time", values.letterboxTime, 0.1f, 2.0f, "%.1f s", "Seconds the bars take to slide in or out.");
                FUCK::Unindent();
            }
            EndSection();

            BeginSection("Reset");
            if (FUCK::Button("Reset Defaults")) {
                values = {};
                Settings::Save();
            }
            FUCK::SetTooltip("Puts every setting back to its default.");
            EndSection();

            FUCK::EndTable();
        }

        // the game's camera update doesn't run while fuck's menu pauses it
        if (RE::UI::GetSingleton()->GameIsPaused()) {
            DialogueCamera::GetSingleton()->Update(FUCK::GetDeltaTime());
        }
    }
}

namespace SettingsUI {
    void Register() {
        if (!FUCK::Connect(SKSE::GetPluginName().data())) {
            return;
        }

        static FUCK::SimpleTool settings("Dialogue Camera", "", DrawSettings);
        FUCK::RegisterTool(&settings);
        Letterbox::Register();
    }
}