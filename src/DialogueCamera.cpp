#include "DialogueCamera.h"

#include "DepthOfField.h"

namespace {
    struct ThirdPersonUpdate {
        static void thunk(RE::ThirdPersonState* a_this, RE::BSTSmartPointer<RE::TESCameraState>& a_nextState) {
            func(a_this, a_nextState);
            auto* camera = DialogueCamera::GetSingleton();
            camera->Update(RE::GetSecondsSinceLastFrame());
            DepthOfField::Update(camera->GetFocus(), camera->IsShooting(), RE::GetSecondsSinceLastFrame(), camera->IsFirstPerson());
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    // the game moves the first person camera from where it left it, fuck's offsets come off before and go back on after
    struct FirstPersonUpdate {
        static void thunk(RE::FirstPersonState* a_this, RE::BSTSmartPointer<RE::TESCameraState>& a_nextState) {
            auto* camera = DialogueCamera::GetSingleton();
            camera->Revert();
            func(a_this, a_nextState);
            if (camera->IsFirstPerson()) {
                camera->Update(RE::GetSecondsSinceLastFrame());
            }
            DepthOfField::Update(camera->GetFocus(), camera->IsShooting(), RE::GetSecondsSinceLastFrame(), true);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    // no npc fade
    struct LinearCastPhantom {
        static bool thunk(void* a_phantom, RE::Actor* a_target, RE::NiPoint3* a_from, RE::NiPoint3* a_to, void* a_hits, RE::Actor** a_hitRef, float a_radius) {
            const bool hit = func(a_phantom, a_target, a_from, a_to, a_hits, a_hitRef, a_radius);
            if (DialogueCamera::GetSingleton()->IsShooting()) {
                *a_hitRef = nullptr;
            }
            return hit;
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    // no player fade
    struct CheckCharacterCollision {
        static bool thunk(void* a_phantom, RE::Actor* a_actor, RE::NiPoint3* a_to, float a_radius, float a_height) {
            if (DialogueCamera::GetSingleton()->IsShooting()) {
                return false;
            }
            return func(a_phantom, a_actor, a_to, a_radius, a_height);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    constexpr float CAMERA_ROOM = 10.0f;                        // near plane clearance
    constexpr float RESUME_SETTLE = 0.3f;                       // stale line after a menu closes
    constexpr float REPLY_SETTLE = 0.1f;                        // gap between two lines, before the reply list
    constexpr float SINGLE_ANGLE = 35.0f * RE::NI_PI / 180.0f;  // shots 2, 3 and 4, 3/4 front
    constexpr float WIDE_ANGLE = 10.0f * RE::NI_PI / 180.0f;    // shot 5, near frontal
    constexpr float MIN_SHOT_HOLD = 1.5f;                       // seconds a shot holds before the next cut (gdc 4.7)
    constexpr float BODY_RADIUS = 25.0f;                        // half a pair of shoulders
    constexpr float SEATED_EYES = 0.8f;                         // eyes lower than this share of standing height read as seated
    constexpr RE::NiPoint2 CENTRE_BOX{0.125f, 0.1875f};         // acc's camera boxes, half across and up, -1 to 1: the aim eases as usual inside
    constexpr RE::NiPoint2 NEAR_BOX{0.25f, 0.3125f};            // 1.5 times faster inside, 3 outside, as acc's 1/90, 1/60 and 1/30

    // the game's IsTalking condition
    bool IsTalking(RE::Actor* a_actor) {
        const auto& data = a_actor->GetActorRuntimeData();
        return !data.boolBits.all(RE::Actor::BOOL_BITS::kSoundFileDone, RE::Actor::BOOL_BITS::kVoiceFileDone) || data.voiceTimer > 0.0f;
    }

    Settings::Profile GetProfile(RE::Actor* a_speaker) {
        if (a_speaker->GetRace()->IsChildRace()) {
            return Settings::Profile::kChild;
        }
        // the engine's sitting state covers any furniture, work benches and leaning too, so go by how low the eyes are
        if (a_speaker->GetLookingAtLocation().z - a_speaker->GetPosition().z < a_speaker->TESObjectREFR::GetHeight() * SEATED_EYES) {
            return Settings::Profile::kSitting;
        }
        return Settings::Profile::kNormal;
    }

    float GetPlayerFov() {
        return RE::PlayerCamera::GetSingleton()->GetRuntimeData2().worldFOV;
    }

    float speakerScale = 1.0f;

    // head to mouth magic node
    float GetFaceSize(RE::Actor* a_actor) {
        const auto* parts = a_actor->GetRace()->bodyPartData;
        if (!parts || !parts->parts[RE::BGSBodyPartDefs::LIMB_ENUM::kHead]) {
            return 0.0f;
        }
        const auto* head = a_actor->GetNodeByName(parts->parts[RE::BGSBodyPartDefs::LIMB_ENUM::kHead]->targetName);
        const auto* mouth = a_actor->GetNodeByName(RE::FixedStrings::GetSingleton()->npcHeadMagicNode);
        if (!head || !mouth) {
            return 0.0f;
        }
        return head->world.translate.GetDistance(mouth->world.translate);
    }

    float GetZoom(RE::Actor* a_subject, float a_zoom) {
        if (a_subject->IsPlayerRef()) {
            return a_zoom;
        }
        return a_zoom * speakerScale;
    }

    // from the camera's forward column
    float HeadingOf(const RE::NiMatrix3& a_rotate) {
        return std::atan2(a_rotate.entry[0][1], a_rotate.entry[1][1]);
    }

    float ElevationOf(const RE::NiMatrix3& a_rotate) {
        return std::asin(a_rotate.entry[2][1]);
    }

    // where the face points, off the head bone the engine looks from (Actor::GetLookingAtLocation), its +y is the face
    float GetFacing(RE::Actor* a_actor) {
        const auto* parts = a_actor->GetRace()->bodyPartData;
        if (parts && parts->parts[RE::BGSBodyPartDefs::LIMB_ENUM::kHead]) {
            if (const auto* node = a_actor->GetNodeByName(parts->parts[RE::BGSBodyPartDefs::LIMB_ENUM::kHead]->targetName)) {
                return HeadingOf(node->world.rotate);
            }
        }
        return a_actor->GetAngleZ();
    }

    // face, chest and both shoulders in sight of the camera
    bool IsClear(RE::Actor* a_subject, RE::Actor* a_other, const RE::NiPoint3& a_face, const RE::NiPoint3& a_eye) {
        static const RE::BSFixedString body[] = {"NPC Spine2 [Spn2]", "NPC L UpperArm [LUar]", "NPC R UpperArm [RUar]"};
        if (!FUCK::IsLineClear(a_subject, a_face, a_eye, {a_subject, a_other})) {
            return false;
        }
        for (const auto& bone : body) {
            const auto* node = a_subject->GetNodeByName(bone);
            if (node && !FUCK::IsLineClear(a_subject, node->world.translate, a_eye, {a_subject, a_other})) {
                return false;
            }
        }
        return true;
    }

    // critically damped spring, settling in about a_time
    template <class T>
    void Ease(DialogueCamera::Spring<T>& a_spring, const T& a_target, float a_interval, float a_time) {
        const float omega = 5.8f / a_time;
        const float x = omega * a_interval;
        const float decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
        const T change = a_spring.value - a_target;
        const T temp = (a_spring.velocity + change * omega) * a_interval;
        a_spring.velocity = (a_spring.velocity - temp * omega) * decay;
        a_spring.value = a_target + (change + temp) * decay;
    }

    // los ray from the player's head
    RE::NiPoint3 Collide(const RE::NiPoint3& a_eye) {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* cell = player->GetParentCell();
        if (!cell) {
            return a_eye;
        }
        auto* world = cell->GetbhkWorld();
        if (!world) {
            return a_eye;
        }
        auto* havok = world->GetWorld1();
        if (!havok) {
            return a_eye;
        }

        const RE::NiPoint3 head = player->GetLookingAtLocation();
        const float scale = RE::bhkWorld::GetWorldScale();
        RE::CFilter filter{};
        filter.SetSystemGroup(RE::bhkCollisionFilter::GetSingleton()->GetNewSystemGroup());
        filter.SetCollisionLayer(RE::COL_LAYER::kLOS);

        RE::hkpWorldRayCastInput input;
        input.from = RE::hkVector4(head * scale);
        input.to = RE::hkVector4(a_eye * scale);
        input.filterInfo = filter;
        RE::hkpWorldRayCastOutput output;
        {
            RE::BSReadLockGuard lock(world->worldLock);
            havok->CastRay(input, output);
        }
        if (!output.HasHit()) {
            return a_eye;
        }

        const RE::NiPoint3 ray = a_eye - head;
        const float reach = std::max(ray.Length() * output.hitFraction - CAMERA_ROOM, 0.0f);
        return head + ray * (reach / ray.Length());
    }

    // right of the line
    RE::NiPoint3 RightOf(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to) {
        RE::NiPoint3 along{a_to.x - a_from.x, a_to.y - a_from.y, 0.0f};
        along.Unitize();
        return {along.y, -along.x, 0.0f};
    }

    // side of the line at start
    float GetSide(RE::Actor* a_speaker, const RE::NiPoint3& a_camera) {
        const RE::NiPoint3 head = RE::PlayerCharacter::GetSingleton()->GetLookingAtLocation();
        if ((a_camera - head).Dot(RightOf(head, a_speaker->GetLookingAtLocation())) < 0.0f) {
            return -1.0f;
        }
        return 1.0f;
    }

    void Aim(DialogueCamera::Shot& a_shot, const RE::NiPoint3& a_look) {
        a_shot.heading = std::atan2(a_look.x, a_look.y);
        a_shot.elevation = std::atan2(a_look.z, std::hypot(a_look.x, a_look.y));
    }

    float GetScreenAspect() {
        const ImVec2 screen = FUCK::GetDisplaySize();
        if (screen.y > 0.0f) {
            return screen.x / screen.y;
        }
        return 16.0f / 9.0f;
    }

    // tan of half the frame's width; the world camera's fov sets the height as on 16:9 and the width follows the screen (SceneGraph::SetFOV)
    float GetHalfWidthTan(float a_fov) {
        return 0.5625f * GetScreenAspect() * std::tan(RE::deg_to_rad(a_fov) * 0.5f);
    }

    // the fov that frames this half width at this distance
    float GetFovFor(float a_halfWidth, float a_distance) {
        return RE::rad_to_deg(2.0f * std::atan(a_halfWidth / (a_distance * 0.5625f * GetScreenAspect())));
    }

    // aim at the target through the zoom lens
    void AimZoom(DialogueCamera::Shot& a_shot, const RE::NiPoint3& a_target, float a_zoom) {
        const RE::NiPoint3 look = a_target - a_shot.eye;
        Aim(a_shot, look);
        a_shot.fov = std::min(GetFovFor(a_zoom, look.Length()), GetPlayerFov());
    }

    // over the shoulder shot, the near head kept to the outer third
    DialogueCamera::Shot GetShot(const RE::NiPoint3& a_near, const RE::NiPoint3& a_far, const RE::NiPoint3& a_right, float a_zoom) {
        const auto& framing = Settings::Get(Settings::values.profile);
        RE::NiPoint3 along{a_far.x - a_near.x, a_far.y - a_near.y, 0.0f};
        along.Unitize();

        DialogueCamera::Shot shot;
        shot.eye = a_near - along * framing.back + a_right * framing.shoulder;
        shot.eye.z = a_far.z + framing.height;
        shot.eye = Collide(shot.eye);
        const RE::NiPoint3 target = a_far + a_right * framing.lead;
        AimZoom(shot, target, a_zoom);

        // slide off the near head, which moves across the frame by the parallax while the far one holds
        const RE::NiPoint3 sideways{std::cos(shot.heading), -std::sin(shot.heading), 0.0f};
        const RE::NiPoint3 toNear = a_near - shot.eye;
        const float x = toNear.Dot(sideways);
        const float depth = toNear.x * std::sin(shot.heading) + toNear.y * std::cos(shot.heading);
        const float reach = std::hypot(target.x - shot.eye.x, target.y - shot.eye.y);
        const float missing = depth * GetHalfWidthTan(shot.fov) / 3.0f + BODY_RADIUS - std::abs(x);
        if (depth > 0.0f && depth < reach && missing > 0.0f) {
            shot.eye = Collide(shot.eye - sideways * (std::copysign(missing, x) / (1.0f - depth / reach)));
            AimZoom(shot, target, a_zoom);
        }
        return shot;
    }

    // width to height between the bars
    float GetFrameAspect() {
        float aspect = GetScreenAspect();
        if (Settings::values.letterbox) {
            aspect = std::max(aspect, Settings::values.aspect);
        }
        return aspect;
    }

    // tan of half the frame's height between the bars
    float GetHalfHeightTan(float a_fov) {
        return GetHalfWidthTan(a_fov) / GetFrameAspect();
    }

    // half the frame's height with the eyes on the upper third and the bottom edge at this height
    float GetFrameHalfHeight(const RE::NiPoint3& a_face, float a_bottom) {
        return (a_face.z - a_bottom) * 0.75f;
    }

    std::optional<float> GetBoneHeight(RE::Actor* a_actor, const RE::BSFixedString& a_bone) {
        if (const auto* node = a_actor->GetNodeByName(a_bone)) {
            return node->world.translate.z;
        }
        return std::nullopt;
    }

    // where each size cuts the body (oide camera shots), none without the bones
    std::optional<float> GetCut(RE::Actor* a_actor, DialogueCamera::Size a_size) {
        static const RE::BSFixedString chest{"NPC Spine2 [Spn2]"};
        static const RE::BSFixedString pelvis{"NPC Pelvis [Pelv]"};
        static const RE::BSFixedString thigh{"NPC L Thigh [LThg]"};
        static const RE::BSFixedString knee{"NPC L Calf [LClf]"};

        // close-up, shoulders to head
        if (a_size == DialogueCamera::Size::kClose) {
            return GetBoneHeight(a_actor, chest);
        }

        // medium long, mid-thigh up
        if (a_size == DialogueCamera::Size::kMediumWide) {
            const auto top = GetBoneHeight(a_actor, thigh);
            const auto bottom = GetBoneHeight(a_actor, knee);
            if (!top || !bottom) {
                return std::nullopt;
            }
            return (*top + *bottom) * 0.5f;
        }

        // mid shot, hips up
        return GetBoneHeight(a_actor, pelvis);
    }

    // clean single off where the subject's face points, level with the eyes on the upper third, none if blocked or the other's in frame
    std::optional<DialogueCamera::Shot> GetSingle(RE::Actor* a_subject, RE::Actor* a_other, const RE::NiPoint3& a_face, const RE::NiPoint3& a_otherFace, const RE::NiPoint3& a_right, float a_angle, float a_distance, float a_fov, bool a_thirds) {
        const float facing = GetFacing(a_subject);
        float swing = a_angle;
        if (std::cos(facing) * a_right.x - std::sin(facing) * a_right.y < 0.0f) {
            swing = -a_angle;
        }

        DialogueCamera::Shot shot;
        const RE::NiPoint3 out{std::sin(facing + swing), std::cos(facing + swing), 0.0f};
        shot.eye = a_face + out * a_distance;
        const float halfWidth = a_distance * GetHalfWidthTan(a_fov);

        // room on the side they look
        float lead = 0.0f;
        if (a_thirds) {
            lead = halfWidth / 3.0f;
        }
        RE::NiPoint3 axis{a_face.x - shot.eye.x, a_face.y - shot.eye.y, 0.0f};
        axis.Unitize();
        const RE::NiPoint3 forward{std::sin(facing), std::cos(facing), 0.0f};
        RE::NiPoint3 room = forward - axis * forward.Dot(axis);
        room.Unitize();
        const RE::NiPoint3 look = a_face + room * lead - shot.eye;
        Aim(shot, look);
        shot.fov = a_fov;
        shot.eye.z -= a_distance * GetHalfHeightTan(a_fov) / 3.0f;

        if ((shot.eye - a_face).Dot(a_right) < 0.0f || !IsClear(a_subject, a_other, a_face, shot.eye)) {
            return std::nullopt;
        }

        // keep the other person out of frame
        RE::NiPoint3 toOther = a_otherFace - shot.eye;
        const float otherDistance = toOther.Unitize();
        RE::NiPoint3 ahead = look;
        ahead.Unitize();
        if (toOther.Dot(ahead) > std::cos(std::atan(GetHalfWidthTan(shot.fov)) + std::atan(BODY_RADIUS / otherDistance))) {
            return std::nullopt;
        }
        return shot;
    }

    // how far apart two faces on the left and right third lines are, seen from the camera
    float GetThirdsAngle(float a_fov) {
        return 2.0f * std::atan(GetHalfWidthTan(a_fov) / 3.0f);
    }

    // both faces on the thirds, the camera this far round off the subject's eyeline, level with the two pairs of eyes either side of the upper third (master shots 10.3, 10.5)
    std::optional<DialogueCamera::Shot> GetPair(RE::Actor* a_subject, RE::Actor* a_other, const RE::NiPoint3& a_face, const RE::NiPoint3& a_otherFace, const RE::NiPoint3& a_right, float a_angle, float a_fov, bool a_bothSeen) {
        const float thirds = GetThirdsAngle(a_fov);
        RE::NiPoint3 eyeline{a_otherFace.x - a_face.x, a_otherFace.y - a_face.y, 0.0f};
        const float apart = eyeline.Unitize();
        if (a_angle <= 0.0f || a_angle >= RE::NI_PI - thirds) {
            return std::nullopt;
        }

        // neither one's shoulders across the other's face
        if (a_bothSeen && (apart * std::sin(a_angle) < BODY_RADIUS || apart * std::sin(thirds + a_angle) < BODY_RADIUS)) {
            return std::nullopt;
        }

        // law of sines in the triangle of the two faces and the camera
        DialogueCamera::Shot shot;
        const float distance = apart * std::sin(thirds + a_angle) / std::sin(thirds);
        shot.eye = a_face + (eyeline * std::cos(a_angle) + a_right * std::sin(a_angle)) * distance;

        RE::NiPoint3 toFace{a_face.x - shot.eye.x, a_face.y - shot.eye.y, 0.0f};
        RE::NiPoint3 toOther{a_otherFace.x - shot.eye.x, a_otherFace.y - shot.eye.y, 0.0f};
        const float otherDistance = toOther.Unitize();
        toFace.Unitize();
        Aim(shot, toFace + toOther);
        shot.fov = a_fov;

        // level, the two pairs of eyes either side of the upper third line, both between the middle and two thirds up
        const float halfHeight = distance * std::cos(thirds * 0.5f) * GetHalfHeightTan(a_fov);
        const float otherHalfHeight = otherDistance * std::cos(thirds * 0.5f) * GetHalfHeightTan(a_fov);
        shot.eye.z = (a_face.z / halfHeight + a_otherFace.z / otherHalfHeight - 2.0f / 3.0f) / (1.0f / halfHeight + 1.0f / otherHalfHeight);
        const float rise = (a_face.z - shot.eye.z) / halfHeight;
        const float otherRise = (a_otherFace.z - shot.eye.z) / otherHalfHeight;
        if (rise < 0.0f || rise > 2.0f / 3.0f || otherRise < 0.0f || otherRise > 2.0f / 3.0f) {
            return std::nullopt;
        }

        if (!IsClear(a_subject, a_other, a_face, shot.eye)) {
            return std::nullopt;
        }
        if (a_bothSeen) {
            if (!IsClear(a_other, a_subject, a_otherFace, shot.eye)) {
                return std::nullopt;
            }
        } else if (!FUCK::IsLineClear(a_other, a_otherFace, shot.eye, {a_subject, a_other})) {
            return std::nullopt;
        }
        return shot;
    }

    // cinematic's shot at this size, none if it won't fit
    std::optional<DialogueCamera::Shot> GetCinematic(DialogueCamera::Size a_size, bool a_reverse, RE::Actor* a_speaker, const RE::NiPoint3& a_player, const RE::NiPoint3& a_face, const RE::NiPoint3& a_right) {
        RE::Actor* subject = a_speaker;
        RE::Actor* other = RE::PlayerCharacter::GetSingleton();
        RE::NiPoint3 face = a_face;
        RE::NiPoint3 otherFace = a_player;
        if (a_reverse) {
            std::swap(subject, other);
            std::swap(face, otherFace);
        }

        // centred between the two, square to the line
        const float fov = GetPlayerFov();
        if (a_size == DialogueCamera::Size::kTwoShot && !a_reverse) {
            return GetPair(subject, other, face, otherFace, a_right, (RE::NI_PI - GetThirdsAngle(fov)) * 0.5f, fov, true);
        }

        // 2 and 6 share the zoom lens across the cut, the mediums use the game's (master shots 1.6, 10.6)
        const float eyeline = std::hypot(otherFace.x - face.x, otherFace.y - face.y);
        const float zoomFov = std::min(GetFovFor(GetZoom(subject, Settings::Get(Settings::values.profile).zoom), eyeline), fov);

        // the near one framed hips up, the far face seen past them, the camera as far round behind them as that allows
        if (a_size == DialogueCamera::Size::kOverShoulder) {
            const auto nearCut = GetCut(other, a_size);
            if (!nearCut) {
                return std::nullopt;
            }
            const float clear = std::max(2.0f / 3.0f * std::cos(GetThirdsAngle(zoomFov) * 0.5f) * GetFrameAspect() * GetFrameHalfHeight(otherFace, *nearCut), BODY_RADIUS);
            if (clear >= eyeline) {
                return std::nullopt;
            }
            return GetPair(subject, other, face, otherFace, a_right, std::asin(clear / eyeline), zoomFov, false);
        }

        // the singles stand back till the frame cuts the subject at the size's bone (oide camera shots)
        const auto cut = GetCut(subject, a_size);
        if (!cut || *cut >= face.z) {
            return std::nullopt;
        }
        const float halfHeight = GetFrameHalfHeight(face, *cut);
        if (a_size == DialogueCamera::Size::kMediumWide && !a_reverse) {
            return GetSingle(subject, other, face, otherFace, a_right, WIDE_ANGLE, halfHeight / GetHalfHeightTan(fov), fov, false);
        }
        if (a_size == DialogueCamera::Size::kMedium) {
            return GetSingle(subject, other, face, otherFace, a_right, SINGLE_ANGLE, halfHeight / GetHalfHeightTan(fov), fov, true);
        }
        if (a_size == DialogueCamera::Size::kClose) {
            return GetSingle(subject, other, face, otherFace, a_right, SINGLE_ANGLE, halfHeight / GetHalfHeightTan(zoomFov), zoomFov, true);
        }
        return std::nullopt;
    }

    // room for the opening two-shot on this side of the line
    bool HasOpening(RE::Actor* a_speaker, float a_side) {
        const RE::NiPoint3 player = RE::PlayerCharacter::GetSingleton()->GetLookingAtLocation();
        const RE::NiPoint3 face = a_speaker->GetLookingAtLocation();
        return GetCinematic(DialogueCamera::Size::kTwoShot, false, a_speaker, player, face, RightOf(player, face) * a_side).has_value();
    }

    // style's shot at this size, none if it won't fit; the plain over the shoulder always does
    std::optional<DialogueCamera::Shot> GetSized(DialogueCamera::Size a_size, bool a_reverse, RE::Actor* a_speaker, const RE::NiPoint3& a_player, const RE::NiPoint3& a_face, const RE::NiPoint3& a_right) {
        if (Settings::values.style == Settings::Style::kCinematic && a_size != DialogueCamera::Size::kShoulder) {
            return GetCinematic(a_size, a_reverse, a_speaker, a_player, a_face, a_right);
        }

        const auto& framing = Settings::Get(Settings::values.profile);
        float zoom = framing.zoom;
        if (!a_reverse && IsTalking(a_speaker)) {
            zoom = framing.talkZoom;
        }
        if (a_reverse) {
            return GetShot(a_face, a_player, a_right, zoom);
        }
        return GetShot(a_player, a_face, a_right, GetZoom(a_speaker, zoom));
    }

    // style's shot, cinematic steps down a size till one fits
    DialogueCamera::Shot GetStyleShot(bool a_reverse, RE::Actor* a_speaker, const RE::NiPoint3& a_player, const RE::NiPoint3& a_face, const RE::NiPoint3& a_right, DialogueCamera::Size& a_size) {
        auto shot = GetSized(a_size, a_reverse, a_speaker, a_player, a_face, a_right);
        while (!shot) {
            a_size = static_cast<DialogueCamera::Size>(std::to_underlying(a_size) + 1);
            shot = GetSized(a_size, a_reverse, a_speaker, a_player, a_face, a_right);
        }
        return *shot;
    }

    bool IsCutting() {
        return Settings::values.style == Settings::Style::kHardCut || Settings::values.style == Settings::Style::kCinematic;
    }

    // where a point sits on screen, -1 to 1 across and up, none behind the camera
    std::optional<RE::NiPoint2> GetScreenPoint(const DialogueCamera::Shot& a_shot, const RE::NiPoint3& a_point) {
        RE::NiMatrix3 rotate;
        rotate.EulerAnglesToAxesZXY(-a_shot.elevation, 0.0f, a_shot.heading);
        const RE::NiPoint3 local = rotate.Transpose() * (a_point - a_shot.eye);
        if (local.y <= 0.0f) {
            return std::nullopt;
        }
        return RE::NiPoint2{local.x / (local.y * GetHalfWidthTan(a_shot.fov)), local.z / (local.y * GetHalfHeightTan(a_shot.fov))};
    }

    // how much faster the aim eases, by how far the face has drifted from where the shot puts it (gdc 4.1)
    float GetCatchUp(const DialogueCamera::Shot& a_view, const DialogueCamera::Shot& a_shot, const RE::NiPoint3& a_face) {
        const auto now = GetScreenPoint(a_view, a_face);
        const auto wanted = GetScreenPoint(a_shot, a_face);
        if (!now || !wanted) {
            return 3.0f;
        }
        const float across = std::abs(now->x - wanted->x);
        const float up = std::abs(now->y - wanted->y);
        if (across <= CENTRE_BOX.x && up <= CENTRE_BOX.y) {
            return 1.0f;
        }
        if (across <= NEAR_BOX.x && up <= NEAR_BOX.y) {
            return 1.5f;
        }
        return 3.0f;
    }

    // look point at subject distance
    RE::NiPoint3 LookPoint(const DialogueCamera::Shot& a_shot, const RE::NiPoint3& a_subject) {
        RE::NiMatrix3 rotate;
        rotate.EulerAnglesToAxesZXY(-a_shot.elevation, 0.0f, a_shot.heading);
        return a_shot.eye + rotate.GetVectorY() * a_shot.eye.GetDistance(a_subject);
    }
}

void DialogueCamera::Install() {
    REL::Relocation<std::uintptr_t> vtbl{RE::VTABLE_ThirdPersonState[0]};
    ThirdPersonUpdate::func = vtbl.write_vfunc(0x3, ThirdPersonUpdate::thunk);  // ThirdPersonState::Update
    REL::Relocation<std::uintptr_t> firstPersonVtbl{RE::VTABLE_FirstPersonState[0]};
    FirstPersonUpdate::func = firstPersonVtbl.write_vfunc(0x3, FirstPersonUpdate::thunk);  // FirstPersonState::Update

    auto& trampoline = SKSE::GetTrampoline();
    REL::Relocation<std::uintptr_t> cast{RELOCATION_ID(49899, 50832), REL::VariantOffset(0x300, 0x38E, 0)};  // PlayerCamera::CheckCameraCollision -> TESHavokUtilities::LinearCastPhantom
    LinearCastPhantom::func = trampoline.write_call<5>(cast.address(), LinearCastPhantom::thunk);
    REL::Relocation<std::uintptr_t> character{RELOCATION_ID(49899, 50832), REL::VariantOffset(0x46D, 0x519, 0)};  // PlayerCamera::CheckCameraCollision -> CheckCharacterCollision
    CheckCharacterCollision::func = trampoline.write_call<5>(character.address(), CheckCharacterCollision::thunk);

    RE::UI::GetSingleton()->AddEventSink<RE::MenuOpenCloseEvent>(GetSingleton());
}

void DialogueCamera::Start() {
    // restarted mid exit
    if (active && closing) {
        Stop();
    }

    auto* speaker = GetSpeaker();
    auto* camera = RE::PlayerCamera::GetSingleton();
    if (active || !Settings::values.enabled || !speaker || (!camera->IsInThirdPerson() && !camera->IsInFirstPerson())) {
        return;
    }

    Settings::values.profile = GetProfile(speaker);
    const float face = GetFaceSize(speaker);
    const float own = GetFaceSize(RE::PlayerCharacter::GetSingleton());
    speakerScale = 1.0f;
    if (face > 0.0f && own > 0.0f) {
        speakerScale = std::max(face / own, 1.0f);
    }
    firstPerson = camera->IsInFirstPerson();

    // resumable so barter pauses it, first person keeps its own view and the session only zooms the lens
    FUCK::CameraSessionOptions options;
    options.client = this;
    options.base = FUCK::CameraBase::kThirdPerson;
    options.flags = FUCK::CameraSessionFlags::kResumable | FUCK::CameraSessionFlags::kNoTurning | FUCK::CameraSessionFlags::kPivotAtCamera | FUCK::CameraSessionFlags::kInstantMoves;
    if (firstPerson) {
        options.base = FUCK::CameraBase::kOffset;
        options.flags = FUCK::CameraSessionFlags::kResumable | FUCK::CameraSessionFlags::kPivotAtCamera | FUCK::CameraSessionFlags::kInstantMoves;
    }
    active = FUCK::BeginCameraSession(options);
    paused = false;
    reversed = false;
    orbiting = false;
    if (firstPerson) {
        const auto& view = camera->cameraRoot->local;
        Cut({view.translate, HeadingOf(view.rotate), ElevationOf(view.rotate), GetPlayerFov()});
        return;
    }

    // fuck's held base (Manager::HeldTranslate)
    const auto& root = camera->cameraRoot->local;
    startCamera = root.translate;
    startPlayer = RE::PlayerCharacter::GetSingleton()->GetPosition();
    lastPlayer = startPlayer;
    startHeading = HeadingOf(root.rotate);
    startElevation = ElevationOf(root.rotate);

    Cut({startCamera, startHeading, startElevation, GetPlayerFov()});
    lastShot = Current();
    blockedFor = MIN_SHOT_HOLD;
    speakerTight = false;
    playerTight = false;
    resumedFor = RESUME_SETTLE;
    replyFor = 0.0f;
    line = 0;
    lineInfo = nullptr;
    linePending = false;
    shotTime = MIN_SHOT_HOLD;
    size = Size::kTwoShot;
    speakerSize = Size::kTwoShot;
    side = GetSide(speaker, startCamera);

    // cinematic takes the other side of the line from last talk unless only this one has room to open, then keeps it (gdc 7.2)
    if (Settings::values.style == Settings::Style::kCinematic) {
        if (lastSide != 0.0f) {
            side = -lastSide;
        }
        if (!HasOpening(speaker, side) && HasOpening(speaker, -side)) {
            side = -side;
        }
        lastSide = side;
    }
}

void DialogueCamera::Close() {
    if (!active || closing) {
        return;
    }

    if (!FUCK::IsCameraSessionActive(this) || (IsCutting() && !firstPerson)) {
        Stop();
        return;
    }

    closing = true;
    closeTime = 0.0f;
    blendFrom = Current();
}

void DialogueCamera::Stop() {
    if (!active) {
        return;
    }

    // restore fov mid blend
    if (closing && closeTime > 0.0f && !firstPerson) {
        RE::PlayerCamera::GetSingleton()->GetRuntimeData2().worldFOV = exitFov;
    }

    active = false;
    closing = false;
    FUCK::EndCameraSession(this);
}

void DialogueCamera::Cut(const Shot& a_shot) {
    eye = {a_shot.eye, {}};
    heading = {a_shot.heading, 0.0f};
    elevation = {a_shot.elevation, 0.0f};
    fov = {a_shot.fov, 0.0f};
}

DialogueCamera::Shot DialogueCamera::Current() const {
    return {eye.value, heading.value, elevation.value, fov.value};
}

// opens on 1, then 4, 2 and 6 by turns, the reply matching 2 and 6, and 6 for whoever had no room for a single (master shots 1.6, 10.3, 10.5, 10.6)
DialogueCamera::Size DialogueCamera::GetPlannedSize(bool a_reverse) const {
    if (a_reverse) {
        if (playerTight) {
            return Size::kOverShoulder;
        }
        if (speakerSize == Size::kClose || speakerSize == Size::kOverShoulder || speakerSize == Size::kShoulder) {
            return speakerSize;
        }
        return Size::kMedium;
    }
    if (speakerTight) {
        return Size::kOverShoulder;
    }
    if (line <= 1) {
        return Size::kTwoShot;
    }
    if (line % 3 == 2) {
        return Size::kMedium;
    }
    if (line % 3 == 0) {
        return Size::kClose;
    }
    return Size::kOverShoulder;
}

// exit blend
void DialogueCamera::BlendOut(float a_interval) {
    auto* camera = RE::PlayerCamera::GetSingleton();
    auto& worldFov = camera->GetRuntimeData2().worldFOV;
    // once, even if the first frames take no time
    if (FUCK::IsCameraSessionActive(this)) {
        blendFrom = Current();
        FUCK::EndCameraSession(this);
        exitFov = worldFov;
    }

    closeTime += a_interval;
    const float t = std::min(closeTime / Settings::values.exitTime, 1.0f);
    if (t >= 1.0f) {
        Stop();
        return;
    }

    auto& game = camera->cameraRoot->local;
    const float blend = SmoothStep(t);
    const RE::NiPoint3 position = blendFrom.eye + (game.translate - blendFrom.eye) * blend;
    const float yaw = blendFrom.heading + std::remainder(HeadingOf(game.rotate) - blendFrom.heading, RE::NI_TWO_PI) * blend;
    const float pitch = std::lerp(blendFrom.elevation, ElevationOf(game.rotate), blend);

    game.translate = position;
    game.rotate.EulerAnglesToAxesZXY(-pitch, 0.0f, yaw);
    RE::NiUpdateData data{};
    camera->cameraRoot->Update(data);
    worldFov = std::lerp(blendFrom.fov, exitFov, blend);
}

// arc round the pair
void DialogueCamera::Orbit(const RE::NiPoint3& a_player, const RE::NiPoint3& a_speaker, const RE::NiPoint3& a_right, const Shot& a_shot, float a_interval) {
    orbitTime += a_interval;
    const float t = std::min(orbitTime / Settings::values.orbitTime, 1.0f);
    const float blend = SmoothStep(t);

    RE::NiPoint3 from = a_speaker;
    RE::NiPoint3 to = a_player;
    if (!reversed) {
        std::swap(from, to);
    }

    const RE::NiPoint3 centre = (a_player + a_speaker) * 0.5f;
    const RE::NiPoint3 start = orbitFrom.eye - centre;
    const RE::NiPoint3 end = a_shot.eye - centre;
    const float startAngle = std::atan2(start.y, start.x);
    float turn = std::remainder(std::atan2(end.y, end.x) - startAngle, RE::NI_TWO_PI);

    // don't cross the line
    const float middle = startAngle + turn * 0.5f;
    if (std::cos(middle) * a_right.x + std::sin(middle) * a_right.y < 0.0f) {
        turn -= std::copysign(RE::NI_TWO_PI, turn);
    }
    const float angle = startAngle + turn * blend;
    const float radius = std::lerp(std::hypot(start.x, start.y), std::hypot(end.x, end.y), blend);

    Shot shot;
    shot.eye = Collide({centre.x + radius * std::cos(angle), centre.y + radius * std::sin(angle), std::lerp(orbitFrom.eye.z, a_shot.eye.z, blend)});
    const RE::NiPoint3 lookFrom = LookPoint(orbitFrom, from);
    Aim(shot, lookFrom + (LookPoint(a_shot, to) - lookFrom) * blend - shot.eye);
    shot.fov = std::lerp(orbitFrom.fov, a_shot.fov, blend);
    Cut(shot);

    if (t >= 1.0f) {
        orbiting = false;
    }
}

void DialogueCamera::Update(float a_interval) {
    if (!active) {
        return;
    }

    if (!Settings::values.enabled) {
        Stop();
        return;
    }

    if (firstPerson) {
        if (FUCK::IsCameraSessionActive(this)) {
            UpdateFirstPerson(a_interval);
        }
        return;
    }

    if (closing) {
        BlendOut(a_interval);
        return;
    }

    if (!FUCK::IsCameraSessionActive(this)) {
        return;
    }

    // walking (dialogue movement enabler) carries the camera along, so the framing holds
    const RE::NiPoint3 position = RE::PlayerCharacter::GetSingleton()->GetPosition();
    const RE::NiPoint3 moved = position - lastPlayer;
    lastPlayer = position;
    eye.value += moved;
    lastShot.eye += moved;
    orbitFrom.eye += moved;

    auto* speaker = GetSpeaker();
    if (speaker) {
        // reply list, answer and result script done
        auto* topics = RE::MenuTopicManager::GetSingleton();
        bool reverse = Settings::values.style != Settings::Style::kOverShoulder && !topics->currentTopicInfo && !topics->waitingToAdvance;
        const RE::NiPoint3 player = RE::PlayerCharacter::GetSingleton()->GetLookingAtLocation();
        const RE::NiPoint3 face = speaker->GetLookingAtLocation();
        const RE::NiPoint3 right = RightOf(player, face) * side;

        // a line can end a few frames before the next starts, which would flick to the reply shot and back
        if (reverse && !reversed) {
            replyFor += a_interval;
            if (replyFor < REPLY_SETTLE) {
                reverse = false;
            }
        } else {
            replyFor = 0.0f;
        }

        // keep the reply shot through a stale line
        if (resumedFor < RESUME_SETTLE) {
            resumedFor += a_interval;
            reverse = reversed;
        }

        // each speaker line is a fresh shot
        if (topics->currentTopicInfo && topics->currentTopicInfo != lineInfo) {
            lineInfo = topics->currentTopicInfo;
            ++line;
            linePending = true;
        }

        // hold each cut before the next (gdc 4.7), and while the player walks, as the controls follow the camera (gdc 4.11)
        shotTime += a_interval;
        const bool walking = RE::PlayerCharacter::GetSingleton()->IsMoving();
        bool newLine = linePending;
        if (IsCutting() && (shotTime < MIN_SHOT_HOLD || walking)) {
            reverse = reversed;
            newLine = false;
        }
        if (newLine) {
            linePending = false;
        }

        const bool planned = reverse != reversed || newLine;
        if (planned) {
            size = GetPlannedSize(reverse);
        }
        const Size wasSize = size;

        // a passing block keeps the last placement, only one that lasts steps the shot down (gdc 4.7)
        Shot shot = lastShot;
        bool fits = false;
        if (!planned) {
            if (const auto same = GetSized(size, reverse, speaker, player, face, right)) {
                shot = *same;
                fits = true;
            }
        }
        if (fits) {
            blockedFor = 0.0f;
        } else {
            blockedFor += a_interval;
            if (planned || (blockedFor >= MIN_SHOT_HOLD && !walking)) {
                shot = GetStyleShot(reverse, speaker, player, face, right, size);
                blockedFor = 0.0f;
            }
        }
        lastShot = shot;
        if (!reverse) {
            speakerSize = size;
        }

        // no room for their singles, so over the shoulder for the rest of the talk, however they shift
        if (Settings::values.style == Settings::Style::kCinematic && wasSize < Size::kOverShoulder && size >= Size::kOverShoulder) {
            if (reverse) {
                playerTight = true;
            } else {
                speakerTight = true;
            }
        }

        const bool recut = newLine && Settings::values.style == Settings::Style::kCinematic;
        if ((reverse != reversed || size != wasSize || recut) && IsCutting()) {
            Cut(shot);
            shotTime = 0.0f;
        } else if (reverse != reversed) {
            orbitFrom = Current();
            orbitTime = 0.0f;
            orbiting = true;
        }
        reversed = reverse;

        if (orbiting) {
            Orbit(player, face, right, shot, a_interval);
        } else {
            // the face in shot drifting off where the shot puts it, the aim catches up faster
            RE::NiPoint3 subject = face;
            if (reversed) {
                subject = player;
            }
            const float aimTime = Settings::values.smoothTime / GetCatchUp(Current(), shot, subject);
            Ease(eye, shot.eye, a_interval, Settings::values.smoothTime);
            Ease(heading, heading.value + std::remainder(shot.heading - heading.value, RE::NI_TWO_PI), a_interval, aimTime);
            Ease(elevation, shot.elevation, a_interval, aimTime);
            Ease(fov, shot.fov, a_interval, Settings::values.smoothTime);
        }
    }

    ApplyShot();
    FUCK::UpdateCamera(this, a_interval);
}

// first person stays on eyes
void DialogueCamera::UpdateFirstPerson(float a_interval) {
    const auto& view = RE::PlayerCamera::GetSingleton()->cameraRoot->local;
    const float viewHeading = HeadingOf(view.rotate);
    const float viewElevation = ElevationOf(view.rotate);
    float target = GetPlayerFov();

    FUCK::CameraOffsets offsets;
    if (closing) {
        closeTime += a_interval;
        const float t = std::min(closeTime / Settings::values.exitTime, 1.0f);
        if (t >= 1.0f) {
            Stop();
            return;
        }
        const float blend = SmoothStep(t);
        fov.value = std::lerp(blendFrom.fov, target, blend);
        offsets.orbit = std::remainder(viewHeading - blendFrom.heading, RE::NI_TWO_PI) * (1.0f - blend);
        offsets.pitch = (blendFrom.elevation - viewElevation) * (1.0f - blend);
    } else {
        if (auto* speaker = GetSpeaker()) {
            const auto& framing = Settings::Get(Settings::values.profile);
            float zoom = framing.zoom;
            if (IsTalking(speaker)) {
                zoom = framing.talkZoom;
            }
            const RE::NiPoint3 face = speaker->GetLookingAtLocation();
            const float distance = view.translate.GetDistance(face);
            target = std::min(GetFovFor(GetZoom(speaker, zoom), distance), target);

            // their face on, eyes on the upper third (master shots 11.1, 7.3)
            Shot wanted;
            wanted.eye = view.translate;
            wanted.fov = target;
            Aim(wanted, face - view.translate - RE::NiPoint3{0.0f, 0.0f, distance * GetHalfHeightTan(target) / 3.0f});
            const Shot now{view.translate, heading.value, elevation.value, fov.value};
            const float aimTime = Settings::values.smoothTime / GetCatchUp(now, wanted, face);
            Ease(heading, heading.value + std::remainder(wanted.heading - heading.value, RE::NI_TWO_PI), a_interval, aimTime);
            Ease(elevation, wanted.elevation, a_interval, aimTime);
        }
        Ease(fov, target, a_interval, Settings::values.smoothTime);
        offsets.orbit = std::remainder(viewHeading - heading.value, RE::NI_TWO_PI);
        offsets.pitch = elevation.value - viewElevation;
    }

    offsets.fov = fov.value;
    FUCK::SetCameraOffsets(this, offsets);
    FUCK::UpdateCamera(this, a_interval);
}

// first person's offsets off before the game moves its camera
void DialogueCamera::Revert() {
    if (active && firstPerson && FUCK::IsCameraSessionActive(this)) {
        FUCK::RevertCamera(this);
    }
}

// shot as offsets on the held base (Core::Compose)
void DialogueCamera::ApplyShot() {
    const RE::NiPoint3 base = startCamera + (RE::PlayerCharacter::GetSingleton()->GetPosition() - startPlayer);
    RE::NiMatrix3 rotate;
    rotate.EulerAnglesToAxesZXY(-elevation.value, 0.0f, heading.value);
    FUCK::CameraOffsets offsets;
    offsets.translate = rotate.Transpose() * (eye.value - base);
    offsets.orbit = std::remainder(startHeading - heading.value, RE::NI_TWO_PI);
    offsets.pitch = elevation.value - startElevation;
    offsets.fov = fov.value;
    FUCK::SetCameraOffsets(this, offsets);
}

// dialogue keeps input
void DialogueCamera::OnCameraUpdate(FUCK::CameraControlState& a_state, float) {
    a_state.inputAllowed = false;
}

void DialogueCamera::OnCameraTakenOver() {
    DepthOfField::Stop();
    active = false;
    closing = false;
}

// barter (spii)
void DialogueCamera::OnCameraPaused() {
    paused = true;
    DepthOfField::Stop();
}

// back from barter, straight to the reply list
void DialogueCamera::OnCameraResumed() {
    paused = false;
    resumedFor = 0.0f;
    if (firstPerson) {
        return;
    }

    lastPlayer = RE::PlayerCharacter::GetSingleton()->GetPosition();
    if (auto* speaker = GetSpeaker()) {
        reversed = Settings::values.style != Settings::Style::kOverShoulder;
        const RE::NiPoint3 player = RE::PlayerCharacter::GetSingleton()->GetLookingAtLocation();
        const RE::NiPoint3 face = speaker->GetLookingAtLocation();
        size = GetPlannedSize(reversed);
        lastShot = GetStyleShot(reversed, speaker, player, face, RightOf(player, face) * side, size);
        Cut(lastShot);
        blockedFor = 0.0f;
        shotTime = 0.0f;
        orbiting = false;
        ApplyShot();
    }
}

RE::Actor* DialogueCamera::GetSpeaker() {
    auto* topics = RE::MenuTopicManager::GetSingleton();
    auto speaker = topics->speaker.get();
    if (!speaker) {
        speaker = topics->lastSpeaker.get();
    }
    if (!speaker) {
        return nullptr;
    }
    return speaker->As<RE::Actor>();
}
RE::Actor* DialogueCamera::GetFocus() const {

    // an orbit keeps the one it's leaving in focus for its first half
    bool player = reversed;
    if (orbiting && orbitTime < Settings::values.orbitTime * 0.5f) {
        player = !player;
    }
    if (player) {
        return RE::PlayerCharacter::GetSingleton();
    }
    return GetSpeaker();
}

RE::BSEventNotifyControl DialogueCamera::ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) {
    if (a_event->menuName == RE::DialogueMenu::MENU_NAME) {
        if (a_event->opening) {
            Start();
        } else {
            Close();
        }
    }
    return RE::BSEventNotifyControl::kContinue;
}