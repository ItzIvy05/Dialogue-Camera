#include "DepthOfField.h"

#include "DialogueCamera.h"
#include "Settings.h"

namespace {
    constexpr float FADE_TIME = 0.6f;    // seconds to blur in or out
    constexpr float BODY_DEPTH = 25.0f;  // face to the back of the body

    float shown = 0.0f;  // 0 off, 1 full
    RE::NiPointer<RE::ImageSpaceModifierInstanceForm> instance;
    RE::TESImageSpaceModifier* running = nullptr;  // the modifier the instance is of

    RE::TESImageSpaceModifier* GetModifier(bool a_firstPerson) {
        static auto* modifier = RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESImageSpaceModifier>(DepthOfField::FORM_ID, DepthOfField::PLUGIN);
        static auto* firstPerson = RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESImageSpaceModifier>(DepthOfField::FIRST_PERSON_FORM_ID, DepthOfField::PLUGIN);
        if (a_firstPerson) {
            return firstPerson;
        }
        return modifier;
    }

    // the record's dof distance, read at time 0 as it isn't animatable and kept till it changes (NiFloatInterpolator::Update5)
    void SetFocus(RE::TESImageSpaceModifier* a_modifier, float a_distance) {
        auto* distance = a_modifier->dof.distance.get();
        if (!distance) {
            return;
        }
        distance->floatValue = a_distance;
        if (auto* data = distance->floatData.get()) {
            std::uint32_t count = 0;
            RE::NiFloatData::KeyType type{};
            std::uint8_t size = 0;
            auto* keys = data->GetAnim(count, type, size);
            if (keys && count > 0) {
                keys->SetValue(a_distance);
            }
        }
    }

    // ENB's d3d11 exports its sdk
    bool HasENB() {
        static const bool enb = [] {
            const auto module = GetModuleHandleW(L"d3d11.dll");
            const bool found = module && GetProcAddress(module, "ENBGetSDKVersion") != nullptr;
            if (found)
                logger::info("ENB detected, so depth of field is left to it");
            return found;
        }();
        return enb;
    }
}

namespace DepthOfField {
    bool IsAvailable() {
        return GetModifier(false) && !HasENB();
    }

    void Update(RE::Actor* a_focus, bool a_shown, float a_interval, bool a_firstPerson) {
        auto* modifier = GetModifier(a_firstPerson);

        // a change of view swaps the modifier, so the old one's stopped first
        if (running && running != modifier) {
            Stop();
        }

        const bool on = a_shown && a_focus && Settings::values.depthOfField && IsAvailable();
        if (!modifier || (!on && shown <= 0.0f)) {
            return;
        }

        const float step = a_interval / FADE_TIME;
        shown = on ? std::min(shown + step, 1.0f) : std::max(shown - step, 0.0f);
        if (shown <= 0.0f) {
            Stop();
            return;
        }

        // first person's record sets no target, so it's focused just behind the speaker, by depth into the view as the shader measures it
        if (a_firstPerson && a_focus) {
            const auto& view = RE::PlayerCamera::GetSingleton()->cameraRoot->world;
            SetFocus(modifier, (a_focus->GetLookingAtLocation() - view.translate).Dot(view.rotate.GetVectorY()) + BODY_DEPTH);
        }

        // the game lets go of a modifier once it's run its length, which leaves only ours holding it, so it's started again
        auto* target = a_focus ? a_focus->Get3D(false) : nullptr;
        if (!instance || instance->GetRefCount() <= 1) {
            instance.reset(RE::ImageSpaceModifierInstanceForm::Trigger(modifier, 0.0f, target));
            running = modifier;
        }
        if (instance) {
            // held at its start, so the game never lets go of it, which left a frame without it before it was started again
            instance->age = 0.0f;
            instance->strength = DialogueCamera::SmoothStep(shown) * Settings::values.depthOfFieldStrength;
            if (target) {
                instance->target.reset(target);
            }
        }
    }

    void Stop() {
        shown = 0.0f;
        instance.reset();
        if (running) {
            RE::ImageSpaceModifierInstanceForm::Stop(running);
            running = nullptr;
        }
    }
}