#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <ATEMmin.h>
#include <TallyServer.h>
#include <Adafruit_NeoPixel.h>

// ====== HARDWARE ======
#define LED_PIN      14
#define NUM_LEDS     64
#define W            8
#define BOOT_PIN     0
#define BRIGHTNESS   10
#define COLOR_ORDER  NEO_RGB        // metti lo stesso valore che usi nello sketch che funziona (es. NEO_RGB)
#define AP_NAME      "Tally-Setup"  // rete creata quando non riesce a collegarsi

#define IPPAT "\\d{1,3}(\\.\\d{1,3}){3}"

// ====== CONFIGURAZIONE (salvata in memoria flash) ======
struct Config {
  String name;
  String ssid;
  String pass;
  bool dhcp;
  IPAddress ip, subnet, gateway, atem;
  int camera;
  int rotation;     // 0, 90, 180, 270 (gradi, senso orario)
  bool mirror;      // specchia da sinistra a destra
};
Config cfg;
Preferences prefs;
WebServer server(80);
ATEMmin atemSwitcher;
TallyServer tallyServer;   // inoltra il tally agli altri tally che usano questo come "ATEM"
Adafruit_NeoPixel strip(NUM_LEDS, LED_PIN, COLOR_ORDER + NEO_KHZ800);

bool apMode = false;
bool atemStarted = false;
bool mdnsStarted = false;

#define DISCOVERY_PORT 9911   // UDP, diversa da quella dell'ATEM (9910)
WiFiUDP discoveryUdp;

IPAddress prefIP(const char* key, IPAddress def) {
  return IPAddress(prefs.getUInt(key, (uint32_t)def));
}

void loadConfig() {
  prefs.begin("tally", false);
  cfg.name    = prefs.getString("name", "");
  cfg.ssid    = prefs.getString("ssid", "");
  cfg.pass    = prefs.getString("pass", "");
  cfg.dhcp    = prefs.getBool("dhcp", true);
  cfg.ip      = prefIP("ip",   IPAddress(192, 168, 1, 50));
  cfg.subnet  = prefIP("sub",  IPAddress(255, 255, 255, 0));
  cfg.gateway = prefIP("gw",   IPAddress(192, 168, 1, 1));
  cfg.atem    = prefIP("atem", IPAddress(192, 168, 1, 240));
  cfg.camera  = prefs.getInt("cam", 1);
  cfg.rotation = prefs.getInt("rot", 0);
  cfg.mirror   = prefs.getBool("mir", false);
  prefs.end();
}

String hostName() { return "tally-cam" + String(cfg.camera); }

// Rete aperta = nessuna password salvata
const char* wifiPass() { return cfg.pass.length() ? cfg.pass.c_str() : nullptr; }

// ====== DISPLAY ======
const uint8_t FONT[10][5] = {
  {0b111,0b101,0b101,0b101,0b111}, {0b010,0b110,0b010,0b010,0b111},
  {0b111,0b001,0b111,0b100,0b111}, {0b111,0b001,0b111,0b001,0b111},
  {0b101,0b101,0b111,0b001,0b001}, {0b111,0b100,0b111,0b001,0b111},
  {0b111,0b100,0b111,0b101,0b111}, {0b111,0b001,0b001,0b001,0b001},
  {0b111,0b101,0b111,0b101,0b111}, {0b111,0b101,0b111,0b001,0b111}
};

// Applica specchio e rotazione scelti nella pagina di configurazione
int xyToIndex(int x, int y) {
  const int N = W;                    // matrice quadrata 8x8
  if (cfg.mirror) x = N - 1 - x;
  switch (cfg.rotation) {
    case 90:  { int t = x; x = N - 1 - y; y = t; break; }
    case 180: x = N - 1 - x; y = N - 1 - y; break;
    case 270: { int t = x; x = y; y = N - 1 - t; break; }
    default: break;
  }
  return y * W + x;
}

void drawDigit(int d, int x0, int y0, uint32_t c) {
  for (int r = 0; r < 5; r++)
    for (int col = 0; col < 3; col++)
      if (FONT[d][r] & (1 << (2 - col)))
        strip.setPixelColor(xyToIndex(x0 + col, y0 + r), c);
}

void render(uint32_t bg) {
  strip.fill(bg);
  uint32_t white = strip.Color(255, 255, 255);
  int n = constrain(cfg.camera, 0, 99);
  if (n < 10) drawDigit(n, 2, 1, white);
  else { drawDigit(n / 10, 0, 1, white); drawDigit(n % 10, 4, 1, white); }
  strip.show();
}

const uint32_t RED     = 0xFF0000;
const uint32_t GREEN   = 0x00FF00;
const uint32_t BLACK   = 0x000000;
const uint32_t BLUE    = 0x0000FF;   // connessione WiFi in corso
const uint32_t MAGENTA = 0xFF00FF;   // connessione ATEM in corso
const uint32_t ORANGE  = 0xFF3000;   // modalita' setup (rete Tally-Setup attiva)

int lastMode = -1;
void show(int mode, uint32_t color) {
  if (mode == lastMode) return;
  lastMode = mode;
  render(color);
}

// ====== VALIDAZIONE ======
bool parseCamera(const String& s, int& out) {
  if (s.length() < 1 || s.length() > 2) return false;
  for (unsigned i = 0; i < s.length(); i++)
    if (!isDigit(s[i])) return false;
  out = s.toInt();
  return out >= 1 && out <= 99;
}

bool parseIP(String s, IPAddress& out) {
  s.trim();
  return out.fromString(s);
}

uint32_t pack(IPAddress a) {
  return ((uint32_t)a[0] << 24) | ((uint32_t)a[1] << 16) | ((uint32_t)a[2] << 8) | (uint32_t)a[3];
}

bool validMask(IPAddress m) {
  uint32_t v = pack(m);
  if (v == 0) return false;
  uint32_t inv = ~v;
  return (inv & (inv + 1)) == 0;   // solo 1 consecutivi seguiti da 0
}

// ====== PAGINE WEB ======
String esc(const String& s) {
  String o;
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') o += "&amp;";
    else if (c == '<') o += "&lt;";
    else if (c == '>') o += "&gt;";
    else if (c == '"') o += "&quot;";
    else if (c == '\'') o += "&#39;";
    else o += c;
  }
  return o;
}

String pageHead(const String& title) {
  String h = F("<!DOCTYPE html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>Tally setup</title><style>"
    "body{font-family:system-ui,sans-serif;max-width:420px;margin:0 auto;padding:16px;text-align:center}"
    "h1{font-size:1.3em}label{display:block;margin-top:12px;font-size:.9em}"
    "input[type=text],input[type=password],input[type=number],select{width:100%;padding:8px;box-sizing:border-box;font-size:1em;text-align:center;text-align-last:center}"
    "input[type=checkbox]{margin-right:6px}"
    "button{margin-top:20px;padding:10px 16px;font-size:1em}"
    ".box{background:#eee;padding:8px 12px;border-radius:6px;font-size:.9em}"
    ".err{background:#fcc;color:#600;padding:10px;border-radius:6px}"
    "@media(prefers-color-scheme:dark){body{background:#111;color:#eee}.box{background:#222}}"
    "</style></head><body><h1>");
  h += title;
  h += "</h1>";
  return h;
}

String settingsPage() {
  String title = "Tally camera " + String(cfg.camera);
  if (cfg.name.length()) title += " - " + esc(cfg.name);
  String h = pageHead(title);

  h += "<div class='box'>WiFi: ";
  if (WiFi.status() == WL_CONNECTED)
    h += "connesso, IP " + WiFi.localIP().toString() + " (" + String(WiFi.RSSI()) + " dBm)";
  else
    h += "non connesso";
  h += "<br>ATEM: ";
  if (atemStarted && atemSwitcher.isRejected()) h += "rifiutato: nessun posto libero (usa l'IP di un altro tally)";
  else if (atemStarted && atemSwitcher.isConnected()) h += "connesso";
  else h += "non connesso";
  h += "</div>";

  h += "<form method='post' action='/save'>";

  h += "<label>Nome (solo per riconoscerlo)<input type='text' name='name' maxlength='24' value='" +
       esc(cfg.name) + "'></label>";

  h += "<label>Numero camera (1-99)<input type='number' name='cam' min='1' max='99' required value='" +
       String(cfg.camera) + "'></label>";

  h += "<label>Rotazione display<select name='rot'>";
  for (int r = 0; r < 360; r += 90) {
    h += "<option value='" + String(r) + "'";
    if (cfg.rotation == r) h += " selected";
    h += ">" + String(r) + "&deg;</option>";
  }
  h += "</select></label>";

  h += "<label><input type='checkbox' name='mir'";
  if (cfg.mirror) h += " checked";
  h += ">Specchia il display</label>";

  h += "<label>IP dell'ATEM (o di un altro tally)<input type='text' name='atem' required pattern='" IPPAT "' value='" +
       cfg.atem.toString() + "'></label>";

  h += "<label>Nome rete WiFi (SSID)<input type='text' name='ssid' maxlength='32' required value='" +
       esc(cfg.ssid) + "'></label>";

  h += "<label>Password WiFi<input type='password' name='pass' id='pass' maxlength='63' placeholder='";
  if (cfg.pass.length()) h += "lascia vuoto per non cambiarla";
  h += "'></label>";

  h += "<label><input type='checkbox' name='open' id='open' onchange='t()'";
  if (cfg.ssid.length() && cfg.pass.length() == 0) h += " checked";
  h += ">Rete aperta (senza password)</label>";

  h += "<label><input type='checkbox' name='dhcp' id='dhcp' onchange='t()'";
  if (cfg.dhcp) h += " checked";
  h += ">Usa DHCP (IP automatico)</label>";

  h += "<label>IP del tally<input type='text' name='ip' id='ip' pattern='" IPPAT "' value='" +
       cfg.ip.toString() + "'></label>";
  h += "<label>Subnet mask<input type='text' name='sub' id='sub' pattern='" IPPAT "' value='" +
       cfg.subnet.toString() + "'></label>";
  h += "<label>Gateway<input type='text' name='gw' id='gw' pattern='" IPPAT "' value='" +
       cfg.gateway.toString() + "'></label>";

  h += "<button type='submit'>Salva e riavvia</button></form>";
  h += F("<script>function t(){var d=document.getElementById('dhcp').checked;"
         "['ip','sub','gw'].forEach(function(i){document.getElementById(i).disabled=d;});"
         "document.getElementById('pass').disabled=document.getElementById('open').checked;}t();</script>");
  h += "</body></html>";
  return h;
}

String messagePage(const String& title, const String& msg, bool isError) {
  String h = pageHead(title);
  h += isError ? "<p class='err'>" : "<p>";
  h += msg;
  h += "</p>";
  if (isError) h += "<p><a href='javascript:history.back()'>&larr; Indietro</a></p>";
  h += "</body></html>";
  return h;
}

void handleRoot() {
  server.send(200, "text/html", settingsPage());
}

// ====== STATUS (JSON) ======
String jsonEsc(const String& s) {
  String o;
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((uint8_t)c < 0x20) o += ' ';
    else o += c;
  }
  return o;
}

// Stato del tally in JSON: lo usa la dashboard (via UDP) ed e' leggibile da browser su /status
String statusJson() {
  String tl = (lastMode == 2) ? "pgm" : (lastMode == 3) ? "pvw" : (lastMode == 4) ? "off" : "none";
  String j = "{";
  j += "\"id\":\"" + WiFi.macAddress() + "\",";
  j += "\"name\":\"" + jsonEsc(cfg.name) + "\",";
  j += "\"camera\":" + String(cfg.camera) + ",";
  j += "\"ip\":\"" + WiFi.localIP().toString() + "\",";
  j += "\"rssi\":" + String(WiFi.RSSI()) + ",";
  j += "\"atem\":" + String((atemStarted && atemSwitcher.isConnected()) ? "true" : "false") + ",";
  j += "\"source\":\"" + cfg.atem.toString() + "\",";
  j += "\"tally\":\"" + tl + "\"";
  j += "}";
  return j;
}

void handleStatus() {
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", statusJson());
}

// Discovery: la dashboard manda un broadcast UDP "TALLY_DISCOVER" sulla porta 9911,
// ogni tally risponde (unicast) con lo stesso JSON di /status
void handleDiscovery() {
  if (discoveryUdp.parsePacket() <= 0) return;
  char buf[32];
  int len = discoveryUdp.read(buf, sizeof(buf) - 1);
  if (len <= 0) return;
  buf[len] = 0;
  if (strcmp(buf, "TALLY_DISCOVER") != 0) return;
  discoveryUdp.beginPacket(discoveryUdp.remoteIP(), discoveryUdp.remotePort());
  discoveryUdp.print(statusJson());
  discoveryUdp.endPacket();
}


void handleSave() {
  String ssid = server.arg("ssid");  ssid.trim();
  String pass = server.arg("pass");
  String camS = server.arg("cam");   camS.trim();
  String devName = server.arg("name"); devName.trim();
  bool dhcp   = server.hasArg("dhcp");
  bool openNet = server.hasArg("open");
  bool mirror  = server.hasArg("mir");
  String rotS  = server.arg("rot");
  IPAddress atemIp, ip, sub, gw;
  int cam = 0;
  String err;

  if (devName.length() > 48)
    err = "Nome troppo lungo (massimo 24 caratteri).";
  else if (ssid.length() < 1 || ssid.length() > 32)
    err = "SSID non valido (da 1 a 32 caratteri).";
  else if (!openNet && pass.length() == 0 && (ssid != cfg.ssid || cfg.pass.length() == 0))
    err = "Inserisci la password della rete, oppure spunta \"Rete aperta\".";
  else if (!openNet && pass.length() > 0 && (pass.length() < 8 || pass.length() > 63))
    err = "La password deve avere da 8 a 63 caratteri.";
  else if (!parseCamera(camS, cam))
    err = "Il numero camera deve essere un numero intero da 1 a 99.";
  else if (!(rotS == "0" || rotS == "90" || rotS == "180" || rotS == "270"))
    err = "Rotazione non valida.";
  else if (!parseIP(server.arg("atem"), atemIp))
    err = "IP dell'ATEM non valido.";
  else if (!dhcp) {
    if (!parseIP(server.arg("ip"), ip))         err = "IP del tally non valido.";
    else if (!parseIP(server.arg("sub"), sub))  err = "Subnet mask non valida.";
    else if (!parseIP(server.arg("gw"), gw))    err = "Gateway non valido.";
    else if (!validMask(sub))                   err = "Subnet mask non valida (es. 255.255.255.0).";
    else if ((pack(ip) & pack(sub)) != (pack(gw) & pack(sub)))
                                                err = "Il gateway non e' nella stessa rete dell'IP.";
    else if (ip == atemIp) err = "L'IP dell'ATEM non puo' essere quello di questo tally.";
  }

  if (err.length()) {
    server.send(400, "text/html", messagePage("Errore", esc(err), true));
    return;
  }

  // Rete aperta = password vuota; campo vuoto senza spunta = si tiene la password attuale
  String newPass = openNet ? String("") : (pass.length() ? pass : cfg.pass);

  prefs.begin("tally", false);
  prefs.putString("name", devName);
  prefs.putString("ssid", ssid);
  prefs.putString("pass", newPass);
  prefs.putBool("dhcp", dhcp);
  if (!dhcp) {
    prefs.putUInt("ip",  (uint32_t)ip);
    prefs.putUInt("sub", (uint32_t)sub);
    prefs.putUInt("gw",  (uint32_t)gw);
  }
  prefs.putUInt("atem", (uint32_t)atemIp);
  prefs.putInt("cam", cam);
  prefs.putInt("rot", rotS.toInt());
  prefs.putBool("mir", mirror);
  prefs.end();

  server.send(200, "text/html", messagePage("Salvato",
    "Impostazioni salvate, il tally si riavvia. Se hai cambiato rete o IP, "
    "riconnettiti e riapri la pagina (indirizzo nuovo oppure <b>http://tally-cam" + String(cam) + ".local</b>).",
    false));
  delay(800);
  ESP.restart();
}

// ====== RETE ======
void startAP() {
  apMode = true;
  bool hasCreds = cfg.ssid.length() > 0;
  WiFi.mode(hasCreds ? WIFI_AP_STA : WIFI_AP);
  WiFi.softAP(AP_NAME);
  if (hasCreds) WiFi.begin(cfg.ssid.c_str(), wifiPass());  // continua a riprovare in background
  Serial.printf("Modalita' setup: rete \"%s\", pagina su http://%s\n",
                AP_NAME, WiFi.softAPIP().toString().c_str());
}

void connectWiFi() {
  WiFi.setHostname(hostName().c_str());
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);          // niente risparmio energetico: meno latenza, i broadcast arrivano sempre
  WiFi.setAutoReconnect(true);
  if (!cfg.dhcp) WiFi.config(cfg.ip, cfg.gateway, cfg.subnet);
  WiFi.begin(cfg.ssid.c_str(), wifiPass());

  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(250);

  if (WiFi.status() != WL_CONNECTED) startAP();
  else Serial.printf("WiFi ok, IP %s\n", WiFi.localIP().toString().c_str());
}

// Tieni premuto BOOT per 5 secondi: cancella la configurazione e riavvia
void checkResetButton() {
  static uint32_t pressedAt = 0;
  if (digitalRead(BOOT_PIN) == LOW) {
    if (pressedAt == 0) pressedAt = millis();
    else if (millis() - pressedAt > 5000) {
      prefs.begin("tally", false);
      prefs.clear();
      prefs.end();
      ESP.restart();
    }
  } else {
    pressedAt = 0;
  }
}

#define TALLY_FLAG_PROGRAM 1
#define TALLY_FLAG_PREVIEW 2

void setup() {
  Serial.begin(115200);
  pinMode(BOOT_PIN, INPUT_PULLUP);
  loadConfig();

  strip.begin();
  strip.setBrightness(BRIGHTNESS);
  show(0, BLUE);

  if (cfg.ssid.length() == 0) startAP();   // primo avvio: nessuna rete salvata
  else connectWiFi();

  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/status", HTTP_GET, handleStatus);
  server.begin();

  tallyServer.begin();
  discoveryUdp.begin(DISCOVERY_PORT);
}

void loop() {
  server.handleClient();
  checkResetButton();
  handleDiscovery();

  if (WiFi.status() != WL_CONNECTED) {
    atemStarted = false;
    tallyServer.resetTallyFlags();
    if (apMode) show(5, ORANGE);
    else        show(0, BLUE);
    return;
  }

  if (apMode) {                       // ora e' collegato: spegni la rete di setup
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    apMode = false;
  }

  if (!mdnsStarted && MDNS.begin(hostName().c_str())) mdnsStarted = true;

  if (!atemStarted) {
    atemSwitcher.begin(cfg.atem);
    atemSwitcher.connect();
    atemStarted = true;
  }

  atemSwitcher.runLoop();

  static bool relayLive = false;
  if (!atemSwitcher.isConnected()) {
    if (relayLive) {                 // sorgente persa: spegni anche i tally che dipendono da questo
      tallyServer.resetTallyFlags();
      tallyServer.runLoop();
      relayLive = false;
    }
    show(1, MAGENTA);
    return;
  }
  relayLive = true;

  // Inoltra lo stato tally agli altri tally che usano questo come "ATEM"
  int sources = atemSwitcher.getTallyByIndexSources();
  tallyServer.setTallySources(sources);
  for (int i = 0; i < sources; i++)
    tallyServer.setTallyFlag(i, atemSwitcher.getTallyByIndexTallyFlags(i));
  tallyServer.runLoop();

  int idx = cfg.camera - 1;
  uint8_t flags = 0;
  if (idx < atemSwitcher.getTallyByIndexSources())
    flags = atemSwitcher.getTallyByIndexTallyFlags(idx);

  if (flags & TALLY_FLAG_PROGRAM)      show(2, RED);     // program vince su preview
  else if (flags & TALLY_FLAG_PREVIEW) show(3, GREEN);
  else                                 show(4, BLACK);
}