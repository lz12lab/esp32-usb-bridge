using System.Buffers.Binary;
using System.Net;
using System.Net.Sockets;
using UsbBridge;

static class UsbIpRelayTests {
 // Exercises the real session, TLS tunnel and TCP connection used by usbip-win2.
 public static async Task SessionControlShortRead() {
  await using var server = new TlsFixture("OKAY", true);
  var reserve = new TcpListener(IPAddress.Loopback, 0); reserve.Start();
  var port = ((IPEndPoint)reserve.LocalEndpoint).Port; reserve.Stop();
  var driver = new ImportDriver(port);
  using var stop = new CancellationTokenSource(TimeSpan.FromSeconds(10));
  var session = new BridgeSession(driver, port).RunAsync(server.Config, _ => {}, stop.Token);
  try {
   var received = await driver.Received.Task.WaitAsync(stop.Token);
   Check(BinaryPrimitives.ReadUInt32BigEndian(received.AsSpan(60, 4)) == 0,
    "usbip-win2 control GET_REPORT SHORT_NOT_OK was forwarded; legal short HID replies will fail");
   var expected = Import().Concat(Submit(1, 0, 68, 0, true)).ToArray();
   Check(received.SequenceEqual(expected), "session changed bytes outside the control short-read flag");
  } finally {
   stop.Cancel();
   try { await session.WaitAsync(TimeSpan.FromSeconds(5)); } catch (OperationCanceledException) {}
  }
  Check(driver.Cleanups == 2 && driver.Client == null, "session cancellation leaked the driver connection");
 }

 public static async Task FramingAndPayload() {
  await using var relay = await Loopback.Create();
  var input = new List<byte>(Import()); var expected = new List<byte>(Import());
  void Frame(byte[] header, byte[]? payload = null, bool normalize = false) {
   input.AddRange(header); var output = (byte[])header.Clone();
   if (normalize) output[23] &= 0xfe;
   expected.AddRange(output);
   if (payload != null) { input.AddRange(payload); expected.AddRange(payload); }
  }
  // The captured U-key request: only SHORT_NOT_OK may change, not the other flags.
  Frame(Submit(1, 0, 68, 0x105, true), normalize: true);
  Frame(Submit(1, 1, 64, 1)); // Bulk IN must keep SHORT_NOT_OK.
  Frame(Submit(1, 2, 8, 1, packets: 0)); // Interrupt IN, alternate non-ISO encoding.
  var outReport = Enumerable.Range(0, 68).Select(i => (byte)(255 - i)).ToArray();
  Submit(1, 0, 68, 1, true).CopyTo(outReport, 0); // A fake header inside data is not a request.
  Frame(Submit(0, 0, 68, 0x101), outReport);
  var unlink = new byte[48]; Put(unlink, 0, 2); Put(unlink, 4, 456); Put(unlink, 20, 123);
  Frame(unlink);
  Frame(Submit(1, 1, 65536, 1)); // No IN request payload despite its requested length.
  var large = Enumerable.Range(0, 65536).Select(i => (byte)(i * 17)).ToArray();
  Submit(1, 0, 68, 1, true).CopyTo(large, 16370); // Straddles streaming buffer boundary.
  Frame(Submit(0, 1, 65536, 0x40), large);
  Frame(Submit(1, 0, 68, 0x101, true, 0), normalize: true);
  var capture = ReadExactly(relay.Server, expected.Count, relay.Stop.Token);
  await WriteFragmented(relay.Driver, input.ToArray(), relay.Stop.Token);
  Check((await capture).SequenceEqual(expected), "USB/IP frame boundaries, flags, or OUT payload changed");
  Check(!relay.ServerClient.GetStream().DataAvailable, "relay emitted extra request bytes");
 }

 public static async Task FragmentedReadsAndResponses() {
  await using var relay = await Loopback.Create(fragmentReads: true);
  var bytes = Import().Concat(Submit(1, 0, 68, 1, true)).ToArray();
  await relay.Driver.WriteAsync(bytes, relay.Stop.Token);
  var forwarded = await ReadExactly(relay.Server, bytes.Length, relay.Stop.Token);
  bytes[63] = 0;
  Check(forwarded.SequenceEqual(bytes), "one-byte reads lost an import or request header");

  // Responses are never parsed/repaired: both a legal short success and a real
  // endpoint STALL must reach the Windows driver unchanged, back to back.
  var importReply = new byte[320]; importReply[0] = 1; importReply[1] = 0x11; importReply[3] = 3;
  var shortReply = new byte[48 + 24]; Put(shortReply, 0, 3); Put(shortReply, 4, 123);
  Put(shortReply, 12, 1); Put(shortReply, 24, 24);
  for (var i = 48; i < shortReply.Length; i++) shortReply[i] = (byte)(i * 7);
  var stall = new byte[48]; Put(stall, 0, 3); Put(stall, 4, 124); Put(stall, 20, unchecked((uint)-32));
  var responses = importReply.Concat(shortReply).Concat(stall).ToArray();
  var received = ReadExactly(relay.Driver, responses.Length, relay.Stop.Token);
  await WriteFragmented(relay.Server, responses, relay.Stop.Token);
  Check((await received).SequenceEqual(responses), "reverse relay altered a short reply or swallowed a real STALL");
 }

 public static async Task MalformedAndTruncated() {
  // Bad frames must close, not reinterpret their remaining bytes as commands.
  var badImport = Import(); badImport[3] = 5;
  await Reject(badImport, false);
  foreach (var mutate in new Action<byte[]>[] {
   h => Put(h, 0, 3), h => Put(h, 12, 2), h => Put(h, 16, 16),
   h => Put(h, 24, uint.MaxValue), h => Put(h, 24, 1048577), h => Put(h, 24, int.MaxValue),
   h => Put(h, 32, unchecked((uint)-2)),
   h => Put(h, 32, 1), h => Put(h, 32, int.MaxValue), h => h[40] = 0x21
  }) {
   var header = Submit(1, 0, 68, 1, true); mutate(header);
   await Reject(Import().Concat(header).ToArray(), true);
  }
  // ISO OUT is rejected before its header or body is forwarded as well.
  await Reject(Import().Concat(Submit(0, 1, 68, 1, packets: 1)).ToArray(), true);
  foreach (var count in new[] { 1, 7, 8, 39 }) await Truncated(Import()[..count]);
  foreach (var count in new[] { 1, 19, 24, 40, 47 })
   await Truncated(Import().Concat(Submit(1, 0, 68, 1, true)[..count]).ToArray());
  await Truncated(Import().Concat(Submit(0, 1, 65536, 0)).Concat(new byte[17000]).ToArray());

  await using var clean = await Loopback.Create();
  await clean.Driver.WriteAsync(Import(), clean.Stop.Token);
  await ReadExactly(clean.Server, 40, clean.Stop.Token);
  clean.DriverClient.Client.Shutdown(SocketShutdown.Send);
  await clean.Task.WaitAsync(TimeSpan.FromSeconds(3)); // EOF at a frame boundary is normal.
 }

 public static async Task CancellationReleasesSockets() {
  // Cancel while waiting for a header and while waiting for a declared OUT body.
  foreach (var partialBody in new[] { false, true }) {
   await using var relay = await Loopback.Create();
   var bytes = partialBody ? Import().Concat(Submit(0, 1, 1048576, 0)).ToArray() : Import();
   await relay.Driver.WriteAsync(bytes, relay.Stop.Token);
   await ReadExactly(relay.Server, 40, relay.Stop.Token);
   relay.Stop.Cancel();
   try { await relay.Task.WaitAsync(TimeSpan.FromSeconds(3)); } catch (OperationCanceledException) {}
   using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(3));
   Check(await relay.Driver.ReadAsync(new byte[1], timeout.Token) == 0, "cancel left the driver socket open");
   // Drain any already-forwarded header before proving the remote socket closes.
   while (await relay.Server.ReadAsync(new byte[64], timeout.Token) != 0) {}
  }
 }

 static async Task Reject(byte[] input, bool imported) {
  await using var relay = await Loopback.Create();
  await relay.Driver.WriteAsync(input, relay.Stop.Token);
  try { await relay.Task.WaitAsync(TimeSpan.FromSeconds(3)); throw new Exception("malformed USB/IP request accepted"); }
  catch (IOException) {}
  var captured = new MemoryStream(); await relay.Server.CopyToAsync(captured, relay.Stop.Token);
  Check(captured.ToArray().SequenceEqual(imported ? Import() : []), "invalid request header/body escaped to ESP32");
 }
 static async Task Truncated(byte[] input) {
  await using var relay = await Loopback.Create();
  await relay.Driver.WriteAsync(input, relay.Stop.Token); relay.DriverClient.Client.Shutdown(SocketShutdown.Send);
  try { await relay.Task.WaitAsync(TimeSpan.FromSeconds(3)); throw new Exception("truncated USB/IP frame accepted"); }
  catch (EndOfStreamException) {}
 }
 static async Task<byte[]> ReadExactly(Stream stream, int count, CancellationToken ct) {
  var result = new byte[count]; await stream.ReadExactlyAsync(result, ct); return result;
 }
 static async Task WriteFragmented(Stream stream, byte[] bytes, CancellationToken ct) {
  var offset = 0; var sizes = new[] { 1, 3, 7, 53, 16379 }; var index = 0;
  while (offset < bytes.Length) {
   var count = Math.Min(bytes.Length - offset, sizes[index++ % sizes.Length]);
   await stream.WriteAsync(bytes.AsMemory(offset, count), ct); offset += count;
  }
 }

 internal sealed class Loopback : IAsyncDisposable {
  public readonly CancellationTokenSource Stop = new(TimeSpan.FromSeconds(15));
  public required TcpClient DriverClient, ServerClient, LocalClient, RemoteClient;
  public Stream Driver => DriverClient.GetStream();
  public Stream Server => ServerClient.GetStream();
  public Task Task = Task.CompletedTask;
  public static async Task<Loopback> Create(bool fragmentReads = false, UsbIpLatencyDiagnostics? diagnostics = null) {
   var (driver, local) = await Pair(); var (remote, server) = await Pair();
   var result = new Loopback { DriverClient = driver, LocalClient = local, RemoteClient = remote, ServerClient = server };
   Stream source = local.GetStream(); if (fragmentReads) source = new OneByteReads(source);
   result.Task = UsbIpWindowsRelay.RelayAsync(source, remote.GetStream(), result.Stop.Token, diagnostics); return result;
  }
  static async Task<(TcpClient, TcpClient)> Pair() {
   var listener = new TcpListener(IPAddress.Loopback, 0); listener.Start();
   try {
    var client = new TcpClient(); await client.ConnectAsync(IPAddress.Loopback, ((IPEndPoint)listener.LocalEndpoint).Port);
    var accepted = await listener.AcceptTcpClientAsync(); client.NoDelay = true; accepted.NoDelay = true;
    return (client, accepted);
   } finally { listener.Stop(); }
  }
  public async ValueTask DisposeAsync() {
   Stop.Cancel(); DriverClient.Dispose(); ServerClient.Dispose(); LocalClient.Dispose(); RemoteClient.Dispose();
   try { await Task.WaitAsync(TimeSpan.FromSeconds(3)); }
   catch (Exception e) when (e is IOException or OperationCanceledException or ObjectDisposedException) {}
   Stop.Dispose();
  }
 }
 sealed class OneByteReads(Stream inner) : Stream {
  public override bool CanRead => true; public override bool CanWrite => true; public override bool CanSeek => false;
  public override long Length => throw new NotSupportedException();
  public override long Position { get => throw new NotSupportedException(); set => throw new NotSupportedException(); }
  public override ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken ct = default) => inner.ReadAsync(buffer[..Math.Min(1, buffer.Length)], ct);
  public override int Read(byte[] buffer, int offset, int count) => inner.Read(buffer, offset, Math.Min(count, 1));
  public override ValueTask WriteAsync(ReadOnlyMemory<byte> buffer, CancellationToken ct = default) => inner.WriteAsync(buffer, ct);
  public override void Write(byte[] buffer, int offset, int count) => inner.Write(buffer, offset, count);
  public override void Flush() => inner.Flush();
  public override long Seek(long offset, SeekOrigin origin) => throw new NotSupportedException();
  public override void SetLength(long value) => throw new NotSupportedException();
  protected override void Dispose(bool disposing) { if (disposing) inner.Dispose(); base.Dispose(disposing); }
 }

 internal static byte[] Import() {
  var bytes = new byte[40]; bytes[0] = 1; bytes[1] = 0x11; bytes[2] = 0x80; bytes[3] = 3;
  bytes[8] = (byte)'1'; bytes[9] = (byte)'-'; bytes[10] = (byte)'1'; return bytes;
 }
 internal static byte[] Submit(uint direction, uint endpoint, int length, uint flags, bool setupIn = false, int packets = -1) {
  var bytes = new byte[48];
  Put(bytes, 0, 1); Put(bytes, 4, 123); Put(bytes, 8, 0x10001); Put(bytes, 12, direction);
  Put(bytes, 16, endpoint); Put(bytes, 20, flags); Put(bytes, 24, unchecked((uint)length));
  Put(bytes, 32, unchecked((uint)packets));
  if (endpoint == 0) {
   bytes[40] = setupIn ? (byte)0xa1 : (byte)0x21; bytes[41] = 1; bytes[43] = 3;
   BinaryPrimitives.WriteUInt16LittleEndian(bytes.AsSpan(46, 2), (ushort)length);
  }
  return bytes;
 }
 internal static void Put(byte[] bytes, int offset, uint value) => BinaryPrimitives.WriteUInt32BigEndian(bytes.AsSpan(offset, 4), value);
 static void Check(bool ok, string message) { if (!ok) throw new Exception(message); }

 sealed class ImportDriver(int port) : IUsbIpDriver {
  public TcpClient? Client; public int Cleanups;
  public TaskCompletionSource<byte[]> Received = new(TaskCreationOptions.RunContinuationsAsynchronously);
  public Task CleanupAsync(string bus, CancellationToken ct) { Cleanups++; Client?.Dispose(); Client = null; return Task.CompletedTask; }
  public async Task<int> AttachAsync(string bus, CancellationToken ct) {
   Client = new TcpClient(); await Client.ConnectAsync(IPAddress.Loopback, port, ct);
   var bytes = Import().Concat(Submit(1, 0, 68, 1, true)).ToArray();
   await Client.GetStream().WriteAsync(bytes, ct);
   var reply = new byte[bytes.Length]; await Client.GetStream().ReadExactlyAsync(reply, ct);
   Received.TrySetResult(reply); return 1;
  }
  public Task<bool> IsAttachedAsync(int port, CancellationToken ct) => Task.FromResult(Client != null);
 }
}
