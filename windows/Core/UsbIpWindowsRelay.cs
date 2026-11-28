using System.Buffers.Binary;

namespace UsbBridge;

// Compatibility for this application's pinned usbip-win2 import connection only.
// Generic authenticated tunnels continue to use Tunnel.RelayAsync unchanged.
public static class UsbIpWindowsRelay {
 // The ESP32 bridge accepts up to one MiB per logical USB request.
 const int MaximumRequestBytes = 1024 * 1024;
 const int ChunkBytes = 16384;
 public static async Task RelayAsync(Stream local, Stream remote, CancellationToken ct, UsbIpLatencyDiagnostics? diagnostics = null) {
  using var stop = CancellationTokenSource.CreateLinkedTokenSource(ct);
  var requests = ForwardRequestsAsync(local, remote, stop.Token, diagnostics);
  // Do not reinterpret device responses: real STALL/error status and short payloads
  // must reach the Windows driver exactly as the server returned them.
  var responses = (diagnostics?.Observe(remote) ?? remote).CopyToAsync(local, 16384, stop.Token);
  var completed = await Task.WhenAny(requests, responses);
  try { await completed; ct.ThrowIfCancellationRequested(); }
  finally {
   stop.Cancel(); local.Dispose(); remote.Dispose();
   try { await Task.WhenAll(requests, responses); }
   catch (Exception e) when (e is IOException or OperationCanceledException or ObjectDisposedException) {}
  }
 }

 static async Task ForwardRequestsAsync(Stream source, Stream destination, CancellationToken ct, UsbIpLatencyDiagnostics? diagnostics) {
  var header = new byte[48];
  var buffer = new byte[48 + ChunkBytes];
  // BridgeSession owns exactly one OP_REQ_IMPORT; no DEVLIST or second import.
  if (!await ReadFrameAsync(source, header.AsMemory(0, 40), ct)) return;
  if (BinaryPrimitives.ReadUInt16BigEndian(header) != 0x0111 ||
      BinaryPrimitives.ReadUInt16BigEndian(header.AsSpan(2)) != 0x8003 || ReadUInt(header, 4) != 0)
   throw new IOException("Invalid USB/IP import request");
  await destination.WriteAsync(header.AsMemory(0, 40), ct);

  while (await ReadFrameAsync(source, header, ct)) {
   var command = ReadUInt(header, 0);
   if (command == 2) { // CMD_UNLINK has no variable-length body.
    diagnostics?.Request(header);
    await destination.WriteAsync(header, ct); continue;
   }
   if (command != 1) throw new IOException("Unsupported USB/IP request command");
   var direction = ReadUInt(header, 12);
   var endpoint = ReadUInt(header, 16);
   var length = BinaryPrimitives.ReadInt32BigEndian(header.AsSpan(24));
   var packets = BinaryPrimitives.ReadInt32BigEndian(header.AsSpan(32));
   if (direction > 1 || endpoint > 15 || length < 0 || length > MaximumRequestBytes || packets < -1)
    throw new IOException("Invalid USB/IP submit request");
   // ESP32 does not support ISO. Close the whole connection before forwarding
   // this header; never mistake its trailing descriptors/data for another command.
   if (packets > 0) throw new IOException("Isochronous USB/IP requests are unsupported");
   var setupIn = (header[40] & 0x80) != 0;
   if (endpoint == 0 && setupIn != (direction == 1))
    throw new IOException("USB/IP control direction disagrees with setup packet");

   if (endpoint == 0 && direction == 1 && setupIn) {
    // Upstream usbip-win2 c001d4f fixes incorrect SHORT_NOT_OK on control IN.
    // https://github.com/vadimgrn/usbip-win2/commit/c001d4f
    // Only normalize that request flag. Bulk/interrupt flags retain their meaning.
    BinaryPrimitives.WriteUInt32BigEndian(header.AsSpan(20), ReadUInt(header, 20) & ~1u);
   }
   if (direction == 0 && length > 0) {
    // Send small OUT requests (including HID SET_REPORT) in one TLS write.
    // A fixed first chunk also keeps large requests bounded without scanning data.
    var first = Math.Min(length, ChunkBytes);
    header.CopyTo(buffer, 0);
    await source.ReadExactlyAsync(buffer.AsMemory(48, first), ct);
    diagnostics?.Request(header);
    await destination.WriteAsync(buffer.AsMemory(0, 48 + first), ct);
    var remaining = length - first;
    while (remaining > 0) {
     var count = Math.Min(remaining, ChunkBytes);
     await source.ReadExactlyAsync(buffer.AsMemory(0, count), ct);
     await destination.WriteAsync(buffer.AsMemory(0, count), ct);
     remaining -= count;
    }
   } else { diagnostics?.Request(header); await destination.WriteAsync(header, ct); }
  }
 }

 static uint ReadUInt(byte[] bytes, int offset) => BinaryPrimitives.ReadUInt32BigEndian(bytes.AsSpan(offset, 4));
 static async Task<bool> ReadFrameAsync(Stream source, Memory<byte> frame, CancellationToken ct) {
  // EOF between frames is normal; a partial header is a truncated request.
  var first = await source.ReadAsync(frame[..1], ct);
  if (first == 0) return false;
  await source.ReadExactlyAsync(frame[1..], ct);
  return true;
 }
}
