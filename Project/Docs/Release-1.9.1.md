# NexusEngine 1.9.1

Windows x64 / Release。

- Colliderにローカルの中心と回転を追加しました。足元原点のCapsuleを配置でき、Viewportのワイヤーフレームにも反映します。
- 既存のRigidbodyへColliderを追加するときに、形状・材質・衝突レイヤーを引き継ぎます。Dynamic Rigidbodyの位置・回転固定と、形状・運動方式に応じたDetails表示も追加しました。
- 既存シーンの新しい設定はゼロから始まります。旧Rigidbody単体は従来の形状を維持します。Mono x64はInstalled SDKに同梱されます。開発にはVisual Studio C++ v145、Windows SDKと.NET SDKが必要です。
- 元のPlayerシーン固有のすり抜け原因は未特定です。最小構成ではBoxと足元原点のCapsuleの着地を確認しました。
