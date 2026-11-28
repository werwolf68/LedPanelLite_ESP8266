// =========================================================================
// LedPanelLite_ESP8266 v6 — Облегчённая прошивка для LED-матрицы на ESP8266
// В папке со скетчем должны лежать оригинальные: fonts.h, palettes.h, weather.h
// Библиотеки: FastLED (рек. 3.6.0 или 3.7.0), ArduinoJson (v6 или v7)
// Настройки платы: NodeMCU 1.0 (ESP-12E Module), Flash Size: 4MB (FS:2MB OTA:~1019KB)
// Загружать папку data/ НЕ НУЖНО — веб-панель вшита в прошивку!
// =========================================================================

#define BIG_FONT 0        // Шрифт бегущей строки: 0 = 5x8, 1 = 10x16, 2 = 8x13
#define USE_ANIMATION 1   // Нужно для подключения weather.h
#define MAX_FRAMES_COUNT 20
#define MAX_LEDS 1024     // предел матрицы для ESP8266 (32x32): больше не хватит ОЗУ

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <ArduinoOTA.h>
#define PERF_DEBUG 0   // 1: раз в 5 с считать тайминги кадров (Serial 115200 и страница http://<IP>/api/perf); для обычной работы поставьте 0
#if PERF_DEBUG
  char perfBuf[240] = "статистика появится через 5 секунд после запуска";
#endif
#include <new>
#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <LittleFS.h>
#include <FastLED.h>
#include <ArduinoJson.h>
#include <time.h>

// Структура для совместимости с оригинальным weather.h
typedef struct {
  const uint16_t* frames[MAX_FRAMES_COUNT];
  int8_t   start_x, start_y;
  uint16_t options;
  uint8_t  frame_width, frame_height, row_draw_direction;
  uint16_t draw_frame_interval;
  uint8_t  draw_row_interval;
  uint16_t move_x_interval, move_y_interval, move_type;
  uint32_t transparent_color, background_first_color, background_color;
} animation_t;

#include "fonts.h"
#include "palettes.h"
#include "weather.h"

// ===================== КОНСТАНТЫ И ЭФФЕКТЫ =====================
enum EffID {
  EFF_CLOCK = 0, EFF_RAINBOW, EFF_FIRE, EFF_SNOW, EFF_RAIN, EFF_STARFALL,
  EFF_STARS, EFF_STARS2, EFF_LIGHTERS, EFF_CONFETTI, EFF_FIREWORKS,
  EFF_PACIFICA, EFF_PAINTBALL, EFF_SWIRL, EFF_WORMS, EFF_CUBE, EFF_SINUS,
  EFF_MUNCH, EFF_RUBIK, EFF_SHADOWS, EFF_FLICKER, EFF_STREAM, EFF_STRIPES,
  EFF_N_MADNESS, EFF_N_CLOUD, EFF_N_LAVA, EFF_N_PLASMA, EFF_N_RAINBOW,
  EFF_N_RSTRIP, EFF_N_ZEBRA, EFF_N_FOREST, EFF_N_OCEAN, EFF_WEATHER,
  EFF_COUNT
};

const char* const EFF_NAMES[EFF_COUNT] = {
  "Часы", "Радуга", "Огонь", "Снегопад", "Дождь", "Звездопад",
  "Звёзды", "Штора", "Светлячки", "Конфетти", "Фейерверк",
  "Северное сияние", "Пейнтбол", "Водоворот", "Червячки", "Кубик", "Синусы",
  "Вышиванка", "Кубик Рубика", "Тени", "Мерцание", "Поток", "Полосы",
  "Цветной шум", "Облака", "Лава", "Плазма", "Бензин на воде",
  "Павлин", "Зебра", "Шумящий лес", "Морской прибой", "Погода"
};

#if (BIG_FONT == 0)
  #define LET_WIDTH 5
  #define LET_HEIGHT 8
  #define SPACE 1
  #define read_char pgm_read_byte
#elif (BIG_FONT == 1)
  #define LET_WIDTH 10
  #define LET_HEIGHT 16
  #define SPACE 2
  #define read_char pgm_read_word
#else
  #define LET_WIDTH 8
  #define LET_HEIGHT 13
  #define SPACE 1
  #define read_char pgm_read_word
#endif

// ===================== СТРУКТУРЫ НАСТРОЕК =====================
struct Config {
  uint32_t magic    = 0x504E4C01;
  // Сеть
  char ssid[33]     = "";
  char pass[65]     = "";
  char apName[21]   = "PanelAP";
  char apPass[21]   = "12341234";
  char host[24]     = "WiFiPanel";
  bool useDHCP      = true;
  uint8_t ip[4]     = {192, 168, 0, 100};
  uint8_t gtw[4]    = {192, 168, 0, 1};
  // Матрица и железо (пины ESP8266 в нумерации GPIO: 4=D2, 5=D1, 16=D0)
  uint8_t width     = 16;
  uint8_t height    = 16;
  uint8_t mType     = 0;    // 0-зигзаг, 1-параллель
  uint8_t angle     = 1;    // 0-ЛН, 1-ЛВ, 2-ПВ, 3-ПН
  uint8_t dir       = 3;    // 0-вправо, 1-вверх, 2-влево, 3-вниз
  uint8_t colOrd    = 0;    // 0-GRB,1-RGB,2-RBG,3-GBR,4-BRG,5-BGR
  uint8_t ledPin    = 4;    // GPIO4 = D2
  uint16_t curLim   = 3000;
  uint8_t brightness= 64;
  bool btnEn        = true;
  uint8_t btnPin    = 5;    // GPIO5 = D1
  uint8_t btnType   = 1;    // 0-сенсор(HIGH), 1-кнопка(LOW)
  bool pwrEn        = false;
  uint8_t pwrPin    = 16;   // GPIO16 = D0
  bool pwrHi        = true;
  // Режим и автосмена
  bool demo         = true;
  bool rnd          = true;
  uint16_t autoSec  = 30;
  uint16_t idleMin  = 5;    // Возврат в авторежим (демо), минут (0 = выкл)
  // Время и часы (только на чёрном фоне)
  char ntp[40]      = "ntp3.vniiftri.ru";
  char tz[48]       = "MSK-3";
  uint32_t clkCol   = 0xFFFFFF;
  uint8_t nClkCol   = 0;    // 0-R,1-G,2-B,3-C,4-M,5-Y,6-W
  uint8_t nClkBr    = 20;
  bool clkRound     = true;
  bool clk12        = false;
  bool clkTemp      = true;
  // Погода
  uint8_t wSrc      = 2;    // 0-выкл, 1-Яндекс (через шлюз), 2-OpenWeatherMap
  char wCity[32]    = "Moscow";
  char wKey[40]     = "";
  uint16_t wPerMin  = 30;
  bool wFar         = false;
  // Бегущая строка
  bool txtEn        = true;
  uint16_t txtInt   = 120;
  uint8_t txtSpd    = 60;
  int8_t txtY       = 0;
  bool txtRnd       = false; // порядок строк: false - по кругу, true - случайно (каждая по разу за цикл)
  char otaPass[21]  = "ledpanel"; // пароль прошивки по воздуху (Arduino IDE); новые поля - только в конец
};

#define TEXT_SLOTS 30
// Старый формат (v4): строка внутри структуры. Нужен только для миграции и чтения старых бэкапов
struct TextSlotV4 {
  bool en          = false;
  char txt[100]    = "";
  uint32_t col     = 0xFFFFFF;
  bool rainbow     = false;
  int8_t bgEff     = -1;    // -1: текущий эффект, -2: чёрный фон, 0..EFF_COUNT-1: конкретный эффект
  bool cntOn       = false;
  uint16_t cntY    = 2027;
  uint8_t cntM     = 1, cntD = 1, cntH = 0, cntMin = 0;
  bool cntYearly   = true;
  bool schOn       = false;
  uint16_t schFY   = 2026; uint8_t schFM = 12, schFD = 1;
  uint16_t schTY   = 2026; uint8_t schTM = 12, schTD = 31;
  bool schYearly   = true;
  bool timeOn      = false;
  uint8_t tmFH     = 1, tmFM = 0;
  uint8_t tmTH     = 3, tmTM = 0;
};

// Новый формат: текст хранится отдельно (textStr), здесь только параметры.
// Новые поля добавлять ТОЛЬКО В КОНЕЦ структуры: файлы читаются с допуском по размеру.
struct TextSlot {
  bool en          = false;
  uint32_t col     = 0xFFFFFF;
  bool rainbow     = false;
  int8_t bgEff     = -1;    // -1: текущий эффект, -2: чёрный фон, 0..EFF_COUNT-1: конкретный эффект
  bool cntOn       = false;
  uint16_t cntY    = 2027;
  uint8_t cntM     = 1, cntD = 1, cntH = 0, cntMin = 0;
  bool cntYearly   = true;
  bool schOn       = false;
  uint16_t schFY   = 2026; uint8_t schFM = 12, schFD = 1;
  uint16_t schTY   = 2026; uint8_t schTM = 12, schTD = 31;
  bool schYearly   = true;
  bool timeOn      = false;
  uint8_t tmFH     = 1, tmFM = 0;
  uint8_t tmTH     = 3, tmTM = 0;
  // --- цепочки и гарантированный показ (добавлено позже: старые файлы читаются с допуском по размеру) ---
  uint8_t nxt      = 0;       // номер слота (1..30), который показать следом; 0 - цепочки нет
  uint16_t nxtSec  = 0;       // через сколько секунд после этой строки; 0 - через общий интервал
  bool chainOnly   = false;   // показывать только как продолжение цепочки, в общую очередь не входит
  bool guar        = false;   // гарантированно показать один раз за промежуток времени (timeOn)
};

struct TimerSlot {
  uint8_t h = 0, m = 0;
  int8_t act = -3;
  bool fired = false;
};

struct EffParam {
  uint8_t spd   = 120;
  uint8_t scale = 128;
  bool inDemo   = true;
};

// Заголовок файла резервной копии (.bin)
#define BACKUP_MAGIC 0x504E4C42UL
#define BACKUP_VER   5
struct BackupHeader {            // v5: размеры элементов записаны в файле, поэтому
  uint32_t magic;                // добавление полей в конец структур не ломает старые копии
  uint16_t ver;
  uint16_t szCfg;
  uint16_t szEff;                // размер одного EffParam
  uint16_t szTmr;                // размер одного TimerSlot
  uint16_t szTxt;                // размер одного TextSlot (без строки)
  uint8_t  nEff, nTmr, nTxt, pad;
};
struct BackupHeaderV4 {          // старый формат (ver=4), только для чтения
  uint32_t magic;
  uint16_t ver, szCfg, szEff, szTmr, szTxt;
};

// ===================== ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ =====================
Config cfg;
TextSlot texts[TEXT_SLOTS];
TimerSlot timers[6];
EffParam effP[EFF_COUNT];

ESP8266WebServer server(80);

CRGB* leds = nullptr;
uint16_t NUM_LEDS = 256;
uint8_t maxDim = 16, minDim = 16;

bool isOn = true;
bool isNightClock = false;
uint8_t curEff = EFF_FIRE;
bool loadingFlag = true;
bool needRestart = false;
uint32_t restartMs = 0;

uint32_t lastEffMs = 0, lastAutoMs = 0, lastIdleMs = 0, lastHalfSec = 0;
bool dotFlag = true;
uint8_t gHue = 0;

// Погода
bool weatherOk = false;
int8_t curTemp = 0;
String weatherDesc = "";
String weatherIcon = "";
int16_t weatherCode = 800;
bool weatherNight = false;
uint32_t weatherDueMs = 0;
bool weatherForce = true;
uint8_t dawnH = 7, dawnM = 0, duskH = 20, duskM = 0;

// Бегущая строка
bool textActive = false;
String activeText = "";
uint32_t activeTextCol = 0xFFFFFF;
bool activeTextRainbow = false;
int8_t activeTextBgEff = -1;
int8_t savedEffBeforeText = -1;
int16_t textOffset = 0;
uint32_t lastTextStepMs = 0, lastTextEndMs = 0;
int8_t lastTextIdx = -1;
int8_t chainNext = -1; uint16_t chainSec = 0; uint32_t chainVisited = 0;   // ожидающее звено цепочки, его задержка, уже показанные в цепочке
time_t slotLastShown[TEXT_SLOTS] = {0};   // когда слот показывали последний раз (для гарантированного показа)
uint32_t textShownMask = 0;   // слоты, уже показанные в текущем случайном цикле
String immediateText = "";
TextSlot previewSlot;          // "Посмотреть сейчас": строка из формы, без сохранения
String previewTxt = "";
bool previewPending = false;
CRGB* textOverlayBuf = nullptr;
uint16_t textOverlayCap = 0;
int8_t textOvLow = 0, textOvHigh = 0;

// Загрузка резервной копии
File restoreFile;
bool restoreErr = false;
String restoreMsg = "";

// Wi-Fi
bool apMode = false, mdnsOk = false, wifiGaveUp = false;
uint8_t wifiTries = 0;
uint32_t lastWifiTry = 0;
#define WIFI_MAX_TRIES 10   // после стольких неудачных попыток переподключения (раз в минуту) остаёмся в режиме AP

// Кнопка
bool btnLast = false, btnHold = false;
uint32_t btnDownMs = 0, btnUpMs = 0, btnStepMs = 0;
uint8_t btnClicks = 0;
bool brightDir = true;

// Буферы эффектов
uint8_t* eBuf1 = nullptr;
uint8_t* eBuf2 = nullptr;
int8_t*  eBuf3 = nullptr;

// Forward declaration
void releaseEffects();

// ===================== ТЕКСТЫ В RAM =====================
#define TEXT_MAX    608      // макс. байт в строке (с нулём): около 300 русских букв
#define TEXT_BUDGET 10240    // общий лимит байт на все строки в ОЗУ (кучи ESP8266 мало)
char* textStr[TEXT_SLOTS] = { nullptr };

const char* slotText(uint8_t i) { return (i < TEXT_SLOTS && textStr[i]) ? textStr[i] : ""; }

size_t textBytesUsed(int16_t except) {
  size_t t = 0;
  for (uint8_t i = 0; i < TEXT_SLOTS; i++) if (i != except && textStr[i]) t += strlen(textStr[i]) + 1;
  return t;
}

// 0 — ок, 2 — не хватило памяти / общего лимита. Слишком длинный текст обрезается по границе UTF-8 символа.
uint8_t setSlotText(uint8_t i, const char* s) {
  if (i >= TEXT_SLOTS) return 2;
  size_t len = strlen(s);
  if (len > TEXT_MAX - 1) {
    len = TEXT_MAX - 1;
    while (len > 0 && (((uint8_t)s[len]) & 0xC0) == 0x80) len--;
  }
  if (textBytesUsed(i) + len + 1 > TEXT_BUDGET) return 2;
  char* n = nullptr;
  if (len) {
    n = (char*)malloc(len + 1);
    if (!n) return 2;
    memcpy(n, s, len); n[len] = 0;
  }
  free(textStr[i]);
  textStr[i] = n;
  return 0;
}

static void copyV4(TextSlot& d, const TextSlotV4& v) {
  d.en = v.en; d.col = v.col; d.rainbow = v.rainbow; d.bgEff = v.bgEff;
  d.cntOn = v.cntOn; d.cntY = v.cntY; d.cntM = v.cntM; d.cntD = v.cntD; d.cntH = v.cntH; d.cntMin = v.cntMin; d.cntYearly = v.cntYearly;
  d.schOn = v.schOn; d.schFY = v.schFY; d.schFM = v.schFM; d.schFD = v.schFD;
  d.schTY = v.schTY; d.schTM = v.schTM; d.schTD = v.schTD; d.schYearly = v.schYearly;
  d.timeOn = v.timeOn; d.tmFH = v.tmFH; d.tmFM = v.tmFM; d.tmTH = v.tmTH; d.tmTM = v.tmTM;
}

// Читает часть файла: копирует min(dstSz, fileSz) байт, остаток пропускает
static bool rdPart(File& f, void* dst, size_t dstSz, size_t fileSz) {
  size_t n = min(dstSz, fileSz);
  if (n && f.read((uint8_t*)dst, n) != n) return false;
  if (fileSz > n && !f.seek(f.position() + (fileSz - n))) return false;
  return true;
}

// ===================== МАППИНГ КООРДИНАТ =====================
int16_t getPixelNumber(int8_t x, int8_t y) {
  if (x < 0 || x >= cfg.width || y < 0 || y >= cfg.height) return -1;
  uint8_t xx = x, yy = y, ww = cfg.width;
  if      (cfg.angle == 0 && cfg.dir == 0) { xx = x; yy = y; ww = cfg.width; }
  else if (cfg.angle == 0 && cfg.dir == 1) { xx = y; yy = x; ww = cfg.height; }
  else if (cfg.angle == 1 && cfg.dir == 0) { xx = x; yy = cfg.height - 1 - y; ww = cfg.width; }
  else if (cfg.angle == 1 && cfg.dir == 3) { xx = cfg.height - 1 - y; yy = x; ww = cfg.height; }
  else if (cfg.angle == 2 && cfg.dir == 2) { xx = cfg.width - 1 - x; yy = cfg.height - 1 - y; ww = cfg.width; }
  else if (cfg.angle == 2 && cfg.dir == 3) { xx = cfg.height - 1 - y; yy = cfg.width - 1 - x; ww = cfg.height; }
  else if (cfg.angle == 3 && cfg.dir == 2) { xx = cfg.width - 1 - x; yy = y; ww = cfg.width; }
  else if (cfg.angle == 3 && cfg.dir == 1) { xx = y; yy = cfg.width - 1 - x; ww = cfg.height; }
  return (yy % 2 == 0 || cfg.mType == 1) ? (yy * ww + xx) : (yy * ww + ww - 1 - xx);
}

uint16_t XY(uint8_t x, uint8_t y) {
  int16_t i = getPixelNumber(x, y);
  return i < 0 ? 0 : (uint16_t)i;
}

#if FASTLED_VERSION >= 3009000
#include "xymap.h"
uint16_t XYfunc(uint16_t x, uint16_t y, uint16_t, uint16_t) { return XY(x, y); }
XYMap* xyMapPtr = nullptr;
#endif

inline void drawPixelXY(int8_t x, int8_t y, CRGB c) {
  int16_t i = getPixelNumber(x, y);
  if (i >= 0 && i < NUM_LEDS) leds[i] = c;
}
inline CRGB getPixColorXY(int8_t x, int8_t y) {
  int16_t i = getPixelNumber(x, y);
  return (i >= 0 && i < NUM_LEDS) ? leds[i] : CRGB::Black;
}

void fader(uint8_t step) {
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    if (leds[i].r >= 8 || leds[i].g >= 8 || leds[i].b >= 8) leds[i].fadeToBlackBy(step);
    else leds[i] = 0;
  }
}
void shiftDown() {
  for (uint8_t x = 0; x < cfg.width; x++)
    for (uint8_t y = 0; y < cfg.height - 1; y++)
      drawPixelXY(x, y, getPixColorXY(x, y + 1));
}
void shiftDiag() {
  for (uint8_t y = 0; y < cfg.height - 1; y++)
    for (uint8_t x = cfg.width - 1; x > 0; x--)
      drawPixelXY(x, y, getPixColorXY(x - 1, y + 1));
}

// ===================== ШРИФТЫ ЦИФР (ЧАСЫ И ПОГОДА) =====================
const uint8_t font3x5[10][3] PROGMEM = {
  {0x1F,0x11,0x1F},{0x00,0x1F,0x00},{0x17,0x15,0x1D},{0x11,0x15,0x1F},{0x1C,0x04,0x1F},
  {0x1D,0x15,0x17},{0x1F,0x15,0x17},{0x10,0x10,0x1F},{0x1F,0x15,0x1F},{0x1D,0x15,0x1F}
};
const uint8_t font3x5_s[10][3] PROGMEM = {
  {0x0E,0x11,0x0E},{0x08,0x1F,0x00},{0x13,0x15,0x09},{0x11,0x15,0x0A},{0x18,0x04,0x1F},
  {0x1D,0x15,0x16},{0x0F,0x15,0x17},{0x10,0x13,0x1C},{0x0A,0x15,0x0A},{0x1D,0x15,0x1E}
};
const uint8_t font5x7[10][5] PROGMEM = {
  {0x3E,0x41,0x41,0x41,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},
  {0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},
  {0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},{0x36,0x49,0x49,0x49,0x36},
  {0x06,0x49,0x49,0x29,0x1E}
};

void drawDigit3x5(uint8_t d, int8_t X, int8_t Y, CRGB c) {
  if (d > 9) return;
  for (uint8_t x = 0; x < 3; x++) {
    uint8_t b = pgm_read_byte(cfg.clkRound ? &font3x5_s[d][x] : &font3x5[d][x]);
    for (uint8_t y = 0; y < 5; y++) if (b & (1 << y)) drawPixelXY(X + x, Y + y, c);
  }
}
void drawDigit5x7(uint8_t d, int8_t X, int8_t Y, CRGB c) {
  if (d > 9) return;
  for (uint8_t x = 0; x < 5; x++) {
    uint8_t b = pgm_read_byte(&font5x7[d][x]);
    for (uint8_t y = 0; y < 7; y++) if (b & (1 << (6 - y))) drawPixelXY(X + x, Y + y, c);
  }
}

uint32_t getTempColor(int8_t t) {
  if (t <= -20) return 0x0000FF;
  if (t <= -10) return 0x0077FF;
  if (t <= -4)  return 0x00FFFF;
  if (t <= 3)   return 0xB0B0B0;
  if (t <= 14)  return 0xAA5511;
  if (t <= 24)  return 0xFF6600;
  return 0xFF0000;
}

CRGB getNightColor(uint8_t idx) {
  uint8_t b = 255;   // яркость регулирует FastLED.setBrightness(nClkBr), иначе яркость применяется дважды
  switch (idx) {
    case 0: return CRGB(b, 0, 0);
    case 1: return CRGB(0, b, 0);
    case 2: return CRGB(0, 0, b);
    case 3: return CRGB(0, b, b);
    case 4: return CRGB(b, 0, b);
    case 5: return CRGB(b, b, 0);
    default: return CRGB(b, b, b);
  }
}

// ===================== ИНИЦИАЛИЗАЦИЯ FASTLED (ESP8266) =====================
#define ADD_PIN_CASE(P) case P: \
  switch (cfg.colOrd) { \
    case 1: FastLED.addLeds<WS2812B, P, RGB>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip); break; \
    case 2: FastLED.addLeds<WS2812B, P, RBG>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip); break; \
    case 3: FastLED.addLeds<WS2812B, P, GBR>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip); break; \
    case 4: FastLED.addLeds<WS2812B, P, BRG>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip); break; \
    case 5: FastLED.addLeds<WS2812B, P, BGR>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip); break; \
    default: FastLED.addLeds<WS2812B, P, GRB>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip); break; \
  } break;

uint8_t origW = 0, origH = 0; bool hwFallback = false;   // аварийный 8x8: исходный размер матрицы на диск не теряем

void initLeds() {
  NUM_LEDS = (uint16_t)cfg.width * cfg.height;
  maxDim = max(cfg.width, cfg.height);
  minDim = min(cfg.width, cfg.height);
  static CRGB ledsFallback[64];   // статический запас: аварийный режим 8x8 не зависит от кучи
  leds = new (std::nothrow) CRGB[NUM_LEDS];
  if (!leds) {   // не хватило памяти: аварийно работаем на 8x8, в сохраняемые настройки пишется исходный размер
    origW = cfg.width; origH = cfg.height; hwFallback = true;
    cfg.width = 8; cfg.height = 8;
    NUM_LEDS = 64; maxDim = minDim = 8;
    leds = ledsFallback;
  }
  #if FASTLED_VERSION >= 3009000
    alignas(XYMap) static uint8_t xyMapBuf[sizeof(XYMap)];   // размещаем в статической памяти: ошибки выделения быть не может
    xyMapPtr = new (xyMapBuf) XYMap(XYMap::constructWithUserFunction(cfg.width, cfg.height, XYfunc, 0));
  #endif
  switch (cfg.ledPin) {
    // Только надёжные для WS2812 пины (GPIO0/15 - загрузочные, GPIO16 - другой регистр). Меньше пинов = меньше размер прошивки
    ADD_PIN_CASE(5)  // D1
    ADD_PIN_CASE(4)  // D2
    ADD_PIN_CASE(2)  // D4
    ADD_PIN_CASE(14) // D5
    ADD_PIN_CASE(12) // D6
    ADD_PIN_CASE(13) // D7
    default: FastLED.addLeds<WS2812B, 4, GRB>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip); break;
  }
  FastLED.setBrightness(cfg.brightness);
  if (cfg.curLim > 0) FastLED.setMaxPowerInVoltsAndMilliamps(5, cfg.curLim);
  FastLED.setMaxRefreshRate(40, true);
  FastLED.clear(true);
}

// ===================== ХРАНЕНИЕ НАСТРОЕК (LittleFS) =====================
template<typename T>
bool loadBin(const char* path, T* data, size_t sz) {
  File f = LittleFS.open(path, "r");
  if (!f || f.size() != sz) { if (f) f.close(); return false; }
  f.read((uint8_t*)data, sz);
  f.close();
  return true;
}

template<typename T>
bool saveBin(const char* path, const T* data, size_t sz) {
  String tmp = String(path) + ".tmp";
  File f = LittleFS.open(tmp, "w");
  if (!f) return false;
  bool ok = f.write((const uint8_t*)data, sz) == sz;
  f.close();
  if (!ok) { LittleFS.remove(tmp); return false; }   // старый файл остаётся нетронутым
  if (!LittleFS.rename(tmp, path)) { LittleFS.remove(tmp); return false; }   // сбой питания: остаётся либо старый, либо новый файл целиком
  return true;
}

Config cfgForSave() { Config c = cfg; if (hwFallback) { c.width = origW; c.height = origH; } return c; }
bool saveConfig()  { Config c = cfgForSave(); return saveBin("/cfg.bin", &c, sizeof(c)); }
// Отложенная запись: ползунки в веб-панели шлют команды десятки раз в секунду, а запись во Flash блокирует
// плату на десятки миллисекунд (картинка замирает). Пишем один раз, когда изменения прекратились на 2,5 с.
bool cfgDirty = false, effDirty = false; uint32_t dirtyMs = 0;
inline void saveConfigLater()  { cfgDirty = true; dirtyMs = millis(); }
inline void saveEffectsLater() { effDirty = true; dirtyMs = millis(); }
bool saveEffects() { bool a = saveBin("/eff.bin", effP, sizeof(effP)); bool b = saveBin("/cur.bin", &curEff, sizeof(curEff)); return a && b; }
bool saveErr = false; uint32_t saveWait = 2500;   // saveErr: последняя запись не удалась; saveWait: задержка до (повторной) попытки
void flushSaves() {
  bool bad = false;
  if (effDirty) { if (saveEffects()) effDirty = false; else bad = true; }
  if (cfgDirty) { if (saveConfig()) cfgDirty = false; else bad = true; }
  saveErr = bad;
  saveWait = bad ? 30000UL : 2500UL;   // при сбое не долбим Flash: следующая попытка через 30 с
  dirtyMs = millis();
}
bool saveTimers()  { return saveBin("/tmr.bin", timers, sizeof(timers)); }

// Чтение с допуском по размеру: общий префикс копируется, новые поля остаются по умолчанию
bool loadBinPrefix(const char* path, void* data, size_t sz, size_t minSz = 1) {
  File f = LittleFS.open(path, "r");
  if (!f) return false;
  if ((size_t)f.size() < minSz) { f.close(); return false; }   // короче самой старой версии структуры: повреждён
  size_t n = min((size_t)f.size(), sz);
  bool ok = n > 0 && f.read((uint8_t*)data, n) == n;
  f.close();
  return ok;
}

static bool okLedPin(uint8_t p) { return p == 2 || p == 4 || p == 5 || p == 12 || p == 13 || p == 14; }
static bool okIoPin(uint8_t p)  { return p == 0 || p == 2 || p == 4 || p == 5 || p == 12 || p == 13 || p == 14 || p == 15 || p == 16; }

// Приводит настройки к допустимым: из-за них иначе возможен бутлуп (ленты нет, пины flash, огромная матрица)
void sanitizeConfig(Config& c) {
  c.ssid[sizeof(c.ssid) - 1] = 0; c.pass[sizeof(c.pass) - 1] = 0;
  c.apName[sizeof(c.apName) - 1] = 0; c.apPass[sizeof(c.apPass) - 1] = 0; c.host[sizeof(c.host) - 1] = 0;
  c.otaPass[sizeof(c.otaPass) - 1] = 0;
  if (strlen(c.otaPass) < 4) strlcpy(c.otaPass, "ledpanel", sizeof(c.otaPass));
  c.ntp[sizeof(c.ntp) - 1] = 0; c.tz[sizeof(c.tz) - 1] = 0;
  c.wCity[sizeof(c.wCity) - 1] = 0; c.wKey[sizeof(c.wKey) - 1] = 0;
  c.width  = constrain((int)c.width, 8, 128);
  c.height = constrain((int)c.height, 8, 128);
  if ((uint16_t)c.width * c.height > MAX_LEDS) { c.width = 16; c.height = 16; }
  if (c.mType > 1) c.mType = 0;
  if (c.angle > 3) c.angle = 1;
  if (c.dir > 3) c.dir = 3;
  if (c.colOrd > 5) c.colOrd = 0;
  if (!okLedPin(c.ledPin)) c.ledPin = 4;
  if (!okIoPin(c.btnPin)) c.btnPin = 5;
  if (!okIoPin(c.pwrPin)) c.pwrPin = 16;
  if (c.btnType > 1) c.btnType = 1;
  if (c.btnType == 1 && c.btnPin == 16) c.btnPin = 5;   // у GPIO16 нет INPUT_PULLUP, кнопка на нём без внешнего резистора даёт ложные нажатия
  if (c.btnEn && c.btnPin == c.ledPin) c.btnEn = false;   // пины не должны совпадать с лентой и друг с другом
  if (c.pwrEn && c.pwrPin == c.ledPin) c.pwrEn = false;
  if (c.btnEn && c.pwrEn && c.btnPin == c.pwrPin) c.pwrEn = false;
  if (c.brightness < 4) c.brightness = 4;
  if (!c.apName[0]) strlcpy(c.apName, "PanelAP", sizeof(c.apName));
  if (strlen(c.apPass) < 8) strlcpy(c.apPass, "12341234", sizeof(c.apPass));   // softAP не стартует с паролем < 8 символов
  if (!c.host[0]) strlcpy(c.host, "WiFiPanel", sizeof(c.host));
  if (!c.ntp[0]) strlcpy(c.ntp, "pool.ntp.org", sizeof(c.ntp));
  if (!c.tz[0]) strlcpy(c.tz, "MSK-3", sizeof(c.tz));
  if (c.nClkCol > 6) c.nClkCol = 0;
  if (c.wSrc > 2) c.wSrc = 0;
  if (c.wPerMin < 5) c.wPerMin = 5;
  if (c.autoSec < 5) c.autoSec = 5;
  c.txtSpd = constrain((int)c.txtSpd, 10, 250);
  c.txtY = constrain((int)c.txtY, -16, 16);
}

// Поля, добавленные позже, в старых файлах могут содержать мусор из выравнивания: приводим к допустимым значениям
void sanitizeSlot(TextSlot& t) {
  if (t.nxt > TEXT_SLOTS) t.nxt = 0;
  if (t.nxtSec > 65000) t.nxtSec = 0;
  t.chainOnly = *(const uint8_t*)&t.chainOnly != 0;
  t.guar      = *(const uint8_t*)&t.guar != 0;
}

// ---- строки: по файлу на слот (/t0.bin ... /t29.bin): [размер meta][meta][текст без нуля] ----
bool saveTextSlot1(uint8_t i) {
  if (i >= TEXT_SLOTS) return false;
  char p[16]; snprintf(p, sizeof(p), "/t%u.bin", i);
  char pt[20]; snprintf(pt, sizeof(pt), "/t%u.tmp", i);
  File f = LittleFS.open(pt, "w");
  if (!f) return false;
  uint8_t ms = sizeof(TextSlot);
  const char* t = slotText(i);
  size_t len = strlen(t);
  bool ok = f.write(&ms, 1) == 1 && f.write((const uint8_t*)&texts[i], ms) == ms && (len == 0 || f.write((const uint8_t*)t, len) == len);
  f.close();
  if (!ok) { LittleFS.remove(pt); return false; }   // не оставляем полузаписанный файл, прежний слот цел
  if (!LittleFS.rename(pt, p)) { LittleFS.remove(pt); return false; }
  return true;
}

bool saveTexts() {
  bool ok = true;
  for (uint8_t i = 0; i < TEXT_SLOTS; i++) if (!saveTextSlot1(i)) ok = false;
  return ok;
}
// Если миграция не смогла записать тексты, /txt.bin остался источником. Первое же сохранение из панели
// пишет все слоты и снимает источник, иначе при следующей загрузке старые тексты затёрли бы новые.
bool migWriteFail = false;
bool saveTextSlot(uint8_t i) {
  if (migWriteFail) {
    if (!saveTexts()) return false;
    LittleFS.remove("/txt.bin"); migWriteFail = false; return true;
  }
  return saveTextSlot1(i);
}

bool loadTextSlot(uint8_t i) {
  char p[16]; snprintf(p, sizeof(p), "/t%u.bin", i);
  File f = LittleFS.open(p, "r");
  if (!f) return false;
  size_t sz = f.size();
  uint8_t ms = 0;
  if (sz < 2 || f.read(&ms, 1) != 1 || ms == 0 || 1 + (size_t)ms > sz) { f.close(); return false; }
  TextSlot t;
  if (!rdPart(f, &t, sizeof(t), ms)) { f.close(); return false; }
  size_t len = sz - 1 - ms;
  if (len > TEXT_MAX - 1) len = TEXT_MAX - 1;
  char* str = nullptr;
  if (len) {
    str = (char*)malloc(len + 1);
    if (!str) { f.close(); return false; }
    if (f.read((uint8_t*)str, len) != len) { free(str); f.close(); return false; }
    str[len] = 0;
  }
  f.close();
  sanitizeSlot(t);
  texts[i] = t;
  free(textStr[i]);
  textStr[i] = str;
  return true;
}

// Миграция со старого формата v4: один файл /txt.bin со структурами по 100 байт текста
bool migrateTextsV4() {
  File f = LittleFS.open("/txt.bin", "r");
  if (!f || f.size() != sizeof(TextSlotV4) * TEXT_SLOTS) { if (f) f.close(); return false; }
  uint8_t got = 0;
  for (uint8_t i = 0; i < TEXT_SLOTS; i++) {
    TextSlotV4 v;
    if (f.read((uint8_t*)&v, sizeof(v)) != sizeof(v)) break;
    v.txt[sizeof(v.txt) - 1] = 0;
    copyV4(texts[i], v);
    if (setSlotText(i, v.txt) != 0) break;   // не хватило памяти или лимита текстов: миграцию отменяем
    got++;
  }
  f.close();
  if (got != TEXT_SLOTS) {   // чтение оборвалось: ничего не принимаем и исходный файл не трогаем
    for (uint8_t i = 0; i < TEXT_SLOTS; i++) { texts[i] = TextSlot(); setSlotText(i, ""); }
    return false;
  }
  if (saveTexts()) LittleFS.remove("/txt.bin");
  else {   // запись не удалась: убираем частично записанные /tN.bin, исходный /txt.bin оставляем - миграция повторится при следующей загрузке
    for (uint8_t i = 0; i < TEXT_SLOTS; i++) { char q[16]; snprintf(q, sizeof(q), "/t%u.bin", i); LittleFS.remove(q); }
    migWriteFail = true;
  }
  return true;
}

void defaultTexts(bool persist = true) {
  texts[0].en = true;
  setSlotText(0, "До Нового года осталось");
  texts[0].col = 0x00D0FF; texts[0].bgEff = EFF_FIREWORKS;
  texts[0].cntOn = true; texts[0].cntM = 1; texts[0].cntD = 1; texts[0].cntYearly = true;
  texts[0].schOn = true; texts[0].schFM = 12; texts[0].schFD = 1; texts[0].schTM = 12; texts[0].schTD = 31; texts[0].schYearly = true;

  texts[1].en = true;
  setSlotText(1, "Сейчас {T}, на улице {W} {C}");
  texts[1].col = 0xFFFFFF; texts[1].bgEff = -1;

  texts[2].en = true;
  setSlotText(2, "Почему уже {T}, а ты всё не спишь?");
  texts[2].col = 0xFFAA00; texts[2].bgEff = EFF_STARS;
  texts[2].timeOn = true; texts[2].tmFH = 1; texts[2].tmFM = 0; texts[2].tmTH = 3; texts[2].tmTM = 0;
  if (persist) saveTexts();
}

bool fsOk = true;   // false: LittleFS не смонтирована; форматирование только по подтверждению в веб-панели

void loadAll() {
  fsOk = LittleFS.begin();
  for (uint8_t k = 0; !fsOk && k < 3; k++) { delay(200); ESP.wdtFeed(); fsOk = LittleFS.begin(); }   // временный сбой не должен стирать данные
  if (!fsOk) Serial.println(F("LittleFS: не смонтирована, работаем с настройками по умолчанию без сохранения"));
  Config tmp;
  if (loadBinPrefix("/cfg.bin", &tmp, sizeof(tmp), offsetof(Config, txtEn)) && tmp.magic == 0x504E4C01) { cfg = tmp; sanitizeConfig(cfg); }
  else if (fsOk) saveConfig();

  if (!loadBinPrefix("/eff.bin", effP, sizeof(effP)) && fsOk) saveEffects();
  if (!loadBinPrefix("/cur.bin", &curEff, sizeof(curEff)) || curEff >= EFF_COUNT) curEff = EFF_FIRE;
  if (!loadBinPrefix("/tmr.bin", timers, sizeof(timers)) && fsOk) saveTimers();

  // Пока существует /txt.bin, он - источник миграции: если питание пропало посреди переноса, перенос повторится целиком.
  // Файл удаляется только после успешной записи всех слотов.
  bool any = false;
  bool hasOld = fsOk && LittleFS.exists("/txt.bin");
  if (hasOld && migrateTextsV4()) any = true;
  else {
    for (uint8_t i = 0; i < TEXT_SLOTS; i++) if (loadTextSlot(i)) any = true;
    if (!any) defaultTexts(!hasOld);   // старый файл не прочитан: умолчания только в памяти, файл сохраняем
  }
}

// ===================== ВРЕМЯ И ПОГОДА =====================
bool timeReady() {
  time_t now = time(nullptr);
  return now > 1600000000;
}

void setupTime() {
  configTzTime(cfg.tz, cfg.ntp, "pool.ntp.org");
}

String urlEncode(const char* s) {
  String o; char buf[4];
  for (; *s; s++) {
    uint8_t c = (uint8_t)*s;
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
    else { snprintf(buf, sizeof(buf), "%%%02X", c); o += buf; }
  }
  return o;
}

// src — String или поток: фильтр оставляет только нужные поля, так что документ маленький
template<typename TIn>
bool parseWeather(TIn& src) {
  #if ARDUINOJSON_VERSION_MAJOR >= 7
    JsonDocument doc, filter;
  #else
    DynamicJsonDocument doc(2048);
    StaticJsonDocument<384> filter;
  #endif
  if (cfg.wSrc == 1) {
    filter["clocks"][cfg.wCity]["weather"]["temp"] = true;
    filter["clocks"][cfg.wCity]["weather"]["icon"] = true;
    filter["clocks"][cfg.wCity]["isNight"] = true;
    filter["clocks"][cfg.wCity]["sunrise"] = true;
    filter["clocks"][cfg.wCity]["sunset"] = true;
  } else {
    filter["main"]["temp"] = true;
    filter["weather"][0]["description"] = true;
    filter["weather"][0]["icon"] = true;
    filter["weather"][0]["id"] = true;
    filter["sys"]["sunrise"] = true;
    filter["sys"]["sunset"] = true;
    filter["timezone"] = true;
  }
  if (deserializeJson(doc, src, DeserializationOption::Filter(filter))) return false;

  if (cfg.wSrc == 1) {
    JsonObject cl = doc["clocks"][cfg.wCity];
    if (cl.isNull()) return false;
    curTemp = cl["weather"]["temp"] | 0;
    weatherIcon = cl["weather"]["icon"] | "skc-d";
    weatherNight = cl["isNight"] | false;
    String sr = cl["sunrise"] | "07:00", ss = cl["sunset"] | "20:00";
    dawnH = sr.substring(0,2).toInt(); dawnM = sr.substring(3,5).toInt();
    duskH = ss.substring(0,2).toInt(); duskM = ss.substring(3,5).toInt();
    const String& ic = weatherIcon;
    bool minus = ic.indexOf("minus") >= 0;
    if      (ic.indexOf("-ts") >= 0) weatherDesc = "гроза";
    else if (ic.indexOf("-ra") >= 0) weatherDesc = minus ? "небольшой дождь" : "дождь";
    else if (ic.indexOf("-sn") >= 0) weatherDesc = minus ? "небольшой снег" : "снег";
    else if (ic.startsWith("fg"))    weatherDesc = "туман";
    else if (ic == "bl")             weatherDesc = "метель";
    else if (ic.startsWith("skc"))   weatherDesc = "ясно";
    else if (ic.startsWith("ovc"))   weatherDesc = "пасмурно";
    else                             weatherDesc = "облачно";
    weatherOk = true;
    return true;
  }
  if (doc["main"]["temp"].isNull()) return false;
  curTemp = round(doc["main"]["temp"].as<float>());
  weatherDesc = doc["weather"][0]["description"] | "";
  weatherIcon = doc["weather"][0]["icon"] | "01d";
  weatherCode = doc["weather"][0]["id"] | 800;
  weatherNight = weatherIcon.endsWith("n");
  int32_t tzOff = doc["timezone"] | 0;
  time_t sr0 = doc["sys"]["sunrise"] | 0, ss0 = doc["sys"]["sunset"] | 0;
  if (sr0 > 0 && ss0 > 0) {   // без восхода/заката в ответе прежнее время не затираем
    time_t sr = sr0 + tzOff, ss = ss0 + tzOff;
    struct tm t1, t2;
    gmtime_r(&sr, &t1); gmtime_r(&ss, &t2);
    dawnH = t1.tm_hour; dawnM = t1.tm_min;
    duskH = t2.tm_hour; duskM = t2.tm_min;
  }
  weatherOk = true;
  return true;
}

void fetchWeather() {
  // Следующий запрос ставим сразу: ранние return не должны вызывать повтор на каждой итерации loop
  weatherForce = false;
  weatherDueMs = millis() + (uint32_t)cfg.wPerMin * 60000UL;
  if (WiFi.status() != WL_CONNECTED || cfg.wSrc == 0) return;
  if (cfg.wSrc == 2 && strlen(cfg.wKey) < 8) return;
  if (strlen(cfg.wCity) == 0) return;

  String url;
  if (cfg.wSrc == 1) {
    url = "http://95.163.236.70/http2https.php?https://yandex.com/time/sync.json?geo=" + urlEncode(cfg.wCity) + "&lang=ru";
  } else {
    bool isNum = true;
    for (size_t i = 0; i < strlen(cfg.wCity); i++) if (!isdigit((uint8_t)cfg.wCity[i])) isNum = false;
    url = "http://api.openweathermap.org/data/2.5/weather?";
    url += isNum ? "id=" : "q=";
    url += urlEncode(cfg.wCity) + "&units=metric&lang=ru&appid=" + urlEncode(cfg.wKey);
  }

  bool ok = false;
  {
    WiFiClient client;
    HTTPClient http;
    if (http.begin(client, url)) {
      http.setTimeout(4000);
      if (http.GET() == HTTP_CODE_OK) {
        if (http.getSize() > 0) ok = parseWeather(http.getStream());   // известная длина: парсим потоком без копии в String
        else { String payload = http.getString(); ok = parseWeather(payload); }   // chunked
      }
      http.end();
    }
  }
  if (!ok) weatherDueMs = millis() + 60000UL;   // при ошибке повтор через минуту
}

// ===================== ЧАСЫ НА ЧЁРНОМ ЭКРАНЕ =====================
void drawTempAt(int8_t cx, int8_t y, bool big) {
  int16_t th = cfg.wFar ? (int16_t)(round(curTemp * 9.0 / 5.0) + 32) : (int16_t)curTemp;
  th = constrain(th, -99, 99);   // на экране помещаются только две цифры
  uint8_t t = abs(th), d10 = t / 10, d01 = t % 10;
  CRGB col = isNightClock ? getNightColor(cfg.nClkCol) : CRGB(getTempColor(curTemp));
  int8_t w = (big ? 5 : 3) + (d10 ? (big ? 6 : 4) : 0) + (th != 0 ? 4 : 0) + 3;
  int8_t x = cx - w / 2;
  if (th != 0) {
    for (int8_t i = 0; i < 3; i++) drawPixelXY(x + i, y + (big ? 3 : 2), col);
    if (th > 0) { drawPixelXY(x + 1, y + (big ? 2 : 1), col); drawPixelXY(x + 1, y + (big ? 4 : 3), col); }
    x += 4;
  }
  if (d10) { big ? drawDigit5x7(d10, x, y, col) : drawDigit3x5(d10, x, y, col); x += (big ? 6 : 4); }
  big ? drawDigit5x7(d01, x, y, col) : drawDigit3x5(d01, x, y, col);
  x += (big ? 6 : 4);
  drawPixelXY(x, y + (big ? 5 : 4), col); drawPixelXY(x + 1, y + (big ? 5 : 4), col);
  drawPixelXY(x, y + (big ? 4 : 3), col); drawPixelXY(x + 1, y + (big ? 4 : 3), col);
}

void clockRoutine() {
  FastLED.clear();
  if (!timeReady()) return;
  time_t now = time(nullptr);
  struct tm t; localtime_r(&now, &t);
  uint8_t hh = t.tm_hour, mm = t.tm_min;
  if (cfg.clk12) { hh %= 12; if (hh == 0) hh = 12; }
  CRGB col = isNightClock ? getNightColor(cfg.nClkCol) : CRGB(cfg.clkCol);
  bool big = (cfg.width >= 24 && cfg.height >= 7);   // 5x7: 4 цифры по 5 + 3 интервала + двоеточие = 24 колонки
  bool twoRow = cfg.clkTemp && weatherOk && (cfg.height >= (big ? 15 : 11));
  int8_t cy = twoRow ? (cfg.height / 2 + 1) : ((cfg.height - (big ? 7 : 5)) / 2);

  if (cfg.width >= 15) {
    int8_t cw = big ? 24 : 15;
    int8_t x = (cfg.width - cw) / 2;
    if (big) {
      if (hh / 10) drawDigit5x7(hh / 10, x, cy, col);
      drawDigit5x7(hh % 10, x + 6, cy, col);
      if (dotFlag) { drawPixelXY(x + 11, cy + 1, col); drawPixelXY(x + 11, cy + 5, col); }
      drawDigit5x7(mm / 10, x + 13, cy, col);
      drawDigit5x7(mm % 10, x + 19, cy, col);
    } else {
      if (hh / 10) drawDigit3x5(hh / 10, x, cy, col);
      drawDigit3x5(hh % 10, x + 4, cy, col);
      if (dotFlag) { drawPixelXY(x + 7, cy + 1, col); drawPixelXY(x + 7, cy + 3, col); }
      drawDigit3x5(mm / 10, x + 8, cy, col);
      drawDigit3x5(mm % 10, x + 12, cy, col);
    }
    if (twoRow) drawTempAt(cfg.width / 2, cy - (big ? 8 : 6), big);
  } else if (cfg.height >= 11) {
    int8_t x = (cfg.width - 7) / 2, y = (cfg.height - 11) / 2;
    drawDigit3x5(hh / 10, x, y + 6, col); drawDigit3x5(hh % 10, x + 4, y + 6, col);
    drawDigit3x5(mm / 10, x, y, col);     drawDigit3x5(mm % 10, x + 4, y, col);
    if (dotFlag) drawPixelXY(x + 3, y + 5, col);
  } else if (cfg.width >= 7 && cfg.height >= 5) {   // совсем маленькая матрица: часы и минуты по очереди (точка в углу - минуты)
    int8_t x = (cfg.width - 7) / 2, y = (cfg.height - 5) / 2;
    bool showMin = (millis() / 3000) & 1;
    uint8_t v = showMin ? mm : hh;
    drawDigit3x5(v / 10, x, y, col); drawDigit3x5(v % 10, x + 4, y, col);
    if (showMin) drawPixelXY(0, 0, col);
  }
}

// ===================== БЕГУЩАЯ СТРОКА (ЧЕРЕЗ МЕНЮ) =====================
String decl(int n, const char* f1, const char* f2, const char* f5) {
  int n100 = n % 100, n10 = n % 10;
  if (n100 >= 11 && n100 <= 19) return String(n) + " " + f5;
  if (n10 == 1) return String(n) + " " + f1;
  if (n10 >= 2 && n10 <= 4) return String(n) + " " + f2;
  return String(n) + " " + f5;
}

bool checkSlotSchedule(const TextSlot& s, const struct tm& nowTm) {
  if (!s.schOn) return true;
  if (s.schYearly) {
    int cur = (nowTm.tm_mon + 1) * 100 + nowTm.tm_mday;
    int fm  = s.schFM * 100 + s.schFD;
    int to  = s.schTM * 100 + s.schTD;
    return (fm <= to) ? (cur >= fm && cur <= to) : (cur >= fm || cur <= to);
  } else {
    uint32_t cur = (nowTm.tm_year + 1900) * 10000UL + (nowTm.tm_mon + 1) * 100 + nowTm.tm_mday;
    uint32_t fm  = s.schFY * 10000UL + s.schFM * 100 + s.schFD;
    uint32_t to  = s.schTY * 10000UL + s.schTM * 100 + s.schTD;
    return cur >= fm && cur <= to;
  }
}

bool checkSlotTime(const TextSlot& s, const struct tm& nowTm) {
  if (!s.timeOn) return true;
  int cur = nowTm.tm_hour * 60 + nowTm.tm_min;
  int fm  = s.tmFH * 60 + s.tmFM;
  int to  = s.tmTH * 60 + s.tmTM;
  return (fm <= to) ? (cur >= fm && cur <= to) : (cur >= fm || cur <= to);
}

// Формат обратного отсчёта:
// > 7 дней: только дни
// 1..7 дней: дни и часы
// < 1 дня: часы и минуты (если < 1 мин — секунды)
String buildCountdown(const TextSlot& s) {
  if (!timeReady()) return "";
  time_t now = time(nullptr);
  struct tm t; localtime_r(&now, &t);
  struct tm tgt = {};
  tgt.tm_year = (s.cntYearly ? t.tm_year + 1900 : s.cntY) - 1900;
  tgt.tm_mon  = s.cntM - 1;
  tgt.tm_mday = s.cntD;
  tgt.tm_hour = s.cntH;
  tgt.tm_min  = s.cntMin;
  tgt.tm_isdst = -1;
  time_t tEvent = mktime(&tgt);
  for (uint8_t g = 0; s.cntYearly && tEvent <= now && g < 200; g++) {   // ежегодное событие: переносим на ближайший будущий год
    tgt.tm_year++;
    tEvent = mktime(&tgt);
  }
  if (tEvent <= now) return "0 минут";
  uint32_t diff = tEvent - now;
  uint16_t d = diff / 86400; diff %= 86400;
  uint8_t  h = diff / 3600;  diff %= 3600;
  uint8_t  m = diff / 60;    uint8_t sec = diff % 60;

  if (d > 7) {
    if (h > 0 || m > 0 || sec > 0) d++;
    return decl(d, "день", "дня", "дней");
  }
  if (d >= 1) {
    if (m >= 30 && h < 23) h++;
    return decl(d, "день", "дня", "дней") + (h ? " " + decl(h, "час", "часа", "часов") : String(""));
  }
  if (h > 0) {
    if (sec > 0) { m++; if (m == 60) { m = 0; h++; } }
    return decl(h, "час", "часа", "часов") + (m ? " " + decl(m, "минута", "минуты", "минут") : String(""));
  }
  if (m > 0) return decl(m, "минута", "минуты", "минут");
  return decl(sec, "секунда", "секунды", "секунд");
}

String expandSimpleTags(String str, const TextSlot* slot) {
  if (timeReady()) {
    time_t now = time(nullptr);
    struct tm t; localtime_r(&now, &t);
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d", t.tm_hour, t.tm_min);
    str.replace("{T}", buf);
    snprintf(buf, sizeof(buf), "%02d.%02d.%04d", t.tm_mday, t.tm_mon + 1, t.tm_year + 1900);
    str.replace("{D}", buf);
  } else {
    str.replace("{T}", "--:--"); str.replace("{D}", "--.--.----");
  }
  if (weatherOk) {
    str.replace("{W}", weatherDesc);
    int16_t th = cfg.wFar ? (int16_t)(round(curTemp * 9.0 / 5.0) + 32) : (int16_t)curTemp;
    String ts = (th > 0 ? "+" : "") + String(th) + "°" + (cfg.wFar ? "F" : "C");
    str.replace("{C}", ts);
  } else {
    str.replace("{W}", ""); str.replace("{C}", "");
  }
  if (slot && slot->cntOn) {
    String cd = buildCountdown(*slot);
    if (str.indexOf("{R}") >= 0) str.replace("{R}", cd);
    else if (cd.length()) str += " " + cd;
  } else {
    str.replace("{R}", "");
  }
  return str;
}

int32_t getFontCol(uint8_t font, uint8_t modif, uint8_t row) {
  font = font - '0' + 16;
  if (font <= 94) return read_char(&fontHEX[font][row]);
  if (modif == 209 && font == 113) return read_char(&fontHEX[132][row]); // ё
  if (modif == 208 && font == 97)  return read_char(&fontHEX[100][row]); // Ё
  if ((modif == 208 || modif == 209) && font >= 112 && font <= 159) return read_char(&fontHEX[font - 17][row]);
  if ((modif == 208 || modif == 209) && font >= 96  && font <= 111) return read_char(&fontHEX[font + 47][row]);
  if (modif == 194 && font == 144) return read_char(&fontHEX[159][row]); // °
  return -1;
}

void drawTextLetter(uint8_t idx, uint8_t letter, uint8_t modif, int16_t offX) {
  if (offX < -LET_WIDTH || offX > cfg.width) return;
  int8_t lh = min((int)LET_HEIGHT, (int)cfg.height);
  int8_t offY = (cfg.height - lh) / 2 + cfg.txtY;
  CRGB col = activeTextRainbow ? CRGB(CHSV(idx * 25 + gHue, 255, 255)) : CRGB(activeTextCol);
  int8_t s = offX < 0 ? -offX : 0;
  int8_t f = (offX > cfg.width - LET_WIDTH) ? (cfg.width - offX) : LET_WIDTH;
  for (int8_t i = s; i < f; i++) {
    int32_t b = getFontCol(letter, modif, i);
    if (b < 0) return;
    for (int8_t j = 0; j < lh; j++) {
      if (b & (1 << (lh - 1 - j))) drawPixelXY(offX + i, offY + j, col);
    }
  }
}

void freeTextOverlay() {
  if (textOverlayBuf) { delete[] textOverlayBuf; textOverlayBuf = nullptr; }
  textOverlayCap = 0;
}

void saveTextOverlay() {
  if (activeTextBgEff == -2) return;
  int8_t lh = min((int)LET_HEIGHT, (int)cfg.height);
  int8_t offY = (cfg.height - lh) / 2 + cfg.txtY;
  textOvLow  = max((int8_t)0, offY);
  textOvHigh = min((int8_t)(cfg.height - 1), (int8_t)(offY + lh - 1));
  if (textOvHigh < textOvLow) return;
  uint16_t sz = (uint16_t)cfg.width * (textOvHigh - textOvLow + 1);
  if (textOverlayBuf && sz > textOverlayCap) freeTextOverlay();   // txtY изменили на лету: видимых строк стало больше
  if (!textOverlayBuf) { textOverlayBuf = new CRGB[sz]; textOverlayCap = textOverlayBuf ? sz : 0; }
  if (!textOverlayBuf) { activeTextBgEff = -2; return; }   // нет памяти для подложки: остаток строки идёт на чёрном фоне
  uint16_t k = 0;
  for (uint8_t x = 0; x < cfg.width; x++)
    for (int8_t y = textOvLow; y <= textOvHigh; y++)
      textOverlayBuf[k++] = getPixColorXY(x, y);
}

void restoreTextOverlay() {
  if (!textOverlayBuf || activeTextBgEff == -2) return;
  uint16_t k = 0;
  for (uint8_t x = 0; x < cfg.width; x++)
    for (int8_t y = textOvLow; y <= textOvHigh; y++)
      drawPixelXY(x, y, textOverlayBuf[k++]);
}

void stopRunningText() {
  textActive = false;
  freeTextOverlay();
  if (savedEffBeforeText >= 0 && savedEffBeforeText < EFF_COUNT) {
    releaseEffects();
    curEff = savedEffBeforeText;
    savedEffBeforeText = -1;
    loadingFlag = true;
    FastLED.clear();
  } else if (activeTextBgEff == -2) {   // строка шла на чёрном фоне: экран очищен, эффекту нужна повторная инициализация
    releaseEffects();
    loadingFlag = true;
  }
  lastTextEndMs = millis();
}

// Шрифт знает ASCII и 2-байтную кириллицу. Частые 3-байтные знаки заменяем, остальные (эмодзи и т.п.) отбрасываем,
// иначе каждый оставляет пустые знакоместа.
String normUtf8(const String& in) {
  String out; out.reserve(in.length());
  size_t L = in.length();
  for (size_t i = 0; i < L;) {
    uint8_t c = in[i];
    if (c < 0xE0) { out += (char)c; i++; continue; }
    uint8_t n = (c < 0xF0) ? 3 : 4;
    if (i + n > L) break;
    if (c == 0xE2 && n == 3) {
      uint8_t b1 = in[i + 1], b2 = in[i + 2];
      if (b1 == 0x80) {
        if (b2 >= 0x90 && b2 <= 0x95) out += '-';
        else if (b2 == 0xA6) out += "...";
        else if (b2 == 0x98 || b2 == 0x99 || b2 == 0x9A) out += '\'';
        else if (b2 == 0x9C || b2 == 0x9D || b2 == 0x9E) out += '"';
        else if (b2 == 0xA2) out += '*';
      } else if (b1 == 0x84 && b2 == 0x96) out += 'N';
    }
    i += n;
  }
  return out;
}

// Запуск строки: общий код для очереди слотов и для предпросмотра
void beginText(const String& raw, const TextSlot& sl) {
  activeText = normUtf8(expandSimpleTags(raw, &sl));
  if (activeText.length() == 0) { lastTextEndMs = millis(); return; }   // нечего показывать: не запускаем пустой скролл
  activeTextCol = sl.col;
  activeTextRainbow = sl.rainbow;
  activeTextBgEff = sl.bgEff;
  savedEffBeforeText = -1;
  if (activeTextBgEff >= 0 && activeTextBgEff < EFF_COUNT && activeTextBgEff != curEff) {
    savedEffBeforeText = curEff;
    releaseEffects();
    curEff = activeTextBgEff;
    loadingFlag = true;
    FastLED.clear();
  }
  textOffset = cfg.width;
  textActive = true;
}

// Запуск слота из очереди. Если у слота задано продолжение - взводим звено цепочки.
void showTextSlot(uint8_t i, bool viaChain) {
  lastTextIdx = i;
  if (!viaChain) chainVisited = 0;
  chainVisited |= (1UL << i);
  if (cfg.txtRnd) textShownMask |= (1UL << i);
  slotLastShown[i] = timeReady() ? time(nullptr) : 0;
  uint8_t n = texts[i].nxt;
  if (n >= 1 && n <= TEXT_SLOTS && !(chainVisited & (1UL << (n - 1)))) { chainNext = n - 1; chainSec = texts[i].nxtSec; }   // уже показанное в цепочке не повторяем: нет зацикливания
  else chainNext = -1;
  beginText(String(slotText(i)), texts[i]);
}

void startNextRunningText() {
  if (previewPending) {   // предпросмотр показываем сразу: без интервала, расписания и проверки часов
    previewPending = false;
    beginText(previewTxt, previewSlot);
    previewTxt = "";
    return;
  }
  if (immediateText.length() > 0) {
    activeText = normUtf8(expandSimpleTags(immediateText, nullptr));
    immediateText = "";
    if (activeText.length() == 0) return;
    activeTextCol = 0xFFFFFF; activeTextRainbow = false; activeTextBgEff = -1;
    savedEffBeforeText = -1;
    textOffset = cfg.width; textActive = true;
    return;
  }
  if (!cfg.txtEn || curEff == EFF_CLOCK || isNightClock) return;

  time_t now = time(nullptr);
  struct tm nowTm; localtime_r(&now, &nowTm);
  // Слот не пуст и подходит по дате и времени (флаги "активна" и "только в цепочке" здесь не смотрим)
  auto slotBase = [&](uint8_t i) -> bool {
    if (!*slotText(i)) return false;
    if (texts[i].schOn  && (!timeReady() || !checkSlotSchedule(texts[i], nowTm))) return false;
    if (texts[i].timeOn && (!timeReady() || !checkSlotTime(texts[i], nowTm)))     return false;
    return true;
  };
  // Подходит ли слот для общей очереди
  auto slotOk = [&](uint8_t i) -> bool { return texts[i].en && !texts[i].chainOnly && slotBase(i); };

  // 1) Гарантированный показ: слот с галочкой и окном времени показывается один раз за каждое окно, мимо общего интервала
  static uint32_t guarMs = 0;
  if (timeReady() && millis() - guarMs >= 1000) {
    guarMs = millis();
    uint32_t nowSec = nowTm.tm_hour * 3600UL + nowTm.tm_min * 60UL + nowTm.tm_sec;
    for (uint8_t i = 0; i < TEXT_SLOTS; i++) {
      if (!texts[i].guar || !texts[i].timeOn || !texts[i].en || !slotBase(i)) continue;
      uint32_t startSec = texts[i].tmFH * 3600UL + texts[i].tmFM * 60UL;
      uint32_t elapsed = (nowSec + 86400UL - startSec) % 86400UL;   // сколько секунд идёт текущее окно
      if (slotLastShown[i] < now - (time_t)elapsed) { showTextSlot(i, false); return; }   // в этом окне ещё не показывали
    }
  }

  // 2) Цепочка: звено показывается через свою задержку, обычная очередь в это время ждёт
  if (chainNext >= 0) {
    uint32_t wait = (chainSec ? (uint32_t)chainSec : (uint32_t)cfg.txtInt) * 1000UL;
    uint32_t since = millis() - lastTextEndMs;
    if (since >= wait + 900000UL) chainNext = -1;   // звено устарело (панель долго показывала часы или была выключена)
    else if (since >= wait) {
      uint8_t i = chainNext; chainNext = -1;
      if (i < TEXT_SLOTS && slotBase(i) && (texts[i].en || texts[i].chainOnly)) { showTextSlot(i, true); return; }
      // звено сейчас не подходит (пусто, другая дата или время): цепочка прерывается, дальше работает обычная очередь
    } else return;
  }

  if (millis() - lastTextEndMs < (uint32_t)cfg.txtInt * 1000UL) return;
  if (cfg.txtRnd) {
    // Случайный порядок: каждая подходящая строка по разу за цикл, затем цикл начинается заново.
    // Неподходящие сейчас строки (другая дата или время) в цикл не входят и его не задерживают.
    uint8_t cand[TEXT_SLOTS]; uint8_t nc = 0, nElig = 0;
    for (uint8_t i = 0; i < TEXT_SLOTS; i++) {
      if (!slotOk(i)) continue;
      nElig++;
      if (!(textShownMask & (1UL << i))) cand[nc++] = i;
    }
    if (nElig == 0) return;
    if (nc == 0) {                       // все подходящие уже показаны - новый цикл
      textShownMask = 0;
      for (uint8_t i = 0; i < TEXT_SLOTS; i++)
        if (slotOk(i) && !(nElig > 1 && i == (uint8_t)lastTextIdx)) cand[nc++] = i;  // без повтора подряд на стыке циклов
    }
    if (nc == 0) return;
    showTextSlot(cand[random(nc)], false);
    return;
  }
  for (uint8_t k = 0; k < TEXT_SLOTS; k++) {
    uint8_t i = (lastTextIdx + 1 + k) % TEXT_SLOTS;
    if (!slotOk(i)) continue;
    showTextSlot(i, false);
    return;
  }
}

void renderRunningText() {
  if (!textActive) return;
  if (activeTextBgEff == -2) FastLED.clear();
  uint16_t i = 0, j = 0; uint8_t modif = 0;
  while (activeText[i] != '\0') {
    uint8_t c = (uint8_t)activeText[i];
    if (c > 191) modif = c;
    else { drawTextLetter(j, c, modif, textOffset + j * (LET_WIDTH + SPACE)); j++; modif = 0; }
    i++;
  }
  if (millis() - lastTextStepMs >= cfg.txtSpd) {
    lastTextStepMs = millis();
    textOffset--;
    if (textOffset < -(int16_t)j * (LET_WIDTH + SPACE)) {
      stopRunningText();
    }
  }
}

// ===================== 31 ВИЗУАЛЬНЫЙ ЭФФЕКТ + ПОГОДА =====================
void releaseEffects() {
  free(eBuf1); eBuf1 = nullptr;
  free(eBuf2); eBuf2 = nullptr;
  free(eBuf3); eBuf3 = nullptr;
}

void effRainbow() {
  uint8_t sc = map8(effP[curEff].scale, 1, maxDim);
  uint8_t mode = effP[curEff].scale / 64;
  gHue += 2;
  if (mode == 0) {
    for (uint8_t x = 0; x < cfg.width; x++)
      for (uint8_t y = 0; y < cfg.height; y++) drawPixelXY(x, y, CHSV(gHue + x * sc, 255, 255));
  } else if (mode == 1) {
    for (uint8_t y = 0; y < cfg.height; y++)
      for (uint8_t x = 0; x < cfg.width; x++) drawPixelXY(x, y, CHSV(gHue + y * sc, 255, 255));
  } else if (mode == 2) {
    for (uint8_t x = 0; x < cfg.width; x++)
      for (uint8_t y = 0; y < cfg.height; y++) drawPixelXY(x, y, CHSV(gHue + (x + y) * sc, 255, 255));
  } else {
    uint32_t ms = millis();
    int8_t dy = ((int32_t)cos16(ms * 27) * (350 / cfg.width)) / 32768;
    int8_t dx = ((int32_t)cos16(ms * 39) * (310 / cfg.height)) / 32768;
    uint8_t lh = ms / 65536;
    for (uint8_t y = 0; y < cfg.height; y++) {
      lh += dy; uint8_t ph = lh;
      for (uint8_t x = 0; x < cfg.width; x++) { ph += dx; drawPixelXY(x, y, CHSV(ph, 255, 255)); }
    }
  }
}

void effFire() {
  if (loadingFlag) {
    eBuf1 = (uint8_t*)calloc(NUM_LEDS, 1);
    if (eBuf1) loadingFlag = false;   // не вышло - повторим на следующем кадре
  }
  if (!eBuf1) return;
  uint8_t hueOff = map8(effP[curEff].scale, 0, 220);
  for (uint8_t x = 0; x < cfg.width; x++) {
    for (uint8_t y = 0; y < cfg.height; y++)
      eBuf1[x + y * cfg.width] = qsub8(eBuf1[x + y * cfg.width], random8(0, (550 / cfg.height) + 2));
    for (int y = cfg.height - 1; y >= 1; y--) {
      uint16_t a = eBuf1[x + (y - 1) * cfg.width];
      uint16_t b = (y >= 2) ? eBuf1[x + (y - 2) * cfg.width] : a;
      eBuf1[x + y * cfg.width] = (a + b * 2) / 3;
    }
    if (random8() < 120) eBuf1[x] = qadd8(eBuf1[x], random8(160, 255));
    for (uint8_t y = 0; y < cfg.height; y++) {
      uint8_t v = eBuf1[x + y * cfg.width];
      drawPixelXY(x, y, CHSV(hueOff + scale8(v, 35), 255, v));
    }
  }
}

void effSnow() {
  if (loadingFlag) { FastLED.clear(); loadingFlag = false; }
  shiftDown();
  uint8_t d = map8(255 - effP[curEff].scale, 4, 16);
  for (uint8_t x = 0; x < cfg.width; x++) {
    if (getPixColorXY(x, cfg.height - 2) == CRGB::Black && random8(d) == 0)
      drawPixelXY(x, cfg.height - 1, CRGB(220, 240, 255));
    else drawPixelXY(x, cfg.height - 1, CRGB::Black);
  }
}

void effRain() {
  if (loadingFlag) { eBuf1 = (uint8_t*)calloc(NUM_LEDS, 1); if (eBuf1) loadingFlag = false; }
  if (!eBuf1) return;
  fadeToBlackBy(leds, NUM_LEDS, 200);
  uint8_t freq = map8(effP[curEff].scale, 8, 60);
  for (uint8_t x = 0; x < cfg.width; x++) {
    for (uint8_t y = 0; y < cfg.height; y++) {
      if (eBuf1[x + y * cfg.width] >= 40) {
        if (y > 0) eBuf1[x + (y - 1) * cfg.width] = eBuf1[x + y * cfg.width];
        eBuf1[x + y * cfg.width] = 0;
      }
    }
    if (random8() < freq) eBuf1[x + (cfg.height - 1) * cfg.width] = random8(80, 255);
    for (uint8_t y = 0; y < cfg.height; y++)
      if (eBuf1[x + y * cfg.width] >= 40) drawPixelXY(x, y, CRGB(60, 120, eBuf1[x + y * cfg.width]));
  }
  if (random16() < 40) {
    uint8_t lx = random8(cfg.width);
    for (int y = cfg.height - 1; y >= 0; y--) {
      drawPixelXY(lx, y, CRGB(200, 200, 255));
      lx = constrain(lx + random8(3) - 1, 0, cfg.width - 1);
    }
  }
}

void effStarfall() {
  if (loadingFlag) { FastLED.clear(); loadingFlag = false; }
  uint8_t d = map8(255 - effP[curEff].scale, 10, 100);
  for (uint8_t i = 2; i < cfg.height; i++)
    if (getPixColorXY(0, i) == CRGB::Black && random8(d) == 0) drawPixelXY(0, i, CHSV(random8(200), 150, 255));
  for (uint8_t i = 0; i < cfg.width - 2; i++)
    if (getPixColorXY(i, cfg.height - 1) == CRGB::Black && random8(d) == 0) drawPixelXY(i, cfg.height - 1, CHSV(random8(200), 150, 255));
  shiftDiag();
  for (uint8_t i = 0; i < cfg.height; i++) leds[XY(0, i)].fadeToBlackBy(80);
  for (uint8_t i = 0; i < cfg.width; i++)  leds[XY(i, cfg.height - 1)].fadeToBlackBy(80);
}

void effStars() {
  if (loadingFlag) { FastLED.clear(); loadingFlag = false; }
  fader(8);
  if (random8(4) == 0) {
    uint8_t x = random8(1, cfg.width - 1), y = random8(1, cfg.height - 1);
    uint8_t h = effP[curEff].scale < 5 ? random8() : effP[curEff].scale;
    CRGB c = CHSV(h, random8(8) == 0 ? 30 : 255, 255);
    CRGB r = CHSV(h, 255, 160);
    drawPixelXY(x, y, c);
    drawPixelXY(x + 1, y, r); drawPixelXY(x - 1, y, r); drawPixelXY(x, y + 1, r); drawPixelXY(x, y - 1, r);
  }
}

void effStars2() {
  uint8_t nx = max(1, cfg.width / 4), ny = max(1, cfg.height / 4);
  uint16_t n = nx * ny;
  if (loadingFlag) {
    eBuf1 = (uint8_t*)malloc(n); eBuf3 = (int8_t*)calloc(n, 1);
    if (eBuf1 && eBuf3) { memset(eBuf1, 30, n); loadingFlag = false; }
    else { free(eBuf1); free(eBuf3); eBuf1 = nullptr; eBuf3 = nullptr; }   // повторим на следующем кадре
  }
  if (!eBuf1 || !eBuf3) return;
  if (random8(4) == 0) { uint16_t k = random16(n); if (eBuf3[k] == 0) eBuf3[k] = 1; }
  uint8_t col = effP[curEff].scale < 5 ? gHue++ : effP[curEff].scale;
  fill_solid(leds, NUM_LEDS, CHSV(col, 255, 18));
  for (uint8_t x = 0; x < nx; x++) for (uint8_t y = 0; y < ny; y++) {
    uint16_t k = x + y * nx;
    int16_t b = eBuf1[k] + eBuf3[k] * 10;
    if (b >= 255) { b = 255; eBuf3[k] = -1; }
    else if (b <= 30) { b = 30; eBuf3[k] = 0; }
    eBuf1[k] = b;
    drawPixelXY(x * 4 + 1, y * 4 + (x % 2) + 1, CHSV(col, 255, b));
  }
}

void effLighters() {
  const uint8_t N = 40;
  if (loadingFlag) {
    eBuf1 = (uint8_t*)malloc(N * 2); eBuf3 = (int8_t*)malloc(N * 2); eBuf2 = (uint8_t*)malloc(N);
    if (eBuf1 && eBuf3 && eBuf2) {
      for (uint8_t i = 0; i < N; i++) {
        eBuf1[i] = random8(cfg.width); eBuf1[N + i] = random8(cfg.height);
        eBuf3[i] = random8(3) - 1; eBuf3[N + i] = random8(3) - 1; eBuf2[i] = random8();
      }
      loadingFlag = false;
    } else { free(eBuf1); free(eBuf2); free(eBuf3); eBuf1 = nullptr; eBuf2 = nullptr; eBuf3 = nullptr; }   // повторим на следующем кадре
  }
  if (!eBuf1 || !eBuf3 || !eBuf2) return;
  FastLED.clear();
  uint8_t cnt = map8(effP[curEff].scale, 5, N);
  for (uint8_t i = 0; i < cnt; i++) {
    if (random8(20) == 0) { eBuf3[i] = random8(3) - 1; eBuf3[N + i] = random8(3) - 1; }
    eBuf1[i] = (eBuf1[i] + eBuf3[i] + cfg.width) % cfg.width;
    int16_t ny = (int16_t)eBuf1[N + i] + eBuf3[N + i];
    if (ny < 0 || ny >= cfg.height) { eBuf3[N + i] = -eBuf3[N + i]; ny = constrain(ny, 0, cfg.height - 1); }
    eBuf1[N + i] = ny;
    drawPixelXY(eBuf1[i], eBuf1[N + i], CHSV(eBuf2[i], 255, 255));
  }
}

void effConfetti() {
  if (loadingFlag) { FastLED.clear(); loadingFlag = false; }
  uint8_t cnt = map8(effP[curEff].scale, 1, 16);
  for (uint8_t i = 0; i < cnt; i++) {
    uint8_t x = random8(cfg.width), y = random8(cfg.height);
    if (getPixColorXY(x, y) == CRGB::Black) drawPixelXY(x, y, CHSV(random8(), 255, 255));
  }
  fader(35);
}

void effFireworks() {
  const uint8_t N = 6;
  if (loadingFlag) {
    eBuf1 = (uint8_t*)calloc(N * 5, 1);
    if (eBuf1) { FastLED.clear(); loadingFlag = false; }
  }
  if (!eBuf1) return;
  fadeToBlackBy(leds, NUM_LEDS, map8(effP[curEff].scale, 20, 120));
  for (uint8_t i = 0; i < N; i++) {
    uint8_t* p = &eBuf1[i * 5];
    if (p[3] == 0 || p[2] > p[3]) {
      if (random8(8) == 0) {
        p[0] = random8(1, cfg.width - 1); p[1] = random8(1, cfg.height - 1);
        p[2] = 0; p[3] = random8(2, maxDim / 2 + 1); p[4] = random8();
      }
      continue;
    }
    uint8_t r = p[2]++, bri = 255 - (r * 200 / (p[3] + 1));
    static CRGBPalette16 fwPal(my_rainbow_with_white_gp);
    CRGB c = ColorFromPalette(fwPal, p[4], bri);
    drawPixelXY(p[0], p[1] + r, c); drawPixelXY(p[0], p[1] - r, c);
    drawPixelXY(p[0] + r, p[1], c); drawPixelXY(p[0] - r, p[1], c);
    if (r > 1) {
      drawPixelXY(p[0] + r - 1, p[1] + r - 1, c); drawPixelXY(p[0] - r + 1, p[1] + r - 1, c);
      drawPixelXY(p[0] + r - 1, p[1] - r + 1, c); drawPixelXY(p[0] - r + 1, p[1] - r + 1, c);
    }
  }
}

CRGBPalette16 pac1 = {0x000507,0x000409,0x00030B,0x00030D,0x000210,0x000212,0x000114,0x000117,0x000019,0x00001C,0x000026,0x000031,0x00003B,0x000046,0x14554B,0x28AA50};
CRGBPalette16 pac2 = {0x000507,0x000409,0x00030B,0x00030D,0x000210,0x000212,0x000114,0x000117,0x000019,0x00001C,0x000026,0x000031,0x00003B,0x000046,0x0C5F52,0x19BE5F};
CRGBPalette16 pac3 = {0x000208,0x00030E,0x000514,0x00061A,0x000820,0x000927,0x000B2D,0x000C33,0x000E39,0x001040,0x001450,0x001860,0x001C70,0x002080,0x1040BF,0x2060FF};
void pacLayer(CRGBPalette16& p, uint16_t ci, uint16_t ws, uint8_t bri, uint16_t ioff) {
  uint16_t wh = (ws / 2) + 20;
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    ioff += 250; ci += scale16(sin16(ioff) + 32768, wh) + wh;
    leds[XY(i % cfg.width, i / cfg.width)] += ColorFromPalette(p, scale16(sin16(ci) + 32768, 240), bri, LINEARBLEND);
  }
}
void effPacifica() {
  static uint16_t s1, s2, s3, s4; static uint32_t lm = 0;
  uint32_t ms = millis(), d = ms - lm; lm = ms;
  s1 += (d * beatsin16(3, 179, 269) / 256) * beatsin88(1011, 10, 13);
  s2 -= (d * beatsin16(4, 179, 269) / 256) * beatsin88(777, 8, 11);
  s3 -= (d * 200 / 256) * beatsin88(501, 5, 7);
  s4 -= (d * 200 / 256) * beatsin88(257, 4, 6);
  fill_solid(leds, NUM_LEDS, CRGB(2, 6, 10));
  pacLayer(pac1, s1, beatsin16(3, 11*256, 14*256), beatsin8(10, 70, 130), 0 - beat16(301));
  pacLayer(pac2, s2, beatsin16(4, 6*256, 9*256),   beatsin8(17, 40, 80),  beat16(401));
  pacLayer(pac3, s3, 6*256, beatsin8(9, 10, 38), 0 - beat16(503));
  pacLayer(pac3, s4, 5*256, beatsin8(8, 10, 28), beat16(601));
}

void doBlur(uint8_t amt) {
  #if FASTLED_VERSION >= 3009000
    blur2d(leds, cfg.width, cfg.height, amt, *xyMapPtr);
  #else
    blur2d(leds, cfg.width, cfg.height, amt);
  #endif
}

void effPaintball() {
  if (loadingFlag) { FastLED.clear(); loadingFlag = false; }
  doBlur(75);
  uint32_t ms = millis();
  uint8_t i = beatsin8(45, 0, cfg.width - 1), j = beatsin8(55, 0, cfg.height - 1);
  uint8_t k = beatsin8(37, 0, cfg.width - 1), m = beatsin8(61, 0, cfg.height - 1);
  leds[XY(i, j)] += CHSV(ms / 29, 200, 255);
  leds[XY(k, j)] += CHSV(ms / 41, 200, 255);
  leds[XY(k, m)] += CHSV(ms / 73, 200, 255);
  leds[XY(i, m)] += CHSV(ms / 97, 200, 255);
}

void effSwirl() {
  if (loadingFlag) { FastLED.clear(); loadingFlag = false; }
  doBlur(75);
  uint32_t ms = millis();
  uint8_t i = beatsin8(27, 0, cfg.width - 1), j = beatsin8(41, 0, cfg.height - 1);
  uint8_t ni = cfg.width - 1 - i, nj = cfg.height - 1 - j;
  leds[XY(i, j)]   += CHSV(ms / 11, 200, 255);
  leds[XY(ni, nj)] += CHSV(ms / 13, 200, 255);
  leds[XY(i, nj)]  += CHSV(ms / 17, 200, 255);
  leds[XY(ni, j)]  += CHSV(ms / 29, 200, 255);
}

void effWorms() {
  static int16_t cx[6], cy[6]; static int8_t vx[6], vy[6]; static uint8_t wc[6];
  if (loadingFlag) {
    FastLED.clear();
    for (uint8_t i = 0; i < 6; i++) {
      cx[i] = cfg.width * 5; cy[i] = cfg.height * 5;
      vx[i] = (random8(2) ? 1 : -1) * random8(4, 14); vy[i] = (random8(2) ? 1 : -1) * random8(4, 14);
      wc[i] = random8();
    }
    loadingFlag = false;
  }
  fader(35);
  uint8_t cnt = map8(effP[curEff].scale, 2, 6);
  for (uint8_t i = 0; i < cnt; i++) {
    cx[i] += vx[i]; cy[i] += vy[i];
    if (cx[i] < 0) { cx[i] = 0; vx[i] = -vx[i]; }
    if (cx[i] > (cfg.width - 1) * 10) { cx[i] = (cfg.width - 1) * 10; vx[i] = -vx[i]; }
    if (cy[i] < 0) { cy[i] = 0; vy[i] = -vy[i]; }
    if (cy[i] > (cfg.height - 1) * 10) { cy[i] = (cfg.height - 1) * 10; vy[i] = -vy[i]; }
    nblend(leds[XY(cx[i] / 10, cy[i] / 10)], CHSV(wc[i], 255, 255), 140);
  }
}

void effCube() {
  static int16_t bx, by; static int8_t vx = 12, vy = 9; static CRGB bc;
  uint8_t sz = map8(effP[curEff].scale, 2, max(2, minDim / 3));
  if (loadingFlag) { bx = cfg.width * 5; by = cfg.height * 5; bc = CHSV(random8(), 255, 255); loadingFlag = false; }
  bx += vx; by += vy;
  if (bx < 0) { bx = 0; vx = -vx; bc = CHSV(random8(), 255, 255); }
  if (bx > (cfg.width - sz) * 10) { bx = (cfg.width - sz) * 10; vx = -vx; bc = CHSV(random8(), 255, 255); }
  if (by < 0) { by = 0; vy = -vy; bc = CHSV(random8(), 255, 255); }
  if (by > (cfg.height - sz) * 10) { by = (cfg.height - sz) * 10; vy = -vy; bc = CHSV(random8(), 255, 255); }
  FastLED.clear();
  for (uint8_t i = 0; i < sz; i++) for (uint8_t j = 0; j < sz; j++) drawPixelXY(bx / 10 + i, by / 10 + j, bc);
}

void effSinus() {
  FastLED.clear(); gHue++;
  uint8_t spd = map8(effP[curEff].scale, 12, 60);
  for (uint8_t x = 0; x < cfg.width; x++)
    drawPixelXY(x, beatsin8(spd + x, 0, cfg.height - 1), ColorFromPalette(RainbowColors_p, x * 7 + gHue, 255));
}

void effMunch() {
  static int8_t cnt = 0, d = 1; static uint8_t flip = 0, gen = 0;
  uint8_t md = maxDim > 32 ? 32 : 16;
  if (loadingFlag) { cnt = 0; d = 1; flip = 0; gen = 0; FastLED.clear(); loadingFlag = false; }
  for (uint8_t x = 0; x < cfg.width; x++) for (uint8_t y = 0; y < cfg.height; y++) {
    CRGB c = ((x % md) ^ (y % md) ^ flip) < cnt ? ColorFromPalette(RainbowColors_p, ((x ^ y) << 4) + gen, 255) : CRGB::Black;
    drawPixelXY(x, y, c);
  }
  cnt += d;
  if (cnt <= 0 || cnt >= md) { d = -d; if (cnt <= 0) flip = flip ? 0 : md - 1; }
  gen++;
}

void effRubik() {
  static uint8_t bs = 4, nx, ny, ox, oy, vh, rl, lane, step;
  if (loadingFlag) {
    bs = constrain(map8(effP[curEff].scale, 3, 6), 3, max(3, minDim / 2));
    nx = cfg.width / bs; ny = cfg.height / bs;
    ox = (cfg.width - nx * bs) / 2; oy = (cfg.height - ny * bs) / 2;
    eBuf1 = (uint8_t*)malloc(nx * ny);
    if (!eBuf1) return;   // loadingFlag остаётся true: повторим на следующем кадре
    for (uint16_t i = 0; i < nx * ny; i++) eBuf1[i] = random8();
    step = 0; vh = 0; lane = 0; rl = 0; FastLED.clear();
    for (uint8_t y = 0; y < ny; y++) for (uint8_t x = 0; x < nx; x++)
      for (uint8_t i = 0; i < bs; i++) for (uint8_t j = 0; j < bs; j++)
        drawPixelXY(ox + x * bs + i, oy + y * bs + j, CHSV(eBuf1[x + y * nx], 255, 255));
    loadingFlag = false;
  }
  if (!eBuf1) return;
  if (step == 0) { vh = !vh; rl = random8(2); lane = random8(vh ? ny : nx); step = bs; }
  if (!vh) {
    uint8_t px = ox + lane * bs;
    if (rl == 0) {
      CRGB tmp = getPixColorXY(px, oy + ny * bs - 1);
      for (int y = oy + ny * bs - 1; y > oy; y--)
        for (uint8_t x = 0; x < bs; x++) drawPixelXY(px + x, y, getPixColorXY(px, y - 1));
      for (uint8_t x = 0; x < bs; x++) drawPixelXY(px + x, oy, tmp);
    } else {
      CRGB tmp = getPixColorXY(px, oy);
      for (int y = oy; y < oy + ny * bs - 1; y++)
        for (uint8_t x = 0; x < bs; x++) drawPixelXY(px + x, y, getPixColorXY(px, y + 1));
      for (uint8_t x = 0; x < bs; x++) drawPixelXY(px + x, oy + ny * bs - 1, tmp);
    }
  } else {
    uint8_t py = oy + lane * bs;
    if (rl == 0) {
      CRGB tmp = getPixColorXY(ox, py);
      for (int x = ox; x < ox + nx * bs - 1; x++)
        for (uint8_t y = 0; y < bs; y++) drawPixelXY(x, py + y, getPixColorXY(x + 1, py));
      for (uint8_t y = 0; y < bs; y++) drawPixelXY(ox + nx * bs - 1, py + y, tmp);
    } else {
      CRGB tmp = getPixColorXY(ox + nx * bs - 1, py);
      for (int x = ox + nx * bs - 1; x > ox; x--)
        for (uint8_t y = 0; y < bs; y++) drawPixelXY(x, py + y, getPixColorXY(x - 1, py));
      for (uint8_t y = 0; y < bs; y++) drawPixelXY(ox, py + y, tmp);
    }
  }
  step--;
}

void effShadows() {
  static uint16_t pt = 0, lm = 0, h16 = 0;
  uint16_t ms = millis(), d = ms - lm; lm = ms;
  pt += d * beatsin88(147, 23, 60); h16 += d * beatsin88(400, 5, 9);
  uint16_t h = h16, bt = pt, hi = beatsin88(113, 1, 3000), bi = beatsin88(203, 6400, 10240);
  uint8_t sat = beatsin88(87, 220, 250), bd = beatsin88(341, 96, 224);
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    h += hi; bt += bi;
    uint16_t b16 = sin16(bt) + 32768;
    uint8_t bri = (((uint32_t)b16 * b16 / 65536) * bd / 65536) + (255 - bd);
    uint16_t pn = NUM_LEDS - 1 - i;
    nblend(leds[XY(pn % cfg.width, pn / cfg.width)], CHSV(h >> 8, sat, bri), 64);
  }
}

void effFlicker() {
  static uint32_t xf, yf, vt, ht, hxy;
  if (loadingFlag) { xf = random16(); yf = random16(); vt = random16(); ht = random16(); hxy = random16(); loadingFlag = false; }
  fill_2dnoise16(leds, cfg.width, cfg.height, cfg.mType == 0, 3, xf, 57771, yf, 57771, vt, 1, hxy, 1, hxy, 1, ht, false);
  xf += 1111; yf += 331; vt += 1111; ht += 3;
}

CRGBPalette16 curGradPal, tgtGradPal;
void effStreamOrStripes(bool stripes) {
  if (loadingFlag) {
    curGradPal = gGradientShadowsPalettes[random8(gGradientShadowsPaletteCount)];
    tgtGradPal = gGradientShadowsPalettes[random8(gGradientShadowsPaletteCount)];
    FastLED.clear(); loadingFlag = false;
  }
  EVERY_N_SECONDS(10) { tgtGradPal = gGradientShadowsPalettes[random8(gGradientShadowsPaletteCount)]; }
  nblendPaletteTowardPalette(curGradPal, tgtGradPal, 12);
  shiftDown();
  for (uint8_t x = 0; x < cfg.width; x++) drawPixelXY(x, cfg.height - 1, CRGB::Black);   // иначе прошлые точки остаются навсегда
  uint8_t bpm = map8(effP[curEff].scale, 10, 200);
  for (uint8_t x = 0; x < cfg.width; x++) {
    if (!stripes) drawPixelXY(beatsin8(bpm + x, 0, cfg.width - 1), cfg.height - 1, ColorFromPalette(curGradPal, x * cfg.width / 2, 255));
    else drawPixelXY(x, cfg.height - 1, ColorFromPalette(curGradPal, beatsin8(bpm + x, 0, 242), 255));
  }
}

void effNoise(uint8_t kind) {
  static uint16_t nx, ny, nz;
  loadingFlag = false;   // буфер не нужен: шум считаем прямо при выводе (на 128x8 это экономит 16 КБ)
  uint16_t sc = map8(effP[curEff].scale, 10, 90);
  const uint16_t cx = nx, cy = ny, cz = nz;
  auto NZ = [&](uint8_t a, uint8_t b) -> uint8_t { return inoise8(cx + sc * a, cy + sc * b, cz); };
  nz += 16; nx += 2; ny -= 1; gHue++;

  if (kind == 0) {
    for (uint8_t i = 0; i < cfg.width; i++) for (uint8_t j = 0; j < cfg.height; j++)
      drawPixelXY(i, j, CHSV(NZ(j, i), 255, NZ(i, j)));
    return;
  }
  CRGBPalette16 pal = PartyColors_p; bool loop = false;
  if (kind == 1) pal = CloudColors_p;
  else if (kind == 2) pal = LavaColors_p;
  else if (kind == 3) { pal = PartyColors_p; loop = true; }
  else if (kind == 4) { pal = RainbowColors_p; loop = true; }
  else if (kind == 5) { pal = RainbowStripeColors_p; loop = true; }
  else if (kind == 6) { fill_solid(pal, 16, CRGB::Black); pal[0]=pal[4]=pal[8]=pal[12]=CRGB::White; loop = true; }
  else if (kind == 7) pal = ForestColors_p;
  else if (kind == 8) pal = OceanColors_p;
  for (uint8_t i = 0; i < cfg.width; i++) for (uint8_t j = 0; j < cfg.height; j++) {
    uint8_t idx = NZ(j, i) + (loop ? gHue : 0);
    uint8_t bri = NZ(i, j);
    drawPixelXY(i, j, ColorFromPalette(pal, idx, bri > 127 ? 255 : dim8_raw(bri * 2)));
  }
}

uint32_t expand565(uint16_t c) {
  uint8_t r = ((c >> 11) & 0x1F) << 3;
  uint8_t g = ((c >> 5)  & 0x3F) << 2;
  uint8_t b = (c & 0x1F) << 3;
  return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

int8_t pickWeatherFrame() {
  if (!weatherOk) return (millis() / 3000) % 20;
  if (cfg.wSrc == 1) {
    const String& ic = weatherIcon;
    bool minus = ic.indexOf("minus") >= 0;
    bool ra = ic.indexOf("-ra") >= 0, sn = ic.indexOf("-sn") >= 0;
    if (ic.startsWith("skc")) return weatherNight ? 1 : 0;
    if (ic == "bl") return 12;
    if (ic.startsWith("fg")) return 13;
    if (ic.startsWith("bkn")) {
      if (ra) return minus ? (weatherNight ? 5 : 4) : (weatherNight ? 9 : 8);
      if (sn) return minus ? (weatherNight ? 7 : 6) : (weatherNight ? 11 : 10);
      return weatherNight ? 3 : 2;
    }
    if (ic.startsWith("ovc")) {
      if (ic.indexOf("-ts") >= 0) return 19;
      if (ra) return minus ? 15 : 17;
      if (sn) return minus ? 16 : 18;
      return 14;
    }
    return 14;
  } else {
    if (weatherCode >= 200 && weatherCode < 300) return 19;
    if (weatherCode >= 300 && weatherCode < 500) return weatherNight ? 9 : 8;
    if (weatherCode >= 500 && weatherCode < 600) return weatherNight ? 5 : 4;
    if (weatherCode >= 600 && weatherCode < 700) return 16;
    if (weatherCode >= 700 && weatherCode < 800) return 13;
    if (weatherCode == 800) return weatherNight ? 1 : 0;
    if (weatherCode == 804) return 14;
    return weatherNight ? 3 : 2;
  }
}

void effWeather() {
  FastLED.clear();
  bool small = cfg.width < 16 || cfg.height < 16;   // иконка 16x16 не помещается: показываем по очереди иконку и температуру
  if (small && weatherOk && ((millis() / 3000) & 1)) { drawTempAt(cfg.width / 2, (cfg.height - 5) / 2, false); return; }
  const uint16_t* fr = weather_array[pickWeatherFrame()];
  int8_t ox = (cfg.width - 16) / 2, oy = (cfg.height - 16) / 2;
  for (uint8_t y = 0; y < 16; y++) for (uint8_t x = 0; x < 16; x++) {
    uint16_t c = pgm_read_word(&fr[(15 - y) * 16 + x]);
    if (c != 0) drawPixelXY(ox + x, oy + y, CRGB(expand565(c)));
  }
  if (weatherOk && !small) drawTempAt(cfg.width / 2, 0, false);
}

void runEffect(uint8_t id) {
  switch (id) {
    case EFF_CLOCK:     clockRoutine(); break;
    case EFF_RAINBOW:   effRainbow(); break;
    case EFF_FIRE:      effFire(); break;
    case EFF_SNOW:      effSnow(); break;
    case EFF_RAIN:      effRain(); break;
    case EFF_STARFALL:  effStarfall(); break;
    case EFF_STARS:     effStars(); break;
    case EFF_STARS2:    effStars2(); break;
    case EFF_LIGHTERS:  effLighters(); break;
    case EFF_CONFETTI:  effConfetti(); break;
    case EFF_FIREWORKS: effFireworks(); break;
    case EFF_PACIFICA:  effPacifica(); break;
    case EFF_PAINTBALL: effPaintball(); break;
    case EFF_SWIRL:     effSwirl(); break;
    case EFF_WORMS:     effWorms(); break;
    case EFF_CUBE:      effCube(); break;
    case EFF_SINUS:     effSinus(); break;
    case EFF_MUNCH:     effMunch(); break;
    case EFF_RUBIK:     effRubik(); break;
    case EFF_SHADOWS:   effShadows(); break;
    case EFF_FLICKER:   effFlicker(); break;
    case EFF_STREAM:    effStreamOrStripes(false); break;
    case EFF_STRIPES:   effStreamOrStripes(true); break;
    case EFF_N_MADNESS: effNoise(0); break;
    case EFF_N_CLOUD:   effNoise(1); break;
    case EFF_N_LAVA:    effNoise(2); break;
    case EFF_N_PLASMA:  effNoise(3); break;
    case EFF_N_RAINBOW: effNoise(4); break;
    case EFF_N_RSTRIP:  effNoise(5); break;
    case EFF_N_ZEBRA:   effNoise(6); break;
    case EFF_N_FOREST:  effNoise(7); break;
    case EFF_N_OCEAN:   effNoise(8); break;
    case EFF_WEATHER:   effWeather(); break;
  }
}

// ===================== УПРАВЛЕНИЕ РЕЖИМАМИ И ТАЙМЕРАМИ =====================
void setPowerPin(bool on) {
  if (cfg.pwrEn) digitalWrite(cfg.pwrPin, on ? (cfg.pwrHi ? HIGH : LOW) : (cfg.pwrHi ? LOW : HIGH));
}

// ---- Выключение: плавное затухание 1 с, затем чёрный кадр на каждый светодиод; выключенной панель считается только после этого ----
bool pwrFading = false; uint32_t pwrFadeMs = 0, pwrFadeShowMs = 0; uint8_t pwrFadeFrom = 255;
#define PWR_FADE_MS 1000UL
void restoreBrightness() { FastLED.setBrightness(isNightClock ? max((uint8_t)1, cfg.nClkBr) : cfg.brightness); }
void requestPowerOff() {
  if (!isOn || pwrFading) return;
  immediateText = ""; previewPending = false;
  if (textActive) stopRunningText();
  pwrFadeFrom = FastLED.getBrightness();
  pwrFadeMs = millis(); pwrFadeShowMs = 0;
  pwrFading = true;
}
void finishPowerOff() {
  pwrFading = false;
  isOn = false;
  FastLED.setBrightness(0);
  if (leds) fill_solid(leds, NUM_LEDS, CRGB::Black);
  FastLED.show(); delay(2); FastLED.show();   // дважды: надёжно гасит каждый светодиод
  FastLED.clear(true);
  restoreBrightness();   // яркость возвращаем уже на чёрном буфере: при включении эффект стартует заново
  releaseEffects();
  loadingFlag = true;
  setPowerPin(false);
}
void requestPowerOn() {
  if (pwrFading) { pwrFading = false; restoreBrightness(); return; }   // включили во время затухания: отмена
  if (isOn) return;
  isOn = true; setPowerPin(true); restoreBrightness(); loadingFlag = true;
}
void togglePower() { if (isOn && !pwrFading) requestPowerOff(); else requestPowerOn(); }

void setEffect(uint8_t id, bool night = false, bool save = true) {
  if (id >= EFF_COUNT) id = 0;
  if (textActive) { textActive = false; freeTextOverlay(); savedEffBeforeText = -1; }
  releaseEffects();
  curEff = id;
  isNightClock = night;
  isOn = true; pwrFading = false;   // любая команда выбора эффекта отменяет затухание
  loadingFlag = true;
  setPowerPin(true);
  FastLED.setBrightness(isNightClock ? max((uint8_t)1, cfg.nClkBr) : cfg.brightness);
  lastAutoMs = millis();
  if (save) saveEffectsLater();
}

void nextEffect() {
  uint8_t enabledCnt = 0;
  for (uint8_t i = 0; i < EFF_COUNT; i++) if (effP[i].inDemo) enabledCnt++;
  if (enabledCnt == 0) { lastAutoMs = millis(); return; }

  uint8_t n = curEff;
  if (enabledCnt == 1) {
    for (uint8_t i = 0; i < EFF_COUNT; i++) if (effP[i].inDemo) { n = i; break; }
  } else if (cfg.rnd) {
    uint8_t tries = 0;
    do { n = random8(EFF_COUNT); tries++; } while ((!effP[n].inDemo || n == curEff) && tries < 64);
    if (!effP[n].inDemo || n == curEff) {
      for (uint8_t i = 1; i <= EFF_COUNT; i++) {
        uint8_t k = (curEff + i) % EFF_COUNT;
        if (effP[k].inDemo) { n = k; break; }
      }
    }
  } else {
    for (uint8_t i = 1; i <= EFF_COUNT; i++) {
      uint8_t k = (curEff + i) % EFF_COUNT;
      if (effP[k].inDemo) { n = k; break; }
    }
  }
  if (enabledCnt == 1 && n == curEff && !isNightClock && isOn) { lastAutoMs = millis(); return; }   // единственный эффект: не перезапускаем анимацию
  setEffect(n, false, !cfg.demo);   // в авторежиме flash не трогаем
}

void applyAction(int8_t act) {
  if (act == -2) requestPowerOff();
  else if (act == -1) { cfg.demo = false; setEffect(EFF_CLOCK, true); }
  else if (act == 0)  { cfg.demo = true; saveConfig(); nextEffect(); }
  else if (act >= 1 && act <= EFF_COUNT) { cfg.demo = false; lastIdleMs = millis(); setEffect(act - 1, false); }
}

void checkTimers() {
  if (!timeReady()) return;
  time_t now = time(nullptr);
  struct tm t; localtime_r(&now, &t);
  timers[4].h = dawnH; timers[4].m = dawnM;
  timers[5].h = duskH; timers[5].m = duskM;
  for (uint8_t i = 0; i < 6; i++) {
    if (timers[i].act <= -3) continue;
    if (i >= 4 && !weatherOk) continue;
    int late = (t.tm_hour * 60 + t.tm_min - (timers[i].h * 60 + timers[i].m) + 1440) % 1440;   // минут после заданного времени
    if (late <= 2) {   // окно 0..2 минуты: пропуск одной итерации loop() не страшен
      if (!timers[i].fired) { timers[i].fired = true; applyAction(timers[i].act); }
    } else timers[i].fired = false;
  }
}

void handleButton() {
  if (!cfg.btnEn) return;
  bool pressed = (digitalRead(cfg.btnPin) == (cfg.btnType == 0 ? HIGH : LOW));
  uint32_t ms = millis();
  if (pressed && !btnLast && ms - btnUpMs <= 40) pressed = false;   // дребезг сразу после отпускания игнорируем целиком
  if (pressed && !btnLast) { btnDownMs = ms; btnStepMs = ms; btnHold = false; }
  if (pressed && !btnHold && ms - btnDownMs > 500) { btnHold = true; brightDir = !brightDir; btnClicks = 0; }
  if (pressed && btnHold && ms - btnStepMs > 40) {
    btnStepMs = ms;
    int b = cfg.brightness + (brightDir ? 4 : -4);
    cfg.brightness = constrain(b, 4, 255);
    if (!isNightClock) FastLED.setBrightness(cfg.brightness);
  }
  if (!pressed && btnLast && ms - btnDownMs > 40) {
    btnUpMs = ms;
    if (btnHold) { btnHold = false; saveConfig(); }
    else btnClicks++;
  }
  if (!pressed && btnClicks > 0 && ms - btnUpMs > 300) {
    lastIdleMs = ms;
    if (btnClicks == 1) {
      togglePower();
    } else if (btnClicks == 2) { cfg.demo = false; saveConfig(); nextEffect(); }
    else if (btnClicks == 3)   { cfg.demo = true;  saveConfig(); nextEffect(); }
    else if (btnClicks == 4)   { if (isOn) immediateText = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : WiFi.softAPIP().toString(); }
    btnClicks = 0;
  }
  btnLast = pressed;
}

// ===================== ЛЁГКАЯ ВЕБ-ПАНЕЛЬ (PROGMEM) =====================
const char WEB_HTML[] PROGMEM = R"rawliteral(
<!doctype html><html lang="ru"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>LED Панель</title><style>
:root{--bg:#121318;--card:#1c1f29;--acc:#3b82f6;--txt:#e5e7eb;--mut:#9ca3af;--b:#2d3142}
*{box-sizing:border-box;font-family:system-ui,-apple-system,sans-serif}
body{margin:0;background:var(--bg);color:var(--txt);padding:12px;max-width:680px;margin:auto}
h2,h3{margin:8px 0;font-weight:600} .row{display:flex;gap:8px;flex-wrap:wrap;align-items:center}
.tabs{display:flex;gap:6px;margin-bottom:12px;overflow-x:auto}
.tab{flex:1;padding:10px;border:0;border-radius:8px;background:var(--card);color:var(--mut);cursor:pointer;font-weight:600;white-space:nowrap}
.tab.a{background:var(--acc);color:#fff}
.card{background:var(--card);border:1px solid var(--b);border-radius:10px;padding:12px;margin-bottom:10px}
.pane{display:none}.pane.a{display:block}
button{background:var(--acc);color:#fff;border:0;padding:8px 14px;border-radius:7px;cursor:pointer;font-size:14px}
button.s{background:#2d3142} button.d{background:#dc2626} button.ok{background:#16a34a}
input,select{background:#11131a;color:#fff;border:1px solid var(--b);border-radius:6px;padding:7px;font-size:14px}
input[type=range]{width:100%;padding:0} input[type=checkbox]{width:18px;height:18px;accent-color:var(--acc)}
label{font-size:13px;color:var(--mut);display:flex;align-items:center;gap:6px;margin:4px 0}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:6px}
.efw{display:flex;align-items:center;gap:6px;padding:6px 8px;border-radius:7px;background:#232736;border:1px solid transparent}
.efw.a{border-color:var(--acc);background:#1e3a5f}
.efw.off{opacity:.48}
.efb{flex:1;background:none;border:0;color:var(--txt);text-align:left;padding:2px 0;cursor:pointer;font-size:13px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.tag{padding:3px 7px;font-size:12px;background:#2d3142}
.eye{padding:6px 9px;background:#2d3142;font-size:14px;line-height:1}
small{color:var(--mut)}
body.off .pane{opacity:.45}
#net{display:none;position:sticky;top:0;z-index:9;background:#dc2626;color:#fff;padding:9px 12px;border-radius:8px;margin-bottom:8px;font-size:14px}
#sv{position:fixed;right:10px;bottom:10px;padding:6px 12px;border-radius:8px;font-size:13px;color:#fff;background:#b8860b;display:none;z-index:50}#sv.ok{background:#2e8b57}
</style></head><body>
<div id="sv"></div>
<div id="net">⚠ Нет связи с панелью. Последний ответ: <span id="netT">—</span>. Проверьте питание и Wi-Fi, страница подключится сама.</div>
<div class="row" style="justify-content:space-between;margin-bottom:8px">
  <h2 id="title">LED Панель</h2>
  <div class="row"><button id="btnPwr" onclick="cmd('pwr')">ВКЛ/ВЫКЛ</button><button class="s" onclick="cmd('nclk')">Ночн.часы</button></div>
</div>
<div class="tabs">
  <button class="tab a" onclick="sw(0)">Эффекты</button>
  <button class="tab" onclick="sw(1)">Бегущая строка</button>
  <button class="tab" onclick="sw(2)">Таймеры</button>
  <button class="tab" onclick="sw(3)">Настройки</button>
</div>

<div id="p0" class="pane a">
  <div class="card">
    <label>Яркость: <b id="vBr">64</b></label><input id="br" type="range" min="4" max="255" oninput="vBr.innerText=this.value" onchange="cmd('br',this.value)">
    <label>Скорость эффекта: <b id="vSp">120</b></label><input id="sp" type="range" min="1" max="255" oninput="vSp.innerText=this.value" onchange="cmd('sp',this.value)">
    <label>Масштаб / вариант: <b id="vSc">128</b></label><input id="sc" type="range" min="0" max="255" oninput="vSc.innerText=this.value" onchange="cmd('sc',this.value)">
    <div class="row" style="margin-top:8px">
      <label><input id="dm" type="checkbox" onchange="cmd('dm',this.checked?1:0)">Авторежим (демо)</label>
      <label><input id="rn" type="checkbox" onchange="cmd('rn',this.checked?1:0)">Случайно</label>
      <button class="s" onclick="cmd('next')">След. эффект ⏭</button>
    </div>
    <div class="row" style="margin-top:6px">
      <label>Менять эффект каждые (сек):<input id="autoSec" type="number" style="width:65px" onchange="saveCfg()"></label>
      <label>Вернуться в авторежим через (мин, 0 = не возвращаться):<input id="idleMin" type="number" style="width:65px" onchange="saveCfg()"></label>
    </div>
    <small>Авторежим сам листает эффекты, отмеченные галочками. Если выбрать эффект вручную, авторежим выключается, а после указанного числа минут без нажатий (в вебе или кнопкой) панель сама вернётся к автосмене.</small>
  </div>
  <div class="card">
    <div class="row" style="justify-content:space-between;margin-bottom:8px">
      <small>Галочка = участвует в авторежиме</small>
      <div class="row"><button class="tag" onclick="cmd('edall',1)">Вкл. все</button><button class="tag" onclick="cmd('edall',0)">Выкл. все</button></div>
    </div>
    <div id="effs" class="grid"></div>
  </div>
</div>

<div id="p1" class="pane">
  <div class="card">
    <h3>Отправить сейчас</h3>
    <div class="row"><input id="immTxt" style="flex:1" placeholder="Введите текст..."><button onclick="showImm()">Показать</button></div>
  </div>
  <div class="card">
    <h3>Общие параметры строки</h3>
    <div class="row">
      <label><input id="txtEn" type="checkbox">Показывать строки</label>
      <label><input id="txtRnd" type="checkbox">Случайный порядок</label>
      <label>Интервал(с):<input id="txtInt" type="number" style="width:75px"></label>
      <label>Скорость(мс):<input id="txtSpd" type="number" style="width:70px"></label>
      <label>Сдвиг Y:<input id="txtY" type="number" style="width:60px"></label>
      <button class="ok" onclick="saveCfg()">Сохранить</button>
    </div>
  </div>
  <div class="card">
    <h3>Редактор строк (30 слотов)</h3>
    <div class="row" style="margin-bottom:8px">
      <select id="tSlot" style="max-width:100%" onchange="loadSlot()"></select>
      <div id="tMem" style="font-size:12px;opacity:.7"></div>
      <label><input id="sEn" type="checkbox">Активна</label>
    </div>
    <input id="sTxt" style="width:100%;margin-bottom:6px" placeholder="Текст строки">
    <div class="row" style="margin-bottom:8px">
      <small>Вставить:</small>
      <button class="tag" onclick="ins('{T}')">Время</button>
      <button class="tag" onclick="ins('{D}')">Дата</button>
      <button class="tag" onclick="ins('{W}')">Погода</button>
      <button class="tag" onclick="ins('{C}')">Темп.</button>
      <button class="tag" onclick="ins('{R}')">Отсчёт</button>
    </div>
    <div class="row" style="margin-bottom:8px">
      <label>Цвет:<input id="sCol" type="color" value="#ffffff"></label>
      <label><input id="sRnb" type="checkbox">Радужный текст</label>
      <label>Фон:<select id="sBgEff"></select></label>
    </div>
    <div class="card" style="background:#151821">
      <label><input id="sTmOn" type="checkbox">Показывать только в промежуток времени</label>
      <div class="row">
        <label>С:<input id="sTmF" type="time" value="01:00"></label>
        <label>По:<input id="sTmT" type="time" value="03:00"></label>
      </div>
      <label><input id="sGuar" type="checkbox">Гарантированно показать один раз за промежуток (мимо общего интервала)</label>
    </div>
    <div class="card" style="background:#151821">
      <b>Цепочка</b>
      <div class="row">
        <label>После этой строки показать строку №:<input id="sNxt" type="number" min="0" max="30" style="width:60px"></label>
        <small>0 - не продолжать</small>
      </div>
      <div class="row">
        <label>через (сек):<input id="sNxtSec" type="number" min="0" max="65000" style="width:75px"></label>
        <small>0 - через общий интервал</small>
      </div>
      <label><input id="sChOnly" type="checkbox">Только как продолжение цепочки (в общую очередь не входит)</label>
    </div>
    <div class="card" style="background:#151821">
      <label><input id="sCntOn" type="checkbox">Обратный отсчёт до даты</label>
      <div class="row">
        <input id="sCntDt" type="datetime-local">
        <label><input id="sCntYr" type="checkbox">Каждый год</label>
      </div>
    </div>
    <div class="card" style="background:#151821">
      <label><input id="sSchOn" type="checkbox">Показывать только в период дат</label>
      <div class="row">
        <label>С:<input id="sSchF" type="date"></label>
        <label>По:<input id="sSchT" type="date"></label>
        <label><input id="sSchYr" type="checkbox">Каждый год</label>
      </div>
    </div>
    <div class="row">
      <button class="ok" onclick="saveSlot()">Сохранить строку</button>
      <button class="s" onclick="previewSlot()">👁 Посмотреть сейчас</button>
    </div>
    <small>«Посмотреть сейчас» показывает строку из формы, даже не сохранённую и вне расписания.</small>
  </div>
</div>

<div id="p2" class="pane">
  <div class="card">
    <h3>Таймеры по времени + Рассвет/Закат</h3>
    <div id="tmrs"></div>
    <button class="ok" style="margin-top:8px" onclick="saveTmrs()">Сохранить таймеры</button>
  </div>
</div>

<div id="p3" class="pane">
  <div class="card">
    <h3>Wi-Fi и Сеть</h3>
    <div class="row">
      <label>SSID:<input id="ssid"></label>
      <label>Пароль:<input id="pass" type="password"><button type="button" class="eye" onclick="togP('pass')">👁</button></label>
      <label>Имя AP:<input id="apName"></label>
      <label>Пароль AP:<input id="apPass" type="password"><button type="button" class="eye" onclick="togP('apPass')">👁</button></label>
      <label>Пароль прошивки по воздуху (после смены - перезагрузка):<input id="otaPass" type="password"><button type="button" class="eye" onclick="togP('otaPass')">👁</button></label>
      <label>Hostname:<input id="host"></label>
    </div>
    <div class="row" style="margin-top:6px">
      <label><input id="useDHCP" type="checkbox" onchange="updIP()">DHCP (авто-IP; снимите для статичного)</label>
      <label>Стат.IP:<input id="ip" style="width:125px"></label>
      <label>Шлюз (роутер):<input id="gtw" style="width:125px"></label>
    </div>
  </div>
  <div class="card">
    <h3>Матрица и железо ESP8266 (требует перезагрузки)</h3>
    <small>Пины NodeMCU/Wemos: D0=16, D1=5, D2=4, D3=0, D4=2, D5=14, D6=12, D7=13, D8=15. Для ленты доступны: 5, 4, 2, 14, 12, 13</small>
    <div class="row" style="margin-top:6px">
      <label>Ширина:<input id="width" type="number" style="width:65px"></label>
      <label>Высота:<input id="height" type="number" style="width:65px"></label>
      <label>Тип:<select id="mType"><option value="0">Зигзаг</option><option value="1">Параллель</option></select></label>
      <label>Угол:<select id="angle" onchange="updDir()"><option value="0">Лев.низ</option><option value="1">Лев.верх</option><option value="2">Прав.верх</option><option value="3">Прав.низ</option></select></label>
      <label>Напр.:<select id="dir"><option value="0">Вправо</option><option value="1">Вверх</option><option value="2">Влево</option><option value="3">Вниз</option></select></label>
      <label>Цвет:<select id="colOrd"><option value="0">GRB</option><option value="1">RGB</option><option value="2">RBG</option><option value="3">GBR</option><option value="4">BRG</option><option value="5">BGR</option></select></label>
      <label>Пин ленты:<input id="ledPin" type="number" style="width:60px"></label>
      <label>Лимит мА:<input id="curLim" type="number" style="width:80px"></label>
    </div>
    <div class="row" style="margin-top:6px">
      <label><input id="btnEn" type="checkbox">Кнопка</label>
      <label>Пин:<input id="btnPin" type="number" style="width:55px"></label>
      <label>Тип:<select id="btnType"><option value="1">Тактовая</option><option value="0">Сенсор</option></select></label>
      <label><input id="pwrEn" type="checkbox">Реле питания</label>
      <label>Пин:<input id="pwrPin" type="number" style="width:55px"></label>
      <label><input id="pwrHi" type="checkbox">Актив.HIGH</label>
    </div>
  </div>
  <div class="card">
    <h3>Часы, Время и Погода</h3>
    <div class="row">
      <label>NTP:<input id="ntp"></label><label>TZ:<input id="tz" style="width:100px"></label>
      <label>Цвет часов:<input id="clkCol" type="color"></label>
      <label>Ночн.цвет:<select id="nClkCol"><option value="0">Красный</option><option value="1">Зелёный</option><option value="2">Синий</option><option value="3">Голубой</option><option value="4">Пурпур</option><option value="5">Жёлтый</option><option value="6">Белый</option></select></label>
      <label>Ночн.ярк.:<input id="nClkBr" type="number" style="width:65px"></label>
      <label><input id="clkRound" type="checkbox">Круглый 3x5</label>
      <label><input id="clk12" type="checkbox">12ч</label>
      <label><input id="clkTemp" type="checkbox">Темп. в часах</label>
    </div>
    <div class="row" style="margin-top:6px">
      <label>Погода:<select id="wSrc"><option value="0">Выкл</option><option value="1">Яндекс</option><option value="2">OpenWeatherMap</option></select></label>
      <label>Город / ID:<input id="wCity"></label>
      <label>API ключ OWM:<input id="wKey"></label>
      <label>Период(мин):<input id="wPerMin" type="number" style="width:65px"></label>
      <label><input id="wFar" type="checkbox">°F</label>
    </div>
  </div>
  <div class="card">
    <h3>Резервная копия настроек</h3>
    <small>Сохраняет и восстанавливает Wi-Fi, матрицу, эффекты, таймеры и все 30 фраз.</small>
    <div class="row" style="margin-top:8px">
      <button class="s" onclick="location.href='/api/backup'">Скачать файл (.bin)</button>
      <input id="bkFile" type="file" accept=".bin" style="max-width:220px">
      <button class="d" onclick="restoreBk()">Восстановить</button>
    </div>
  </div>
  <div class="row">
    <button class="ok" onclick="saveCfg(false)">Сохранить</button>
    <button class="d" onclick="saveCfg(true)">Сохранить и перезагрузить</button>
    <button class="s" onclick="syncTime()">Синхр. время с браузера</button>
  </div>
</div>

<script>
let S={}, T=[], E=[], curTab=0, drag=null, fails=0, busy=false, lastKey='', rebooted=false;
const $=id=>document.getElementById(id);
const p2=n=>String(n).padStart(2,'0');
function sw(i){curTab=i; if(i===0)setTimeout(poll,0); document.querySelectorAll('.tab').forEach((b,k)=>b.classList.toggle('a',k==i));document.querySelectorAll('.pane').forEach((p,k)=>p.classList.toggle('a',k==i));}
function togP(id){let e=$(id); e.type=(e.type=='password')?'text':'password';}
function updIP(){let d=$('useDHCP').checked; $('ip').disabled=d; $('gtw').disabled=d;}
function netState(ok){
  const b=$('net');
  if(ok){ fails=0; b.style.display='none'; document.body.classList.remove('off'); $('netT').innerText=new Date().toLocaleTimeString(); }
  else { fails++; b.style.display='block'; document.body.classList.add('off'); }
}
async function api(u,o,ms){
  const c=new AbortController(); const t=setTimeout(()=>c.abort(),ms||5000);
  let r;
  try{ r=await fetch(u,Object.assign({signal:c.signal},o||{})); }
  catch(e){ clearTimeout(t); netState(false); let x=new Error('net'); x.net=true; throw x; }
  clearTimeout(t); netState(true); return r;
}
async function poll(){
  if(document.hidden||busy) return;
  busy=true;
  try{ if(curTab===0) await loadState(); else await api('/api/ping',null,3000); }catch(e){}
  busy=false;
}
window.addEventListener('unhandledrejection',e=>{ if(e.reason&&e.reason.net){ e.preventDefault(); alert('Нет связи с панелью: действие не выполнено.'); }});
async function showImm(){ let n=await (await api('/api/state')).json(); if(!n.on){alert('Панель выключена: включите её и повторите');return;} cmd('imm',immTxt.value); }   // свежее состояние: на этой вкладке poll() его не обновляет
// Индикатор отложенной записи: настройки с ползунков и галочек эффектов пишутся во Flash через 2,5 с после последнего изменения
const SVA=['ef','next','ed','edall','br','sp','sc','dm','rn'];
let svT=null, svEnd=0, svHide=null;
function svTouch(){ svEnd=Date.now()+2500; clearTimeout(svHide); if(!svT) svT=setInterval(svTick,200); svTick(); }
async function svTick(){
  let el=$('sv'), left=svEnd-Date.now(); el.style.display='block'; el.className='';
  if(left>0){ el.innerText='Сохранение через '+Math.ceil(left/1000)+'…'; return; }
  clearInterval(svT); svT=null; el.innerText='Отправка…';
  for(let k=0;k<6;k++){
    await new Promise(r=>setTimeout(r,500));
    if(svT) return;   // за это время пошли новые изменения
    try{ let n=await (await api('/api/state')).json(); if(n.dirty&&n.serr){ el.className='d'; el.innerText='⚠ Не сохранено: ошибка записи, повтор через 30 с'; return; } if(!n.dirty){ el.className='ok'; el.innerText='✓ Сохранено'; svHide=setTimeout(()=>{el.style.display='none';},1500); return; } }catch(e){}
  }
  el.innerText='Сохранение не подтверждено';
}
async function cmd(a,v=''){ if(SVA.includes(a)) svTouch(); await api(`/api/cmd?a=${a}&v=${encodeURIComponent(v)}`); loadState(); if(a==='pwr') setTimeout(loadState,1300);}
function ins(t){let e=$('sTxt'); e.value+=t; e.focus();}

async function loadState(){
  let r=await api('/api/state'); let n=await r.json();
  if(S.up!==undefined && n.up<S.up) rebooted=true;
  S=n; E=S.effs; let ed=S.ed||'';
  if(S.fs===false && !window.fsAsked){window.fsAsked=true; if(confirm('Файловая система панели не смонтирована, настройки не сохраняются. Отформатировать её? Все сохранённые данные будут удалены.')){await api('/api/fsformat',{method:'POST'}); alert('Панель перезагружается');}}
  $('title').innerText=S.host+(S.wOk?` (${S.temp>0?'+':''}${S.temp}°${S.tu||'C'})`:'');
  $('btnPwr').className=S.on?'ok':'d';
  const sr=(id,vid,v)=>{ if(drag!==id){ $(id).value=v; $(vid).innerText=v; } };
  sr('br','vBr',S.br); sr('sp','vSp',S.sp); sr('sc','vSc',S.sc);
  $('dm').checked=S.dm; $('rn').checked=S.rn;
  let key=S.ef+'|'+ed+'|'+E.length;
  if(key!==lastKey){
    lastKey=key;
    $('effs').innerHTML=E.map((n,i)=>{
      let on=ed[i]!='0';
      return `<div class="efw ${i==S.ef?'a':''} ${on?'':'off'}"><input type="checkbox" ${on?'checked':''} onchange="cmd('ed',${i})"><button class="efb" onclick="cmd('ef',${i})">${i+1}. ${n}</button></div>`;
    }).join('');
  }
  if(rebooted){ rebooted=false; loadCfg(); loadTexts(Number($('tSlot').value)||0); loadTmrs(); }
}

let cfgLoaded=false;
// допустимые направления для каждого угла подключения: остальные пары прошивка не поддерживает
const DIRV={0:[0,1],1:[0,3],2:[2,3],3:[2,1]};
function updDir(){ let ok=DIRV[+$('angle').value]||[0], d=$('dir'); for(const o of d.options){ o.hidden=o.disabled=!ok.includes(+o.value); } if(!ok.includes(+d.value)) d.value=ok[0]; }
async function loadCfg(){
  let r=await api('/api/cfg'); let c=await r.json();
  ['ssid','pass','apName','apPass','otaPass','host','ip','gtw','width','height','mType','angle','dir','colOrd','ledPin','curLim',
   'btnPin','btnType','pwrPin','ntp','tz','nClkCol','nClkBr','wSrc','wCity','wKey','wPerMin','autoSec','idleMin','txtInt','txtSpd','txtY']
   .forEach(k=>{if($(k))$(k).value=c[k]});
  ['useDHCP','btnEn','pwrEn','pwrHi','clkRound','clk12','clkTemp','wFar','txtEn','txtRnd'].forEach(k=>{if($(k))$(k).checked=c[k]});
  $('clkCol').value='#'+c.clkCol.toString(16).padStart(6,'0');
  cfgLoaded=true;
  updDir();
  updIP();
}

async function saveCfg(reb=false){
  if(!cfgLoaded){alert('Настройки ещё не загружены с панели. Обновите страницу.');return;}
  let c={};
  ['ssid','pass','apName','apPass','otaPass','host','ip','gtw','ntp','tz','wCity','wKey'].forEach(k=>c[k]=$(k).value);
  ['width','height','mType','angle','dir','colOrd','ledPin','curLim','btnPin','btnType','pwrPin','nClkCol','nClkBr','wSrc','wPerMin','autoSec','idleMin','txtInt','txtSpd','txtY']
    .forEach(k=>c[k]=Number($(k).value));
  ['useDHCP','btnEn','pwrEn','pwrHi','clkRound','clk12','clkTemp','wFar','txtEn','txtRnd'].forEach(k=>c[k]=$(k).checked);
  c.clkCol=parseInt($('clkCol').value.slice(1),16); c.reb=reb;
  let r=await api('/api/cfg',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(c)});
  let t=await r.text();
  if(!r.ok){alert(t==='TOO_BIG'?'Слишком большая матрица: максимум 1024 светодиода (например 32x32)':(t==='FS_FULL'?'Не удалось записать во Flash: память заполнена':'Ошибка сохранения: '+t));return;}
  if(reb||t==='RB') alert('Сохранено! Перезагрузка...'); else alert('Сохранено');
}

function fillBgEffs(){
  $('sBgEff').innerHTML=`<option value="-1">Текущий эффект</option><option value="-2">Чёрный фон</option>`+
    E.map((n,i)=>`<option value="${i}">${i+1}. ${n}</option>`).join('');
}

async function loadTexts(sel=0){
  let r=await api('/api/texts'); let j=await r.json(); T=j.list;
  $('tMem').innerText='Память текстов: '+j.used+' из '+j.budget+' байт';
  $('tSlot').innerHTML=T.map((x,i)=>`<option value="${i}">#${i+1} ${x.en?'[ВКЛ] ':''}${(x.p||'— пусто —').replace(/</g,'&lt;')}</option>`).join('');
  $('tSlot').value=sel;
  await loadSlot();
}
async function loadSlot(){
  let r=await api('/api/text?i='+$('tSlot').value); let s=await r.json();
  $('sEn').checked=s.en; $('sTxt').value=s.txt; $('sRnb').checked=s.rnb;
  $('sCol').value='#'+s.col.toString(16).padStart(6,'0');
  $('sBgEff').value=s.bgEff;
  $('sTmOn').checked=s.tmOn; $('sGuar').checked=s.guar;
  $('sNxt').value=s.nxt; $('sNxtSec').value=s.nxtSec; $('sChOnly').checked=s.chOnly;
  $('sTmF').value=`${p2(s.tmFH)}:${p2(s.tmFM)}`;
  $('sTmT').value=`${p2(s.tmTH)}:${p2(s.tmTM)}`;
  $('sCntOn').checked=s.cntOn; $('sCntYr').checked=s.cntYr;
  $('sCntDt').value=`${s.cY}-${p2(s.cM)}-${p2(s.cD)}T${p2(s.cH)}:${p2(s.cMn)}`;
  $('sSchOn').checked=s.schOn; $('sSchYr').checked=s.schYr;
  $('sSchF').value=`${s.fY}-${p2(s.fM)}-${p2(s.fD)}`;
  $('sSchT').value=`${s.tY}-${p2(s.tM)}-${p2(s.tD)}`;
}
function slotObj(){
  if(new TextEncoder().encode($('sTxt').value).length>607){alert('Слишком длинный текст (макс. 607 байт: около 300 русских букв или 607 латинских)');return null;}
  let i=Number($('tSlot').value);
  let dt=$('sCntDt').value.split(/[-T:]/), df=$('sSchF').value.split('-'), dt2=$('sSchT').value.split('-');
  let tf=$('sTmF').value.split(':'), tt=$('sTmT').value.split(':');
  let o={i,en:$('sEn').checked,txt:$('sTxt').value,bgEff:Number($('sBgEff').value),rnb:$('sRnb').checked,col:parseInt($('sCol').value.slice(1),16),
    guar:$('sGuar').checked,nxt:+$('sNxt').value||0,nxtSec:+$('sNxtSec').value||0,chOnly:$('sChOnly').checked,
    tmOn:$('sTmOn').checked,tmFH:+tf[0]||0,tmFM:+tf[1]||0,tmTH:+tt[0]||0,tmTM:+tt[1]||0,
    cntOn:$('sCntOn').checked,cntYr:$('sCntYr').checked,cY:+dt[0]||2027,cM:+dt[1]||1,cD:+dt[2]||1,cH:+dt[3]||0,cMn:+dt[4]||0,
    schOn:$('sSchOn').checked,schYr:$('sSchYr').checked,fY:+df[0]||2026,fM:+df[1]||1,fD:+df[2]||1,tY:+dt2[0]||2026,tM:+dt2[1]||12,tD:+dt2[2]||31};
  return o;
}
async function previewSlot(){
  let o=slotObj(); if(!o) return;
  let r=await api('/api/preview',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(o)});
  if(!r.ok){let m=await r.text(); alert(m==='EMPTY'?'Введите текст строки':(m==='TOO_LONG'?'Слишком длинный текст':(m==='OFF'?'Панель выключена: включите её и повторите':'Ошибка: '+m))); return;}
}
async function saveSlot(){
  let o=slotObj(); if(!o) return;
  let i=o.i;
  let rs=await api('/api/texts',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(o)});
  if(!rs.ok){let m=await rs.text(); alert(m==='NO_MEM'?'Не хватает памяти панели для текстов: сократите или очистите другие строки':(m==='FS_FULL'?'Не удалось записать во Flash':'Ошибка сохранения: '+m));return;}
  await loadTexts(i); alert('Строка сохранена');
}

async function loadTmrs(){
  let r=await api('/api/timers'); let a=await r.json();
  let opts=`<option value="-3">Не используется</option><option value="-2">Выключить</option><option value="-1">Ночные часы</option><option value="0">Демо-режим</option>`+E.map((n,i)=>`<option value="${i+1}">${n}</option>`).join('');
  let names=['Таймер 1','Таймер 2','Таймер 3','Таймер 4','Рассвет','Закат'];
  $('tmrs').innerHTML=a.map((t,i)=>`<div class="row" style="margin:6px 0"><b style="width:75px">${names[i]}</b>`+
    (i<4?`<input id="th${i}" type="time" value="${p2(t.h)}:${p2(t.m)}">`:`<small>${p2(t.h)}:${p2(t.m)}</small>`)+
    `<select id="ta${i}">${opts}</select></div>`).join('');
  a.forEach((t,i)=>$('ta'+i).value=t.act);
}
async function saveTmrs(){
  let a=[];
  for(let i=0;i<6;i++){
    let h=0,m=0; if(i<4){let p=$('th'+i).value.split(':'); h=+p[0]||0; m=+p[1]||0;}
    a.push({h,m,act:Number($('ta'+i).value)});
  }
  await api('/api/timers',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(a)});
  alert('Таймеры сохранены');
}
async function restoreBk(){
  let f=$('bkFile').files[0];
  if(!f){alert('Выберите файл резервной копии (.bin)');return;}
  if(!confirm('Восстановить все настройки, эффекты, таймеры и 30 фраз из файла? Панель перезагрузится.'))return;
  let fd=new FormData(); fd.append('file',f,f.name);
  let r=await api('/api/restore',{method:'POST',body:fd},30000);
  if(r.ok) alert('Настройки восстановлены! Панель перезагружается...');
  else alert('Ошибка: '+(await r.text()));
}
async function syncTime(){await cmd('time',Math.floor(Date.now()/1000)); alert('Время установлено');}
(async()=>{await loadState(); fillBgEffs(); await loadCfg(); await loadTexts(); await loadTmrs();
  ['br','sp','sc'].forEach(id=>$(id).addEventListener('pointerdown',()=>drag=id));
  ['pointerup','pointercancel'].forEach(ev=>addEventListener(ev,()=>drag=null));
  setInterval(poll,2000);
  document.addEventListener('visibilitychange',()=>{if(!document.hidden)poll();});
})();
</script></body></html>
)rawliteral";

// ===================== API ВЕБ-СЕРВЕРА =====================
// Применяет /restore.tmp. Сначала проверяется вся структура файла, и только потом меняются данные.
bool applyBackup(String& err) {
  File f = LittleFS.open("/restore.tmp", "r");
  if (!f) { err = "Нет файла"; return false; }
  size_t fsz = f.size();
  uint8_t pk[6];
  if (fsz < 16 || f.read(pk, 6) != 6) { f.close(); err = "Файл слишком короткий"; return false; }
  uint32_t magic; uint16_t ver;
  memcpy(&magic, pk, 4); memcpy(&ver, pk + 4, 2);
  if (magic != BACKUP_MAGIC) { f.close(); err = "Это не файл резервной копии"; return false; }
  f.seek(0);

  bool v4 = (ver == 4);
  size_t hdrSz, szCfg, szEffI, nEff, szTmrI, nTmr, nTxt, szMeta;
  if (v4) {
    BackupHeaderV4 h;
    if (f.read((uint8_t*)&h, sizeof(h)) != sizeof(h)) { f.close(); err = "Повреждённый заголовок"; return false; }
    hdrSz = sizeof(h); szCfg = h.szCfg;
    szEffI = sizeof(EffParam); nEff = h.szEff / szEffI;
    szTmrI = sizeof(TimerSlot); nTmr = h.szTmr / szTmrI;
    szMeta = sizeof(TextSlotV4); nTxt = h.szTxt / szMeta;
  } else if (ver == BACKUP_VER) {
    BackupHeader h;
    if (f.read((uint8_t*)&h, sizeof(h)) != sizeof(h)) { f.close(); err = "Повреждённый заголовок"; return false; }
    hdrSz = sizeof(h); szCfg = h.szCfg; szEffI = h.szEff; nEff = h.nEff;
    szTmrI = h.szTmr; nTmr = h.nTmr; szMeta = h.szTxt; nTxt = h.nTxt;
  } else { f.close(); err = "Несовместимая версия файла"; return false; }

  if (szCfg < 8 || szCfg > 2048 || szEffI < 1 || szEffI > 64 || nEff > 255 || szTmrI < 1 || szTmrI > 64 ||
      nTmr > 32 || nTxt > 64 || szMeta < 1 || szMeta > 512) { f.close(); err = "Повреждённый заголовок"; return false; }

  // проход 1: проверка структуры и размеров
  size_t pos = hdrSz + szCfg + szEffI * nEff + 1 + szTmrI * nTmr;
  size_t total = 0;
  if (pos > fsz) { f.close(); err = "Файл обрезан"; return false; }
  if (v4) pos += nTxt * szMeta;
  else for (size_t k = 0; k < nTxt; k++) {
    if (pos + szMeta + 2 > fsz) { f.close(); err = "Файл обрезан"; return false; }
    uint16_t len = 0;
    f.seek(pos + szMeta);
    if (f.read((uint8_t*)&len, 2) != 2 || len >= TEXT_MAX) { f.close(); err = "Некорректная длина строки в файле"; return false; }
    total += len + 1;
    pos += szMeta + 2 + len;
  }
  if (pos != fsz) { f.close(); err = "Размер файла не совпадает со структурой"; return false; }
  if (total > TEXT_BUDGET) { f.close(); err = "Тексты не помещаются в память панели"; return false; }

  // проход 2: читаем во временные буферы, в рабочие данные переносим только если прочитано всё
  f.seek(hdrSz);
  Config tc;
  if (!rdPart(f, &tc, sizeof(tc), szCfg) || tc.magic != 0x504E4C01) { f.close(); err = "Повреждённые настройки в файле"; return false; }
  sanitizeConfig(tc);
  const size_t NT = sizeof(timers) / sizeof(timers[0]);
  EffParam*  ne = new (std::nothrow) EffParam[EFF_COUNT];
  TimerSlot* nt = new (std::nothrow) TimerSlot[NT];
  TextSlot*  nx = new (std::nothrow) TextSlot[TEXT_SLOTS];
  char**     ns = (char**)calloc(TEXT_SLOTS, sizeof(char*));
  auto bad = [&](const char* m) -> bool {
    if (ns) for (uint8_t i = 0; i < TEXT_SLOTS; i++) free(ns[i]);
    free(ns); delete[] ne; delete[] nt; delete[] nx;
    f.close(); err = m; return false;
  };
  if (!ne || !nt || !nx || !ns) return bad("Не хватает памяти для восстановления");
  for (size_t i = 0; i < nEff; i++) {
    EffParam e;
    if (!rdPart(f, &e, sizeof(e), szEffI)) return bad("Ошибка чтения файла (эффекты)");
    if (i < EFF_COUNT) ne[i] = e;
  }
  uint8_t ce = 0;
  if (f.read(&ce, 1) != 1) return bad("Ошибка чтения файла");
  if (ce >= EFF_COUNT) ce = EFF_FIRE;
  for (size_t i = 0; i < nTmr; i++) {
    TimerSlot t;
    if (!rdPart(f, &t, sizeof(t), szTmrI)) return bad("Ошибка чтения файла (таймеры)");
    if (i < NT) nt[i] = t;
  }
  for (size_t k = 0; k < nTxt; k++) {
    if (v4) {
      TextSlotV4 v;
      if (!rdPart(f, &v, sizeof(v), szMeta)) return bad("Ошибка чтения файла (строки)");
      v.txt[sizeof(v.txt) - 1] = 0;
      if (k < TEXT_SLOTS) {
        copyV4(nx[k], v);
        size_t len = strlen(v.txt);
        if (len > TEXT_MAX - 1) { len = TEXT_MAX - 1; while (len > 0 && (((uint8_t)v.txt[len]) & 0xC0) == 0x80) len--; }
        if (len) {
          ns[k] = (char*)malloc(len + 1);
          if (!ns[k]) return bad("Не хватает памяти для восстановления");
          memcpy(ns[k], v.txt, len); ns[k][len] = 0;
        }
      }
    } else {
      TextSlot t; uint16_t len = 0;
      if (!rdPart(f, &t, sizeof(t), szMeta) || f.read((uint8_t*)&len, 2) != 2) return bad("Ошибка чтения файла (строки)");
      if (k < TEXT_SLOTS) {
        char* buf = nullptr;
        if (len) {
          buf = (char*)malloc(len + 1);
          if (!buf) return bad("Не хватает памяти для восстановления");
          if (f.read((uint8_t*)buf, len) != len) { free(buf); return bad("Ошибка чтения файла (строки)"); }
          buf[len] = 0;
        }
        sanitizeSlot(t); nx[k] = t; ns[k] = buf;
      } else if (len && !f.seek(f.position() + len)) return bad("Ошибка чтения файла (строки)");
    }
  }
  f.close();
  // всё прочитано - переносим в рабочие данные
  cfg = tc;
  for (uint8_t i = 0; i < EFF_COUNT; i++) effP[i] = ne[i];
  curEff = ce;
  for (size_t i = 0; i < NT; i++) timers[i] = nt[i];
  for (uint8_t i = 0; i < TEXT_SLOTS; i++) { free(textStr[i]); texts[i] = nx[i]; textStr[i] = ns[i]; }
  free(ns); delete[] ne; delete[] nt; delete[] nx;
  if (!fsOk || !(saveConfig() & saveEffects() & saveTimers() & saveTexts())) {
    // в памяти уже новые данные (размеры матрицы могли измениться), на Flash - смесь старых и новых целых файлов: перезагружаемся
    needRestart = true; restartMs = millis();
    err = "Не удалось полностью записать настройки во Flash. Панель перезагрузится, проверьте настройки";
    return false;
  }
  return true;
}

void fillSlot(TextSlot& t, JsonObjectConst d) {
  t.en = d["en"].as<bool>();
  t.col = d["col"] | 0xFFFFFF;
  t.rainbow = d["rnb"].as<bool>();
  t.bgEff = d["bgEff"] | -1;
  t.timeOn = d["tmOn"].as<bool>();
  t.tmFH = constrain((int)(d["tmFH"] | 0), 0, 23);
  t.tmFM = constrain((int)(d["tmFM"] | 0), 0, 59);
  t.tmTH = constrain((int)(d["tmTH"] | 0), 0, 23);
  t.tmTM = constrain((int)(d["tmTM"] | 0), 0, 59);
  t.nxt = constrain((int)(d["nxt"] | 0), 0, (int)TEXT_SLOTS); t.nxtSec = constrain((int)(d["nxtSec"] | 0), 0, 65000);
  t.chainOnly = d["chOnly"].as<bool>(); t.guar = d["guar"].as<bool>();
  t.cntOn = d["cntOn"].as<bool>(); t.cntYearly = d["cntYr"].as<bool>();
  t.cntY = constrain((int)(d["cY"] | 2027), 2000, 2100); t.cntM = constrain((int)(d["cM"] | 1), 1, 12); t.cntD = constrain((int)(d["cD"] | 1), 1, 31);
  t.cntH = constrain((int)(d["cH"] | 0), 0, 23); t.cntMin = constrain((int)(d["cMn"] | 0), 0, 59);
  t.schOn = d["schOn"].as<bool>(); t.schYearly = d["schYr"].as<bool>();
  t.schFY = constrain((int)(d["fY"] | 2026), 2000, 2100); t.schFM = constrain((int)(d["fM"] | 1), 1, 12); t.schFD = constrain((int)(d["fD"] | 1), 1, 31);
  t.schTY = constrain((int)(d["tY"] | 2026), 2000, 2100); t.schTM = constrain((int)(d["tM"] | 12), 1, 12); t.schTD = constrain((int)(d["tD"] | 31), 1, 31);
}

void setupWeb() {
  server.on("/", HTTP_GET, []() { server.sendHeader(F("Cache-Control"), F("no-cache, must-revalidate")); server.send_P(200, "text/html", WEB_HTML); });   // после прошивки браузер сразу берёт новую страницу

  // Форматирование разрешено только если файловая система не смонтировалась (новая плата или повреждение)
  server.on("/api/fsformat", HTTP_POST, []() {
    if (fsOk) { server.send(409, "text/plain", "FS_OK"); return; }
    bool ok = LittleFS.format();
    server.send(ok ? 200 : 500, "text/plain", ok ? "OK" : "ERR");
    if (ok) { needRestart = true; restartMs = millis(); }
  });

  #if PERF_DEBUG
    server.on("/api/perf", HTTP_GET, []() { server.send(200, "text/plain; charset=utf-8", perfBuf); });
  #endif

  server.on("/api/ping", HTTP_GET, []() { server.send(200, "text/plain", "1"); });

  // Показать строку из формы прямо сейчас (без сохранения)
  server.on("/api/preview", HTTP_POST, []() {
    #if ARDUINOJSON_VERSION_MAJOR >= 7
      JsonDocument d;
    #else
      DynamicJsonDocument d(2048);
    #endif
    if (deserializeJson(d, server.arg("plain"))) { server.send(400, "text/plain", "ERR"); return; }
    const char* nt = d["txt"] | "";
    if (strlen(nt) >= TEXT_MAX) { server.send(413, "text/plain", "TOO_LONG"); return; }
    if (!*nt) { server.send(400, "text/plain", "EMPTY"); return; }
    if (!isOn) { server.send(409, "text/plain", "OFF"); return; }
    previewTxt = nt;
    previewSlot = TextSlot();
    fillSlot(previewSlot, d.as<JsonObjectConst>());
    if (textActive) stopRunningText();
    previewPending = true;
    lastIdleMs = millis();
    server.send(200, "text/plain", "OK");
  });

  server.on("/api/state", HTTP_GET, []() {
    #if ARDUINOJSON_VERSION_MAJOR >= 7
      JsonDocument doc;
      JsonArray arr = doc["effs"].to<JsonArray>();
    #else
      DynamicJsonDocument doc(2048);
      JsonArray arr = doc.createNestedArray("effs");
    #endif
    doc["dirty"] = (effDirty || cfgDirty); doc["serr"] = saveErr; doc["fs"] = fsOk; doc["host"] = cfg.host; doc["on"] = isOn; doc["fade"] = pwrFading; doc["ef"] = curEff;
    doc["br"] = cfg.brightness; doc["sp"] = effP[curEff].spd; doc["sc"] = effP[curEff].scale;
    doc["dm"] = cfg.demo; doc["rn"] = cfg.rnd; doc["wOk"] = weatherOk; doc["temp"] = cfg.wFar ? (int)round(curTemp * 9.0 / 5.0) + 32 : (int)curTemp; doc["tu"] = cfg.wFar ? "F" : "C";
    String ed; ed.reserve(EFF_COUNT);
    for (uint8_t i = 0; i < EFF_COUNT; i++) {
      arr.add(EFF_NAMES[i]);
      ed += effP[i].inDemo ? '1' : '0';
    }
    doc["ed"] = ed;
    doc["up"] = millis() / 1000;   // по уменьшению аптайма веб-страница понимает, что панель перезагрузилась
    String out; serializeJson(doc, out);
    server.send(200, "application/json", out);
  });

  server.on("/api/cmd", HTTP_GET, []() {
    String a = server.arg("a"), v = server.arg("v");
    lastIdleMs = millis();
    if (a == "pwr") togglePower();
    else if (a == "nclk") { cfg.demo = false; setEffect(EFF_CLOCK, true); }
    else if (a == "ef")   { cfg.demo = false; saveConfigLater(); setEffect(v.toInt(), false); }
    else if (a == "next") { cfg.demo = false; saveConfigLater(); nextEffect(); }
    else if (a == "ed")   { uint8_t i = v.toInt(); if (i < EFF_COUNT) { effP[i].inDemo = !effP[i].inDemo; saveEffectsLater(); } }
    else if (a == "edall"){ bool f = v.toInt() != 0; for (uint8_t i = 0; i < EFF_COUNT; i++) effP[i].inDemo = f; saveEffectsLater(); }
    else if (a == "br")   { cfg.brightness = constrain(v.toInt(), 4, 255); if (!isNightClock) FastLED.setBrightness(cfg.brightness); saveConfigLater(); }
    else if (a == "sp")   { effP[curEff].spd = constrain(v.toInt(), 1, 255); saveEffectsLater(); }
    else if (a == "sc")   { effP[curEff].scale = constrain(v.toInt(), 0, 255); releaseEffects(); loadingFlag = true; saveEffectsLater(); }
    else if (a == "dm")   { cfg.demo = v.toInt() != 0; lastAutoMs = millis(); lastIdleMs = millis(); saveConfigLater(); }
    else if (a == "rn")   { cfg.rnd = v.toInt() != 0; saveConfigLater(); }
    else if (a == "imm")  { if (isOn) immediateText = v; }
    else if (a == "time") { timeval tv = { (time_t)v.toInt(), 0 }; settimeofday(&tv, nullptr); }
    server.send(200, "text/plain", "OK");
  });

  server.on("/api/cfg", HTTP_GET, []() {
    #if ARDUINOJSON_VERSION_MAJOR >= 7
      JsonDocument d;
    #else
      DynamicJsonDocument d(1536);
    #endif
    d["ssid"]=cfg.ssid; d["pass"]=cfg.pass; d["apName"]=cfg.apName; d["apPass"]=cfg.apPass; d["otaPass"]=cfg.otaPass; d["host"]=cfg.host;
    d["useDHCP"]=cfg.useDHCP;
    d["ip"]=IPAddress(cfg.ip[0],cfg.ip[1],cfg.ip[2],cfg.ip[3]).toString();
    d["gtw"]=IPAddress(cfg.gtw[0],cfg.gtw[1],cfg.gtw[2],cfg.gtw[3]).toString();
    d["width"]=cfg.width; d["height"]=cfg.height; d["mType"]=cfg.mType; d["angle"]=cfg.angle; d["dir"]=cfg.dir;
    d["colOrd"]=cfg.colOrd; d["ledPin"]=cfg.ledPin; d["curLim"]=cfg.curLim;
    d["btnEn"]=cfg.btnEn; d["btnPin"]=cfg.btnPin; d["btnType"]=cfg.btnType;
    d["pwrEn"]=cfg.pwrEn; d["pwrPin"]=cfg.pwrPin; d["pwrHi"]=cfg.pwrHi;
    d["ntp"]=cfg.ntp; d["tz"]=cfg.tz; d["clkCol"]=cfg.clkCol; d["nClkCol"]=cfg.nClkCol; d["nClkBr"]=cfg.nClkBr;
    d["clkRound"]=cfg.clkRound; d["clk12"]=cfg.clk12; d["clkTemp"]=cfg.clkTemp;
    d["wSrc"]=cfg.wSrc; d["wCity"]=cfg.wCity; d["wKey"]=cfg.wKey; d["wPerMin"]=cfg.wPerMin; d["wFar"]=cfg.wFar;
    d["autoSec"]=cfg.autoSec; d["idleMin"]=cfg.idleMin;
    d["txtEn"]=cfg.txtEn; d["txtRnd"]=cfg.txtRnd; d["txtInt"]=cfg.txtInt; d["txtSpd"]=cfg.txtSpd; d["txtY"]=cfg.txtY;
    String out; serializeJson(d, out);
    server.send(200, "application/json", out);
  });

  server.on("/api/cfg", HTTP_POST, []() {
    #if ARDUINOJSON_VERSION_MAJOR >= 7
      JsonDocument d;
    #else
      DynamicJsonDocument d(1536);
    #endif
    if (deserializeJson(d, server.arg("plain"))) { server.send(400, "text/plain", "ERR"); return; }
    const uint16_t oLim = cfg.curLim;
    static Config cfgBak; cfgBak = cfg; const bool hwFbBak = hwFallback; const uint8_t brBak = FastLED.getBrightness();
    const uint8_t oW = cfg.width, oH = cfg.height, oPin = cfg.ledPin, oOrd = cfg.colOrd;
    const String oSsid = cfg.ssid, oPassW = cfg.pass, oAp = cfg.apName, oApPw = cfg.apPass, oHost = cfg.host, oOta = cfg.otaPass; const bool oDhcp = cfg.useDHCP;
    uint8_t oIp[4], oGt[4]; memcpy(oIp, cfg.ip, 4); memcpy(oGt, cfg.gtw, 4);
    {
      int nw = d["width"] | (int)cfg.width, nh = d["height"] | (int)cfg.height;
      if (nw < 1 || nh < 1 || nw > 255 || nh > 255 || nw * nh > MAX_LEDS) { server.send(400, "text/plain", "TOO_BIG"); return; }
    }
    if (!d["ssid"].isNull())   strlcpy(cfg.ssid,   d["ssid"],   sizeof(cfg.ssid));
    if (!d["pass"].isNull())   strlcpy(cfg.pass,   d["pass"],   sizeof(cfg.pass));
    if (!d["apName"].isNull()) strlcpy(cfg.apName, d["apName"], sizeof(cfg.apName));
    if (!d["apPass"].isNull()) strlcpy(cfg.apPass, d["apPass"], sizeof(cfg.apPass));
    if (!d["otaPass"].isNull()) strlcpy(cfg.otaPass, d["otaPass"], sizeof(cfg.otaPass));
    if (!d["host"].isNull())   strlcpy(cfg.host,   d["host"],   sizeof(cfg.host));
    if (!d["useDHCP"].isNull()) cfg.useDHCP = d["useDHCP"].as<bool>();
    IPAddress aIp, aGtw;
    if (!d["ip"].isNull()  && aIp.fromString(d["ip"].as<const char*>()))   for (int i=0;i<4;i++) cfg.ip[i]=aIp[i];
    if (!d["gtw"].isNull() && aGtw.fromString(d["gtw"].as<const char*>())) for (int i=0;i<4;i++) cfg.gtw[i]=aGtw[i];
    if (!d["width"].isNull())  cfg.width  = constrain(d["width"].as<int>(),  8, 128);
    if (!d["height"].isNull()) cfg.height = constrain(d["height"].as<int>(), 8, 128);
    if (!d["mType"].isNull())  cfg.mType  = d["mType"];
    if (!d["angle"].isNull())  cfg.angle  = d["angle"];
    if (!d["dir"].isNull())    cfg.dir    = d["dir"];
    if (!d["colOrd"].isNull()) cfg.colOrd = d["colOrd"];
    if (!d["ledPin"].isNull()) cfg.ledPin = d["ledPin"];
    if (!d["curLim"].isNull()) { int v = d["curLim"].as<int>(); cfg.curLim = v <= 0 ? 0 : constrain(v, 100, 20000); }   // 0 = без лимита
    if (!d["btnEn"].isNull())  cfg.btnEn  = d["btnEn"].as<bool>();
    if (!d["btnPin"].isNull()) cfg.btnPin = d["btnPin"];
    if (!d["btnType"].isNull())cfg.btnType= d["btnType"];
    if (!d["pwrEn"].isNull())  cfg.pwrEn  = d["pwrEn"].as<bool>();
    if (!d["pwrPin"].isNull()) cfg.pwrPin = d["pwrPin"];
    if (!d["pwrHi"].isNull())  cfg.pwrHi  = d["pwrHi"].as<bool>();
    if (!d["ntp"].isNull())    strlcpy(cfg.ntp, d["ntp"], sizeof(cfg.ntp));
    if (!d["tz"].isNull())     strlcpy(cfg.tz,  d["tz"],  sizeof(cfg.tz));
    if (!d["clkCol"].isNull()) cfg.clkCol = d["clkCol"];
    if (!d["nClkCol"].isNull())cfg.nClkCol= constrain(d["nClkCol"].as<int>(), 0, 6);
    if (!d["nClkBr"].isNull()) cfg.nClkBr= constrain(d["nClkBr"].as<int>(), 1, 255);
    if (!d["clkRound"].isNull()) cfg.clkRound = d["clkRound"].as<bool>();
    if (!d["clk12"].isNull())    cfg.clk12    = d["clk12"].as<bool>();
    if (!d["clkTemp"].isNull())  cfg.clkTemp  = d["clkTemp"].as<bool>();
    if (!d["wSrc"].isNull())   cfg.wSrc = constrain(d["wSrc"].as<int>(), 0, 2);
    if (!d["wCity"].isNull())  strlcpy(cfg.wCity, d["wCity"], sizeof(cfg.wCity));
    if (!d["wKey"].isNull())   strlcpy(cfg.wKey,  d["wKey"],  sizeof(cfg.wKey));
    if (!d["wPerMin"].isNull())cfg.wPerMin = constrain(d["wPerMin"].as<int>(), 5, 1440);
    if (!d["wFar"].isNull())   cfg.wFar = d["wFar"].as<bool>();
    if (!d["autoSec"].isNull())cfg.autoSec = constrain(d["autoSec"].as<int>(), 5, 65000);
    if (!d["idleMin"].isNull())cfg.idleMin = constrain(d["idleMin"].as<int>(), 0, 1440);
    if (!d["txtEn"].isNull())  cfg.txtEn = d["txtEn"].as<bool>();
    if (!d["txtRnd"].isNull()) { bool r = d["txtRnd"].as<bool>(); if (r != cfg.txtRnd) textShownMask = 0; cfg.txtRnd = r; }
    if (!d["txtInt"].isNull()) cfg.txtInt = constrain(d["txtInt"].as<int>(), 0, 65000);
    if (!d["txtSpd"].isNull()) cfg.txtSpd = constrain(d["txtSpd"].as<int>(), 10, 250);
    if (!d["txtY"].isNull())   cfg.txtY = constrain(d["txtY"].as<int>(), -16, 16);
    sanitizeConfig(cfg);
    if (hwFallback && (cfg.width != oW || cfg.height != oH)) hwFallback = false;   // пользователь сам задал новый размер: больше не подменяем его исходным
    if (isNightClock) FastLED.setBrightness(max((uint8_t)1, cfg.nClkBr));
    // Размер матрицы / пин / порядок цветов применяются только после перезагрузки:
    // буферы эффектов и FastLED выделены под старые значения.
    bool hw = (cfg.width != oW || cfg.height != oH || cfg.ledPin != oPin || cfg.colOrd != oOrd);
    if (!saveConfig()) {
      cfg = cfgBak; hwFallback = hwFbBak;   // запись не удалась: возвращаем ВСЕ прежние настройки, как после перезагрузки
      FastLED.setBrightness(brBak);
      server.send(500, "text/plain", "FS_FULL"); return;
    }
    if (hw) { cfg.width = oW; cfg.height = oH; cfg.ledPin = oPin; cfg.colOrd = oOrd; }
    else {   // при перезагрузке пины настроит setup(); иначе настраиваем сразу
      if (cfg.btnEn) pinMode(cfg.btnPin, cfg.btnType == 1 ? INPUT_PULLUP : INPUT);
      if (cfg.pwrEn) { pinMode(cfg.pwrPin, OUTPUT); setPowerPin(isOn); }
    }
    setupTime();
    weatherForce = true;
    lastIdleMs = millis();
    bool netChg = oSsid != cfg.ssid || oPassW != cfg.pass || oAp != cfg.apName || oApPw != cfg.apPass || oHost != cfg.host || oOta != cfg.otaPass || oDhcp != cfg.useDHCP || memcmp(oIp, cfg.ip, 4) || memcmp(oGt, cfg.gtw, 4);
    if (cfg.curLim != oLim && cfg.curLim > 0) FastLED.setMaxPowerInVoltsAndMilliamps(5, cfg.curLim);   // новый лимит тока сразу
    bool limOff = (cfg.curLim == 0 && oLim != 0);   // снять лимит на лету FastLED не умеет - нужна перезагрузка
    bool reb = hw || netChg || limOff || d["reb"].as<bool>();
    if (reb) { needRestart = true; restartMs = millis(); }
    server.send(200, "text/plain", reb ? "RB" : "OK");
  });

  server.on("/api/texts", HTTP_GET, []() {
    #if ARDUINOJSON_VERSION_MAJOR >= 7
      JsonDocument doc;
    #else
      DynamicJsonDocument doc(4608);
    #endif
    #if ARDUINOJSON_VERSION_MAJOR >= 7
      JsonArray arr = doc["list"].to<JsonArray>();
    #else
      JsonArray arr = doc.createNestedArray("list");
    #endif
    doc["used"] = textBytesUsed(-1); doc["budget"] = TEXT_BUDGET;
    for (uint8_t i = 0; i < TEXT_SLOTS; i++) {
      #if ARDUINOJSON_VERSION_MAJOR >= 7
        JsonObject o = arr.add<JsonObject>();
      #else
        JsonObject o = arr.createNestedObject();
      #endif
      o["en"] = texts[i].en;
      String p; const char* s = slotText(i); uint8_t cnt = 0;
      while (*s && cnt < 20) {
        uint8_t c = (uint8_t)*s;
        uint8_t n = (c < 0x80) ? 1 : ((c & 0xE0) == 0xC0 ? 2 : ((c & 0xF0) == 0xE0 ? 3 : 4));
        for (uint8_t k = 0; k < n && *s; k++) p += *s++;
        cnt++;
      }
      if (*s) p += "...";
      o["p"] = p;
    }
    String out; serializeJson(doc, out);
    server.send(200, "application/json", out);
  });

  server.on("/api/text", HTTP_GET, []() {
    uint8_t i = server.arg("i").toInt();
    if (i >= TEXT_SLOTS) { server.send(400, "text/plain", "ERR"); return; }
    #if ARDUINOJSON_VERSION_MAJOR >= 7
      JsonDocument o;
    #else
      DynamicJsonDocument o(1536);
    #endif
    o["en"]=texts[i].en; o["txt"]=slotText(i); o["col"]=texts[i].col; o["rnb"]=texts[i].rainbow;
    o["bgEff"]=texts[i].bgEff;
    o["tmOn"]=texts[i].timeOn; o["tmFH"]=texts[i].tmFH; o["tmFM"]=texts[i].tmFM; o["tmTH"]=texts[i].tmTH; o["tmTM"]=texts[i].tmTM;
    o["nxt"]=texts[i].nxt; o["nxtSec"]=texts[i].nxtSec; o["chOnly"]=texts[i].chainOnly; o["guar"]=texts[i].guar;
    o["cntOn"]=texts[i].cntOn; o["cntYr"]=texts[i].cntYearly;
    o["cY"]=texts[i].cntY; o["cM"]=texts[i].cntM; o["cD"]=texts[i].cntD; o["cH"]=texts[i].cntH; o["cMn"]=texts[i].cntMin;
    o["schOn"]=texts[i].schOn; o["schYr"]=texts[i].schYearly;
    o["fY"]=texts[i].schFY; o["fM"]=texts[i].schFM; o["fD"]=texts[i].schFD;
    o["tY"]=texts[i].schTY; o["tM"]=texts[i].schTM; o["tD"]=texts[i].schTD;
    String out; serializeJson(o, out);
    server.send(200, "application/json", out);
  });

  server.on("/api/texts", HTTP_POST, []() {
    #if ARDUINOJSON_VERSION_MAJOR >= 7
      JsonDocument d;
    #else
      DynamicJsonDocument d(2048);
    #endif
    if (deserializeJson(d, server.arg("plain"))) { server.send(400, "text/plain", "ERR"); return; }
    uint8_t i = d["i"] | 0;
    if (i < TEXT_SLOTS) {
      const char* nt = d["txt"] | "";
      if (strlen(nt) >= TEXT_MAX) { server.send(413, "text/plain", "TOO_LONG"); return; }
      TextSlot oldSlot = texts[i];
      char* oldPtr = textStr[i];   // старый текст держим до успешной записи: откат не требует нового выделения памяти
      textStr[i] = nullptr;
      if (setSlotText(i, nt)) { textStr[i] = oldPtr; server.send(507, "text/plain", "NO_MEM"); return; }
      fillSlot(texts[i], d.as<JsonObjectConst>());
      if (!saveTextSlot(i)) {
        free(textStr[i]); textStr[i] = oldPtr; texts[i] = oldSlot;
        server.send(507, "text/plain", "FS_FULL"); return;
      }
      free(oldPtr);
    }
    server.send(200, "text/plain", "OK");
  });

  server.on("/api/timers", HTTP_GET, []() {
    #if ARDUINOJSON_VERSION_MAJOR >= 7
      JsonDocument doc;
    #else
      DynamicJsonDocument doc(1024);
    #endif
    JsonArray arr = doc.to<JsonArray>();
    for (uint8_t i = 0; i < 6; i++) {
      #if ARDUINOJSON_VERSION_MAJOR >= 7
        JsonObject o = arr.add<JsonObject>();
      #else
        JsonObject o = arr.createNestedObject();
      #endif
      o["h"] = (i == 4) ? dawnH : (i == 5 ? duskH : timers[i].h);
      o["m"] = (i == 4) ? dawnM : (i == 5 ? duskM : timers[i].m);
      o["act"] = timers[i].act;
    }
    String out; serializeJson(doc, out);
    server.send(200, "application/json", out);
  });

  server.on("/api/timers", HTTP_POST, []() {
    #if ARDUINOJSON_VERSION_MAJOR >= 7
      JsonDocument doc;
    #else
      DynamicJsonDocument doc(1024);
    #endif
    if (deserializeJson(doc, server.arg("plain"))) { server.send(400, "text/plain", "ERR"); return; }
    JsonArray arr = doc.as<JsonArray>();
    for (uint8_t i = 0; i < 6 && i < arr.size(); i++) {
      if (i < 4) { timers[i].h = constrain((int)(arr[i]["h"] | 0), 0, 23); timers[i].m = constrain((int)(arr[i]["m"] | 0), 0, 59); }
      timers[i].act = constrain((int)(arr[i]["act"] | -3), -3, (int)EFF_COUNT);
      timers[i].fired = false;
    }
    saveTimers();
    server.send(200, "text/plain", "OK");
  });

  // Скачивание резервной копии всех настроек в один файл (.bin)
  server.on("/api/backup", HTTP_GET, []() {
    File f = LittleFS.open("/backup.tmp", "w");
    if (!f) { server.send(500, "text/plain", "FS error"); return; }
    BackupHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = BACKUP_MAGIC; hdr.ver = BACKUP_VER;
    hdr.szCfg = sizeof(cfg); hdr.szEff = sizeof(EffParam); hdr.szTmr = sizeof(TimerSlot); hdr.szTxt = sizeof(TextSlot);
    hdr.nEff = EFF_COUNT; hdr.nTmr = sizeof(timers) / sizeof(timers[0]); hdr.nTxt = TEXT_SLOTS;
    bool wok = true;
    auto wr = [&](const void* p, size_t n) { if (n && f.write((const uint8_t*)p, n) != n) wok = false; };
    wr(&hdr, sizeof(hdr));
    { Config cs = cfgForSave(); wr(&cs, sizeof(cs)); }
    wr(effP, sizeof(EffParam) * EFF_COUNT);
    wr(&curEff, sizeof(curEff));
    wr(timers, sizeof(timers));
    for (uint8_t i = 0; i < TEXT_SLOTS; i++) {
      const char* t = slotText(i);
      uint16_t len = strlen(t);
      wr(&texts[i], sizeof(TextSlot));
      wr(&len, 2);
      wr(t, len);
    }
    f.close();
    if (!wok) { LittleFS.remove("/backup.tmp"); server.send(500, "text/plain", "Write error"); return; }

    f = LittleFS.open("/backup.tmp", "r");
    if (!f) { server.send(500, "text/plain", "Read error"); return; }
    server.sendHeader("Content-Disposition", "attachment; filename=\"panel_backup.bin\"");
    server.streamFile(f, "application/octet-stream");
    f.close();
    LittleFS.remove("/backup.tmp");
  });

  // Восстановление настроек из загруженного файла (.bin)
  server.on("/api/restore", HTTP_POST, []() {
    if (restoreErr) {
      LittleFS.remove("/restore.tmp");
      server.send(400, "text/plain; charset=utf-8", restoreMsg);
      return;
    }
    String err;
    bool ok = applyBackup(err);
    LittleFS.remove("/restore.tmp");
    if (!ok) { server.send(needRestart ? 500 : 400, "text/plain; charset=utf-8", err); return; }
    needRestart = true;
    restartMs = millis();
    server.send(200, "text/plain", "OK");
  }, []() {
    HTTPUpload& up = server.upload();
    if (up.status == UPLOAD_FILE_START) {
      restoreErr = false;
      restoreMsg = "";
      if (restoreFile) restoreFile.close();
      restoreFile = LittleFS.open("/restore.tmp", "w");
      if (!restoreFile) { restoreErr = true; restoreMsg = "Ошибка создания временного файла"; }
    } else if (up.status == UPLOAD_FILE_WRITE) {
      if (!restoreErr && restoreFile) {
        if (up.totalSize + up.currentSize > 32768) {
          restoreErr = true; restoreMsg = "Файл слишком большой";
        } else if (restoreFile.write(up.buf, up.currentSize) != up.currentSize) {
          restoreErr = true; restoreMsg = "Ошибка записи во Flash";
        }
      }
    } else if (up.status == UPLOAD_FILE_END) {
      if (restoreFile) restoreFile.close();
    } else if (up.status == UPLOAD_FILE_ABORTED) {
      if (restoreFile) restoreFile.close();
      LittleFS.remove("/restore.tmp");
      restoreErr = true; restoreMsg = "Загрузка прервана";
    }
  });

  server.begin();
}

// ===================== ПОДКЛЮЧЕНИЕ WI-FI =====================
void beginSta() {
  if (WiFi.getMode() == WIFI_AP) WiFi.mode(WIFI_AP_STA);   // сначала включаем STA, иначе WiFi.config может не примениться
  if (!cfg.useDHCP && cfg.ip[0] != 0) {
    IPAddress ip(cfg.ip[0], cfg.ip[1], cfg.ip[2], cfg.ip[3]);
    IPAddress gw(cfg.gtw[0], cfg.gtw[1], cfg.gtw[2], cfg.gtw[3]);
    IPAddress sn(255, 255, 255, 0);
    WiFi.config(ip, gw, sn, gw, IPAddress(8, 8, 8, 8));
  }
  else WiFi.config(IPAddress(0, 0, 0, 0), IPAddress(0, 0, 0, 0), IPAddress(0, 0, 0, 0));   // вернуть DHCP после статического IP
  WiFi.begin(cfg.ssid, cfg.pass);
}

void startAP(bool keepSta) {
  WiFi.mode(keepSta ? WIFI_AP_STA : WIFI_AP);
  WiFi.softAP(cfg.apName, strlen(cfg.apPass) >= 8 ? cfg.apPass : "12341234");
  apMode = true;
}

bool otaBusy = false;
uint8_t otaLastN = 255; uint32_t otaLastMs = 0;

void startMdns() {
  mdnsOk = MDNS.begin(cfg.host);
  if (mdnsOk) MDNS.enableArduino(8266, true);   // чтобы Arduino IDE видела панель в списке сетевых портов (с запросом пароля)
}

void setupOta() {
  ArduinoOTA.setHostname(cfg.host);
  ArduinoOTA.setPassword(cfg.otaPass);
  ArduinoOTA.onStart([]() {
    flushSaves(); otaBusy = true; otaLastN = 255; otaLastMs = 0;
    if (ArduinoOTA.getCommand() == U_FS) LittleFS.end();
    FastLED.clear(true);
  });
  ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
    ESP.wdtFeed();
    uint8_t n = (uint32_t)done * cfg.width / (total ? total : 1);   // полоса прогресса в последней строке (y = height-1)
    // show() отключает прерывания и может сорвать приём по Wi-Fi: обновляем только при изменении и не чаще раза в 250 мс
    if (done != total && (n == otaLastN || millis() - otaLastMs < 250)) return;   // финальные 100% рисуем всегда
    otaLastN = n; otaLastMs = millis();
    for (uint8_t x = 0; x < cfg.width; x++) drawPixelXY(x, cfg.height - 1, x < n ? CRGB(0, 40, 0) : CRGB(10, 0, 0));
    FastLED.show();
  });
  ArduinoOTA.onError([](ota_error_t) { otaBusy = false; if (ArduinoOTA.getCommand() == U_FS) LittleFS.begin(); });
  ArduinoOTA.begin(false);          // mDNS уже запущен нами (startMdns)
}

void connectWiFi() {
  WiFi.persistent(false);
  WiFi.disconnect(true);
  delay(100);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  WiFi.hostname(cfg.host);
  bool haveSsid = strlen(cfg.ssid) > 0;
  if (haveSsid) {
    WiFi.mode(WIFI_STA);
    beginSta();
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
      delay(200);
      ESP.wdtFeed();
      Serial.print('.');
    }
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi OK: " + WiFi.localIP().toString());
    startMdns(); apMode = false;
  } else {
    Serial.println("\nAP Mode: " + String(cfg.apName));
    // Если SSID задан, остаёмся ещё и клиентом (AP+STA) и периодически пробуем подключиться снова
    startAP(haveSsid);
  }
  lastWifiTry = millis();
}

// Вызывается из loop(): повторное подключение (не больше WIFI_MAX_TRIES попыток, раз в минуту), выключение AP при успехе
void wifiMaintain(uint32_t ms) {
  if (WiFi.status() == WL_CONNECTED) {
    wifiTries = 0; wifiGaveUp = false;
    if (!mdnsOk) startMdns();
    if (apMode) { apMode = false; WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA); }
    return;
  }
  if (wifiGaveUp || strlen(cfg.ssid) == 0) return;
  if (ms - lastWifiTry < 60000UL) return;
  lastWifiTry = ms;
  if (wifiTries >= WIFI_MAX_TRIES) {
    // сдаёмся: перестаём искать сеть и остаёмся доступными по точке доступа
    wifiGaveUp = true;
    WiFi.disconnect();
    startAP(false);
    return;
  }
  wifiTries++;
  beginSta();
}

// ===================== SETUP И LOOP =====================
void setup() {
  ESP.wdtEnable(WDTO_8S);
  Serial.begin(115200);
  random16_set_seed((uint16_t)(RANDOM_REG32 ^ ESP.getCycleCount()));
  loadAll();
  if (cfg.pwrEn) { pinMode(cfg.pwrPin, OUTPUT); setPowerPin(true); }
  if (cfg.btnEn) pinMode(cfg.btnPin, cfg.btnType == 1 ? INPUT_PULLUP : INPUT);
  initLeds();
  connectWiFi();
  setupOta();
  setupTime();
  setupWeb();
  lastAutoMs = lastIdleMs = lastTextEndMs = millis();
  if (WiFi.status() == WL_CONNECTED) fetchWeather();
}

#if PERF_DEBUG
  uint32_t pGapMax = 0, pEffMax = 0, pShowMax = 0, pFrames = 0, pLast = 0, pPrev = 0;
  #define PERF_SHOW() do { uint32_t _t = micros(); FastLED.show(); uint32_t _d = micros() - _t; if (_d > pShowMax) pShowMax = _d; pFrames++; } while (0)
#else
  #define PERF_SHOW() FastLED.show()
#endif

void loop() {
  #if PERF_DEBUG
    { uint32_t t0 = micros(); if (pPrev && t0 - pPrev > pGapMax) pGapMax = t0 - pPrev; pPrev = t0; }
  #endif
  if (needRestart && millis() - restartMs > 800) { flushSaves(); FastLED.clear(true); ESP.restart(); }

  ArduinoOTA.handle();
  if (otaBusy) { yield(); return; }
  server.handleClient();
  if ((effDirty || cfgDirty) && millis() - dirtyMs > saveWait) flushSaves();
  if (needRestart) { yield(); return; }   // ждём перезагрузку: cfg уже может не совпадать с размерами буферов
  MDNS.update();
  handleButton();

  uint32_t ms = millis();
  wifiMaintain(ms);
  if (ms - lastHalfSec >= 500) {
    lastHalfSec = ms;
    dotFlag = !dotFlag;
    checkTimers();
  }

  if (cfg.wSrc > 0 && WiFi.status() == WL_CONNECTED && (weatherForce || (int32_t)(ms - weatherDueMs) >= 0)) {
    fetchWeather();
  }

  if (pwrFading) {   // затухание: эффект продолжает идти, яркость падает (квадратично - на глаз получается ровно)
    uint32_t el = ms - pwrFadeMs;
    if (el >= PWR_FADE_MS) finishPowerOff();
    else if (ms - pwrFadeShowMs >= 25) {
      pwrFadeShowMs = ms;
      uint32_t rem = PWR_FADE_MS - el;
      FastLED.setBrightness((uint8_t)((uint32_t)pwrFadeFrom * rem * rem / (PWR_FADE_MS * PWR_FADE_MS)));
      FastLED.show();
    }
  }
  if (!isOn) { yield(); return; }

  // Автовозврат в авторежим (демо) после бездействия (и после ручного выбора, и после отключения авторежима)
  if (!pwrFading && !cfg.demo && !isNightClock && cfg.idleMin > 0 && (ms - lastIdleMs >= (uint32_t)cfg.idleMin * 60000UL)) {
    cfg.demo = true;
    saveConfig();
    lastAutoMs = ms;
    nextEffect();
  }
  if (!pwrFading && cfg.demo && !textActive && (ms - lastAutoMs >= (uint32_t)cfg.autoSec * 1000UL)) {
    nextEffect();
  }

  if (!textActive && !pwrFading) startNextRunningText();

  uint16_t effDelay = map(255 - effP[curEff].spd, 0, 255, 10, 120);
  if (curEff == EFF_CLOCK) effDelay = 200;
  else if (curEff == EFF_WEATHER) effDelay = 150;

  bool effDue  = (!textActive || activeTextBgEff != -2) && (ms - lastEffMs >= effDelay);
  bool textDue = textActive && (ms - lastTextStepMs >= cfg.txtSpd);   // кадр нужен, только когда пора сдвинуть текст или обновить эффект
  if (effDue || textDue) {
    if (effDue) {
      lastEffMs = ms;
      #if PERF_DEBUG
        uint32_t te = micros();
      #endif
      if (!textActive || activeTextBgEff != -2) runEffect(curEff);
      #if PERF_DEBUG
        te = micros() - te; if (te > pEffMax) pEffMax = te;
      #endif
    }
    if (textActive) {
      saveTextOverlay();
      renderRunningText();
      PERF_SHOW();
      restoreTextOverlay();
    } else {
      PERF_SHOW();
    }
  }
  #if PERF_DEBUG
    if (ms - pLast >= 5000) {
      snprintf(perfBuf, sizeof(perfBuf), "[perf] eff=%u кадров/5с=%lu loop_gap_max=%lu мкс, effect_max=%lu мкс, show_max=%lu мкс, heap=%u, rssi=%d",
               curEff, (unsigned long)pFrames, (unsigned long)pGapMax, (unsigned long)pEffMax, (unsigned long)pShowMax,
               ESP.getFreeHeap(), WiFi.RSSI());
      Serial.println(perfBuf);
      pLast = ms; pFrames = pGapMax = pEffMax = pShowMax = 0;
    }
  #endif
  yield();
}
