#pragma once

#include <FUCK_Camera.h>

#include "Settings.h"

class DialogueCamera : public REX::Singleton<DialogueCamera>, public FUCK::ICameraClient, public RE::BSTEventSink<RE::MenuOpenCloseEvent> {
public:
    template <class T>
    struct Spring {
        T value{};
        T velocity{};
    };

    // cinematic's shot sizes, widest first
    enum class Size {
        kTwoShot,       // shot 1
        kMediumWide,    // shot 5
        kMedium,        // shot 4
        kClose,         // shots 2 and 3
        kOverShoulder,  // shot 6
        kShoulder
    };

    struct Shot {
        RE::NiPoint3 eye;
        float heading = 0.0f;
        float elevation = 0.0f;
        float fov = 0.0f;
    };

    static void Install();

    static float SmoothStep(float a_t) {
        return a_t * a_t * (3.0f - 2.0f * a_t);
    }

    void Start();
    void Close();
    void Stop();
    void Update(float a_interval);
    void Revert();

    [[nodiscard]] bool IsShooting() const {
        return active && !closing && !paused;
    }

    [[nodiscard]] bool IsPaused() const {
        return active && paused;
    }

    // the conversation began in first person, so only the lens zooms
    [[nodiscard]] bool IsFirstPerson() const {
        return active && firstPerson;
    }

    [[nodiscard]] RE::Actor* GetFocus() const;

    // the dialogue's speaker, or the last one
    [[nodiscard]] static RE::Actor* GetSpeaker();

private:
    void Cut(const Shot& a_shot);
    [[nodiscard]] Shot Current() const;
    [[nodiscard]] Size GetPlannedSize(bool a_reverse) const;
    void ApplyShot();
    void BlendOut(float a_interval);
    void UpdateFirstPerson(float a_interval);
    void Orbit(const RE::NiPoint3& a_player, const RE::NiPoint3& a_speaker, const RE::NiPoint3& a_right, const Shot& a_shot, float a_interval);

    void OnCameraUpdate(FUCK::CameraControlState& a_state, float a_interval) override;
    void OnCameraTakenOver() override;
    void OnCameraPaused() override;
    void OnCameraResumed() override;

    RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>* a_source) override;

    bool active = false;
    bool firstPerson = false;  // the conversation began in first person
    bool closing = false;
    bool paused = false;
    float resumedFor = 0.0f;
    float replyFor = 0.0f;
    float closeTime = 0.0f;
    float exitFov = 0.0f;
    bool reversed = false;
    Size size = Size::kTwoShot;
    Size speakerSize = Size::kTwoShot;
    bool speakerTight = false;  // no room for the speaker's singles
    bool playerTight = false;
    float blockedFor = 0.0f;
    Shot lastShot;
    int line = 0;
    const RE::TESTopicInfo* lineInfo = nullptr;
    bool linePending = false;
    float shotTime = 0.0f;
    float side = 1.0f;
    float lastSide = 0.0f;  // cinematic's side last talk, 0 before the first
    bool orbiting = false;
    float orbitTime = 0.0f;
    Shot orbitFrom;

    RE::NiPoint3 startCamera;
    RE::NiPoint3 startPlayer;
    RE::NiPoint3 lastPlayer;
    float startHeading = 0.0f;
    float startElevation = 0.0f;
    Shot blendFrom;

    Spring<RE::NiPoint3> eye;
    Spring<float> heading;
    Spring<float> elevation;
    Spring<float> fov;
};
