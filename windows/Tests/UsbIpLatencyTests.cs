using System.Buffers.Binary;
using System.Collections.Immutable;
using System.Text.Json;
using UsbBridge;
using static UsbIpRelayTests;

static class UsbIpLatencyTests {
 public static async Task CompleteResponsesAndDirection() {
  var clock = new FakeClock(); var diagnostics = new UsbIpLatencyDiagnostics(clock); diagnostics.StartSession();
  await using var relay = await Loopback.Create(diagnostics: diagnostics);
  await ImportExchange(relay);
  var request = Submit(1, 0, 68, 1, true);
  new byte[] { 0x48, 0x49, 0x44, 0x45 }.CopyTo(request, 42); // Synthetic wValue/wIndex, never retained.
  await Forward(relay, request);
  clock.Advance(25);
  var reply = Reply(123, 24, 0, direction: 0); // Firmware zeroes basic direction; use the original request.
  var privateMarker = System.Text.Encoding.ASCII.GetBytes("SYNTHETIC_PRIVATE_BYTES"); privateMarker.CopyTo(reply, 48);
  await Reverse(relay, reply[..48]);
  Check((diagnostics.Snapshot().CurrentWindow?.Control.Responses ?? 0) == 0, "counted a response before all payload arrived");
  clock.Advance(5); await Reverse(relay, reply[48..]);
  var snapshot = diagnostics.Snapshot();
  Check(snapshot.CurrentWindow?.Control.Responses == 1, "passive diagnostics missed a complete short control response");
  Check(snapshot.CurrentWindow!.Control.ShortResponses == 1 && snapshot.CurrentWindow.Control.Errors == 0,
   "legal short control response classified incorrectly");
  Check(snapshot.CurrentWindow.Control.MeanRttMs == 30 && snapshot.PendingRequests == 0, "RTT or pending lifecycle incorrect");

  request = Submit(0, 1, 31, 0); Put(request, 4, 124); await Forward(relay, request.Concat(new byte[31]).ToArray());
  clock.Advance(12); await Reverse(relay, Reply(124, 31, 0, direction: 1, payload: false));
  request = Submit(1, 0, 68, 1, true); Put(request, 4, 125); await Forward(relay, request);
  clock.Advance(7); await Reverse(relay, Reply(125, 0, -32));
  snapshot = diagnostics.Snapshot();
  Check(snapshot.Observing && snapshot.PendingRequests == 0 && snapshot.CurrentWindow?.NonControl.Responses == 1,
   "OUT actual_length was mistaken for a response payload");
  Check(snapshot.CurrentWindow!.Control.Errors == 1 && snapshot.CurrentWindow.Control.Responses == 2,
   "real STALL was not counted");
  var json = JsonSerializer.Serialize(snapshot);
  Check(!json.Contains("SYNTHETIC_PRIVATE_BYTES") && !json.Contains(Convert.ToBase64String(privateMarker)) &&
   !json.Contains(Convert.ToHexString(privateMarker)) && !json.Contains("HIDE"), "request values or response data leaked into summary");
 }

 public static async Task VariableControlAndLargeResponses() {
  var clock = new FakeClock(); var diagnostics = new UsbIpLatencyDiagnostics(clock); diagnostics.StartSession();
  await using var relay = await Loopback.Create(diagnostics: diagnostics); await ImportExchange(relay);
  var responses = new List<byte>(); uint seq = 100;
  foreach (var length in new[] { 120, 240 }) {
   var request = Submit(1, 0, length, 1, true); Put(request, 4, seq);
   await Forward(relay, request); responses.AddRange(Reply(seq++, length, 0));
   request = Submit(0, 0, length, 0); Put(request, 4, seq); request[41] = 9;
   await Forward(relay, request.Concat(Enumerable.Repeat((byte)0x5a, length)).ToArray());
   responses.AddRange(Reply(seq++, length, 0, payload: false));
  }
  var largeRequest = Submit(1, 1, 65536, 1); Put(largeRequest, 4, seq); await Forward(relay, largeRequest);
  var largeReply = Reply(seq++, 65536, 0);
  Reply(999999, 0, -32).CopyTo(largeReply, 48 + 16370); // Crosses an observer read boundary; still payload.
  responses.AddRange(largeReply);
  var lastRequest = Submit(1, 0, 7, 1, true); Put(lastRequest, 4, seq); await Forward(relay, lastRequest);
  responses.AddRange(Reply(seq, 3, 0)); // Immediately follows the large payload.
  clock.Advance(9);
  var bytes = responses.ToArray(); var sizes = new[] { 1, 13, 37, 4093, 8192 }; var offset = 0; var part = 0;
  while (offset < bytes.Length) {
   var count = Math.Min(bytes.Length - offset, sizes[part++ % sizes.Length]);
   await Reverse(relay, bytes[offset..(offset + count)]); offset += count;
  }
  var snapshot = diagnostics.Snapshot();
  Check(snapshot.Observing && snapshot.PendingRequests == 0 && snapshot.CurrentWindow?.Control.Responses == 5 &&
   snapshot.CurrentWindow.NonControl.Responses == 1 && snapshot.CurrentWindow.Control.ShortResponses == 1,
   "120/240-byte control or 64KiB response broke passive observer frame alignment");
 }

 public static async Task UnlinkRaces() {
  var diagnostics = new UsbIpLatencyDiagnostics(new FakeClock()); diagnostics.StartSession();
  await using var relay = await Loopback.Create(diagnostics: diagnostics); await ImportExchange(relay);
  async Task SubmitId(uint seq) { var r = Submit(1, 0, 68, 1, true); Put(r, 4, seq); await Forward(relay, r); }
  await SubmitId(10); await Forward(relay, UnlinkRequest(11, 10));
  await Reverse(relay, Reply(10, 24, 0)); await Reverse(relay, UnlinkReply(11, 0));
  Check(diagnostics.Snapshot().Observing && diagnostics.Snapshot().PendingRequests == 0,
   "completed SUBMIT followed by unlink reply lost observer framing");
  await SubmitId(12); await Forward(relay, UnlinkRequest(13, 12));
  await Reverse(relay, UnlinkReply(13, -104));
  Check(diagnostics.Snapshot().PendingRequests == 0, "cancelled URB permanently occupies pending capacity");
  await Reverse(relay, Reply(12, 24, 0)); // Full late response must use cancelled-request direction metadata.
  Check(diagnostics.Snapshot().CurrentWindow?.LateSubmitResponses == 1, "late cancelled response was not observed safely");
  await Forward(relay, UnlinkRequest(14, 999)); await Reverse(relay, UnlinkReply(14, 0));
  Check(diagnostics.Snapshot().Observing, "unknown unlink target is a normal race, not an observer failure");
  await SubmitId(20); await Forward(relay, UnlinkRequest(21, 20)); await Forward(relay, UnlinkRequest(22, 20));
  await Reverse(relay, UnlinkReply(22, 0));
  Check(diagnostics.Snapshot().PendingRequests == 1, "duplicate unlink reply retired the first unlink's live target");
  await Reverse(relay, UnlinkReply(21, -104));
  var snapshot = diagnostics.Snapshot();
  Check(snapshot.Observing && snapshot.PendingRequests == 0 && snapshot.CurrentWindow?.Control.Cancelled == 2,
   "unlink completion counters/lifecycle incorrect");
 }

 public static async Task ObserverFailuresNeverChangeTraffic() {
  foreach (var kind in new[] { "unknown-command", "unknown-submit", "invalid-length", "iso", "clock-fault", "capacity" }) {
   var clock = new FakeClock(); var diagnostics = new UsbIpLatencyDiagnostics(clock); diagnostics.StartSession();
   await using var relay = await Loopback.Create(diagnostics: diagnostics); await ImportExchange(relay);
   var request = Submit(1, 0, 68, 1, true); await Forward(relay, request);
   if (kind == "capacity") {
    for (uint seq = 1000; seq < 1256; seq++) { request = Submit(1, 0, 68, 1, true); Put(request, 4, seq); await Forward(relay, request); }
   } else {
    var response = Reply(123, 0, 0);
    if (kind == "unknown-command") Put(response, 0, 99);
    if (kind == "unknown-submit") Put(response, 4, 999);
    if (kind == "invalid-length") Put(response, 24, 69);
    if (kind == "iso") Put(response, 32, 1);
    if (kind == "clock-fault") clock.Throw = true;
    await Reverse(relay, response.Concat(new byte[] { 3, 9, 27, 81 }).ToArray());
    clock.Throw = false;
   }
   var snapshot = diagnostics.Snapshot();
   Check(!snapshot.Observing && snapshot.DisabledReason != null && snapshot.PendingRequests == 0,
    "observer did not disable after " + kind);
   Check(!snapshot.DisabledReason!.Contains("synthetic-secret"), "exception detail leaked into diagnostics");
   // Neither direction is blocked or changed after the observer stops.
   await Forward(relay, Submit(1, 0, 68, 1, true));
   await Reverse(relay, new byte[] { 0xde, 0xad, 0xbe, 0xef });
  }
  var rejected = new UsbIpLatencyDiagnostics(); rejected.StartSession();
  await using var importFailure = await Loopback.Create(diagnostics: rejected);
  await Forward(importFailure, Import());
  await Reverse(importFailure, new byte[] { 1, 0x11, 0, 3, 0, 0, 0, 1 });
  Check(rejected.Snapshot().DisabledReason == "import-rejected", "8-byte rejected import waited for nonexistent descriptors");
 }

 public static async Task BoundedWindowsPendingAndReconnect() {
  var clock = new FakeClock(); var diagnostics = new UsbIpLatencyDiagnostics(clock); diagnostics.StartSession();
  UsbIpLatencySnapshot beforeIdle;
  await using (var relay = await Loopback.Create(diagnostics: diagnostics)) {
   await ImportExchange(relay);
   await Forward(relay, Submit(1, 0, 68, 1, true));
   var immutable = diagnostics.Snapshot();
   clock.Advance(11111); var waiting = diagnostics.Snapshot();
   Check(waiting.PendingRequests == 1 && waiting.OldestPendingMs == 11111 && waiting.CurrentWindow == null,
    "idle outstanding transfer was not visible without inventing activity");
   Check(waiting.RecentWindows.Length == 1 && waiting.RecentWindows[0].OldestPendingMs == 10000,
    "completed 10-second window did not retain pending evidence");
   clock.Advance(1); await Reverse(relay, Reply(123, 24, 0));
   Check(immutable.CurrentWindow!.Control.Responses == 0, "snapshot changed after its creation");
   Check(diagnostics.Snapshot().CurrentWindow!.Control.MaxRttMs == 11112, "long wait missing from RTT stats");
   for (uint i = 1; i <= 14; i++) {
    clock.Advance(10001);
    var request = Submit(1, 0, 68, 1, true); Put(request, 4, i); await Forward(relay, request);
    clock.Advance(2); await Reverse(relay, Reply(i, 18, 0));
   }
   clock.Advance(10001); beforeIdle = diagnostics.Snapshot();
   Check(beforeIdle.RecentWindows.Length == 12 && beforeIdle.CurrentWindow == null, "history is not bounded to 12 activity windows");
   clock.Advance(3600000); var idle = diagnostics.Snapshot();
   Check(idle.RecentWindows.SequenceEqual(beforeIdle.RecentWindows), "idle windows overwrote the last business activity");
   var json = JsonSerializer.Serialize(idle);
   Check(System.Text.Encoding.UTF8.GetByteCount(json) < 32768, "diagnostic JSON exceeds its IPC budget");
   Console.WriteLine($"  passive diagnostics JSON: {System.Text.Encoding.UTF8.GetByteCount(json)} bytes for 12 windows");
   await Forward(relay, Submit(1, 0, 68, 1, true));
   Check(diagnostics.Snapshot().PendingRequests == 1, "expected outstanding request before reconnect");
  }
  diagnostics.StartSession();
  Check(diagnostics.Snapshot().SessionId == 2 && diagnostics.Snapshot().PendingRequests == 0,
   "reconnect retained a previous connection's pending sequence");
  await using var next = await Loopback.Create(diagnostics: diagnostics); await ImportExchange(next);
  await Forward(next, Submit(1, 0, 68, 1, true)); clock.Advance(4); await Reverse(next, Reply(123, 24, 0));
  var current = diagnostics.Snapshot();
  Check(current.Observing && current.CurrentWindow?.SessionId == 2 && current.CurrentWindow.Control.MeanRttMs == 4,
   "new session did not reset its import parser or time origin");
  Check(current.RecentWindows.Any(w => w.SessionId == 1), "reconnect lost bounded previous business evidence");
 }

 static byte[] UnlinkRequest(uint seq, uint target) { var data = new byte[48]; Put(data, 0, 2); Put(data, 4, seq); Put(data, 20, target); return data; }
 static byte[] UnlinkReply(uint seq, int status) { var data = new byte[48]; Put(data, 0, 4); Put(data, 4, seq); Put(data, 20, unchecked((uint)status)); return data; }

 static async Task ImportExchange(Loopback relay) {
  await Forward(relay, Import());
  var response = new byte[320]; response[0] = 1; response[1] = 0x11; response[3] = 3;
  // Deliberately put command-shaped bytes into the descriptor; these must be skipped.
  Reply(500, 0, 0).CopyTo(response, 100);
  foreach (var part in new[] { response[..3], response[3..8], response[8..319], response[319..] }) await Reverse(relay, part);
 }
 static async Task Forward(Loopback relay, byte[] bytes) {
  await relay.Driver.WriteAsync(bytes, relay.Stop.Token);
  var received = new byte[bytes.Length]; await relay.Server.ReadExactlyAsync(received, relay.Stop.Token);
 }
 static async Task Reverse(Loopback relay, byte[] bytes) {
  await relay.Server.WriteAsync(bytes, relay.Stop.Token);
  var received = new byte[bytes.Length]; await relay.Driver.ReadExactlyAsync(received, relay.Stop.Token);
  Check(received.SequenceEqual(bytes), "passive observer changed response bytes");
 }
 static byte[] Reply(uint seq, int actual, int status, uint direction = 0, bool payload = true) {
  var bytes = new byte[48 + (payload ? actual : 0)]; Put(bytes, 0, 3); Put(bytes, 4, seq);
  Put(bytes, 12, direction); Put(bytes, 20, unchecked((uint)status)); Put(bytes, 24, (uint)actual);
  for (var i = 48; i < bytes.Length; i++) bytes[i] = 0xa5;
  return bytes;
 }
 static void Check(bool ok, string message) { if (!ok) throw new Exception(message); }
 sealed class FakeClock : TimeProvider {
  long now;
  public bool Throw;
  public override long TimestampFrequency => 1000;
  public override long GetTimestamp() => Throw ? throw new InvalidOperationException("synthetic-secret must not be logged") : Interlocked.Read(ref now);
  public override DateTimeOffset GetUtcNow() => DateTimeOffset.UnixEpoch.AddMilliseconds(GetTimestamp());
  public void Advance(long milliseconds) => Interlocked.Add(ref now, milliseconds);
 }
}
