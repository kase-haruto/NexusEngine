using System.Net;
using System.Net.Http.Json;
using NexusLauncher;

internal static class DeveloperReleaseTests
{
    internal static async Task<int> Run(string root)
    {
        int passed = 0;
        void Check(bool passedCheck, string error)
        {
            if (!passedCheck) throw new InvalidOperationException(error);
            passed++;
        }

        string CreateSource(string folder)
        {
            var path = Path.Combine(root, folder);
            foreach (var name in new[] { "NexusEngine.slnx", "NexusEngine.PackageSource.nxengine", "release-policy.json",
                "Project/Tools/Project/Release-Common.ps1", "Project/Tools/Project/Publish-EngineRelease.ps1",
                "Project/Tools/Project/Start-EngineRelease.ps1" })
            {
                var file = Path.Combine(path, name);
                Directory.CreateDirectory(Path.GetDirectoryName(file)!);
                File.WriteAllText(file, "");
            }
            return Path.Combine(path, "NexusEngine.PackageSource.nxengine");
        }

        var first = new Installed(CreateSource("開発"), "nexus-development", "0.1.0-dev", "Release", "development");
        var other = new Installed(CreateSource("other"), first.Id, first.Version, first.Configuration, first.Association);
        var expected = Path.GetDirectoryName(first.Manifest);
        var outsideCheckout = Path.GetPathRoot(root)!;
        Check(EngineReleaseProcess.SelectSource([first], null, outsideCheckout, null) == expected, "Registered development source was not found.");
        Check(EngineReleaseProcess.SelectSource([first, other], first.Manifest, outsideCheckout, null) == expected, "Default development source was ignored.");
        Check(EngineReleaseProcess.SelectSource([first, other], null, outsideCheckout, expected) is null, "Ambiguous source was guessed.");
        Check(EngineReleaseProcess.SelectSource([first with { Association = "installed" }], null, outsideCheckout, null) is null,
            "Installed SDK was treated as a source.");
        Check(EngineReleaseProcess.SelectSource([], null, outsideCheckout, expected) == expected, "Previous Launcher source setting was ignored.");

        using var handler = new AuthHandler();
        using var client = new HttpClient(handler);
        var session = new LauncherAccountSession(client);
        using var callback = new AccountCallback();
        var authUrl = session.BeginSignIn(callback.Port, callback.State);
        Check(authUrl.AbsolutePath == "/authorize" && authUrl.Query.Contains($"&port={callback.Port}&state={callback.State}") && session.Account is null,
            "Starting email sign-in should create a challenge without granting a role.");
        using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(5));
        var redirect = callback.WaitAsync(timeout.Token);
        using var browser = new HttpClient();
        var callbackUrl = $"http://127.0.0.1:{callback.Port}/launcher-account";
        const string code = "signed-test-code-not-a-real-session";
        var incorrect = await browser.GetAsync($"{callbackUrl}?state={new string('0', 43)}&code={code}", timeout.Token);
        Check(incorrect.StatusCode == HttpStatusCode.BadRequest && !redirect.IsCompleted, "A callback with the wrong state was accepted.");
        var correct = await browser.GetAsync($"{callbackUrl}?state={callback.State}&code={code}", timeout.Token);
        Check(correct.IsSuccessStatusCode && await redirect == code, "Launcher did not complete the local browser callback.");

        await session.SignInAsync("signed-test-code-not-a-real-session", CancellationToken.None);
        Check(session.Account?.Role == "developer", "The valid developer session was not accepted.");
        handler.Role = "user";
        bool denied = false;
        try { await session.RequireDeveloperAsync(CancellationToken.None); }
        catch (UnauthorizedAccessException) { denied = true; }
        Check(denied && session.Account is { IsDeveloper: false }, "Revoking the developer role must block publishing and preserve the general account.");
        session.SignOut();
        _ = session.BeginSignIn(callback.Port, callback.State);
        await session.SignInAsync(code, CancellationToken.None);
        Check(session.Account is { IsDeveloper: false }, "A verified general account could not sign in.");

        handler.Role = "developer";
        await session.SignInAsync(code, CancellationToken.None);
        handler.Status = HttpStatusCode.Forbidden;
        try { await session.RequireDeveloperAsync(CancellationToken.None); }
        catch (UnauthorizedAccessException) { }
        Check(session.Account is null, "Role revocation did not clear the session.");
        return passed;
    }

    sealed class AuthHandler : HttpMessageHandler
    {
        public HttpStatusCode Status { get; set; } = HttpStatusCode.OK;
        public string Role { get; set; } = "developer";
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
        {
            if (request.RequestUri?.AbsolutePath != "/session" || request.Method != HttpMethod.Post)
                throw new InvalidOperationException("Developer session must be verified by the server.");
            return Task.FromResult(new HttpResponseMessage(Status)
            {
                Content = JsonContent.Create(new LauncherAccount(Role, "developer@example.test",
                    DateTimeOffset.UtcNow.AddMinutes(2).ToUnixTimeSeconds()))
            });
        }
    }
}
