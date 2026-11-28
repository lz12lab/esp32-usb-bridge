"""Host boundary tests: exact firmware tunnel, OpenSSL TLS, real TCP backend."""
import json
import os
import pathlib
import queue
import select
import socket
import ssl
import subprocess
import sys
import threading
import time
import unittest

TOKEN = b'fedcba9876543210' * 2 + b'0123456789abcdef' * 2
BINARY, CERT, KEY = sys.argv[1:4]
del sys.argv[1:4]


def exact(sock, count):
    result = bytearray()
    while len(result) < count:
        chunk = sock.recv(count - len(result))
        if not chunk:
            raise AssertionError('premature EOF')
        result.extend(chunk)
    return bytes(result)


class TunnelTests(unittest.TestCase):
    def setUp(self):
        self.listener = socket.socket()
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.listener.bind(('127.0.0.1', 3240))
        self.listener.listen(8)
        self.listener.settimeout(2)
        self.clients = []
        self.backends = []
        self.proc = subprocess.Popen([BINARY, CERT, KEY], stdout=subprocess.PIPE, stdin=subprocess.PIPE, text=True)
        self.lines = queue.Queue()
        self.reader = threading.Thread(target=lambda: [self.lines.put(line.strip()) for line in self.proc.stdout], daemon=True)
        self.reader.start()
        self.assertEqual(self.lines.get(timeout=5), 'READY')
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        self.ctx.check_hostname = False
        self.ctx.verify_mode = ssl.CERT_NONE

    def tearDown(self):
        for s in self.clients + self.backends:
            s.close()
        self.listener.close()
        self.proc.terminate()
        self.proc.wait(timeout=5)
        self.reader.join(2)
        self.proc.stdout.close()
        self.proc.stdin.close()

    def connect(self, preamble=b'UBR1' + TOKEN):
        s = self.ctx.wrap_socket(socket.create_connection(('127.0.0.1', 3241)), server_hostname='localhost')
        s.settimeout(5)
        self.clients.append(s)
        if preamble is not None:
            s.sendall(preamble)
        return s

    def backend(self):
        s, _ = self.listener.accept()
        s.settimeout(10)
        self.backends.append(s)
        return s

    def no_backend(self):
        self.assertFalse(select.select([self.listener], [], [], 0.1)[0], 'backend connected before authentication')

    def marker(self, prefix):
        deadline = time.monotonic()+5
        while time.monotonic()<deadline:
            line=self.lines.get(timeout=max(.01,deadline-time.monotonic()))
            if line.startswith(prefix): return line
        raise AssertionError('Missing marker: '+prefix)

    def button(self):
        self.proc.stdin.write('SHORT\n');self.proc.stdin.flush()
        self.marker('BUTTON_ACK')

    def enrollment(self):
        s=self.connect(None)
        nonce=os.urandom(32)
        s.sendall(b'UBP2'+nonce)
        self.assertEqual(exact(s,4),b'WAIT')
        self.assertEqual(exact(s,32),nonce)
        self.marker('PAIR_PENDING')
        self.no_backend()
        return s

    def test_accepted_tls_socket_disables_nagle_before_handshake(self):
        s = self.connect()
        self.assertEqual(self.marker('TLS_NODELAY='), 'TLS_NODELAY=1')
        self.assertEqual(exact(s, 4), b'OKAY')
        self.backend()

    def stats(self):
        self.proc.stdin.write('STATS\n'); self.proc.stdin.flush()
        value = self.marker('STATS=')[6:]
        return value if value == 'busy' else json.loads(value)

    def test_latency_counts_only_usb_buffers_and_consume_resets(self):
        s = self.connect()
        self.assertEqual(exact(s, 4), b'OKAY')
        b = self.backend()
        self.assertEqual(self.stats()['tls_to_local']['count'], 0)
        s.sendall(b'upstream')
        self.assertEqual(exact(b, 8), b'upstream')
        b.sendall(b'downstream')
        self.assertEqual(exact(s, 10), b'downstream')
        # Session deletion follows recording, avoiding a collector/last-write race.
        s.close(); self.marker('TLS_WANT_WRITE=')
        stats = self.stats()
        for name, size in [('tls_to_local', 8), ('local_to_tls', 10)]:
            self.assertGreater(stats[name]['count'], 0)
            self.assertEqual(stats[name]['bytes'], size)
            self.assertEqual(stats[name]['errors'], 0)
            self.assertGreaterEqual(stats[name]['total_us'], stats[name]['max_us'])
        self.assertTrue(all(value == 0 for group in self.stats().values() for value in group.values()))

    def test_pairing_is_not_usb_latency(self):
        s = self.enrollment()
        s.close(); self.marker('TLS_WANT_WRITE=')
        self.assertTrue(all(value == 0 for group in self.stats().values() for value in group.values()))

    def control(self, command, marker):
        self.proc.stdin.write(command + '\n'); self.proc.stdin.flush()
        return self.marker(marker)

    def test_latency_spans_partial_writes_and_retries_without_changing_bytes(self):
        s = self.connect(); self.assertEqual(exact(s, 4), b'OKAY'); b = self.backend()
        self.control('PARTIAL', 'MODE_ACK')
        payload = b'partial write byte preservation'
        s.sendall(payload); self.assertEqual(exact(b, len(payload)), payload)
        b.sendall(payload[::-1]); self.assertEqual(exact(s, len(payload)), payload[::-1])
        s.close(); self.marker('TLS_WANT_WRITE=')
        for stats in self.stats().values():
            self.assertEqual(stats['bytes'], len(payload))
            self.assertGreater(stats['write_retry'], 0)
            self.assertEqual(stats['errors'], 0)
            # Fixed source-read start includes several unchanged 2ms loop waits.
            self.assertGreaterEqual(stats['max_us'], 6000)

    def test_latency_aborted_tls_buffer_is_error_and_inflight_not_consumed(self):
        s = self.connect(); self.assertEqual(exact(s, 4), b'OKAY'); b = self.backend()
        self.control('BLOCK_TLS', 'MODE_ACK')
        b.sendall(b'unaccepted'); self.marker('TLS_TEST_BLOCKED')
        self.assertEqual(self.stats()['local_to_tls']['count'], 0)
        s.close(); self.marker('TLS_WANT_WRITE=')
        stats = self.stats()['local_to_tls']
        self.assertEqual(stats['count'], 1); self.assertEqual(stats['errors'], 1)
        self.assertEqual(stats['bytes'], 0); self.assertGreater(stats['write_retry'], 0)

    def test_latency_aborted_local_buffer_is_error(self):
        s = self.connect(); self.assertEqual(exact(s, 4), b'OKAY'); b = self.backend()
        self.control('BLOCK_LOCAL', 'MODE_ACK')
        s.sendall(b'unaccepted'); self.marker('LOCAL_TEST_BLOCKED')
        b.close(); self.marker('TLS_WANT_WRITE=')
        stats = self.stats()['tls_to_local']
        self.assertEqual(stats['count'], 1); self.assertEqual(stats['errors'], 1)
        self.assertEqual(stats['bytes'], 0); self.assertGreater(stats['write_retry'], 0)

    def test_latency_busy_lock_drops_samples_without_changing_bytes(self):
        s = self.connect(); self.assertEqual(exact(s, 4), b'OKAY'); b = self.backend()
        self.assertEqual(self.control('HOLD_STATS', 'STATS_LOCK'), 'STATS_LOCKED')
        self.assertEqual(self.stats(), 'busy')
        s.sendall(b'up'); self.assertEqual(exact(b, 2), b'up')
        b.sendall(b'down'); self.assertEqual(exact(s, 4), b'down')
        # End the session while held to ensure all completion samples have run.
        s.close(); self.marker('TLS_WANT_WRITE=')
        self.control('RELEASE_STATS', 'STATS_UNLOCKED')
        for stats in self.stats().values():
            self.assertEqual(stats['count'], 0)
            self.assertGreater(stats['lost'], 0)

    def test_pairing_requires_button_then_returns_credentials(self):
        s=self.enrollment()
        s.settimeout(.15)
        with self.assertRaises(TimeoutError):s.recv(1)
        s.settimeout(5)
        self.button()
        self.assertEqual(exact(s,68),b'OKAY'+TOKEN)
        self.no_backend()

    def test_pairing_only_one_request_and_one_confirmation(self):
        first=self.enrollment()
        other=self.connect(b'UBP2'+os.urandom(32))
        self.assertEqual(exact(other,4),b'BUSY');other.close()
        self.button();self.assertEqual(exact(first,68),b'OKAY'+TOKEN);first.close()
        second=self.enrollment();second.settimeout(.15)
        with self.assertRaises(TimeoutError):second.recv(1)
        self.no_backend()

    def test_pairing_disconnect_cancels_request(self):
        first=self.enrollment();first.close();self.marker('TLS_WANT_WRITE=')
        self.button()  # No pending request; cannot pre-authorize the next one.
        second=self.enrollment();second.settimeout(.15)
        with self.assertRaises(TimeoutError):second.recv(1)
        second.settimeout(5);self.button();self.assertEqual(exact(second,68),b'OKAY'+TOKEN)

    def test_pairing_deadline_rejects_late_button(self):
        s=self.enrollment()
        self.proc.stdin.write('ADVANCE\n');self.proc.stdin.flush()
        self.assertEqual(exact(s,4),b'TIME')
        self.button();self.assertEqual(s.recv(1),b'')
        self.no_backend()

    def test_old_pairing_code_protocol_disabled(self):
        s=self.connect(b'UBP1'+os.urandom(32))
        self.assertEqual(exact(s,4),b'FAIL');self.no_backend()

    def test_pairing_capacity_during_two_usb_sessions(self):
        usb=[]
        for _ in range(2):
            stream=self.connect();self.assertEqual(exact(stream,4),b'OKAY');usb.append((stream,self.backend()))
        pending=self.enrollment();self.button();self.assertEqual(exact(pending,68),b'OKAY'+TOKEN)
        pending.close();self.marker('TLS_WANT_WRITE=')
        excess=self.connect();self.assertEqual(exact(excess,4),b'BUSY');self.no_backend()
        for stream,backend in usb:
            stream.sendall(b'active');self.assertEqual(exact(backend,6),b'active')

    def test_discovery_echoes_nonce_identifier_and_no_credentials(self):
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as udp:
            udp.settimeout(2);nonce=os.urandom(16)
            udp.sendto(b'UBD1'+nonce,('127.0.0.1',3242))
            response,peer=udp.recvfrom(512);data=json.loads(response)
            self.assertEqual(peer[1],3242)
            self.assertEqual(data,dict(protocol='LZ12-USB-BRIDGE/1',nonce=nonce.hex(),id='020000000001',name='Lz12-USB-BRG-000001',port=3241,state='ready'))
            udp.sendto(b'UBD1'+nonce+b'extra',('127.0.0.1',3242));udp.settimeout(.15)
            with self.assertRaises(TimeoutError):udp.recvfrom(512)
        self.no_backend()

    @unittest.skipUnless(os.environ.get('DOTNET'), 'DOTNET required for cross-language enrollment')
    def test_windows_client_pairs_with_firmware(self):
        project=pathlib.Path(__file__).resolve().parents[2]/'windows/Tests'
        peer=subprocess.Popen([os.environ['DOTNET'],'run','--project',str(project),'-c','Release','--no-restore','--','--pair-host-test'],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
        messages=queue.Queue()
        reader=threading.Thread(target=lambda:[messages.put(line) for line in peer.stdout],daemon=True);reader.start()
        try:
            deadline=time.monotonic()+45;output=[]
            while time.monotonic()<deadline:
                line=messages.get(timeout=max(.01,deadline-time.monotonic()));output.append(line)
                if 'WAIT:' in line:break
            else:self.fail('Client did not request button')
            self.marker('PAIR_PENDING');self.button()
            self.assertEqual(peer.wait(timeout=10),0)
            reader.join(2)
            while not messages.empty():output.append(messages.get_nowait())
            self.assertIn('interoperability passed',''.join(output))
            self.no_backend()
        finally:
            if peer.poll() is None:peer.kill();peer.wait()
            reader.join(2);peer.stdout.close()

    def test_fragmented_auth_and_no_preauth_backend(self):
        s = self.connect(None)
        self.no_backend()
        preamble = b'UBR1' + TOKEN
        for chunk in (preamble[:1], preamble[1:3], preamble[3:20], preamble[20:67]):
            s.sendall(chunk)
            self.no_backend()
        s.sendall(preamble[67:])
        self.assertEqual(exact(s, 4), b'OKAY')
        b = self.backend()
        s.sendall(b'\x00\xffusbip')
        self.assertEqual(exact(b, 7), b'\x00\xffusbip')

    def test_rejects_wrong_token(self):
        s = self.connect(b'UBR1' + b'f' * 64)
        self.assertEqual(exact(s, 4), b'FAIL')
        self.no_backend()
        self.assertEqual(s.recv(1), b'')

    def test_rejects_wrong_version(self):
        s = self.connect(b'UBR2' + TOKEN)
        self.assertEqual(exact(s, 4), b'FAIL')
        self.no_backend()

    def test_remote_close_releases_backend_and_slot(self):
        s = self.connect()
        self.assertEqual(exact(s, 4), b'OKAY')
        b = self.backend()
        s.close()
        self.assertEqual(b.recv(1), b'')
        # Repeat enough to prove slots are returned, not merely the second slot used.
        for _ in range(3):
            s = self.connect()
            self.assertEqual(exact(s, 4), b'OKAY')
            b = self.backend()
            s.close()
            self.assertEqual(b.recv(1), b'')

    def test_usbip_tcp_echo_backend(self):
        s = self.connect()
        self.assertEqual(exact(s, 4), b'OKAY')
        b = self.backend()
        payload = bytes(range(256)) * 257
        failures = queue.Queue()
        def echo():
            try:
                remaining = len(payload)
                while remaining:
                    chunk = b.recv(min(4096, remaining))
                    if not chunk:
                        raise AssertionError('echo backend premature EOF')
                    b.sendall(chunk)
                    remaining -= len(chunk)
            except BaseException as error:
                failures.put(error)
        worker = threading.Thread(target=echo, daemon=True)
        worker.start()
        s.sendall(payload)
        self.assertEqual(exact(s, len(payload)), payload)
        worker.join(5)
        self.assertFalse(worker.is_alive())
        if not failures.empty():
            raise failures.get()
        b.close()
        self.assertEqual(s.recv(1), b'')

    def test_two_simultaneous_sessions(self):
        pairs = []
        for _ in range(2):
            s = self.connect()
            self.assertEqual(exact(s, 4), b'OKAY')
            pairs.append((s, self.backend()))
        for i, (s, b) in enumerate(pairs):
            payload = bytes([i, 255, 0]) * 10000
            s.sendall(payload)
            self.assertEqual(exact(b, len(payload)), payload)
            b.sendall(payload[::-1])
            self.assertEqual(exact(s, len(payload)), payload[::-1])

    def test_idle_beyond_stalled_write_deadline(self):
        s = self.connect()
        self.assertEqual(exact(s, 4), b'OKAY')
        b = self.backend()
        time.sleep(31)
        s.sendall(b'still alive')
        self.assertEqual(exact(b, 11), b'still alive')
        b.sendall(b'yes')
        self.assertEqual(exact(s, 3), b'yes')

    def test_large_full_duplex_with_backpressure(self):
        s = self.connect()
        self.assertEqual(exact(s, 4), b'OKAY')
        b = self.backend()
        # Independent binary streams in both directions; backend deliberately
        # does not read for one second while sending, filling local TCP queues.
        upstream = os.urandom(2 * 1024 * 1024)
        downstream = os.urandom(2 * 1024 * 1024)
        failures = queue.Queue()
        def backend_work():
            try:
                b.setblocking(False)
                sent, received = 0, bytearray()
                start = time.monotonic()
                while sent < len(downstream) or len(received) < len(upstream):
                    if time.monotonic() - start > 25:
                        raise AssertionError('backend stalled')
                    if sent < len(downstream):
                        try:
                            sent += b.send(downstream[sent:sent+65536])
                        except BlockingIOError:
                            pass
                    if time.monotonic() - start > 1:
                        try:
                            chunk = b.recv(65536)
                            if not chunk:
                                raise AssertionError('backend premature EOF')
                            received.extend(chunk)
                        except BlockingIOError:
                            pass
                    time.sleep(0.001)
                self.assertEqual(received, upstream)
            except BaseException as error:
                failures.put(error)
        worker = threading.Thread(target=backend_work, daemon=True)
        worker.start()
        s.setblocking(False)
        sent, received = 0, bytearray()
        start = time.monotonic()
        while sent < len(upstream) or len(received) < len(downstream):
            self.assertLess(time.monotonic() - start, 25, 'TLS relay stalled')
            if sent < len(upstream):
                try:
                    sent += s.send(upstream[sent:sent+16384])
                except (ssl.SSLWantReadError, ssl.SSLWantWriteError):
                    pass
            # Delay receiving as well, forcing backpressure toward TLS.
            if time.monotonic() - start > 1:
                try:
                    chunk = s.recv(65536)
                    self.assertTrue(chunk, 'TLS premature EOF')
                    received.extend(chunk)
                except (ssl.SSLWantReadError, ssl.SSLWantWriteError):
                    pass
            time.sleep(0.001)
        worker.join(5)
        self.assertFalse(worker.is_alive())
        if not failures.empty():
            raise failures.get()
        self.assertEqual(received, downstream)
        s.close()
        metrics = self.marker('TLS_WANT_WRITE=')
        self.assertTrue(metrics.startswith('TLS_WANT_WRITE='), metrics)
        self.assertGreater(int(metrics.split('=')[1]), 0, 'test did not exercise TLS write backpressure')


if __name__ == '__main__':
    unittest.main(verbosity=2)
