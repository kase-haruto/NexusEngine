void AnimationStudioView::DrawControllerGraph(const EditorContext& context, AnimatorDocument& controller, bool& changed) {
    // ID空間はCanvasごとに独立する。1/2はEntry/Any State、10以降は実StateとTransition。
    // 保存対象はDocumentの論理座標だけで、倍率とpanは表示状態として分離する。
    UI::NodeEditorSession session(nodeEditor_);
    if(clearGraphSelection_) {
        nodeEditor_.ClearSelection();
        clearGraphSelection_ = false;
    }
    if(controllerGraph_.graphReference_ != document_.reference) {
        controllerGraph_.graphReference_ = document_.reference;
        controllerGraph_.pendingState_.reset();
        nodeEditor_.ClearGroups();
        controllerGraph_.dragPin_ = 0;
        nodeEditor_.ClearSelection();
        nodeEditor_.SetPanning({180,0});
        nodeZoom_ = 1;
        controllerSelection_ = false;
        controllerGraph_.contextState_ = controllerGraph_.contextTransition_ = -1;
    }
    std::vector<std::string> names;
    for(const auto& state : controller.states) {
        names.push_back(state.name);
    }
    if (names.size() < controllerGraph_.graphStateNames_.size()) {
        // 削除で配列由来のノードIDが詰まるため、別ステートへコメントを引き継がない。
        nodeEditor_.ClearGroups();
    }
    if(names != controllerGraph_.graphStateNames_) {
        nodeEditor_.ClearSelection();
        controllerGraph_.graphStateNames_ = std::move(names);
    }
    bool frameAll = ImGui::Button("全ノードを表示");
    ImGui::SameLine();
    const bool resetZoom = ImGui::Button("100%");
    ImGui::SameLine();
    const bool zoomOut = ImGui::Button("-##GraphZoom");
    ImGui::SameLine();
    const bool zoomIn = ImGui::Button("+##GraphZoom");
    ImGui::SameLine();
    ImGui::Text("%.0f%%", nodeZoom_*100);
    ImGui::SameLine();
    if(ImGui::Button("Parameters")) {
        controllerDetailsOpen_ = parameterDetailsOpen_ = true;
        narrowDetailsActive_ = true;
    }
    ImGui::TextUnformatted("ピンで接続、中ドラッグで移動、ホイールでズーム。");
    std::string currentState;
    std::string nextState;
    float blend = 0;
    float progress = -1;
    auto* level = document_.PreviewLevel() ? document_.PreviewLevel() : context.session.GetPlayLevel();
    if(level) {
        auto actor = level->FindEntity(document_.PreviewLevel() ? document_.PreviewTarget() : context.session.GetSelection());
        const auto matchesAsset = [&](const std::string& reference) {
            const auto assigned = ResolveAnimationPath(document_.root, reference);
            const auto editing = ResolveAnimationPath(document_.root, document_.reference);
            return assigned && editing && *assigned == *editing;
        };
        if(const auto* skeletal = actor.GetComponent<SkeletalAnimationComponent>()) {
            if(!skeletal->directPlayback && matchesAsset(skeletal->controllerAsset)) {
                currentState = skeletal->controller.State();
                nextState = skeletal->controller.NextState();
                blend = skeletal->controller.BlendWeight();
            }
        } else if(const auto* keyframe = actor.GetComponent<KeyframeAnimationComponent>()) {
            if(!keyframe->directPlayback && matchesAsset(keyframe->controllerAsset)) {
                currentState = keyframe->controller.State();
                nextState = keyframe->controller.NextState();
                blend = keyframe->controller.BlendWeight();
            }
        } else if(const auto* animator = actor.GetComponent<AnimatorComponent>()) {
            if(matchesAsset(animator->controllerAsset)) {
                currentState = animator->state;
                nextState = animator->nextState;
            }
        }
        if(const auto* player = AnimationStudioDiagnostics::ControllerInputs(context, document_); player && !player->Samples().empty()) {
            const auto& sample = player->Samples().front();
            const auto clip = level->Animations().PlaybackClip(sample.asset);
            if(clip && (*clip)->duration > 0) {
                progress = std::clamp(sample.time / (*clip)->duration, 0.0f, 1.0f);
            }
        }
    }
    const auto region = ImGui::GetContentRegionAvail();
    const auto canvasHeight = (std::max)(230.0f, region.y - 8.0f);
    // ImNodesの子から来るホイールをこのWindowで受け止め、親の設定欄へ渡さない。
    // ImGuiのスクロール位置は毎フレーム原点へ戻し、倍率とpanはNodeEditorだけで管理する。
    ImGui::SetNextWindowContentSize({(std::max)(1.0f, region.x) + 2.0f, canvasHeight + 2.0f});
    ImGui::SetNextWindowScroll({0, 0});
    // 折りたたみや狭いドックで描画領域がクリップされている間はImNodesを更新しない。
    if(!ImGui::BeginChild("AnimatorCanvas", {0, canvasHeight}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar)) {
        ImGui::EndChild();
        return;
    }
    const float drawZoom = nodeZoom_;
    const auto origin = ImGui::GetCursorScreenPos();
    std::array<float,2> size{};
    bool hovered = false;
    std::vector<UI::NodeEditor::Layout> layouts{{1,{-160,20}},{2,{-160,140}}};
    {
        auto& theme = nodeEditor_.Theme();
        if (theme.types.empty()) {
            theme.types["Exec"] = {theme.white, UI::PinShape::Triangle};
            theme.categories = {{"State", theme.blue}, {"Entry", theme.gold}, {"Active", theme.green},
                {"Next", theme.gold}, {"Any State", theme.cyan}};
        }
        std::set<std::string> sources, destinations;
        destinations.insert(controller.entry);
        for (const auto& edge : controller.transitions) {
            sources.insert(edge.from);
            destinations.insert(edge.to);
        }
        // 接続済みの出力ピンからも、新しい遷移のドラッグを開始できるようにする。
        UI::NodeEditorCanvas canvas(nodeEditor_, drawZoom, false);
        const auto available = ImGui::GetWindowSize();
        size = {available.x,available.y};
        for(int special : {1,2}) {
            const auto position = special == 1 ? std::array<float,2>{-160,20} : std::array<float,2>{-160,140};
            nodeEditor_.SetNodePosition(special,{position[0]*drawZoom,position[1]*drawZoom});
            const auto name = special == 1 ? "Entry" : "Any State";
            UI::NodeDef def{special, name, name};
            def.draggable = false;
            const bool linked = special == 1 ?
                std::ranges::find(controller.states, controller.entry, &AnimatorState::name) != controller.states.end() :
                sources.contains(name);
            def.pins.push_back({special * 3 + 1, special == 1 ? "Start" : "Transition", "Exec",
                UI::PinDirection::Output, linked});
            nodeEditor_.DrawNode(def);
        }
        for(size_t index = 0; index < controller.states.size(); ++index) {
            auto& state = controller.states[index];
            const int id = static_cast<int>(index)+10;
            layouts.push_back({id,state.position});
            nodeEditor_.SetNodePosition(id,{state.position[0]*drawZoom,state.position[1]*drawZoom});
            const auto category = state.name == currentState ? "Active" : state.name == nextState ? "Next" :
                state.name == controller.entry ? "Entry" : "State";
            UI::NodeDef def{id, state.name, category};
            def.pins = {{id * 3, "State", "Exec", UI::PinDirection::Input, destinations.contains(state.name)},
                {id * 3 + 1, "Transition", "Exec", UI::PinDirection::Output, sources.contains(state.name)}};
            if (drawZoom >= .65f || state.name == currentState || state.name == nextState) {
                def.bodyId = id * 3 + 2;
                def.body = [&] {
                    if(state.name == currentState) {
                        ImGui::TextUnformatted("Active");
                        if(progress >= 0) {
                            ImGui::ProgressBar(progress, {110 * drawZoom, 0});
                        }
                    }
                    if(state.name == nextState) {
                        ImGui::ProgressBar(blend, {120 * drawZoom, 0});
                    }
                    if(drawZoom >= .65f) {
                        const auto oldName = state.name;
                        ImGui::SetNextItemWidth(160 * drawZoom);
                        if(AnimationStudioWidgets::TextField("##StateName", state.name)) {
                            if(controller.entry == oldName) {
                                controller.entry = state.name;
                            }
                            for(auto& transition : controller.transitions) {
                                if(transition.from == oldName) {
                                    transition.from = state.name;
                                }
                                if(transition.to == oldName) {
                                    transition.to = state.name;
                                }
                            }
                            changed = true;
                        }
                        ImGui::SetItemTooltip("State name");
                        if(state.blend == "Clip") {
                            ImGui::SetNextItemWidth(160 * drawZoom);
                            changed |= widgets_.AssetField(context, document_, "Clip", state.asset, ".nxanim");
                        } else {
                            ImGui::TextUnformatted(state.blend.c_str());
                        }
                        ImGui::SetNextItemWidth(96 * drawZoom);
                        changed |= ImGui::DragFloat("Speed", &state.speed, .01f, 0, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                        changed |= ImGui::Checkbox("Loop", &state.loop);
                    }
                };
            }
            nodeEditor_.DrawNode(def);
        }
        const auto stateId = [&](const std::string& name) {
            const auto found = std::ranges::find(controller.states,name,&AnimatorState::name);
            return found == controller.states.end() ? -1 : static_cast<int>(found-controller.states.begin())+10;
        };
        const int entry = stateId(controller.entry);
        if(entry >= 10) {
            nodeEditor_.DrawWire({1, 4, entry * 3, "Exec"});
        }
        for(size_t index = 0; index < controller.transitions.size(); ++index) {
            const auto& transition = controller.transitions[index];
            const int from = transition.from == "Any State" ? 2 : stateId(transition.from);
            const int to = stateId(transition.to);
            if(from >= 0 && to >= 10) {
                const bool active = transition.from == currentState && transition.to == nextState;
                nodeEditor_.DrawWire({static_cast<int>(index) + 10, from * 3 + 1, to * 3, "Exec", true, active});
            }
        }
        nodeEditor_.MiniMap();
        hovered = ImGui::IsWindowHovered() && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
        canvas.Close();
    }
    int start = 0, end = 0, destroyed = 0;
    nodeEditor_.ConnectionFeedback([](int output, int input) {
        return output % 3 == 1 && input % 3 == 0 && input / 3 >= 10 && output / 3 != input / 3;
    });
    const auto connect = [&](int outputPin, int inputPin) {
        int startPin = outputPin;
        int endPin = inputPin;
        if(startPin%3 == 0) {
            std::swap(startPin,endPin);
        }
        const int from = startPin/3, to = endPin/3;
        if(startPin%3 == 1 && endPin%3 == 0 && to >= 10 && to-10 < static_cast<int>(controller.states.size()) && from != to) {
            if(from == 1) {
                controller.entry = controller.states[to-10].name;
                changed = true;
            } else if(from == 2 || (from >= 10 && from-10 < static_cast<int>(controller.states.size()))) {
                AnimatorTransition transition;
                transition.from = from == 2 ? "Any State" : controller.states[from-10].name;
                transition.to = controller.states[to-10].name;
                controller.transitions.push_back(std::move(transition));
                document_.selectedTransition = static_cast<int>(controller.transitions.size())-1;
                changed = true;
            }
        }
    };
    if (nodeEditor_.LinkCreated(start, end)) {
        connect(start, end);
    }
    if(nodeEditor_.LinkDestroyed(destroyed) && destroyed >= 10 && destroyed-10 < static_cast<int>(controller.transitions.size())) {
        controller.transitions.erase(controller.transitions.begin()+destroyed-10);
        nodeEditor_.ClearSelection();
        changed = true;
    }
    const auto nodes = nodeEditor_.SelectedNodes(), links = nodeEditor_.SelectedLinks();
    if(hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && nodes.empty() && links.empty() && !ImGui::IsAnyItemActive()) {
        controllerSelection_ = false;
        document_.selectedTransition = -1;
    }
    if(nodes.size() == 1 && nodes[0] >= 10 && nodes[0]-10 < static_cast<int>(controller.states.size())) {
        if(!controllerSelection_ || document_.selected != nodes[0]-10) {
            parametersTab_ = false;
        }
        controllerSelection_ = true;
        document_.selected = nodes[0]-10;
        document_.selectedTransition = -1;
    }
    if(links.size() == 1 && links[0] >= 10 && links[0]-10 < static_cast<int>(controller.transitions.size())) {
        if(document_.selectedTransition != links[0]-10) {
            parametersTab_ = false;
        }
        document_.selectedTransition = links[0]-10;
    }
    int hoveredLink = 0;
    if(hovered && nodeEditor_.HoveredLink(hoveredLink) && hoveredLink >= 10 &&
        hoveredLink - 10 < static_cast<int>(controller.transitions.size())) {
        const auto& transition = controller.transitions[hoveredLink - 10];
        if(ImGui::BeginTooltip()) {
            ImGui::Text("%s -> %s", transition.from.c_str(), transition.to.c_str());
            for(const auto& condition : transition.conditions) {
                ImGui::Text("%s %s %.3g", condition.parameter.c_str(), condition.operation.c_str(), condition.value);
            }
            ImGui::EndTooltip();
        }
        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            document_.selectedTransition = hoveredLink - 10;
            ImGui::OpenPopup("Transition Settings");
        }
    }
    if(ImGui::BeginPopup("Transition Settings")) {
        const int index = document_.selectedTransition;
        if(index >= 0 && index < static_cast<int>(controller.transitions.size())) {
            auto& transition = controller.transitions[index];
            ImGui::Text("%s -> %s", transition.from.c_str(), transition.to.c_str());
            DrawTransitionSettings(transition, changed);
            // Runtimeは配列順に評価し、最初に成立した遷移を使う。
            ImGui::Text("Priority: %d", index + 1);
            ImGui::BeginDisabled(index == 0);
            if(ImGui::Button("Raise priority")) {
                std::swap(controller.transitions[index], controller.transitions[index - 1]);
                --document_.selectedTransition;
                nodeEditor_.ClearSelection();
                changed = true;
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(index + 1 >= static_cast<int>(controller.transitions.size()));
            if(ImGui::Button("Lower priority")) {
                std::swap(controller.transitions[index], controller.transitions[index + 1]);
                ++document_.selectedTransition;
                nodeEditor_.ClearSelection();
                changed = true;
            }
            ImGui::EndDisabled();
        }
        ImGui::EndPopup();
    }
    // ドラッグ結果を論理座標へ戻す。pan/zoom操作そのものではアセットをdirtyにしない。
    for(size_t index = 0; index < controller.states.size(); ++index) {
        const auto position = nodeEditor_.NodePosition(static_cast<int>(index)+10);
        const std::array<float,2> logical{position[0]/drawZoom,position[1]/drawZoom};
        auto& state = controller.states[index];
        if(std::abs(logical[0]-state.position[0]) > .01f || std::abs(logical[1]-state.position[1]) > .01f) {
            state.position = logical;
            changed = true;
        }
    }
    UI::NodeActions actions;
    const auto selectedStates = [&] {
        auto ids = nodeEditor_.SelectedNodes();
        std::erase_if(ids, [&](int id) {
            return id < 10 || id - 10 >= static_cast<int>(controller.states.size());
        });
        return ids;
    };
    actions.Shortcuts(hovered, !selectedStates().empty(), !controllerGraph_.stateClipboard_.empty());
    if (actions.remove) {
        std::set<std::string> removed;
        for(int id : nodes) {
            if(id >= 10 && id-10 < static_cast<int>(controller.states.size())) {
                removed.insert(controller.states[id-10].name);
            }
        }
        // 最後のStateは残す。空Controllerは保存時に拒否されるため、編集操作でも壊さない。
        if(removed.size() < controller.states.size()) {
            std::erase_if(controller.states,[&](const auto& state) { return removed.contains(state.name); });
            std::erase_if(controller.transitions,[&](const auto& transition) { return removed.contains(transition.from) || removed.contains(transition.to); });
            if(removed.contains(controller.entry) && !controller.states.empty()) {
                controller.entry = controller.states.front().name;
            }
            changed |= !removed.empty();
        }
        if(removed.empty()) {
            auto ordered = links;
            std::ranges::sort(ordered,std::greater<>());
            for(int id : ordered) {
                if(id >= 10 && id-10 < static_cast<int>(controller.transitions.size())) {
                    controller.transitions.erase(controller.transitions.begin()+id-10);
                    changed = true;
                }
            }
        }
        nodeEditor_.ClearSelection();
    }
    UI::NodeEditor::ContextHit hit{};
    int dropped = 0;
    const auto cursor = ImGui::GetMousePos();
    const auto pan = nodeEditor_.Panning();
    std::array destination{(cursor.x - origin.x - pan[0]) / drawZoom, (cursor.y - origin.y - pan[1]) / drawZoom};
    if (nodeEditor_.ContextClick({origin.x, origin.y}, drawZoom, hit) || nodeEditor_.DroppedPin(dropped)) {
        controllerGraph_.dragPin_ = dropped;
        if (dropped) {
            hit = {UI::NodeEditor::ContextTarget::Canvas, 0, destination};
        }
        // ステートのピンを右クリックした場合も所属ステートの操作を維持する。
        const int node = hit.target == UI::NodeEditor::ContextTarget::Node ? hit.id :
            hit.target == UI::NodeEditor::ContextTarget::Pin ? hit.id / 3 : 0;
        controllerGraph_.contextState_ = node >= 10 ? node - 10 : -1;
        controllerGraph_.contextTransition_ = hit.target == UI::NodeEditor::ContextTarget::Link && hit.id >= 10 ? hit.id - 10 : -1;
        if (controllerGraph_.contextState_ >= 0 && !nodeEditor_.NodeSelected(node)) {
            nodeEditor_.ClearSelection();
            nodeEditor_.SelectNode(node);
        }
        controllerGraph_.contextGraphPosition_ = hit.position;
        ImGui::OpenPopup("Controller Context");
    }
    bool openTransition = false;
    bool openStateName = false;
    const auto uniqueName = [&](const std::string& prefix) {
        size_t suffix = 1;
        std::string name;
        do {
            name = prefix + std::to_string(suffix++);
        } while(std::ranges::find(controller.states, name, &AnimatorState::name) != controller.states.end());
        return name;
    };
    const auto addState = [&](AnimatorState state) {
        if(controller.states.empty()) {
            controller.entry = state.name;
        }
        controller.states.push_back(std::move(state));
        controllerSelection_ = true;
        parametersTab_ = false;
        document_.selected = static_cast<int>(controller.states.size()) - 1;
        document_.selectedTransition = -1;
        nodeEditor_.ClearSelection();
        changed = true;
    };
    if(ImGui::BeginPopup("Controller Context")) {
        destination = controllerGraph_.contextGraphPosition_;
        if(controllerGraph_.contextState_ >= 0 && controllerGraph_.contextState_ < static_cast<int>(controller.states.size())) {
            const auto state = controller.states[controllerGraph_.contextState_];
            if(ImGui::MenuItem("State Details")) {
                controllerDetailsOpen_ = true;
                narrowDetailsActive_ = true;
                controllerSelection_ = true;
                parametersTab_ = false;
                document_.selectedTransition = -1;
                document_.selected = controllerGraph_.contextState_;
                nodeEditor_.ClearSelection();
            }
            if(ImGui::MenuItem("Set as Entry")) {
                controller.entry = state.name;
                changed = true;
            }
            if (ImGui::MenuItem("Duplicate State", "Ctrl+D", false, controller.states.size() < 1024)) {
                actions.duplicate = true;
            }
            if(ImGui::MenuItem("Delete State", nullptr, false, controller.states.size() > 1)) {
                controller.states.erase(controller.states.begin() + controllerGraph_.contextState_);
                std::erase_if(controller.transitions, [&](const auto& edge) { return edge.from == state.name || edge.to == state.name; });
                if(controller.entry == state.name) {
                    controller.entry = controller.states.front().name;
                }
                document_.selectedTransition = -1;
                nodeEditor_.ClearSelection();
                changed = true;
            }
        } else if(controllerGraph_.contextTransition_ >= 0 && controllerGraph_.contextTransition_ < static_cast<int>(controller.transitions.size())) {
            if(ImGui::MenuItem("Edit Transition")) {
                parametersTab_ = false;
                document_.selectedTransition = controllerGraph_.contextTransition_;
                nodeEditor_.ClearSelection();
                openTransition = true;
            }
            if(ImGui::MenuItem("Delete Transition")) {
                controller.transitions.erase(controller.transitions.begin() + controllerGraph_.contextTransition_);
                document_.selectedTransition = -1;
                nodeEditor_.ClearSelection();
                changed = true;
            }
        } else {
            const bool quickAdd = !controllerGraph_.dragPin_ && ImGui::MenuItem("Add State", nullptr, false, controller.states.size() < 1024);
            const bool fromPalette = controller.states.size() < 1024 &&
                nodeEditor_.Palette({{0, "State", "Animation", "clip transition motion ステート"}}) == 0;
            if (quickAdd || fromPalette) {
                AnimatorState state;
                if(!controller.states.empty()) {
                    state.asset = controller.states.front().asset;
                }
                state.name = uniqueName("State");
                state.position = controllerGraph_.contextGraphPosition_;
                controllerGraph_.pendingState_ = std::move(state);
                openStateName = true;
            }
            if(ImGui::MenuItem("Parameters")) {
                controllerDetailsOpen_ = parameterDetailsOpen_ = true;
                narrowDetailsActive_ = true;
            }
            if(ImGui::MenuItem("Frame All")) {
                frameAll = true;
            }
        }
        const auto selection = selectedStates();
        actions.copy |= ImGui::MenuItem("Copy", "Ctrl+C", false, !selection.empty());
        actions.paste |= ImGui::MenuItem("Paste", "Ctrl+V", false, !controllerGraph_.stateClipboard_.empty());
        nodeEditor_.GroupMenu(selection);
        ImGui::EndPopup();
    }
    // 遷移の参照はステート名なので、複製した全ステートの名前を確定してから張り直す。
    std::vector<AnimatorState> states;
    std::vector<AnimatorTransition> transitions;
    if (actions.copy || actions.duplicate) {
        std::set<std::string> included;
        for (int id : selectedStates()) {
            states.push_back(controller.states[id - 10]);
            included.insert(states.back().name);
        }
        for (const auto& edge : controller.transitions) {
            if (included.contains(edge.from) && included.contains(edge.to)) {
                transitions.push_back(edge);
            }
        }
        if (actions.copy) {
            controllerGraph_.stateClipboard_ = states;
            controllerGraph_.transitionClipboard_ = transitions;
        }
    }
    if (actions.paste) {
        states = controllerGraph_.stateClipboard_;
        transitions = controllerGraph_.transitionClipboard_;
    }
    if ((actions.duplicate || actions.paste) && controller.states.size() + states.size() <= 1024) {
        std::map<std::string, std::string> renamed;
        for (auto state : states) {
            const auto name = uniqueName(state.name + "_Copy");
            renamed[state.name] = name;
            state.name = name;
            for (size_t axis = 0; axis < 2; ++axis) {
                state.position[axis] += actions.paste ? destination[axis] - states.front().position[axis] : 40.f;
            }
            addState(std::move(state));
        }
        for (auto& edge : transitions) {
            edge.from = renamed.at(edge.from);
            edge.to = renamed.at(edge.to);
            controller.transitions.push_back(std::move(edge));
        }
    }
    // メニュー終了後にキャンバスのID階層で開き、名前が確定した時点で追加を履歴に残す。
    const auto stateNamePopup = context.text.Label("animation.state.name", "ControllerStateName");
    if(openStateName) {
        ImGui::OpenPopup(stateNamePopup.c_str());
    }
    if(ImGui::BeginPopupModal(stateNamePopup.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if(controllerGraph_.pendingState_) {
            if(ImGui::IsWindowAppearing()) {
                ImGui::SetKeyboardFocusHere();
            }
            const bool enter = ImGui::InputText("##StateName", &controllerGraph_.pendingState_->name,
                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            constexpr std::string_view whitespace = " \t\r\n";
            const auto first = controllerGraph_.pendingState_->name.find_first_not_of(whitespace);
            const auto name = first == std::string::npos ? std::string{} :
                controllerGraph_.pendingState_->name.substr(first, controllerGraph_.pendingState_->name.find_last_not_of(whitespace) - first + 1);
            const bool valid = !name.empty() && name != "Any State" && controller.states.size() < 1024 &&
                std::ranges::find(controller.states, name, &AnimatorState::name) == controller.states.end();
            if(!name.empty() && !valid) {
                ImGui::TextDisabled("%s", context.text.Text("animation.state.invalidName").c_str());
            }
            ImGui::BeginDisabled(!valid);
            const bool apply = ImGui::Button(context.text.Text("cb.apply").c_str());
            ImGui::EndDisabled();
            ImGui::SameLine();
            const bool cancel = ImGui::Button(context.text.Text("cancel").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape);
            if(!cancel && valid && (enter || apply)) {
                controllerGraph_.pendingState_->name = name;
                addState(std::move(*controllerGraph_.pendingState_));
                if (controllerGraph_.dragPin_) {
                    const int added = (document_.selected + 10) * 3;
                    connect(controllerGraph_.dragPin_, controllerGraph_.dragPin_ % 3 == 1 ? added : added + 1);
                }
            }
            if(cancel || (valid && (enter || apply))) {
                controllerGraph_.pendingState_.reset();
                ImGui::CloseCurrentPopup();
            }
        } else {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if(openTransition) {
        ImGui::OpenPopup("Transition Settings");
    }
    if(frameAll) {
        nodeZoom_ = nodeEditor_.FrameAll(layouts,size,drawZoom);
    } else if(resetZoom) {
        nodeZoom_ = nodeEditor_.ZoomAt(drawZoom,1,{size[0]*.5f,size[1]*.5f});
    } else if(zoomIn || zoomOut) {
        const float targetZoom = zoomIn ? drawZoom * 1.15f : drawZoom / 1.15f;
        nodeZoom_ = nodeEditor_.ZoomAt(drawZoom, targetZoom, {size[0]*.5f,size[1]*.5f});
    } else if (hovered) {
        nodeZoom_ = nodeEditor_.ZoomFromWheel(drawZoom, {origin.x, origin.y});
    }
    ImGui::EndChild();
}
