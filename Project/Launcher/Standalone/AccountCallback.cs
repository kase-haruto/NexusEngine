using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;

namespace NexusLauncher;

internal sealed class AccountCallback : IDisposable
{
    readonly TcpListener listener = new(IPAddress.Loopback, 0);
    public string State { get; } = Convert.ToHexString(RandomNumberGenerator.GetBytes(32))[..43];
    public int Port => ((IPEndPoint)listener.LocalEndpoint).Port;

    public AccountCallback()
    {
        // Bind only to the local machine and retain the assigned port until sign-in ends.
        listener.ExclusiveAddressUse = true;
        listener.Start();
    }

    public async Task<string> WaitAsync(CancellationToken token)
    {
        while (true)
        {
            using var connection = await listener.AcceptTcpClientAsync(token).ConfigureAwait(false);
            using var requestTimeout = CancellationTokenSource.CreateLinkedTokenSource(token);
            requestTimeout.CancelAfter(TimeSpan.FromSeconds(3));
            try
            {
                using var stream = connection.GetStream();
                var code = ReadCode(await ReadHeadersAsync(stream, requestTimeout.Token).ConfigureAwait(false));
                var response = code is null ? "400 Bad Request" : "200 OK";
                var text = code is null ? "Invalid Launcher sign-in request." : "ランチャーに戻ってください。このタブは閉じられます。";
                int size = Encoding.UTF8.GetByteCount(text);
                await stream.WriteAsync(Encoding.UTF8.GetBytes(
                    $"HTTP/1.1 {response}\r\nContent-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\nContent-Length: {size}\r\n\r\n{text}"),
                    requestTimeout.Token).ConfigureAwait(false);
                if (code is not null) return code;
            }
            catch (OperationCanceledException) when (!token.IsCancellationRequested) { }
            catch (IOException) when (!token.IsCancellationRequested) { }
        }
    }

    static async Task<string> ReadHeadersAsync(NetworkStream stream, CancellationToken token)
    {
        // The browser only needs to send a GET and the header block. Cap memory and read time.
        var buffer = new byte[8192];
        int used = 0;
        while (used < buffer.Length)
        {
            int read = await stream.ReadAsync(buffer.AsMemory(used), token).ConfigureAwait(false);
            if (read == 0) break;
            used += read;
            if (buffer.AsSpan(0, used).IndexOf("\r\n\r\n"u8) >= 0)
                return Encoding.ASCII.GetString(buffer, 0, used);
        }
        return "";
    }

    string? ReadCode(string headers)
    {
        var line = headers.Split("\r\n", 2, StringSplitOptions.None)[0];
        var match = Regex.Match(line, @"\AGET /launcher-account\?state=([A-Za-z0-9_-]{43})&code=([A-Za-z0-9_.-]{24,2048}) HTTP/1\.[01]\z");
        return match.Success && match.Groups[1].Value == State ? match.Groups[2].Value : null;
    }

    public void Dispose() => listener.Stop();
}
