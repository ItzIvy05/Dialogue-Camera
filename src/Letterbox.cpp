#include "Letterbox.h"

#include "DialogueCamera.h"
#include "Settings.h"

namespace {
    float shown = 0.0f;  // 0 hidden, 1 full bars

    // fuck's overlay, every frame while the window's open
    void DrawBars() {
        // gone at once behind a menu or spii
        auto* ui = RE::UI::GetSingleton();
        if (ui->IsItemMenuOpen() || ui->GameIsPaused() || DialogueCamera::GetSingleton()->IsPaused()) {
            shown = 0.0f;
            return;
        }

        float target = 0.0f;
        if (Settings::values.letterbox && DialogueCamera::GetSingleton()->IsShooting()) {
            target = 1.0f;
        }

        const float step = FUCK::GetDeltaTime() / Settings::values.letterboxTime;
        if (shown < target) {
            shown = std::min(shown + step, target);
        } else {
            shown = std::max(shown - step, target);
        }

        if (shown <= 0.0f) {
            return;
        }

        // crops the screen to film aspect, eased in and out
        const ImVec2 screen = FUCK::GetDisplaySize();
        const float bar = std::max((screen.y - screen.x / Settings::values.aspect) * 0.5f, 0.0f);
        const float height = bar * DialogueCamera::SmoothStep(shown);
        const ImU32 black = IM_COL32(0, 0, 0, 255);
        FUCK::DrawScreenRectFilled(ImVec2(0.0f, 0.0f), ImVec2(screen.x, height), black);
        FUCK::DrawScreenRectFilled(ImVec2(0.0f, screen.y - height), ImVec2(screen.x, screen.y), black);
    }

    class LetterboxWindow final : public FUCK::IWindow, public REX::Singleton<LetterboxWindow> {
    public:
        const char* Id() const override {
            return "Letterbox";
        }

        const char* Title() const override {
            return "Letterbox";
        }

        void Draw() override {}
        void RenderOverlay() override { DrawBars(); }
        bool IsOpen() const override {
            return shown > 0.0f || (Settings::values.letterbox && DialogueCamera::GetSingleton()->IsShooting());
        }
        void SetOpen(bool) override {}
        FUCK::WindowFlags GetFlags() const override {
            return FUCK::WindowFlags::kPassInputToGame | FUCK::WindowFlags::kNoDecoration | FUCK::WindowFlags::kNoBackground | FUCK::WindowFlags::kNoResize | FUCK::WindowFlags::kNoMove | FUCK::WindowFlags::kCustomPosition;
        }

        ImVec2 GetDefaultSize() const override {
            return ImVec2(0.0f, 0.0f);
        }
    };
}

namespace Letterbox {
    void Register() {
        FUCK::RegisterWindow(LetterboxWindow::GetSingleton());
    }
}