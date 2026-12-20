#include "Settings.h"

namespace {
    const FUCK::INI::Fields<Settings::Values> FIELDS{"General", {
                                                                    {"bEnable", &Settings::Values::enabled},
                                                                    {"iStyle", &Settings::Values::style},
                                                                    {"fSmoothTime", &Settings::Values::smoothTime},
                                                                    {"fExitTime", &Settings::Values::exitTime},
                                                                    {"fOrbitTime", &Settings::Values::orbitTime},
                                                                    {"bLetterbox", &Settings::Values::letterbox},
                                                                    {"fAspect", &Settings::Values::aspect},
                                                                    {"fLetterboxTime", &Settings::Values::letterboxTime},
                                                                    {"bDepthOfField", &Settings::Values::depthOfField},
                                                                    {"fDepthOfFieldStrength", &Settings::Values::depthOfFieldStrength},
                                                                    {"bHeadTracking", &Settings::Values::headTracking},
                                                                    {"bNaturalGaze", &Settings::Values::naturalGaze},
                                                                }};

    // same keys, a section per profile
    FUCK::INI::Fields<Settings::Shot> ShotFields(const char* a_section) {
        return {a_section, {
                               {"fShoulder", &Settings::Shot::shoulder},
                               {"fBack", &Settings::Shot::back},
                               {"fHeight", &Settings::Shot::height},
                               {"fLead", &Settings::Shot::lead},
                               {"fZoom", &Settings::Shot::zoom},
                               {"fTalkZoom", &Settings::Shot::talkZoom},
                           }};
    }

    const auto NORMAL_FIELDS = ShotFields("Normal");
    const auto CHILD_FIELDS = ShotFields("Child");
    const auto SITTING_FIELDS = ShotFields("Sitting");

    FUCK::PluginSettings& GetINI() {
        static FUCK::PluginSettings ini;
        return ini;
    }

    void LoadAll(CSimpleIniA& a_ini) {
        FIELDS.Load(a_ini, Settings::values);
        NORMAL_FIELDS.Load(a_ini, Settings::values.normal, Settings::NORMAL);
        CHILD_FIELDS.Load(a_ini, Settings::values.child, Settings::CHILD);
        SITTING_FIELDS.Load(a_ini, Settings::values.sitting, Settings::SITTING);
    }

    void SaveAll(CSimpleIniA& a_ini) {
        FIELDS.Save(a_ini, Settings::values);
        NORMAL_FIELDS.Save(a_ini, Settings::values.normal, Settings::NORMAL);
        CHILD_FIELDS.Save(a_ini, Settings::values.child, Settings::CHILD);
        SITTING_FIELDS.Save(a_ini, Settings::values.sitting, Settings::SITTING);
    }
}

namespace Settings {
    Shot& Get(Profile a_profile) {
        switch (a_profile) {
            case Profile::kChild:
                return values.child;
            case Profile::kSitting:
                return values.sitting;
            default:
                return values.normal;
        }
    }

    void Load() {
        GetINI().Load(LoadAll);
    }

    void Save() {
        GetINI().Save(SaveAll);
    }
}