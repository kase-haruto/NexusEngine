#include "PostProcessGraphPanel.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Core/EditorSession.h"
#include "Foundation/Utility/String/ConvertString.h"
#include "ThirdParty/imgui/imgui.h"
#include <cstring>
#include <cmath>
#include <cfloat>

namespace NexusEngine {
    namespace {
        const char* Name(PostProcessNodeKind kind) {
            switch(kind) {
            case PostProcessNodeKind::Scene: return "graph.scene";
            case PostProcessNodeKind::Bloom: return "graph.bloom";
            case PostProcessNodeKind::ToneMapping: return "graph.toneMapping";
            case PostProcessNodeKind::Vignette: return "graph.vignette";
            case PostProcessNodeKind::Shader: return "graph.shader";
            case PostProcessNodeKind::Fxaa: return "graph.fxaa";
            default: return "graph.output";
            }
        }
        bool EditText(const char* label, std::string& text) {
            std::array<char,2048> buffer{};
            std::memcpy(buffer.data(), text.data(), (std::min)(text.size(),buffer.size()-1));
            if(!ImGui::InputText(label,buffer.data(),buffer.size())) return false;
            text=buffer.data(); return true;
        }

    }
    PostProcessGraphPanel::~PostProcessGraphPanel() = default;
    void PostProcessGraphPanel::SetZoom(float value,const std::array<float,2>& anchor) {
        if(!std::isfinite(value)) return;
        value=std::clamp(value,0.25f,2.0f);
        if(value==zoom_) return;
        zoom_ = editor_.ZoomAt(zoom_, value, anchor);
        positioned_.clear();
    }
    void PostProcessGraphPanel::FrameAll() {
        if(document_.Graph().nodes.empty() || canvasSize_[0]<=0 || canvasSize_[1]<=0) return;
        std::vector<UI::NodeEditor::Layout> layouts;
        for(const auto& node : document_.Graph().nodes) {
            if(positioned_.contains(node.id)) {
                layouts.push_back({node.id, node.position});
            }
        }
        zoom_ = editor_.FrameAll(layouts, canvasSize_, zoom_);
        positioned_.clear();
    }
    void PostProcessGraphPanel::Draw(const EditorContext& context) {
        UI::NodeEditorSession session(editor_);
        auto& theme = editor_.Theme();
        if (theme.types.empty()) {
            theme.types["HDR"] = {theme.cyan};
            theme.types["Color"] = {theme.cyan};
            theme.categories = {{"Pass", theme.slate}, {"Output", theme.red}, {"Scene", theme.blue}};
        }
        auto& graph = document_.Graph(); const auto before = graph;
        const bool editable=!context.session.IsPlaying();
        bool changed = false, remove = false, frameAll = false, resetZoom = false;
        const auto& text = context.text;
        constexpr std::array kinds{PostProcessNodeKind::Bloom, PostProcessNodeKind::ToneMapping, PostProcessNodeKind::Vignette,
            PostProcessNodeKind::Shader, PostProcessNodeKind::Fxaa};
        const auto addNode=[&](PostProcessNodeKind kind,const std::array<float,2>& position) {
            int id=1; for(const auto& node:graph.nodes) id=std::max(id,node.id+1);
            if (!editable || graph.nodes.size() >= 1024 || id > 1000000) {
                return;
            }
            PostProcessNode node; node.id=id; node.kind=kind; node.position=position;
            if(kind==PostProcessNodeKind::Vignette) node.effect.parameters[0]=0.5f;
            graph.nodes.push_back(std::move(node)); changed=true;
        };
        const auto undo=[&] {
            if(undo_.empty()) return;
            redo_.push_back(graph); graph=std::move(undo_.back()); undo_.pop_back(); editor_.ClearGroups(); positioned_.clear(); document_.Changed();
        };
        const auto redo=[&] {
            if(redo_.empty()) return;
            undo_.push_back(graph); graph=std::move(redo_.back()); redo_.pop_back(); editor_.ClearGroups(); positioned_.clear(); document_.Changed();
        };
        if(ImGui::Button(text.Text("graph.add").c_str())) ImGui::OpenPopup("AddNode");
        if(ImGui::BeginPopup("AddNode")) {
            std::vector<UI::PaletteEntry> entries;
            for(auto kind : kinds) entries.push_back({static_cast<int>(kind),text.Text(Name(kind)),"Pass",Name(kind)});
            if(const int choice=editor_.Palette(entries,&text); choice>=0) {
                const auto pan=editor_.Panning();
                addNode(static_cast<PostProcessNodeKind>(choice),{(80-pan[0])/zoom_,(80-pan[1])/zoom_});
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine(); remove = ImGui::Button(text.Text("graph.remove").c_str());
        ImGui::SameLine(); if(ImGui::Button(text.Text("graph.apply").c_str())) document_.RequestApply();
        ImGui::SameLine(); ImGui::Checkbox(text.Text("graph.autoApply").c_str(), &document_.autoApply);
        if(document_.autoApply && ImGui::IsItemEdited()) document_.RequestApply();
        if(ImGui::Button(text.Text("graph.save").c_str())) { auto saved=document_.Save(); if(!saved) document_.Applied(saved); }
        ImGui::SameLine(); if(ImGui::Button(text.Text("graph.reloadShaders").c_str())) document_.reloadRequested=true;
        ImGui::SameLine(); if(ImGui::Button(text.Text("graph.load").c_str())) {
            auto loaded=document_.Load(); document_.Applied(loaded); if(loaded) { editor_.ClearGroups(); positioned_.clear(); undo_.clear(); redo_.clear(); }
        }
        ImGui::SameLine(); if(ImGui::Button(text.Text("graph.reset").c_str())) { editor_.ClearGroups(); graph=PostProcessGraph::Default(); positioned_.clear(); changed=true; }
        ImGui::SameLine(); ImGui::BeginDisabled(undo_.empty());
        if(ImGui::Button(text.Text("graph.undo").c_str())) {
            undo();
        }
        ImGui::EndDisabled(); ImGui::SameLine(); ImGui::BeginDisabled(redo_.empty());
        if(ImGui::Button(text.Text("graph.redo").c_str())) {
            redo();
        }
        ImGui::EndDisabled();
        const auto nav=editor_.Navigation(zoom_,!editor_.SelectedNodes().empty(),text);
        frameAll=nav.frameAll;
        if(document_.IsDirty()) { ImGui::SameLine(); ImGui::TextUnformatted("*"); }
        ImGui::TextDisabled("%s",text.Text("graph.help").c_str());
        if(!document_.Status().empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, document_.HasError()?ImVec4(1,.45f,.35f,1):ImVec4(.5f,.8f,.55f,1));
            ImGui::TextWrapped("%s",document_.Status().c_str()); ImGui::PopStyleColor();
        }
        const float drawZoom=zoom_;
        bool canvasHovered=false;
        {
        UI::NodeEditorCanvas canvas(editor_, drawZoom);
        auto origin=ImGui::GetCursorScreenPos(), size=ImGui::GetWindowSize();
        canvasOrigin_={origin.x,origin.y}; canvasSize_={size.x,size.y};
        std::set<int> sources, destinations;
        for (const auto& link : graph.links) {
            sources.insert(link.from);
            destinations.insert(link.to);
        }
        for(auto& node : graph.nodes) {
            if(positioned_.insert(node.id).second) editor_.SetNodePosition(node.id,{node.position[0]*drawZoom,node.position[1]*drawZoom});
            const auto category = node.kind == PostProcessNodeKind::Scene ? "Scene" :
                node.kind == PostProcessNodeKind::Output ? "Output" : "Pass";
            UI::NodeDef def{node.id, text.Text(Name(node.kind)), category};
            def.draggable = editable;
            if (node.kind != PostProcessNodeKind::Scene) {
                const auto input = PostProcessGraph::InputsHdr(node.kind) ? "HDR" : "Color";
                def.pins.push_back({node.id * 3, input, input, UI::PinDirection::Input, destinations.contains(node.id)});
            }
            if (node.kind != PostProcessNodeKind::Output) {
                const auto output = PostProcessGraph::OutputsHdr(node.kind) ? "HDR" : "Color";
                def.pins.push_back({node.id * 3 + 1, output, output, UI::PinDirection::Output, sources.contains(node.id)});
            }
            if (node.kind != PostProcessNodeKind::Scene && node.kind != PostProcessNodeKind::Output) {
                def.bodyId = node.id * 3 + 2;
                def.body = [&] {
                    ImGui::BeginDisabled(!editable);
                    ImGui::PushItemWidth(195 * drawZoom);
                    if (node.kind != PostProcessNodeKind::ToneMapping) {
                        changed |= ImGui::Checkbox(text.Text("graph.enabled").c_str(), &node.enabled);
                    }
                    auto& s=graph.settings;
                    switch(node.kind) {
                    case PostProcessNodeKind::Bloom:
                        changed|=ImGui::SliderFloat(text.Text("graph.intensity").c_str(),&s.bloomIntensity,0,2);
                        changed|=ImGui::DragFloat(text.Text("graph.threshold").c_str(),&s.bloomThreshold,.05f,0,65504);
                        changed|=ImGui::SliderFloat(text.Text("graph.knee").c_str(),&s.bloomSoftKnee,0,1); break;
                    case PostProcessNodeKind::ToneMapping: {
                        int mapper=int(s.GetEffectiveToneMapper());
                        if(ImGui::Combo(text.Text("graph.mapper").c_str(),&mapper,"Linear Clamp\0ACES Fitted\0PBR Neutral\0")) { s.toneMapper=static_cast<ToneMapper>(mapper); s.filmicEnabled=true; changed=true; }
                        changed|=ImGui::SliderFloat(text.Text("graph.exposure").c_str(),&s.exposureEV,-20,20);
                        changed|=ImGui::SliderFloat(text.Text("graph.saturation").c_str(),&s.saturation,0,4);
                        changed|=ImGui::SliderFloat(text.Text("graph.contrast").c_str(),&s.contrast,.01f,4);
                        changed|=ImGui::SliderFloat(text.Text("graph.gamma").c_str(),&s.gamma,.01f,4); break;
                    }
                    case PostProcessNodeKind::Vignette:
                        changed|=ImGui::SliderFloat(text.Text("graph.strength").c_str(),&node.effect.parameters[0],0,1); break;
                    case PostProcessNodeKind::Shader: {
                        std::string path=ConvertString(node.effect.shaderPath.wstring()), entry=ConvertString(node.effect.entryPoint);
                        if(EditText(text.Text("graph.path").c_str(),path)) { node.effect.shaderPath=ConvertString(path); changed=true; }
                        if(EditText(text.Text("graph.entry").c_str(),entry)) { node.effect.entryPoint=ConvertString(entry); changed=true; }
                        for(int row=0;row<4;++row) { ImGui::PushID(row); changed|=ImGui::DragFloat4("float4",node.effect.parameters.data()+row*4,.01f); ImGui::PopID(); }
                        break;
                    }
                    default: break;
                    }
                    ImGui::PopItemWidth();
                    ImGui::EndDisabled();
                };
            }
            editor_.DrawNode(def);
        }
        for (const auto& link : graph.links) {
            const auto* source = graph.Find(link.from);
            if (source && graph.Find(link.to)) {
                editor_.DrawWire({link.to, link.from * 3 + 1, link.to * 3,
                    PostProcessGraph::OutputsHdr(source->kind) ? "HDR" : "Color"});
            }
        }
        editor_.MiniMap(0.15f);
        canvasHovered=ImGui::IsWindowHovered() && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
        canvas.Close();
        }
        document_.capturesKeyboard = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        int start=0,end=0,destroyed=0;
        if(editable && editor_.LinkCreated(start,end)) {
            if(start%3==0) std::swap(start,end);
            if(start%3==1 && end%3==0) {
                auto connected=graph.Connect(start/3,end/3); if(!connected) document_.Applied(connected); else changed=true;
            }
        }
        if(editable && editor_.LinkDestroyed(destroyed)) { std::erase_if(graph.links,[&](auto l){return l.to==destroyed;}); changed=true; }
        if(editable && document_.capturesKeyboard && !ImGui::GetIO().WantTextInput && ImGui::GetIO().KeyCtrl) {
            const bool redoing=ImGui::GetIO().KeyShift || ImGui::IsKeyPressed(ImGuiKey_Y,false);
            if(ImGui::IsKeyPressed(ImGuiKey_Z,false) || ImGui::IsKeyPressed(ImGuiKey_Y,false)) {
                if(redoing) redo(); else undo();
            }
            if(ImGui::IsKeyPressed(ImGuiKey_S,false)) { auto saved=document_.Save(); if(!saved) document_.Applied(saved); }
        }
        editor_.ConnectionFeedback([&](int from, int to) {
            auto probe = graph;
            return editable && from % 3 == 1 && to % 3 == 0 && probe.Connect(from / 3, to / 3).has_value();
        });
        UI::NodeEditor::ContextHit hit{};
        const auto mouse = ImGui::GetMousePos();
        const auto pan = editor_.Panning();
        const std::array cursor{(mouse.x - canvasOrigin_[0] - pan[0]) / drawZoom,
            (mouse.y - canvasOrigin_[1] - pan[1]) / drawZoom};
        int dropped = 0;
        if (editor_.ContextClick(canvasOrigin_, drawZoom, hit) || (editable && editor_.DroppedPin(dropped))) {
            dragPin_ = dropped;
            contextPosition_ = cursor;
            contextNode_ = hit.target == UI::NodeEditor::ContextTarget::Node ? hit.id :
                hit.target == UI::NodeEditor::ContextTarget::Pin ? hit.id / 3 : 0;
            if (contextNode_ && !editor_.NodeSelected(contextNode_)) {
                editor_.ClearSelection();
                editor_.SelectNode(contextNode_);
            } else if (hit.target == UI::NodeEditor::ContextTarget::Link && !editor_.LinkSelected(hit.id)) {
                editor_.ClearSelection();
                editor_.SelectLink(hit.id);
            }
            ImGui::OpenPopup("GraphContext");
        }
        UI::NodeActions actions;
        auto selectedNodes = editor_.SelectedNodes();
        std::erase_if(selectedNodes, [&](int id) {
            const auto* node = graph.Find(id);
            return !node || node->kind == PostProcessNodeKind::Scene || node->kind == PostProcessNodeKind::Output;
        });
        auto destination = cursor;
        actions.Shortcuts(editable && document_.capturesKeyboard, !selectedNodes.empty(), !clipboard_.nodes.empty());
        if(ImGui::BeginPopup("GraphContext")) {
            destination = contextPosition_;
            ImGui::BeginDisabled(!editable);
            if (!dragPin_ && ImGui::BeginMenu(text.Text("graph.add").c_str())) {
                for (auto kind : kinds) {
                    if (ImGui::MenuItem(text.Text(Name(kind)).c_str())) {
                        addNode(kind, contextPosition_);
                    }
                }
                ImGui::EndMenu();
            }
            if (!dragPin_) {
                const bool canDelete = !editor_.SelectedLinks().empty() || !selectedNodes.empty();
                if (ImGui::MenuItem(text.Text("graph.remove").c_str(), "Delete", false, canDelete)) {
                    remove = true;
                }
                const auto touchesNode = [&](const auto& edge) {
                    return edge.from == contextNode_ || edge.to == contextNode_;
                };
                const bool connected = graph.Find(contextNode_) && std::ranges::any_of(graph.links, touchesNode);
                if (ImGui::MenuItem(text.Text("graph.disconnect").c_str(), nullptr, false, connected)) {
                    std::erase_if(graph.links, touchesNode);
                    changed = true;
                }
                ImGui::Separator();
                if (ImGui::MenuItem(text.Text("graph.undo").c_str(), "Ctrl+Z", false, !undo_.empty())) {
                    undo();
                }
                if (ImGui::MenuItem(text.Text("graph.redo").c_str(), "Ctrl+Shift+Z", false, !redo_.empty())) {
                    redo();
                }
                actions.Menu(!selectedNodes.empty(), !clipboard_.nodes.empty(), true, false);
                editor_.GroupMenu(editor_.SelectedNodes(),&text);
            }
            std::vector<UI::PaletteEntry> entries;
            for (const auto kind : kinds) {
                if (dragPin_) {
                    const auto* endpoint = graph.Find(dragPin_ / 3);
                    if (!endpoint || (dragPin_ % 3 == 1 ?
                        PostProcessGraph::OutputsHdr(endpoint->kind) != PostProcessGraph::InputsHdr(kind) :
                        PostProcessGraph::InputsHdr(endpoint->kind) != PostProcessGraph::OutputsHdr(kind))) {
                        continue;
                    }
                }
                entries.push_back({static_cast<int>(kind), text.Text(Name(kind)), "Pass", Name(kind)});
            }
            const int choice = editor_.Palette(entries,&text);
            if (choice >= 0) {
                const auto count = graph.nodes.size();
                addNode(static_cast<PostProcessNodeKind>(choice), contextPosition_);
                if (dragPin_ && graph.nodes.size() > count) {
                    const int added = graph.nodes.back().id;
                    auto result = dragPin_ % 3 == 1 ? graph.Connect(dragPin_ / 3, added) : graph.Connect(added, dragPin_ / 3);
                    if (!result) {
                        graph.nodes.pop_back();
                        document_.Applied(result);
                    }
                }
            }
            ImGui::EndDisabled();
            ImGui::Separator();
            if(ImGui::MenuItem(text.Text("graph.frameAll").c_str())) frameAll=true;
            if(ImGui::MenuItem(text.Text("graph.resetZoom").c_str())) resetZoom=true;
            ImGui::EndPopup();
        }
        remove |= actions.remove;
        // クリップボードはパネル内で完結し、選択範囲内の配線だけ新IDへ張り直す。
        PostProcessGraph snapshot;
        if (actions.copy || actions.duplicate) {
            for (int id : selectedNodes) {
                snapshot.nodes.push_back(*graph.Find(id));
            }
            for (const auto& link : graph.links) {
                if (snapshot.Find(link.from) && snapshot.Find(link.to)) {
                    snapshot.links.push_back(link);
                }
            }
            if (actions.copy) {
                clipboard_ = snapshot;
            }
        }
        if (editable && (actions.paste || actions.duplicate)) {
            const auto& source = actions.paste ? clipboard_ : snapshot;
            auto candidate = graph;
            std::map<int, int> ids;
            int next = 1;
            for (const auto& node : graph.nodes) {
                next = (std::max)(next, node.id + 1);
            }
            for (auto node : source.nodes) {
                ids[node.id] = next;
                node.id = next++;
                for (size_t axis = 0; axis < 2; ++axis) {
                    node.position[axis] += actions.paste ? destination[axis] - source.nodes.front().position[axis] : 40.f;
                }
                candidate.nodes.push_back(std::move(node));
            }
            for (const auto& link : source.links) {
                candidate.links.push_back({ids.at(link.from), ids.at(link.to)});
            }
            if (auto result = candidate.ValidateLinks(); !result) {
                document_.Applied(result);
            } else if (!ids.empty()) {
                graph = std::move(candidate);
                changed = true;
            }
        }
        if(editable && remove) {
            auto selected = editor_.SelectedNodes();
            for(int id:selected) {
                const auto* node=graph.Find(id);
                if(node && node->kind!=PostProcessNodeKind::Scene && node->kind!=PostProcessNodeKind::Output) {
                    std::erase_if(graph.nodes,[&](auto& n){return n.id==id;});
                    std::erase_if(graph.links,[&](auto l){return l.from==id||l.to==id;}); positioned_.erase(id); changed=true;
                }
            }
            selected = editor_.SelectedLinks();
            for(int id:selected) { std::erase_if(graph.links,[&](auto l){return l.to==id;}); changed=true; }
            editor_.ClearSelection();
        }
        for(auto& node:graph.nodes) if(positioned_.contains(node.id)) {
            auto p=editor_.NodePosition(node.id);
            const std::array<float,2> position{p[0]/drawZoom,p[1]/drawZoom};
            if(std::abs(node.position[0]-position[0])>0.01f || std::abs(node.position[1]-position[1])>0.01f) { node.position=position; document_.Changed(false); }
        }
        std::vector<int> validComments;
        for(const auto& node : graph.nodes) validComments.push_back(node.id);
        editor_.PruneComments(validComments);
        if(nav.frameSelection) {
            std::vector<UI::NodeEditor::Layout> selection;
            for(const auto& node : graph.nodes) if(positioned_.contains(node.id) && editor_.NodeSelected(node.id)) selection.push_back({node.id,node.position});
            if(!selection.empty()) { zoom_=editor_.FrameAll(selection,canvasSize_,zoom_); positioned_.clear(); }
        } else if(frameAll) FrameAll();
        else if(resetZoom || nav.requestedZoom != drawZoom) SetZoom(resetZoom?1.f:nav.requestedZoom,{canvasSize_[0]*0.5f,canvasSize_[1]*0.5f});
        else if (canvasHovered) {
            const auto result = editor_.ZoomFromWheel(drawZoom, canvasOrigin_);
            if (result != drawZoom) {
                zoom_ = result;
                positioned_.clear();
            }
        }
        if(changed) { undo_.push_back(before); if(undo_.size()>64) undo_.erase(undo_.begin()); redo_.clear(); document_.Changed(); }
    }
}
