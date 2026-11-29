# Third-party sources

Vendored firmware source, retrieved 2026-11-27:

| Component | Source revision | License |
|---|---|---|
| ESP32 USB/IP adapter | yunsmall/usbipdcpp_esp32 b63f1a1c4e881590fd2985d26ee3fdcd678e938d | Apache-2.0, components/usbipdcpp/LICENSE-ESP32 |
| usbipdcpp | yunsmall/usbipdcpp 00f4509f7ae741cc26d4bbd8e6e5ed6fd3b8f7bc | LGPL-3.0, components/usbipdcpp/usbipdcpp/LICENSE |
| MicroLink, patched | Garionhk/esp32s3-tailscale-exit-node 3ddda887f7c4bb26b5cb67998ec64f7474f605a7 (upstream 216da3300f0493b0860247d43f7af5ce29df63a5) | MIT and notices, components/microlink/LICENSE |
| wireguard-lwip, patched | Same reference revision | components/wireguard_lwip/LICENSE |

Paths are relative to firmware/. Only licensed components were imported from the Tailscale reference; its unlicensed main/ application was not copied. The application's configuration, USB/TLS integration, and Windows client are implemented separately.

MicroLink is an independent community implementation, not an official Tailscale client. Preserve all license and copyright files when redistributing source or binaries. ESP-IDF managed dependencies and exact resolved versions are recorded by dependencies.lock when built.

Local changes to vendored USB/IP adapter: transfer allocation ceiling initially reduced from 2 MiB to 16 KiB for S3 DMA capacity. Version 0.3.3 separates logical bulk requests (up to 1 MiB) from physical DMA chunks (up to 16 KiB). Additional reviewed changes are recorded in docs/CHANGELOG.md.

Further local modifications:
- USB DMA allocations reserve a 48 KiB budget before allocation; up to 16 outstanding logical requests. Large bulk requests use at most 2 MiB total PSRAM staging, endpoint FIFO ordering, and bounded DMA chunks with final aggregation and cancellation handling. Control/interrupt requests remain capped at 16 KiB; isochronous requests rejected.
- Removed unused direct sock_utils build dependency (still resolved privately by ASIO).
- MicroLink unprotected configuration HTTP server disabled; key material persisted atomically with validation.
- DERP CA-chain/hostname validation required; application performs SNTP before Tailnet startup.
- Successful registration callback and same-thread auth-key clearing; atomic enrollment marker prevents reuse after reboot.
- WireGuard/lwIP mutable state serialized under lwIP core lock; queued input drained before teardown frees its backing interface/device.

Source ZIP includes all vendored LGPL source and local modifications, original application source, exact dependency lock, and build instructions. Users may rebuild/relink this firmware with modified library versions; no technical restriction on flashing such builds is introduced. ESP-IDF source used is v5.5.2, commit 30aaf64524299d3bde422ca9a2848090d1bc5d0f at https://github.com/espressif/esp-idf . SDK and component license notices accompany the binary bundle.

## Windows offline flasher

The optional Windows flashing ZIP includes the unmodified Espressif esptool 5.1.0 executable from [the official release](https://github.com/espressif/esptool/releases/tag/v5.1.0), under GPL-2.0-or-later. Its LICENSE and README are included beside the executable, with the matching upstream source archive (including build scripts) under `sources/`. The input URLs and SHA256 values are pinned in `tools/windows-flasher/dependencies.json`. Other esptool executables are not bundled. The original launcher scripts remain MIT-licensed; firmware license notices accompany the ZIP under `licenses/firmware/`.
