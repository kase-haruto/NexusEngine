#pragma once
#include "IEditorPanel.h"
#include <filesystem>
#include <memory>
#include "Editor/Gui/ComponentBrowser/AddComponentWindow.h"
#include "Editor/Gui/Properties/PropertyCategoryView.h"

namespace NexusEngine {
    class ProjectContext;
    class InspectorPinState;

	/*-----------------------------------------------------------------------------------------
	 * DetailsPanel
	 * - Level上で選択されたエンティティの詳細を編集する
	 * - ReflectionからUIを構築し、Componentの具体型を参照しない
	 * - 共通ヘッダとカテゴリ別の編集ページを一つのWindowにまとめる
	 *---------------------------------------------------------------------------------------*/
	class DetailsPanel final : public IEditorPanel {
	public:
		//===================================================================*/
		//                    public methods
		//===================================================================*/
		explicit DetailsPanel(const PropertyCategoryRegistry& registry, EditorSettingsStore* settings = nullptr,
                              const ProjectContext* project = nullptr);
		~DetailsPanel();
		DetailsPanel(const DetailsPanel&)			 = delete;
		DetailsPanel& operator=(const DetailsPanel&) = delete;
		std::string_view Id() const noexcept override { return "Details"; }
		std::string_view TitleKey() const noexcept override { return "panel.details"; }
		/** \brief 共有Selectionを解決してプロパティを描画する \param context Editorサービス */
		void Draw(const EditorContext& context) override;
		std::string_view ActiveCategory() const { return categories_.ActiveCategory(); }
	private:
        std::unique_ptr<InspectorPinState> pin_; //< Details固有の編集対象。Workspace選択は変更しない
        bool pinNotice_ = false;
        AddComponentWindow componentBrowser_; //< 追加UIだけを委譲し、Detailsへ検索描画を詰め込まない
		PropertyCategoryView categories_; //< ページ別の表示状態。編集履歴は共通サービスが所有する
        std::array<char, 65> newScriptName_{};
        std::string scriptError_;
        bool showScriptCreation_ = false;
        std::string scriptSearch_; //< Script pickerの表示検索。型やManaged objectは保持しない
        std::string propertySearch_;
        const ProjectContext* project_ = nullptr; //< ApplicationがWorkspaceより長く所有するProject
        std::string prefabError_;
        std::string prefabAsset_; //< 最後に解決したAsset UUID
        std::filesystem::path prefabRoot_, prefabFile_; //< Content Rootと解決済みファイルの値
        size_t prefabRevision_ = 0; //< Content Catalog変更時にキャッシュを破棄する
	};

} // namespace NexusEngine
