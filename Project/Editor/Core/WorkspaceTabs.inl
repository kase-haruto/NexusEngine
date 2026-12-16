void EditorWorkspace::DrawWorkspaceBar() {
    if (!contentBrowser_) {
        return;
    }
    auto& browser = *contentBrowser_;
    auto requested = std::exchange(panels_.requestedEditor, {});
    const auto previous = activeMaterial_;
    const auto previousSuffix = workspaceSuffix_;
    const auto selectMaterial = [&](const auto& file) {
        activeMaterial_ = file;
        activeEditor_ = "MaterialEditor";
        browser.materialEditorFile = file;
    };
    if (requested == "InputConfiguration") {
        activeEditor_ = requested;
    } else if (requested == "AnimationStudio") {
        studioTab_ = true;
        activeEditor_ = requested;
    } else if (!browser.materialEditorFile.empty() &&
               (requested == "MaterialEditor" || browser.materialEditorFile != activeMaterial_)) {
        const auto file = WorkspaceFile(browser.materialEditorFile);
        if (std::ranges::find(materialTabs_, file) == materialTabs_.end()) {
            materialTabs_.push_back(file);
        }
        selectMaterial(file);
    }
    if (activeEditor_ == "MaterialEditor" && activeMaterial_.empty()) {
        activeEditor_.clear();
    }
    if (activeEditor_.empty() && !currentWorld_.empty()) {
        activeEditor_ = "Prefab";
    } else if (activeEditor_ == "Prefab" && !session_.IsEditingPrefab()) {
        activeEditor_.clear();
    }
    // 横スクロールのための空行を予約せず、フォントに合わせた一段だけを確保する。
    const float em = ImGui::GetFontSize();
    const float height = ImGui::GetFrameHeight() + 4.f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {4.f, 0.f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_TitleBg));
    const bool visible = ImGui::BeginViewportSideBar("###WorkspaceTabs", ImGui::GetMainViewport(), ImGuiDir_Up,
        height, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (visible) {
        if (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0.f) {
            ImGui::SetScrollX(ImGui::GetScrollX() - ImGui::GetIO().MouseWheel * em * 5.f);
        }
        if (exitAfterMaterials_ && !closingMaterial_.empty() && browser.MaterialDirty(closingMaterial_) &&
            !ImGui::IsPopupOpen("Unsaved material") && browser.saveAndClose.empty()) {
            selectMaterial(closingMaterial_);
            ImGui::OpenPopup("Unsaved material");
        }
        // アイコン・ラベル・未保存印は同じヒット領域に収め、閉じる操作だけを分ける。
        bool closePressed = false;
        const auto tab = [&](const char* icon, const std::string& name, bool selected, bool dirty, bool closable) {
            const auto pos = ImGui::GetCursorScreenPos();
            const float textWidth = ImGui::CalcTextSize(name.c_str()).x;
            const float labelWidth = (std::min)(textWidth, em * 13.f);
            const float mainWidth = em * (dirty ? 3.25f : 2.5f) + labelWidth;
            const float width = mainWidth + (closable ? em * 1.35f : 0.f);
            const float mid = pos.y + height * .5f;
            const bool pressed = ImGui::InvisibleButton("##SelectWorkspace", {mainWidth, height});
            // 選択が変わった時だけ追従し、利用者のホイール操作とは競合させない。
            if (selected) {
                auto* storage = ImGui::GetStateStorage();
                const auto last = ImHashStr("WorkspaceSelection");
                const int id = static_cast<int>(ImGui::GetItemID());
                if (storage->GetInt(last) != id) {
                    storage->SetInt(last, id);
                    const float x = pos.x - ImGui::GetWindowPos().x;
                    if (x < 0.f || x + width > ImGui::GetWindowWidth()) {
                        ImGui::SetScrollFromPosX(x + width * .5f, .5f);
                    }
                }
            }
            const bool hovered = ImGui::IsItemHovered();
            closePressed = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle) && closable;
            if (hovered && labelWidth < textWidth) {
                ImGui::SetTooltip("%s", name.c_str());
            }
            bool closeHovered = false;
            if (closable) {
                ImGui::SameLine(0, 0);
                const bool clicked = ImGui::InvisibleButton("##CloseWorkspace", {width - mainWidth, height});
                closePressed = closePressed || clicked;
                closeHovered = ImGui::IsItemHovered();
            }
            auto* draw = ImGui::GetWindowDrawList();
            const ImVec2 end{pos.x + width, pos.y + height};
            const auto accent = ImGui::GetColorU32(ImGuiCol_TabSelectedOverline);
            if (selected || hovered || closeHovered) {
                draw->AddRectFilled(pos, end, ImGui::GetColorU32(selected ? ImGuiCol_WindowBg : ImGuiCol_FrameBgHovered));
            }
            if (selected) {
                draw->AddRectFilled(pos, {end.x, pos.y + 2.f}, accent);
            } else {
                draw->AddLine({end.x, pos.y + 6.f}, {end.x, end.y - 6.f}, ImGui::GetColorU32(ImGuiCol_Border));
            }
            const float left = pos.x + em * .55f;
            const float top = mid - em * .5f;
            if (const auto* image = UI::FindEditorIcon(icon)) {
                const auto region = UI::ResolveEditorIconRegion(*image, em);
                draw->AddImage(*image, {left, top}, {left + em, top + em}, region.uv0, region.uv1, ImGui::GetColorU32(region.tint));
            }
            const float textX = left + em * 1.35f;
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_Text, selected || hovered ? 1.f : .8f));
            // 端数座標を丸める省略描画は長い名前だけに使い、短い名前の末尾が欠けるのを防ぐ。
            if (textWidth <= labelWidth) {
                draw->AddText({textX, top}, ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
            } else {
                ImGui::RenderTextEllipsis(draw, {textX, top}, {textX + labelWidth, top + em},
                    textX + labelWidth, name.c_str(), nullptr, nullptr);
            }
            ImGui::PopStyleColor();
            if (dirty) {
                draw->AddCircleFilled({textX + labelWidth + em * .55f, mid}, em * .19f, accent);
            }
            if (closable) {
                const float x = end.x - em * .75f;
                const float r = em * .21f;
                if (closeHovered) {
                    draw->AddCircleFilled({x, mid}, em * .53f, ImGui::GetColorU32(ImGuiCol_ButtonHovered));
                }
                const auto ink = ImGui::GetColorU32(ImGuiCol_Text, closeHovered ? 1.f : .65f);
                draw->AddLine({x-r, mid-r}, {x+r, mid+r}, ink, 1.4f);
                draw->AddLine({x-r, mid+r}, {x+r, mid-r}, ink, 1.4f);
            }
            return pressed;
        };
        const auto dirtyWorld = [&](const std::filesystem::path& path) {
            if (path == currentWorld_) {
                return documents_.IsDirty();
            }
            const auto& parked = worlds_.at(path);
            return parked.dirty || parked.history.IsDirty();
        };
        if (tab("asset_level", "Scene Editor", activeEditor_.empty(), dirtyWorld({}), false)) {
            pendingPrefab_ = std::filesystem::path{};
        }
        for (auto& entry : panels_.Entries()) {
            if (entry.Id() != "InputConfiguration" || !entry.isOpen) {
                continue;
            }
            auto* input = static_cast<InputConfigurationPanel*>(entry.panel.get());
            const bool dirty = input && input->HasUnsavedChanges();
            ImGui::PushID("InputConfiguration");
            ImGui::SameLine(0, 1.f);
            if (tab("asset_input_action", text_.Text("input.title"), activeEditor_ == entry.id, dirty, true)) {
                activeEditor_ = entry.id;
            }
            if (closePressed) {
                if (dirty) {
                    activeEditor_ = entry.id;
                    notifications_.Push(text_.Text("input.workspace.unsavedClose"), true);
                } else {
                    entry.isOpen = false;
                    if (activeEditor_ == entry.id) {
                        activeEditor_.clear();
                    }
                }
            }
            ImGui::PopID();
            break;
        }
        for (const auto& file : prefabTabs_) {
            ImGui::SameLine(0, 1.f);
            ImGui::PushID(AssetCatalog::Utf8(file).c_str());
            const auto label = AssetCatalog::Utf8(file.stem());
            if (tab("asset_prefab", label, activeEditor_ == "Prefab" && currentWorld_ == file, dirtyWorld(file), true)) {
                pendingPrefab_ = file;
            }
            if (closePressed) {
                closePrefab_ = file;
            }
            ImGui::PopID();
        }
        if (!closePrefab_.empty() && !session_.IsPlaying()) {
            bool close = !dirtyWorld(closePrefab_);
            if (!close) {
                ImGui::OpenPopup("Unsaved prefab");
            }
            if (ImGui::BeginPopupModal("Unsaved prefab", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextUnformatted(AssetCatalog::Utf8(closePrefab_.filename()).c_str());
                if (ImGui::Button("Save & Close")) {
                    if (currentWorld_ == closePrefab_) {
                        close = documents_.Save();
                    } else {
                        auto saved = worlds_.at(closePrefab_).document->Save();
                        close = saved.has_value();
                        Report(saved);
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Discard")) {
                    close = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel")) {
                    closePrefab_.clear();
                    exitAfterPrefabs_ = false;
                    ImGui::CloseCurrentPopup();
                }
                if (close) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            if (close) {
                if (currentWorld_ == closePrefab_) {
                    SwitchWorld({});
                }
                if (currentWorld_ != closePrefab_) {
                    worlds_.erase(closePrefab_);
                    workspaceIds_.erase(closePrefab_);
                    std::erase(prefabTabs_, closePrefab_);
                    closePrefab_.clear();
                    if (exitAfterPrefabs_) {
                        exitAfterPrefabs_ = false;
                        RequestExit();
                    }
                }
            }
        }
        for (const auto& file : materialTabs_) {
            ImGui::SameLine(0, 1.f);
            ImGui::PushID(AssetCatalog::Utf8(file).c_str());
            const auto label = AssetCatalog::Utf8(file.stem());
            if (tab("asset_material", label, activeEditor_ == "MaterialEditor" && activeMaterial_ == file, browser.MaterialDirty(file), true)) {
                selectMaterial(file);
            }
            if (closePressed) {
                closingMaterial_ = file;
                if (browser.MaterialDirty(file)) {
                    selectMaterial(file);
                    ImGui::PopID();
                    ImGui::OpenPopup("Unsaved material");
                    continue;
                }
            }
            ImGui::PopID();
        }
        if (studioTab_) {
            const auto& current = animationStudio_.reference;
            if (!animationStudio_.pendingOpen && std::ranges::find(studioTabs_, current) == studioTabs_.end()) {
                studioTabs_.push_back(current);
            }
            bool close = false;
            for (const auto& path : studioTabs_) {
                ImGui::SameLine(0, 1.f);
                ImGui::PushID(path.c_str());
                const auto name = AssetCatalog::Utf8(std::filesystem::path(ConvertString(path)).stem());
                const bool selected = activeEditor_ == "AnimationStudio" && current == path;
                if (tab("asset_animation", name, selected, animationStudio_.DraftDirty(path), selected)) {
                    activeEditor_ = "AnimationStudio";
                    if (current != path) {
                        animationStudio_.pendingOpen = assets_->Root() / ConvertString(path);
                    }
                }
                if (closePressed) {
                    close = true;
                }
                ImGui::PopID();
            }
            if (close && animationStudio_.dirty) {
                close = false;
                ImGui::OpenPopup("Close Animation Studio");
            }
            if (ImGui::BeginPopupModal("Close Animation Studio", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                if (ImGui::Button("Save & Close")) {
                    const auto result = animationStudio_.Save();
                    animationStudio_.Report(result);
                    close = result.has_value();
                }
                ImGui::SameLine();
                if (ImGui::Button("Discard")) {
                    close = true;
                }
                ImGui::SameLine();
                if (close || ImGui::Button("Cancel")) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            if (close) {
                std::erase(studioTabs_, current);
                animationStudio_.StopPreview(session_);
                animationStudio_.CloseActive();
                studioTab_ = !studioTabs_.empty();
                if (studioTab_) {
                    animationStudio_.pendingOpen = assets_->Root() / ConvertString(studioTabs_.back());
                } else {
                    activeEditor_.clear();
                }
            }
        }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {.5f, .5f});
        if (ImGui::BeginPopupModal("Unsaved material", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(AssetCatalog::Utf8(closingMaterial_.filename()).c_str());
            if (ImGui::Button("Save & Close")) {
                // 保存は文書の競合検査・Undo登録を通し、成功後のフレームでのみ閉じる。
                browser.saveAndClose = closingMaterial_;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Discard")) {
                browser.ApplyMaterialDraft(closingMaterial_, std::nullopt);
                browser.materialDocuments.erase(closingMaterial_);
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                exitAfterMaterials_ = false;
                closingMaterial_.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    ImGui::End();
    if (!closingMaterial_.empty() && !browser.MaterialDirty(closingMaterial_)) {
        std::erase(materialTabs_, closingMaterial_);
        workspaceIds_.erase(closingMaterial_);
        if (activeMaterial_ == closingMaterial_) {
            activeMaterial_.clear();
            browser.materialEditorFile.clear();
            if (activeEditor_ == "MaterialEditor") {
                activeEditor_.clear();
            }
        }
        closingMaterial_.clear();
        if (exitAfterMaterials_) {
            exitAfterMaterials_ = false;
            RequestExit();
        }
    }
    RestoreWorkspacePanels(previous, previousSuffix);
}

// タブ決定後にプレビュー状態とパネル表示を切り替える。
void EditorWorkspace::RestoreWorkspacePanels(const std::filesystem::path& previous, const std::string& previousSuffix) {
    auto& browser = *contentBrowser_;
    if (previous != activeMaterial_) {
        if (!previous.empty()) {
            browser.previewStates[previous] = browser;
        }
        static_cast<MaterialPreviewState&>(browser) = browser.previewStates[activeMaterial_];
    }
    workspaceSuffix_ = activeEditor_.empty() ? "" : "/" + activeEditor_;
    if (activeEditor_ == "MaterialEditor") {
        workspaceSuffix_ += "/" + workspaceIds_.at(activeMaterial_);
    } else if (activeEditor_ == "AnimationStudio") {
        workspaceSuffix_ += "/" + animationStudio_.reference;
    } else if (activeEditor_ == "Prefab") {
        workspaceSuffix_ += "/" + workspaceIds_[currentWorld_];
    }
    // パネルの開閉状態はレイアウトと同じキーで分ける。初回はSceneの設定を引き継ぐ。
    if (previousSuffix != workspaceSuffix_) {
        for (auto& entry : panels_.Entries()) {
            if (entry.id == "ContentBrowser" || entry.id == "OutputLog" || entry.id == "Terminal") {
                auto& saved = settings_.user.panels;
                saved[entry.id + previousSuffix] = entry.isOpen;
                const auto it = saved.find(entry.id + workspaceSuffix_);
                // Enhanced Inputは初回の編集面を広く確保する。補助パネルの開閉は個別に保存する。
                entry.isOpen = it == saved.end() ? activeEditor_ != "InputConfiguration" && saved[entry.id] : it->second;
            }
        }
    }
}
