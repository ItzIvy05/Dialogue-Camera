#pragma once

// blurs what's behind whoever's framed, through an image space modifier from the plugin, so the game's own dof does the work and ENB or a
// shader mod with its own can take over
namespace DepthOfField {
    // the plugin and form the modifier's in, its dof ticked to use the target
    inline constexpr const char* PLUGIN = "DialogueCamera.esp";
    inline constexpr RE::FormID FORM_ID = 0x800;
    inline constexpr RE::FormID FIRST_PERSON_FORM_ID = 0x801;  // its own, tuned for first person

    // false without the plugin's modifier, or with ENB, whose own dof would double it
    bool IsAvailable();

    // every frame, eased on while a_shown, focused on a_focus, with the first person modifier in first person
    void Update(RE::Actor* a_focus, bool a_shown, float a_interval, bool a_firstPerson);

    // off at once, as when another camera takes over
    void Stop();
}
