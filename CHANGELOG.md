# Changelog

All notable changes to this project will be documented in this file.

The format is based on Keep a Changelog, and this project adheres to Semantic Versioning.

## [1.0.0] - 2026-12-13

### Added
- Initial open-source release based on firmware `v2.2-OTA` for **ESP32-S3-N16R8**.
- Standalone Wi-Fi Access Point (`ESP32-Etiket`) with Captive Portal DNS redirection and embedded 5-tab Web UI:
  - **Text (`Metin`):** Turkish 1-bit raster graphics and raw CP857 ESC/POS text with `{n}` / `{0n}` sequential numbering, border, invert, and 90° rotation.
  - **QR (`QR`):** Offline QR code generator (Versions 1–5, up to 106 bytes) with side-by-side/stacked captions and Wi-Fi QR formatting.
  - **Image (`Resim`):** Client-side PNG/JPG processing with Floyd-Steinberg dithering or sharp B&W threshold, rotation, and color inversion.
  - **Draw (`Çizim`):** Interactive 384 px freehand canvas with pen, eraser, stroke size, and 10-step undo history.
  - **OTA (`OTA`):** Wireless `.ino.bin` firmware updates via `/ota`, system diagnostics via `/sysinfo`, and remote reboot via `/reboot`.
- BLE ESC/POS thermal printer client supporting primary (`0x18F0` / `0x2AF1`) and fallback GATT UUIDs with 20-byte chunked transmission.
- Persistent NVS storage (`Preferences`) for label dimensions, gap-sensor modes (`0x0C` / `1D 0C` / manual), margins, and up to 5 saved Text/QR presets.
- Open-source documentation and project hygiene: `README.md` (English & Turkish), `LICENSE` (MIT), `CONTRIBUTING.md`, `CHANGELOG.md`, `.gitignore`, GitHub issue templates, and Arduino CLI CI workflow.
