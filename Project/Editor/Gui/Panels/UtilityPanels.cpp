#include "UtilityPanels.h"
#include "Editor/Gui/ViewportOverlayText.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include "Editor/Services/SceneEditService.h"
#include "Runtime/Scene/Components/NameComponent.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Editor/Gui/Widgets/SearchBar.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/SelectionService.h"
#include "Editor/Services/SourceFileActions.h"
#include "Editor/Services/ContentDragPayload.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/SceneEditService.h"
#include "Editor/Core/EditorSession.h"
#include "Foundation/Logging/Logger.h"
#include "Graphics/Material/MaterialAsset.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/imgui/imgui_internal.h"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <fstream>
#include <iterator>

namespace NexusEngine {
    namespace {
        constexpr char kPlaceActorPayload[] = "NEXUS_PLACE_ACTOR";
    }

    void PlaceActorsPanel::Draw(const EditorContext& context) {
        UI::SearchBar("PlaceActorSearch", search_, context.text.Text("place.search").c_str());
        const auto entries = context.sceneEdits.Placeables();
        std::vector<std::string_view> categories{"all", "recent", "favorites"};
        for (const auto& entry : entries) {
            if (std::ranges::find(categories, entry.category) == categories.end()) {
                categories.push_back(entry.category);
            }
        }

        const float font = ImGui::GetFontSize();
        const float railWidth = 1.8f * font;
        const float radius = .28f * font;
        const float rowHeight = font * (density_ == Density::Compact ? 1.8f :
            density_ == Density::Standard ? 2.25f : 2.75f);
        const auto drawDensityMenu = [&] {
            if (ImGui::BeginMenu(context.text.Text("place.density").c_str())) {
                if (ImGui::MenuItem(context.text.Text("place.density.compact").c_str(), nullptr, density_ == Density::Compact)) {
                    density_ = Density::Compact;
                }
                if (ImGui::MenuItem(context.text.Text("place.density.standard").c_str(), nullptr, density_ == Density::Standard)) {
                    density_ = Density::Standard;
                }
                if (ImGui::MenuItem(context.text.Text("place.density.spacious").c_str(), nullptr, density_ == Density::Spacious)) {
                    density_ = Density::Spacious;
                }
                ImGui::EndMenu();
            }
        };
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {font * .36f, font * .17f});
        // カテゴリとカードを別々にスクロールさせ、長い一覧でもカテゴリを表示し続ける。
        if (ImGui::BeginChild("PlaceActorCategories", {railWidth, 0}, ImGuiChildFlags_None,
            ImGuiWindowFlags_NoScrollbar)) {
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, radius);
            for (const auto category : categories) {
                const auto title = context.text.Text("place." + std::string(category));
                const auto icon = category == "recent" ? "place.recent" : category == "favorites" ? "favorite" :
                    category == "basic" ? "scene.entity" : category == "lights" ? "scene.light" :
                    category == "shapes" ? "scene.model" : category == "environment" ? "scene.sky" :
                    category == "blockout" ? "collection" : "view_grid";
                ImGui::PushID(category.data(), category.data() + category.size());
                const bool selected = category_ == category;
                const auto origin = ImGui::GetCursorScreenPos();
                if (selected) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
                }
                if (ImGui::Button("##Category", {railWidth, railWidth})) {
                    category_ = category;
                }
                if (selected) {
                    ImGui::PopStyleColor();
                }
                if (ImGui::IsItemVisible()) {
                    UI::DrawEditorIcon(icon, {origin.x + .4f * font, origin.y + .4f * font}, font);
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                    ImGui::SetTooltip("%s", title.c_str());
                }
                ImGui::PopID();
            }
            ImGui::PopStyleVar();
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextDisabled("%s", context.text.Text("place." + category_).c_str());
        const bool showCards = ImGui::BeginChild("PlaceActorCards");
        const ImGuiTextFilter filter(search_.c_str());
        const auto drawEntry = [&](const SceneEditService::Placeable& entry) {
            const auto key = "place." + std::string(entry.id);
            const auto name = context.text.Text(key);
            if (!filter.PassFilter(name.c_str()) && !filter.PassFilter(entry.id.data(), entry.id.data() + entry.id.size())) {
                return;
            }
            ImGui::PushID(entry.id.data(), entry.id.data() + entry.id.size());
            const auto origin = ImGui::GetCursorScreenPos();
            const float height = rowHeight;
            const float width = ImGui::GetContentRegionAvail().x;
            const bool favorite = std::ranges::find(favorites_, entry.id) != favorites_.end();
            // 本体はImGuiのSelectableとして登録し、カードの描画とドラッグ元を同じ矩形に揃える。
            ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32(0,0,0,0));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(0,0,0,0));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, IM_COL32(0,0,0,0));
            if (ImGui::Selectable("##Actor", selectedActor_ == entry.id, ImGuiSelectableFlags_None, {width, height})) {
                selectedActor_ = entry.id;
            }
            ImGui::PopStyleColor(3);
            const bool hovered = ImGui::IsItemHovered();
            if (ImGui::IsItemVisible()) {
                auto* draw = ImGui::GetWindowDrawList();
                const auto lo = ImGui::GetItemRectMin();
                const auto hi = ImGui::GetItemRectMax();
                const auto fill = selectedActor_ == entry.id ? ImGuiCol_HeaderActive :
                    hovered ? ImGuiCol_HeaderHovered : ImGuiCol_FrameBg;
                draw->AddRectFilled(lo, hi, ImGui::GetColorU32(fill), radius);
                const float tile = std::min(height - .24f * font, 1.85f * font);
                const ImVec2 iconOrigin{lo.x + font * .27f, (lo.y + hi.y - tile) * .5f};
                draw->AddRectFilled(iconOrigin, {iconOrigin.x + tile, iconOrigin.y + tile},
                    ImGui::GetColorU32(ImGuiCol_WindowBg), radius);
                const float inset = (tile - font) * .5f;
                UI::DrawEditorIcon(entry.icon, {iconOrigin.x + inset, iconOrigin.y + inset}, font);
                const float grip = hi.x - font * .9f;
                const float center = (lo.y + hi.y) * .5f;
                const auto color = ImGui::GetColorU32(ImGuiCol_Text);
                if (grip > iconOrigin.x + tile + font) {
                    draw->PushClipRect({iconOrigin.x + tile, lo.y}, {grip - font * .45f, hi.y}, true);
                    draw->AddText({iconOrigin.x + tile + font * .42f, center - font * .5f}, color, name.c_str());
                    draw->PopClipRect();
                    for (int row = -1; row <= 1; ++row) {
                        for (int column = 0; column < 2; ++column) {
                            draw->AddCircleFilled({grip + column * .23f * font, center + row * .25f * font},
                                .065f * font, color);
                        }
                    }
                }
            }
            if (hovered && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                ImGui::SetTooltip("%s", context.text.Text((key + ".hint")).c_str());
            }
            if (ImGui::BeginDragDropSource()) {
                selectedActor_ = entry.id;
                ImGui::SetDragDropPayload(kPlaceActorPayload, entry.id.data(), entry.id.size());
                ImGui::TextUnformatted(name.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginPopupContextItem("ActorOptions")) {
                drawDensityMenu();
                ImGui::Separator();
                if (ImGui::MenuItem(context.text.Text(favorite ? "place.favorite.remove" : "place.favorite.add").c_str())) {
                    if (favorite) {
                        std::erase(favorites_, entry.id);
                    } else {
                        favorites_.push_back(entry.id);
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        };
        if (showCards) {
            if (category_ == "recent") {
                for (const auto id : context.sceneEdits.RecentlyPlaced()) {
                    const auto entry = std::ranges::find(entries, id, &SceneEditService::Placeable::id);
                    if (entry != entries.end()) {
                        drawEntry(*entry);
                    }
                }
            } else {
                for (const auto& entry : entries) {
                    if (category_ == "all" || category_ == entry.category ||
                        (category_ == "favorites" && std::ranges::find(favorites_, entry.id) != favorites_.end())) {
                        drawEntry(entry);
                    }
                }
            }
        }
        // 空欄の右クリックでも密度を変更できる。カード上はお気に入りと同じPopupで扱う。
        if (showCards && ImGui::BeginPopupContextWindow("PlaceActorDisplay", ImGuiPopupFlags_MouseButtonRight |
            ImGuiPopupFlags_NoOpenOverItems)) {
            drawDensityMenu();
            ImGui::EndPopup();
        }
        ImGui::EndChild();
        ImGui::EndGroup();
        ImGui::PopStyleVar();
    }

    void EditorIconGuidePanel::Draw(const EditorContext& context) {
        if(ImGui::Button(context.text.Label("help.reloadGuide", "ReloadGuide").c_str())) loaded_ = false;
        if(!loaded_) {
            std::ifstream input(file_, std::ios::binary);
            contents_.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
            loaded_ = true;
        }
        ImGui::SameLine();
        if(ImGui::Button(context.text.Label("copy", "CopyGuide").c_str())) ImGui::SetClipboardText(contents_.c_str());
        ImGui::Separator();
        ImGui::TextWrapped("%s", contents_.empty() ? context.text.Text("help.guideUnavailable").c_str() : contents_.c_str());
    }
	namespace {
		ImVec4 LogColor(LogLevel level) {
			switch(level) {
			case LogLevel::Success: return {0, 1, 0, 1};
			case LogLevel::Warning: return {1, 1, 0, 1};
			case LogLevel::Error:
			case LogLevel::Critical: return {1, 0, 0, 1};
			default: return {1, 1, 1, 1};
			}
		}
		std::string LogLine(const OwnedLogRecord& record, const LocalizationService& text) {
			auto	time = std::chrono::system_clock::to_time_t(record.timestamp);
			std::tm local{};
			localtime_s(&local, &time);
			static constexpr const char* keys[] = {"log.trace", "log.debug", "log.info", "log.success", "log.warning", "log.error", "log.critical"};
			auto						 level	= static_cast<size_t>(record.level);
			std::ostringstream			 out;
			out << std::put_time(&local, "%H:%M:%S") << " [" << text.Text(keys[level < std::size(keys) ? level : std::size(keys) - 1]) << "] ["
				<< record.category << "] " << record.message << " (" << record.source << ')';
			return out.str();
		}
	} // namespace
    namespace {
        bool LogContains(std::string_view text, std::string_view query, bool matchCase) {
            if(query.empty()) {
                return true;
            }
            // ASCIIだけを折り畳む。UTF-8の日本語byteは変更せず、そのまま検索する。
            const auto equal = [matchCase](unsigned char a, unsigned char b) {
                if(!matchCase) {
                    if(a >= 'A' && a <= 'Z') {
                        a = static_cast<unsigned char>(a + ('a' - 'A'));
                    }
                    if(b >= 'A' && b <= 'Z') {
                        b = static_cast<unsigned char>(b + ('a' - 'A'));
                    }
                }
                return a == b;
            };
            return std::search(text.begin(), text.end(), query.begin(), query.end(), equal) != text.end();
        }
    }
    void OutputLogPanel::Draw(const EditorContext& context) {
        const auto label = [&](const char* key, const char* id) {
            return context.text.Label(key, id);
        };
        if(ImGui::Button(label("clear", "clear").c_str())) {
            buffer_->Clear();
            selectedRecord_.clear();
        }
        ImGui::SameLine();
        const bool copyFiltered = ImGui::Button(label("log.copyFiltered", "copyFiltered").c_str());
        ImGui::SameLine();
        const bool copyAll = ImGui::Button(label("log.copyAll", "copyAll").c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(selectedRecord_.empty());
        const bool copySelected = ImGui::Button(label("log.copySelected", "copySelected").c_str());
        ImGui::EndDisabled();
        ImGui::Checkbox(label("log.autoscroll", "auto").c_str(), &autoScroll_);
        ImGui::SameLine();
        ImGui::Checkbox(label("log.matchCase", "matchCase").c_str(), &matchCase_);
        ImGui::SameLine();
        if(ImGui::SmallButton(label("log.clearSearch", "clearSearch").c_str())) {
            search_.clear();
        }
        const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        if(focused && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            ImGui::SetKeyboardFocusHere();
        }
        UI::SearchBar("OutputLogSearch", search_, context.text.Text("log.searchHint").c_str());
        static constexpr const char* keys[] = {"log.trace", "log.debug", "log.info", "log.success", "log.warning", "log.error", "log.critical"};
        for(size_t index = 0; index < levels_.size(); ++index) {
            if(index) {
                ImGui::SameLine();
            }
            ImGui::Checkbox(label(keys[index], keys[index]).c_str(), &levels_[index]);
        }
        // mutexの外で検索・整形する。検索対象は本文・カテゴリ・発生元を含む一つのrecord全体。
        auto snapshot = buffer_->SnapshotIfChanged(logRevision_);
        std::string filterKey = search_ + '\n' + std::string(context.text.Language()) + (matchCase_ ? "1" : "0");
        for(bool enabled : levels_) {
            filterKey += enabled ? '1' : '0';
        }
        if(snapshot || filterKey != filterKey_) {
            if(snapshot) {
                records_ = std::move(*snapshot);
            }
            filterKey_ = std::move(filterKey);
            lines_.clear();
            displayRecords_.clear();
            visibleRecords_ = 0;
            for(const auto& record : records_) {
                const auto level = static_cast<size_t>(record.level);
                if(level >= levels_.size() || !levels_[level]) {
                    continue;
                }
                const auto text = LogLine(record, context.text);
                if(!LogContains(text, search_, matchCase_)) {
                    continue;
                }
                ++visibleRecords_;
                const size_t recordIndex = displayRecords_.size();
                displayRecords_.push_back(text);
                // 検索に一致した複数行ログは全文を残す。エラーの直前・直後の説明を失わない。
                size_t start = 0;
                do {
                    const auto end = text.find('\n', start);
                    lines_.push_back({text.substr(start, end == text.npos ? text.npos : end - start), record.level, recordIndex});
                    if(end == text.npos) {
                        break;
                    }
                    start = end + 1;
                } while(start <= text.size());
            }
        }
        ImGui::Text("%s: %zu / %zu", context.text.Text("log.matches").c_str(), visibleRecords_, records_.size());
        const float detailHeight = selectedRecord_.empty() ? 0.f : std::min(ImGui::GetContentRegionAvail().y * .4f, ImGui::GetTextLineHeightWithSpacing() * 7);
        ImGui::BeginChild("records", ImVec2(0, detailHeight > 0 ? -detailHeight : 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        const bool atBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1;
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(lines_.size()));
        while(clipper.Step()) {
            for(int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const auto& line = lines_[row];
                const auto& record = displayRecords_[line.record];
                ImGui::PushID(row);
                ImGui::PushStyleColor(ImGuiCol_Text, LogColor(line.level));
                const float width = std::max(ImGui::GetContentRegionAvail().x, ImGui::CalcTextSize(line.text.c_str()).x);
                const auto origin = ImGui::GetCursorScreenPos();
                if(ImGui::Selectable("##logRow", selectedRecord_ == record, ImGuiSelectableFlags_None, ImVec2(width, ImGui::GetTextLineHeight()))) {
                    selectedRecord_ = record;
                }
                // 本文をlabelにしないことで、ログ内の##や同一文字列をImGui IDとして解釈させない。
                ImGui::GetWindowDrawList()->AddText(origin, ImGui::GetColorU32(ImGuiCol_Text), line.text.c_str());
                if(ImGui::BeginPopupContextItem("logCopyMenu")) {
                    selectedRecord_ = record;
                    if(ImGui::MenuItem(context.text.Text("log.copyLine").c_str())) {
                        ImGui::SetClipboardText(line.text.c_str());
                    }
                    if(ImGui::MenuItem(context.text.Text("log.copySelected").c_str())) {
                        ImGui::SetClipboardText(record.c_str());
                    }
                    ImGui::EndPopup();
                }
                ImGui::PopStyleColor();
                ImGui::PopID();
            }
        }
        if(lines_.empty()) {
            ImGui::TextDisabled("%s", context.text.Text("log.noMatches").c_str());
        }
        if(autoScroll_ && atBottom) {
            ImGui::SetScrollHereY(1);
        }
        ImGui::EndChild();
        if(!selectedRecord_.empty() && detailHeight > 0) {
            // ReadOnly InputTextで本文の部分選択と通常のCtrl+Cも使えるようにする。
            std::vector<char> text(selectedRecord_.begin(), selectedRecord_.end());
            text.push_back(0);
            ImGui::InputTextMultiline("##selectedLogText", text.data(), text.size(), ImVec2(-1, detailHeight - ImGui::GetStyle().ItemSpacing.y),
                ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_NoUndoRedo);
        }
        const bool shortcut = focused && !ImGui::GetIO().WantTextInput && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false);
        if(copySelected || (shortcut && !selectedRecord_.empty())) {
            ImGui::SetClipboardText(selectedRecord_.c_str());
        } else if(copyFiltered || copyAll || shortcut) {
            std::string text;
            if(copyAll) {
                for(const auto& record : records_) {
                    text += LogLine(record, context.text) + '\n';
                }
            } else {
                for(const auto& line : lines_) {
                    text += line.text + '\n';
                }
            }
            ImGui::SetClipboardText(text.c_str());
        }
    }
	void TerminalPanel::UpdateSuggestions(std::string_view input) {
		if(input != suggestionPrefix_) {
			suggestionPrefix_	= input;
			suggestionIndex_	= 0;
			scrollToSuggestion_ = true;
		}
		suggestions_ = input.starts_with('/') && input.find_first_of("\r\n") == input.npos
						   ? console_.Complete(input)
						   : std::vector<std::string>{};
	}
	void TerminalPanel::DrawEngineConsole(const EditorContext& context) {
		ImGui::BeginChild("results", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 2), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
		for(const auto& line : output_) ImGui::TextUnformatted(line.c_str());
		if(scrollToBottom_) {
			ImGui::SetScrollHereY(1);
			scrollToBottom_ = false;
		}
		ImGui::EndChild();
		UpdateSuggestions(input_.data());
		const auto callback = [](ImGuiInputTextCallbackData* data) -> int {
			auto&		self = *static_cast<TerminalPanel*>(data->UserData);
			std::string replacement;
			if(!self.pendingCompletion_.empty()) {
				replacement = std::move(self.pendingCompletion_);
				self.pendingCompletion_.clear();
			} else if(data->EventFlag == ImGuiInputTextFlags_CallbackEdit) {
				self.UpdateSuggestions(std::string_view(data->Buf, data->BufTextLen));
				return 0;
			} else if(data->EventFlag == ImGuiInputTextFlags_CallbackHistory) {
				self.UpdateSuggestions(std::string_view(data->Buf, data->BufTextLen));
				if(!self.suggestions_.empty()) {
					const int count			 = static_cast<int>(self.suggestions_.size());
					self.suggestionIndex_	 = (self.suggestionIndex_ + (data->EventKey == ImGuiKey_UpArrow ? count - 1 : 1)) % count;
					self.scrollToSuggestion_ = true;
					return 0;
				}
				const auto& history = self.console_.History();
				if(history.empty()) return 0;
				if(data->EventKey == ImGuiKey_UpArrow) {
					if(self.historyIndex_ < 0)
						self.historyIndex_ = static_cast<int>(history.size()) - 1;
					else if(self.historyIndex_ > 0)
						--self.historyIndex_;
				} else if(self.historyIndex_ >= 0 && ++self.historyIndex_ >= static_cast<int>(history.size()))
					self.historyIndex_ = -1;
				if(self.historyIndex_ >= 0) replacement = history[self.historyIndex_];
			} else if(data->EventFlag == ImGuiInputTextFlags_CallbackCompletion) {
				self.UpdateSuggestions(std::string_view(data->Buf, data->BufTextLen));
				if(!self.suggestions_.empty())
					replacement = '/' + self.suggestions_[self.suggestionIndex_] + ' ';
				else {
					auto options = self.console_.Complete(std::string_view(data->Buf, data->CursorPos));
					if(options.size() != 1) return 0;
					replacement = (data->Buf[0] == '/' ? "/" : "") + options.front() + ' ';
				}
			} else
				return 0;
			data->DeleteChars(0, data->BufTextLen);
			data->InsertChars(0, replacement.c_str());
			self.UpdateSuggestions(std::string_view(data->Buf, data->BufTextLen));
			return 0;
		};
		if(focusInput_) {
			ImGui::SetKeyboardFocusHere();
			focusInput_ = false;
		}
		bool	   execute	   = ImGui::InputText(context.text.Label("console.input", "input").c_str(), input_.data(), input_.size(),
												  ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackCompletion |
													  ImGuiInputTextFlags_CallbackEdit | ImGuiInputTextFlags_CallbackAlways,
												  callback, this);
		const auto inputOrigin = ImGui::GetItemRectMin();
		const auto inputWidth  = ImGui::GetItemRectSize().x;
		const bool inputActive = ImGui::IsItemActive();
		UpdateSuggestions(input_.data());
		if(inputActive) suggestionsOpen_ = true;
		if(suggestions_.empty()) suggestionsOpen_ = false;
        const std::string_view typed{input_.data()};
        const auto unprefixed = typed.starts_with('/') ? typed.substr(1) : typed;
        const bool executeTyped = typed.ends_with(' ') || typed.ends_with('\t') ||
            console_.HasCommand(unprefixed) || std::ranges::find(suggestions_, unprefixed) != suggestions_.end();
		if(execute && !suggestions_.empty() && !executeTyped) {
			pendingCompletion_ = '/' + suggestions_[suggestionIndex_] + ' ';
			focusInput_		   = true;
			execute			   = false;
		}
		ImGui::SameLine();
		execute |= ImGui::Button(context.text.Label("console.execute", "execute").c_str());
		if(!suggestions_.empty() && suggestionsOpen_) {
			ImGui::SetNextWindowPos(inputOrigin, ImGuiCond_Always, {0, 1});
			const auto maxHeight = ImGui::GetTextLineHeightWithSpacing() * 8 + ImGui::GetStyle().WindowPadding.y * 2;
			ImGui::SetNextWindowSizeConstraints({inputWidth, 0}, {inputWidth, maxHeight});
			if(ImGui::Begin("###TerminalSuggestions", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
				// Keep the list above the terminal without moving keyboard focus out of InputText.
				ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
				for(size_t i = 0; i < suggestions_.size(); ++i) {
					const bool selected = static_cast<int>(i) == suggestionIndex_;
					const auto label	= '/' + suggestions_[i];
					if(ImGui::Selectable(label.c_str(), selected)) {
						pendingCompletion_ = label + ' ';
						focusInput_		   = true;
					}
					if(selected && scrollToSuggestion_) ImGui::SetScrollHereY();
				}
				scrollToSuggestion_ = false;
				if(ImGui::IsMouseClicked(0) && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && !inputActive)
					suggestionsOpen_ = false;
			}
			ImGui::End();
		}
		if(execute) focusInput_ = true;
		if(execute && input_[0]) {
			output_.emplace_back(std::string("> ") + input_.data());
			auto result = console_.Execute(input_.data());
			if(!result.text.empty()) output_.push_back(result.translate ? context.text.Text(result.text) : result.text);
			while(output_.size() > 256) output_.pop_front();
			input_.fill(0);
			historyIndex_	= -1;
			scrollToBottom_ = true;
		}
		ImGui::TextUnformatted(context.text.Text("console.help").c_str());
	}
    PreferencesPanel::PreferencesPanel(EditorSettingsStore& settings, std::function<void()> changed,
        std::function<void(const LocalizationService&)> rendering)
        : settings_(settings), changed_(std::move(changed)), rendering_(std::move(rendering)) {
    }
    std::array<float, 2> PreferencesPanel::InitialSize() const noexcept {
        // 翻訳された項目名と値を並べて表示できる幅を初回表示で確保する。
        return {740, 410};
    }
	void PreferencesPanel::Draw(const EditorContext& context) {
		bool changed = false;
		if(!ImGui::BeginTable("PreferencesLayout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) return;
		ImGui::TableSetupColumn("Categories", ImGuiTableColumnFlags_WidthFixed, 144);
		ImGui::TableSetupColumn("Settings", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		const char* categories[] = {"settings.general", "settings.levelEditor", "settings.rendering"};
		for(int i = 0; i < 3; ++i)
			if(ImGui::Selectable(context.text.Label(categories[i], categories[i]).c_str(), category_ == i)) category_ = i;
		ImGui::TableSetColumnIndex(1);
		ImGui::BeginChild("PreferencesContent");
		ImGui::SeparatorText(context.text.Text(categories[category_]).c_str());
		if(category_ == 0) {
			int		   language	 = settings_.user.language == "ja" ? 1 : 0;
			const auto languages = context.text.Text("language.english") + '\0' + context.text.Text("language.japanese") + '\0';
			if(ImGui::Combo(context.text.Label("settings.language", "language").c_str(), &language, languages.c_str())) {
				settings_.user.language = language == 1 ? "ja" : "en";
				changed					= true;
			}
			int		   theme  = settings_.user.theme == "Light" ? 1 : 0;
			const auto themes = context.text.Text("theme.dark") + '\0' + context.text.Text("theme.light") + '\0';
			if(ImGui::Combo(context.text.Label("settings.theme", "theme").c_str(), &theme, themes.c_str())) {
				settings_.user.theme = theme ? "Light" : "Dark";
				changed				 = true;
			}
			changed |= ImGui::SliderFloat(context.text.Label("settings.font", "font").c_str(), &settings_.user.fontSize, 10, 40);
			changed |= ImGui::SliderFloat(context.text.Label("settings.scale", "scale").c_str(), &settings_.user.uiScale, 0.5f, 3);
			changed |= ImGui::Checkbox(context.text.Label("settings.layout", "layout").c_str(), &settings_.user.autoSaveLayout);
		} else if(category_ == 1) {
			changed |= ImGui::Checkbox(context.text.Label("settings.gizmo", "gizmo").c_str(), &settings_.editor.gizmo);
            changed |= ImGui::Checkbox(context.text.Label("settings.grid", "grid").c_str(), &settings_.editor.grid);
			changed |= ImGui::Checkbox(context.text.Label("settings.viewportStartup", "viewportStartup").c_str(), &settings_.editor.viewport);
		} else {
			ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.43f);
			int buffering = settings_.editor.tripleBuffering ? 1 : 0;
			const auto bufferingChoices = context.text.Text("settings.doubleBuffering") + '\0' +
				context.text.Text("settings.tripleBuffering") + '\0';
			const auto displaySaveError = context.text.Label("settings.displaySaveFailed", "DisplaySettingsSaveError");
			if (ImGui::Combo(context.text.Label("settings.backBufferCount", "backBufferCount").c_str(),
				&buffering, bufferingChoices.c_str()) && !settings_.SetTripleBuffering(buffering == 1)) {
				ImGui::OpenPopup(displaySaveError.c_str());
			}
			ImGui::TextWrapped("%s", context.text.Text("settings.backBufferCountHelp").c_str());
			bool displayVSync = settings_.editor.displayVSync;
			if (ImGui::Checkbox(context.text.Label("settings.displayVSync", "displayVSync").c_str(), &displayVSync) &&
				!settings_.SetDisplayVSync(displayVSync)) {
				ImGui::OpenPopup(displaySaveError.c_str());
			}
			ImGui::TextWrapped("%s", context.text.Text("settings.displayVSyncHelp").c_str());
			if (ImGui::BeginPopupModal(displaySaveError.c_str(),
				nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
				if (ImGui::Button(context.text.Label("close", "closeDisplaySettingsSaveError").c_str())) {
					ImGui::CloseCurrentPopup();
				}
				ImGui::EndPopup();
			}
            const char* modes[] = {"Off", "DDGI", "RTGI", "Baked"};
			int			mode	= 0;
			for(int i = 0; i < 4; ++i)
				if(settings_.editor.giMode == modes[i]) mode = i;
			const auto labels = context.text.Text("settings.giOff") + '\0' + "DDGI" + '\0' + "RTGI" + '\0' + context.text.Text("settings.giBaked") + '\0';
			if(ImGui::Combo(context.text.Label("settings.giMode", "giMode").c_str(), &mode, labels.c_str())) {
				settings_.editor.giMode = modes[mode];
				changed					= true;
			}
			ImGui::TextWrapped("%s", context.text.Text("settings.giHelp").c_str());
            ImGui::SeparatorText(context.text.Text("settings.experimentalCpuOptimizations").c_str());
            ImGui::TextWrapped("%s", context.text.Text("settings.cpuOptimizationBaseline").c_str());
            ImGui::TextWrapped("%s", context.text.Text("settings.cpuOptimizationHelp").c_str());
            auto& editor = settings_.editor;
            changed |= ImGui::Checkbox(context.text.Label("settings.retainedPreparationCpuOptimization", "retainedPreparationCpuOptimization").c_str(),
                &editor.experimentalRetainedRenderPreparation);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", context.text.Text("settings.retainedPreparationCpuOptimizationHelp").c_str());
            changed |= ImGui::Checkbox(context.text.Label("settings.shadowCbvCpuOptimization", "shadowCbvCpuOptimization").c_str(),
                &editor.experimentalShadowDrawConstantVaReuse);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", context.text.Text("settings.shadowCbvCpuOptimizationHelp").c_str());
            changed |= ImGui::Checkbox(context.text.Label("settings.meshBindingCpuOptimization", "meshBindingCpuOptimization").c_str(),
                &editor.experimentalMeshletBindingReuse);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
                ImGui::SetTooltip("%s", context.text.Text("settings.meshBindingCpuOptimizationHelp").c_str());
            if (ImGui::Button(context.text.Label("settings.resetExperimentalCpuOptimizations", "resetExperimentalCpuOptimizations").c_str()))
                changed |= editor.ResetExperimentalCpuOptimizations();

            rendering_(context.text);
            ImGui::PopItemWidth();
		}
		ImGui::EndChild();
		ImGui::EndTable();
		if(changed) changed_();
	}
    bool ViewportPanel::DrawContextMenu(const EditorContext& context) {
        if (const auto point = tools_.TakeContextClick()) {
            const auto target = tools_.HitTest((*point)[0], (*point)[1]);
            if (target.IsValid()) {
                context.properties.Commit();
                if (!context.selection.Contains(target)) {
                    context.selection.Select(target);
                }
                if (context.browser) {
                    context.browser->ClearSelection();
                }
            }
            ImGui::OpenPopup("ViewportActions");
        }
        std::string pendingCommand, pendingTool;
        bool openBrowser = false;
        std::optional<std::pair<std::string, PropertyValue>> reset;
        if (ImGui::BeginPopup("ViewportActions")) {
            const auto command = [&](const char* icon, const char* label, const char* id) {
                if (UI::IconMenuItem(icon, context.text.Label(label, id).c_str(), false,
                                     context.commands.CanExecute(id), context.commands.Shortcut(id))) {
                    pendingCommand = id;
                }
            };
            const bool selected = !context.selection.All().empty();
            const bool editable = context.commands.CanExecute("edit.delete");
            command("viewport.cameraTools", "viewport.focus", "viewport.focus");
            command("details.Object", "outliner.details", "focus.details");
            ImGui::Separator();
            if (ImGui::BeginMenu(context.text.Text("viewport.toolsMenu").c_str(), !context.session.IsPlaying())) {
                // Tool Shelfと同じRegistryから生成し、Plugin追加のToolもここへ反映する。
                const auto& commands = tools_.ToolRegistry().Commands();
                for (const auto& tool : tools_.ToolRegistry().Tools()) {
                    if (UI::IconMenuItem(tool.iconKey, context.text.Label(tool.labelKey, tool.id).c_str(),
                                         commands.IsChecked(tool.id), commands.CanExecute(tool.id), commands.Shortcut(tool.id))) {
                        pendingTool = tool.id;
                    }
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(context.text.Text("edit.create").c_str(), !context.session.IsPlaying())) {
                for (const auto* id : {"scene.entity", "scene.model", "scene.camera", "scene.light", "scene.sky"}) {
                    command(id, std::string_view(id) == "scene.entity" ? "edit.create" : id, id);
                }
                ImGui::EndMenu();
            }
            if (UI::IconMenuItem("add", context.text.Text("edit.addComponent").c_str(), false, editable)) {
                openBrowser = true;
            }
            if (ImGui::BeginMenu(context.text.Text("viewport.resetLocal").c_str(), editable)) {
                if (UI::IconMenuItem("viewport.translate", context.text.Text("viewport.resetPosition").c_str())) {
                    reset = std::pair<std::string, PropertyValue>{"translation", std::array<float, 3>{0, 0, 0}};
                }
                if (UI::IconMenuItem("viewport.rotate", context.text.Text("viewport.resetRotation").c_str())) {
                    reset = std::pair<std::string, PropertyValue>{"rotation", std::array<float, 4>{0, 0, 0, 1}};
                }
                if (UI::IconMenuItem("viewport.scale", context.text.Text("viewport.resetScale").c_str())) {
                    reset = std::pair<std::string, PropertyValue>{"scale", std::array<float, 3>{1, 1, 1}};
                }
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (UI::IconMenuItem("view_list", context.text.Text("viewport.selectAll").c_str(), false, !context.session.IsPlaying())) {
                context.properties.Commit();
                std::vector<PersistentId> ids;
                if (auto* level = context.session.GetLevel(); level && level->GetScene()) {
                    level->GetScene()->ForEach<PersistentIdComponent>([&](Entity, const auto& id) {
                        ids.push_back(id.value);
                    });
                }
                context.selection.Replace(ids);
            }
            if (UI::IconMenuItem("viewport.select", context.text.Text("outliner.clearSelection").c_str(), false, selected)) {
                context.properties.Commit();
                context.selection.Clear();
            }
            if (UI::IconMenuItem("copy", context.text.Text("outliner.copyName").c_str(), false, selected)) {
                std::string names;
                if (auto* level = context.session.GetLevel()) {
                    for (const auto id : context.selection.All()) {
                        if (const auto* name = level->FindEntity(id).GetComponent<NameComponent>()) {
                            if (!names.empty()) {
                                names += '\n';
                            }
                            names += name->name;
                        }
                    }
                }
                ImGui::SetClipboardText(names.c_str());
            }
            ImGui::Separator();
            command("edit.undo", "edit.undo", "edit.undo");
            command("edit.redo", "edit.redo", "edit.redo");
            command("delete", "edit.delete", "edit.delete");
            ImGui::EndPopup();
        }
        // Sceneを交換する操作はPopupのscopeを閉じた後に実行する。
        if (openBrowser) {
            componentBrowser_.Open(context);
        }
        if (componentBrowser_.Draw(context)) {
            return true;
        }
        if (!pendingCommand.empty()) {
            context.commands.Execute(pendingCommand);
            return true;
        }
        if (!pendingTool.empty()) {
            tools_.ToolRegistry().Commands().Execute(pendingTool);
        }
        if (reset) {
            std::vector<PropertyHandle> handles;
            for (const auto id : context.selection.All()) {
                handles.push_back({id, "Transform", reset->first});
            }
            context.properties.Commit();
            if (context.properties.Preview(handles, reset->second)) {
                context.properties.Commit();
            } else {
                context.properties.Cancel();
                NEXUS_LOG_WARNING("Viewport", context.text.Text("edit.rejected"));
            }
        }
        return false;
    }
    void ViewportPanel::DrawPlacement(const EditorContext& context, ImVec2 origin, ImVec2 size) {
        if (!ImGui::GetDragDropPayload()) {
            placementCancelled_ = false;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape) && ImGui::GetDragDropPayload()) {
            placementCancelled_ = true;
        }
        if (placementCancelled_ || !session_.IsLocalPreview() || context.session.IsPlaying() ||
            context.session.HasAnimationPreview() || !ImGui::BeginDragDropTarget()) {
            return;
        }

        constexpr auto previewFlags = ImGuiDragDropFlags_AcceptBeforeDelivery;
        const auto* actor = ImGui::AcceptDragDropPayload(kPlaceActorPayload, previewFlags);
        const auto* payload = actor ? nullptr : ImGui::AcceptDragDropPayload("NEXUS_CONTENT_ITEMS", previewFlags);
        const bool multi = payload != nullptr;
        if (!actor && !payload) {
            payload = ImGui::AcceptDragDropPayload("NEXUS_ASSET_PATH", previewFlags);
        }
        if (actor || payload) {
            const auto mouse = ImGui::GetIO().MousePos;
            // 材質は配置用の床面フォールバックを使わず、実際にヒットした範囲だけを対象にする。
            if (payload && context.content) {
                const auto dropped = multi ? ContentDragPayload::Decode(payload->Data, static_cast<size_t>(payload->DataSize))
                                           : ContentDragPayload::Legacy(payload->Data, static_cast<size_t>(payload->DataSize));
                if (dropped && dropped->size() == 1 &&
                    (dropped->front().extension() == ".nxmat" || dropped->front().extension() == ".nxmatinstance")) {
                    const float x = (mouse.x - origin.x) / size.x;
                    const float y = (mouse.y - origin.y) / size.y;
                    if (payload->IsDelivery()) {
                        const auto& file = dropped->front();
                        auto reference = context.content->StableReference(file);
                        if (!reference && context.browser) {
                            const auto root = context.browser->RootFor(file);
                            if (root && context.browser->roots[*root].engine) {
                                reference = context.browser->roots[*root].catalog->StableReference(file);
                                if (reference) {
                                    reference->insert(0, "engine://");
                                }
                            }
                        }
                        std::filesystem::path engineContent;
                        if (context.browser) {
                            for (const auto& root : context.browser->roots) {
                                if (root.engine) { engineContent = root.catalog->Root(); break; }
                            }
                        }
                        if (!reference) {
                            NEXUS_LOG_WARNING("ContentBrowser", "The dropped material is not a project or Engine Content asset.");
                        } else if (const auto material = LoadMaterialAsset(context.content->Root(), engineContent, *reference);
                                   !material) {
                            NEXUS_LOG_WARNING("ContentBrowser", material.error().GetMessageText());
                        } else if (!tools_.AssignDroppedMaterial(x, y, *reference)) {
                            NEXUS_LOG_WARNING("ContentBrowser", "Drop one material onto a visible mesh in edit mode.");
                        } else if (context.browser) {
                            context.browser->ClearSelection();
                        }
                    } else if (tools_.SubmeshMode()) {
                        if (const auto hit = tools_.QuerySurface(x, y))
                            ImGui::SetTooltip("Mesh %u / Submesh %u", hit->part.first, hit->part.second);
                    } else {
                        ImGui::SetTooltip("%s", context.text.Text("viewport.materialDropObject").c_str());
                    }
                    ImGui::EndDragDropTarget();
                    return;
                }
            }
            const auto id = actor ? std::string_view(static_cast<const char*>(actor->Data), actor->DataSize) : std::string_view{};
            const auto entries = context.sceneEdits.Placeables();
            const auto entry = std::ranges::find(entries, id, &SceneEditService::Placeable::id);
            Vector3 halfExtent{};
            if (entry != entries.end() && entry->shape != PrimitiveShape::Asset) {
                halfExtent = entry->dimensions * .5f;
                if (entry->shape == PrimitiveShape::Plane) {
                    halfExtent.y = 0.f;
                }
            }
            const bool surface = payload || (entry != entries.end() &&
                entry->category != "environment" && entry->category != "lights");
            const auto pose = tools_.ResolvePlacement((mouse.x-origin.x)/size.x, (mouse.y-origin.y)/size.y,
                halfExtent, surface);
            if (pose) {
                tools_.DrawPlacementMarker(*pose, halfExtent, origin.x, origin.y, size.x, size.y);
                if (actor && actor->IsDelivery()) {
                    context.sceneEdits.PlaceActor(id, pose->position, pose->rotation);
                } else if (payload && payload->IsDelivery() && context.content) {
                    const auto files = multi ? ContentDragPayload::Decode(
                                                   payload->Data, static_cast<size_t>(payload->DataSize))
                                             : ContentDragPayload::Legacy(
                                                   payload->Data, static_cast<size_t>(payload->DataSize));
                    std::vector<std::pair<std::string, std::string>> models;
                    std::vector<std::string> prefabs;
                    bool valid = files.has_value();
                    if (files) {
                        for (const auto &file : *files) {
                            const auto checked = ResolveFileWithinRoot(
                                context.content->Root(),
                                AssetCatalog::Utf8(file.lexically_relative(context.content->Root())));
                            std::error_code error;
                            if (!checked || !std::filesystem::is_regular_file(*checked, error) ||
                                (file.extension() != ".nxprefab" && context.content->Types().Classify(file, false).preview !=
                                    ContentPreview::Model)) {
                                valid = false;
                                break;
                            }
                            const auto reference = context.content->StableReference(*checked);
                            if (!reference) {
                                valid = false;
                                break;
                            }
                            if(file.extension() == ".nxprefab") {
                                prefabs.push_back(*reference);
                            } else {
                                models.emplace_back(AssetCatalog::Utf8(file.stem()), *reference);
                            }
                        }
                    }
                    if (valid && (prefabs.empty() ? context.sceneEdits.CreateModels(models, pose->position) :
                        models.empty() && context.sceneEdits.PlacePrefabs(prefabs, {}, true, pose->position))) {
                        if (context.browser) {
                            context.browser->ClearSelection();
                        }
                    } else {
                        NEXUS_LOG_WARNING("ContentBrowser",
                                          "Drop project models or prefabs into the viewport. Import "
                                          "Engine/Plugin content into the project first.");
                    }
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

	void ViewportPanel::Draw(const EditorContext& context) {
		static constexpr const char* states[] = {"runtime.disconnected", "runtime.starting", "runtime.connected", "runtime.running", "runtime.paused", "runtime.stopping", "runtime.error"};
		auto						 state	  = static_cast<size_t>(session_.State());
        if(context.session.IsEditingPrefab()) {
            const auto path = context.session.GetLevelDocument()->GetFilePath();
            ImGui::Text("%s — %s", context.text.Text("prefab.mode").c_str(), AssetCatalog::Utf8(path->stem()).c_str());
            ImGui::SameLine();
            if(ImGui::Button(context.text.Text("prefab.close").c_str())) {
                context.commands.Execute("prefab.close");
                return;
            }
        }
		// ローカルViewportの操作は画像上のオプションから行う。
		if(!session_.IsLocalPreview()) {
			ImGui::TextUnformatted(context.text.Text(states[state < 7 ? state : 6]).c_str());
		}
		const auto size = ImGui::GetContentRegionAvail();
		if(size.x < 1 || size.y < 1) {
			session_.Resize(0, 0);
			return;
		}
		session_.Resize(static_cast<uint32_t>(std::min(size.x, 16384.0f)), static_cast<uint32_t>(std::min(size.y, 16384.0f)));
		if(auto image = session_.Image(); image && image->IsValid()) {
			const auto origin = ImGui::GetCursorScreenPos();
			ImGui::Image(static_cast<ImTextureID>(image->nativeId), size);
            DrawPlacement(context, origin, size);
            const auto mainOrigin=ImGui::GetMainViewport()->Pos;
            session_.SetGameInputRegion(origin.x-mainOrigin.x,origin.y-mainOrigin.y,size.x,size.y);
			session_.SetGameInputFocus(session_.IsLocalPreview() && ImGui::IsWindowFocused() &&
                !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
			if(session_.IsLocalPreview()) {
				const auto imageItem = ImGui::GetCurrentContext()->LastItemData;
				const auto	 imageEnd = ImGui::GetCursorScreenPos();
				const float	 padding  = ImGui::GetStyle().WindowPadding.x;
				const float	 line	  = ImGui::GetTextLineHeightWithSpacing();
				const float	 header	  = ImGui::GetFrameHeightWithSpacing();
                const auto chromeStyle = UI::CurrentEditorTheme().viewportTools;
                const float chromeScale = ImGui::GetFontSize()/18, margin = chromeStyle.margin*chromeScale;
                ImGui::BeginDisabled(context.session.IsPlaying());
                const auto shelf = toolShelf_.Draw({origin.x+margin,origin.y+margin},
                    {std::max(1.f,size.x-margin*2),std::max(1.f,size.y-margin*2)},context.text,tools_.ToolRegistry());
                // 表示設定はPlay中も操作可能。編集Tool shelfだけを無効にする。
                ImGui::EndDisabled();
                const float headerWidth = std::max(1.f,std::min(size.x-shelf.size.x-margin*3,
                    ViewportHeader::Width()));
                const auto viewportHeader = ViewportHeader::Draw({origin.x+size.x-margin-headerWidth,origin.y+margin},
                    {headerWidth,std::max(1.f,size.y*.35f)},context.text,[&] { tools_.DrawHeader(context.text); });
				const float	 requestedWidths[]{220, 320, 480};
				float		 previewWidth = std::min(requestedWidths[tools_.PreviewSize()] * ImGui::GetFontSize() / 16,
													 std::min(size.x * .48f, (size.y - header - padding * 4) * 16 / 9));
				const bool	 requestPreview = !context.session.HasAnimationPreview() &&
                    context.session.GetCameraPreview().IsValid() && previewWidth >= 120;
				const ImVec2 previewSize{previewWidth, previewWidth * 9 / 16 + header + padding * 2};
				const ImVec2 previewOrigin{origin.x + size.x - previewSize.x - padding, origin.y + size.y - previewSize.y - padding};
				session_.SetCameraPreviewVisible(requestPreview);
                const bool showPreview = requestPreview && !session_.IsStudioPreviewRendering();

				// 操作通知は短時間、問題の診断は解消されるまで表示する。
				std::vector<ViewportDiagnostics::Item> messages;
				if(tools_.ShowDiagnostics()) {
					for(const auto& [key, item] : context.session.Diagnostics().Items()) {
						static_cast<void>(key);
						messages.push_back(item);
					}
					if (logs_) {
						if (auto snapshot = logs_->SnapshotWarningsIfChanged(logRevision_)) {
							records_ = std::move(*snapshot);
						}
					}
					const auto cutoff = std::chrono::system_clock::now() - std::chrono::seconds(8);
					for(auto it = records_.rbegin(); it != records_.rend(); ++it) {
						if(it->timestamp < cutoff) continue;
						const std::string message = "[" + it->category + "] " + it->message;
						if(std::ranges::none_of(messages, [&](const auto& item) { return item.text == message; }))
							messages.push_back({message, it->level >= LogLevel::Error});
					}
					std::stable_sort(messages.begin(), messages.end(), [](const auto& a, const auto& b) { return a.error > b.error; });
				}
				const size_t shown			 = std::min<size_t>(4, messages.size());
				const float	 diagnosticWidth = std::min(size.x - shelf.size.x - margin - padding * 2, ImGui::GetFontSize() * 38);
				const ImVec2 diagnosticOrigin{shelf.position.x + shelf.size.x + padding, viewportHeader.position.y + viewportHeader.size.y + padding};
				const ImVec2 diagnosticSize{diagnosticWidth, line * static_cast<float>(shown) + header + padding * 2};
				const bool	 showMessages = shown && diagnosticWidth >= 120 && diagnosticSize.y < size.y * .5f &&
                    diagnosticOrigin.y + diagnosticSize.y <= origin.y + size.y - padding;
				const auto	 mouse		  = ImGui::GetMousePos();
				const auto	 inside		  = [&](ImVec2 p, ImVec2 extent) {
					return mouse.x >= p.x && mouse.y >= p.y && mouse.x < p.x + extent.x && mouse.y < p.y + extent.y;
				};
				// 子パネルを描く前に画像のhoverを使い、オーバーレイから背後への入力を遮断する。
                const bool inputBlocked = shelf.Contains(mouse) || viewportHeader.Contains(mouse) ||
                    (showPreview && inside(previewOrigin, previewSize)) || (showMessages && inside(diagnosticOrigin, diagnosticSize));
                session_.SetGameInputFocus(ImGui::IsWindowFocused() && !inputBlocked &&
                    !ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
                // 小さな子Windowだけが入力を受ける。画像のItemを戻して、残りの領域は従来のPickingへ渡す。
                ImGui::GetCurrentContext()->LastItemData = imageItem;
				tools_.DrawOverlay(origin.x, origin.y, size.x, size.y,
                                   inputBlocked || ImGui::GetDragDropPayload() != nullptr);
                // Use the diagnostics' text origin. Live diagnostics stay first and keep their log action.
                const auto windowPadding = ImGui::GetStyle().WindowPadding;
                const float notesY = diagnosticOrigin.y + windowPadding.y + (showMessages ? diagnosticSize.y : 0.f);
                const float notesBottom = origin.y + size.y * .65f;
                tools_.DrawDebugText(diagnosticOrigin.x + windowPadding.x, notesY,
                    diagnosticWidth - windowPadding.x * 2.f, notesBottom - notesY, context.text);
                if (DrawContextMenu(context)) {
                    ImGui::SetCursorScreenPos(imageEnd);
                    return;
                }
				ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(.035f, .045f, .06f, .94f));
				ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6);
				const auto flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;
				if(showMessages) {
					ImGui::SetCursorScreenPos(diagnosticOrigin);
					ImGui::BeginChild("ViewportDiagnostics", diagnosticSize, ImGuiChildFlags_AlwaysUseWindowPadding, flags | ImGuiWindowFlags_NoBackground);
					for(size_t i = 0; i < shown; ++i) {
						auto message = messages[i].text;
						std::replace(message.begin(), message.end(), '\n', ' ');
						std::replace(message.begin(), message.end(), '\r', ' ');
						const auto label = context.text.Text(messages[i].error ? "log.error" : "log.warning") + " " + message;
						const auto position = ImGui::GetCursorScreenPos();
                        const auto color = ImGui::ColorConvertFloat4ToU32(messages[i].error
                            ? ImVec4(1, .32f, .3f, 1) : ImVec4(1, .78f, .25f, 1));
                        UI::DrawViewportOverlayText(*ImGui::GetWindowDrawList(), position, color, label.c_str());
                        ImGui::Dummy(ImGui::CalcTextSize(label.c_str()));
						if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", messages[i].text.c_str());
					}
					ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
					if(ImGui::SmallButton(context.text.Text("viewport.openLog").c_str())) context.commands.Execute("viewport.openLog");
					ImGui::PopStyleColor();
					if(messages.size() > shown) {
						ImGui::SameLine();
						ImGui::TextDisabled("+%zu", messages.size() - shown);
					}
					ImGui::EndChild();
				}
				if(showPreview) {
					ImGui::SetCursorScreenPos(previewOrigin);
					ImGui::BeginChild("CameraPreview", previewSize, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, flags);
					auto*		level	   = context.session.GetPreviewLevel();
					const auto	entity	   = level ? level->FindEntity(context.session.GetCameraPreview()) : Entity{};
					const auto* name	   = entity.GetComponent<NameComponent>();
					const auto* camera	   = entity.GetComponent<CameraComponent>();
					const float closeWidth = std::max(ImGui::GetFrameHeight(), ImGui::CalcTextSize("X").x + ImGui::GetStyle().FramePadding.x * 2);
					ImGui::SetNextItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x - closeWidth - ImGui::GetStyle().ItemSpacing.x));
					if(ImGui::BeginCombo("##PreviewCamera", name ? name->name.c_str() : "Camera")) {
						if(auto* editLevel = context.session.GetLevel(); editLevel && editLevel->GetScene())
							editLevel->GetScene()->ForEach<CameraComponent, PersistentIdComponent>([&](Entity candidate, CameraComponent&, PersistentIdComponent& id) {
								const auto* candidateName = candidate.GetComponent<NameComponent>();
								const auto	label		  = (candidateName ? candidateName->name : "Camera") + "###" + std::to_string(id.value.high) + ":" + std::to_string(id.value.low);
								if(ImGui::Selectable(label.c_str(), id.value == context.session.GetCameraPreview())) context.session.SetCameraPreview(id.value);
							});
						ImGui::EndCombo();
					}
					ImGui::SameLine();
					if(ImGui::Button("X##StopPreview", {closeWidth, 0})) context.session.ClearCameraPreview();
					if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s", context.text.Text("viewport.previewStop").c_str());
					const auto	 available = ImGui::GetContentRegionAvail();
					const float	 w		   = std::min(available.x, available.y * 16 / 9);
					const ImVec2 position  = ImGui::GetCursorScreenPos();
					if(auto preview = session_.CameraPreviewImage(); preview && preview->IsValid() && w > 0) {
						ImGui::SetCursorScreenPos({position.x + (available.x - w) * .5f, position.y + (available.y - w * 9 / 16) * .5f});
						ImGui::Image(static_cast<ImTextureID>(preview->nativeId), {w, w * 9 / 16});
						if(camera && !camera->enabled) ImGui::GetWindowDrawList()->AddText({position.x + 4, position.y + 4}, IM_COL32(255, 200, 65, 255), context.text.Text("viewport.cameraDisabled").c_str());
					} else
						ImGui::TextWrapped("%s", context.text.Text("viewport.previewPending").c_str());
					ImGui::EndChild();
				}
				ImGui::PopStyleVar();
				ImGui::PopStyleColor();
				ImGui::SetCursorScreenPos(imageEnd);
				ImGui::Dummy({0, 0});
				return;
			}
			if(ImGui::IsItemHovered()) {
				const auto mouse = ImGui::GetMousePos();
				float	   x = (mouse.x - origin.x) / size.x, y = (mouse.y - origin.y) / size.y;
				session_.Input(0, 0, x, y);
				for(uint32_t button = 0; button < 3; ++button) {
					if(ImGui::IsMouseClicked(button)) session_.Input(1, button, x, y);
					if(ImGui::IsMouseReleased(button)) session_.Input(2, button, x, y);
				}
			}
		} else
			ImGui::TextWrapped("%s", context.text.Text(session_.IsLocalPreview() ? "viewport.localUnavailable" : "viewport.unavailable").c_str());
	}
} // namespace NexusEngine
