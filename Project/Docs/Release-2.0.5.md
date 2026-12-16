#  NexusEngine最新リリースノート

## スクリプト文法修正
unity経験者が書きやすくするためにスクリプトの書き方を少し変えました。
・transformの直接編集
　　現状はentity.transofrmで価コピーを取得し、変更して書き戻す必要がありましたがunityのように直接編集できる形にしました。
・衝突コールバック関数の追加
　　現状はworld.getphysicsContacts()のボーリングか直接イベント購読しかない。のでscriptBehaviorに衝突検知メソッドを追加しました。
　 protected virtual void OnCollisionEnter(Collision collision) { }
    protected virtual void OnCollisionStay(Collision collision) { }
    protected virtual void OnCollisionExit(Collision collision) { }
    protected virtual void OnTriggerEnter(Collision collision) { }
    protected virtual void OnTriggerStay(Collision collision) { }
    protected virtual void OnTriggerExit(Collision collision) { }
・serializeの対応型を増やしました
　　-enum
       -double
       -配列
　　list<T>

## EnhancedInputエディタの ui 全面改修
input管理エディタのui が文字ベースのタブ管理になっており視認性にかける設計になっていたため回収お行いました。

### 全体構成
- Enhanced Inputを独立タブ（ワークスペース）として開けるようにすること。
- 3カラム構成: 左=一覧、中央=選択中の詳細、右=Liveプレビュー＋検証/説明。
- 上部ツールバー: 保存 / 変更を破棄 / Undo / Redo /
  未保存表示（「未保存の変更があります（次のPlayから反映）」）/ 検索ボックス。
  未保存のときだけ保存・破棄が有効に見える状態表現にすること。
- パンくずで現在の編集階層を常に明示すること
  （プロジェクト設定 › Mapping Context › IM_Player のように）。
- アセット名を主表示とし、パスは小さく表示＋コピーボタン。
  生UUID（asset://...）は常時表示せず、詳細情報としてコピー可能にすること。
- 下部ステータスバーに件数上限を表示すること（Context n/32、Binding n/256等）。

