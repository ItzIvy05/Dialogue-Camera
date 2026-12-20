#include "HeadTracking.h"

#include "DialogueCamera.h"
#include "Settings.h"

namespace {
    bool tracking = false;
    bool setNPC = false;           // a graph without tdm's patch only looks at a target as an npc
    bool wasHeadTracking = false;  // the player's own state, put back after
    bool wasNPC = false;

    // whoever's talking, while the dialogue menu's open in third person
    RE::Actor* GetSpeaker() {
        if (!Settings::values.headTracking || !RE::UI::GetSingleton()->IsMenuOpen(RE::DialogueMenu::MENU_NAME) || !RE::PlayerCamera::GetSingleton()->IsInThirdPerson()) {
            return nullptr;
        }
        return DialogueCamera::GetSpeaker();
    }

    // before the engine's tracking each frame
    void Track(RE::PlayerCharacter* a_player) {
        static const RE::BSFixedString isNPC{"IsNPC"};
        static const RE::BSFixedString patch{"tdmHeadtrackingSKSE"};

        auto* process = a_player->GetActorRuntimeData().currentProcess;
        if (!process || !process->high) {
            return;
        }

        auto& state = a_player->AsActorState()->actorState2;
        auto* speaker = GetSpeaker();
        if (!speaker) {
            if (tracking) {
                process->high->ClearHeadtrackTarget(RE::HighProcessData::HEAD_TRACK_TYPE::kDialogue, false);
                state.headTracking = wasHeadTracking;
                if (setNPC) {
                    a_player->SetGraphVariableBool(isNPC, wasNPC);
                }
                tracking = false;
            }
            return;
        }

        if (!tracking) {
            wasHeadTracking = state.headTracking;
            bool patched = false;
            setNPC = !a_player->GetGraphVariableBool(patch, patched);
            if (setNPC) {
                a_player->GetGraphVariableBool(isNPC, wasNPC);
            }
            tracking = true;
        }

        // the dialogue slot, which only a package's outranks (AIProcess::GetHeadtrackTarget)
        if (process->high->headTrackTarget[RE::HighProcessData::HEAD_TRACK_TYPE::kDialogue].get().get() != speaker) {
            process->high->SetHeadtrackTarget(RE::HighProcessData::HEAD_TRACK_TYPE::kDialogue, speaker);
        }
        state.headTracking = true;
        if (setNPC) {
            a_player->SetGraphVariableBool(isNPC, true);
        }
    }

    std::atomic<RE::Actor*> gazeSpeaker{nullptr};  // set on the main thread, read on the animation threads
    thread_local bool gazing = false;

    struct Gaze {
        std::atomic<RE::BSFaceGenAnimationData*> face{nullptr};
        std::atomic<float> heading{0.0f};
        std::atomic<float> pitch{0.0f};
    };

    Gaze playerGaze;
    Gaze speakerGaze;
    float eyeRange = 0.0f;  // fTrackEyeZ, how far the eyes turn up or down

    RE::NiAVObject* GetPartNode(RE::Actor* a_actor, RE::BGSBodyPartDefs::LIMB_ENUM a_part) {
        auto* race = a_actor->GetRace();
        if (!race || !race->bodyPartData || !race->bodyPartData->parts[a_part]) {
            return nullptr;
        }
        return a_actor->GetNodeByName(race->bodyPartData->parts[a_part]->nodeName);
    }

    // eye to eye, as UpdateEyes takes it: radians off the head's forward, right and up positive
    void AimEyes(RE::Actor* a_looker, RE::Actor* a_target, Gaze& a_gaze) {
        auto* head = GetPartNode(a_looker, RE::BGSBodyPartDefs::LIMB_ENUM::kHead);
        auto* eye = GetPartNode(a_looker, RE::BGSBodyPartDefs::LIMB_ENUM::kEye);
        auto* target = GetPartNode(a_target, RE::BGSBodyPartDefs::LIMB_ENUM::kEye);
        if (!head || !eye || !target) {
            a_gaze.face.store(nullptr, std::memory_order_relaxed);
            return;
        }
        const RE::NiPoint3 forward = head->world.rotate.GetVectorY();
        const RE::NiPoint3 up = head->world.rotate.GetVectorZ();
        const RE::NiPoint3 to = target->world.translate - eye->world.translate;
        const float right = to.Dot(forward.Cross(up));
        const float ahead = to.Dot(forward);
        a_gaze.heading.store(std::atan2(right, ahead), std::memory_order_relaxed);
        a_gaze.pitch.store(std::atan2(to.Dot(up), std::sqrt(right * right + ahead * ahead)), std::memory_order_relaxed);
        a_gaze.face.store(a_looker->GetFaceGenAnimationData(), std::memory_order_relaxed);
    }

    bool LockEyes(Gaze& a_gaze, RE::BSFaceGenAnimationData* a_face, float* a_heading, float* a_pitch) {
        if (a_face != a_gaze.face.load(std::memory_order_relaxed)) {
            return false;
        }
        *a_heading = a_gaze.heading.load(std::memory_order_relaxed);
        *a_pitch = a_gaze.pitch.load(std::memory_order_relaxed);
        return true;
    }

    // the head pitches only past what the eyes can cover, the eyes take the rest
    void LevelHead(RE::Actor* a_owner, RE::NiPoint3& a_target) {
        auto* speaker = gazeSpeaker.load(std::memory_order_relaxed);
        if (!speaker || (a_owner != speaker && a_owner != RE::PlayerCharacter::GetSingleton())) {
            return;
        }
        auto* head = GetPartNode(a_owner, RE::BGSBodyPartDefs::LIMB_ENUM::kHead);
        if (!head) {
            return;
        }
        const RE::NiPoint3 from = head->world.translate;
        const float flat = std::hypot(a_target.x - from.x, a_target.y - from.y);
        const float pitch = std::atan2(a_target.z - from.z, flat);
        float kept = 0.0f;
        if (pitch > eyeRange) {
            kept = pitch - eyeRange;
        } else if (pitch < -eyeRange) {
            kept = pitch + eyeRange;
        }
        a_target.z = from.z + flat * std::tan(kept);
    }

    void UpdateGaze() {
        RE::Actor* speaker = nullptr;
        if (Settings::values.naturalGaze && DialogueCamera::GetSingleton()->IsShooting()) {
            speaker = DialogueCamera::GetSpeaker();
        }
        gazeSpeaker.store(speaker, std::memory_order_relaxed);
        if (speaker) {
            auto* player = RE::PlayerCharacter::GetSingleton();
            AimEyes(player, speaker, playerGaze);
            AimEyes(speaker, player, speakerGaze);
        } else {
            playerGaze.face.store(nullptr, std::memory_order_relaxed);
            speakerGaze.face.store(nullptr, std::memory_order_relaxed);
        }
    }

    bool IsGazing(const RE::hkbContext* a_context) {
        auto* speaker = gazeSpeaker.load(std::memory_order_relaxed);
        if (!speaker || !a_context->character) {
            return false;
        }
        auto* graph = SKSE::stl::adjust_pointer<RE::BShkbAnimationGraph>(a_context->character, -static_cast<std::ptrdiff_t>(offsetof(RE::BShkbAnimationGraph, characterInstance)));
        return graph->holder == speaker || graph->holder == RE::PlayerCharacter::GetSingleton();
    }

    struct LookAt {
        static void thunk(RE::BSLookAtModifier* a_this, void* a_pose, void* a_output, const RE::hkbContext* a_context) {
            gazing = IsGazing(a_context);
            func(a_this, a_pose, a_output, a_context);
            gazing = false;
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    // the spine sits out as on the game's cart chain, so the split falls to neck and head
    struct LookAtBone {
        static float thunk(RE::BSLookAtModifier* a_this, RE::BSLookAtModifierBoneData* a_bone, void* a_pose, bool a_lookAt, RE::hkVector4* a_target, float a_limit) {
            if (gazing && a_bone - a_this->bones.begin() < static_cast<std::ptrdiff_t>(a_this->bones.size()) - 2) {
                a_limit = 0.0f;
            }
            return func(a_this, a_bone, a_pose, a_lookAt, a_target, a_limit);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct HeadtrackTarget {
        static void thunk(RE::AIProcess* a_this, RE::Actor* a_owner, RE::NiPoint3& a_target) {
            LevelHead(a_owner, a_target);
            func(a_this, a_owner, a_target);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    // locked eyes skip the mood's darting
    struct EyeOffsets {
        static void thunk(RE::BSFaceGenAnimationData* a_this, std::int32_t a_mood, float* a_heading, float* a_pitch, float a_delta) {
            if (LockEyes(playerGaze, a_this, a_heading, a_pitch) || LockEyes(speakerGaze, a_this, a_heading, a_pitch)) {
                return;
            }
            func(a_this, a_mood, a_heading, a_pitch, a_delta);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct ProcessTracking {
        static void thunk(RE::PlayerCharacter* a_this, float a_delta, RE::NiAVObject* a_obj3D) {
            UpdateGaze();
            Track(a_this);
            func(a_this, a_delta, a_obj3D);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace HeadTracking {
    void Install() {
        REL::Relocation<std::uintptr_t> vtbl{RE::VTABLE_PlayerCharacter[0]};
        ProcessTracking::func = vtbl.write_vfunc(0x122, ProcessTracking::thunk);  // Actor::ProcessTracking

        auto& trampoline = SKSE::GetTrampoline();
        REL::Relocation<std::uintptr_t> modify{RELOCATION_ID(62337, 63278), REL::VariantOffset(0x19C, 0x19C, 0)};  // BSLookAtModifier::Modify -> ApplyLookAt
        LookAt::func = trampoline.write_call<5>(modify.address(), LookAt::thunk);
        REL::Relocation<std::uintptr_t> bone{RELOCATION_ID(62409, 63350), REL::VariantOffset(0x8C7, 0x8C7, 0)};  // ApplyLookAt -> ApplyLookAtBone
        LookAtBone::func = trampoline.write_call<5>(bone.address(), LookAtBone::thunk);

        eyeRange = RE::deg_to_rad(RE::GameSettingCollection::GetSingleton()->GetSetting("fTrackEyeZ")->GetFloat());
        REL::Relocation<std::uintptr_t> target{RELOCATION_ID(36984, 38009), REL::VariantOffset(0x7AF, 0x7B9, 0)};  // Actor::ProcessTracking -> AIProcess::SetHeadtrackTarget
        HeadtrackTarget::func = trampoline.write_call<5>(target.address(), HeadtrackTarget::thunk);
        REL::Relocation<std::uintptr_t> eyes{RELOCATION_ID(25986, 26601), REL::VariantOffset(0x80, 0x86, 0)};  // BSFaceGenAnimationData::UpdateEyes -> ApplyEyeOffsets
        EyeOffsets::func = trampoline.write_call<5>(eyes.address(), EyeOffsets::thunk);
    }
}