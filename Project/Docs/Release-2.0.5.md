# NexusEngine 2.0.5

## C# スクリプト

- ScriptBehaviour.Local または Entity.Local を使ってローカル Transform を直接編集できます。値をコピーして書き戻す手順を省けます。
- 衝突は OnCollisionEnter、OnCollisionStay、OnCollisionExit、トリガーは OnTriggerEnter、OnTriggerStay、OnTriggerExit で受け取れます。各コールバックの引数は Collision です。World.GetPhysicsContacts によるポーリングも引き続き利用できます。
- SerializeField と Expose の対応型については [2.0.4 の変更点](Release-2.0.4.md) を参照してください。

## Enhanced Input

専用ワークスペースで、左の一覧から編集対象を選び、中央で設定を編集し、右側で入力のプレビューと検証結果を確認できます。ツールバーから保存、変更の破棄、Undo、Redo、検索を操作できます。保存した設定は次の Play から反映されます。
