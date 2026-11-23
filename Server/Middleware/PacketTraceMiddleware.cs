using System.Diagnostics;
using System.Text;
using System.Text.RegularExpressions;

namespace Server.Middleware;

/// <summary>
/// One line per /api/ packet: name, status, reply size, time. When a screen hangs, the last
/// packet before it names the reply the client was waiting on. Packets whose name contains one of
/// <c>Logging.TraceBodiesOf</c> also have both bodies logged (cut at <see cref="MaxBody"/>), so a
/// reply of the wrong shape can be read. Nothing leaves the machine: it goes to the local log.
/// </summary>
public sealed class PacketTraceMiddleware(RequestDelegate next, ILogger<PacketTraceMiddleware> logger, Common.Config config)
{
    private const int MaxBody = 64000;      // a Mirror Dungeon save is ~12 KB: whole

    public async Task InvokeAsync(HttpContext context)
    {
        var path = context.Request.Path.Value ?? "";
        if (!path.StartsWith("/api/", StringComparison.Ordinal))
        {
            await next(context);
            return;
        }

        var packet = path["/api/".Length..];
        var bodies = config.Logging.TraceBodiesOf.Any(k => packet.Contains(k, StringComparison.OrdinalIgnoreCase));
        if (bodies)
        {
            context.Request.EnableBuffering();
            using var reader = new StreamReader(context.Request.Body, Encoding.UTF8, leaveOpen: true);
            var request = await reader.ReadToEndAsync();
            context.Request.Body.Position = 0;
            logger.LogInformation(">> {Packet} {Body}", packet, Cut(request));
        }

        var original = context.Response.Body;
        using var buffer = new MemoryStream();
        context.Response.Body = buffer;
        var clock = Stopwatch.StartNew();
        try
        {
            await next(context);
        }
        finally
        {
            buffer.Position = 0;
            await buffer.CopyToAsync(original);
            context.Response.Body = original;
            logger.LogInformation("<< {Packet} {Status} {Bytes} B {Ms} ms", packet, context.Response.StatusCode, buffer.Length,
                clock.ElapsedMilliseconds);
            if (bodies)
                logger.LogInformation("<< {Packet} {Body}", packet, Cut(Encoding.UTF8.GetString(buffer.ToArray())));
        }
    }

    // a session's auth code (or any token) never reaches the log
    private static readonly Regex Secret = new("\"(authCode|auth_code|token|steamToken)\"\\s*:\\s*\"[^\"]*\"",
        RegexOptions.IgnoreCase | RegexOptions.Compiled);

    private static string Cut(string s)
    {
        if (string.IsNullOrEmpty(s))
            return "<none>";
        s = Secret.Replace(s, m => $"\"{m.Groups[1].Value}\":\"<hidden>\"");
        return s.Length <= MaxBody ? s : s[..MaxBody] + $"... ({s.Length} chars)";
    }
}
