# Contributing to `esp32-etiket`

Thank you for your interest in contributing to `esp32-etiket`! Whether you are fixing a bug, adding support for another BLE thermal printer, or improving the documentation, your help is welcome.

## Reporting Issues & Requesting Features

- **Bug Reports:** Use the **Bug Report** issue template and include your ESP32-S3 board variant, Arduino ESP32 core version, BLE printer model/UUIDs, and Serial Monitor logs (`115200` baud).
- **Feature Requests:** Use the **Feature Request** issue template to describe the use case and proposed behavior.

## Submitting Pull Requests

1. Fork the repository and create a new branch from `main` (for example, `feat/custom-ble-uuid` or `fix/ota-progress`).
2. Keep changes focused and avoid introducing unused libraries or unverified hardware assumptions.
3. Verify your firmware compiles cleanly with Arduino CLI before opening a PR:
   ```bash
   arduino-cli compile \
     --fqbn esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,CDCOnBoot=cdc \
     etiket_yazici
   ```
4. Write clear commit messages following **Conventional Commits** (`feat:`, `fix:`, `docs:`, `refactor:`, `chore:`, `ci:`).
5. Open a Pull Request against `main` with a brief summary of your changes and how you tested them on hardware (if applicable).

## Code Guidelines

- Preserve non-blocking behavior inside `loop()` and keep `yield()` in long BLE/OTA loops to avoid watchdog resets.
- Do not commit personal Wi-Fi credentials, private MAC addresses, or compiled `.bin` build artifacts.
