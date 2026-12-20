#include "DialogueCamera.h"
#include "HeadTracking.h"
#include "Settings.h"
#include "SettingsUI.h"

namespace {
    void OnMessage(SKSE::MessagingInterface::Message* a_message) {
        if (a_message->type == SKSE::MessagingInterface::kDataLoaded) {
            // FUCK first, setting loader
            SettingsUI::Register();
            Settings::Load();
            DialogueCamera::Install();
            HeadTracking::Install();
        }
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* skse) {
    SKSE::Init(skse, {.trampoline = true, .trampolineSize = 84});  // six write_call<5>
    SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
    return true;
}