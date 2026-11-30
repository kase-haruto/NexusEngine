# NexusEngine 1.7.1

2026-11-27 / Windows x64 / Release / MT / MSVC v145。

## 変更点

- UE Enhanced Inputを参考に、Input Action（`.inputaction`）とInput Mapping Context（`.inputcontext`）を独立アセットとして管理します。Content Browserで作成・編集できます。
- 複数Contextの追加・解除、優先順位、下位入力の消費、Modifier、Hold / Tap / ChordとTrigger状態をC++・C#から利用できます。マウス差分の暗黙の長さ1制限を廃止しました。
- Output Logに本文・カテゴリ・ファイル名の検索、Ctrl+F、大小文字の区別切り替え、全件・検索結果・選択ログ・行のコピーと部分選択を追加しました。
- コンパイル失敗時、ソース・行・列・エラー本文をEditorのログに表示します。MSBuild経由の日本語診断をUTF-8で読み取ります。
- C#専用VS Code workspace生成、言語サーバー用のAPI参照、Portable PDB、Mono Soft Debugger接続経路を追加しました。
- 公開済み1.6.0のフィルター付きRaycast、ProbeGround、RigidBodyの減衰・休止設定と、1.7.0のSource作成・ビルド・アタッチ案内を統合しています。

## 互換性と更新方法

- **旧Input Mapは廃止しました。** `InputMap.settings` version 1、旧Panel、`SetInputContext` / `SetContext`、互換読込・自動移行はありません。既存プロジェクトではAction / Mapping Contextを新規作成し、`Config/Input.settings`へ登録してください。旧ファイルを自動削除しません。
- 1.7.1 SDKへ切り替え、ゲームEditor / Runtime / Moduleを再ビルドしてください。既存のEngine関連付けは自動変更しません。旧SDKの配布も保持します。
- 新しいテンプレート・同梱ProjectToolを使うにはLauncher 1.3.3へ更新してください。
- C#の補完・診断はC#拡張を導入し、生成された `Nexus.CSharp.code-workspace` を開きます。Monoのブレークポイント接続にはMono Debug拡張とデバッグ用起動タスクを使用します。配布SDKのReleaseホストでも明示的なデバッグ起動時だけ有効になります。通常起動ではポートを開きません。
- 開発者環境にはVisual Studio C++ v145 / Windows SDK、.NET SDK、net48の参照アセンブリが必要です。Mono RuntimeはSDKに同梱します。

## 確認範囲と制約

InputはWorld単位です。LocalPlayer別のContext所有、リバインド保存、3D軸、任意の独自Trigger / Modifier、Blueprint相当のイベント購読は今回含みません。C#のsnapshot取得時のコピーは残っています。

Debugで入力・Editor操作・Mono実行/Reloadを検証し、Installed Release SDKからC# / HybridゲームをBuild・起動しました。配布ReleaseでC#の実ブレークポイント停止・続行も確認しています。詳細な検証結果は[検証記録](Release-1.7.1-Verification.md)に記録します。実機パッド全機種と長時間動作は未検証です。

[Enhanced Input](EnhancedInput.md) / [VS CodeでのC#開発](CSharpVSCode.md)
