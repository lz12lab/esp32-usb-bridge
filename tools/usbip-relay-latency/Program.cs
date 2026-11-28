using System.Buffers.Binary;
using System.Diagnostics;
using System.Net;
using System.Net.Security;
using System.Net.Sockets;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using UsbBridge;

// Deliberately outside CI: elapsed time is observational, never a correctness assertion.
// All USB requests and response bytes below are synthetic. No devices/credentials are read.
const int Warmup = 8;
const int Samples = 64;
using var key = RSA.Create(2048);
using var certificate = new CertificateRequest("CN=loopback-latency-test", key, HashAlgorithmName.SHA256,
 RSASignaturePadding.Pkcs1).CreateSelfSigned(DateTimeOffset.UtcNow.AddDays(-1), DateTimeOffset.UtcNow.AddDays(1));
Console.WriteLine($"# OS={System.Runtime.InteropServices.RuntimeInformation.OSDescription}; runtime={Environment.Version}; synthetic data; actual UsbIpWindowsRelay; TCP+TLS loopback; warmup={Warmup}; samples={Samples}");
Console.WriteLine("# client_nd=relay->TLS peer; server_nd=TLS peer->relay; local_nd=relay->fake driver; fake driver always NoDelay=true");
Console.WriteLine("gap_ms,client_nd,server_nd,local_nd,rtt_median_ms,rtt_p95_ms,rtt_max_ms,tail_median_ms,tail_p95_ms,tail_max_ms,rtt_over20ms,relay_write_sizes");
foreach (var gap in new[] { 0, 1 }) {
 // Repeat the unchanged baseline after all alternatives to expose warmup/order effects.
 foreach (var bits in new[] { 0, 1, 2, 4, 3, 5, 6, 7, 0 }) {
  var result = await Measure((bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0, gap);
  Console.WriteLine($"{gap},{(bits & 1) != 0},{(bits & 2) != 0},{(bits & 4) != 0},{Quantile(result.Rtt, .5):F3},{Quantile(result.Rtt, .95):F3},{result.Rtt.Max():F3},{Quantile(result.Tail, .5):F3},{Quantile(result.Tail, .95):F3},{result.Tail.Max():F3},{result.Rtt.Count(x => x >= 20)},\"{string.Join(' ', result.Writes.OrderBy(x => x.Key).Select(x => $"{x.Key}:{x.Value}"))}\"");
 }
}

async Task<(List<double> Rtt, List<double> Tail, Dictionary<int, int> Writes)> Measure(bool clientNoDelay, bool serverNoDelay, bool localNoDelay, int gap) {
 using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(45));
 var ct = timeout.Token;
 var (driver, local) = await Pair(ct);
 using var driverOwner = driver; using var localOwner = local;
 var (client, server) = await Pair(ct);
 using var clientOwner = client; using var serverOwner = server;
 driver.NoDelay = true; local.NoDelay = localNoDelay;
 client.NoDelay = clientNoDelay; server.NoDelay = serverNoDelay;
 if (local.NoDelay != localNoDelay || client.NoDelay != clientNoDelay || server.NoDelay != serverNoDelay)
  throw new Exception("TCP option was not applied");
 using var tlsServer = new SslStream(server.GetStream());
 using var tlsClient = new SslStream(client.GetStream(), false, (_, peer, _, _) =>
  peer != null && CryptographicOperations.FixedTimeEquals(peer.GetRawCertData(), certificate.RawData));
 await Task.WhenAll(
  tlsServer.AuthenticateAsServerAsync(new SslServerAuthenticationOptions { ServerCertificate = certificate }, ct),
  tlsClient.AuthenticateAsClientAsync(new SslClientAuthenticationOptions { TargetHost = "loopback-latency-test" }, ct));
 using var observedLocal = new ObservedWrites(local.GetStream());
 var relay = UsbIpWindowsRelay.RelayAsync(observedLocal, tlsClient, ct);
 var peer = RunPeer(tlsServer, gap, ct);
 var rtt = new List<double>(); var tail = new List<double>();
 try {
  var stream = driver.GetStream();
  var import = new byte[40]; import[0] = 1; import[1] = 0x11; import[2] = 0x80; import[3] = 3;
  import[8] = (byte)'1'; import[9] = (byte)'-'; import[10] = (byte)'1';
  await stream.WriteAsync(import, ct);
  await stream.ReadExactlyAsync(new byte[320], ct);
  for (var i = 0; i < Warmup + Samples; i++) {
   var request = new byte[48]; Put(request, 0, 1); Put(request, 4, (uint)(i + 1));
   Put(request, 8, 0x10001); Put(request, 12, 1); Put(request, 20, 1); Put(request, 24, 68);
   Put(request, 32, uint.MaxValue); request[40] = 0xa1; request[41] = 1; request[43] = 3; request[46] = 68;
   var header = new byte[48]; var payload = new byte[i % 2 == 0 ? 24 : 18];
   var begin = Stopwatch.GetTimestamp();
   await stream.WriteAsync(request, ct);
   await stream.ReadExactlyAsync(header, ct);
   var headerAt = Stopwatch.GetTimestamp();
   await stream.ReadExactlyAsync(payload, ct);
   var done = Stopwatch.GetTimestamp();
   if (Read(header, 0) != 3 || Read(header, 4) != i + 1 || Read(header, 20) != 0 || Read(header, 24) != payload.Length || payload.Any(b => b != (byte)(i + 1)))
    throw new Exception("Relay changed the synthetic response");
   if (i >= Warmup) { rtt.Add(Milliseconds(begin, done)); tail.Add(Milliseconds(headerAt, done)); }
  }
  await peer;
  return (rtt, tail, new Dictionary<int, int>(observedLocal.Sizes));
 } finally {
  timeout.Cancel();
  try { await relay; } catch (OperationCanceledException) {}
  try { await peer; } catch (Exception e) when (e is IOException or OperationCanceledException or ObjectDisposedException) {}
 }
}

static async Task RunPeer(SslStream stream, int gap, CancellationToken ct) {
 await stream.ReadExactlyAsync(new byte[40], ct);
 var importReply = new byte[320]; importReply[0] = 1; importReply[1] = 0x11; importReply[3] = 3;
 await stream.WriteAsync(importReply, ct);
 for (var i = 0; i < Warmup + Samples; i++) {
  var request = new byte[48]; await stream.ReadExactlyAsync(request, ct);
  if (Read(request, 0) != 1 || Read(request, 4) != i + 1 || Read(request, 20) != 0)
   throw new Exception("Production request framing/flag correction failed");
  var payload = Enumerable.Repeat((byte)(i + 1), i % 2 == 0 ? 24 : 18).ToArray();
  var header = new byte[48]; Put(header, 0, 3); Put(header, 4, (uint)(i + 1)); Put(header, 12, 1); Put(header, 24, (uint)payload.Length);
  await stream.WriteAsync(header, ct);
  if (gap != 0) await Task.Delay(gap, ct);
  await stream.WriteAsync(payload, ct);
 }
}
static async Task<(TcpClient, TcpClient)> Pair(CancellationToken ct) {
 var listener = new TcpListener(IPAddress.Loopback, 0); listener.Start();
 try {
  var client = new TcpClient();
  await client.ConnectAsync(IPAddress.Loopback, ((IPEndPoint)listener.LocalEndpoint).Port, ct);
  return (client, await listener.AcceptTcpClientAsync(ct));
 } finally { listener.Stop(); }
}
static uint Read(byte[] bytes, int offset) => BinaryPrimitives.ReadUInt32BigEndian(bytes.AsSpan(offset, 4));
static void Put(byte[] bytes, int offset, uint value) => BinaryPrimitives.WriteUInt32BigEndian(bytes.AsSpan(offset, 4), value);
static double Milliseconds(long begin, long end) => (end - begin) * 1000.0 / Stopwatch.Frequency;
static double Quantile(List<double> samples, double fraction) => samples.Order().ElementAt((int)Math.Ceiling(fraction * samples.Count) - 1);

sealed class ObservedWrites(Stream inner) : Stream {
 public Dictionary<int, int> Sizes { get; } = [];
 public override bool CanRead => true; public override bool CanWrite => true; public override bool CanSeek => false;
 public override long Length => throw new NotSupportedException();
 public override long Position { get => throw new NotSupportedException(); set => throw new NotSupportedException(); }
 public override ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken ct = default) => inner.ReadAsync(buffer, ct);
 public override int Read(byte[] buffer, int offset, int count) => inner.Read(buffer, offset, count);
 public override ValueTask WriteAsync(ReadOnlyMemory<byte> buffer, CancellationToken ct = default) {
  Sizes[buffer.Length] = Sizes.GetValueOrDefault(buffer.Length) + 1;
  return inner.WriteAsync(buffer, ct);
 }
 public override void Write(byte[] buffer, int offset, int count) {
  Sizes[count] = Sizes.GetValueOrDefault(count) + 1; inner.Write(buffer, offset, count);
 }
 public override void Flush() => inner.Flush();
 public override long Seek(long offset, SeekOrigin origin) => throw new NotSupportedException();
 public override void SetLength(long value) => throw new NotSupportedException();
 protected override void Dispose(bool disposing) { if (disposing) inner.Dispose(); base.Dispose(disposing); }
}
