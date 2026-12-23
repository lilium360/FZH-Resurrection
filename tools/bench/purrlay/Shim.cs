// What PurrRelay takes from other packages, small enough to be written here, so that it builds from its
// sources alone: the web server (Watson) as far as it is used, on this PC's loopback address only, and
// the names of annotations and of metrics that are never sent.

using System.Collections.Specialized;
using System.Net;
using System.Net.Sockets;
using System.Security.Cryptography.X509Certificates;
using System.Text;

namespace JetBrains.Annotations
{
    [AttributeUsage(AttributeTargets.All)]
    internal sealed class UsedImplicitlyAttribute : Attribute;
}

namespace OpenTelemetry
{
    internal static class Sdk
    {
        internal static Metrics.MeterProviderBuilder CreateMeterProviderBuilder() => new();
    }
}

namespace OpenTelemetry.Metrics
{
    internal sealed class MeterProvider : IDisposable
    {
        public void Dispose() { }
    }

    internal sealed class MeterProviderBuilder
    {
        internal MeterProviderBuilder SetResourceBuilder(Resources.ResourceBuilder _) => this;
        internal MeterProviderBuilder AddMeter(string _) => this;
        internal MeterProviderBuilder AddOtlpExporter() => this;
        internal MeterProvider Build() => new();
    }
}

namespace OpenTelemetry.Resources
{
    internal sealed class ResourceBuilder
    {
        internal static ResourceBuilder CreateEmpty() => new();
        internal ResourceBuilder AddService(string _, string? serviceInstanceId = null) => this;
        internal ResourceBuilder AddTelemetrySdk() => this;
        internal ResourceBuilder AddEnvironmentVariableDetector() => this;
    }
}

namespace WatsonWebserver.Core
{
    public enum HttpMethod { GET, HEAD, PUT, POST, DELETE, PATCH, CONNECT, OPTIONS, TRACE, UNKNOWN }

    public sealed class UrlDetails(string target, string origin)
    {
        public string RawWithoutQuery { get; } = target.Split('?')[0];
        public string Full { get; } = origin + target;
        internal string Query { get; } = target.Contains('?') ? target[(target.IndexOf('?') + 1)..] : "";
    }

    public class HttpRequestBase
    {
        public HttpMethod Method { get; internal init; }
        public UrlDetails Url { get; internal init; } = null!;
        public NameValueCollection Headers { get; internal init; } = null!;
        public byte[] DataAsBytes { get; internal init; } = [];
        public string DataAsString => Encoding.UTF8.GetString(DataAsBytes);
        public Stream Data => new MemoryStream(DataAsBytes);
        public long ContentLength => DataAsBytes.Length;
        public string? ContentType => Headers["Content-Type"];

        public string? RetrieveHeaderValue(string name) => Headers[name];
        public string? RetrieveQueryValue(string name) => Url.Query.Split('&')
            .Select(part => part.Split('=', 2))
            .Where(part => part[0] == name && part.Length == 2)
            .Select(part => Uri.UnescapeDataString(part[1])).FirstOrDefault();
    }

    public class HttpResponseBase(NetworkStream stream, IDictionary<string, string> headers)
    {
        public long ContentLength { get; set; }
        public string ContentType { get; set; } = "text/plain";
        public int StatusCode { get; set; } = 200;
        public Task<bool> Send(string text) => Send(Encoding.UTF8.GetBytes(text));
        public async Task<bool> Send(byte[] body)
        {
            var head = $"HTTP/1.1 {StatusCode} {(HttpStatusCode)StatusCode}\r\nContent-Type: {ContentType}\r\n" +
                       $"Content-Length: {body.Length}\r\nConnection: close\r\n" +
                       string.Concat(headers.Select(h => $"{h.Key}: {h.Value}\r\n")) + "\r\n";
            await stream.WriteAsync(Encoding.ASCII.GetBytes(head));
            await stream.WriteAsync(body);
            return true;
        }
    }

    public class HttpContextBase(HttpRequestBase request, HttpResponseBase response)
    {
        public HttpRequestBase Request { get; } = request;
        public HttpResponseBase Response { get; } = response;
    }

    public class WebserverSettings(string host, int port)
    {
        public sealed class SslSettings
        {
            public bool Enable { get; set; }
            public X509Certificate2? SslCertificate { get; set; }
        }
        public sealed class HeaderSettings
        {
            public Dictionary<string, string> DefaultHeaders { get; } = new();
        }
        public HeaderSettings Headers { get; } = new();
        public SslSettings Ssl { get; set; } = new();
        public int Port { get; } = port;
        public string Prefix => $"http://{host}:{Port}/";
    }
}

namespace WatsonWebserver
{
    using Core;

    public sealed class Webserver(WebserverSettings settings, Func<HttpContextBase, Task> route) : IDisposable
    {
        readonly TcpListener _listener = new(IPAddress.Loopback, settings.Port);
        public WebserverSettings Settings { get; } = settings;

        public void Start()
        {
            _listener.Start();
            _ = Accept();
        }
        public void Dispose() => _listener.Stop();

        async Task Accept()
        {
            while (true)
            {
                var client = await _listener.AcceptTcpClientAsync();
                _ = Serve(client);
            }
        }

        async Task Serve(TcpClient client)
        {
            using (client)
            {
                try
                {
                    var stream = client.GetStream();
                    var head = new List<byte>();
                    var one = new byte[1];
                    while (!(head.Count >= 4 && head[^4] == '\r' && head[^3] == '\n' && head[^2] == '\r' && head[^1] == '\n'))
                    {
                        if (head.Count > 65536 || await stream.ReadAsync(one) == 0) return;
                        head.Add(one[0]);
                    }
                    var lines = Encoding.UTF8.GetString(head.ToArray()).Split("\r\n", StringSplitOptions.RemoveEmptyEntries);
                    var first = lines[0].Split(' ');
                    var headers = new NameValueCollection(StringComparer.OrdinalIgnoreCase);
                    foreach (var line in lines.Skip(1))
                    {
                        var colon = line.IndexOf(':');
                        if (colon > 0) headers[line[..colon].Trim()] = line[(colon + 1)..].Trim();
                    }
                    var body = new byte[int.TryParse(headers["Content-Length"], out var length) ? length : 0];
                    await stream.ReadExactlyAsync(body);
                    var request = new HttpRequestBase
                    {
                        Method = Enum.TryParse<HttpMethod>(first[0], out var method) ? method : HttpMethod.UNKNOWN,
                        Url = new UrlDetails(first[1], Settings.Prefix.TrimEnd('/')),
                        Headers = headers,
                        DataAsBytes = body,
                    };
                    await route(new HttpContextBase(request, new HttpResponseBase(stream, Settings.Headers.DefaultHeaders)));
                }
                catch (Exception e) when (e is IOException or SocketException or ObjectDisposedException)
                {
                }
            }
        }
    }
}
