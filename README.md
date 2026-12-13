# ESP32-Etiket (`esp32-etiket`)

A standalone **ESP32-S3** Wi-Fi Captive Portal and **BLE (Bluetooth Low Energy)** thermal label printing station. Connect from any phone or computer over Wi-Fi—no mobile app or internet connection required—to design and print Turkish text, QR codes, images, and freehand drawings on a 48 mm (384 px / 203 DPI) ESC/POS BLE thermal label printer, with built-in Web OTA firmware updates.

---

## Türkçe Özet

`esp32-etiket`, **ESP32-S3** üzerinde çalışan, dahili Wi-Fi Erişim Noktası (Captive Portal) ve **BLE (Bluetooth Low Energy)** istemcisine sahip bağımsız bir termal etiket yazdırma istasyonudur. Herhangi bir telefon veya bilgisayardan `ESP32-Etiket` Wi-Fi ağına bağlanarak tarayıcı üzerinden:

- **Türkçe Grafik veya Hızlı Metin (CP857)** etiketleri (otomatik artan `{n}` / `{0n}` seri numarası, çerçeve, ters renk, 90° döndürme),
- **Çevrimdışı QR Kod** ve hızlı **Wi-Fi QR** etiketleri (yan yana veya üst üste yerleşim),
- **Görsel (PNG/JPG)** baskıları (Floyd-Steinberg dithering veya keskin S/B eşikleme),
- **Serbest Çizim** (dokunmatik/fare destekli kalem, silgi, geri al),
- **Boşluklu Etiket (Gap)** hizalama (`0x0C` / `1D 0C` / manuel ilerletme) ve ESP32 NVS hafızasında kalıcı ayar/şablon (en fazla 5 adet) saklama,
- **Web OTA** üzerinden kablosuz `.ino.bin` yazılım güncelleme

işlemleri gerçekleştirilebilir.

---

## Key Features

- **Zero-App Captive Portal UI:** Serves a mobile-friendly web interface at `192.168.4.1` via Wi-Fi AP (`ESP32-Etiket`) with DNS wildcard redirection.
- **BLE ESC/POS Printer Bridge:** Scans and connects to the target BLE thermal printer using standard (`0x18F0` / `0x2AF1`) or fallback (`e7810a71-73ae-499d-8c15-faa9aef0c3f2` / `bef8d6c9-9c6e-4c91-aa4f-9c53c14ff0d8`) GATT UUIDs, streaming data in 20-byte chunks.
- **5-Tab Web Interface:**
  - **Text (`Metin`):** Browser-rendered 1-bit raster graphics (full Turkish character support) or raw ESC/POS text using code page CP857 (`ESC t 18`), with `{n}` / `{0n}` serial numbering.
  - **QR (`QR`):** Built-in offline QR generator (Versions 1–5, up to 106 bytes) with side-by-side/stacked captions and a Wi-Fi QR helper.
  - **Image (`Resim`):** Client-side PNG/JPG conversion with Floyd-Steinberg dithering or sharp B&W threshold, rotation, and inversion.
  - **Draw (`Çizim`):** Interactive 384 px wide canvas with pen, eraser, stroke width control, and 10-step undo history.
  - **OTA (`OTA`):** Wireless `.ino.bin` firmware upload via HTTP POST `/ota` (automatically disconnects BLE during flashing), system stats (`/sysinfo`), and remote reboot (`/reboot`).
- **Persistent Storage (NVS):** Saves label height, gap mode, margins, print defaults, and up to 5 Text/QR presets in ESP32 flash via `Preferences`.

---

## Hardware Requirements & Connections

Only components directly verified in `etiket_yazici/etiket_yazici.ino` and `.github/workflows/build.yml` are listed below:

| Component | Verified Specification | Notes |
| --- | --- | --- |
| Microcontroller | **ESP32-S3-N16R8** (16 MB Flash, 8 MB OPI PSRAM, USB CDC On Boot) | Defined in Arduino CLI build flags (`esp32:esp32:esp32s3`). |
| Thermal Printer | **BLE ESC/POS Label Printer** (48 mm / 384 px width, 203 DPI / 8 dots/mm) | Default target in code: `P2_30BB`. `[TODO: doğrula]` Add exact printer brand/model. |
| Power Supply | USB-C / 5 V power to ESP32-S3 | `[TODO: doğrula]` Specify if powered via battery/powerbank or external module. |
| External GPIO Pins | **None required** | No physical buttons, displays, sensors, SPI, or I2C peripherals are wired in the current firmware. Printer communication is wireless over BLE. |

| Interface / Pin | Connection | Purpose |
| --- | --- | --- |
| USB (CDC On Boot) | Host PC / 5 V Power | Initial flashing, Serial monitor (`115200` baud), and power. |
| Built-in Wi-Fi (2.4 GHz) | Wireless AP (`ESP32-Etiket`) | Captive Portal & Web UI (`192.168.4.1`). |
| Built-in BLE | Wireless GATT Client | Connects to thermal printer (`0x18F0`/`0x2AF1` or fallback UUIDs). |

> `[TODO: doğrula]` Add wiring diagram, enclosure photos, or UI screenshots if applicable.

---

## Installation & Build

All libraries used (`WiFi`, `WebServer`, `DNSServer`, `Preferences`, `Update`, `BLEDevice`, `BLEUtils`, `BLEScan`, `BLEAdvertisedDevice`) are included in the **Espressif ESP32 Arduino Core**—no external third-party libraries are required.

### Option 1: Arduino CLI (matches GitHub Actions CI)

1. Install **Arduino CLI**.
2. Configure and install the ESP32 core (`3.1.1`):
   ```bash
   arduino-cli config init --overwrite
   arduino-cli config set board_manager.additional_urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
   arduino-cli core update-index
   arduino-cli core install esp32:esp32@3.1.1
   ```
3. Clone the repository and compile:
   ```bash
   git clone https://github.com/Mahmut2749/esp32-etiket
   cd esp32-etiket
   arduino-cli compile \
     --fqbn esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,CDCOnBoot=cdc \
     --output-dir build \
     etiket_yazici
   ```
4. Upload to your ESP32-S3 (replace `<PORT>` with your serial port, e.g. `COM3` or `/dev/ttyACM0`):
   ```bash
   arduino-cli upload \
     -p <PORT> \
     --fqbn esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,CDCOnBoot=cdc \
     --input-dir build \
     etiket_yazici
   ```

### Option 2: Arduino IDE

1. Add `https://espressif.github.io/arduino-esp32/package_esp32_index.json` to **File -> Preferences -> Additional Boards Manager URLs**.
2. Install **esp32 by Espressif Systems** (`3.1.1`) via **Boards Manager**.
3. Open `etiket_yazici/etiket_yazici.ino`.
4. Configure **Tools**:
   - **Board:** `ESP32S3 Dev Module`
   - **Flash Size:** `16MB (128Mb)`
   - **Partition Scheme:** `16M Flash (3MB APP/9.9MB FATFS)` (`app3M_fat9M_16MB`)
   - **PSRAM:** `OPI PSRAM`
   - **USB CDC On Boot:** `Enabled`
5. Select your serial port and click **Upload**.

### Option 3: Wireless Web OTA Update

Once the firmware is running on the ESP32-S3:
1. Download the compiled `etiket_yazici.ino.bin` from the **GitHub Actions** artifact (`ESP32-S3-OTA-Firmware`) or your local `build/` folder.
2. Connect to the `ESP32-Etiket` Wi-Fi network and open `192.168.4.1` in your browser.
3. Open the **OTA** tab, select `etiket_yazici.ino.bin`, and click **Kablosuz Güncelle (.bin Yükle)**.

---

## Configuration & Usage

Before compiling, review and customize the configuration constants at the top of `etiket_yazici/etiket_yazici.ino`:
- `AP_SSID` and `AP_PASS`: Wi-Fi Access Point name and passphrase (change the default passphrase before deploying in shared environments).
- `PRINTER_NAME` and `PRINTER_MAC`: Target BLE thermal printer's advertised name and Bluetooth MAC address.

### Quick Start

1. Power on the BLE thermal printer and the ESP32-S3.
2. Connect your phone or laptop to the Wi-Fi network configured in `AP_SSID` (default: `ESP32-Etiket`).
3. Open **`192.168.4.1`** in your browser (or follow the automatic Captive Portal prompt).
4. Verify the status bar shows **Yazıcı Bağlı** (click **Yeniden Bağlan** if needed).
5. Design your label in the **Metin**, **QR**, **Resim**, or **Çizim** tab and click **Etiketi Yazdır**.
   - Use `{n}` (e.g. `1, 2, 3`) or `{0n}` (e.g. `001, 002, 003`) in the **Metin** tab with **Kopya Adedi > 1** for sequential serial-numbered labels.

### HTTP Endpoints

| Method & Path | Description |
| --- | --- |
| `GET /` | Serves the embedded Web UI (`INDEX_HTML`) |
| `GET /status` | Returns BLE printer connection status (`{"connected": true/false}`) |
| `GET /sysinfo` | Returns firmware version, free heap (KB), PSRAM (MB), and flash (MB) |
| `POST /reconnect` | Triggers a 4-second BLE scan and reconnects to the printer |
| `POST /gap?mode=1\|2` | Sends a gap-feed test command (`0x0C` or `1D 0C`) |
| `GET` / `POST /settings` | Loads or saves persistent printer/label settings in NVS |
| `GET /presets`, `POST /presets/save`, `POST /presets/del` | Manages up to 5 saved Text/QR presets in NVS |
| `POST /print_img` | Prints a Base64-encoded 1-bit raster bitmap (`w`, `h`, `copies`, `gapMode`, `topMm`, `bottomMm`) |
| `POST /print_txt` | Prints raw CP857 text with ESC/POS formatting |
| `POST /ota` | Uploads a `.bin` firmware image for OTA flashing |
| `POST /reboot` | Reboots the ESP32-S3 |

---

## Contributing

Contributions are welcome! Please read [CONTRIBUTING.md](CONTRIBUTING.md) before opening an issue or pull request, and check [CHANGELOG.md](CHANGELOG.md) for release history.

## License

This project is licensed under the **MIT License** — see [LICENSE](LICENSE) for details.
