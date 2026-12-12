# ランチャーの開発者認証

開発者認証用 Worker は公式ダウンロードサイトと別に運用します。公開サイトとカタログの配信方式は `release-policy.json` に従います。

## Cloudflare Access の初期設定

1. Zero Trust → **Integrations → Identity providers** で **One-time PIN** を追加します。
2. **Access controls → Applications → Add an application → Self-hosted** を選び、`nexus-engine-developer-auth.nexus-engine-website.workers.dev` の `/authorize` を保護します。Login methods は **One-time PIN** のみに設定します。
3. **Allow** ポリシーの **Include → Emails** に、Launcher のアカウントを利用するアドレスを個別に追加します。
4. アプリを保存し、**Edit → Additional settings** で **Application Audience (AUD) Tag** をコピーします。**Workers & Pages → nexus-engine-developer-auth → Settings → Variables and Secrets** で `ACCESS_AUD` を **Secret** として保存し、デプロイします。

保護するのは `/authorize` です。ブラウザーは認証後にランチャーの一時的なローカル受信ポートへ戻ります。`/session` はランチャーが直接呼び出し、認証結果と、ランチャーが保持する証明を検証します。Cloudflare Access の認証済みリクエストと `ACCESS_AUD` が揃うまで、ランチャー向けの認証結果は発行されません。

Worker は `SESSION_KEY` にランダムな32バイトをBase64URL化した値、`DEVELOPER_EMAIL_HASHES` に開発者のメールアドレスを小文字にして SHA-256 で求めた16進数のコンマ区切りを使います。両方を Worker の Secret として保存します。Access で認証された人は一般アカウントとしてログインでき、照合値のある人には開発者ロールが割り当てられます。照合値を削除すると、次の権限確認で一般アカウントに切り替わります。

## 検証

認証なしの `/authorize` が Access へのリダイレクトまたは拒否になることを確認します。ランチャーの **アカウント** からメール認証し、一般アカウントと開発者アカウントで配布 UI の表示を確認します。公開先の認証と配布元を確認するには **事前確認** を使います。
