using System.Net;
using System.Net.Http.Json;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace NexusLauncher;

internal sealed class LauncherAccountSession(HttpClient client)
{
    static readonly Uri Origin = new("https://nexus-engine-developer-auth.nexus-engine-website.workers.dev/");
    static readonly HttpClient Http = new(new HttpClientHandler { AllowAutoRedirect = false, UseCookies = false })
    {
        Timeout = TimeSpan.FromSeconds(15),
        MaxResponseContentBufferSize = 16 * 1024
    };

    string? verifier, code;
    LauncherAccount? account;
    public LauncherAccountSession() : this(Http) { }
    public LauncherAccount? Account => account is { } value && value.ExpiresAt > DateTimeOffset.UtcNow.ToUnixTimeSeconds()
        ? value : null;

    public Uri BeginSignIn(int callbackPort, string state)
    {
        SignOut();
        verifier = Base64Url(RandomNumberGenerator.GetBytes(32));
        string challenge = Base64Url(SHA256.HashData(Encoding.ASCII.GetBytes(verifier)));
        return new Uri(Origin, $"authorize?challenge={challenge}&port={callbackPort}&state={Uri.EscapeDataString(state)}");
    }

    public async Task SignInAsync(string browserCode, CancellationToken token)
    {
        var proof = verifier ?? throw new InvalidOperationException("ブラウザーでメール認証を開始してください。");
        browserCode = browserCode.Trim();
        if (browserCode.Length is < 24 or > 2048)
            throw new InvalidDataException("ブラウザーからの認証結果を確認できませんでした。");
        account = await VerifyAsync(browserCode, proof, token);
        code = browserCode;
    }

    public async Task RequireDeveloperAsync(CancellationToken token)
    {
        if (Account?.IsDeveloper != true || code is null || verifier is null)
            throw new UnauthorizedAccessException("このアカウントにはエンジンを配布する権限がありません。");
        try { account = await VerifyAsync(code, verifier, token); }
        catch (UnauthorizedAccessException)
        {
            SignOut();
            throw;
        }
        if (!account.IsDeveloper)
            throw new UnauthorizedAccessException("このアカウントにはエンジンを配布する権限がありません。");
    }

    public void SignOut()
    {
        account = null;
        verifier = code = null;
    }

    async Task<LauncherAccount> VerifyAsync(string code, string verifier, CancellationToken token)
    {
        // Keep the code and proof in memory. A redirect must never forward them to another host.
        using var content = new StringContent(JsonSerializer.Serialize(new { code, verifier }), Encoding.UTF8, "application/json");
        using var response = await client.PostAsync(new Uri(Origin, "session"), content, token);
        if (response.StatusCode is HttpStatusCode.Forbidden or HttpStatusCode.BadRequest or HttpStatusCode.Unauthorized)
            throw new UnauthorizedAccessException("アカウントの認証を確認できませんでした。メール認証をやり直してください。");
        if (!response.IsSuccessStatusCode)
            throw new HttpRequestException($"認証サービスに接続できませんでした（HTTP {(int)response.StatusCode}）。");
        var verified = await response.Content.ReadFromJsonAsync<LauncherAccount>(cancellationToken: token);
        if (verified is not { Role: "developer" or "user" } || string.IsNullOrWhiteSpace(verified.Email) ||
            verified.ExpiresAt <= DateTimeOffset.UtcNow.ToUnixTimeSeconds())
            throw new UnauthorizedAccessException("有効なアカウントを確認できませんでした。");
        return verified;
    }

    static string Base64Url(byte[] value) => Convert.ToBase64String(value).TrimEnd('=').Replace('+', '-').Replace('/', '_');
}

internal sealed record LauncherAccount(string Role, string Email, long ExpiresAt)
{
    public bool IsDeveloper => Role == "developer";
}
