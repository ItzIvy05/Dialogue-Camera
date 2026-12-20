#pragma once

namespace Settings {
    enum class Profile {
        kNormal,
        kChild,
        kSitting
    };

    enum class Style {
        kOverShoulder,
        kHardCut,
        kOrbit,
        kCinematic
    };

    // the shot, kept per profile
    struct Shot {
        float shoulder = 41.0f;  // sideways from the player's head
        float back = 64.0f;      // behind the player's head
        float height = 10.0f;    // above the speaker's eyes
        float lead = 0.0f;       // room on the player's side of the speaker
        float zoom = 60.0f;      // half width framed at the speaker
        float talkZoom = 50.0f;  // same while the speaker talks
    };

    inline constexpr Shot NORMAL{};
    inline constexpr Shot CHILD{75.0f, 95.0f, 35.0f, 0.0f, 60.0f, 50.0f};
    inline constexpr Shot SITTING{};

    struct Values {
        bool enabled = true;
        Style style = Style::kHardCut;
        float smoothTime = 2.5f;       // seconds to settle
        float exitTime = 0.6f;         // seconds to blend back to the game's camera
        float orbitTime = 1.5f;        // seconds to swing to the other shoulder
        bool letterbox = true;
        float aspect = 2.39f;        // scope film
        float letterboxTime = 0.5f;  // seconds for the bars to slide
        bool depthOfField = true;
        float depthOfFieldStrength = 1.0f;  // share of the modifier's own blur
        bool headTracking = true;
        bool naturalGaze = true;

        Shot normal = NORMAL;
        Shot child = CHILD;
        Shot sitting = SITTING;

        Profile profile = Profile::kNormal;  // the last conversation's, which the sliders edit
    };

    inline Values values;

    Shot& Get(Profile a_profile);

    void Load();
    void Save();
}