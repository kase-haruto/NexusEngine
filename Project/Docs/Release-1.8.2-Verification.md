# NexusEngine 1.8.2 検証

Windows x64 Release、MSVC v145、.NET SDK 10.0.402。ソースは `985188a` と本リリースの作業ツリー差分。

| 成果物 | バイト数 | SHA-256 |
| --- | ---: | --- |
| NexusEngine 1.8.2 SDK | 202859146 | `11bcf2f67ca9f05ea72dde79762596f1810c52570c27c6da7d39cb1cb920c27a` |
| NexusEngine Launcher 1.4.1 | 177645734 | `ce53d5389c45ac7da1ac593388abc02a92c9f78ac3843afb3a33a1fa508896e7` |

SDK Build ID は `c7a63ff6-2b3c-4465-bd5b-242691b73f0d`。

## 確認結果

- SDK 発行時に Editor と Runtime ホストをビルドし、起動とシーンの描画データ生成を確認した。配布 ZIP を独立したパスへ展開した。
- 展開先から新規 C# プロジェクトと C++／C# 混在プロジェクトを作成した。ゲームの初回ビルド前に DLL のハッシュが配布 SDK と一致し、`World.ReadActions()` と `Entity.Transform` を使うスクリプトが Debug、Develop、Release でコンパイルできた。
- 混在プロジェクトに C# モジュールをもう一つ追加し、C# 用 Solution への追加と依存プロジェクトのビルドを確認した。両テンプレートで Runtime を起動し、`Build` を退避した後も C# をコンパイルできた。
- 既存プロジェクトの複製を移行し、ソース、レベル、アセットのハッシュを確認した。設計時参照は新しい SDK を解決した。既存スクリプトに含まれていた C# の構文エラーはソースに保持され、この複製全体のコンパイルはそのエラーで停止した。
- Windows PowerShell 5.1 と PowerShell 7 でワークスペースの再生成、DLL の欠落と破損の修復、ユーザー設定の保持、ポータブル PDB、構文エラーの位置情報を確認した。
- 実 Mono での Play、C# Hot Reload、インスタンス状態の復元を確認した。UI でも Play と Reload Success を確認した。
- Content Browser を表示した状態で C# コンパイルを失敗させた。Project パネルには短い失敗状態が表示され、詳細は Output Log とビルドログに残った。Content Browser に詳細通知は表示されなかった。
- 配布 SDK に対する既存の Project Workflow テストが通過した。旧版との共存・改変ファイルの拒否も候補版で確認した。

## 手動確認

- VS Code で `World.` と `Entity.` の補完候補と XML ツールチップを表示する。
- Content Browser から `.cs` を開き、VS Code、Visual Studio、Rider が対応するゲームのワークスペースまたは Solution と対象ファイルを開くことを確認する。


## 変更ファイル

- `Project/Docs/CSharpVSCode.md`
- `Project/Docs/Release-1.8.2-Verification.md`
- `Project/Docs/Release-1.8.2.md`
- `Project/Editor/Core/EditorWorkspace.cpp`
- `Project/Editor/Core/EditorWorkspace.h`
- `Project/Editor/Services/ProjectDevelopmentCommands.cpp`
- `Project/Managed/Nexus.Managed/Entity.cs`
- `Project/Managed/Nexus.Managed/GameInput.cs`
- `Project/Managed/Nexus.Managed/GameWorld.cs`
- `Project/Managed/Nexus.Managed/Nexus.Managed.csproj`
- `Project/Managed/Nexus.Managed/ScriptBehaviour.cs`
- `Project/Runtime/Project/ProjectService.cpp`
- `Project/Templates/Samples/ManagedGameplay/GameScripts.csproj.in`
- `Project/Tests/CSharpWorkspace.Tests.ps1`
- `Project/Tools/Engine/Publish-Engine.ps1`
- `Project/Tools/Project/Add-GameModule.ps1`
- `Project/Tools/Project/Build-Game.ps1`
- `Project/Tools/Project/Configure-CSharpWorkspace.ps1`
- `Project/Tools/Project/ProjectBuild.cpp`
- `Project/Tools/Project/ProjectBuild.h`
- `Project/Tools/Project/ProjectTemplates.cpp`
- `Project/Tools/Project/ProjectTool.cpp`
- `Project/Tools/Project/SourceCodeEditor.cpp`
- `Project/Tools/Project/SourceCodeEditor.h`
- `Project/Website/deployment-status.json`
- `Project/Website/published-assets.json`
- `Project/Website/scripts/github-releases.mjs`
- `Project/Website/scripts/verify-public.mjs`

## 公開確認

- SDK とランチャーを GitHub Releases から取得し、バイト数と SHA-256 を照合した。
- 旧 SDK 22 件の配布先、バイト数、SHA-256 の保持を公開カタログで確認した。
- GitHub Release: https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-e39b03f2eab4
- SDK: https://github.com/kase-haruto/NexusEngine/releases/download/distribution-e39b03f2eab4/nexus-1.8.2-Release.zip
- Launcher: https://github.com/kase-haruto/NexusEngine/releases/download/distribution-e39b03f2eab4/launcherSetup.exe
