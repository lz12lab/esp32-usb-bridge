using System.Collections.Immutable;
using System.Buffers.Binary;

namespace UsbBridge;

public sealed record UsbIpLatencyStats(long Requests, long Responses, long Errors, long ShortResponses,
 long Cancelled, double MeanRttMs, double P50UpperMs, double P95UpperMs, double MaxRttMs);
public sealed record UsbIpControlCount(string Category, long Requests, long Responses, long Errors);
public sealed record UsbIpLatencyWindow(long SessionId, DateTimeOffset StartedAt, double DurationMs,
 UsbIpLatencyStats Control, UsbIpLatencyStats NonControl, ImmutableArray<UsbIpControlCount> ControlCategories,
 long UnlinkRequests, long UnlinkReplies, long LateSubmitResponses, int PendingAtEnd, double OldestPendingMs);
public sealed record UsbIpLatencySnapshot(long SessionId, bool Observing, string? DisabledReason,
 int PendingRequests, double OldestPendingMs, UsbIpLatencyWindow? CurrentWindow,
 ImmutableArray<UsbIpLatencyWindow> RecentWindows);

// Passive, bounded metadata only. RTT ends when the complete TLS response is read,
// before Windows consumes it; this does not time bank middleware or driver work.
public sealed class UsbIpLatencyDiagnostics {
 const int Capacity = 256, WindowMs = 10000, MaxWindows = 12;
 static readonly double[] Bounds = [1, 2, 5, 10, 20, 50, 100, 250, 500, 1000, 5000];
 static readonly string[] Categories = ["GetDescriptor", "GetReport", "SetReport", "OtherStandard", "OtherClass", "Vendor", "OtherControl"];
 readonly object gate = new();
 readonly TimeProvider clock;
 readonly double millisecondsPerTick;
 readonly Dictionary<uint, Pending> pending = new(Capacity);
 readonly Dictionary<uint, Unlink> unlinks = new(Capacity);
 readonly Dictionary<uint, Retired> retired = new(Capacity);
 readonly Queue<(uint Seq, long Generation)> retiredOrder = new(Capacity);
 readonly Queue<UsbIpLatencyWindow> recent = new(MaxWindows);
 readonly byte[] header = new byte[48];
 long session, lastStamp, retiredGeneration;
 bool observing;
 string? disabledReason = "not-started";
 Window? window;
 int headerBytes, skipBytes;
 ParserStage stage;
 uint responseSeq;
 int responseActual, responseStatus;
 Pending responseRequest;
 bool responseLate;

 public UsbIpLatencyDiagnostics(TimeProvider? clock = null) {
  this.clock = clock ?? TimeProvider.System;
  millisecondsPerTick = 1000.0 / this.clock.TimestampFrequency;
 }
 public void StartSession() {
  lock (gate) {
   try {
    var now = Stamp(); Rotate(now); Archive(now);
    pending.Clear(); unlinks.Clear(); retired.Clear(); retiredOrder.Clear();
    session++; headerBytes = skipBytes = 0; stage = ParserStage.ImportHeader;
    observing = true; disabledReason = null;
   } catch { Disable("observer-fault"); }
  }
 }
 internal void EndSession() {
  lock (gate) {
   if (!observing) return;
   try { var now = Stamp(); Rotate(now); Archive(now); Disable("session-ended"); }
   catch { Disable("observer-fault"); }
  }
 }
 public UsbIpLatencySnapshot Snapshot() {
  lock (gate) {
   var now = lastStamp;
   try { now = Stamp(); Rotate(now); } catch { Disable("observer-fault"); }
   return new(session, observing, disabledReason, pending.Count, Oldest(now),
    window == null ? null : Freeze(window, now), recent.ToImmutableArray());
  }
 }
 internal void Request(ReadOnlySpan<byte> bytes) {
  lock (gate) {
   if (!observing) return;
   try {
    var now = Stamp(); Rotate(now);
    var command = U32(bytes, 0); var seq = U32(bytes, 4);
    if (pending.ContainsKey(seq) || unlinks.ContainsKey(seq)) { Disable("duplicate-request-sequence"); return; }
    if (pending.Count + unlinks.Count >= Capacity) { Disable("pending-capacity"); return; }
    var current = Active(now);
    if (command == 2) {
     var target = U32(bytes, 20);
     var primary = pending.TryGetValue(target, out var request) && request.UnlinkSeq == null;
     if (primary) pending[target] = request with { UnlinkSeq = seq };
     unlinks.Add(seq, new(target, primary)); current.UnlinkRequests++; return;
    }
    if (command != 1) { Disable("unknown-request-command"); return; }
    var category = Category(bytes);
    var entry = new Pending(U32(bytes, 12) == 1, (byte)U32(bytes, 16), (int)U32(bytes, 24), now, category, null);
    pending.Add(seq, entry); retired.Remove(seq);
    var stats = category < 0 ? current.NonControl : current.Control;
    stats.Requests++; if (category >= 0) current.CategoryRequests[category]++;
   } catch { Disable("observer-fault"); }
  }
 }
 internal void Response(ReadOnlySpan<byte> bytes) {
  lock (gate) {
   if (!observing) return;
   try {
    var now = Stamp(); Rotate(now);
    while (bytes.Length > 0 && observing) {
     if (skipBytes > 0) {
      var take = Math.Min(skipBytes, bytes.Length); skipBytes -= take; bytes = bytes[take..];
      if (skipBytes == 0) {
       if (stage == ParserStage.ImportBody) stage = ParserStage.ResponseHeader;
       else { CompleteResponse(now); stage = ParserStage.ResponseHeader; }
      }
      continue;
     }
     var size = stage == ParserStage.ImportHeader ? 8 : 48;
     var copy = Math.Min(size - headerBytes, bytes.Length);
     bytes[..copy].CopyTo(header.AsSpan(headerBytes)); headerBytes += copy; bytes = bytes[copy..];
     if (headerBytes != size) continue;
     headerBytes = 0;
     if (stage == ParserStage.ImportHeader) {
      if (BinaryPrimitives.ReadUInt16BigEndian(header) != 0x0111 ||
          BinaryPrimitives.ReadUInt16BigEndian(header.AsSpan(2)) != 3) { Disable("invalid-import-response"); continue; }
      if (U32(header, 4) != 0) { Disable("import-rejected"); continue; }
      stage = ParserStage.ImportBody; skipBytes = 312; continue;
     }
     var command = U32(header, 0);
     if (command == 4) { CompleteUnlink(U32(header, 4), now); continue; }
     if (command != 3) { Disable("unknown-response-command"); continue; }
     responseSeq = U32(header, 4);
     responseActual = BinaryPrimitives.ReadInt32BigEndian(header.AsSpan(24));
     responseStatus = BinaryPrimitives.ReadInt32BigEndian(header.AsSpan(20));
     var packets = BinaryPrimitives.ReadInt32BigEndian(header.AsSpan(32));
     responseLate = false;
     if (!pending.TryGetValue(responseSeq, out responseRequest)) {
      if (retired.TryGetValue(responseSeq, out var old)) { responseRequest = old.Request; responseLate = true; }
      else { Disable("unknown-submit-sequence"); continue; }
     }
     if (responseActual < 0 || responseActual > responseRequest.Length || packets is < -1 or > 0) {
      Disable("invalid-response-length"); continue;
     }
     // Firmware basic headers can zero direction. Only the request controls the tail.
     skipBytes = responseRequest.In ? responseActual : 0;
     if (skipBytes == 0) CompleteResponse(now);
     else stage = ParserStage.ResponseBody;
    }
   } catch { Disable("observer-fault"); }
  }
 }
 void CompleteResponse(long now) {
  var current = Active(now);
  if (responseLate) { retired.Remove(responseSeq); current.LateSubmitResponses++; return; }
  pending.Remove(responseSeq);
  var stats = responseRequest.Category < 0 ? current.NonControl : current.Control;
  stats.Respond(Elapsed(responseRequest.Since, now), responseStatus != 0,
   responseStatus == 0 && responseRequest.In && responseActual < responseRequest.Length);
  if (responseRequest.Category >= 0) {
   current.CategoryResponses[responseRequest.Category]++;
   if (responseStatus != 0) current.CategoryErrors[responseRequest.Category]++;
  }
 }
 void CompleteUnlink(uint seq, long now) {
  if (!unlinks.Remove(seq, out var unlink)) { Disable("unknown-unlink-sequence"); return; }
  var current = Active(now); current.UnlinkReplies++;
  // ESP32 sends only RET_UNLINK for a cancelled request. A duplicate unlink can
  // return 0 before the first unlink completes: it must not retire the target.
  // Already-completed/unknown targets are normal and need no pending entry.
  if (!unlink.Primary || !pending.Remove(unlink.Target, out var request)) return;
  (request.Category < 0 ? current.NonControl : current.Control).Cancelled++;
  // Keep bounded metadata, never payload, for a raced late RET_SUBMIT.
  var generation = ++retiredGeneration;
  retired[unlink.Target] = new(request, generation); retiredOrder.Enqueue((unlink.Target, generation));
  while (retiredOrder.Count > Capacity) {
   var old = retiredOrder.Dequeue();
   if (retired.TryGetValue(old.Seq, out var value) && value.Generation == old.Generation) retired.Remove(old.Seq);
  }
 }
 long Stamp() => lastStamp = clock.GetTimestamp();
 double Elapsed(long start, long end) => Math.Max(0, (end - start) * millisecondsPerTick);
 double Oldest(long now) => pending.Count == 0 ? 0 : pending.Values.Max(p => Elapsed(p.Since, now));
 Window Active(long now) => window ??= new(session, now, clock.GetUtcNow());
 void Rotate(long now) {
  if (window != null && Elapsed(window.Since, now) >= WindowMs)
   Archive(window.Since + (long)(WindowMs / millisecondsPerTick));
 }
 void Archive(long now) {
  if (window == null) return;
  recent.Enqueue(Freeze(window, now)); window = null;
  while (recent.Count > MaxWindows) recent.Dequeue();
 }
 UsbIpLatencyWindow Freeze(Window value, long now) => new(value.Session, value.Utc, Elapsed(value.Since, now),
  value.Control.Snapshot(), value.NonControl.Snapshot(), Categories.Select((name, i) =>
   new UsbIpControlCount(name, value.CategoryRequests[i], value.CategoryResponses[i], value.CategoryErrors[i])).ToImmutableArray(),
  value.UnlinkRequests, value.UnlinkReplies, value.LateSubmitResponses, pending.Count, Oldest(now));
 void Disable(string reason) {
  observing = false; disabledReason = reason;
  // Freeze before clearing, so disabled diagnostics retain the last pending evidence.
  try { Archive(lastStamp); } catch { window = null; }
  pending.Clear(); unlinks.Clear(); retired.Clear(); retiredOrder.Clear();
  headerBytes = skipBytes = 0;
 }
 static uint U32(ReadOnlySpan<byte> data, int offset) => BinaryPrimitives.ReadUInt32BigEndian(data.Slice(offset, 4));
 static int Category(ReadOnlySpan<byte> data) {
  if (U32(data, 16) != 0) return -1;
  var kind = (data[40] >> 5) & 3; var request = data[41];
  return kind switch { 0 when request == 6 => 0, 1 when request == 1 => 1, 1 when request == 9 => 2,
   0 => 3, 1 => 4, 2 => 5, _ => 6 };
 }
 readonly record struct Pending(bool In, byte Endpoint, int Length, long Since, int Category, uint? UnlinkSeq);
 readonly record struct Unlink(uint Target, bool Primary);
 readonly record struct Retired(Pending Request, long Generation);
 enum ParserStage { ImportHeader, ImportBody, ResponseHeader, ResponseBody }
 sealed class Window(long session, long since, DateTimeOffset utc) {
  public readonly long Session = session, Since = since;
  public readonly DateTimeOffset Utc = utc;
  public readonly Stats Control = new(), NonControl = new();
  public readonly long[] CategoryRequests = new long[Categories.Length], CategoryResponses = new long[Categories.Length], CategoryErrors = new long[Categories.Length];
  public long UnlinkRequests, UnlinkReplies, LateSubmitResponses;
 }
 sealed class Stats {
  public long Requests, Responses, Errors, ShortResponses, Cancelled;
  double sum, max;
  readonly long[] histogram = new long[Bounds.Length + 1];
  public void Respond(double ms, bool error, bool shortResponse) {
   Responses++; if (error) Errors++; if (shortResponse) ShortResponses++;
   sum += ms; max = Math.Max(max, ms);
   var bucket = 0; while (bucket < Bounds.Length && ms > Bounds[bucket]) bucket++;
   histogram[bucket]++;
  }
  double Percentile(double fraction) {
   if (Responses == 0) return 0;
   var target = (long)Math.Ceiling(Responses * fraction); long count = 0;
   for (var i = 0; i < histogram.Length; i++) { count += histogram[i]; if (count >= target) return i < Bounds.Length ? Bounds[i] : max; }
   return max;
  }
  public UsbIpLatencyStats Snapshot() => new(Requests, Responses, Errors, ShortResponses, Cancelled,
   Responses == 0 ? 0 : sum / Responses, Percentile(.5), Percentile(.95), max);
 }
 // This wrapper observes each successful read without buffering or re-chunking it.
 internal Stream Observe(Stream inner) => new ResponseStream(inner, this);
 sealed class ResponseStream(Stream inner, UsbIpLatencyDiagnostics owner) : Stream {
  public override bool CanRead => inner.CanRead; public override bool CanSeek => false; public override bool CanWrite => false;
  public override long Length => throw new NotSupportedException();
  public override long Position { get => throw new NotSupportedException(); set => throw new NotSupportedException(); }
  public override async ValueTask<int> ReadAsync(Memory<byte> buffer, CancellationToken ct = default) {
   var count = await inner.ReadAsync(buffer, ct); owner.Response(buffer.Span[..count]); return count;
  }
  public override int Read(byte[] buffer, int offset, int count) {
   var read = inner.Read(buffer, offset, count); owner.Response(buffer.AsSpan(offset, read)); return read;
  }
  public override void Flush() => throw new NotSupportedException();
  public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();
  public override long Seek(long offset, SeekOrigin origin) => throw new NotSupportedException();
  public override void SetLength(long value) => throw new NotSupportedException();
 }
}
