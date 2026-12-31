#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "ViewportTools.h"
#include "EditorToolbarRegistry.h"
#include "ViewportChrome.h"
#include "ViewportOverlayText.h"
#include "Foundation/Math/DebugTextColor.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/ImGuizmo/ImGuizmo.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Runtime/Scene/Components/DirectionalLightComponent.h"
#include "Runtime/Scene/Components/SkyAtmosphereComponent.h"
#include "Runtime/Scene/Components/SkyLightComponent.h"
#include "Runtime/Scene/Components/ExponentialHeightFogComponent.h"
#include "Runtime/Scene/Components/SkyRendererComponent.h"
#include "Runtime/Scene/Components/FogComponent.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Runtime/Scene/Components/ColliderComponent.h"
#include "Runtime/Scene/Components/RigidBodyComponent.h"
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <set>
#include <limits>
#include <cstdio>

namespace NexusEngine {
ViewportTools::ViewportTools(EditorSession& session, PropertyEditService& properties)
    : session_(session), properties_(properties), gizmo_(session, properties) {
    // 起動元だけが指定できる初期表示。レベルの物理設定や他のエディターには影響しない。
    char colliderMode[2]{};
    size_t modeLength = 0;
    if (getenv_s(&modeLength, colliderMode, sizeof(colliderMode), "NEXUS_EDITOR_COLLIDERS") == 0 &&
        modeLength == sizeof(colliderMode) && colliderMode[0] >= '0' && colliderMode[0] <= '2') {
        colliderDisplay_ = colliderMode[0] - '0';
    }
    const auto add = [&](const char* id, const char* label, ViewportToolGlyph glyph, int mode, int key, const char* shortcut, const char* group) {
        EditorCommandRegistry::Command command;
        command.execute = [this,id,mode] { ActivateTool(id,mode); };
        command.canExecute = [this] { return !session_.IsPlaying() && !IsManipulating() && !navigating_; };
        command.isChecked = [this,id] { return activeTool_ == id; };
        toolRegistry_.Register({id,label,id,group,glyph,key,shortcut,{}},std::move(command));
    };
    add("viewport.select","viewport.select",ViewportToolGlyph::Select,-1,0,"","selection");
    add("viewport.translate","viewport.translate",ViewportToolGlyph::Translate,0,ImGuiKey_W,"W","transform");
    add("viewport.rotate","viewport.rotate",ViewportToolGlyph::Rotate,1,ImGuiKey_E,"E","transform");
    add("viewport.scale","viewport.scale",ViewportToolGlyph::Scale,2,ImGuiKey_R,"R","transform");
}
void ViewportTools::ActivateTool(const std::string& id, int transformMode) {
    properties_.Commit(); activeTool_ = id; mode_ = transformMode;
}
bool ViewportTools::RegisterTool(ViewportToolDescriptor tool, std::function<void()> activate) {
    const auto id = tool.id;
    EditorCommandRegistry::Command command;
    command.execute = [this,id,activate=std::move(activate)] { ActivateTool(id,-1); if(activate) activate(); };
    command.canExecute = [this] { return !session_.IsPlaying() && !IsManipulating() && !navigating_; };
    command.isChecked = [this,id] { return activeTool_ == id; };
    return toolRegistry_.Register(std::move(tool),std::move(command));
}
ReflectionValue ViewportTools::CaptureForReinstancing() {
    gizmo_.Commit();
    ImGuizmo::Enable(false); ImGuizmo::Enable(true);
    return ReflectionValue(ReflectionValue::Object{
        {"camera", CaptureReflection(std::array<float, 5>{position_.x, position_.y, position_.z, yaw_, pitch_})},
        {"viewSettings", CaptureReflection(std::array<float, 2>{cameraSpeed_, fieldOfView_})},
        {"snapSteps", CaptureReflection(snapSteps_)},
        {"localSpace", CaptureReflection(localSpace_)}, {"snapping", CaptureReflection(snapping_)},
        {"guides", CaptureReflection(guidesVisible_)}, {"diagnostics", CaptureReflection(showDiagnostics_)},
        {"previewSize", CaptureReflection(previewSize_)},
        {"performanceStats", CaptureReflection(showPerformanceStats_)},
        {"debugMessages", CaptureReflection(showDebugMessages_)},
        {"colliderDisplay", CaptureReflection(colliderDisplay_)}, {"disabledColliders", CaptureReflection(disabledColliders_)},
        {"activeTool", CaptureReflection(activeTool_)}, {"mode", CaptureReflection(mode_)}, {"gizmo", CaptureReflection(gizmoVisible_)}});
}
void ViewportTools::RestoreAfterReinstancing(const ReflectionValue& snapshot) {
    std::array<float, 5> camera{}; RestoreReflection(snapshot.At("camera"), camera);
    position_ = {camera[0], camera[1], camera[2]}; yaw_ = camera[3]; pitch_ = camera[4];
    RestoreReflection(snapshot.At("mode"), mode_);
    activeTool_ = mode_ < 0 ? "viewport.select" : mode_ == 1 ? "viewport.rotate" : mode_ == 2 ? "viewport.scale" : "viewport.translate";
    if(const auto& values = std::get<ReflectionValue::Object>(snapshot.data); values.contains("activeTool")) RestoreReflection(values.at("activeTool"),activeTool_);
    // 再登録されなかった拡張Toolを選択状態のまま残さない。
    if(std::ranges::none_of(toolRegistry_.Tools(),[&](const auto& tool) { return tool.id == activeTool_; })) { activeTool_ = "viewport.select"; mode_ = -1; }
    RestoreReflection(snapshot.At("gizmo"), gizmoVisible_);
    // 古いコードで取得したスナップショットからも復元できるよう、新規項目は存在を確認する。
    const auto& fields = std::get<ReflectionValue::Object>(snapshot.data);
    if(fields.contains("viewSettings")) {
        std::array<float, 2> settings{}; RestoreReflection(snapshot.At("viewSettings"), settings);
        cameraSpeed_ = settings[0]; fieldOfView_ = settings[1];
        RestoreReflection(snapshot.At("snapSteps"), snapSteps_);
        RestoreReflection(snapshot.At("localSpace"), localSpace_); RestoreReflection(snapshot.At("snapping"), snapping_);
        RestoreReflection(snapshot.At("guides"), guidesVisible_); RestoreReflection(snapshot.At("diagnostics"), showDiagnostics_);
        RestoreReflection(snapshot.At("previewSize"), previewSize_);
    }
    if (fields.contains("performanceStats")) RestoreReflection(fields.at("performanceStats"), showPerformanceStats_);
    if (fields.contains("debugMessages")) RestoreReflection(fields.at("debugMessages"), showDebugMessages_);
    if(fields.contains("colliderDisplay")) {
        RestoreReflection(fields.at("colliderDisplay"), colliderDisplay_);
        colliderDisplay_ = std::clamp(colliderDisplay_, 0, 2);
    }
    if(fields.contains("disabledColliders")) {
        RestoreReflection(fields.at("disabledColliders"), disabledColliders_);
    }
    generation_ = session_.Generation();
}
namespace {
constexpr float kIconRadius = 14;
struct ClipPoint { float x, y, z, w; };
ClipPoint ToClip(Vector3 p, const Matrix4x4& m) {
    return {p.x*m.At(0,0)+p.y*m.At(1,0)+p.z*m.At(2,0)+m.At(3,0),
        p.x*m.At(0,1)+p.y*m.At(1,1)+p.z*m.At(2,1)+m.At(3,1),
        p.x*m.At(0,2)+p.y*m.At(1,2)+p.z*m.At(2,2)+m.At(3,2),
        p.x*m.At(0,3)+p.y*m.At(1,3)+p.z*m.At(2,3)+m.At(3,3)};
}
bool Finite(ClipPoint p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && std::isfinite(p.w); }
ImVec2 Screen(ClipPoint p, float x, float y, float width, float height) {
    return {x+(p.x/p.w+1)*width*.5f, y+(1-p.y/p.w)*height*.5f};
}
// Clip in homogeneous D3D space, including segments crossing the eye/near plane.
void GuideLine(ImDrawList& draw, Vector3 a, Vector3 b, const Matrix4x4& vp,
    float x, float y, float width, float height, ImU32 color) {
    auto ca = ToClip(a,vp), cb = ToClip(b,vp);
    if(!Finite(ca) || !Finite(cb)) return;
    const float da[]{ca.x+ca.w,ca.w-ca.x,ca.y+ca.w,ca.w-ca.y,ca.z,ca.w-ca.z,ca.w-1e-5f};
    const float db[]{cb.x+cb.w,cb.w-cb.x,cb.y+cb.w,cb.w-cb.y,cb.z,cb.w-cb.z,cb.w-1e-5f};
    float low = 0, high = 1;
    for(size_t i=0;i<7;++i) {
        if(da[i]<0 && db[i]<0) return;
        if(da[i]<0) low=std::max(low,da[i]/(da[i]-db[i]));
        if(db[i]<0) high=std::min(high,da[i]/(da[i]-db[i]));
    }
    if(low>high) return;
    const auto at=[&](float t) { return ClipPoint{ca.x+(cb.x-ca.x)*t,ca.y+(cb.y-ca.y)*t,
        ca.z+(cb.z-ca.z)*t,ca.w+(cb.w-ca.w)*t}; };
    draw.AddLine(Screen(at(low),x,y,width,height),Screen(at(high),x,y,width,height),color,1.5f);
}
enum class SceneIconKind { Camera, DirectionalLight, Atmosphere, SkyLight, HeightFog, Sky, Fog };
struct SceneIcon { Entity entity; ClipPoint clip; SceneIconKind kind; bool enabled; };
const char* IconName(SceneIconKind kind) {
    switch(kind) {
    case SceneIconKind::Camera: return "Camera";
    case SceneIconKind::DirectionalLight: return "Directional Light";
    case SceneIconKind::Atmosphere: return "Sky Atmosphere";
    case SceneIconKind::SkyLight: return "Sky Light";
    case SceneIconKind::HeightFog: return "Exponential Height Fog";
    case SceneIconKind::Sky: return "Sky Renderer";
    case SceneIconKind::Fog: return "Distance Fog";
    }
    return "";
}
ImU32 IconColor(SceneIconKind kind) {
    switch(kind) {
    case SceneIconKind::Camera: return IM_COL32(100,205,255,220);
    case SceneIconKind::DirectionalLight: return IM_COL32(255,225,110,220);
    case SceneIconKind::Atmosphere: case SceneIconKind::Sky: return IM_COL32(110,185,255,220);
    case SceneIconKind::SkyLight: return IM_COL32(150,235,225,220);
    case SceneIconKind::HeightFog: case SceneIconKind::Fog: return IM_COL32(195,180,235,220);
    }
    return IM_COL32_WHITE;
}
std::vector<SceneIcon> SceneIcons(Scene& scene, const Matrix4x4& vp, EditorSession& session) {
    std::vector<SceneIcon> icons;
    scene.ForEach<TransformComponent>([&](Entity entity, TransformComponent& transform) {
        if (session.ViewportRestriction(entity.GetId()).hidden) {
            return;
        }
        // One representative icon per Entity, including the combined Create Sky setup.
        // Picking the Entity exposes all of its components in Properties.
        SceneIconKind kind;
        bool enabled;
        if(const auto* camera=entity.GetComponent<CameraComponent>()) { kind=SceneIconKind::Camera; enabled=camera->enabled; }
        else if(const auto* light=entity.GetComponent<DirectionalLightComponent>()) { kind=SceneIconKind::DirectionalLight; enabled=light->enabled; }
        else if(const auto* atmosphere=entity.GetComponent<SkyAtmosphereComponent>()) { kind=SceneIconKind::Atmosphere; enabled=atmosphere->enabled; }
        else if(const auto* skyLight=entity.GetComponent<SkyLightComponent>()) { kind=SceneIconKind::SkyLight; enabled=skyLight->enabled; }
        else if(const auto* heightFog=entity.GetComponent<ExponentialHeightFogComponent>()) { kind=SceneIconKind::HeightFog; enabled=heightFog->enabled; }
        else if(const auto* sky=entity.GetComponent<SkyRendererComponent>()) { kind=SceneIconKind::Sky; enabled=sky->enabled; }
        else if(const auto* fog=entity.GetComponent<FogComponent>()) { kind=SceneIconKind::Fog; enabled=fog->enabled; }
        else return;
        const auto clip=ToClip({transform.worldMatrix.At(3,0),transform.worldMatrix.At(3,1),transform.worldMatrix.At(3,2)},vp);
        if(!Finite(clip) || clip.w<=1e-5f || clip.z<0 || clip.z>clip.w ||
            std::abs(clip.x)>clip.w || std::abs(clip.y)>clip.w) return;
        icons.push_back({entity,clip,kind,enabled});
    });
    std::stable_sort(icons.begin(),icons.end(),[](const auto& a,const auto& b) { return a.clip.z/a.clip.w>b.clip.z/b.clip.w; });
    return icons;
}
Vector3 Point(Vector3 p, const Matrix4x4& m, float w = 1) {
    return {p.x*m.At(0,0)+p.y*m.At(1,0)+p.z*m.At(2,0)+w*m.At(3,0),
        p.x*m.At(0,1)+p.y*m.At(1,1)+p.z*m.At(2,1)+w*m.At(3,1),
        p.x*m.At(0,2)+p.y*m.At(1,2)+p.z*m.At(2,2)+w*m.At(3,2)};
}
std::optional<Vector3> Unproject(Vector3 point, const Matrix4x4& matrix) {
    auto result = Point(point, matrix);
    const float w = point.x*matrix.At(0,3)+point.y*matrix.At(1,3)+point.z*matrix.At(2,3)+matrix.At(3,3);
    if(!std::isfinite(w) || std::abs(w) < 1e-8f) return {};
    result = result / w;
    if(!std::isfinite(result.x) || !std::isfinite(result.y) || !std::isfinite(result.z)) return {};
    return result;
}
bool HitBox(Vector3 origin, Vector3 direction, Vector3 low, Vector3 high, float maximum) {
    float begin = 0, end = maximum;
    const float o[]{origin.x,origin.y,origin.z}, d[]{direction.x,direction.y,direction.z};
    const float lo[]{low.x,low.y,low.z}, hi[]{high.x,high.y,high.z};
    for(size_t axis = 0; axis < 3; ++axis) {
        if(std::abs(d[axis]) < 1e-9f) { if(o[axis] < lo[axis] || o[axis] > hi[axis]) return false; continue; }
        float a = (lo[axis]-o[axis])/d[axis], b = (hi[axis]-o[axis])/d[axis];
        if(a > b) std::swap(a,b);
        begin = std::max(begin,a); end = std::min(end,b); if(end < begin) return false;
    }
    return true;
}
Vector3 Vertex(const MeshAssetData& mesh, uint32_t index) {
    float xyz[3]; std::memcpy(xyz, mesh.vertexData.data() + static_cast<size_t>(index)*mesh.vertexStride, sizeof(xyz));
    return {xyz[0],xyz[1],xyz[2]};
}
uint32_t Index(const MeshAssetData& mesh, size_t index) {
    if(mesh.indexFormat == IndexFormat::UInt16) { uint16_t value; std::memcpy(&value, mesh.indexData.data()+index*2,2); return value; }
    uint32_t value; std::memcpy(&value, mesh.indexData.data()+index*4,4); return value;
}
std::optional<float> HitTriangle(Vector3 origin, Vector3 direction, Vector3 a, Vector3 b, Vector3 c) {
    const auto edge1 = b-a, edge2 = c-a, p = Vector3::Cross(direction,edge2);
    const float determinant = Vector3::Dot(edge1,p);
    if(std::abs(determinant) < 1e-9f) return {};
    const auto t = origin-a; const float u = Vector3::Dot(t,p)/determinant;
    if(u < 0 || u > 1) return {};
    const auto q = Vector3::Cross(t,edge1); const float v = Vector3::Dot(direction,q)/determinant;
    if(v < 0 || u+v > 1) return {};
    const float distance = Vector3::Dot(edge2,q)/determinant;
    return distance > 0 ? std::optional<float>(distance) : std::nullopt;
}
}
void ViewportTools::SetModel(const ModelAssetData& model, const ModelInstance& pose) {
    triangleBlocks_.assign(model.meshes.size(), {});
    model_ = &model; pose_ = &pose; bounds_.assign(model.meshes.size(), {});
    for(size_t i = 0; i < model.meshes.size(); ++i) {
        const auto& mesh = model.meshes[i];
        if(mesh.vertexStride < sizeof(float)*3 || mesh.vertexData.size() < mesh.vertexStride) continue;
        auto& bound = bounds_[i]; bound.low = bound.high = Vertex(mesh,0); bound.valid = true;
        for(size_t vertex = 1; vertex < mesh.vertexData.size()/mesh.vertexStride; ++vertex) {
            const auto p = Vertex(mesh,static_cast<uint32_t>(vertex));
            bound.low = {std::min(bound.low.x,p.x), std::min(bound.low.y,p.y), std::min(bound.low.z,p.z)};
            bound.high = {std::max(bound.high.x,p.x), std::max(bound.high.y,p.y), std::max(bound.high.z,p.z)};
        }
        // 同じインデックス範囲もsubmeshごとに頂点offsetが異なり得る。
        const size_t count = mesh.indexData.size() / (mesh.indexFormat == IndexFormat::UInt16 ? 2 : 4);
        for(const auto& sub : mesh.submeshes) {
            if(sub.firstIndex > count || sub.indexCount > count - sub.firstIndex) {
                continue;
            }
            for(size_t j = 0; j < sub.indexCount; ++j) {
                if(j % 192 == 0) {
                    triangleBlocks_[i].emplace_back();
                }
                const auto v = static_cast<int64_t>(Index(mesh, sub.firstIndex + j)) + sub.vertexOffset;
                if(v < 0 || static_cast<size_t>(v) >= mesh.vertexData.size() / mesh.vertexStride) {
                    continue;
                }
                auto& block = triangleBlocks_[i].back();
                const auto p = Vertex(mesh, static_cast<uint32_t>(v));
                if(!block.valid) {
                    block = {p, p, true};
                } else {
                    block.low = {std::min(block.low.x,p.x), std::min(block.low.y,p.y), std::min(block.low.z,p.z)};
                    block.high = {std::max(block.high.x,p.x), std::max(block.high.y,p.y), std::max(block.high.z,p.z)};
                }
            }
        }
    }
}
bool ViewportTools::IsObservingPlay() const noexcept {
    return session_.IsPlaying() && observerPlayEpoch_ == session_.PlayEpoch();
}

void ViewportTools::Prepare(RenderScene& frame, float aspect) {
    frame_ = &frame;
    // 選択は編集文書内のみ有効。統合モデルの再構築後もローカル番号を使う。
    if (partGeneration_ != session_.Generation() || partOwner_ != session_.GetSelection() ||
        session_.Selection().All().size() != 1 || session_.IsPlaying() || session_.HasAnimationPreview()) {
        selectedPart_.reset();
    }
    for (auto& item : frame.primitives) {
        item.selectedSubmesh = item.selected ? selectedPart_ : std::nullopt;
    }
    if (session_.IsPlaying()) {
        // 実行中のWorldを抽出した後、Editorへ表示する描画カメラだけを差し替える。
        if (IsObservingPlay()) {
            frame.camera = ResolveEditCamera(aspect);
        } else {
            navigating_ = rightPressed_ = panning_ = false;
        }
        return;
    }
    if(session_.HasAnimationPreview() && frame.camera) {
        return;
    }
    // CameraのないSceneのanimation previewでもEditor Cameraを供給する。
    // scene Cameraがある場合は上で保持し、アニメーションしたFOVを上書きしない。
    PrepareCameraGuides(aspect);
    if(generation_ != session_.Generation()) {
        generation_ = session_.Generation(); position_ = {0,2,-10}; yaw_ = pitch_ = 0;
        // 編集開始時の視点は既存の主カメラへ合わせる。複数配置でも編集は継続できる。
        if(!frame.camera) if(auto* level = session_.GetLevel(); level && level->GetScene()) {
            bool found = false;
            level->GetScene()->ForEach<TransformComponent, CameraComponent>([&](Entity, TransformComponent& transform, CameraComponent& camera) {
                if(found || !camera.enabled || !camera.primary) return;
                const auto forward = Point({0,0,1}, transform.worldMatrix, 0).Normalized();
                if(!TryInverse(transform.worldMatrix) || !std::isfinite(forward.y)) return;
                position_ = Point({}, transform.worldMatrix);
                yaw_ = std::atan2(forward.x,forward.z); pitch_ = -std::asin(std::clamp(forward.y,-1.0f,1.0f));
                found = true;
            });
        }
        if(frame.camera) if(auto world = TryInverse(frame.camera->viewMatrix)) {
            position_ = Point({},*world); const auto forward = Point({0,0,1},*world,0).Normalized();
            yaw_ = std::atan2(forward.x,forward.z); pitch_ = -std::asin(std::clamp(forward.y,-1.0f,1.0f));
        }
    }
    frame.camera = ResolveEditCamera(aspect);
}

////////////////////////////////////////////////////////////////////////////////
// 現在の編集Cameraを読み取る。Play/Preview中にも視点を動かさず利用できる
////////////////////////////////////////////////////////////////////////////////
std::optional<RenderCamera> ViewportTools::ResolveEditCamera(float aspect) const {
    const auto world = MakeAffineMatrix(Vector3::One(), Quaternion::FromEulerRadians({pitch_,yaw_,0}), position_);
    const auto view = TryInverse(world);
    if(!view || aspect <= 0) {
        return {};
    }
    const auto projection = MakePerspectiveFovMatrix(fieldOfView_*0.01745329252f,aspect,0.05f,100000.0f);
    return RenderCamera{{}, *view, projection, Multiply(*view,projection)};
}
bool ViewportTools::Pick(float x, float y, bool toggle, bool additive) {
    if (session_.IsPlaying() || session_.HasAnimationPreview() || IsManipulating() || gizmoOwnsMouse_ ||
        blockedUntilRelease_ || !frame_ || !frame_->camera || !std::isfinite(x) || !std::isfinite(y) ||
        x < 0 || x > 1 || y < 0 || y > 1) {
        return false;
    }
    if (submeshMode_) {
        const auto hit = QuerySurface(x, y, true);
        auto* level = session_.GetLevel();
        if (hit && level && level->GetScene()) {
            auto entity = level->GetScene()->GetEntity(hit->entity);
            if (const auto* owner = entity.GetComponent<PersistentIdComponent>()) {
                properties_.Commit();
                if (!additive || toggle || !session_.Selection().Contains(owner->value)) {
                    session_.Selection().Select(owner->value, toggle || additive);
                }
                if (!session_.Selection().Contains(owner->value) || session_.Selection().All().size() != 1) {
                    selectedPart_.reset();
                    return true;
                }
                partOwner_ = owner->value;
                partGeneration_ = session_.Generation();
                selectedPart_ = hit->part;
                return true;
            }
        }
        if (!toggle && !additive) {
            selectedPart_.reset();
            session_.Selection().Clear();
        }
        return false;
    }
    const auto id = HitTest(x, y);
    properties_.Commit();
    if (id.IsValid()) {
        if (!additive || toggle || !session_.Selection().Contains(id)) {
            session_.Selection().Select(id, toggle || additive);
        }
        return true;
    }
    if (!toggle && !additive) {
        session_.Selection().Clear();
    }
    return false;
}
std::optional<std::array<float, 2>> ViewportTools::TakeContextClick() {
    const auto click = contextClick_;
    contextClick_.reset();
    return click;
}
PersistentId ViewportTools::HitTest(float x, float y) const {
    if(session_.IsPlaying() || session_.HasAnimationPreview() || IsManipulating() || gizmoOwnsMouse_ || blockedUntilRelease_ || !frame_ || !frame_->camera ||
        !std::isfinite(x) || !std::isfinite(y) || x < 0 || x > 1 || y < 0 || y > 1) return {};
    auto* level = session_.GetLevel();
    if(guidesVisible_ && level && level->GetScene() && viewportWidth_>0 && viewportHeight_>0) {
        auto icons=SceneIcons(*level->GetScene(),frame_->camera->viewProjectionMatrix,session_);
        // Icons are overlays; the frontmost visible icon wins before mesh picking.
        for(auto it=icons.rbegin();it!=icons.rend();++it) {
            if (session_.ViewportRestriction(it->entity.GetId()).BlocksPicking()) {
                continue;
            }
            const auto p=Screen(it->clip,0,0,viewportWidth_,viewportHeight_);
            const float dx=x*viewportWidth_-p.x, dy=y*viewportHeight_-p.y;
            if(dx*dx+dy*dy>kIconRadius*kIconRadius) continue;
            if(auto* id=it->entity.GetComponent<PersistentIdComponent>()) {
                const auto value=id->value;
                return value;
            }
        }
    }
    const auto hit = QuerySurface(x, y, true);
    if (hit && level && level->GetScene()) {
        const auto entity = level->GetScene()->GetEntity(hit->entity);
        if (const auto* persistent = entity.GetComponent<PersistentIdComponent>()) {
            return persistent->value;
        }
    }
    return {};
}

std::optional<std::pair<Vector3, Vector3>> ViewportTools::ViewRay(float x, float y) const {
    if (!frame_ || !frame_->camera || !std::isfinite(x) || !std::isfinite(y) || x < 0 || x > 1 || y < 0 || y > 1) {
        return {};
    }
    const auto inverse = TryInverse(frame_->camera->viewProjectionMatrix);
    if (!inverse) {
        return {};
    }
    const auto near = Unproject({2*x-1,1-2*y,0},*inverse);
    const auto far = Unproject({2*x-1,1-2*y,1},*inverse);
    if (!near || !far) {
        return {};
    }
    return std::pair{*near, (*far-*near).Normalized()};
}

std::optional<ViewportTools::SurfaceHit> ViewportTools::QuerySurface(float x, float y, bool selectableOnly) const {
    const auto viewRay = ViewRay(x, y);
    if (!viewRay || !model_ || !pose_) {
        return {};
    }
    const auto& [near, direction] = *viewRay;
    float closest = std::numeric_limits<float>::max();
    std::optional<SurfaceHit> surface;
    // 描画用スナップショットの三角形を使い、ColliderやGPU readbackを必要としない。
    for(const auto& object : frame_->primitives) {
        const EntityId id{static_cast<uint32_t>(object.sourceObject.value), static_cast<uint32_t>(object.sourceObject.value >> 32)};
        const auto restriction = session_.ViewportRestriction(id);
        if (restriction.hidden || (selectableOnly && restriction.locked)) {
            continue;
        }
        ModelInstance sampled;
        const ModelInstance* objectPose = pose_;
        if(object.animation && sampled.Initialize(*model_) &&
            sampled.Sample(object.animation->index, object.animation->time, object.animation->loop)) objectPose = &sampled;
        const auto& transforms = objectPose->GetNodeWorldTransforms();
        std::vector<std::vector<Vector3>> deformed(model_->meshes.size());
        std::vector<Bounds> deformedBounds(model_->meshes.size());
        for(size_t node = 0; node < model_->nodes.size() && node < transforms.size(); ++node) {
        if(object.nodeIndex != PrimitiveRenderItem::kAllNodes && object.nodeIndex != node) continue;
        if(node < object.nodeBegin || node >= object.nodeEnd) continue;
        for(auto meshIndex : model_->nodes[node].meshIndices) {
            if(meshIndex >= bounds_.size() || !bounds_[meshIndex].valid) continue;
            const auto& mesh = model_->meshes[meshIndex];
            const bool skinned = mesh.skinIndex != MeshAssetData::kNoSkin;
            if(skinned && deformed[meshIndex].empty()) {
                const auto* palette = objectPose->GetSkinPalette(mesh.skinIndex);
                if(!palette || mesh.vertexStride != sizeof(ModelVertex)) continue;
                auto& positions = deformed[meshIndex];
                auto& bound = deformedBounds[meshIndex];
                for(size_t vertex = 0; vertex < mesh.vertexData.size()/mesh.vertexStride; ++vertex) {
                    ModelVertex input;
                    std::memcpy(&input, mesh.vertexData.data()+vertex*mesh.vertexStride, sizeof(input));
                    Vector3 position{};
                    for(size_t joint = 0; joint < 4; ++joint) {
                        const float index = input.jointIndices[joint];
                        if(!std::isfinite(index) || index < 0 || index >= static_cast<float>(palette->size())) continue;
                        position = position + Point({input.position[0],input.position[1],input.position[2]},
                            (*palette)[static_cast<size_t>(index)]) * input.jointWeights[joint];
                    }
                    positions.push_back(position);
                    if(!bound.valid) { bound.low = bound.high = position; bound.valid = true; }
                    else {
                        bound.low = {std::min(bound.low.x,position.x),std::min(bound.low.y,position.y),std::min(bound.low.z,position.z)};
                        bound.high = {std::max(bound.high.x,position.x),std::max(bound.high.y,position.y),std::max(bound.high.z,position.z)};
                    }
                }
            }
            const auto world = skinned ? object.worldMatrix : Multiply(transforms[node],object.worldMatrix);
            auto local = TryInverse(world);
            if(!local) continue;
            const auto origin = Point(near,*local), ray = Point(direction,*local,0);
            const auto& bound = skinned ? deformedBounds[meshIndex] : bounds_[meshIndex];
            if(!HitBox(origin,ray,bound.low,bound.high,closest)) continue;
            const size_t count = mesh.indexData.size()/(mesh.indexFormat == IndexFormat::UInt16 ? 2 : 4);
            const size_t vertices = mesh.vertexData.size()/mesh.vertexStride;
            const auto vertex = [&](uint32_t index) { return skinned ? deformed[meshIndex][index] : Vertex(mesh,index); };
            size_t blockIndex = 0;
            for (uint32_t part = 0; part < mesh.submeshes.size(); ++part) {
                const auto& sub = mesh.submeshes[part];
                if(sub.firstIndex > count || sub.indexCount > count-sub.firstIndex) continue;
                const size_t end = static_cast<size_t>(sub.firstIndex)+sub.indexCount;
                const auto firstBlock = blockIndex;
                blockIndex += (static_cast<size_t>(sub.indexCount) + 191) / 192;
                for(size_t triangle = sub.firstIndex; triangle+2 < end; triangle += 3) {
                    // 変形後の頂点には静的な境界を使わない。
                    if(!skinned && (triangle - sub.firstIndex) % 192 == 0) {
                        const auto& block = triangleBlocks_[meshIndex][firstBlock + (triangle - sub.firstIndex) / 192];
                        if(!block.valid || !HitBox(origin, ray, block.low, block.high, closest)) {
                            triangle += 189;
                            continue;
                        }
                    }
                    const int64_t a = static_cast<int64_t>(Index(mesh,triangle))+sub.vertexOffset;
                    const int64_t b = static_cast<int64_t>(Index(mesh,triangle+1))+sub.vertexOffset;
                    const int64_t c = static_cast<int64_t>(Index(mesh,triangle+2))+sub.vertexOffset;
                    if(a < 0 || b < 0 || c < 0 || static_cast<uint64_t>(a) >= vertices ||
                        static_cast<uint64_t>(b) >= vertices || static_cast<uint64_t>(c) >= vertices) continue;
                    const auto va = vertex(static_cast<uint32_t>(a));
                    const auto vb = vertex(static_cast<uint32_t>(b));
                    const auto vc = vertex(static_cast<uint32_t>(c));
                    const auto hit = HitTriangle(origin,ray,va,vb,vc);
                    if (hit && *hit < closest) {
                        closest = *hit;
                        auto normal = Vector3::Cross(Point(vb-va,world,0), Point(vc-va,world,0)).Normalized();
                        if (Vector3::Dot(normal,direction) > 0) {
                            normal = normal * -1.f;
                        }
                        surface = SurfaceHit{near + direction * closest, normal, closest,
                            {static_cast<uint32_t>(object.sourceObject.value), static_cast<uint32_t>(object.sourceObject.value >> 32)},
                            meshIndex, {meshIndex - object.meshBegin, part}};
                    }
                }
            }
        }
    }
    }
    return surface;
}

std::optional<ViewportTools::PlacementPose> ViewportTools::ResolvePlacement(
    float x, float y, Vector3 halfExtent, bool surfacePlacement) const {
    const auto ray = ViewRay(x, y);
    if (!ray) {
        return {};
    }
    const auto& [origin, direction] = *ray;
    const auto hit = surfacePlacement && placementSurfaceSnap_ ? QuerySurface(x, y) : std::nullopt;
    const float groundDistance = surfacePlacement && std::abs(direction.y) > .0001f ? -origin.y / direction.y : -1.f;
    const auto normal = hit ? hit->normal : Vector3::Up();
    auto position = hit ? hit->position : origin + direction * (groundDistance >= 0 ? groundDistance : placementDistance_);
    if (snapping_ && snapSteps_[0] > 0) {
        const auto snap = [step = snapSteps_[0]](float value) {
            return std::round(value / step) * step;
        };
        const Vector3 snapped{snap(position.x), snap(position.y), snap(position.z)};
        if (hit) {
            // 斜面の接平面内にグリッド補正を投影して、配置点の高さを維持する。
            const auto delta = snapped - position;
            position = position + delta - hit->normal * Vector3::Dot(delta, hit->normal);
        } else {
            position = snapped;
        }
    }
    Quaternion rotation;
    if (hit && placementAlignNormal_) {
        // Upからヒット面への最短回転。天井の反平行ケースだけ回転軸を固定する。
        const auto axis = Vector3::Cross(Vector3::Up(), normal);
        rotation = normal.y < -.9999f ? Quaternion{1.f, 0.f, 0.f, 0.f}
            : Quaternion{axis.x, axis.y, axis.z, 1.f + normal.y}.Normalized();
    }
    float support = 0.f;
    if ((hit || groundDistance >= 0) && placementBounds_) {
        const auto world = MakeAffineMatrix(Vector3::One(), rotation, {});
        support = halfExtent.x * std::abs(Vector3::Dot(normal, Point({1,0,0}, world, 0))) +
            halfExtent.y * std::abs(Vector3::Dot(normal, Point({0,1,0}, world, 0))) +
            halfExtent.z * std::abs(Vector3::Dot(normal, Point({0,0,1}, world, 0)));
    }
    return PlacementPose{position, position + normal * (support + (surfacePlacement ? placementOffset_ : 0.f)),
        normal, rotation};
}

void ViewportTools::DrawPlacementMarker(const PlacementPose& pose, Vector3 halfExtent, float x, float y,
    float width, float height) const {
    const auto& vp = frame_->camera->viewProjectionMatrix;
    const auto clip = ToClip(pose.contact, vp);
    if (clip.w <= 0) {
        return;
    }
    auto* draw = ImGui::GetWindowDrawList();
    const auto center = Screen(clip, x, y, width, height);
    draw->PushClipRect({x,y}, {x+width,y+height}, true);
    draw->AddCircleFilled(center, 7.f, IM_COL32(80, 215, 170, 85));
    constexpr auto color = IM_COL32(80, 215, 170, 210);
    draw->AddCircle(center, 7.f, color);
    GuideLine(*draw, pose.contact, pose.contact + pose.normal * .45f, vp, x, y, width, height, color);
    // ゴーストの境界はViewportオーバーレイにのみ描く。WorldやPickingに形状を登録しない。
    if (halfExtent.x > 0.f) {
        const auto world = MakeAffineMatrix(Vector3::One(), pose.rotation, pose.position);
        std::array<Vector3, 8> corners;
        for (size_t i = 0; i < corners.size(); ++i) {
            corners[i] = Point({i & 1 ? halfExtent.x : -halfExtent.x,
                i & 2 ? halfExtent.y : -halfExtent.y, i & 4 ? halfExtent.z : -halfExtent.z}, world);
        }
        for (size_t i = 0; i < corners.size(); ++i) {
            for (const size_t axis : {1, 2, 4}) {
                if (!(i & axis)) {
                    GuideLine(*draw, corners[i], corners[i | axis], vp, x, y, width, height, color);
                }
            }
        }
    }
    draw->PopClipRect();
}
bool ViewportTools::SelectRectangle(float left, float top, float right, float bottom, bool additive, bool toggle) {
    if (session_.IsPlaying() || session_.HasAnimationPreview() || !frame_ || !frame_->camera || !session_.GetLevel() ||
        !std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) || !std::isfinite(bottom)) {
        return false;
    }
    const float lowX = std::clamp(std::min(left, right), 0.f, 1.f);
    const float lowY = std::clamp(std::min(top, bottom), 0.f, 1.f);
    const float highX = std::clamp(std::max(left, right), 0.f, 1.f);
    const float highY = std::clamp(std::max(top, bottom), 0.f, 1.f);
    auto* scene = session_.GetLevel()->GetScene();
    if (!scene || lowX >= highX || lowY >= highY) {
        return false;
    }
    std::vector<PersistentId> hits;
    const auto append = [&](Entity entity) {
        if (session_.ViewportRestriction(entity.GetId()).BlocksPicking()) {
            return;
        }
        if (const auto* id = entity.GetComponent<PersistentIdComponent>(); id && std::ranges::find(hits, id->value) == hits.end()) {
            hits.push_back(id->value);
        }
    };
    const auto& vp = frame_->camera->viewProjectionMatrix;
    // 描画済みPrimitiveの投影境界を使う。非表示Objectを全Scene走査から拾い直さない。
    for (const auto& object : frame_->primitives) {
        const EntityId local{static_cast<uint32_t>(object.sourceObject.value), static_cast<uint32_t>(object.sourceObject.value >> 32)};
        auto entity = scene->GetEntity(local);
        if (!entity.IsAlive()) {
            continue;
        }
        const auto bounds = GetEntityLocalBounds(entity);
        float minX = std::numeric_limits<float>::max(), minY = minX;
        float maxX = -minX, maxY = -minX;
        bool projected = false;
        for (int corner = 0; corner < (bounds ? 8 : 1); ++corner) {
            const auto point = bounds ? Vector3{corner & 1 ? bounds->high.x : bounds->low.x,
                corner & 2 ? bounds->high.y : bounds->low.y, corner & 4 ? bounds->high.z : bounds->low.z} : Vector3{};
            const auto clip = ToClip(Point(point, object.worldMatrix), vp);
            if (!Finite(clip) || clip.w <= 1e-5f || clip.z < 0 || clip.z > clip.w) {
                continue;
            }
            const auto screen = Screen(clip, 0, 0, 1, 1);
            minX = std::min(minX, screen.x);
            minY = std::min(minY, screen.y);
            maxX = std::max(maxX, screen.x);
            maxY = std::max(maxY, screen.y);
            projected = true;
        }
        if (projected && minX <= highX && maxX >= lowX && minY <= highY && maxY >= lowY) {
            append(entity);
        }
    }
    if (guidesVisible_) {
        for (const auto& icon : SceneIcons(*scene, vp, session_)) {
            const auto screen = Screen(icon.clip, 0, 0, 1, 1);
            if (screen.x >= lowX && screen.x <= highX && screen.y >= lowY && screen.y <= highY) {
                append(icon.entity);
            }
        }
    }
    properties_.Commit();
    std::vector<PersistentId> selected;
    if (additive || toggle) {
        const auto previous = session_.Selection().All();
        selected.assign(previous.begin(), previous.end());
    }
    for (const auto id : hits) {
        const auto found = std::ranges::find(selected, id);
        if (toggle && found != selected.end()) {
            selected.erase(found);
        } else if (found == selected.end()) {
            selected.push_back(id);
        }
    }
    session_.Selection().Replace(selected);
    return true;
}
// 部分選択中はEntity全体を動かすGizmoと矩形選択を抑止する。
void ViewportTools::SetSubmeshMode(bool enabled) {
    properties_.Commit();
    submeshMode_ = enabled;
    selectedPart_.reset();
    marqueePending_ = false;
    marqueeSelecting_ = false;
}

bool ViewportTools::SubmeshMode() const {
    return submeshMode_;
}

bool ViewportTools::AssignDroppedMaterial(float x, float y, const std::string& reference) {
    if (reference.empty() || reference.starts_with("editor://") || generation_ != session_.Generation() ||
        session_.IsPlaying() || session_.HasAnimationPreview() || IsManipulating() ||
        gizmoOwnsMouse_ || blockedUntilRelease_) return false;
    if (submeshMode_) return Pick(x, y, false) && EditSelectedSubmesh(reference);

    auto* level = session_.GetLevel();
    const auto hit = QuerySurface(x, y, true);
    if (!hit || !level || !level->GetScene()) return false;
    auto entity = level->GetScene()->GetEntity(hit->entity);
    const auto* owner = entity.GetComponent<PersistentIdComponent>();
    const auto* renderer = entity.GetComponent<PrimitiveRenderComponent>();
    if (!owner || !renderer || !renderer->enabled) return false;
    const auto id = owner->value;
    const uint64_t source = (static_cast<uint64_t>(hit->entity.generation) << 32) | hit->entity.index;
    const auto item = std::ranges::find_if(frame_->primitives,
        [source](const auto& primitive) { return primitive.sourceObject.value == source; });
    if (item == frame_->primitives.end()) return false;

    // Slot zero uses the regular Material field. Other imported slots receive the same
    // asset through part bindings, scoped to the nodes actually drawn by this entity.
    std::set<SubmeshKey> parts;
    for (size_t node = item->nodeBegin; node < item->nodeEnd && node < model_->nodes.size(); ++node) {
        if (item->nodeIndex != PrimitiveRenderItem::kAllNodes && item->nodeIndex != node) continue;
        for (const auto mesh : model_->nodes[node].meshIndices) {
            if (mesh < item->meshBegin || mesh >= model_->meshes.size()) continue;
            const auto& spans = model_->meshes[mesh].submeshes;
            for (uint32_t index = 0; index < spans.size(); ++index) {
                if (spans[index].indexCount && spans[index].materialSlot != item->materialBegin)
                    parts.emplace(mesh - item->meshBegin, index);
            }
        }
    }
    // A previously overridden slot has a new GPU slot number, so keep binding it explicitly.
    SubmeshMaterials materials;
    materials.reserve(parts.size());
    for (const auto& part : parts) materials.emplace_back(part, reference);
    const std::array handles{PropertyHandle{id, "PrimitiveRender", "materialAsset"},
        PropertyHandle{id, "PrimitiveRender", "materialSlotName"},
        PropertyHandle{id, "PrimitiveRender", "submeshMaterials"}};
    const std::array<PropertyValue, 3> values{reference, std::string{}, SerializeSubmeshMaterials(materials)};
    properties_.Commit();
    properties_.Begin(handles);
    if (!properties_.PreviewValues(handles, values)) {
        properties_.Cancel();
        return false;
    }
    properties_.Commit();
    session_.Select(id);
    return true;
}

// 空参照は元の材質に戻す。全体を一つの履歴項目にして他の範囲の割り当ても復元する。
bool ViewportTools::EditSelectedSubmesh(const std::string& reference) {
    if (!session_.CanManipulateViewportSelection() || !selectedPart_ || session_.IsPlaying() || session_.HasAnimationPreview() ||
        partGeneration_ != session_.Generation() || partOwner_ != session_.GetSelection()) {
        return false;
    }
    auto entity = session_.GetSelectedEntity();
    const auto* renderer = entity.GetComponent<PrimitiveRenderComponent>();
    if (!renderer) {
        return false;
    }
    auto materials = renderer->submeshMaterials;
    const auto it = std::ranges::lower_bound(materials, *selectedPart_, {}, &SubmeshMaterials::value_type::first);
    if (it != materials.end() && it->first == *selectedPart_) {
        if (reference.empty()) {
            materials.erase(it);
        } else {
            it->second = reference;
        }
    } else if (!reference.empty()) {
        materials.emplace(it, *selectedPart_, reference);
    }
    if (materials == renderer->submeshMaterials) {
        return true;
    }
    const PropertyHandle handle{partOwner_, "PrimitiveRender", "submeshMaterials"};
    properties_.Commit();
    properties_.Begin(handle);
    if (!properties_.Preview(handle, SerializeSubmeshMaterials(materials))) {
        properties_.Cancel();
        return false;
    }
    properties_.Commit();
    return true;
}

void ViewportTools::RegisterToolbar(EditorToolbarRegistry& toolbar, std::function<bool()> visible) {
    // Keep toolbar registration declarative; all state and execution stay in this controller.
    toolbar.RegisterSection({"viewport.tools", 40, 6.5f, [this](const auto& text, const auto&) {
        DrawToolbarTools(text);
    }, visible});
    toolbar.RegisterSection({"viewport.submesh", 50, 2.3f, [this](const auto& text, const auto&) {
        DrawSubmeshSetting(text);
    }, visible});
    const std::array<const char*, 4> ids{"viewport.space", "viewport.snap", "viewport.camera", "viewport.display"};
    for (size_t index = 0; index < ids.size(); ++index) {
        const int item = static_cast<int>(index) + 3;
        toolbar.RegisterSection({ids[index], 60 + static_cast<int>(index) * 8, 2.3f,
            [this, item](const auto& text, const auto&) {
                DrawSetting(text, item);
            }, visible});
    }
}

void ViewportTools::DrawToolbarTools(const LocalizationService& text) {
    const auto style = UI::CurrentEditorTheme().viewportTools;
    const float scale = ImGui::GetFontSize() / 18.f;
    const float side = style.button * scale;
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    // Commands may register additional tools. Draw a stable snapshot of the current registry.
    const auto tools = toolRegistry_.Tools();
    const auto& commands = toolRegistry_.Commands();
    std::string group;
    bool first = true;
    ImGui::BeginDisabled(session_.IsPlaying() || session_.HasAnimationPreview());
    for (const auto& tool : tools) {
        const float gap = !first && group != tool.group ? style.groupSpacing * scale : style.spacing * scale;
        if (!first && ImGui::GetItemRectMax().x + gap + side <= right) {
            ImGui::SameLine(0.f, gap);
        }
        ImGui::PushID(tool.id.c_str());
        ImGui::BeginDisabled(!commands.CanExecute(tool.id));
        if (ViewportGlyphButton(tool.iconKey, "##Tool", {side, side}, tool.glyph, nullptr,
            commands.IsChecked(tool.id))) {
            commands.Execute(tool.id);
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted(text.Text(tool.labelKey).c_str());
            if (*commands.Shortcut(tool.id)) {
                ImGui::TextDisabled("%s", commands.Shortcut(tool.id));
            }
            ImGui::EndTooltip();
        }
        ImGui::PopID();
        group = tool.group;
        first = false;
    }
    ImGui::EndDisabled();
    // A tool click moves focus to the global toolbar rather than the old viewport child.
    // Reuse the same scoped shortcut dispatch here and in the viewport, never globally.
    DispatchToolShortcuts();
}

void ViewportTools::DispatchToolShortcuts() {
    const auto& io = ImGui::GetIO();
    if (!session_.IsPlaying() && !session_.HasAnimationPreview() && !io.AppFocusLost &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !io.WantTextInput && !navigating_ && !panning_ && !marqueePending_ &&
        !IsManipulating() && !ImGui::IsAnyItemActive()) {
        toolRegistry_.Commands().Dispatch(io.KeyCtrl, io.KeyShift, io.KeyAlt, [](int key) {
            return ImGui::IsKeyPressed(static_cast<ImGuiKey>(key), false);
        });
    }
}

void ViewportTools::DrawSubmeshSetting(const LocalizationService& text) {
    const auto style = UI::CurrentEditorTheme().viewportTools;
    const float side = style.button * ImGui::GetFontSize() / 18.f;
    ImGui::BeginDisabled(IsManipulating() || session_.IsPlaying() || session_.HasAnimationPreview());
    if (ViewportGlyphButton("scene.model", "##Submesh", {side, side}, ViewportToolGlyph::Other, nullptr, submeshMode_)) {
        SetSubmeshMode(!submeshMode_);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", text.Text("viewport.submesh").c_str());
    }
    ImGui::SameLine(0.f, 0.f);
    ViewportDetailArrow("##SubmeshDetails", "SubmeshOptions", side);
    if (ImGui::BeginPopup("SubmeshOptions")) {
        if (ImGui::MenuItem(text.Text("viewport.resetSubmesh").c_str(), nullptr, false, selectedPart_.has_value())) {
            EditSelectedSubmesh({});
        }
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
}

void ViewportTools::UpdateDiagnostics(const LocalizationService& text) {
    colliderLimitText_ = text.Text("viewport.colliderLimit");
    colliderSkippedText_ = text.Text("viewport.colliderSkipped");
    if (gizmoRejected_) {
        session_.Diagnostics().Set("gizmo", text.Text("viewport.gizmoRejected"));
    } else {
        session_.Diagnostics().Resolve("gizmo");
    }
}

void ViewportTools::DrawSetting(const LocalizationService& text, int item) {
    ImGui::BeginDisabled(IsManipulating() || (session_.IsPlaying() && item != 5 && item != 6));
    const float side = UI::CurrentEditorTheme().viewportTools.button * ImGui::GetFontSize()/18;
    static constexpr const char* keys[]{"viewport.translate","viewport.rotate","viewport.scale"};
    if(item < 0 || item == 3) {
        if(ViewportGlyphButton(localSpace_ ? "viewport.local" : "viewport.world", "##Space", {side,side}, ViewportToolGlyph::Coordinate,
            nullptr,localSpace_)) {
            localSpace_ = !localSpace_;
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s",text.Text(localSpace_ ? "viewport.local" : "viewport.world").c_str());
        ImGui::SameLine(0,0); ViewportDetailArrow("##SpaceDetails","ViewportSpace",side);
        if(ImGui::BeginPopup("ViewportSpace")) {
            if(ImGui::MenuItem(text.Text("viewport.local").c_str(),nullptr,localSpace_)) localSpace_ = true;
            if(ImGui::MenuItem(text.Text("viewport.world").c_str(),nullptr,!localSpace_)) localSpace_ = false;
            ImGui::EndPopup();
        }
    }
    // スナップの有効状態と刻みは、ギズモの入力処理が参照する同じ値を編集する。
    if(item < 0 || item == 4) {
        const bool snapClicked = ViewportGlyphButton("viewport.snap", "##Snap", {side,side}, ViewportToolGlyph::Snap,nullptr,snapping_);
        if(snapClicked) {
            snapping_ = !snapping_;
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s: %s",text.Text("viewport.snap").c_str(),
            text.Text(snapping_ ? "viewport.stateOn" : "viewport.stateOff").c_str());
        ImGui::SameLine(0,0); ViewportDetailArrow("##SnapDetails","ViewportSnap",side);
        if(ImGui::BeginPopup("ViewportSnap")) {
            ImGui::Checkbox(text.Text("viewport.snapEnabled").c_str(), &snapping_);
            ImGui::Checkbox(text.Text("place.surfaceSnap").c_str(), &placementSurfaceSnap_);
            ImGui::Checkbox(text.Text("place.alignNormal").c_str(), &placementAlignNormal_);
            ImGui::Checkbox(text.Text("place.bounds").c_str(), &placementBounds_);
            ImGui::SetNextItemWidth(ImGui::GetFontSize()*8);
            ImGui::DragFloat(text.Text("place.offset").c_str(), &placementOffset_, .01f, -1000.f, 1000.f,
                "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetNextItemWidth(ImGui::GetFontSize()*8);
            ImGui::DragFloat(text.Text("place.distance").c_str(), &placementDistance_, .1f, .1f, 1000.f,
                "%.2f", ImGuiSliderFlags_AlwaysClamp);
            for(int i=0;i<3;++i) {
                ImGui::SetNextItemWidth(ImGui::GetFontSize()*8);
                ImGui::DragFloat(text.Text(keys[i]).c_str(), &snapSteps_[i], i==1 ? 1.0f : .05f, .001f, i==1 ? 180.0f : 1000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                snapSteps_[i] = std::clamp(snapSteps_[i], .001f, i==1 ? 180.0f : 1000.0f);
            }
            ImGui::EndPopup();
        }

    }
    // 主Viewportの編集用カメラに対する設定であり、プレビュー対象のCameraComponentは変更しない。
    if(item < 0 || item == 5) {
        const bool playing = session_.IsPlaying();
        const auto viewLabel = text.Text(playing ? (IsObservingPlay() ? "viewport.editorCamera" : "viewport.gameCamera") : "viewport.cameraTools");
        const bool clicked = ViewportGlyphButton("viewport.cameraTools", "##View", {side,side}, ViewportToolGlyph::View,
            nullptr, IsObservingPlay() || ImGui::IsPopupOpen("ViewportCamera"));
        if (clicked && playing) {
            // 矢印のメニューに加え、アイコン自体でも実行中の視点を切り替えられる。
            if (IsObservingPlay()) {
                observerPlayEpoch_.reset();
            } else {
                observerPlayEpoch_ = session_.PlayEpoch();
            }
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", viewLabel.c_str());
        }
        ImGui::SameLine(0,0); ViewportDetailArrow("##ViewDetails","ViewportCamera",side);
        if(ImGui::BeginPopup("ViewportCamera")) {
            if (playing) {
                if (ImGui::MenuItem(text.Text("viewport.gameCamera").c_str(), nullptr, !IsObservingPlay())) {
                    observerPlayEpoch_.reset();
                }
                if (ImGui::MenuItem(text.Text("viewport.editorCamera").c_str(), nullptr, IsObservingPlay())) {
                    observerPlayEpoch_ = session_.PlayEpoch();
                }
                ImGui::Separator();
            }
            ImGui::BeginDisabled(playing && !IsObservingPlay());
            ImGui::SetNextItemWidth(ImGui::GetFontSize()*12);
            ImGui::SliderFloat(text.Text("viewport.cameraSpeed").c_str(), &cameraSpeed_, .1f, 100, "%.1f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetNextItemWidth(ImGui::GetFontSize()*12);
            ImGui::SliderFloat(text.Text("viewport.fov").c_str(), &fieldOfView_, 10, 150, "%.0f", ImGuiSliderFlags_AlwaysClamp);
            if (!playing && ImGui::MenuItem(text.Text("viewport.focus").c_str(), "F")) {
                FocusSelection();
            }
            ImGui::EndDisabled();
            ImGui::EndPopup();
        }

    }
    // 表示設定はHeaderから編集する。診断・プレビューの描画自体はViewportPanelが担当する。
    if(item < 0 || item == 6) {
        if(ViewportGlyphButton("viewport.show", "##Display", {side,side}, ViewportToolGlyph::Display,nullptr,gizmoVisible_)) {
            gizmoVisible_ = !gizmoVisible_;
        }
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s\n%s: %s\n%s: %s\n%s: %s",text.Text("viewport.show").c_str(),
            text.Text("settings.gizmo").c_str(),text.Text(gizmoVisible_ ? "viewport.stateOn" : "viewport.stateOff").c_str(),
            text.Text("viewport.guides").c_str(),text.Text(guidesVisible_ ? "viewport.stateOn" : "viewport.stateOff").c_str(),
            text.Text("viewport.diagnostics").c_str(),text.Text(showDiagnostics_ ? "viewport.stateOn" : "viewport.stateOff").c_str());
        ImGui::SameLine(0,0); ViewportDetailArrow("##DisplayDetails","ViewportShow",side);
        if(ImGui::BeginPopup("ViewportShow")) {
            if(ImGui::CollapsingHeader(text.Label("viewport.overlayGuides","OverlayGuides").c_str(),ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox(text.Text("settings.gizmo").c_str(), &gizmoVisible_);
            ImGui::Checkbox(text.Text("viewport.guides").c_str(), &guidesVisible_);
            ImGui::SeparatorText(text.Text("viewport.colliders").c_str());
            const char* colliderModes[]{"viewport.collidersOff", "viewport.collidersSelected", "viewport.collidersAll"};
            for(int mode = 0; mode < 3; ++mode) {
                if(ImGui::RadioButton(text.Text(colliderModes[mode]).c_str(), colliderDisplay_ == mode)) {
                    colliderDisplay_ = mode;
                }
            }
            ImGui::Checkbox(text.Text("viewport.collidersDisabled").c_str(), &disabledColliders_);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 22);
            ImGui::TextDisabled("%s", text.Text("viewport.colliderLegend").c_str());
            ImGui::PopTextWrapPos();
            }
            if(ImGui::CollapsingHeader(text.Label("viewport.overlayText","OverlayText").c_str(),ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox(text.Text("viewport.diagnostics").c_str(), &showDiagnostics_);
            ImGui::Checkbox(text.Text("viewport.performanceStats").c_str(), &showPerformanceStats_);
            ImGui::Checkbox(text.Text("viewport.debugMessages").c_str(), &showDebugMessages_);
            }
            if(ImGui::CollapsingHeader(text.Label("viewport.previewSize","OverlayPreview").c_str(),ImGuiTreeNodeFlags_DefaultOpen)) {
            static constexpr const char* sizeKeys[]{"viewport.small", "viewport.medium", "viewport.large"};
            for(int i = 0; i < 3; ++i) {
                if(ImGui::RadioButton(text.Text(sizeKeys[i]).c_str(), previewSize_ == i)) {
                    previewSize_ = i;
                }
            }
            }
            ImGui::EndPopup();
        }
    }
    ImGui::EndDisabled();
}
std::optional<ViewportTools::Bounds> ViewportTools::GetEntityLocalBounds(Entity entity) const {
    if(frame_ && model_ && pose_ && entity.IsAlive()) {
        const auto* primitive = entity.GetComponent<PrimitiveRenderComponent>();
        const bool recenter = primitive && primitive->shape == PrimitiveShape::Asset &&
            primitive->nodeIndex != PrimitiveRenderComponent::kAllNodes && primitive->useModelNodePivot;
        const auto local = entity.GetId();
        const uint64_t packed = (static_cast<uint64_t>(local.generation)<<32)|local.index;
        Vector3 low{1e30f,1e30f,1e30f}, high{-1e30f,-1e30f,-1e30f}; bool found = false;
        for(const auto& item : frame_->primitives) if(item.sourceObject.value == packed) {
            ModelInstance sampled;
            const ModelInstance* objectPose = pose_;
            if(item.animation && sampled.Initialize(*model_) &&
                sampled.Sample(item.animation->index, item.animation->time, item.animation->loop)) objectPose = &sampled;
            const auto& nodes = objectPose->GetNodeWorldTransforms();
            for(size_t node = item.nodeBegin; node < std::min(model_->nodes.size(), static_cast<size_t>(item.nodeEnd)) && node < nodes.size(); ++node) {
                if(item.nodeIndex != PrimitiveRenderItem::kAllNodes && item.nodeIndex != node) continue;
                for(auto mesh : model_->nodes[node].meshIndices) if(mesh < bounds_.size() && bounds_[mesh].valid) {
                    // 通常描画と同じNode変換。Skin MeshはEntity空間の頂点を使用する。
                    const auto nodeTransform = model_->meshes[mesh].skinIndex == MeshAssetData::kNoSkin ? nodes[node] : Matrix4x4::Identity();
                    const auto& bound = bounds_[mesh];
                    for(int corner = 0; corner < 8; ++corner) {
                        auto point = Point({corner&1 ? bound.high.x : bound.low.x, corner&2 ? bound.high.y : bound.low.y, corner&4 ? bound.high.z : bound.low.z}, nodeTransform);
                        if (recenter) {
                            const auto& offset = primitive->nodePivotOffset;
                            point = point + Vector3{offset[0], offset[1], offset[2]};
                        }
                        low={std::min(low.x,point.x),std::min(low.y,point.y),std::min(low.z,point.z)};
                        high={std::max(high.x,point.x),std::max(high.y,point.y),std::max(high.z,point.z)}; found=true;
                    }
                }
            }
        }
        if(found) return Bounds{low,high,true};
    }
    return {};
}
std::optional<Matrix4x4> ViewportTools::GetSelectionPivot() const {
    if (!session_.CanManipulateViewportSelection()) {
        return {};
    }
    auto entity = session_.GetSelectedEntity();
    const auto* transform = entity.GetComponent<TransformComponent>();
    if(!transform) return {};
    auto pivot = transform->worldMatrix;
    const auto* primitive = entity.GetComponent<PrimitiveRenderComponent>();
    if (primitive && primitive->shape == PrimitiveShape::Asset &&
        primitive->nodeIndex != PrimitiveRenderComponent::kAllNodes && primitive->useModelNodePivot) {
        return pivot;
    }
    if(auto bounds = GetEntityLocalBounds(entity)) {
        // T(centerLocal) * world。回転/拡縮時も同じ形状中心を保持し、原点周りの公転を防ぐ。
        const auto center = Point((bounds->low+bounds->high)*.5f,transform->worldMatrix);
        pivot.At(3,0)=center.x; pivot.At(3,1)=center.y; pivot.At(3,2)=center.z;
    }
    return pivot;
}
void ViewportTools::FocusSelection() {
    auto* level = session_.GetLevel();
    if (session_.IsPlaying() || session_.HasAnimationPreview() || !level) {
        return;
    }
    Vector3 low{}, high{};
    bool found = false;
    // 主選択だけでなく、選択集合全体の境界へcameraを合わせる。
    for (const auto id : session_.Selection().All()) {
        auto entity = level->FindEntity(id);
        const auto* transform = entity.GetComponent<TransformComponent>();
        if (!transform) {
            continue;
        }
        const auto bounds = GetEntityLocalBounds(entity);
        for (int corner = 0; corner < (bounds ? 8 : 1); ++corner) {
            const auto local = bounds ? Vector3{corner & 1 ? bounds->high.x : bounds->low.x,
                corner & 2 ? bounds->high.y : bounds->low.y, corner & 4 ? bounds->high.z : bounds->low.z} : Vector3{};
            const auto point = Point(local, transform->worldMatrix);
            if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) {
                continue;
            }
            if (!found) {
                low = high = point;
                found = true;
            } else {
                low = {std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
                high = {std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
            }
        }
    }
    if (!found) {
        return;
    }
    const auto pivot = (low + high) * .5f;
    const float radius = std::max((high - low).Length() * .5f, .5f);
    const float aspect = viewportWidth_ > 0 && viewportHeight_ > 0 ? std::max(1.f, viewportHeight_ / viewportWidth_) : 1.f;
    const float halfFov = std::clamp(fieldOfView_, 1.f, 170.f) * .00872664626f;
    const auto camera = MakeAffineMatrix(Vector3::One(), Quaternion::FromEulerRadians({pitch_, yaw_, 0}), {});
    position_ = pivot - Point({0, 0, 1}, camera, 0) * std::max(radius / std::sin(halfFov) * aspect * 1.15f, 2.f);
}
void ViewportTools::PrepareCameraGuides(float aspect) {
    cameraGuides_.clear();
    auto* level=session_.GetLevel();
    if(!level || !level->GetScene() || !std::isfinite(aspect) || aspect<=0) return;
    // Capture the scene camera volume before installing the editor camera. These world
    // vertices must never be rebuilt from the observer's matrices or GUI viewport size.
    level->GetScene()->ForEach<TransformComponent,CameraComponent>([&](Entity entity,TransformComponent& transform,CameraComponent& camera) {
        if (session_.ViewportRestriction(entity.GetId()).hidden) {
            return;
        }
        if(!std::isfinite(camera.verticalFieldOfViewRadians) || camera.verticalFieldOfViewRadians<=0 ||
            camera.verticalFieldOfViewRadians>=3.14159265f || !std::isfinite(camera.nearClip) ||
            !std::isfinite(camera.farClip) || camera.nearClip<=0 || camera.farClip<=camera.nearClip) return;
        CameraGuide guide{entity.GetId(),transform.worldMatrix,{}};
        guide.symbolScale=camera.smallFrustum ? 1.0f/7.0f : 1.0f;
        const float tangent=std::tan(camera.verticalFieldOfViewRadians*.5f);
        // Keep the frustum as a compact editor symbol, preserving FOV and clip ratios.
        // This changes only the guide geometry, never the runtime camera's clipping.
        constexpr float kMaximumGuideDepth=3.0f;
        const float guideScale=std::min(1.0f,kMaximumGuideDepth/camera.farClip)*guide.symbolScale;
        for(int plane=0;plane<2;++plane) {
            const float depth=(plane ? camera.farClip : camera.nearClip)*guideScale;
            const float h=tangent*depth, w=h*aspect;
            for(int corner=0;corner<4;++corner)
                guide.corners[plane*4+corner]=Point({corner==0 || corner==3 ? -w : w,corner<2 ? -h : h,depth},guide.world);
        }
        cameraGuides_.push_back(guide);
    });
}
void ViewportTools::DrawSceneGuides(float x, float y, float width, float height) {
    auto* level=session_.GetLevel();
    if(!level || !level->GetScene()) return;
    auto& scene=*level->GetScene();
    auto& draw=*ImGui::GetWindowDrawList();
    const auto& vp=frame_->camera->viewProjectionMatrix;
    draw.PushClipRect({x,y},{x+width,y+height},true);
    const auto selected=[&](Entity entity) {
        const auto* id=entity.GetComponent<PersistentIdComponent>();
        return id && session_.Selection().Contains(id->value);
    };
    const auto colorFor=[&](Entity entity,bool camera,bool enabled) {
        return selected(entity) ? IM_COL32(255,170,55,255) : !enabled ? IM_COL32(150,150,150,180) :
            camera ? IM_COL32(100,205,255,220) : IM_COL32(255,225,110,220);
    };
    const auto line=[&](Vector3 a,Vector3 b,ImU32 color) { GuideLine(draw,a,b,vp,x,y,width,height,color); };
    for(const auto& guide : cameraGuides_) {
        auto entity=scene.GetEntity(guide.entity);
        const auto* camera=entity.GetComponent<CameraComponent>();
        if(!camera || session_.ViewportRestriction(guide.entity).hidden) continue;
        const auto color=colorFor(entity,true,camera->enabled);
        const auto& corners=guide.corners;
        for(int i=0;i<4;++i) {
            line(corners[i],corners[(i+1)%4],color);
            line(corners[i+4],corners[(i+1)%4+4],color);
            line(corners[i],corners[i+4],color);
        }
        // A short camera body/direction marker stays readable with distant far planes.
        const float symbolScale=guide.symbolScale;
        const auto localLine=[&](Vector3 a,Vector3 b) { line(Point(a*symbolScale,guide.world),Point(b*symbolScale,guide.world),color); };
        localLine({-.3f,.2f,0},{.3f,.2f,0}); localLine({.3f,.2f,0},{0,.5f,0}); localLine({0,.5f,0},{-.3f,.2f,0});
        localLine({}, {0,0,1});
    }
    // アイコン用の短いガイドとは別に、実際にカリングに使用した視錐台を示す。
    if (frame_->meshletDebugGameViewProjection) {
        if (const auto inverse = TryInverse(*frame_->meshletDebugGameViewProjection)) {
            std::array<Vector3, 8> corners;
            bool valid = true;
            for (size_t i = 0; i < corners.size(); ++i) {
                const auto p = Unproject({i % 4 == 0 || i % 4 == 3 ? -1.f : 1.f,
                    i % 4 < 2 ? -1.f : 1.f, i < 4 ? 0.f : 1.f}, *inverse);
                if (!p) {
                    valid = false;
                    break;
                }
                corners[i] = *p;
            }
            if (valid) {
                constexpr ImU32 gameColor = IM_COL32(115, 205, 255, 245);
                for (size_t i = 0; i < 4; ++i) {
                    const auto next = (i + 1) % 4;
                    line(corners[i], corners[next], gameColor);
                    line(corners[i + 4], corners[next + 4], gameColor);
                    line(corners[i], corners[i + 4], gameColor);
                }
            }
        }
    }
    scene.ForEach<TransformComponent,DirectionalLightComponent>([&](Entity entity,TransformComponent& transform,DirectionalLightComponent& light) {
        if(!light.IsValid() || session_.ViewportRestriction(entity.GetId()).hidden) return;
        // The component stores surface-to-light; arrows show photons travelling in the opposite direction.
        const auto direction=Point({light.light.direction[0],light.light.direction[1],light.light.direction[2]},transform.worldMatrix,0).Normalized()*-1;
        if(direction.LengthSquared()<1e-8f) return;
        const auto right=Vector3::Cross(std::abs(direction.y)>.99f ? Vector3::Right() : Vector3::Up(),direction).Normalized();
        const auto up=Vector3::Cross(direction,right);
        const auto origin=Point({},transform.worldMatrix);
        const auto color=colorFor(entity,false,light.enabled);
        for(int i=0;i<5;++i) {
            const auto start=origin+(i==1 ? right*.5f : i==2 ? right*-.5f : i==3 ? up*.5f : i==4 ? up*-.5f : Vector3{});
            const auto end=start+direction*3;
            line(start,end,color); line(end,end-direction*.35f+right*.18f,color); line(end,end-direction*.35f-right*.18f,color);
        }
    });
    auto icons=SceneIcons(scene,vp,session_);
    for(const auto& icon : icons) {
        const auto p=Screen(icon.clip,x,y,width,height);
        const auto color=selected(icon.entity) ? IM_COL32(255,170,55,255) :
            !icon.enabled ? IM_COL32(150,150,150,180) : IconColor(icon.kind);
        draw.AddCircleFilled(p,kIconRadius,IM_COL32(22,27,34,230),24);
        draw.AddCircle(p,kIconRadius,color,24,selected(icon.entity) ? 2.5f : 1.0f);
        if(icon.kind==SceneIconKind::Camera) {
            draw.AddRect({p.x-8,p.y-5},{p.x+3,p.y+5},color,1.0f,2.0f);
            draw.AddQuad({p.x+3,p.y-2},{p.x+9,p.y-6},{p.x+9,p.y+6},{p.x+3,p.y+2},color,2);
        } else if(icon.kind==SceneIconKind::DirectionalLight) {
            draw.AddCircle(p,4,color,16,2);
            for(int i=0;i<8;++i) {
                const float a=static_cast<float>(i)*.7853981634f;
                draw.AddLine({p.x+std::cos(a)*7,p.y+std::sin(a)*7},{p.x+std::cos(a)*10,p.y+std::sin(a)*10},color,2);
            }
        } else if(icon.kind==SceneIconKind::Atmosphere || icon.kind==SceneIconKind::Sky) {
            // A planet with layered atmosphere arcs.
            draw.AddCircle({p.x,p.y+2},5,color,20,1.5f);
            draw.PathArcTo({p.x,p.y+2},9,3.14159265f,6.28318531f,20); draw.PathStroke(color,0,1.5f);
            draw.AddLine({p.x-10,p.y+8},{p.x+10,p.y+8},color,1.5f);
        } else if(icon.kind==SceneIconKind::SkyLight) {
            // Sky dome and downward incident illumination.
            draw.PathArcTo({p.x,p.y},8,3.14159265f,6.28318531f,16); draw.PathStroke(color,0,1.5f);
            draw.AddLine({p.x-8,p.y},{p.x+8,p.y},color,1.5f);
            for(float offset : {-5.0f,0.0f,5.0f}) {
                const float sx=p.x+offset;
                draw.AddLine({sx,p.y+3},{sx,p.y+9},color,1.5f);
                draw.AddLine({sx-2,p.y+7},{sx,p.y+9},color,1.5f);
                draw.AddLine({sx+2,p.y+7},{sx,p.y+9},color,1.5f);
            }
        } else {
            // Fog bands, denser near the ground.
            for(int i=0;i<3;++i) {
                const float halfWidth=5.0f+static_cast<float>(i)*2;
                const float sy=p.y-6+static_cast<float>(i)*6;
                draw.AddLine({p.x-halfWidth,sy},{p.x+halfWidth,sy},color,2);
            }
        }
    }
    draw.PopClipRect();
    if(ImGui::IsItemHovered() && !navigating_ && !IsManipulating()) {
        const auto mouse=ImGui::GetIO().MousePos;
        for(auto it=icons.rbegin();it!=icons.rend();++it) {
            if (session_.ViewportRestriction(it->entity.GetId()).locked) {
                continue;
            }
            const auto p=Screen(it->clip,x,y,width,height);
            if((mouse.x-p.x)*(mouse.x-p.x)+(mouse.y-p.y)*(mouse.y-p.y)>kIconRadius*kIconRadius) continue;
            const auto* name=it->entity.GetComponent<NameComponent>();
            ImGui::SetTooltip("%s (%s)",name ? name->name.c_str() : "",IconName(it->kind));
            break;
        }
    }
}
void ViewportTools::DrawColliderGuides(float x, float y, float width, float height) {
    colliderLines_.clear();
    auto* level = session_.GetPreviewLevel();
    if(colliderDisplay_ == 0 || !level || !level->GetScene() || !frame_ || !frame_->camera) {
        return;
    }
    // Playでも永続IDから実行Worldを解決し、編集Worldに残ったTransformを表示しない。
    colliderSelection_.clear();
    for(const auto persistent : session_.Selection().All()) {
        const auto entity = level->FindEntity(persistent);
        if(entity.IsAlive() && !session_.ViewportRestriction(entity.GetId()).hidden) {
            colliderSelection_.push_back(entity.GetId());
        }
    }
    if(colliderDisplay_ == 1 && colliderSelection_.empty()) {
        return;
    }
    PhysicsWorld::WireframeOptions options;
    options.selected = colliderSelection_;
    options.all = colliderDisplay_ == 2;
    if (options.all && !session_.IsPlaying() && !session_.HasAnimationPreview() && !session_.ViewportRestrictions().Empty()) {
        // Physics APIには選択順と全件の指定がある。隠したColliderを診断要求の前に除外する。
        level->GetScene()->ForEachEntity([&](Entity entity) {
            if ((entity.HasComponent<ColliderComponent>() || entity.HasComponent<RigidBodyComponent>()) &&
                !session_.ViewportRestriction(entity.GetId()).hidden &&
                std::ranges::find(colliderSelection_, entity.GetId()) == colliderSelection_.end()) {
                colliderSelection_.push_back(entity.GetId());
            }
        });
        options.selected = colliderSelection_;
        options.all = false;
    }
    options.includeDisabled = disabledColliders_;
    const auto stats = level->CollectColliderWireframe(options, colliderLines_);
    auto& draw = *ImGui::GetWindowDrawList();
    draw.PushClipRect({x, y}, {x + width, y + height}, true);
    // Colliderは診断overlay。遮蔽物の後ろも確認でき、near planeを跨ぐ線は同次座標でclipする。
    for(const auto& line : colliderLines_) {
        GuideLine(draw, {line.start[0], line.start[1], line.start[2]}, {line.end[0], line.end[1], line.end[2]},
            frame_->camera->viewProjectionMatrix, x, y, width, height,
            ImGui::GetColorU32(ImVec4{line.color[0], line.color[1], line.color[2], line.color[3]}));
    }
    float textY = y + height - ImGui::GetFontSize() - 6;
    if(stats.truncated) {
        draw.AddText({x + 6, textY}, IM_COL32(255, 190, 60, 255), colliderLimitText_.c_str());
        textY -= ImGui::GetFontSize() + 3;
    }
    if(stats.skipped) {
        draw.AddText({x + 6, textY}, IM_COL32(255, 190, 60, 255), colliderSkippedText_.c_str());
    }
    draw.PopClipRect();
}
void ViewportTools::RecordFrameTiming(float frame, float update, float render) noexcept {
    if (!(frame > 0.f) || !std::isfinite(frame) || !std::isfinite(update) || !std::isfinite(render) ||
        update < 0.f || render < 0.f) return;
    timingWindow_ += frame;
    updateWindow_ += update;
    renderWindow_ += render;
    ++timingFrames_;
    if (timingWindow_ >= .25f) {
        const auto count = static_cast<float>(timingFrames_);
        frameStats_ = {count / timingWindow_, 1000.f * updateWindow_ / count, 1000.f * renderWindow_ / count};
        timingFrames_ = 0;
        timingWindow_ = updateWindow_ = renderWindow_ = 0.f;
    }
}

void ViewportTools::DrawDebugText(float x, float y, float width, float height, const LocalizationService& text) const {
    if ((!showPerformanceStats_ && !showDebugMessages_) || width < 80.f || height < ImGui::GetFontSize()) return;
    const auto* level = showDebugMessages_ ? session_.GetPreviewLevel() : nullptr;
    const auto* scene = level ? level->GetScene() : nullptr;
    const auto entries = scene ? scene->DebugTextEntries() : std::span<const Scene::DebugTextEntry>{};
    if (!showPerformanceStats_ && entries.empty()) return;

    auto* draw = ImGui::GetWindowDrawList();
    const float wrap = width - 2.f; // Leave room for the shared text shadow.
    float cursor = y;
    draw->PushClipRect({x, y}, {x + width, y + height}, true);
    const auto item = [&](const char* start, const char* end, ImU32 color) {
        const float pixels = ImGui::CalcTextSize(start, end, false, wrap).y;
        if (cursor + pixels + 1.f > y + height) return false;
        UI::DrawViewportOverlayText(*draw, {x, cursor}, color, start, end, wrap);
        cursor += pixels + ImGui::GetStyle().ItemSpacing.y;
        return true;
    };
    if (showPerformanceStats_) {
        char stats[176]{};
        if (frameStats_[0] > 0.f) {
            std::snprintf(stats, sizeof(stats), "FPS %.1f   Frame %.2f ms\nUpdate CPU %.2f ms   Render CPU %.2f ms",
                frameStats_[0], 1000.f / frameStats_[0], frameStats_[1], frameStats_[2]);
        } else {
            std::snprintf(stats, sizeof(stats), "FPS --   Update CPU --   Render CPU --");
        }
        const auto& cyan = kDebugTextColors[0];
        item(stats, nullptr, ImGui::ColorConvertFloat4ToU32({cyan[0], cyan[1], cyan[2], cyan[3]}));
    }
    const auto now = std::chrono::steady_clock::now();
    constexpr std::array labels{"viewport.debugInfo", "viewport.debugWarning", "viewport.debugError"};
    unsigned shown = 0;
    for (auto it = entries.rbegin(); it != entries.rend() && shown < 6; ++it) {
        if (it->expires <= now) continue;
        const auto label = text.Text(labels[it->level]) + ": " + it->text;
        const auto color = ImGui::ColorConvertFloat4ToU32({it->color[0], it->color[1], it->color[2], it->color[3]});
        if (!item(label.data(), label.data() + label.size(), color)) continue;
        ++shown;
    }
    draw->PopClipRect();
}

void ViewportTools::DrawOverlay(float x, float y, float width, float height, bool inputBlocked) {
    viewportWidth_=width; viewportHeight_=height;
    if(!frame_ || !frame_->camera || !std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0) {
        return;
    }
    DrawColliderGuides(x, y, width, height);
    const bool playing = session_.IsPlaying();
    if ((playing && !IsObservingPlay()) || session_.HasAnimationPreview()) {
        return;
    }
    inputBlocked |= ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    const auto& io = ImGui::GetIO(); const bool hovered = !inputBlocked && ImGui::IsItemHovered();
    if(!playing && guidesVisible_) DrawSceneGuides(x,y,width,height);
    selectionFrame_ = ImGui::GetFrameCount();
    contextClick_.reset();
    bool focused = ImGui::IsWindowFocused();
    if (hovered && !IsManipulating() && !marqueePending_ && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        rightPressed_ = true;
        rightDragged_ = false;
        ImGui::SetWindowFocus();
        focused = ImGui::IsWindowFocused();
    }
    const bool movement = ImGui::IsKeyDown(ImGuiKey_W) || ImGui::IsKeyDown(ImGuiKey_A) ||
        ImGui::IsKeyDown(ImGuiKey_S) || ImGui::IsKeyDown(ImGuiKey_D) || ImGui::IsKeyDown(ImGuiKey_Q) || ImGui::IsKeyDown(ImGuiKey_E);
    if (rightPressed_ && ImGui::IsMouseDown(ImGuiMouseButton_Right) && !io.WantTextInput &&
        (ImGui::IsMouseDragging(ImGuiMouseButton_Right) || movement)) {
        navigating_ = true;
        rightDragged_ = true;
    }
    // 短いRMB clickとcamera dragをrelease時に確定する。移動操作後にはmenuを開かない。
    if (rightPressed_ && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        if (!playing && !rightDragged_ && hovered && !IsManipulating()) {
            contextClick_ = std::array{(io.MousePos.x - x) / width, (io.MousePos.y - y) / height};
        }
        rightPressed_ = false;
        navigating_ = false;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        navigating_ = false;
        rightPressed_ = false;
    }
    if (hovered && !IsManipulating() && !marqueePending_ && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
        panning_ = true;
        ImGui::SetWindowFocus();
        focused = ImGui::IsWindowFocused();
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        panning_ = false;
    }
    if (!focused || io.AppFocusLost || inputBlocked) {
        navigating_ = false;
        rightPressed_ = false;
        panning_ = false;
        contextClick_.reset();
    }
    if (navigating_ && !io.WantTextInput) {
        yaw_ += io.MouseDelta.x * .004f;
        pitch_ = std::clamp(pitch_ + io.MouseDelta.y * .004f, -1.55f, 1.55f);
        const auto camera = MakeAffineMatrix(Vector3::One(), Quaternion::FromEulerRadians({pitch_, yaw_, 0}), {});
        const auto right = Point({1, 0, 0}, camera, 0), forward = Point({0, 0, 1}, camera, 0);
        const float distance = std::min(io.DeltaTime, .1f) * cameraSpeed_ * (io.KeyShift ? 5.f : 1.f);
        if (ImGui::IsKeyDown(ImGuiKey_W)) {
            position_ = position_ + forward * distance;
        }
        if (ImGui::IsKeyDown(ImGuiKey_S)) {
            position_ = position_ - forward * distance;
        }
        if (ImGui::IsKeyDown(ImGuiKey_D)) {
            position_ = position_ + right * distance;
        }
        if (ImGui::IsKeyDown(ImGuiKey_A)) {
            position_ = position_ - right * distance;
        }
        if (ImGui::IsKeyDown(ImGuiKey_E)) {
            position_.y += distance;
        }
        if (ImGui::IsKeyDown(ImGuiKey_Q)) {
            position_.y -= distance;
        }
    }
    if (panning_ && !navigating_ && !io.WantTextInput) {
        const auto camera = MakeAffineMatrix(Vector3::One(), Quaternion::FromEulerRadians({pitch_, yaw_, 0}), {});
        position_ = position_ + (Point({1, 0, 0}, camera, 0) * -io.MouseDelta.x +
            Point({0, 1, 0}, camera, 0) * io.MouseDelta.y) * (cameraSpeed_ * .01f);
    }
    if (hovered && !IsManipulating() && !marqueePending_ && io.MouseWheel != 0) {
        if (navigating_) {
            cameraSpeed_ = std::clamp(cameraSpeed_ * std::pow(1.2f, io.MouseWheel), .1f, 1000.f);
        } else {
            const auto camera = MakeAffineMatrix(Vector3::One(), Quaternion::FromEulerRadians({pitch_, yaw_, 0}), {});
            position_ = position_ + Point({0, 0, 1}, camera, 0) * io.MouseWheel * 2;
        }
    }
    // Play中は視点操作までで止め、選択・Gizmo・Scene編集ショートカットへ入力を渡さない。
    if (playing) {
        return;
    }
    DispatchToolShortcuts();
    if(IsManipulating() && (!gizmo_.IsCurrent() || ImGui::IsKeyPressed(ImGuiKey_Escape,false))) {
        gizmo_.Cancel(); blockedUntilRelease_ = ImGui::IsMouseDown(0);
        ImGuizmo::PushID("NexusViewport"); ImGuizmo::Enable(false); ImGuizmo::PopID();
    }
    if(!ImGui::IsMouseDown(0)) blockedUntilRelease_ = false;
    bool gizmoHovered = false;
    if(auto pivot = GetSelectionPivot(); !submeshMode_ && mode_ >= 0 && gizmoVisible_ && pivot) {
        ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext());
        ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
        ImGuizmo::SetRect(x,y,width,height);
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::PushID("NexusViewport");
        ImGuizmo::Enable(!inputBlocked && !navigating_ && !panning_ && !marqueePending_ && !blockedUntilRelease_ && !io.AppFocusLost);
        auto edited = *pivot;
        const auto before = edited;
        const ImGuizmo::OPERATION operations[]{ImGuizmo::TRANSLATE,ImGuizmo::ROTATE,ImGuizmo::SCALE};
        const float step = snapSteps_[mode_];
        const float snap[]{step,step,step};
        // Engineはrow-vector/row-major。ImGuizmoのfloat[16]と同じ配置なので転置しない。
        const bool changed = ImGuizmo::Manipulate(frame_->camera->viewMatrix.elements.data(),
            frame_->camera->projectionMatrix.elements.data(),operations[mode_],localSpace_ ? ImGuizmo::LOCAL : ImGuizmo::WORLD,
            edited.elements.data(),nullptr,(snapping_ || io.KeyCtrl) ? snap : nullptr);
        const bool usingGizmo = ImGuizmo::IsUsing();
        // IsOver()は前Frameのhoverを返す。今Frameのハンドルを使い、瞬間的なclickも消費する。
        gizmoHovered = ImGuizmo::GetHoveredHandleType() != ImGuizmo::MT_NONE || usingGizmo;
        if(usingGizmo || (gizmoHovered && ImGui::IsMouseClicked(0))) gizmoOwnsMouse_ = true;
        if(usingGizmo && !IsManipulating()) gizmo_.Begin(before,mode_ == 0);
        if(changed && IsManipulating()) gizmoRejected_ = !gizmo_.Preview(edited);
        if(IsManipulating() && !usingGizmo) gizmo_.Commit();
        ImGuizmo::PopID();
    }
    const bool gizmoOwnedThisFrame = gizmoOwnsMouse_;
    CompleteInteraction();
    if (marqueePending_ && (inputBlocked || io.AppFocusLost || !focused ||
        marqueeGeneration_ != session_.Generation() || ImGui::IsKeyPressed(ImGuiKey_Escape) ||
        ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
        if (marqueeGeneration_ == session_.Generation()) {
            session_.Selection().Replace(marqueeBefore_);
        }
        marqueePending_ = marqueeSelecting_ = false;
    }
    if (hovered && !gizmoHovered && !gizmoOwnedThisFrame && !IsManipulating() && !blockedUntilRelease_ &&
        !navigating_ && !panning_ && !ImGui::IsAnyItemActive() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        ImGui::SetWindowFocus();
        marqueeBefore_.assign(session_.Selection().All().begin(), session_.Selection().All().end());
        const bool hit = Pick((io.MousePos.x - x) / width, (io.MousePos.y - y) / height, io.KeyCtrl, io.KeyShift);
        if (hit && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !io.KeyCtrl && !io.KeyShift) {
            FocusSelection();
        }
        if (!hit && !submeshMode_) {
            marqueePending_ = true;
            marqueeSelecting_ = false;
            marqueeAdditive_ = io.KeyShift;
            marqueeToggle_ = io.KeyCtrl;
            marqueeStart_ = {io.MousePos.x, io.MousePos.y};
            marqueeGeneration_ = session_.Generation();
        }
    }
    if (marqueePending_) {
        marqueeSelecting_ |= ImGui::IsMouseDragging(ImGuiMouseButton_Left);
        const ImVec2 start{marqueeStart_[0], marqueeStart_[1]};
        const ImVec2 end{std::clamp(io.MousePos.x, x, x + width), std::clamp(io.MousePos.y, y, y + height)};
        if (marqueeSelecting_) {
            auto* draw = ImGui::GetWindowDrawList();
            const ImVec2 low{std::min(start.x, end.x), std::min(start.y, end.y)};
            const ImVec2 high{std::max(start.x, end.x), std::max(start.y, end.y)};
            draw->PushClipRect({x, y}, {x + width, y + height}, true);
            const auto accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
            draw->AddRectFilled(low, high, ImGui::GetColorU32(ImVec4{accent.x, accent.y, accent.z, .15f}));
            draw->AddRect(low, high, ImGui::GetColorU32(ImGuiCol_CheckMark));
            draw->PopClipRect();
        }
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            if (marqueeSelecting_) {
                // 押下前の選択へ戻してから一度だけ集合演算する。frameごとのCtrl反転を防ぐ。
                session_.Selection().Replace(marqueeBefore_);
                SelectRectangle((start.x - x) / width, (start.y - y) / height,
                    (end.x - x) / width, (end.y - y) / height, marqueeAdditive_, marqueeToggle_);
            }
            marqueePending_ = marqueeSelecting_ = false;
        }
    }

}
void ViewportTools::CompleteInteraction() {
    if (marqueePending_ && selectionFrame_ != ImGui::GetFrameCount()) {
        if (marqueeGeneration_ == session_.Generation()) {
            session_.Selection().Replace(marqueeBefore_);
        }
        marqueePending_ = marqueeSelecting_ = false;
    }
    if(!ImGui::IsMouseDown(0)) gizmoOwnsMouse_ = false;
    if(!IsManipulating()) return;
    const bool canceled = !gizmo_.IsCurrent() || ImGui::GetIO().AppFocusLost || ImGui::IsKeyPressed(ImGuiKey_Escape,false);
    if(canceled) { gizmo_.Cancel(); blockedUntilRelease_ = ImGui::IsMouseDown(0); }
    else if(!ImGui::IsMouseDown(0)) gizmo_.Commit();
    else return;
    ImGuizmo::PushID("NexusViewport"); ImGuizmo::Enable(false); ImGuizmo::PopID();
}
}
