#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>

// ======= ESP32'NIN OLUSTURACAGI WI-FI AGI =======
const char* AP_SSID = "ESP32-Etiket";
const char* AP_PASS = "12345678";
const char* FW_VER  = "v2.0-OTA";
// ================================================

static const char* PRINTER_NAME = "P2_30BB";
static const char* PRINTER_MAC  = "86:67:7a:bb:30:bb";

static BLEUUID SERVICE_UUID((uint16_t)0x18F0);
static BLEUUID CHAR_UUID((uint16_t)0x2AF1);
static BLEUUID ALT_SERVICE_UUID("e7810a71-73ae-499d-8c15-faa9aef0c3f2");
static BLEUUID ALT_CHAR_UUID("bef8d6c9-9c6e-4c91-aa4f-9c53c14ff0d8");

IPAddress apIP(192, 168, 4, 1);
DNSServer dnsServer;
WebServer server(80);
Preferences prefs;

BLEClient* pClient = nullptr;
BLERemoteCharacteristic* pWriteChar = nullptr;
volatile bool bleConnected = false;
bool isPrinting = false;
bool isUpdating = false;
bool otaOk = false;

class PrinterClientCallback : public BLEClientCallbacks {
  void onConnect(BLEClient* client) override {
    bleConnected = true;
  }
  void onDisconnect(BLEClient* client) override {
    bleConnected = false;
    pWriteChar = nullptr;
    Serial.println("[BLE] Yazici baglantisi koptu.");
  }
};

static PrinterClientCallback clientCallbacks;

bool isPrinterReady() {
  return !isUpdating && bleConnected && pClient != nullptr && pClient->isConnected() && pWriteChar != nullptr;
}

String jsonEscape(const String& in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') continue;
    else if (c == '\t') out += "\\t";
    else if ((uint8_t)c >= 0x20) out += c;
  }
  return out;
}

void sendBytes(const uint8_t* data, size_t len) {
  if (!isPrinterReady()) return;

  const size_t chunkSize = 20;
  bool requireResponse = !pWriteChar->canWriteNoResponse();

  for (size_t i = 0; i < len; i += chunkSize) {
    if (!isPrinterReady()) return;
    size_t currentLen = (len - i < chunkSize) ? (len - i) : chunkSize;
    pWriteChar->writeValue((uint8_t*)(data + i), currentLen, requireResponse);
    delay(10);
    yield();
  }
}

void escInit() {
  const uint8_t cmd[] = {0x1B, 0x40};
  sendBytes(cmd, sizeof(cmd));
}

void escAlign(uint8_t align) {
  const uint8_t cmd[] = {0x1B, 0x61, align};
  sendBytes(cmd, sizeof(cmd));
}

void escBold(bool on) {
  const uint8_t cmd[] = {0x1B, 0x45, (uint8_t)(on ? 1 : 0)};
  sendBytes(cmd, sizeof(cmd));
}

void escSize(uint8_t size) {
  const uint8_t cmd[] = {0x1D, 0x21, size};
  sendBytes(cmd, sizeof(cmd));
}

void escCodePage(uint8_t page) {
  const uint8_t cmd[] = {0x1B, 0x74, page};
  sendBytes(cmd, sizeof(cmd));
}

void feedMm(int mm) {
  if (mm <= 0) return;
  int dots = mm * 8;
  while (dots > 0) {
    uint8_t step = (dots > 255) ? 255 : (uint8_t)dots;
    const uint8_t cmd[] = {0x1B, 0x4A, step};
    sendBytes(cmd, sizeof(cmd));
    dots -= step;
  }
}

void feedToGap(uint8_t mode, int extraMm) {
  if (mode == 1) {
    const uint8_t cmd[] = {0x0C};
    sendBytes(cmd, sizeof(cmd));
  } else if (mode == 2) {
    const uint8_t cmd[] = {0x1D, 0x0C};
    sendBytes(cmd, sizeof(cmd));
  }
  if (extraMm > 0) {
    feedMm(extraMm);
  }
}

void printRasterBitmap(const uint8_t* bitmap, uint16_t widthBytes, uint16_t height) {
  const uint16_t stripRows = 24;
  for (uint16_t y = 0; y < height; y += stripRows) {
    if (!isPrinterReady()) return;
    uint16_t h = (height - y < stripRows) ? (height - y) : stripRows;

    uint8_t header[8] = {
      0x1D, 0x76, 0x30, 0x00,
      (uint8_t)(widthBytes & 0xFF), (uint8_t)((widthBytes >> 8) & 0xFF),
      (uint8_t)(h & 0xFF),          (uint8_t)((h >> 8) & 0xFF)
    };
    sendBytes(header, sizeof(header));
    sendBytes(bitmap + ((size_t)y * widthBytes), (size_t)h * widthBytes);
    delay(20);
  }
}

int b64Val(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

size_t decodeBase64(const String& in, uint8_t* out, size_t maxOut) {
  size_t outLen = 0;
  uint32_t val = 0;
  int valb = -8;
  for (size_t i = 0; i < in.length(); i++) {
    int d = b64Val(in[i]);
    if (d == -1) continue;
    val = (val << 6) | (uint32_t)d;
    valb += 6;
    if (valb >= 0) {
      if (outLen < maxOut) {
        out[outLen++] = (uint8_t)((val >> valb) & 0xFF);
      }
      valb -= 8;
    }
  }
  return outLen;
}

size_t utf8ToCp857(const String& src, uint8_t* dst, size_t maxLen) {
  size_t out = 0;
  size_t len = src.length();
  for (size_t i = 0; i < len && out < maxLen; i++) {
    uint8_t c = (uint8_t)src[i];
    if (c < 0x80) {
      dst[out++] = c;
    } else if (i + 1 < len) {
      uint8_t c2 = (uint8_t)src[i + 1];
      uint8_t mapped = '?';
      if (c == 0xC3) {
        if      (c2 == 0x87) mapped = 0x80;
        else if (c2 == 0xA7) mapped = 0x87;
        else if (c2 == 0x96) mapped = 0x99;
        else if (c2 == 0xB6) mapped = 0x94;
        else if (c2 == 0x9C) mapped = 0x9A;
        else if (c2 == 0xBC) mapped = 0x81;
        i++;
      } else if (c == 0xC4) {
        if      (c2 == 0x9E) mapped = 0xA6;
        else if (c2 == 0x9F) mapped = 0xA7;
        else if (c2 == 0xB0) mapped = 0x98;
        else if (c2 == 0xB1) mapped = 0x8D;
        i++;
      } else if (c == 0xC5) {
        if      (c2 == 0x9E) mapped = 0x9E;
        else if (c2 == 0x9F) mapped = 0x9F;
        i++;
      }
      dst[out++] = mapped;
    }
  }
  return out;
}

bool connectToPrinter() {
  if (isUpdating) return false;
  if (isPrinterReady()) return true;

  Serial.println("[BLE] Yazici araniyor...");
  BLEScan* pScan = BLEDevice::getScan();
  pScan->setActiveScan(true);
  pScan->setInterval(100);
  pScan->setWindow(80);

  BLEScanResults* results = pScan->start(4, false);
  if (!results) return false;

  BLEAdvertisedDevice* targetDevice = nullptr;
  for (int i = 0; i < results->getCount(); i++) {
    BLEAdvertisedDevice dev = results->getDevice(i);
    if (dev.getName() == PRINTER_NAME ||
        dev.getAddress().toString().equalsIgnoreCase(PRINTER_MAC)) {
      targetDevice = new BLEAdvertisedDevice(dev);
      break;
    }
  }
  pScan->clearResults();

  if (!targetDevice) {
    Serial.println("[BLE] Yazici bulunamadi!");
    return false;
  }

  if (!pClient) {
    pClient = BLEDevice::createClient();
    pClient->setClientCallbacks(&clientCallbacks);
  }

  bool connected = pClient->connect(targetDevice);
  delete targetDevice;

  if (!connected) {
    bleConnected = false;
    Serial.println("[BLE] Baglanti kurulamadi!");
    return false;
  }

  pWriteChar = nullptr;
  BLERemoteService* pSvc = pClient->getService(SERVICE_UUID);
  if (pSvc) pWriteChar = pSvc->getCharacteristic(CHAR_UUID);

  if (!pWriteChar) {
    pSvc = pClient->getService(ALT_SERVICE_UUID);
    if (pSvc) pWriteChar = pSvc->getCharacteristic(ALT_CHAR_UUID);
  }

  if (!pWriteChar) {
    Serial.println("[BLE] Yazma karakteristigi bulunamadi!");
    pClient->disconnect();
    bleConnected = false;
    return false;
  }

  bleConnected = true;
  Serial.println("[BLE] Yazici hazir!");
  return true;
}

const char INDEX_HTML[] PROGMEM =
R"HTML(<!DOCTYPE html>
<html lang="tr">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>ESP32-S3 Etiket İstasyonu</title>
<style>
  * { box-sizing: border-box; }
  body { font-family: system-ui, -apple-system, sans-serif; background: #101012; color: #eee; margin: 0; padding: 12px; }
  .card { max-width: 500px; margin: auto; background: #1c1c20; padding: 16px; border-radius: 14px; }
  h2 { margin: 0 0 10px; font-size: 1.18rem; display: flex; justify-content: space-between; align-items: center; }
  .badge { font-size: .72rem; background: #2d2d35; color: #93c5fd; padding: 3px 8px; border-radius: 99px; }
  .status { padding: 9px 12px; border-radius: 9px; margin-bottom: 12px; font-weight: 600; font-size: .88rem; display: flex; justify-content: space-between; align-items: center; gap: 8px; }
  .ok { background: #143622; color: #7dffb0; }
  .err { background: #3d1818; color: #ff8a8a; }
  .tabs { display: flex; gap: 5px; margin-bottom: 12px; }
  .tab { flex: 1; padding: 9px 2px; background: #28282f; color: #bbb; border: none; border-radius: 8px; font-weight: 600; font-size: .84rem; cursor: pointer; margin: 0; }
  .tab.active { background: #2563eb; color: #fff; }
  .pane { display: none; }
  .pane.active { display: block; }
  label { display: block; margin: 9px 0 4px; font-size: .82rem; color: #bbb; }
  textarea, select, input[type=text], input[type=number], input[type=file] { width: 100%; background: #292930; color: #fff; border: 1px solid #3f3f48; border-radius: 8px; padding: 8px 10px; font-size: .95rem; }
  input[type=range] { width: 100%; accent-color: #2563eb; }
  .row { display: flex; gap: 8px; }
  .row > div { flex: 1; }
  .chk-row { display: flex; flex-wrap: wrap; gap: 12px; margin-top: 10px; }
  .chk { display: flex; align-items: center; gap: 6px; font-size: .83rem; color: #d4d4d8; margin: 0; cursor: pointer; }
  .chk input { width: auto; margin: 0; }
  .preview-wrap { background: #27272e; padding: 10px; border-radius: 10px; margin-top: 12px; text-align: center; }
  .preview-info { font-size: .76rem; color: #a1a1aa; margin-bottom: 6px; }
  canvas { background: #fff; max-width: 100%; height: auto; border: 2px dashed #555; border-radius: 6px; image-rendering: pixelated; }
  button { width: 100%; padding: 11px; border: none; border-radius: 9px; font-size: .96rem; font-weight: 600; cursor: pointer; margin-top: 10px; }
  .btn-print { background: #2563eb; color: #fff; font-size: 1rem; padding: 13px; }
  .btn-print:disabled { background: #444; color: #999; cursor: not-allowed; }
  .btn-save { background: #15803d; color: #fff; font-size: .88rem; padding: 9px; }
  .btn-ota { background: #7c3aed; color: #fff; font-size: .96rem; padding: 12px; }
  .btn-ota:disabled { background: #444; color: #999; cursor: not-allowed; }
  .btn-warn { background: #991b1b; color: #fecaca; font-size: .86rem; padding: 9px; }
  .btn-sub { background: #2f2f38; color: #eee; font-size: .84rem; padding: 9px; }
  .btn-sm { width: auto; margin: 0; padding: 6px 10px; font-size: .78rem; background: #2f2f38; color: #fff; border-radius: 7px; }
  .btn-del { width: auto; margin: 0; padding: 6px 9px; font-size: .78rem; background: #7f1d1d; color: #fecaca; border-radius: 7px; }
  .box { background: #232329; padding: 10px 12px; border-radius: 10px; margin-top: 12px; border: 1px solid #32323c; }
  .box-title { font-size: .84rem; font-weight: 700; color: #93c5fd; margin-bottom: 6px; }
  .preset-item { display: flex; justify-content: space-between; align-items: center; gap: 6px; padding: 7px 0; border-bottom: 1px solid #32323c; }
  .preset-item:last-child { border-bottom: none; }
  .preset-name { font-size: .88rem; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; flex: 1; }
  .prog-bg { width: 100%; height: 14px; background: #2b2b34; border-radius: 99px; overflow: hidden; margin-top: 10px; display: none; }
  .prog-bar { width: 0%; height: 100%; background: #8b5cf6; transition: width .15s; }
  .ota-note { font-size: .8rem; color: #a1a1aa; line-height: 1.45; margin-top: 8px; }
  #msg { margin-top: 10px; font-size: .88rem; color: #93c5fd; min-height: 1.2em; text-align: center; }
</style>
</head>)HTML"
R"HTML(<body>
<div class="card">
  <h2>ESP32-S3 Etiket İstasyonu <span class="badge" id="fwBadge">v2.0-OTA</span></h2>
  <div id="st" class="status err">
    <span id="stText">Kontrol ediliyor...</span>
    <button class="btn-sm" onclick="reconnect()">Yeniden Bağlan</button>
  </div>

  <div class="tabs">
    <button class="tab active" onclick="setTab('txt', this)">Metin</button>
    <button class="tab" onclick="setTab('qr', this)">QR Kod</button>
    <button class="tab" onclick="setTab('img', this)">Resim</button>
    <button class="tab" onclick="setTab('ota', this)">OTA</button>
  </div>

  <div id="pane-txt" class="pane active">
    <label>Etiket Metni (Türkçe tam destekli)</label>
    <textarea id="text" rows="3" oninput="renderPreview()">ESP32-S3
Güç & Şarj Modülü</textarea>

    <div class="row">
      <div>
        <label>Baskı Yöntemi</label>
        <select id="printMode" onchange="renderPreview()">
          <option value="gfx" selected>Türkçe Grafik (Önerilen)</option>
          <option value="raw">Hızlı Metin (CP857)</option>
        </select>
      </div>
      <div>
        <label>Hizalama</label>
        <select id="align" onchange="renderPreview()">
          <option value="1" selected>Ortala</option>
          <option value="0">Sola Yasla</option>
          <option value="2">Sağa Yasla</option>
        </select>
      </div>
    </div>

    <div class="row">
      <div>
        <label>Yazı Boyutu (<span id="fsVal">34</span> px)</label>
        <input id="fontSize" type="range" min="16" max="72" value="34" oninput="document.getElementById('fsVal').textContent=this.value; renderPreview()">
      </div>
      <div>
        <label>Kalın Yazı</label>
        <select id="bold" onchange="renderPreview()">
          <option value="1" selected>Evet</option>
          <option value="0">Hayır</option>
        </select>
      </div>
    </div>

    <div class="chk-row">
      <label class="chk"><input id="border" type="checkbox" onchange="renderPreview()"> Çerçeve</label>
      <label class="chk"><input id="invert" type="checkbox" onchange="renderPreview()"> Ters Renk</label>
      <label class="chk"><input id="rotTxt" type="checkbox" onchange="renderPreview()"> 90° Döndür</label>
    </div>
  </div>

  <div id="pane-qr" class="pane">
    <label>QR İçeriği (Link, metin veya Wi-Fi; maks. 106 bayt)</label>
    <textarea id="qrText" rows="2" placeholder="https://ornek.com veya not..." oninput="renderPreview()">https://espressif.com</textarea>

    <div class="row">
      <div>
        <label>Alt / Yan Yazı (İsteğe bağlı)</label>
        <input id="qrLabel" type="text" placeholder="Örn: Proje Linki" value="ESP32-S3" oninput="renderPreview()">
      </div>
      <div>
        <label>Yerleşim</label>
        <select id="qrLayout" onchange="renderPreview()">
          <option value="side" selected>Yan Yana (Yatay)</option>
          <option value="stack">Üst Üste (Dikey)</option>
        </select>
      </div>
    </div>

    <div class="row" style="margin-top:6px;">
      <div>
        <label>Wi-Fi QR Hızlı Oluştur (Ağ Adı)</label>
        <input id="wfSsid" type="text" placeholder="Wi-Fi Adı">
      </div>
      <div>
        <label>Wi-Fi Şifresi</label>
        <input id="wfPass" type="text" placeholder="Şifre">
      </div>
    </div>
    <button class="btn-sub" onclick="makeWifiQr()">Wi-Fi QR Formatına Çevir</button>
  </div>

  <div id="pane-img" class="pane">
    <label>Galeriden veya Bilgisayardan Görsel Seç (PNG / JPG)</label>
    <input id="imgFile" type="file" accept="image/*" onchange="loadUploadedImage(event)">

    <div class="row">
      <div>
        <label>İşleme Modu</label>
        <select id="dither" onchange="renderPreview()">
          <option value="1" selected>Fotoğraf (Dithering)</option>
          <option value="0">Şema / Logo (Keskin S/B)</option>
        </select>
      </div>
      <div>
        <label>Ölçekleme</label>
        <select id="imgFit" onchange="renderPreview()">
          <option value="height" selected>Etiket Yüksekliğine Sığdır</option>
          <option value="width">Tam Genişlik (Orantılı)</option>
        </select>
      </div>
    </div>

    <label>Koyuluk / Eşik Değeri (<span id="thrVal">140</span>)</label>
    <input id="threshold" type="range" min="40" max="220" value="140" oninput="document.getElementById('thrVal').textContent=this.value; renderPreview()">

    <div class="chk-row">
      <label class="chk"><input id="imgRot" type="checkbox" onchange="renderPreview()"> 90° Döndür</label>
      <label class="chk"><input id="imgInv" type="checkbox" onchange="renderPreview()"> Renkleri Ters Çevir</label>
    </div>
  </div>

  <div id="pane-ota" class="pane">
    <div id="otaStatus" class="status err">OTA bölümü kontrol ediliyor...</div>
    <label>Derlenmiş Yazılım Dosyası (.ino.bin)</label>
    <input id="otaFile" type="file" accept=".bin">
    <button id="otaBtn" class="btn-ota" onclick="uploadOta()">Kablosuz Güncellemeyi Başlat (OTA)</button>
    <div class="prog-bg" id="otaProgWrap"><div class="prog-bar" id="otaProgBar"></div></div>
    <div class="ota-note">
      1. Yalnızca <b>.ino.bin</b> dosyasını seç (bootloader veya partitions dosyasını seçme).<br>
      2. Güncelleme sırasında ESP32'nin gücünü kesme; işlem bitince kart otomatik yeniden başlar.<br>
      3. Kayıtlı ayarlar ve şablonlar (NVS) OTA sonrası silinmez.
    </div>
    <button class="btn-warn" onclick="rebootEsp()">ESP32'yi Yeniden Başlat</button>
  </div>

  <div class="preview-wrap" id="previewBox">
    <div class="preview-info" id="previewInfo">Önizleme: 48 mm x 30 mm (384 x 240 px)</div>
    <canvas id="preview" width="384" height="240"></canvas>
  </div>

  <button id="printBtn" class="btn-print" onclick="doPrint()">Etiketi Yazdır</button>
  <div id="msg"></div>

  <div id="labelTools">
    <div class="box">
      <div class="box-title">Boşluklu Etiket & Kalıcı Ayarlar (ESP32 Hafızası)</div>
      <div class="row">
        <div>
          <label>Etiket Yüksekliği (mm)</label>
          <input id="labelH" type="number" min="15" max="120" value="30" oninput="renderPreview()">
        </div>
        <div>
          <label>Kopya Adedi</label>
          <input id="copies" type="number" min="1" max="20" value="1">
        </div>
      </div>

      <label>Boşluklu Etiket (Gap) Modu</label>
      <select id="gapMode">
        <option value="1" selected>Otomatik Boşluk Sensörü (0x0C)</option>
        <option value="2">Alternatif Sensör (1D 0C)</option>
        <option value="0">Manuel Sabit İlerletme</option>
      </select>

      <div class="row">
        <div>
          <label>Üst Pay (mm)</label>
          <input id="topMm" type="number" min="0" max="25" value="0">
        </div>
        <div>
          <label>Alt / Boşluk İlerletme (mm)</label>
          <input id="bottomMm" type="number" min="0" max="40" value="0">
        </div>
      </div>

      <div class="chk-row">
        <label class="chk"><input id="trimWhite" type="checkbox" checked> Sensör modunda alttaki boş alanı kırp</label>
      </div>

      <div class="row">
        <button class="btn-sub" onclick="testGap(1)">Boşluk Testi (0x0C)</button>
        <button class="btn-sub" onclick="testGap(2)">Boşluk Testi (1D 0C)</button>
      </div>
      <button class="btn-save" onclick="saveSettings()">Ayarları ESP32 Hafızasına Kalıcı Kaydet</button>
    </div>

    <div class="box">
      <div class="box-title">Kayıtlı Etiket Şablonları (Maks. 5 Adet)</div>
      <div class="row">
        <div style="flex:2;">
          <input id="presetName" type="text" placeholder="Şablon adı (örn: Pil Etiketi)">
        </div>
        <div style="flex:1;">
          <button class="btn-sub" style="margin:0; height:100%;" onclick="savePreset()">Kaydet</button>
        </div>
      </div>
      <div id="presetList" style="margin-top:8px;"></div>
    </div>
  </div>
</div>)HTML"
R"HTML(<script>
let activeTab = 'txt';
let uploadedImg = null;
const canvas = document.getElementById('preview');
const ctx = canvas.getContext('2d', { willReadFrequently: true });

const QR_EXP = new Uint8Array(512), QR_LOG = new Uint8Array(256);
(() => {
  for (let x = 1, i = 0; i < 255; i++) {
    QR_EXP[i] = x; QR_LOG[x] = i;
    x <<= 1; if (x & 0x100) x ^= 0x11D;
  }
  for (let i = 255; i < 512; i++) QR_EXP[i] = QR_EXP[i - 255];
})();

const qrMul = (a, b) => (a && b) ? QR_EXP[QR_LOG[a] + QR_LOG[b]] : 0;

const generateQRMatrix = (str) => {
  const raw = new TextEncoder().encode(str || ' ');
  const specs = [
    { n: 21, d: 19,  e: 7,  a: 0  },
    { n: 25, d: 34,  e: 10, a: 18 },
    { n: 29, d: 55,  e: 15, a: 22 },
    { n: 33, d: 80,  e: 20, a: 26 },
    { n: 37, d: 108, e: 26, a: 30 }
  ];
  let sp = null;
  for (const s of specs) { if (raw.length <= s.d - 2) { sp = s; break; } }
  if (!sp) return null;

  const bits = [];
  const pushBits = (val, len) => { for (let i = len - 1; i >= 0; i--) bits.push((val >> i) & 1); };
  pushBits(0b0100, 4);
  pushBits(raw.length, 8);
  for (const b of raw) pushBits(b, 8);
  const term = Math.min(4, sp.d * 8 - bits.length);
  for (let i = 0; i < term; i++) bits.push(0);
  while (bits.length % 8 !== 0) bits.push(0);

  const dcw = new Uint8Array(sp.d);
  let di = 0;
  for (let i = 0; i < bits.length; i += 8) {
    let b = 0;
    for (let j = 0; j < 8; j++) b = (b << 1) | bits[i + j];
    dcw[di++] = b;
  }
  const pad = [0xEC, 0x11];
  for (let p = 0; di < sp.d; di++, p ^= 1) dcw[di] = pad[p];

  let g = new Uint8Array([1]);
  for (let i = 0; i < sp.e; i++) {
    const nxt = new Uint8Array(g.length + 1);
    for (let j = 0; j < g.length; j++) {
      nxt[j] ^= g[j];
      nxt[j + 1] ^= qrMul(g[j], QR_EXP[i]);
    }
    g = nxt;
  }
  const ec = new Uint8Array(sp.e);
  for (let i = 0; i < sp.d; i++) {
    const f = dcw[i] ^ ec[0];
    for (let j = 0; j < sp.e - 1; j++) ec[j] = ec[j + 1];
    ec[sp.e - 1] = 0;
    if (f) for (let j = 0; j < sp.e; j++) ec[j] ^= qrMul(g[j + 1], f);
  }

  const stream = [];
  for (const b of dcw) for (let i = 7; i >= 0; i--) stream.push((b >> i) & 1);
  for (const b of ec)  for (let i = 7; i >= 0; i--) stream.push((b >> i) & 1);

  const N = sp.n;
  const m = Array.from({ length: N }, () => new Uint8Array(N));
  const res = Array.from({ length: N }, () => new Uint8Array(N));

  const placeFinder = (r0, c0) => {
    for (let dy = -1; dy <= 7; dy++) {
      for (let dx = -1; dx <= 7; dx++) {
        const r = r0 + dy, c = c0 + dx;
        if (r < 0 || r >= N || c < 0 || c >= N) continue;
        res[r][c] = 1;
        const inBox = dy >= 0 && dy <= 6 && dx >= 0 && dx <= 6;
        m[r][c] = (inBox && (dy === 0 || dy === 6 || dx === 0 || dx === 6 || (dy >= 2 && dy <= 4 && dx >= 2 && dx <= 4))) ? 1 : 0;
      }
    }
  };
  placeFinder(0, 0);
  placeFinder(0, N - 7);
  placeFinder(N - 7, 0);

  if (sp.a > 0) {
    for (let dy = -2; dy <= 2; dy++) {
      for (let dx = -2; dx <= 2; dx++) {
        res[sp.a + dy][sp.a + dx] = 1;
        m[sp.a + dy][sp.a + dx] = (Math.max(Math.abs(dy), Math.abs(dx)) !== 1) ? 1 : 0;
      }
    }
  }

  for (let i = 8; i < N - 8; i++) {
    res[6][i] = 1; m[6][i] = (i % 2 === 0) ? 1 : 0;
    res[i][6] = 1; m[i][6] = (i % 2 === 0) ? 1 : 0;
  }

  res[N - 8][8] = 1; m[N - 8][8] = 1;
  for (let i = 0; i <= 8; i++) { res[8][i] = 1; res[i][8] = 1; }
  for (let i = N - 8; i < N; i++) res[8][i] = 1;
  for (let i = N - 7; i < N; i++) res[i][8] = 1;

  let bi = 0, up = true;
  for (let col = N - 1; col > 0; col -= 2) {
    if (col === 6) col--;
    for (let step = 0; step < N; step++) {
      const r = up ? (N - 1 - step) : step;
      for (let dc = 0; dc < 2; dc++) {
        const c = col - dc;
        if (!res[r][c]) {
          let bit = (bi < stream.length) ? stream[bi++] : 0;
          if (((r + c) & 1) === 0) bit ^= 1;
          m[r][c] = bit;
        }
      }
    }
    up = !up;
  }

  const fmt = 0x77C4;
  const r1 = [8,8,8,8,8,8,8,8,7,5,4,3,2,1,0];
  const c1 = [0,1,2,3,4,5,7,8,8,8,8,8,8,8,8];
  for (let k = 0; k < 15; k++) m[r1[k]][c1[k]] = (fmt >> (14 - k)) & 1;
  for (let k = 0; k < 7; k++)  m[N - 1 - k][8] = (fmt >> (14 - k)) & 1;
  for (let k = 7; k < 15; k++) m[8][N - 15 + k] = (fmt >> (14 - k)) & 1;

  return m;
};
</script>)HTML"
R"HTML(<script>
const wrapLines = (c2d, text, maxWidth) => {
  const rawLines = text.split('\n');
  const out = [];
  for (const raw of rawLines) {
    if (raw.trim() === '') { out.push(''); continue; }
    const words = raw.split(' ');
    let cur = '';
    for (const w of words) {
      const test = cur ? (cur + ' ' + w) : w;
      if (c2d.measureText(test).width <= maxWidth) {
        cur = test;
      } else {
        if (cur) out.push(cur);
        if (c2d.measureText(w).width > maxWidth) {
          let part = '';
          for (const ch of w) {
            if (c2d.measureText(part + ch).width > maxWidth && part) {
              out.push(part);
              part = ch;
            } else part += ch;
          }
          cur = part;
        } else cur = w;
      }
    }
    if (cur) out.push(cur);
  }
  return out;
};

const applyBinarizeAndPreview = (useDither, thr, invert) => {
  const w = canvas.width, h = canvas.height;
  const imgData = ctx.getImageData(0, 0, w, h);
  const d = imgData.data;
  const gray = new Float32Array(w * h);

  for (let i = 0, p = 0; i < gray.length; i++, p += 4) {
    let lum = 0.299 * d[p] + 0.587 * d[p + 1] + 0.114 * d[p + 2];
    if (d[p + 3] < 128) lum = 255;
    if (invert) lum = 255 - lum;
    gray[i] = lum;
  }

  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const idx = y * w + x;
      const oldP = gray[idx];
      const newP = oldP < thr ? 0 : 255;
      gray[idx] = newP;
      if (useDither) {
        const err = oldP - newP;
        if (x + 1 < w) gray[idx + 1] += err * 7 / 16;
        if (y + 1 < h) {
          if (x > 0) gray[idx + w - 1] += err * 3 / 16;
          gray[idx + w] += err * 5 / 16;
          if (x + 1 < w) gray[idx + w + 1] += err * 1 / 16;
        }
      }
      const p = idx * 4;
      d[p] = d[p + 1] = d[p + 2] = newP;
      d[p + 3] = 255;
    }
  }
  ctx.putImageData(imgData, 0, 0);
};

window.renderPreview = () => {
  const isOta = (activeTab === 'ota');
  const isRawTxt = (activeTab === 'txt' && document.getElementById('printMode').value === 'raw');
  document.getElementById('previewBox').style.display = (isOta || isRawTxt) ? 'none' : 'block';
  document.getElementById('printBtn').style.display = isOta ? 'none' : 'block';
  document.getElementById('labelTools').style.display = isOta ? 'none' : 'block';
  if (isOta || isRawTxt) return;

  const mmH = Math.max(15, Math.min(120, parseInt(document.getElementById('labelH').value) || 30));
  canvas.width = 384;
  canvas.height = mmH * 8;

  if (activeTab === 'txt') {
    const rot = document.getElementById('rotTxt').checked;
    const inv = document.getElementById('invert').checked;
    const brd = document.getElementById('border').checked;
    const fs  = parseInt(document.getElementById('fontSize').value) || 34;
    const bld = document.getElementById('bold').value === '1';
    const alg = document.getElementById('align').value;
    const txt = document.getElementById('text').value;

    const bg = inv ? '#000000' : '#ffffff';
    const fg = inv ? '#ffffff' : '#000000';
    ctx.fillStyle = bg;
    ctx.fillRect(0, 0, canvas.width, canvas.height);

    ctx.save();
    let drawW = canvas.width, drawH = canvas.height;
    if (rot) {
      ctx.translate(canvas.width / 2, canvas.height / 2);
      ctx.rotate(Math.PI / 2);
      ctx.translate(-canvas.height / 2, -canvas.width / 2);
      drawW = canvas.height;
      drawH = canvas.width;
    }

    if (brd) {
      ctx.strokeStyle = fg;
      ctx.lineWidth = 4;
      ctx.strokeRect(6, 6, drawW - 12, drawH - 12);
    }

    ctx.fillStyle = fg;
    ctx.font = (bld ? 'bold ' : '') + fs + 'px Arial, Helvetica, sans-serif';
    ctx.textBaseline = 'top';
    const padX = brd ? 16 : 10;
    const lines = wrapLines(ctx, txt, drawW - padX * 2);
    const lineH = Math.round(fs * 1.22);
    const startY = Math.max(brd ? 12 : 4, Math.floor((drawH - lines.length * lineH) / 2));

    ctx.textAlign = alg === '1' ? 'center' : (alg === '2' ? 'right' : 'left');
    const drawX = alg === '1' ? drawW / 2 : (alg === '2' ? drawW - padX : padX);
    lines.forEach((l, i) => ctx.fillText(l, drawX, startY + i * lineH));
    ctx.restore();
    applyBinarizeAndPreview(false, 160, false);

  } else if (activeTab === 'qr') {
    ctx.fillStyle = '#ffffff';
    ctx.fillRect(0, 0, canvas.width, canvas.height);
    const qrVal = document.getElementById('qrText').value;
    const cap = document.getElementById('qrLabel').value.trim();
    const lay = document.getElementById('qrLayout').value;
    const mat = generateQRMatrix(qrVal);

    if (!mat) {
      ctx.fillStyle = '#000';
      ctx.font = 'bold 24px Arial';
      ctx.textAlign = 'center';
      ctx.fillText('QR metni cok uzun! (Maks 106 bayt)', 192, canvas.height / 2);
    } else {
      const N = mat.length;
      const quiet = 3;
      const totalMod = N + quiet * 2;

      if (lay === 'side' && cap) {
        const avail = Math.min(canvas.height - 8, 214);
        const modPx = Math.max(2, Math.floor(avail / totalMod));
        const qrPx = modPx * totalMod;
        const ox = 6 + quiet * modPx;
        const oy = Math.floor((canvas.height - qrPx) / 2) + quiet * modPx;

        ctx.fillStyle = '#000000';
        for (let r = 0; r < N; r++)
          for (let c = 0; c < N; c++)
            if (mat[r][c]) ctx.fillRect(ox + c * modPx, oy + r * modPx, modPx, modPx);

        const tx = 6 + qrPx + 8;
        const tw = canvas.width - tx - 8;
        ctx.font = 'bold 26px Arial, sans-serif';
        ctx.textAlign = 'left';
        ctx.textBaseline = 'top';
        const lines = wrapLines(ctx, cap, tw);
        const lh = 31;
        const sy = Math.max(8, Math.floor((canvas.height - lines.length * lh) / 2));
        lines.forEach((l, i) => ctx.fillText(l, tx, sy + i * lh));
      } else {
        const textSpace = cap ? 44 : 8;
        const avail = Math.min(canvas.width - 16, canvas.height - textSpace);
        const modPx = Math.max(2, Math.floor(avail / totalMod));
        const qrPx = modPx * totalMod;
        const ox = Math.floor((canvas.width - qrPx) / 2) + quiet * modPx;
        const oy = Math.floor((canvas.height - textSpace - qrPx) / 2) + quiet * modPx + 4;

        ctx.fillStyle = '#000000';
        for (let r = 0; r < N; r++)
          for (let c = 0; c < N; c++)
            if (mat[r][c]) ctx.fillRect(ox + c * modPx, oy + r * modPx, modPx, modPx);

        if (cap) {
          ctx.font = 'bold 24px Arial, sans-serif';
          ctx.textAlign = 'center';
          ctx.textBaseline = 'bottom';
          ctx.fillText(cap, canvas.width / 2, canvas.height - 8, canvas.width - 16);
        }
      }
    }

  } else if (activeTab === 'img') {
    ctx.fillStyle = '#ffffff';
    ctx.fillRect(0, 0, canvas.width, canvas.height);

    if (!uploadedImg) {
      ctx.fillStyle = '#000';
      ctx.font = '22px Arial';
      ctx.textAlign = 'center';
      ctx.fillText('Yukarıdan bir resim veya şema seçin', 192, canvas.height / 2);
    } else {
      const rot = document.getElementById('imgRot').checked;
      const fit = document.getElementById('imgFit').value;
      const srcW = rot ? uploadedImg.height : uploadedImg.width;
      const srcH = rot ? uploadedImg.width : uploadedImg.height;

      let drawW, drawH;
      if (fit === 'width') {
        drawW = 384;
        drawH = Math.min(1000, Math.max(32, Math.round(384 * (srcH / srcW))));
        canvas.height = drawH;
      } else {
        const scale = Math.min(canvas.width / srcW, canvas.height / srcH);
        drawW = Math.round(srcW * scale);
        drawH = Math.round(srcH * scale);
      }

      ctx.fillStyle = '#ffffff';
      ctx.fillRect(0, 0, canvas.width, canvas.height);

      ctx.save();
      ctx.translate(canvas.width / 2, canvas.height / 2);
      if (rot) ctx.rotate(Math.PI / 2);
      const iw = rot ? drawH : drawW;
      const ih = rot ? drawW : drawH;
      ctx.drawImage(uploadedImg, -iw / 2, -ih / 2, iw, ih);
      ctx.restore();

      const useDith = document.getElementById('dither').value === '1';
      const thr = parseInt(document.getElementById('threshold').value) || 140;
      const inv = document.getElementById('imgInv').checked;
      applyBinarizeAndPreview(useDith, thr, inv);
    }
  }

  document.getElementById('previewInfo').textContent =
    `Önizleme: 48 mm x ${(canvas.height / 8).toFixed(1)} mm (${canvas.width} x ${canvas.height} px)`;
};

window.setTab = (t, btn) => {
  activeTab = t;
  document.querySelectorAll('.tab').forEach(b => b.classList.remove('active'));
  document.querySelectorAll('.pane').forEach(p => p.classList.remove('active'));
  btn.classList.add('active');
  document.getElementById('pane-' + t).classList.add('active');
  window.renderPreview();
};

window.makeWifiQr = () => {
  const ssid = document.getElementById('wfSsid').value.trim();
  const pass = document.getElementById('wfPass').value;
  if (!ssid) { document.getElementById('msg').textContent = 'Wi-Fi adını girin.'; return; }
  const esc = s => s.replace(/([\\;,:\x22])/g, '\\$1');
  document.getElementById('qrText').value = `WIFI:T:${pass ? 'WPA' : 'nopass'};S:${esc(ssid)};P:${esc(pass)};;`;
  document.getElementById('qrLabel').value = 'Wi-Fi: ' + ssid;
  window.renderPreview();
};

window.loadUploadedImage = (ev) => {
  const file = ev.target.files[0];
  if (!file) return;
  const reader = new FileReader();
  reader.onload = e => {
    const img = new Image();
    img.onload = () => { uploadedImg = img; window.renderPreview(); };
    img.src = e.target.result;
  };
  reader.readAsDataURL(file);
};

const canvasToRasterBase64 = (trimBottom) => {
  const w = canvas.width, h = canvas.height, widthBytes = w / 8;
  const img = ctx.getImageData(0, 0, w, h).data;

  let actualH = h;
  if (trimBottom) {
    let lastDarkRow = 0;
    for (let y = h - 1; y >= 0; y--) {
      let hasDark = false;
      for (let x = 0; x < w; x++) {
        const i = (y * w + x) * 4;
        if (img[i] < 128) { hasDark = true; break; }
      }
      if (hasDark) { lastDarkRow = y; break; }
    }
    actualH = Math.min(h, Math.max(24, lastDarkRow + 10));
  }

  const bytes = new Uint8Array(widthBytes * actualH);
  for (let y = 0; y < actualH; y++) {
    for (let bx = 0; bx < widthBytes; bx++) {
      let b = 0;
      for (let bit = 0; bit < 8; bit++) {
        const i = (y * w + bx * 8 + bit) * 4;
        if (img[i] < 128) b |= (0x80 >> bit);
      }
      bytes[y * widthBytes + bx] = b;
    }
  }

  let bin = '';
  for (let i = 0; i < bytes.length; i += 8192) {
    bin += String.fromCharCode.apply(null, bytes.subarray(i, i + 8192));
  }
  return { b64: btoa(bin), height: actualH, widthBytes };
};

const refreshStatus = async () => {
  try {
    const r = await fetch('/status');
    const d = await r.json();
    const box = document.getElementById('st');
    const txt = document.getElementById('stText');
    if (d.connected) {
      box.className = 'status ok';
      txt.textContent = 'Yazıcı Bağlı (P2_30BB)';
    } else {
      box.className = 'status err';
      txt.textContent = 'Yazıcı Bağlı Değil';
    }
    document.getElementById('fwBadge').textContent = d.fw || 'v2.0-OTA';
    const otaBox = document.getElementById('otaStatus');
    const otaBtn = document.getElementById('otaBtn');
    if (d.otaReady) {
      otaBox.className = 'status ok';
      otaBox.textContent = `OTA Hazır (Maks. Yazılım Alanı: ${(d.otaMaxKb / 1024).toFixed(1)} MB)`;
      otaBtn.disabled = false;
    } else {
      otaBox.className = 'status err';
      otaBox.textContent = 'OTA Bölümü Yok! Partition Scheme: 16M Flash (3MB APP/9.9MB FATFS) seçin.';
      otaBtn.disabled = true;
    }
  } catch(e) {}
};

window.reconnect = async () => {
  document.getElementById('msg').textContent = 'Yazıcı aranıyor...';
  try {
    const r = await fetch('/reconnect', { method: 'POST' });
    document.getElementById('msg').textContent = await r.text();
  } catch(e) { document.getElementById('msg').textContent = 'Bağlantı hatası.'; }
  refreshStatus();
};

window.testGap = async (mode) => {
  document.getElementById('msg').textContent = 'Boşluk sensörü test ediliyor...';
  const r = await fetch('/gap?mode=' + mode, { method: 'POST' });
  document.getElementById('msg').textContent = await r.text();
};

window.doPrint = async () => {
  if (activeTab === 'img' && !uploadedImg) {
    document.getElementById('msg').textContent = 'Önce bir resim seçin!';
    return;
  }
  const btn = document.getElementById('printBtn');
  btn.disabled = true;
  document.getElementById('msg').textContent = 'Yazıcıya gönderiliyor...';

  try {
    const gapMode = document.getElementById('gapMode').value;
    const copies  = document.getElementById('copies').value;
    const topMm   = document.getElementById('topMm').value;
    const botMm   = document.getElementById('bottomMm').value;

    let r;
    if (activeTab === 'txt' && document.getElementById('printMode').value === 'raw') {
      const fs = parseInt(document.getElementById('fontSize').value);
      const escSz = fs >= 42 ? 17 : (fs >= 28 ? 1 : 0);
      const params = new URLSearchParams({
        text: document.getElementById('text').value,
        align: document.getElementById('align').value,
        size: escSz,
        bold: document.getElementById('bold').value,
        copies, gapMode, topMm, bottomMm: botMm
      });
      r = await fetch('/print_txt', { method: 'POST', body: params });
    } else {
      window.renderPreview();
      const shouldTrim = (gapMode !== '0') && document.getElementById('trimWhite').checked;
      const raster = canvasToRasterBase64(shouldTrim);
      const q = `w=${raster.widthBytes}&h=${raster.height}&copies=${copies}&gapMode=${gapMode}&topMm=${topMm}&bottomMm=${botMm}`;
      r = await fetch('/print_img?' + q, {
        method: 'POST',
        headers: { 'Content-Type': 'text/plain' },
        body: raster.b64
      });
    }
    document.getElementById('msg').textContent = await r.text();
  } catch(e) {
    document.getElementById('msg').textContent = 'Yazdırma başarısız oldu.';
  } finally {
    btn.disabled = false;
    refreshStatus();
  }
};

window.uploadOta = () => {
  const file = document.getElementById('otaFile').files[0];
  if (!file) {
    document.getElementById('msg').textContent = 'Önce bir .bin dosyası seçin!';
    return;
  }
  const btn = document.getElementById('otaBtn');
  const wrap = document.getElementById('otaProgWrap');
  const bar = document.getElementById('otaProgBar');
  btn.disabled = true;
  wrap.style.display = 'block';
  bar.style.width = '0%';
  document.getElementById('msg').textContent = 'OTA yükleniyor... Gücü kesmeyin!';

  const form = new FormData();
  form.append('firmware', file, file.name);

  const xhr = new XMLHttpRequest();
  xhr.open('POST', '/ota', true);
  xhr.upload.onprogress = (e) => {
    if (e.lengthComputable) {
      const pct = Math.round((e.loaded / e.total) * 100);
      bar.style.width = pct + '%';
      document.getElementById('msg').textContent = `Yükleniyor: %${pct}`;
    }
  };
  xhr.onload = () => {
    document.getElementById('msg').textContent = xhr.responseText || 'Tamamlandı.';
    if (xhr.status === 200) {
      bar.style.width = '100%';
      setTimeout(() => location.reload(), 6000);
    } else {
      btn.disabled = false;
    }
  };
  xhr.onerror = () => {
    document.getElementById('msg').textContent = 'Bağlantı kesildi! Kart yeniden başlamış olabilir.';
    btn.disabled = false;
  };
  xhr.send(form);
};

window.rebootEsp = async () => {
  document.getElementById('msg').textContent = 'ESP32 yeniden başlatılıyor...';
  try { await fetch('/reboot', { method: 'POST' }); } catch(e) {}
  setTimeout(() => location.reload(), 5000);
};

const loadSettings = async () => {
  try {
    const r = await fetch('/settings');
    const s = await r.json();
    document.getElementById('gapMode').value = s.gapMode;
    document.getElementById('labelH').value  = s.labelH;
    document.getElementById('topMm').value   = s.topMm;
    document.getElementById('bottomMm').value = s.botMm;
    document.getElementById('trimWhite').checked = !!s.trim;
    document.getElementById('fontSize').value = s.fSize;
    document.getElementById('fsVal').textContent = s.fSize;
    document.getElementById('bold').value    = s.bold;
    document.getElementById('align').value   = s.align;
    document.getElementById('border').checked = !!s.border;
    document.getElementById('invert').checked = !!s.inv;
    document.getElementById('dither').value  = s.dith;
    document.getElementById('threshold').value = s.thr;
    document.getElementById('thrVal').textContent = s.thr;
    window.renderPreview();
  } catch(e) {}
};

window.saveSettings = async () => {
  const params = new URLSearchParams({
    gapMode: document.getElementById('gapMode').value,
    labelH:  document.getElementById('labelH').value,
    topMm:   document.getElementById('topMm').value,
    botMm:   document.getElementById('bottomMm').value,
    trim:    document.getElementById('trimWhite').checked ? 1 : 0,
    fSize:   document.getElementById('fontSize').value,
    bold:    document.getElementById('bold').value,
    align:   document.getElementById('align').value,
    border:  document.getElementById('border').checked ? 1 : 0,
    inv:     document.getElementById('invert').checked ? 1 : 0,
    dith:    document.getElementById('dither').value,
    thr:     document.getElementById('threshold').value
  });
  const r = await fetch('/settings', { method: 'POST', body: params });
  document.getElementById('msg').textContent = await r.text();
};

const applyPreset = (p) => {
  const btns = document.querySelectorAll('.tab');
  if (p.mode === 'qr') {
    window.setTab('qr', btns[1]);
    document.getElementById('qrText').value = p.text;
    document.getElementById('qrLabel').value = p.sub || '';
  } else {
    window.setTab('txt', btns[0]);
    document.getElementById('text').value = p.text;
  }
  window.renderPreview();
  document.getElementById('msg').textContent = 'Şablon yüklendi: ' + p.name;
};

let loadPresets;
const deletePreset = async (id) => {
  const r = await fetch('/presets/del?id=' + id, { method: 'POST' });
  document.getElementById('msg').textContent = await r.text();
  loadPresets();
};

loadPresets = async () => {
  try {
    const r = await fetch('/presets');
    const list = await r.json();
    const box = document.getElementById('presetList');
    if (!list.length) {
      box.innerHTML = '<div style=\'font-size:.82rem;color:#888;\'>Henüz kayıtlı şablon yok.</div>';
      return;
    }
    box.innerHTML = '';
    list.forEach(p => {
      const row = document.createElement('div');
      row.className = 'preset-item';
      const name = document.createElement('span');
      name.className = 'preset-name';
      name.textContent = `[${p.mode === 'qr' ? 'QR' : 'Metin'}] ${p.name}`;
      const bLoad = document.createElement('button');
      bLoad.className = 'btn-sm';
      bLoad.textContent = 'Yükle';
      bLoad.onclick = () => applyPreset(p);
      const bDel = document.createElement('button');
      bDel.className = 'btn-del';
      bDel.textContent = 'Sil';
      bDel.onclick = () => deletePreset(p.id);
      row.append(name, bLoad, bDel);
      box.appendChild(row);
    });
  } catch(e) {}
};

window.savePreset = async () => {
  if (activeTab === 'img' || activeTab === 'ota') {
    document.getElementById('msg').textContent = 'Şablon kaydı Metin ve QR sekmeleri içindir.';
    return;
  }
  const name = document.getElementById('presetName').value.trim();
  if (!name) { document.getElementById('msg').textContent = 'Önce bir şablon adı girin.'; return; }
  const params = new URLSearchParams({
    name,
    mode: activeTab,
    text: activeTab === 'qr' ? document.getElementById('qrText').value : document.getElementById('text').value,
    sub:  activeTab === 'qr' ? document.getElementById('qrLabel').value : ''
  });
  const r = await fetch('/presets/save', { method: 'POST', body: params });
  document.getElementById('msg').textContent = await r.text();
  document.getElementById('presetName').value = '';
  loadPresets();
};

loadSettings();
loadPresets();
refreshStatus();
setInterval(refreshStatus, 6000);
</script>
</body>
</html>)HTML";

void handleRoot() {
  server.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
}

void handleNotFound() {
  server.sendHeader("Location", String("http://") + apIP.toString() + "/", true);
  server.send(302, "text/plain", "");
}

void handleStatus() {
  const esp_partition_t* nextPart = esp_ota_get_next_update_partition(NULL);
  size_t otaKb = nextPart ? (nextPart->size / 1024) : 0;
  String json = "{";
  json += "\"connected\":" + String(isPrinterReady() ? "true" : "false") + ",";
  json += "\"otaReady\":"  + String(nextPart != nullptr ? "true" : "false") + ",";
  json += "\"otaMaxKb\":"  + String(otaKb) + ",";
  json += "\"fw\":\"" + String(FW_VER) + "\"";
  json += "}";
  server.send(200, "application/json", json);
}

void handleReconnect() {
  if (isPrinting || isUpdating) {
    server.send(409, "text/plain; charset=utf-8", "Islem suruyor, bekleyin.");
    return;
  }
  bool ok = connectToPrinter();
  server.send(200, "text/plain; charset=utf-8", ok ? "Yaziciya baglandi!" : "Yazici bulunamadi! Acik oldugundan emin ol.");
}

void handleReboot() {
  if (isUpdating) {
    server.send(409, "text/plain; charset=utf-8", "Guncelleme suruyor!");
    return;
  }
  server.send(200, "text/plain; charset=utf-8", "Yeniden baslatiliyor...");
  delay(400);
  ESP.restart();
}

void handleOtaUpload() {
  HTTPUpload& upload = server.upload();

  if (upload.status == UPLOAD_FILE_START) {
    otaOk = false;
    if (isPrinting) return;
    isUpdating = true;

    // OTA sirasinda flash ve radyo cakismasini onlemek icin BLE'yi kapat
    if (pClient && pClient->isConnected()) {
      pClient->disconnect();
    }
    bleConnected = false;
    pWriteChar = nullptr;

    Serial.printf("[OTA] Basliyor: %s\n", upload.filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      Update.printError(Serial);
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (isUpdating && !Update.hasError()) {
      if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
        Update.printError(Serial);
      }
      yield();
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (isUpdating && !Update.hasError()) {
      if (Update.end(true)) {
        otaOk = true;
        Serial.printf("[OTA] Tamamlandi: %u bayt\n", upload.totalSize);
      } else {
        Update.printError(Serial);
      }
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    isUpdating = false;
    otaOk = false;
    Serial.println("[OTA] Iptal edildi.");
  }
}

void handleOtaDone() {
  if (otaOk && !Update.hasError()) {
    server.sendHeader("Connection", "close");
    server.send(200, "text/plain; charset=utf-8", "Guncelleme basarili! ESP32 yeniden baslatiliyor...");
    delay(800);
    ESP.restart();
  } else {
    isUpdating = false;
    server.send(500, "text/plain; charset=utf-8", "OTA Hatasi: " + String(Update.errorString()));
  }
}

void handleGapTest() {
  if (!isPrinterReady()) {
    server.send(503, "text/plain; charset=utf-8", "Yazici bagli degil!");
    return;
  }
  uint8_t mode = server.arg("mode").toInt();
  escInit();
  feedToGap(mode, 0);
  server.send(200, "text/plain; charset=utf-8", "Bosluk komutu gonderildi (Mod " + String(mode) + ").");
}

void handleGetSettings() {
  prefs.begin("etiket", true);
  String j = "{";
  j += "\"gapMode\":" + String(prefs.getInt("gapMode", 1)) + ",";
  j += "\"labelH\":"  + String(prefs.getInt("labelH", 30)) + ",";
  j += "\"topMm\":"   + String(prefs.getInt("topMm", 0)) + ",";
  j += "\"botMm\":"   + String(prefs.getInt("botMm", 0)) + ",";
  j += "\"trim\":"    + String(prefs.getInt("trim", 1)) + ",";
  j += "\"fSize\":"   + String(prefs.getInt("fSize", 34)) + ",";
  j += "\"bold\":"    + String(prefs.getInt("bold", 1)) + ",";
  j += "\"align\":"   + String(prefs.getInt("align", 1)) + ",";
  j += "\"border\":"  + String(prefs.getInt("border", 0)) + ",";
  j += "\"inv\":"     + String(prefs.getInt("inv", 0)) + ",";
  j += "\"dith\":"    + String(prefs.getInt("dith", 1)) + ",";
  j += "\"thr\":"     + String(prefs.getInt("thr", 140));
  j += "}";
  prefs.end();
  server.send(200, "application/json", j);
}

void handleSaveSettings() {
  prefs.begin("etiket", false);
  prefs.putInt("gapMode", constrain(server.arg("gapMode").toInt(), 0, 2));
  prefs.putInt("labelH",  constrain(server.arg("labelH").toInt(), 15, 120));
  prefs.putInt("topMm",   constrain(server.arg("topMm").toInt(), 0, 25));
  prefs.putInt("botMm",   constrain(server.arg("botMm").toInt(), 0, 40));
  prefs.putInt("trim",    server.arg("trim").toInt() ? 1 : 0);
  prefs.putInt("fSize",   constrain(server.arg("fSize").toInt(), 16, 72));
  prefs.putInt("bold",    server.arg("bold").toInt() ? 1 : 0);
  prefs.putInt("align",   constrain(server.arg("align").toInt(), 0, 2));
  prefs.putInt("border",  server.arg("border").toInt() ? 1 : 0);
  prefs.putInt("inv",     server.arg("inv").toInt() ? 1 : 0);
  prefs.putInt("dith",    server.arg("dith").toInt() ? 1 : 0);
  prefs.putInt("thr",     constrain(server.arg("thr").toInt(), 40, 220));
  prefs.end();
  server.send(200, "text/plain; charset=utf-8", "Ayarlar ESP32 hafizasina kalici kaydedildi!");
}

void handleGetPresets() {
  prefs.begin("presets", true);
  String j = "[";
  bool first = true;
  for (int i = 0; i < 5; i++) {
    String kn = "n" + String(i);
    if (!prefs.isKey(kn.c_str())) continue;
    String name = prefs.getString(kn.c_str(), "");
    if (name.length() == 0) continue;
    String mode = prefs.getString(("m" + String(i)).c_str(), "txt");
    String text = prefs.getString(("t" + String(i)).c_str(), "");
    String sub  = prefs.getString(("s" + String(i)).c_str(), "");
    if (!first) j += ",";
    first = false;
    j += "{\"id\":" + String(i)
      + ",\"name\":\"" + jsonEscape(name)
      + "\",\"mode\":\"" + jsonEscape(mode)
      + "\",\"text\":\"" + jsonEscape(text)
      + "\",\"sub\":\"" + jsonEscape(sub) + "\"}";
  }
  j += "]";
  prefs.end();
  server.send(200, "application/json; charset=utf-8", j);
}

void handleSavePreset() {
  String name = server.arg("name");
  String mode = server.arg("mode");
  String text = server.arg("text");
  String sub  = server.arg("sub");
  if (name.length() == 0 || text.length() == 0) {
    server.send(400, "text/plain; charset=utf-8", "Sablon adi veya icerigi bos!");
    return;
  }
  if (name.length() > 32) name = name.substring(0, 32);
  if (text.length() > 240) text = text.substring(0, 240);
  if (sub.length() > 64) sub = sub.substring(0, 64);

  prefs.begin("presets", false);
  int slot = -1;
  for (int i = 0; i < 5; i++) {
    String kn = "n" + String(i);
    if (!prefs.isKey(kn.c_str()) || prefs.getString(kn.c_str(), "") == name) {
      slot = i;
      break;
    }
  }
  if (slot == -1) {
    prefs.end();
    server.send(400, "text/plain; charset=utf-8", "5 sablon dolu! Once birini silin.");
    return;
  }
  prefs.putString(("n" + String(slot)).c_str(), name);
  prefs.putString(("m" + String(slot)).c_str(), mode);
  prefs.putString(("t" + String(slot)).c_str(), text);
  prefs.putString(("s" + String(slot)).c_str(), sub);
  prefs.end();
  server.send(200, "text/plain; charset=utf-8", "Sablon kalici kaydedildi!");
}

void handleDeletePreset() {
  int id = server.arg("id").toInt();
  if (id < 0 || id >= 5) {
    server.send(400, "text/plain; charset=utf-8", "Gecersiz sablon.");
    return;
  }
  prefs.begin("presets", false);
  prefs.remove(("n" + String(id)).c_str());
  prefs.remove(("m" + String(id)).c_str());
  prefs.remove(("t" + String(id)).c_str());
  prefs.remove(("s" + String(id)).c_str());
  prefs.end();
  server.send(200, "text/plain; charset=utf-8", "Sablon silindi.");
}

void handlePrintImage() {
  if (isPrinting || isUpdating) {
    server.send(409, "text/plain; charset=utf-8", "Su an baska bir islem suruyor.");
    return;
  }
  if (!isPrinterReady()) {
    server.send(503, "text/plain; charset=utf-8", "Yazici bagli degil! Once Yeniden Baglan'a bas.");
    return;
  }

  uint16_t widthBytes = constrain(server.arg("w").toInt(), 1, 48);
  uint16_t height     = constrain(server.arg("h").toInt(), 8, 1000);
  int copies          = constrain(server.arg("copies").toInt(), 1, 20);
  uint8_t gapMode     = server.arg("gapMode").toInt();
  int topMm           = constrain(server.arg("topMm").toInt(), 0, 25);
  int bottomMm        = constrain(server.arg("bottomMm").toInt(), 0, 40);

  const String& b64 = server.arg("plain");
  size_t expectedBytes = (size_t)widthBytes * height;
  if (b64.length() == 0 || expectedBytes == 0) {
    server.send(400, "text/plain; charset=utf-8", "Gecersiz goruntu verisi!");
    return;
  }

  uint8_t* bitmap = (uint8_t*)ps_malloc(expectedBytes);
  if (!bitmap) bitmap = (uint8_t*)malloc(expectedBytes);
  if (!bitmap) {
    server.send(500, "text/plain; charset=utf-8", "Bellek ayrilamadi!");
    return;
  }

  size_t decoded = decodeBase64(b64, bitmap, expectedBytes);
  if (decoded < expectedBytes) {
    free(bitmap);
    server.send(400, "text/plain; charset=utf-8", "Goruntu verisi eksik geldi.");
    return;
  }

  isPrinting = true;
  for (int c = 0; c < copies; c++) {
    escInit();
    if (topMm > 0) feedMm(topMm);
    printRasterBitmap(bitmap, widthBytes, height);
    feedToGap(gapMode, bottomMm);
    delay(300);
  }
  isPrinting = false;
  free(bitmap);

  server.send(200, "text/plain; charset=utf-8", String(copies) + " adet etiket yazdirildi!");
}

void handlePrintText() {
  if (isPrinting || isUpdating) {
    server.send(409, "text/plain; charset=utf-8", "Su an baska bir islem suruyor.");
    return;
  }
  if (!isPrinterReady()) {
    server.send(503, "text/plain; charset=utf-8", "Yazici bagli degil!");
    return;
  }

  String text = server.arg("text");
  text.replace("\r\n", "\n");
  if (text.length() == 0) {
    server.send(400, "text/plain; charset=utf-8", "Metin bos!");
    return;
  }

  uint8_t align   = server.arg("align").toInt();
  uint8_t size    = server.arg("size").toInt();
  bool bold       = server.arg("bold").toInt() == 1;
  int copies      = constrain(server.arg("copies").toInt(), 1, 20);
  uint8_t gapMode = server.arg("gapMode").toInt();
  int topMm       = constrain(server.arg("topMm").toInt(), 0, 25);
  int bottomMm    = constrain(server.arg("bottomMm").toInt(), 0, 40);

  uint8_t buf[512];
  size_t len = utf8ToCp857(text + "\n", buf, sizeof(buf));

  isPrinting = true;
  for (int c = 0; c < copies; c++) {
    escInit();
    escCodePage(18);
    if (topMm > 0) feedMm(topMm);
    escAlign(align);
    escBold(bold);
    escSize(size);
    sendBytes(buf, len);
    feedToGap(gapMode, bottomMm);
    delay(250);
  }
  isPrinting = false;

  server.send(200, "text/plain; charset=utf-8", String(copies) + " metin etiketi yazdirildi!");
}

void setup() {
  Serial.begin(115200);
  delay(1200);
  Serial.println("\n=== ESP32-S3 Etiket Istasyonu PRO + OTA ===");

  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(apIP, apIP, IPAddress(255, 255, 255, 0));
  WiFi.softAP(AP_SSID, AP_PASS, 6, 0, 4);

  dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
  dnsServer.start(53, "*", apIP);

  Serial.print("Wi-Fi Agi : "); Serial.println(AP_SSID);
  Serial.print("Adres     : http://"); Serial.println(WiFi.softAPIP());

  server.on("/", HTTP_GET, handleRoot);
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/reconnect", HTTP_POST, handleReconnect);
  server.on("/reboot", HTTP_POST, handleReboot);
  server.on("/ota", HTTP_POST, handleOtaDone, handleOtaUpload);
  server.on("/gap", HTTP_POST, handleGapTest);
  server.on("/settings", HTTP_GET, handleGetSettings);
  server.on("/settings", HTTP_POST, handleSaveSettings);
  server.on("/presets", HTTP_GET, handleGetPresets);
  server.on("/presets/save", HTTP_POST, handleSavePreset);
  server.on("/presets/del", HTTP_POST, handleDeletePreset);
  server.on("/print_img", HTTP_POST, handlePrintImage);
  server.on("/print_txt", HTTP_POST, handlePrintText);
  server.onNotFound(handleNotFound);
  server.begin();

  BLEDevice::init("ESP32S3-EtiketPro");
  connectToPrinter();
}

void loop() {
  dnsServer.processNextRequest();
  server.handleClient();
}
