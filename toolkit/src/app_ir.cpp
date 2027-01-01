// Infrared: TV remotes as a pad, learned remotes, air conditioners, a code viewer and timers.
#include <IRac.h>
#include <IRrecv.h>
#include <IRremoteESP8266.h>
#include <IRsend.h>
#include <IRutils.h>
#include <driver/rmt.h>
#include <algorithm>
#include <type_traits>
#include "apps.h"
#include "ir_light.h"

namespace {
// Learned pulse lists can be long, so they live in the big slow memory.
template <class T> struct Ps {
  using value_type = T;
  Ps() {}
  template <class U> Ps(const Ps<U>&) {}
  T* allocate(size_t n) { void* p = ps_malloc(n * sizeof(T)); return (T*)(p ? p : malloc(n * sizeof(T))); }
  void deallocate(T* p, size_t) { free(p); }
  template <class U> bool operator==(const Ps<U>&) const { return true; }
  template <class U> bool operator!=(const Ps<U>&) const { return false; }
};
using Raw = std::vector<uint16_t, Ps<uint16_t>>;

struct Key {
  String name;
  int type = UNKNOWN;           // decode_type_t, or RCA
  uint16_t bits = 0;
  uint64_t value = 0;
  std::vector<uint8_t> state;   // long air conditioner messages
  Raw raw;                      // anything the library does not know
};
constexpr int RCA = 1000;       // used by TCL Google TVs, not in the library
String typeName(int t) { return t == RCA ? String("RCA") : typeToString((decode_type_t)t); }
int typeOf(const String& s) { return s == "RCA" ? RCA : (int)strToDecodeType(s.c_str()); }
uint8_t rev8(uint8_t b) { uint8_t r = 0; for (int i = 0; i < 8; i++) r |= (b >> i & 1) << (7 - i); return r; }

// ---------------------------------------------------------------- TV codes
enum Btn : int8_t { POWER, B_ON, B_OFF, VOL_UP, VOL_DN, MUTE, SOURCE, CH_UP, CH_DN, UP, DN, LEFT, RIGHT, B_OK, BACK, B_HOME, B_MENU, PLAY, BTNS };
const char* const BTN[] = {"Power", "On", "Off", "Volume up", "Volume down", "Mute", "Input", "Channel up", "Channel down", "Up", "Down", "Left", "Right", "OK", "Back", "Home", "Menu", "Play"};
const char* const BTN_ID[] = {"power", "on", "off", "vol+", "vol-", "mute", "input", "ch+", "ch-", "up", "down", "left", "right", "ok", "back", "home", "menu", "play"};

// Sets that listen to the same codes. A code up to FFFF gets the prefix in front, 0 = this family has no such button.
// From Flipper-IRDB (CC0), the Harmony archive and IrpProtocols: the codes most files agree on.
struct Fam { const char* id; const char* name; int type; uint8_t bits; uint32_t prefix; uint64_t code[BTNS]; };
const Fam FAMS[] = {
    {"samsung", "Samsung", SAMSUNG, 32, 0xE0E0, {0x40BF, 0, 0x19E6, 0xE01F, 0xD02F, 0xF00F, 0x807F, 0x48B7, 0x08F7, 0x06F9, 0x8679, 0xA659, 0x46B9, 0x16E9, 0x1AE5, 0x9E61, 0x58A7, 0xE21D}},
    {"lg", "LG", NEC, 32, 0x20DF, {0x10EF, 0, 0, 0x40BF, 0xC03F, 0x906F, 0xD02F, 0x00FF, 0x807F, 0x02FD, 0x827D, 0xE01F, 0x609F, 0x22DD, 0x14EB, 0x3EC1, 0xC23D, 0x0DF2}},
    {"rokutv", "Roku TV", NEC, 32, 0x57E3, {0xE817, 0x6897, 0x18E7, 0xF00F, 0x08F7, 0x04FB, 0x748B, 0, 0, 0x9867, 0xCC33, 0x7887, 0xB44B, 0x54AB, 0x6699, 0xC03F, 0x8679, 0x32CD}},
    {"vizio", "Vizio", NEC, 32, 0x20DF, {0x10EF, 0, 0, 0x40BF, 0xC03F, 0x906F, 0xF40B, 0x00FF, 0x807F, 0xA25D, 0x629D, 0xE21D, 0x12ED, 0x22DD, 0x52AD, 0xB44B, 0xF20D, 0xCC33}},
    {"sony", "Sony", SONY, 12, 0, {0xA90, 0x750, 0xF50, 0x490, 0xC90, 0x290, 0xA50, 0x090, 0x890, 0x2F0, 0xAF0, 0x2D0, 0xCD0, 0xA70, 0x62E9, 0x070, 0, 0x2CE9}},
    {"hisense", "Hisense", NEC, 32, 0x00FD, {0xB04F, 0x20DF8E71, 0x20DF4EB1, 0x22DD, 0xC23D, 0x708F, 0x48B7, 0x52AD, 0xD22D, 0x6897, 0xE817, 0x9867, 0x18E7, 0xA857, 0x12ED, 0x04FB, 0x28D7, 0x15EA}},
    {"tcl", "TCL Google TV", RCA, 24, 0, {0x54, 0, 0, 0xF4, 0x74, 0xFC, 0xC5, 0xB4, 0x34, 0x9A, 0x1A, 0x6A, 0xEA, 0x2F, 0xE4, 0x10, 0x37, 0xA8}},
    {"firetv", "Fire TV set", NEC, 32, 0x40BE, {0x629D, 0, 0, 0x30CF, 0x9867, 0x32CD, 0xD22D, 0xF00F, 0x5AA5, 0x12ED, 0xB24D, 0x728D, 0x926D, 0x52AD, 0xB04F, 0xF906, 0x6996, 0xDA25}},
    {"insignia", "Insignia", NEC, 32, 0x61A0, {0xF00F, 0x8679, 0x06F9, 0x30CF, 0xB04F, 0x708F, 0xB847, 0x50AF, 0xD02F, 0x42BD, 0xC23D, 0x6897, 0xA857, 0x18E7, 0xD827, 0, 0x28D7, 0}},
    {"sharproku", "Sharp Roku", NEC, 32, 0x20DF, {0x10EF, 0, 0, 0x40BF, 0xC03F, 0x906F, 0xD02F, 0x00FF, 0x807F, 0x6A95, 0xEA15, 0x1AE5, 0x9A65, 0x5AA5, 0x20DF, 0xC23D, 0, 0x42BD}},
    {"panasonic", "Panasonic", PANASONIC, 48, 0x40040100, {0xBCBD, 0, 0, 0x0405, 0x8485, 0x4C4D, 0xA0A1, 0x2C2D, 0xACAD, 0x5253, 0xD2D3, 0x7273, 0xF2F3, 0x9293, 0x2B2A, 0x40040190A938, 0x4A4B, 0}},
    {"philips", "Philips", RC6, 20, 0, {0x0C, 0, 0, 0x10, 0x11, 0x0D, 0x38, 0x20, 0x21, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x0A, 0x54, 0, 0x2C}},
    {"toshiba", "Toshiba", NEC, 32, 0x02FD, {0x48B7, 0, 0, 0x58A7, 0x7887, 0x08F7, 0x28D7, 0xD827, 0xF807, 0x9867, 0xB847, 0x42BD, 0x02FD, 0x847B, 0x26D9, 0, 0xDA25, 0}},
    {"sharp", "Sharp", NEC, 32, 0x00FE, {0x50AF, 0, 0, 0x7887, 0xFA05, 0x0AF5, 0xCA35, 0xF807, 0x3AC5, 0x7A85, 0x6A95, 0xDA25, 0x1AE5, 0x5AA5, 0x728D, 0, 0xEA15, 0}},
    {"magnavox", "Magnavox", NEC, 32, 0x2107, {0x04FB, 0, 0, 0x06F9, 0x8679, 0x26D9, 0x02FD, 0x0AF5, 0x8A75, 0xCE31, 0x2ED1, 0x6E91, 0xAE51, 0xEE11, 0x1EE1, 0, 0x0EF1, 0}},
    {"emerson", "Emerson", NEC, 32, 0xE144, {0x07F8, 0, 0, 0x0FF0, 0x8F70, 0xCF30, 0, 0x0BF4, 0x13EC, 0x6F90, 0xEF10, 0xE31C, 0x639C, 0xB34C, 0xCE31, 0, 0, 0}},
    {"sanyo", "Sanyo", NEC, 32, 0x1CE3, {0x48B7, 0, 0, 0x708F, 0xF00F, 0x18E7, 0xC837, 0x50AF, 0xD02F, 0x728D, 0xF20D, 0xF807, 0x7887, 0x2AD5, 0xCA35, 0, 0xE817, 0}},
    {"rca", "RCA", NEC, 32, 0x05FA, {0xFA05, 0, 0, 0x02FD, 0xBA45, 0x38C7, 0x58A7, 0xC03F, 0xF807, 0x9A65, 0x8A75, 0x6A95, 0x28D7, 0xAA55, 0x08F7, 0, 0xC837, 0}},
    {"jvc", "JVC", SAMSUNG, 32, 0x7070, {0x30CF, 0, 0, 0x28D7, 0xA857, 0xB04F, 0xF00F, 0x48B7, 0xC837, 0x42BD, 0xC23D, 0x22DD, 0xA25D, 0x629D, 0xDD22, 0x1EE1, 0x8877, 0}},
    {"sceptre", "Sceptre", SONY, 12, 0, {0xA90, 0, 0, 0x490, 0xC90, 0x290, 0xA50, 0x090, 0x890, 0x2F0, 0xAF0, 0x2D0, 0xCD0, 0xD10, 0x690, 0, 0x070, 0}},
    {"rokubox", "Roku box", NEC, 32, 0x5743, {0, 0, 0, 0, 0, 0, 0, 0, 0, 0x9867, 0xCC33, 0x7887, 0xB44B, 0x54AB, 0x6699, 0xC03F, 0x8679, 0x32CD}},
};
constexpr int FAM_N = sizeof FAMS / sizeof *FAMS;
int famOf(const String& id) { for (int i = 0; i < FAM_N; i++) if (id == FAMS[i].id) return i; return -1; }
bool isRoku(int f) { return FAMS[f].prefix == 0x57E3 || FAMS[f].prefix == 0x5743; }

Key tvKey(int f, int b) {
  const Fam& m = FAMS[f];
  Key k;
  k.name = BTN[b];
  k.type = m.type;
  k.bits = m.type == SONY && m.code[b] > 0xFFF ? 15 : m.bits;  // Sony has two lengths
  uint64_t c = m.code[b];
  if (m.type == RCA) { uint8_t r = rev8(c); k.value = 0xF00000 | r << 12 | (uint8_t)~r; }
  else k.value = !c || c > 0xFFFF ? c : (uint64_t)m.prefix << 16 | c;
  return k;
}

struct TvBrand { const char* name; const char* tries; };  // which families to try, best guess first
const TvBrand TV_BRANDS[] = {
    {"Samsung", "samsung"}, {"LG", "lg"}, {"Roku TV, any brand", "rokutv sharproku insignia hisense"}, {"Roku box", "rokubox"}, {"TCL", "rokutv tcl"},
    {"Vizio", "vizio lg"}, {"Sony", "sony"}, {"Hisense", "rokutv hisense sharproku insignia"}, {"Insignia", "rokutv insignia firetv"},
    {"Amazon Fire TV set", "firetv"}, {"Onn", "rokutv firetv"}, {"Panasonic", "panasonic"}, {"Philips", "rokutv philips magnavox"},
    {"Sharp", "rokutv sharproku sharp"}, {"Toshiba", "firetv toshiba"}, {"Element", "firetv rokutv"}, {"Emerson", "magnavox emerson"},
    {"JVC", "rokutv jvc"}, {"Magnavox", "magnavox"}, {"RCA", "rokutv rca"}, {"Sanyo", "rokutv sanyo"}, {"Sceptre", "sceptre"}, {"Westinghouse", "firetv rokutv"},
    {"Another brand", "samsung lg rokutv vizio sony hisense tcl firetv insignia sharproku panasonic philips toshiba sharp magnavox emerson sanyo rca jvc sceptre"},
};

// ---------------------------------------------------------------- air conditioners
// An air conditioner remote sends everything at once: on or off, mode, temperature, fan.
struct Ac : Setpoint {
  int type = UNKNOWN;
  bool on = false;
  String temperature() const { return String(shown(settings.units)) + (showF(settings.units) ? " F" : " C"); }
  stdAc::opmode_t mode = stdAc::opmode_t::kCool;
  stdAc::fanspeed_t fan = stdAc::fanspeed_t::kAuto;
  uint64_t value = 0;          // the message of the real remote, if it was learned:
  std::vector<uint8_t> state;  // details we do not show, such as the exact model, are kept from it
  bool learned() const { return value || state.size(); }
};
const char* const MODES[] = {"Auto", "Cool", "Heat", "Dry", "Fan"};
const char* const FANS[] = {"Auto", "Low", "Medium", "High"};
const stdAc::fanspeed_t FAN_OF[] = {stdAc::fanspeed_t::kAuto, stdAc::fanspeed_t::kLow, stdAc::fanspeed_t::kMedium, stdAc::fanspeed_t::kHigh};
int fanIndex(stdAc::fanspeed_t f) {
  switch (f) {
    case stdAc::fanspeed_t::kMin: case stdAc::fanspeed_t::kLow: return 1;
    case stdAc::fanspeed_t::kMedium: case stdAc::fanspeed_t::kMediumHigh: return 2;
    case stdAc::fanspeed_t::kHigh: case stdAc::fanspeed_t::kMax: return 3;
    default: return 0;
  }
}
String acWords(const Ac& a) {
  return String(a.on ? "On, " : "Off, ") + MODES[constrain((int)a.mode, 0, 4)] + ", " + a.temperature() + ", fan " + String(FANS[fanIndex(a.fan)]);
}

#define IR_HAS(name, call) \
  template <class A, class = void> struct name : std::false_type {}; \
  template <class A> struct name<A, std::void_t<decltype(std::declval<A&>().call)>> : std::true_type {};
IR_HAS(HasPower, setPower(true))
IR_HAS(HasToggle, setPowerToggle(true))
IR_HAS(HasFanWords, convertFan(stdAc::fanspeed_t::kAuto))
IR_HAS(HasLength, getStateLength())
IR_HAS(TakesLength, setRaw((const uint8_t*)nullptr, (uint16_t)1))
template <class A, class... B> constexpr bool oneOf = (std::is_same_v<A, B> || ...);

// The library's IRac class would send by itself, with a software carrier that breaks up. So its brand classes only
// work out the message here, in the order IRac uses, and IrSender sends it.
template <class A> void acBuild(const Ac& w, bool was, Key& k) {
  A a(PIN_IR_TX);
  constexpr bool bytes = std::is_pointer_v<decltype(a.getRaw())>;
  constexpr bool fresh = oneOf<A, IRCoolixAC, IRTranscoldAc>;  // these have special off messages and no model details
  bool changed = w.on != was;
  bool wasOff = oneOf<A, IRBosch144AC> && w.state.size() < kBosch144StateLength;  // a learned off message says nothing else
  if (w.learned() && !fresh && !wasOff) {
    if constexpr (bytes) {
      uint8_t s[kStateSizeMax] = {0};
      uint16_t n = min(w.state.size(), sizeof s);
      memcpy(s, w.state.data(), n);
      if constexpr (TakesLength<A>::value) a.setRaw(s, n);
      else a.setRaw(s);
    } else a.setRaw(w.value);
  }
  int c = lroundf(w.f ? (w.temp - 32) / 1.8f : w.temp);
  auto power = [&] {
    if constexpr (oneOf<A, IRSharpAc>) a.setPower(w.on, was);
    else if constexpr (HasPower<A>::value) a.setPower(w.on);
    if constexpr (HasToggle<A>::value && !oneOf<A, IRYorkAc>) a.setPowerToggle(changed);  // York only declares it
    if constexpr (oneOf<A, IRKelonAc>) a.setTogglePower(changed);
  };
  auto temp = [&] {
    if constexpr (oneOf<A, IRMideaAC, IRNeoclimaAc, IRTrotec3550>) a.setTemp(w.temp, !w.f);
    else if constexpr (oneOf<A, IRGreeAC, IRHaierAC176, IRHaierACYRW02, IRHaierAC160, IRBosch144AC, IRDelonghiAc, IREuromAc, IRTechnibelAc>) a.setTemp(w.temp, w.f);
    else a.setTemp(c);
  };
  if (!(fresh && !w.on)) {
    if (!oneOf<A, IRSharpAc>) power();
    if (fresh) temp();
    a.setMode(a.convertMode(w.mode));
    if (!fresh) temp();
    if constexpr (oneOf<A, IRFujitsuAC>) a.setFanSpeed(a.convertFan(w.fan));
    else if constexpr (oneOf<A, IRSharpAc>) a.setFan(a.convertFan(w.fan, a.getModel()));
    else if constexpr (HasFanWords<A>::value) a.setFan(a.convertFan(w.fan));
    else a.setFan((uint8_t)w.fan);
    if constexpr (oneOf<A, IRSharpAc>) a.setMode(a.convertMode(w.mode));
  }
  // Some name the button that was pressed, so the power goes last when it is what changed.
  if (changed || oneOf<A, IRFujitsuAC, IRSharpAc>) power();
  if constexpr (oneOf<A, IRHaierAC>) a.setCommand(w.on ? kHaierAcCmdOn : kHaierAcCmdOff);
  if constexpr (oneOf<A, IRYorkAc>) {  // the library cannot set York's power bit, nor the name of the button
    uint8_t s[kYorkStateLength];
    memcpy(s, a.getRaw(), sizeof s);
    s[7] = (s[7] & ~0x10) | w.on << 4;
    if (changed) s[6] = 1;
    a.setRaw(s);
  }

  uint16_t bits = IRsend::defaultBits((decode_type_t)w.type);
  if constexpr (bytes) {
    uint16_t n = w.state.size() ? w.state.size() : bits / 8;
    if constexpr (HasLength<A>::value) n = a.getStateLength();
    if (oneOf<A, IRSamsungAc>) n = kSamsungAcStateLength;
    const uint8_t* p = a.getRaw();
    k.state.assign(p, p + min<uint16_t>(n, kStateSizeMax));
    if (oneOf<A, IRSamsungAc> && changed) {  // Samsung only believes on and off in a longer message with this in the middle
      static const uint8_t mid[] = {0x01, 0xD2, 0x0F, 0x00, 0x00, 0x00, 0x00};
      k.state.insert(k.state.begin() + 7, mid, mid + 7);
    }
    if (oneOf<A, IRBosch144AC> && !w.on) k.state.assign(kBosch144Off, kBosch144Off + sizeof kBosch144Off);
  } else {
    k.value = a.getRaw();
    k.bits = bits;
  }
}
void acBuildLg(const Ac& w, bool, Key& k) {
  k.bits = kLgBits;
  if (!w.on) { k.value = 0x88C0051; return; }  // LG has one message for off
  IRLgAc a(PIN_IR_TX);
  if (w.value && w.value != 0x88C0051) a.setRaw(w.value, (decode_type_t)w.type);
  else a.setModel(w.type == LG2 ? lg_ac_remote_model_t::AKB75215403 : lg_ac_remote_model_t::GE6711AR2853M);
  a.setPower(true);
  a.setMode(a.convertMode(w.mode));
  a.setTemp(lroundf(w.f ? (w.temp - 32) / 1.8f : w.temp));
  a.setFan(a.convertFan(w.fan));
  k.value = a.getRaw();
}

using AcBuild = void (*)(const Ac&, bool was, Key&);
AcBuild acBuilder(int type) {
  switch (type) {
#define IR_AC(t, c) case t: return acBuild<c>;
    IR_AC(AIRTON, IRAirtonAc) IR_AC(AIRWELL, IRAirwellAc) IR_AC(AMCOR, IRAmcorAc) IR_AC(BOSCH144, IRBosch144AC) IR_AC(CARRIER_AC64, IRCarrierAc64)
    IR_AC(COOLIX, IRCoolixAC) IR_AC(CORONA_AC, IRCoronaAc) IR_AC(DAIKIN, IRDaikinESP) IR_AC(DAIKIN2, IRDaikin2) IR_AC(DAIKIN64, IRDaikin64)
    IR_AC(DAIKIN128, IRDaikin128) IR_AC(DAIKIN152, IRDaikin152) IR_AC(DAIKIN160, IRDaikin160) IR_AC(DAIKIN176, IRDaikin176) IR_AC(DAIKIN216, IRDaikin216)
    IR_AC(DELONGHI_AC, IRDelonghiAc) IR_AC(ECOCLIM, IREcoclimAc) IR_AC(ELECTRA_AC, IRElectraAc) IR_AC(EUROM, IREuromAc) IR_AC(FUJITSU_AC, IRFujitsuAC)
    IR_AC(GOODWEATHER, IRGoodweatherAc) IR_AC(GREE, IRGreeAC) IR_AC(HAIER_AC, IRHaierAC) IR_AC(HAIER_AC160, IRHaierAC160) IR_AC(HAIER_AC176, IRHaierAC176)
    IR_AC(HAIER_AC_YRW02, IRHaierACYRW02) IR_AC(HITACHI_AC, IRHitachiAc) IR_AC(HITACHI_AC1, IRHitachiAc1) IR_AC(HITACHI_AC264, IRHitachiAc264)
    IR_AC(HITACHI_AC296, IRHitachiAc296) IR_AC(HITACHI_AC344, IRHitachiAc344) IR_AC(HITACHI_AC424, IRHitachiAc424) IR_AC(KELON, IRKelonAc)
    IR_AC(KELON168, IRKelon168Ac) IR_AC(KELVINATOR, IRKelvinatorAC) IR_AC(MIDEA, IRMideaAC) IR_AC(MIRAGE, IRMirageAc) IR_AC(MITSUBISHI_AC, IRMitsubishiAC)
    IR_AC(MITSUBISHI112, IRMitsubishi112) IR_AC(MITSUBISHI136, IRMitsubishi136) IR_AC(MITSUBISHI_HEAVY_88, IRMitsubishiHeavy88Ac)
    IR_AC(MITSUBISHI_HEAVY_152, IRMitsubishiHeavy152Ac) IR_AC(NEOCLIMA, IRNeoclimaAc) IR_AC(PANASONIC_AC, IRPanasonicAc) IR_AC(PANASONIC_AC32, IRPanasonicAc32)
    IR_AC(RHOSS, IRRhossAc) IR_AC(SAMSUNG_AC, IRSamsungAc) IR_AC(SANYO_AC, IRSanyoAc) IR_AC(SANYO_AC88, IRSanyoAc88) IR_AC(SHARP_AC, IRSharpAc)
    IR_AC(TCL112AC, IRTcl112Ac) IR_AC(TEKNOPOINT, IRTcl112Ac) IR_AC(TECHNIBEL_AC, IRTechnibelAc) IR_AC(TECO, IRTecoAc) IR_AC(TOSHIBA_AC, IRToshibaAC)
    IR_AC(TRANSCOLD, IRTranscoldAc) IR_AC(TROTEC, IRTrotecESP) IR_AC(TROTEC_3550, IRTrotec3550) IR_AC(TRUMA, IRTrumaAc) IR_AC(VESTEL_AC, IRVestelAc)
    IR_AC(VOLTAS, IRVoltas) IR_AC(WHIRLPOOL_AC, IRWhirlpoolAc) IR_AC(YORK, IRYorkAc)
#undef IR_AC
    case LG: case LG2: return acBuildLg;
    default: return nullptr;
  }
}
Key acKey(const Ac& a, bool was) {
  Key k;
  k.name = acWords(a);
  k.type = a.type;
  if (AcBuild b = acBuilder(a.type)) b(a, was, k);
  return k;
}

// These send "switch over", not "on" or "off", so nobody but the owner knows which of the two it is.
bool acToggles(int type) {
  switch (type) {
    case AIRWELL: case DAIKIN64: case DAIKIN128: case PANASONIC_AC32: case WHIRLPOOL_AC: case KELON: return true;
    default: return false;
  }
}
// What the message of a real remote says.
bool acRead(const decode_results& r, Ac& a) {
  stdAc::state_t s;
  if (!acBuilder(r.decode_type) || !IRAcUtils::decodeToState(&r, &s, nullptr)) return false;
  if (r.decode_type == RHOSS) s.degrees += kRhossTempMin;  // three slips in the library
  if (r.decode_type == YORK) s.power = r.state[7] & 0x10;
  if (r.decode_type == DELONGHI_AC) { IRDelonghiAc d(PIN_IR_TX); d.setRaw(r.value); s.mode = d.toCommonMode(d.getMode()); }
  a = Ac();
  a.type = r.decode_type;
  a.on = s.power;
  a.mode = s.mode < stdAc::opmode_t::kAuto ? stdAc::opmode_t::kCool : s.mode;
  a.fan = FAN_OF[fanIndex(s.fanspeed)];
  a.temp = constrain((int)lroundf(s.celsius ? s.degrees * 1.8f + 32 : s.degrees), Ac::low(a.f), Ac::high(a.f));
  bool bare = r.decode_type == COOLIX || r.decode_type == TRANSCOLD || r.decode_type == FUJITSU_AC || r.decode_type == LG || r.decode_type == LG2;
  if (bare && !a.on) { a.temp = 72; a.mode = stdAc::opmode_t::kCool; }  // their off message says only that
  if (hasACState(r.decode_type)) a.state.assign(r.state, r.state + min<int>(r.bits / 8, kStateSizeMax));
  else a.value = r.value;
  return true;
}

struct AcBrand { const char* name; int16_t tries[8]; };
const AcBrand AC_BRANDS[] = {
    {"Midea", {MIDEA, COOLIX}}, {"LG", {LG2, LG}}, {"Mitsubishi", {MITSUBISHI_AC, MITSUBISHI136, MITSUBISHI112, MITSUBISHI_HEAVY_152, MITSUBISHI_HEAVY_88}},
    {"Daikin", {DAIKIN, DAIKIN2, DAIKIN216, DAIKIN160, DAIKIN176, DAIKIN128, DAIKIN152, DAIKIN64}}, {"Fujitsu", {FUJITSU_AC}}, {"Gree", {GREE, KELVINATOR}},
    {"Samsung", {SAMSUNG_AC}}, {"Frigidaire", {ELECTRA_AC, TCL112AC, MIDEA, COOLIX}}, {"General Electric", {LG, LG2, HAIER_AC_YRW02, MIDEA}},
    {"Amana", {GREE}}, {"AUX", {ELECTRA_AC}}, {"Bosch", {BOSCH144, COOLIX}}, {"Carrier", {CARRIER_AC64, TOSHIBA_AC, COOLIX, MIDEA}}, {"Comfee", {MIDEA, COOLIX}},
    {"Cooper & Hunter", {GREE}}, {"Corona", {CORONA_AC}}, {"Danby", {MIDEA, COOLIX}}, {"DeLonghi", {DELONGHI_AC}}, {"Electrolux", {ELECTRA_AC, TCL112AC}},
    {"Haier", {HAIER_AC, HAIER_AC_YRW02, HAIER_AC176, HAIER_AC160}}, {"Hisense", {KELON, KELON168}},
    {"Hitachi", {HITACHI_AC424, HITACHI_AC344, HITACHI_AC, HITACHI_AC1, HITACHI_AC264, HITACHI_AC296}}, {"Kelvinator", {KELVINATOR}}, {"Lennox", {MIDEA, COOLIX}},
    {"MrCool", {MIDEA, COOLIX}}, {"Panasonic", {PANASONIC_AC, PANASONIC_AC32}}, {"Pioneer", {MIDEA, COOLIX}}, {"Sanyo", {SANYO_AC, SANYO_AC88}},
    {"Sharp", {SHARP_AC, KELVINATOR}}, {"Soleus Air", {GREE, NEOCLIMA}}, {"TCL", {TCL112AC, TEKNOPOINT}}, {"Toshiba", {TOSHIBA_AC, COOLIX}}, {"Trotec", {TROTEC, TROTEC_3550, MIDEA}},
    {"Vestel", {VESTEL_AC}}, {"Voltas", {VOLTAS}}, {"Whirlpool", {WHIRLPOOL_AC}}, {"York", {YORK, GREE}},
};
String acMaker(int type) {
  for (auto& b : AC_BRANDS) for (int t : b.tries) if (t && t == type) return b.name;
  String s = typeName(type);
  s.replace("_AC", "");
  return s;
}

// ---------------------------------------------------------------- sending
// The library makes the carrier in software, and any interrupt during a pulse breaks the code.
// Here it only works out the pulse lengths, and the RMT hardware sends them while the screen goes on.
class IrSender : public IRsend {
 public:
  IrSender() : IRsend(PIN_IR_TX) {}
  ~IrSender() { if (installed) { irlight::sideJoin(false); rmt_driver_uninstall(CH); } }
  uint16_t mark(uint16_t us) override { add(us, true); return us / 26; }
  void space(uint32_t us) override {
    // Some codes repeat at a fixed pace, and the library subtracts the time it thinks it spent sending.
    if (paced && us > sinceGap && us >= GAP) us = max<uint32_t>(us - sinceGap, GAP);
    add(us, false);
    if (us >= GAP) sinceGap = 0;
  }
  // again: the whole code that many times more, at the pace of a held button. held: how it looks then, if not the same.
  bool code(decode_type_t t, uint64_t value, uint16_t bits, int again = 0, uint64_t held = 0) {
    begin(t);
    if (!send(t, value, bits, minRepeats(t) + (held ? 0 : again))) return false;
    for (int i = 0; held && i < again; i++) send(t, held, bits);
    return play(carrier(t));
  }
  bool state(decode_type_t t, const uint8_t* s, uint16_t n) {
    begin(t);
    return send(t, s, n) && play(carrier(t));
  }
  bool rawCode(const uint16_t* r, int n, uint32_t hz = 38000) {
    begin(UNKNOWN);
    for (int i = 0; i < n; i++) add(r[i], i % 2 == 0);
    return play(hz);
  }
  bool idle() const { return jobs.empty(); }
  bool full() const { return jobs.size() >= 4; }
  bool rested() const { return jobs.empty() && !(endedAt && millis() - endedAt < 40); }
  bool live() const { return installed; }
  bool wake() { return install(); }  // setting the sender up makes its pin output only, so a meter on that pin comes after
  void poll() {  // every pass
    if (playing) {
      if (rmt_wait_tx_done(CH, 0) != ESP_OK) return;
      playing = false;
      endedAt = millis();
      jobs.erase(jobs.begin());
    }
    if (jobs.empty() || (endedAt && millis() - endedAt < 40)) return;  // a receiver needs a pause to tell two presses apart
    // These counts are ticks of the 80 MHz bus clock, not of the 1 us steps of the pulses: the IDF 4.4 driver works out its own
    // carrier the same way (rmt_config: source clock / carrier). On for half of each swing is the most light the receiver's
    // filter can use, a third gives 13 % less. The light would stand its 45 mA (of 70 allowed) even without a pause.
    uint32_t period = APB_CLK_FREQ / jobs[0].hz;
    rmt_set_tx_carrier(CH, true, period / 2, period - period / 2, RMT_CARRIER_LEVEL_HIGH);
    if (rmt_write_items(CH, jobs[0].items.data(), jobs[0].items.size(), false) == ESP_OK) playing = true;
    else jobs.erase(jobs.begin());
  }

 private:
  static constexpr rmt_channel_t CH = irlight::CH;
  static constexpr uint32_t GAP = 10000;
  struct Pulse { uint32_t us; bool on; };
  struct Job { std::vector<rmt_item32_t> items; uint32_t hz; };
  std::vector<Pulse> pulses;
  std::vector<Job> jobs;  // the first one is on air
  uint32_t sinceGap = 0, endedAt = 0;
  bool paced = false, installed = false, playing = false;

  bool install() {
    if (installed) return true;
    rmt_config_t c = RMT_DEFAULT_CONFIG_TX((gpio_num_t)PIN_IR_TX, CH);
    c.tx_config.carrier_en = true;
    installed = rmt_config(&c) == ESP_OK && rmt_driver_install(CH, 0, 0) == ESP_OK;
    if (installed) irlight::sideJoin(true);
    return installed;
  }
  void begin(decode_type_t t) {
    pulses.clear();
    sinceGap = 0;
    paced = t == SONY || t == SONY_38K || t == MITSUBISHI || t == EPSON || t == PIONEER || t == GICABLE || t == NEC || t == SAMSUNG || t == PANASONIC;
  }
  void add(uint32_t us, bool on) {
    if (!us) return;
    sinceGap += us;
    if (pulses.size() && pulses.back().on == on) pulses.back().us += us;
    else pulses.push_back({us, on});
  }
  static uint32_t carrier(decode_type_t t) {
    switch (t) {
      case SONY: case PIONEER: case LUTRON: return 40000;
      case PANASONIC: case DAIKIN2: return 36700;
      case RC5: case RC5X: case RC6: case RCMM: case LASERTAG: case MAGIQUEST: case TROTEC: return 36000;
      case MITSUBISHI: case MITSUBISHI2: return 33000;
      case DISH: return 57600;
      default: return 38000;
    }
  }
  bool play(uint32_t hz) {
    while (pulses.size() && !pulses.back().on) pulses.pop_back();
    if (pulses.empty() || full()) return false;
    if (!install()) return false;
    jobs.push_back({{}, hz});
    auto& items = jobs.back().items;
    items.reserve(pulses.size() / 2 + 8);
    bool half = false;
    auto put = [&](uint32_t us, bool on) {
      if (!half) {
        rmt_item32_t i;
        i.val = 0;
        i.duration0 = us; i.level0 = on;
        items.push_back(i);
      } else {
        items.back().duration1 = us; items.back().level1 = on;
      }
      half = !half;
    };
    for (auto& p : pulses)
      for (uint32_t left = p.us; left;) { uint32_t n = min<uint32_t>(left, 30000); put(n, p.on); left -= n; }
    std::vector<Pulse>().swap(pulses);
    poll();
    return true;
  }
};

// ---------------------------------------------------------------- the app
enum Kind : uint8_t { LEARNED, TV, COOLER };
struct Remote {
  String name;
  Kind kind = LEARNED;
  int fam = 0;            // TV: which row of FAMS
  std::vector<Key> keys;  // LEARNED
  Ac ac;                  // COOLER
};
struct Timer { String remote, button; uint32_t at, total; };  // names, so a renamed or changed remote still works
constexpr size_t MAX_REMOTES = 24, MAX_KEYS = 32, MAX_TIMERS = 6;
constexpr uint32_t DAY = 1440 * 60000UL;
constexpr uint16_t ICE = rgb(96, 190, 255), WARM = rgb(255, 140, 60);

// What the receiver saw last.
struct Got {
  Key key;
  String what, detail;
  int fam = -1, btn = -1;  // if it is a TV code we know
  bool isAc = false;
  Ac ac;
  Raw pic;                 // the pulses, for the picture
  uint32_t total = 0, at = 0;
  int count = 0, held = 0, checks = 0;
  bool same = true;
};

bool sameCode(const Key& a, const Key& b) {
  if (a.type != b.type) return false;
  if (a.raw.size() || b.raw.size()) {
    if (a.raw.size() != b.raw.size()) return false;
    for (size_t i = 0; i < a.raw.size(); i++) if (abs(a.raw[i] - b.raw[i]) > 120 + a.raw[i] / 4) return false;
    return true;
  }
  if (a.state.size() || b.state.size()) return a.state == b.state;
  uint64_t d = a.value ^ b.value;
  if (a.type == RC5 || a.type == RC5X) d &= ~0x800ULL;  // one bit flips on every press
  if (a.type == RC6) d &= ~0x10000ULL;
  return a.bits == b.bits && !d;
}

struct IrApp : App {
  IrApp() : App("ir", "Infrared", "Remotes for TV, fan and cooling", Icon::Ir, rgb(248, 113, 113)) {}
  enum Page : uint8_t { MAIN, PAD, BRANDS, TRY, CAPS, LEARN, CHOICE, NAMES, DEST, NEWNAME, THERMO, WHAT, TIMERS, PICK, DIAL, OPTS, KEYOPTS, SURE, REACH, AIM, SIDE } page = MAIN;
  enum Mode : uint8_t { BUTTONS, VOLUME, UPDOWN, SIDEWAYS, CHANNEL } mode = BUTTONS;
  IRrecv* rx = nullptr;
  IrSender* tx = nullptr;
  decode_results r;
  ui::List list;
  std::vector<int> act;     // what each row of the list does
  int mainSel = 0;
  ui::TextEntry entry;
  std::vector<Remote> remotes;
  std::vector<Timer> timers, shownTimers;  // shownTimers: only for the demo
  int fav = -1;
  bool loaded = false, dirty = false, demo = false;
  Got got;
  uint32_t openedAt = 0, sentAt = 0, rxUntil = 0;
  int cur = 0, kcur = 0, focus = 0, btnSent = -1;
  // finding out which code a TV or air conditioner listens to
  bool cooling = false, tested = false;
  int brand = 0, attempt = 0, chip = 0;
  std::vector<int> tries;
  // learning
  int dest = -1, relearn = -1, look = 0;
  float lookAt = 0;
  // thermostat
  int part = 0;
  bool acWaiting = false, acWas = false;
  uint32_t acAt = 0;
  float needle = NAN;
  // timers
  int minutes = 30;
  String pickRemote, pickButton;
  Page dialFrom = TIMERS;
  // reaching further
  Key aimKey[2];            // volume down, volume up
  int aimFam = -1, tip = 0;
  uint32_t aimAt = 0, aimNext = 0;
  float aimBar = 0.5f;
  bool aimUp = false, fakeSide = false, sideRead = false;
  Page aimFrom = MAIN;
  irlight::Meter meter;     // for ir check
  int checkStep = 0, checkHz = 0, checkShare = 0;
  uint32_t checkAt = 0;

  // ------------------------------------------------------------ files
  static String hex(uint64_t v) { return uint64ToString(v, 16); }
  static void bytesFrom(const char* s, std::vector<uint8_t>& out) {
    for (; s[0] && s[1] && out.size() < kStateSizeMax; s += 2) { char b[3] = {s[0], s[1], 0}; out.push_back(strtoul(b, nullptr, 16)); }
  }
  static String bytesTo(const std::vector<uint8_t>& v) {
    String s;
    char b[3];
    for (uint8_t c : v) { snprintf(b, sizeof b, "%02X", c); s += b; }
    return s;
  }
  static Key keyFrom(JsonObject o) {  // also reads the arrays of version 1
    Key k;
    k.name = ui::ascii(o["n"] | "Button").substring(0, 28);  // 24 and a number
    k.type = typeOf(o["t"] | "UNKNOWN");
    k.bits = o["b"] | 0;
    k.value = strtoull(o["v"] | "0", nullptr, 16);
    if (o["s"].is<const char*>()) bytesFrom(o["s"], k.state);
    for (int v : o["s"].as<JsonArray>()) if (k.state.size() < kStateSizeMax) k.state.push_back(v);
    if (o["r"].is<const char*>()) {
      const char* p = o["r"];
      while (*p && k.raw.size() < 1024) { char* e; k.raw.push_back(strtoul(p, &e, 10)); if (e == p) break; p = *e ? e + 1 : e; }
    }
    for (int v : o["r"].as<JsonArray>()) if (k.raw.size() < 1024) k.raw.push_back(v);
    return k;
  }
  static void keyTo(const Key& k, JsonObject o) {
    o["n"] = k.name;
    o["t"] = typeName(k.type);
    o["b"] = k.bits;
    if (k.raw.size()) {
      String s;
      s.reserve(k.raw.size() * 5);
      for (auto v : k.raw) { if (s.length()) s += ','; s += v; }
      o["r"] = s;
    } else if (k.state.size()) o["s"] = bytesTo(k.state);
    else o["v"] = hex(k.value);
  }
  void load() {
    if (loaded) return;
    loaded = true;
    remotes.clear();
    fav = -1;
    JsonDocument d;
    if (!store::load("/ir.json", d)) return;
    for (JsonObject o : d["remotes"].as<JsonArray>()) {
      if (remotes.size() >= MAX_REMOTES) break;
      Remote m;
      m.name = ui::ascii(o["n"] | "Remote").substring(0, 28);
      if (o["f"].is<const char*>()) {
        m.kind = TV;
        if ((m.fam = famOf(o["f"].as<String>())) < 0) continue;
      } else if (o["a"].is<JsonObject>()) {
        JsonObject a = o["a"];
        m.kind = COOLER;
        m.ac.type = typeOf(a["t"] | "");
        if (!acBuilder(m.ac.type)) continue;
        m.ac.on = a["on"] | false;
        m.ac.f = a["f"] | true;
        m.ac.localF = a["localF"] | m.ac.f;
        m.ac.mode = (stdAc::opmode_t)constrain(a["m"] | 1, 0, 4);
        m.ac.fan = FAN_OF[constrain(a["w"] | 0, 0, 3)];
        m.ac.temp = constrain(a["d"] | 72, Ac::low(m.ac.f), Ac::high(m.ac.f));
        m.ac.value = strtoull(a["v"] | "0", nullptr, 16);
        bytesFrom(a["s"] | "", m.ac.state);
      } else for (JsonObject k : o["k"].as<JsonArray>()) if (m.keys.size() < MAX_KEYS) m.keys.push_back(keyFrom(k));
      remotes.push_back(std::move(m));
    }
    if (d["keys"].size()) {  // version 1 had loose buttons only
      Remote m;
      m.name = "My buttons";
      for (JsonObject k : d["keys"].as<JsonArray>()) if (m.keys.size() < MAX_KEYS) m.keys.push_back(keyFrom(k));
      remotes.push_back(std::move(m));
    }
    fav = d["fav"] | -1;
    if (fav >= (int)remotes.size()) fav = -1;
  }
  bool write() {
    JsonDocument d;
    d["fav"] = fav;
    JsonArray all = d["remotes"].to<JsonArray>();
    for (auto& m : remotes) {
      JsonObject o = all.add<JsonObject>();
      o["n"] = m.name;
      if (m.kind == TV) o["f"] = FAMS[m.fam].id;
      else if (m.kind == COOLER) {
        JsonObject a = o["a"].to<JsonObject>();
        a["t"] = typeName(m.ac.type); a["on"] = m.ac.on; a["f"] = m.ac.f; a["d"] = m.ac.temp; a["m"] = (int)m.ac.mode; a["w"] = fanIndex(m.ac.fan);
        if (m.ac.localF != m.ac.f) a["localF"] = m.ac.localF;
        if (m.ac.state.size()) a["s"] = bytesTo(m.ac.state);
        else if (m.ac.value) a["v"] = hex(m.ac.value);
      } else for (auto& k : m.keys) keyTo(k, o["k"].add<JsonObject>());
    }
    return store::save("/ir.json", d);
  }
  void save() { if (!demo) dirty = true; }  // background() writes it, but never while a code is on air
  void flush() {
    if (!dirty || (tx && !tx->idle())) return;
    dirty = false;
    if (!write()) ui::toast("Could not save: storage full?", col::bad);
  }

  int findRemote(const String& name) { for (size_t i = 0; i < remotes.size(); i++) if (remotes[i].name.equalsIgnoreCase(name)) return i; return -1; }
  static int findKey(const Remote& m, const String& name) { for (size_t i = 0; i < m.keys.size(); i++) if (m.keys[i].name.equalsIgnoreCase(name)) return i; return -1; }
  static int findBtn(const String& s) { for (int i = 0; i < BTNS; i++) if (s.equalsIgnoreCase(BTN[i]) || s.equalsIgnoreCase(BTN_ID[i])) return i; return -1; }
  static String clean(const String& s) {  // names go into "remote/button" commands
    String n = ui::ascii(s);
    n.replace("/", " ");
    n.trim();
    return n.substring(0, 24);
  }
  String freeName(const String& base) {
    String n = base;
    for (int i = 2; findRemote(n) >= 0; i++) n = base + " " + i;
    return n;
  }
  int addRemote(Remote&& m) {
    if (remotes.size() >= MAX_REMOTES) { ui::toast("Full: delete a remote first", col::bad); return -1; }
    m.name = freeName(m.name.length() ? m.name : String("Remote"));
    remotes.push_back(std::move(m));
    save();
    return remotes.size() - 1;
  }
  int addKey(Remote& m, Key k) {
    if (m.keys.size() >= MAX_KEYS) { ui::toast("This remote is full", col::bad); return -1; }
    String base = k.name;
    for (int i = 2; findKey(m, k.name) >= 0; i++) k.name = base + " " + i;
    m.keys.push_back(std::move(k));
    save();
    return m.keys.size() - 1;
  }
  void rename(int i, const String& to) {
    String n = clean(to);
    if (!n.length() || n.equalsIgnoreCase(remotes[i].name)) return;
    n = freeName(n);
    for (auto& t : shown()) if (t.remote == remotes[i].name) t.remote = n;
    remotes[i].name = n;
    save();
  }
  void removeRemote(int i) {
    String n = remotes[i].name;
    auto& ts = shown();
    ts.erase(std::remove_if(ts.begin(), ts.end(), [&](Timer& t) { return t.remote == n; }), ts.end());
    remotes.erase(remotes.begin() + i);
    if (fav == i) fav = -1;
    else if (fav > i) fav--;
    acWaiting = false;  // cur may point to another one now, or to none
    save();
  }
  void removeKey(int i, int k) {
    String n = remotes[i].name, b = remotes[i].keys[k].name;
    auto& ts = shown();
    ts.erase(std::remove_if(ts.begin(), ts.end(), [&](Timer& t) { return t.remote == n && t.button == b; }), ts.end());
    remotes[i].keys.erase(remotes[i].keys.begin() + k);
    save();
  }

  // ------------------------------------------------------------ sending
  // fam: the code comes from FAMS. Those go out twice when there is time, for a weak spot in the light, but only where the
  // maker's own remote sends the whole code again while a button is held: the TV still sees one press. Sony gets four, not three.
  // The other NEC sets (LG, Vizio, Fire TV ...) get one: there a held button sends a short "still held" that carries no code and
  // cannot help, and a second whole code would be a second press, so power would go on and off again.
  bool send(const Key& k, int fam = -1) {
    bool calm = millis() - sentAt > 400 && (!tx || tx->idle());  // not while the knob is turning: it would fall behind
    sentAt = millis();
    if (demo || checkStep) return true;
    if (!tx) tx = new IrSender;
    if (tx->full()) return true;  // the knob is faster than the TV: drop it
    int again = calm && fam >= 0 && (k.type != NEC || isRoku(fam));
    if (k.raw.size()) return tx->rawCode(k.raw.data(), k.raw.size());
    if (k.type == RCA) {
      uint16_t p[104];
      int n = 0;
      for (int turn = 0; turn <= again; turn++) {
        if (turn) p[n++] = 8000;
        p[n++] = 4000; p[n++] = 4000;
        for (int i = 23; i >= 0; i--) { p[n++] = 500; p[n++] = k.value >> i & 1 ? 2000 : 1000; }
        p[n++] = 500;
      }
      return tx->rawCode(p, n, 56000);
    }
    decode_type_t t = (decode_type_t)k.type;
    if (k.state.size()) return tx->state(t, k.state.data(), k.state.size());
    uint64_t v = k.value;
    static bool flip = false;  // these take two equal messages as one long press, so every press flips a bit
    if (t == RC5 || t == RC5X || t == RC6) if ((flip = !flip)) v = t == RC6 ? tx->toggleRC6(v, k.bits) : tx->toggleRC5(v);
    return tx->code(t, v, k.bits, again, again && t == NEC ? v ^ 0x0101 : 0);  // a held Roku button sets a mark in the code
  }
  bool ready() const { return demo || (!checkStep && (!tx || !tx->full())); }
  bool sendBtn(int fam, int b) {
    if (!FAMS[fam].code[b]) return false;
    btnSent = b;
    return send(tvKey(fam, b), fam);
  }
  bool sendAc(Ac& a, bool was) { return send(acKey(a, was)); }
  // Asked for on or off by name: say it in full, even if it should be so already. But never switch over by mistake.
  static bool told(const Ac& a, bool was) { return acToggles(a.type) ? was : !a.on; }
  // One press by name, for commands and timers. "" = sent, else what is wrong.
  String press(Remote& m, const String& button) {
    if (!ready()) return "still sending the last ones, try again in a second";
    bool on = button.equalsIgnoreCase("on"), off = button.equalsIgnoreCase("off");
    if (m.kind == TV) {
      int b = findBtn(button);
      if (b < 0) return "no button " + button + " on this remote. Buttons: power on off vol+ vol- mute input ch+ ch- up down left right ok back home menu play";
      if ((on || off) && !FAMS[m.fam].code[b]) b = POWER;  // most sets have one power button for both
      if (!FAMS[m.fam].code[b]) return String(FAMS[m.fam].name) + " has no code for " + button;
      return sendBtn(m.fam, b) ? "" : "could not send";
    }
    if (m.kind == COOLER) {
      if (!on && !off) return "an air conditioner takes on or off here. Use ir ac for more";
      bool was = m.ac.on;
      m.ac.on = on;
      save();
      if (isOpen(this) && page == MAIN) go(MAIN);  // it shows the state
      return sendAc(m.ac, told(m.ac, was)) ? "" : "could not send";
    }
    int k = findKey(m, button);
    if (k < 0) return "no button " + button + " on this remote. ir list shows them";
    return send(m.keys[k]) ? "" : "could not send this kind of code";
  }

  // ------------------------------------------------------------ reaching further
  static bool canAim(const Remote& m) {
    if (m.kind == TV) return FAMS[m.fam].code[VOL_UP] && FAMS[m.fam].code[VOL_DN];
    return m.kind == LEARNED && findKey(m, BTN[VOL_UP]) >= 0 && findKey(m, BTN[VOL_DN]) >= 0;
  }
  void openAim(int i, Page from) {
    const Remote& m = remotes[cur = i];
    aimFam = m.kind == TV ? m.fam : -1;
    for (int up = 0; up < 2; up++) aimKey[up] = m.kind == TV ? tvKey(m.fam, up ? VOL_UP : VOL_DN) : m.keys[findKey(m, BTN[up ? VOL_UP : VOL_DN])];
    aimFrom = from;
    aimAt = tip = 0;
    go(AIM);
  }
  void aimSend(bool up) {
    aimUp = up;
    send(aimKey[up], aimFam);
    aimNext = millis() + 1000;
  }
  void aimStop() {  // every up gets its down, so the volume ends where it began
    if (aimAt && aimUp) aimSend(false);
    aimAt = 0;
    aimUp = false;
  }
  bool sideOn() const { return demo ? fakeSide : irlight::side; }
  bool setSide(bool on) {
    if (demo) { fakeSide = on; return true; }
    irlight::sideSet(on, tx && tx->live());
    JsonDocument d;
    d["side"] = on;
    return store::save("/ir_light.json", d);
  }
  // One long flash to count and weigh, then five short ones for the receiver, which goes half blind in a long one.
  void checkLight() {
    static constexpr int LONG = 30000, FLASHES = 5;
    if (!checkStep) return;
    uint32_t now = millis();
    bool late = now - checkAt > 2000;
    auto next = [&] { checkStep++; sentAt = now; };
    if (checkStep == 1 && tx->rested()) {
      const uint16_t p[] = {LONG};
      late |= !tx->wake() || !meter.start() || !tx->rawCode(p, 1);
      if (!late) checkShare = meter.share();
      next();
    } else if (checkStep == 2 && tx->idle() && now - sentAt > 250) {
      checkHz = lroundf(meter.count(0) * 1e6f / LONG);
      pcnt_counter_clear(PCNT_UNIT_1);
      const uint16_t p[] = {900, 1500, 900, 1500, 900, 1500, 900, 1500, 900};
      late |= !tx->rawCode(p, 2 * FLASHES - 1);
      next();
    } else if (checkStep == 3 && tx->idle() && now - sentAt > 60) next();
    if (!late && checkStep < 4) return;
    int seen = meter.count(1);
    meter.stop();
    checkStep = 0;
    JsonDocument d;
    d["event"] = "ir"; d["check"] = late ? "failed" : "done";
    if (late) d["error"] = "the light did not start";
    else {
      d["hz"] = checkHz; d["on_percent"] = checkShare;
      d["light_fine"] = abs(checkHz - 38000) < 400 && abs(checkShare - 50) < 5;
      d["heard_itself"] = seen >= FLASHES - 1 && seen <= FLASHES + 3; d["flashes"] = FLASHES; d["seen"] = seen;
    }
    d["extra_light"] = irlight::side;
    cmd::event(d);
  }

  // ------------------------------------------------------------ receiving
  void listen(bool on) {
    if (on && !rx) {
      rx = new IRrecv(PIN_IR_RX, 1024, 50, true);
      rx->setUnknownThreshold(12);
      rx->enableIRIn();
    } else if (!on && rx) {
      delete rx;  // this also stops it
      rx = nullptr;
    }
  }
  static int famBtn(const Key& k, int f) {
    const Fam& m = FAMS[f];
    if (m.type == NEC ? k.type != NEC && k.type != NEC_LIKE : k.type != m.type) return -1;
    uint64_t v = k.value;
    if (k.type == RC6) v &= 0xFFFF;
    for (int b = 0; b < BTNS; b++) if (m.code[b]) { Key t = tvKey(f, b); if (t.value == v && t.bits == k.bits) return b; }
    return -1;
  }
  void describe(Got& g) {
    Key& k = g.key;
    g.fam = g.btn = -1;
    String makers;
    int close = -1, n = 0;
    for (int f = 0; f < FAM_N; f++) {
      int b = famBtn(k, f);
      if (b >= 0 && (g.btn < 0 || b == g.btn)) {
        if (g.fam < 0) { g.fam = f; g.btn = b; }
        if (n++ < 3) { if (makers.length()) makers += "/"; makers += FAMS[f].name; }
      }
      if (close < 0 && FAMS[f].prefix && FAMS[f].type == k.type && k.value >> 16 == FAMS[f].prefix) close = f;
    }
    if (!makers.endsWith("TV") && !makers.endsWith("box") && !makers.endsWith("set")) makers += " TV";
    if (g.isAc) {
      g.what = acMaker(k.type) + " air conditioner";
      g.detail = acWords(g.ac);
    } else if (g.fam >= 0) {
      g.what = String(BTN[g.btn]) + ", " + makers;
      g.detail = typeName(k.type) + " code " + upper(k.value) + ", " + k.bits + " bits";
    } else if (k.raw.size()) {
      g.what = "A code of its own kind";
      g.detail = String(k.raw.size()) + " pulses, copied exactly as they came";
    } else if (k.state.size()) {
      g.what = "A long " + typeName(k.type) + " message";
      g.detail = String(k.state.size()) + " bytes, usually from an air conditioner";
    } else {
      g.what = close >= 0 ? String("Another ") + FAMS[close].name + " button" : typeName(k.type) + " remote code";
      g.detail = "Code " + upper(k.value) + ", " + k.bits + " bits";
    }
  }
  static String upper(uint64_t v) { String s = hex(v); s.toUpperCase(); return s; }
  static bool rcaFrom(const Raw& p, uint64_t& v) {
    if (p.size() != 51 && p.size() != 52) return false;
    if (abs(p[0] - 4000) > 700 || abs(p[1] - 4000) > 700) return false;
    v = 0;
    for (int i = 3; i < 50; i += 2) v = v << 1 | (p[i] > 1500);
    return (v >> 12 & 0xFFF) == (~v & 0xFFF);
  }
  // What the receiver has just seen, taken apart. False: noise.
  bool take(Got& g) {
    if (r.overflow || (r.decode_type == UNKNOWN && r.rawlen < 24)) return false;
    Key& k = g.key;
    k.type = r.decode_type;
    k.bits = r.bits;
    g.pic.reserve(r.rawlen);
    for (int i = 1; i < r.rawlen; i++) { uint32_t us = r.rawbuf[i] * kRawTick; g.pic.push_back(min<uint32_t>(us, 65535)); g.total += us; }
    if (r.decode_type == UNKNOWN) {
      uint64_t v;
      if (rcaFrom(g.pic, v)) { k.type = RCA; k.bits = 24; k.value = v; }
      else k.raw = g.pic;
    } else if (hasACState(r.decode_type)) k.state.assign(r.state, r.state + min<int>(r.bits / 8, kStateSizeMax));
    else {
      k.value = r.value;
      // a held Roku button marks its repeats: take the plain code
      if (k.type == NEC && (k.value >> 16 == 0x57E3 || k.value >> 16 == 0x5743) && (k.value & 0x0101) == 0x0100) k.value ^= 0x0101;
    }
    if (k.type != RCA) g.isAc = acRead(r, g.ac);
    g.at = millis();
    describe(g);
    return true;
  }
  void receive() {
    if (!rx || !rx->decode(&r)) return;
    if (isOpen(this) && (page == CHOICE || page == NAMES || page == DEST || page == NEWNAME)) { rx->resume(); return; }  // the last code is just being saved
    Got g;
    if (r.repeat) {
      if (got.count) { got.held++; got.at = millis(); }
    } else if (take(g)) {
      Key& k = g.key;
      bool fresh = got.at && millis() - got.at < 250;  // the same press, sent again
      g.count = got.count + (fresh ? 0 : 1);
      g.checks = got.checks;
      g.same = got.same;
      if (got.key.type != UNKNOWN || got.key.raw.size()) {
        bool eq = sameCode(got.key, k);
        if (fresh) g.held = got.held + 1;
        else if (page == LEARN) { g.checks++; g.same = eq || g.isAc; }
      }
      if (!fresh || !sameCode(got.key, k)) {
        sfx::tone(1500, 40, 0.5f);
        JsonDocument d;
        d["event"] = "ir"; d["type"] = typeName(k.type); d["bits"] = k.bits;
        if (k.state.size()) d["bytes"] = bytesTo(k.state);
        else if (!k.raw.size()) d["value"] = upper(k.value);
        d["raw"] = k.raw.size();
        d["what"] = g.what;
        d["detail"] = g.detail;
        cmd::event(d);
      }
      got = std::move(g);
      noteActivity();
    }
    rx->resume();
  }
  void forget() { got = Got(); look = 0; lookAt = 0; }

  // ------------------------------------------------------------ always running
  void background() override {
    if (!sideRead) {
      sideRead = true;
      JsonDocument d;
      irlight::sideSet(store::load("/ir_light.json", d) && (d["side"] | false), false);
    }
    receive();
    if (rxUntil && (int32_t)(millis() - rxUntil) >= 0) {
      rxUntil = 0;
      if (!(isOpen(this) && (page == LEARN || page == WHAT))) listen(false);
      JsonDocument d;
      d["event"] = "ir"; d["listen"] = "end"; d["codes"] = got.count;
      cmd::event(d);
    }
    if (tx) {
      tx->poll();
      checkLight();
      if (tx->idle() && !checkStep && !isOpen(this) && millis() - sentAt > 500) { delete tx; tx = nullptr; }
    }
    for (size_t i = 0; i < timers.size(); i++) {
      if ((int32_t)(millis() - timers[i].at) < 0 || !ready()) continue;
      Timer t = timers[i];
      timers.erase(timers.begin() + i);
      if (demo) endDemo();
      load();
      int m = findRemote(t.remote);
      String why = m < 0 ? "this remote is gone" : press(remotes[m], t.button);
      if (!why.length() && m >= 0 && remotes[m].kind == TV && t.button == "Off" && FAMS[remotes[m].fam].code[B_OFF]) press(remotes[m], t.button);  // a real off code may be sent twice
      ui::toast(why.length() ? "Timer: " + why : t.remote + ": " + t.button + " sent", why.length() ? col::bad : col::good, 4000);
      sfx::ok();
      JsonDocument d;
      d["event"] = "ir"; d["timer"] = "done"; d["remote"] = t.remote; d["button"] = t.button; d["sent"] = !why.length();
      cmd::event(d);
      break;
    }
    flush();
    if (loaded && !isOpen(this) && !dirty) { std::vector<Remote>().swap(remotes); loaded = false; }
  }
  bool busy() override { return timers.size() || dirty || rxUntil || checkStep || (tx && !tx->idle()); }
  bool keepAwake() override { return (page == AIM && aimAt) || ((page == LEARN || page == WHAT) && millis() - max(openedAt, got.at) < 300000); }

  // ------------------------------------------------------------ pages
  void row(int a, const String& label, const String& value = "", Icon i = Icon::COUNT, uint16_t c = col::text) {
    list.add(label, value, c);
    list.setIcon(i);
    act.push_back(a);
  }
  static String kindWords(const Remote& m) {
    if (m.kind == TV) return FAMS[m.fam].name;
    if (m.kind == COOLER) return String(m.ac.on ? "On, " : "Off, ") + m.ac.temperature();
    return String(m.keys.size()) + (m.keys.size() == 1 ? " button" : " buttons");
  }
  void go(Page p) {
    if (page == MAIN) mainSel = list.sel;
    if (page == THERMO && p != THERMO) leaveThermo();
    if (page == AIM) aimStop();
    page = p;
    openedAt = millis();
    list.clear();
    act.clear();
    if (!demo) listen(p == LEARN || p == WHAT || rxUntil);
    switch (p) {
      case MAIN:
        dest = relearn = -1;
        cooling = false;
        for (size_t i = 0; i < remotes.size(); i++)
          row(100 + i, remotes[i].name, kindWords(remotes[i]), (int)i == fav ? Icon::Star : remotes[i].kind == TV ? Icon::Tv : remotes[i].kind == COOLER ? Icon::Sensor : Icon::Ir);
        row(1, "TV by brand", "", Icon::Plus);
        row(2, "Air conditioner", "", Icon::Plus);
        row(3, "Learn a button", "", Icon::Spark);
        row(4, "What is this remote?", "", Icon::Chart);
        row(6, "Reach further", "aim helper", Icon::Light);
        row(5, "Timers", nextTimer(), Icon::Clock);  // the last one: loop() keeps its time fresh
        list.sel = constrain(mainSel, 0, (int)list.items.size() - 1);
        break;
      case BRANDS:
        if (cooling) { row(-1, "Learn it from its remote", "one press", Icon::Spark); for (auto& b : AC_BRANDS) row(act.size() - 1, b.name); }
        else for (auto& b : TV_BRANDS) row(act.size(), b.name);
        break;
      case LEARN: forget(); break;
      case WHAT: forget(); break;
      case REACH: {
        bool roku = false, any = false;
        for (size_t i = 0; i < remotes.size(); i++) {
          roku |= remotes[i].kind == TV && isRoku(remotes[i].fam);
          if (canAim(remotes[i])) { row(100 + i, remotes[i].name, "aim helper", remotes[i].kind == TV ? Icon::Tv : Icon::Ir); any = true; }
        }
        if (!any) row(3, "Aim helper", "add a TV first", Icon::Tv);
        row(1, "Extra light on the side socket", sideOn() ? "on" : "off", Icon::Light);
        if (roku) row(2, "Roku over Wi-Fi", "no aiming", Icon::Wifi);
        break;
      }
      case CHOICE:
        if (got.isAc) row(1, "Make a thermostat page", acMaker(got.key.type), Icon::Sensor);
        else row(2, String("Add the whole ") + FAMS[got.fam].name, "all buttons", Icon::Tv);
        row(3, "Save just this button", "", Icon::Ir);
        break;
      case NAMES: {
        if (got.btn >= 0) row(got.btn, BTN[got.btn], "suggested", Icon::Star);
        row(-1, "Type a name", "", Icon::Keyboard);
        for (int b = 0; b < BTNS; b++) if (b != got.btn) row(b, BTN[b]);
        static const char* const more[] = {"Light", "Speed", "Swing", "Timer", "Mode", "Bass", "Next", "Stop"};
        for (int i = 0; i < 8; i++) row(BTNS + i, more[i]);
        break;
      }
      case DEST:
        row(-1, "A new remote", "", Icon::Plus);
        for (size_t i = 0; i < remotes.size(); i++) if (remotes[i].kind == LEARNED) row(i, remotes[i].name, kindWords(remotes[i]), Icon::Ir);
        break;
      case NEWNAME: {
        static const char* const names[] = {"TV", "Sound bar", "Fan", "Light", "Projector", "Heater", "Fireplace", "Camera", "Stereo", "Toy"};
        for (auto n : names) row(0, n);
        row(-1, "Type a name", "", Icon::Keyboard);
        break;
      }
      case PICK:
        for (auto& m : remotes) {
          if (m.kind == LEARNED) for (auto& k : m.keys) row(0, m.name, k.name, Icon::Ir);
          else { row(0, m.name, "Off", m.kind == TV ? Icon::Tv : Icon::Sensor); row(0, m.name, "On", m.kind == TV ? Icon::Tv : Icon::Sensor); }
        }
        break;
      case OPTS: {
        const Remote& m = remotes[cur];
        row(1, "Open", kindWords(m), m.kind == TV ? Icon::Tv : m.kind == COOLER ? Icon::Sensor : Icon::Ir);
        if (m.kind != LEARNED) row(2, "Turn off in ...", "timer", Icon::Clock);
        row(3, "Opens first", cur == fav ? "yes" : "no", Icon::Star);
        if (canAim(m)) row(8, "Aim helper", "", Icon::Light);
        if (m.kind == COOLER) row(4, settings.units.choice[Units::Temperature] == Units::App ? "Degrees" : "Local degrees", m.ac.localF ? "Fahrenheit" : "Celsius", Icon::Sensor);
        if (m.kind == COOLER) row(7, "Right now it is", m.ac.on ? "on" : "off", Icon::Gear);
        row(5, "Rename", "", Icon::Keyboard);
        row(6, "Delete", "", Icon::COUNT, col::bad);
        break;
      }
      case KEYOPTS:
        row(1, "Send", "", Icon::Ir);
        row(2, "Send in ...", "timer", Icon::Clock);
        row(3, "Rename", "", Icon::Keyboard);
        row(4, "Learn it again", "", Icon::Spark);
        row(5, "Delete", "", Icon::COUNT, col::bad);
        break;
      default: break;
    }
  }
  void open(int i) {
    cur = i;
    mode = BUTTONS;
    focus = 0;
    part = 0;
    needle = NAN;
    acWaiting = false;
    btnSent = -1;
    if (remotes[i].kind == TV) { padButtons(); for (size_t k = 0; k < reach.size(); k++) if (reach[k] == POWER || (reach[k] == B_HOME && !FAMS[remotes[i].fam].code[POWER])) focus = k; }
    go(remotes[i].kind == TV ? PAD : remotes[i].kind == COOLER ? THERMO : CAPS);
  }

  void enter() override {
    load();
    page = BRANDS;  // so that go() does not take the list's row for the menu's
    mainSel = 0;
    cooling = false;
    if (fav >= 0) open(fav);
    else go(MAIN);
  }
  void exit() override {
    if (demo) endDemo(false);
    if (page == THERMO) leaveThermo();
    aimStop();
    entry = ui::TextEntry();  // or a text from the PC would still finish it
    page = MAIN;
    flush();  // the T-Kit may go to sleep right after this
    if (!rxUntil) listen(false);
    list.clear();
    forget();
  }

  // the TV pad: what the knob can reach
  std::vector<int8_t> reach;
  enum { ARROWS = 50, VOL = 51, CHAN = 52, AIMING = 53 };
  void padButtons() {
    const uint64_t* c = FAMS[remotes[cur].fam].code;
    reach.clear();
    if (canAim(remotes[cur])) reach.push_back(AIMING);
    reach.push_back(ARROWS);
    if (c[VOL_UP]) reach.push_back(VOL);
    if (c[CH_UP]) reach.push_back(CHAN);
    for (int b : {POWER, SOURCE, MUTE, BACK, B_HOME, B_MENU, PLAY, B_ON, B_OFF}) if (c[b]) reach.push_back(b);
  }
  void grab(Mode m) { mode = m; sfx::tone(1200, 20, 0.4f); }

  void startTry(bool ac, int b) {
    cooling = ac;
    brand = b;
    tries.clear();
    if (ac) { for (int t : AC_BRANDS[b].tries) if (t) tries.push_back(t); }
    else {
      String s = TV_BRANDS[b].tries;
      for (int from = 0; from < (int)s.length();) { int to = s.indexOf(' ', from); if (to < 0) to = s.length(); tries.push_back(famOf(s.substring(from, to))); from = to + 1; }
    }
    attempt = chip = 0;
    tested = false;
    go(TRY);
  }
  int testBtn() const { return FAMS[tries[attempt]].code[VOL_UP] ? VOL_UP : B_HOME; }
  Ac testAc() const { Ac a; a.type = tries[attempt]; a.on = true; return a; }
  void test(bool power = false) {
    tested = true;
    chip = 1;
    if (cooling) { Ac a = testAc(); sendAc(a, false); }
    else sendBtn(tries[attempt], power && FAMS[tries[attempt]].code[POWER] ? POWER : testBtn());
    sfx::tick();
  }
  void keep() {
    Remote m;
    if (cooling) { m.kind = COOLER; m.ac = testAc(); m.name = String(AC_BRANDS[brand].name) + " AC"; }
    else {
      m.kind = TV;
      m.fam = tries[attempt];
      String n = TV_BRANDS[brand].name;
      int cut = n.indexOf(',');
      m.name = n == "Another brand" ? String(FAMS[m.fam].name) : cut > 0 ? n.substring(0, cut) : n;
      if (m.name.indexOf("TV") < 0 && m.name.indexOf("box") < 0) m.name += " TV";
    }
    int i = addRemote(std::move(m));
    if (i < 0) return;
    if (!cooling && fav < 0) { fav = i; ui::toast("Saved. This remote opens first now", col::good, 2600); }
    else ui::toast("Saved as " + remotes[i].name);
    sfx::ok();
    open(i);
  }
  void saveLearned(int into) {
    if (into < 0) return;
    Key k = got.key;
    k.name = pickButton;
    if (addKey(remotes[into], k) < 0) return;
    sfx::ok();
    ui::toast("Saved: " + pickButton);
    dest = into;
    cur = into;
    cooling = false;
    go(LEARN);
  }
  void named(const String& n) {  // the learned button has a name now
    pickButton = clean(n);
    if (!pickButton.length()) return;
    if (dest >= 0) { saveLearned(dest); return; }
    bool any = false;
    for (auto& m : remotes) any |= m.kind == LEARNED;
    go(any ? DEST : NEWNAME);
  }
  void newRemote(const String& n) {
    Remote m;
    m.name = clean(n);
    if (m.name.length()) saveLearned(addRemote(std::move(m)));
  }
  void keepGot() {  // a click on the picture of a received code
    if (!got.count) return;
    if (relearn >= 0) {
      Key k = got.key;
      k.name = remotes[cur].keys[relearn].name;
      remotes[cur].keys[relearn] = k;
      relearn = -1;
      save();
      sfx::ok();
      ui::toast("Learned again: " + k.name);
      go(CAPS);
    } else if (dest < 0 && (got.isAc || got.fam >= 0)) go(CHOICE);
    else go(NAMES);
  }
  void setTimer(const String& remote, const String& button, int mins) {
    timers.push_back({remote, button, millis() + mins * 60000UL, mins * 60000UL});
    std::sort(timers.begin(), timers.end(), [](const Timer& a, const Timer& b) { return (int32_t)(a.at - b.at) < 0; });
  }

  void back() {
    switch (page) {
      case MAIN: goHome(); break;
      case PAD: if (mode != BUTTONS) grab(BUTTONS); else go(MAIN); break;
      case TRY: go(BRANDS); list.sel = brand + (cooling ? 1 : 0); break;
      case LEARN: if (dest >= 0 || relearn >= 0) { relearn = -1; focus = 0; go(CAPS); } else go(cooling ? BRANDS : MAIN); break;
      case CHOICE: case NAMES: { page = LEARN; openedAt = millis(); listen(!demo); break; }  // keep what was received
      case DEST: go(NAMES); break;
      case NEWNAME: go(NAMES); break;
      case PICK: go(TIMERS); break;
      case DIAL: go(dialFrom); break;
      case AIM: go(aimFrom); if (aimFrom == REACH) for (size_t i = 0; i < act.size(); i++) if (act[i] == 100 + cur) list.sel = i; break;
      case SIDE: go(REACH); for (size_t i = 0; i < act.size(); i++) if (act[i] == 1) list.sel = i; break;
      case KEYOPTS: go(CAPS); break;
      case SURE: go(kcur < 0 ? OPTS : KEYOPTS); break;
      default: go(MAIN);
    }
  }

  void loop(const Input& in) override {
    lights();
    if (entry.handle(in)) return;
    if (in.back) { if (demo) endDemo(); else back(); return; }
    int c = -1;
    switch (page) {
      case MAIN:
        list.setValue(list.items.size() - 1, nextTimer());
        c = list.handle(in);
        if (c < 0) { if (in.hold && act[list.sel] >= 100) { cur = act[list.sel] - 100; sfx::tick(); go(OPTS); } break; }
        c = act[c];
        if (c >= 100) open(c - 100);
        else if (c <= 2) { cooling = c == 2; go(BRANDS); }
        else go(c == 3 ? LEARN : c == 4 ? WHAT : c == 6 ? REACH : TIMERS);
        break;
      case BRANDS:
        if ((c = list.handle(in)) >= 0) { if (act[c] < 0) go(LEARN); else startTry(cooling, act[c]); }
        break;
      case TRY:
        if (!tested) { if (in.click || in.hold) test(in.hold); break; }
        if (in.turn) { chip = constrain(chip + in.turn, 0, 2); sfx::tick(); }
        if (in.hold && !cooling) { test(true); break; }
        if (!in.click) break;
        if (chip == 0) test();
        else if (chip == 2) keep();
        else if (attempt + 1 < (int)tries.size()) { attempt++; test(); }
        else { attempt = 0; tested = false; ui::toast("That was the last one. Learn it instead?", col::warn, 2600); }
        break;
      case PAD: pad(in); break;
      case REACH:
        if ((c = list.handle(in)) < 0) break;
        c = act[c];
        if (c >= 100) openAim(c - 100, REACH);
        else if (c == 1) { tip = 0; go(SIDE); }
        else if (c == 2) openApp("smart");
        else { cooling = false; go(BRANDS); }
        break;
      case SIDE:
        if (in.turn) { tip = constrain(tip + in.turn, 0, 2); sfx::tick(); }
        if (!in.click) break;
        if (!setSide(!sideOn())) ui::toast("Could not save: storage full?", col::bad);
        sfx::tone(sideOn() ? 1600 : 900, 60, 0.5f);
        break;
      case AIM:
        if (aimAt) {
          if (in.click || in.hold) { aimStop(); sfx::tick(); }
          else if (millis() - aimAt >= 60000) { aimStop(); sfx::ok(); ui::toast("One minute is over"); }
          else if ((int32_t)(millis() - aimNext) >= 0 && ready()) aimSend(!aimUp);
          break;
        }
        if (in.turn) { tip = constrain(tip + in.turn, 0, aimRoku() ? 3 : 2); sfx::tick(); }
        if (in.click && ready()) { aimAt = millis(); aimSend(true); }
        if (in.hold && aimRoku()) openApp("smart");
        break;
      case CAPS: {
        auto& m = remotes[cur];
        int n = m.keys.size() + 1;
        if (in.turn) { int was = focus; focus = constrain(focus + in.turn, 0, n - 1); if (was != focus) sfx::tick(); }
        focus = min(focus, n - 1);
        if (in.click && focus < n - 1) { sfx::tick(); btnSent = focus; if (!send(m.keys[focus])) ui::toast("Cannot send this kind of code", col::bad); }
        else if (in.click) { dest = cur; go(LEARN); }
        if (in.hold && focus < n - 1) { kcur = focus; sfx::tick(); go(KEYOPTS); }
        break;
      }
      case LEARN:
        if (got.count) turnLook(in);
        if (in.click) keepGot();
        if (in.hold && got.count) { forget(); sfx::tick(); }
        break;
      case WHAT:
        if (got.count) turnLook(in);
        if (in.click && got.count) keepGot();
        else if (in.click && quiet()) openApp("smart");
        if (in.hold && got.count) { forget(); openedAt = millis(); sfx::tick(); }
        break;
      case CHOICE:
        if ((c = list.handle(in)) < 0) break;
        if (act[c] == 3) { go(NAMES); break; }
        {
          Remote m;
          m.kind = act[c] == 1 ? COOLER : TV;
          m.ac = got.ac;
          m.fam = max(0, got.fam);
          m.name = act[c] == 1 ? acMaker(got.key.type) + " AC" : String(FAMS[m.fam].name);
          if (m.kind == TV && m.name.indexOf("TV") < 0 && m.name.indexOf("box") < 0) m.name += " TV";
          int i = addRemote(std::move(m));
          if (i >= 0) { sfx::ok(); ui::toast("Saved as " + remotes[i].name); open(i); }
        }
        break;
      case NAMES:
        if ((c = list.handle(in)) < 0) break;
        if (act[c] < 0) entry.open("Name this button", "", 16, [this](const String& s) { named(s); });
        else named(list.items[c].label);
        break;
      case DEST:
        if ((c = list.handle(in)) < 0) break;
        if (act[c] < 0) go(NEWNAME); else saveLearned(act[c]);
        break;
      case NEWNAME:
        if ((c = list.handle(in)) < 0) break;
        if (act[c] < 0) entry.open("Name the remote", "", 20, [this](const String& s) { newRemote(s); });
        else newRemote(list.items[c].label);
        break;
      case THERMO: thermo(in); break;
      case TIMERS: {
        auto& t = shown();
        int n = t.size() + (t.size() < MAX_TIMERS);
        if (in.turn) { int was = focus; focus = constrain(focus + in.turn, 0, n - 1); if (was != focus) sfx::tick(); }
        focus = constrain(focus, 0, n - 1);
        bool fresh = focus >= (int)t.size();
        if (in.click && fresh) { if (remotes.empty()) ui::toast("Add a remote first", col::warn); else { go(PICK); if (list.items.empty()) { ui::toast("Learn a button first", col::warn); go(TIMERS); } } }
        else if (in.click) {
          const uint32_t more = 15 * 60000UL;
          if ((int32_t)(t[focus].at - millis()) > (int32_t)(DAY - more)) { ui::toast("One day is the most", col::warn); break; }
          t[focus].at += more;
          t[focus].total += more;
          for (; focus + 1 < (int)t.size() && (int32_t)(t[focus].at - t[focus + 1].at) > 0; focus++) std::swap(t[focus], t[focus + 1]);  // the next one stays first
          sfx::tick();
        }
        else if (in.hold && !fresh) { t.erase(t.begin() + focus); sfx::tick(); ui::toast("Timer canceled", col::warn); }
        break;
      }
      case PICK:
        if ((c = list.handle(in)) < 0) break;
        pickRemote = list.items[c].label;
        pickButton = list.items[c].value;
        dialFrom = TIMERS;
        go(DIAL);
        break;
      case DIAL:
        if (in.turn) { minutes = constrain(minutes + in.turn * (minutes + (in.turn < 0 ? -1 : 0) < 10 ? 1 : 5), 1, 240); if (minutes > 10) minutes = minutes / 5 * 5; sfx::tick(); }
        if (in.click) {
          if (timers.size() >= MAX_TIMERS) { ui::toast("Six timers is the most", col::warn); break; }
          if (!demo) setTimer(pickRemote, pickButton, minutes);
          sfx::ok();
          focus = 0;
          go(TIMERS);
        }
        break;
      case OPTS:
        if ((c = list.handle(in)) < 0) break;
        switch (act[c]) {
          case 1: open(cur); break;
          case 2: pickRemote = remotes[cur].name; pickButton = "Off"; dialFrom = OPTS; go(DIAL); break;
          case 3: fav = fav == cur ? -1 : cur; save(); list.setValue(c, fav == cur ? "yes" : "no"); sfx::tick(); break;
          case 4: {
            Ac& a = remotes[cur].ac;
            a.localF = !a.localF;
            save();
            list.setValue(c, a.localF ? "Fahrenheit" : "Celsius");
            if (settings.units.choice[Units::Temperature] != Units::App) ui::toast("Settings > Units takes priority", color);
            break;
          }
          case 7: remotes[cur].ac.on = !remotes[cur].ac.on; save(); list.setValue(c, remotes[cur].ac.on ? "on" : "off"); sfx::tick(); break;  // only corrects the picture
          case 5: entry.open("Rename", remotes[cur].name, 20, [this](const String& s) { rename(cur, s); go(OPTS); }); break;
          case 6: kcur = -1; go(SURE); break;
          case 8: openAim(cur, OPTS); break;
        }
        break;
      case KEYOPTS:
        if ((c = list.handle(in)) < 0) break;
        switch (act[c]) {
          case 1: sfx::tick(); if (!send(remotes[cur].keys[kcur])) ui::toast("Cannot send this kind of code", col::bad); break;
          case 2: pickRemote = remotes[cur].name; pickButton = remotes[cur].keys[kcur].name; dialFrom = KEYOPTS; go(DIAL); break;
          case 3: entry.open("Rename", remotes[cur].keys[kcur].name, 16, [this](const String& s) {
              String n = clean(s);
              if (n.length() && findKey(remotes[cur], n) < 0) {
                for (auto& t : shown()) if (t.remote == remotes[cur].name && t.button == remotes[cur].keys[kcur].name) t.button = n;
                remotes[cur].keys[kcur].name = n;
                save();
              }
              go(CAPS);
            });
            break;
          case 4: relearn = kcur; go(LEARN); break;
          case 5: go(SURE); break;
        }
        break;
      case SURE:
        if (!in.click) break;
        ui::toast("Deleted", col::warn);
        if (kcur < 0) { removeRemote(cur); go(MAIN); }
        else { removeKey(cur, kcur); focus = 0; go(CAPS); }
        break;
    }
  }
  void turnLook(const Input& in) { if (in.turn) look = constrain(look + in.turn, 0, 12); }
  bool heldNow() const { return got.held > 4 && millis() - got.at < 600; }  // a short press is often sent three times
  bool quiet() const { return !got.count && millis() - openedAt > 10000; }
  std::vector<Timer>& shown() { return demo ? shownTimers : timers; }
  String nextTimer(const String& remote = "") {  // they are sorted: the first one is the next
    for (auto& t : shown()) if (!remote.length() || t.remote == remote) return (remote.length() ? t.button + " in " : String()) + clockLeft(max<int32_t>(0, t.at - millis()));
    return "";
  }

  void pad(const Input& in) {
    int fam = remotes[cur].fam, n = reach.size();
    int turns = constrain(in.turn, -3, 3);
    auto go2 = [&](int plus, int minus) { for (int i = 0; i < abs(turns); i++) sendBtn(fam, turns > 0 ? plus : minus); if (turns) sfx::tick(); };
    bool vol = FAMS[fam].code[VOL_UP], ch = FAMS[fam].code[CH_UP];
    switch (mode) {
      case BUTTONS:
        if (in.turn) { int was = focus; focus = constrain(focus + in.turn, 0, n - 1); if (was != focus) sfx::tick(); }
        if (in.click) {
          int b = reach[focus];
          if (b == ARROWS) grab(UPDOWN);
          else if (b == VOL) grab(VOLUME);
          else if (b == CHAN) grab(CHANNEL);
          else if (b == AIMING) { sfx::tick(); openAim(cur, PAD); break; }
          else { sendBtn(fam, b); sfx::tick(); }
        }
        if (in.hold) grab(vol ? VOLUME : UPDOWN);
        break;
      case VOLUME:
        go2(VOL_UP, VOL_DN);
        if (in.click) { sendBtn(fam, MUTE); sfx::tick(); }
        if (in.hold) grab(UPDOWN);
        break;
      case UPDOWN:
        go2(DN, UP);
        if (in.click) { sendBtn(fam, B_OK); sfx::tick(); }
        if (in.hold) grab(SIDEWAYS);
        break;
      case SIDEWAYS:
        go2(RIGHT, LEFT);
        if (in.click) { sendBtn(fam, B_OK); sfx::tick(); }
        if (in.hold) grab(UPDOWN);
        break;
      case CHANNEL:
        go2(CH_UP, CH_DN);
        if (in.click) { sendBtn(fam, B_OK); sfx::tick(); }
        if (in.hold && ch) grab(vol ? VOLUME : UPDOWN);
        break;
    }
  }

  void thermo(const Input& in) {
    Ac& a = remotes[cur].ac;
    if (in.turn) {
      if (!acWaiting) acWas = a.on;
      if (part == 0) a.set(a.shown(settings.units) + in.turn, settings.units);
      else if (part == 1) a.mode = (stdAc::opmode_t)constrain((int)a.mode + in.turn, 0, 4);
      else a.fan = FAN_OF[constrain(fanIndex(a.fan) + in.turn, 0, 3)];
      sfx::tick();
      acWaiting = a.on;  // a change goes out once the knob rests. While off, nothing is sent
      acAt = millis();
    }
    if (in.hold) { part = (part + 1) % 3; sfx::tone(1200, 20, 0.4f); }
    if (in.click && ready()) {
      bool was = a.on;
      a.on = !a.on;
      acWaiting = false;
      if (!sendAc(a, was)) ui::toast("Could not send", col::bad);
      save();
      sfx::tone(a.on ? 1600 : 900, 60, 0.5f);
    }
    if (acWaiting && millis() - acAt > 700 && ready()) { acWaiting = false; if (!sendAc(a, a.on)) ui::toast("Could not send", col::bad); save(); }
  }

  void leaveThermo() {
    if (acWaiting) sendAc(remotes[cur].ac, true);  // the last turn of the knob still counts
    acWaiting = false;
    save();
  }

  void lights() {
    static uint8_t was = 1;
    uint32_t age = millis() - max(sentAt, got.at);
    bool any = sentAt || got.at;
    uint8_t v = any && age < 180 ? 255 : (page == LEARN || page == WHAT) && rx ? 20 + 16 * sinf(millis() / 500.0f) : 0;
    if (!v && !was) return;
    was = v;
    leds::fill565(page == THERMO && any && age < 180 ? modeColor(remotes[cur].ac.mode) : color, v);
    leds::show();
  }

  // ------------------------------------------------------------ drawing
  static uint16_t modeColor(stdAc::opmode_t m) {
    static const uint16_t c[] = {col::good, ICE, WARM, rgb(120, 220, 200), rgb(190, 200, 220)};
    return c[constrain((int)m, 0, 4)];
  }
  static void ring(TFT_eSprite& g, int x, int y, int r, int th, int from, int to, uint16_t c, uint16_t bg) {  // may pass the bottom
    if (from < to) g.drawArc(x, y, r, r - th, from, to, c, bg);
    else { g.drawArc(x, y, r, r - th, from, 360, c, bg); g.drawArc(x, y, r, r - th, 0, to, c, bg); }
  }
  static void glyph(TFT_eSprite& g, int b, int x, int y, uint16_t c, uint16_t bg, bool star = false) {
    switch (b) {
      case POWER:
        ring(g, x, y + 1, 7, 2, 215, 145, c, bg);
        g.fillRect(x - 1, y - 7, 2, 7, c);
        break;
      case B_ON: ui::text(g, "ON", x + 1, y - 3, c, 0, ui::C); break;
      case B_OFF: ui::text(g, "OFF", x + 1, y - 3, c, 0, ui::C); break;
      case SOURCE:
        g.drawRoundRect(x - 2, y - 6, 10, 12, 2, c);
        g.fillRect(x - 8, y - 1, 7, 2, c);
        g.fillTriangle(x - 3, y - 4, x - 3, y + 4, x + 3, y, c);
        break;
      case MUTE:
        g.fillRect(x - 8, y - 2, 4, 5, c);
        g.fillTriangle(x - 7, y, x - 1, y - 6, x - 1, y + 6, c);
        g.drawLine(x + 2, y - 3, x + 7, y + 3, c); g.drawLine(x + 3, y - 3, x + 8, y + 3, c);
        g.drawLine(x + 7, y - 3, x + 2, y + 3, c); g.drawLine(x + 8, y - 3, x + 3, y + 3, c);
        break;
      case BACK:
        g.fillTriangle(x - 8, y, x - 1, y - 6, x - 1, y + 6, c);
        g.fillRect(x - 1, y - 1, 8, 3, c);
        break;
      case B_HOME: ui::icon(g, Icon::Home, x, y, 15, c, bg); break;
      case B_MENU:
        if (star) ui::icon(g, Icon::Star, x, y, 15, c, bg);
        else for (int k = -1; k <= 1; k++) g.fillRoundRect(x - 6, y - 1 + k * 5, 13, 2, 1, c);
        break;
      case PLAY:
        g.fillTriangle(x - 7, y - 6, x - 7, y + 6, x + 1, y, c);
        g.fillRect(x + 3, y - 5, 2, 11, c); g.fillRect(x + 6, y - 5, 2, 11, c);
        break;
      case UP: g.fillTriangle(x - 7, y + 4, x + 7, y + 4, x, y - 5, c); break;
      case DN: g.fillTriangle(x - 7, y - 4, x + 7, y - 4, x, y + 5, c); break;
      case LEFT: g.fillTriangle(x + 4, y - 7, x + 4, y + 7, x - 5, y, c); break;
      case RIGHT: g.fillTriangle(x - 4, y - 7, x - 4, y + 7, x + 5, y, c); break;
    }
  }
  bool lit(int b) const { return btnSent == b && millis() - sentAt < 220; }
  // The top edge of the remote glows while a code goes out.
  void window(TFT_eSprite& g, int x, uint16_t body) {
    uint32_t age = millis() - sentAt;
    if (!sentAt || age > 350) return;
    int w = 24 + age / 6;
    uint8_t fade = min<uint32_t>(255, age * 2 / 3);
    g.fillRoundRect(x - w - 8, 26, 2 * w + 16, 4, 2, ui::blend(ui::blend(body, color, 150), body, fade));
    g.fillRoundRect(x - w, 26, 2 * w, 3, 1, ui::blend(ui::blend(color, col::text, 90), body, fade));
  }

  void drawPad(TFT_eSprite& g) {
    const Fam& f = FAMS[remotes[cur].fam];
    const uint64_t* c = f.code;
    int on = mode == BUTTONS ? reach[min(focus, (int)reach.size() - 1)] : -1;
    uint16_t body = col::panel, soft = ui::blend(col::panel2, color, 110);
    ui::header(g, remotes[cur].name, color);
    g.fillRoundRect(4, 26, 312, 124, 14, body);
    // arrows
    const int cx = 62, cy = 88, R = 48;
    g.fillSmoothCircle(cx, cy, R, col::panel2, body);
    bool ud = mode == UPDOWN, lr = mode == SIDEWAYS;
    if (ud) { ring(g, cx, cy, R, 5, 150, 210, color, col::panel2); ring(g, cx, cy, R, 5, 330, 30, color, col::panel2); }
    if (lr) { ring(g, cx, cy, R, 5, 60, 120, color, col::panel2); ring(g, cx, cy, R, 5, 240, 300, color, col::panel2); }
    auto arrow = [&](int b, int x, int y, bool live) {
      if (lit(b)) g.fillSmoothCircle(x, y, 13, color, col::panel2);
      glyph(g, b, x, y, lit(b) || live ? col::text : on == ARROWS ? col::text : col::dim, col::panel2);
    };
    arrow(UP, cx, cy - 32, ud); arrow(DN, cx, cy + 32, ud); arrow(LEFT, cx - 32, cy, lr); arrow(RIGHT, cx + 32, cy, lr);
    g.fillSmoothCircle(cx, cy, 17, lit(B_OK) ? color : ud || lr ? soft : body, col::panel2);
    ui::text(g, "OK", cx + 1, cy - 8, col::text, 1, ui::C);
    if (on == ARROWS) for (int k = 0; k < 2; k++) g.drawCircle(cx, cy, R + 1 + k, col::text);
    ui::text(g, nextTimer(remotes[cur].name), cx, 140, col::warn, 0, ui::C);
    if (reach[0] == AIMING) {  // a small target in the corner
      bool here = on == AIMING;
      uint16_t t = here ? col::text : col::dim;
      g.fillSmoothCircle(20, 42, 12, here ? col::text : col::panel2, body);
      if (here) g.fillSmoothCircle(20, 42, 10, soft, col::text);
      g.drawCircle(20, 42, 5, t);
      g.fillCircle(20, 42, 1, t);
      for (int k : {-8, 6}) { g.drawFastHLine(20 + k, 42, 3, t); g.drawFastVLine(20, 42 + k, 3, t); }
    }
    // rockers
    int x = 122;
    auto rocker = [&](const char* name, int a, int up, int dn, bool live) {
      uint16_t fill = live ? soft : col::panel2;
      g.fillRoundRect(x, 38, 34, 100, 17, fill);
      if (lit(up)) g.fillRoundRect(x, 38, 34, 38, 17, color);
      if (lit(dn)) g.fillRoundRect(x, 100, 34, 38, 17, color);
      uint16_t t = live || on == a ? col::text : col::dim;
      g.fillRect(x + 11, 55, 12, 2, t); g.fillRect(x + 16, 50, 2, 12, t);
      g.fillRect(x + 11, 120, 12, 2, t);
      ui::text(g, name, x + 18, 84, t, 0, ui::C);
      if (on == a) for (int k = 0; k < 2; k++) g.drawRoundRect(x - 1 - k, 37 - k, 36 + 2 * k, 102 + 2 * k, 18 + k, col::text);
      x += 44;
    };
    if (c[VOL_UP]) rocker("VOL", VOL, VOL_UP, VOL_DN, mode == VOLUME);
    if (c[CH_UP]) rocker("CH", CHAN, CH_UP, CH_DN, mode == CHANNEL);
    // round buttons
    std::vector<int> keys;
    for (int b : reach) if (b < BTNS) keys.push_back(b);
    int rows = (keys.size() + 2) / 3, w = (312 - x) / 3, h = min(40, 116 / max(1, rows)), top = 90 - rows * h / 2;
    for (size_t i = 0; i < keys.size(); i++) {
      int b = keys[i], bx = x + w / 2 + (int)i % 3 * w, by = top + (int)i / 3 * h + 15;
      bool here = on == b, star = b == B_MENU && isRoku(remotes[cur].fam);
      uint16_t fill = lit(b) ? color : here ? soft : col::panel2;
      g.fillSmoothCircle(bx, by, 12, here ? col::text : fill, body);
      if (here) g.fillSmoothCircle(bx, by, 10, fill, col::text);
      glyph(g, b, bx, by, b == POWER && !lit(b) ? col::bad : here || lit(b) ? col::text : ui::blend(col::dim, col::text, 120), fill, star);
      if (b != B_ON && b != B_OFF) ui::text(g, star ? "Star" : BTN[b], bx + 1, by + 15, here ? col::text : col::dim, 0, ui::C);
    }
    window(g, 160, body);
    static const char* const turn[] = {"Choose", "Volume", "Up, down", "Left, right", "Channel"};
    bool wheel = mode == BUTTONS && on >= ARROWS, aim = on == AIMING;
    ui::footer(g, turn[mode], mode == BUTTONS ? (aim ? "Aim helper" : wheel ? "Use it" : "Press") : mode == VOLUME ? "Mute" : "OK", mode == BUTTONS ? "Menu" : "Buttons",
               mode == BUTTONS ? (c[VOL_UP] ? "Volume" : "Arrows") : mode == VOLUME ? "Arrows" : mode == UPDOWN ? "Left, right" : mode == SIDEWAYS ? "Up, down" : "Volume");
  }

  void drawCaps(TFT_eSprite& g) {
    auto& m = remotes[cur];
    int n = m.keys.size() + 1, rows = (n + 2) / 3, sel = min(focus, n - 1);
    int top = constrain(sel / 3 - 1, 0, max(0, rows - 3));
    ui::header(g, m.name, color);
    g.fillRoundRect(4, 26, 312, 124, 14, col::panel);
    window(g, 160, col::panel);
    for (int i = top * 3; i < min(n, top * 3 + 9); i++) {
      bool here = i == sel, sent = btnSent == i && millis() - sentAt < 220, add = i == n - 1;
      int x = 11 + i % 3 * 100, y = 38 + (i / 3 - top) * 37;
      uint16_t fill = sent ? color : here ? ui::blend(col::panel2, color, 110) : col::panel2;
      if (add && !here) g.drawRoundRect(x, y, 97, 33, 8, col::line);
      else g.fillRoundRect(x, y, 97, 33, 8, fill);
      if (here) { g.drawRoundRect(x, y, 97, 33, 8, col::text); g.drawRoundRect(x + 1, y + 1, 95, 31, 7, col::text); }
      String s = add ? String("+ Add") : m.keys[i].name;
      ui::text(g, ui::fit(g, s, 86), x + 49, y + 8, add && !here ? col::dim : s == "Power" && !sent ? ui::blend(col::bad, col::text, 90) : col::text, 1, ui::C);
    }
    if (rows > 3) for (int i = 0; i < rows - 2; i++) g.fillCircle(312, 88 + (2 * i - (rows - 3)) * 5, i == top ? 2 : 1, i == top ? col::text : col::line);
    ui::footer(g, "Choose", sel == n - 1 ? "Learn one" : "Send", "Menu", sel == n - 1 ? "" : "Options");
  }

  // A TV set or an air conditioner that shows waves while it is being tested.
  void drawTarget(TFT_eSprite& g, int cx, int cy) {
    uint32_t age = millis() - sentAt;
    bool on = sentAt && age < 900;
    if (cooling) {
      g.fillRoundRect(cx - 54, cy - 26, 108, 36, 7, col::panel2);
      g.fillRoundRect(cx - 46, cy + 1, 92, 5, 2, ui::blend(col::panel2, TFT_BLACK, 120));
      g.fillCircle(cx + 44, cy - 17, 2, on ? col::good : col::line);
      for (int k = 0; k < 4; k++)
        for (int y = 0; y < 22; y++) g.fillRect(cx - 34 + k * 22 + lroundf(sinf(y / 4.0f + millis() / 160.0f) * 3), cy + 15 + y, 2, 1, ui::blend(ICE, col::bg, min(255, 60 + y * 9)));
    } else {
      g.fillRoundRect(cx - 52, cy - 34, 104, 62, 5, col::panel2);
      g.fillRect(cx - 47, cy - 29, 94, 52, ui::blend(TFT_BLACK, color, 25));
      g.fillRect(cx - 6, cy + 28, 12, 6, col::panel2);
      g.fillRoundRect(cx - 24, cy + 33, 48, 4, 2, col::panel2);
      float v = on ? min(1.0f, 0.35f + age / 1500.0f) : 0.35f;
      if (testBtn() == VOL_UP) {
        ui::text(g, "volume", cx, cy - 14, col::dim, 0, ui::C);
        ui::bar(g, cx - 34, cy + 1, 68, 7, v, on ? color : col::line);
      } else ui::icon(g, Icon::Home, cx, cy - 3, 26, on ? color : col::line, TFT_BLACK);
    }
  }
  void chips(TFT_eSprite& g, int y, std::initializer_list<const char*> names, int sel) {
    int total = -8, i = 0;
    for (auto n : names) total += ui::textW(g, n) + 32;
    int x = (SCREEN_W - total) / 2;
    for (auto n : names) {
      int w = ui::textW(g, n) + 24;
      bool on = i++ == sel;
      g.fillRoundRect(x, y, w, 24, 12, on ? ui::blend(col::panel2, color, 130) : col::panel2);
      if (on) g.drawRoundRect(x, y, w, 24, 12, col::text);
      ui::text(g, n, x + w / 2, y + 4, on ? col::text : col::dim, 1, ui::C);
      x += w + 8;
    }
  }
  void drawTry(TFT_eSprite& g) {
    ui::header(g, cooling ? AC_BRANDS[brand].name : TV_BRANDS[brand].name, color);
    drawTarget(g, 68, 70);
    int n = tries.size();
    ui::text(g, n > 1 ? "Code " + String(attempt + 1) + " of " + n : String("One code"), 138, 27, col::text, 3);
    String send = cooling ? "Send on, cool, " + testAc().temperature() : String("Send ") + BTN[testBtn()];
    if (!tested) ui::paragraph(g, "Point the top edge right at the " + String(cooling ? "air conditioner" : testBtn() == B_HOME ? "box" : "TV, switched on") + ". The light is narrow.", 138, 58, 174, 3, col::dim);
    else {
      int l = ui::paragraph(g, cooling ? "Did it beep or start to run?" : testBtn() == B_HOME ? "Did the home screen open?" : "Did the volume change?", 138, 58, 174, 2, col::text);
      ui::text(g, "If not, go closer first.", 138, 58 + 17 * l, col::dim, 1);
    }
    for (int i = 0; i < n && n > 1; i++) g.fillRoundRect(138 + i * min(20, 170 / n), 112, max(4, min(20, 170 / n) - 4), 4, 2, i == attempt ? color : i < attempt ? col::line : col::panel2);
    if (!tested) chips(g, 123, {send.c_str()}, 0);
    else chips(g, 123, {"Again", attempt + 1 < n ? "No, try the next" : "No", "Yes, save it"}, chip);
    ui::footer(g, tested ? "Choose" : "", tested ? "OK" : "Send", "Back", cooling ? "" : FAMS[tries[attempt]].code[POWER] ? "Send Power" : "");
  }

  // The last code as a picture, and in words under it.
  void drawPicture(TFT_eSprite& g, int y, int h) {
    int n = got.pic.size();
    float whole = max<uint32_t>(got.total, 2000) / 300.0f;
    ui::ease(lookAt, look, 60);
    float zoom = min(1.0f, lookAt) * 3 + 1;  // the first step looks closer, the others move along
    float us = whole / zoom, from = max(0.0f, lookAt - 1) / 11.0f * (got.total - us * 300);
    uint32_t age = millis() - got.at;
    ui::pulses(g, 6, y, 308, h, got.pic.data(), n, max(0.0f, from), us, age < 200 ? col::text : color);
    if (zoom > 1.5f) {
      int w = 300 / zoom;
      g.fillRoundRect(10 + (300 - w) * constrain(from / max(1.0f, got.total - us * 300), 0.0f, 1.0f), y + h - 4, w, 2, 1, col::text);
    }
    char b[24];
    snprintf(b, sizeof b, "%.0f ms", us * 304 / 1000);
    ui::text(g, b, 309, y + 1, col::dim, 0, ui::R);
  }
  void drawWaiting(TFT_eSprite& g, int y, int h) {
    g.fillRoundRect(6, y, 308, h, 4, col::panel);
    int base = y + h - 6, at = millis() / 6 % 360;  // a scanning line: it is listening
    g.drawFastHLine(12, base, 296, ui::blend(col::panel, color, 60));
    for (int k = 0; k < 40; k++) { int x = 12 + at - k; if (x >= 12 && x < 308) g.drawFastHLine(x, base, 1, ui::blend(color, col::panel, k * 6)); }
    // a remote pointing at the top edge of the T-Kit
    float p = millis() % 1200 / 1200.0f;
    int cx = 160, cy = y + h / 2 - 3;
    g.fillRoundRect(cx - 98, cy - 10, 70, 20, 7, col::panel2);
    g.fillCircle(cx - 40, cy, 3, color);
    for (int k = 0; k < 6; k++) g.fillRoundRect(cx - 90 + k / 2 * 13, cy - 6 + k % 2 * 8, 8, 4, 1, col::line);
    for (int k = 0; k < 5; k++) {
      float f = (k + p) / 5;
      g.drawArc(cx - 42 + f * 80, cy, 18, 16, 235, 305, ui::blend(col::panel, color, 255 * min(1.0f, 4 * f * (1 - f))), col::panel);
    }
    g.fillRoundRect(cx + 62, cy - 24, 28, 48, 6, col::panel2);
    g.fillRect(cx + 62, cy - 7, 2, 14, ui::blend(col::panel2, color, 90 + 165 * p));
    g.fillCircle(cx + 76, cy - 13, 7, col::line);
    g.fillRect(cx + 69, cy - 3, 14, 22, col::bg);
  }
  void drawLearn(TFT_eSprite& g) {
    String t = relearn >= 0 ? remotes[cur].keys[relearn].name : dest >= 0 ? remotes[dest].name : String(cooling ? "Learn the remote" : "Learn a button");
    ui::header(g, t, color);
    if (!got.count) {
      drawWaiting(g, 28, 60);
      ui::text(g, cooling ? "Press a button on its remote" : dest >= 0 && remotes[dest].keys.size() ? "Next button, please" : "Press a button on the old remote", 160, 94, col::text, 2, ui::C);
      ui::text(g, "Hold it a hand away from the top edge", 160, 117, col::dim, 1, ui::C);
      ui::text(g, cooling ? "and press once. Any button will do." : "and press once.", 160, 133, col::dim, 1, ui::C);
      ui::footer(g, "", "", dest >= 0 ? "Done" : "Back");
      return;
    }
    drawPicture(g, 28, 56);
    ui::text(g, ui::fit(g, got.what, 304, 2), 8, 90, col::text, 2);
    ui::text(g, ui::fit(g, got.detail, 304), 8, 111, col::dim, 1);
    String s = "Press it again to check the code";
    uint16_t c = col::warn;
    if (got.isAc) { s = "It sends all settings with every press"; c = col::good; }
    else if (got.checks && got.same) { s = "Checked: " + String(got.checks + 1) + " presses, all the same"; c = col::good; }
    else if (got.checks) s = "Different from before. This is the newest";
    if (heldNow()) { s = "Held down: it repeats by itself"; c = col::good; }
    if (cooling && !got.isAc) { s = "Unknown kind. You can still save its buttons"; c = col::warn; }
    g.fillCircle(13, 136, 4, c);
    ui::text(g, s, 23, 128, c, 1);
    ui::footer(g, "Look closer", "Save", dest >= 0 ? "Done" : "Back", "Again");
  }
  void drawWhat(TFT_eSprite& g) {
    ui::header(g, "What is this remote?", color);
    if (got.count) {
      drawPicture(g, 28, 60);
      ui::text(g, ui::fit(g, got.what, 304, 2), 8, 94, col::text, 2);
      ui::text(g, ui::fit(g, got.detail, 304), 8, 115, col::dim, 1);
      uint32_t s = (millis() - got.at) / 1000;
      String when = heldNow() ? String("held down") : s < 2 ? String("just now") : s < 90 ? String(s) + " s ago" : String(s / 60) + " min ago";
      ui::text(g, String(got.count) + (got.count == 1 ? " press seen, " : " presses seen, ") + when, 8, 132, color, 1);
      ui::footer(g, "Look closer", "Keep it", "Back", "Clear");
    } else if (quiet()) {
      ui::text(g, "No infrared from this one?", 8, 29, col::text, 2);
      ui::paragraph(g, "Voice remotes (Roku, Fire TV, Apple TV, Google TV) mostly talk over Wi-Fi or Bluetooth, not infrared. Their volume and power buttons may still use it: try those.", 8, 52, 304, 4, col::dim);
      g.fillRoundRect(8, 122, 304, 26, 8, ui::blend(col::panel, rgb(167, 139, 250), 70));
      ui::icon(g, Icon::Tv, 24, 135, 16, rgb(167, 139, 250), ui::blend(col::panel, rgb(167, 139, 250), 70));
      ui::text(g, "Smart home controls a Roku by Wi-Fi", 40, 127, col::text, 1);
      ui::footer(g, "", "Open Smart home", "Back");
    } else {
      drawWaiting(g, 28, 66);
      ui::text(g, "Press any button on a remote", 160, 100, col::text, 2, ui::C);
      ui::text(g, "Point it at the top edge from close by.", 160, 124, col::dim, 1, ui::C);
      ui::footer(g, "", "", "Back");
    }
  }

  static void modeGlyph(TFT_eSprite& g, int m, int x, int y, uint16_t c, uint16_t bg) {
    switch (m) {
      case 0: ui::text(g, "A", x + 1, y - 7, c, 2, ui::C); break;
      case 1:
        for (int k = 0; k < 3; k++) { float a = k * PI / 3; int dx = lroundf(sinf(a) * 8), dy = lroundf(cosf(a) * 8); g.drawWideLine(x - dx, y - dy, x + dx, y + dy, 2, c, bg); }
        g.fillCircle(x, y, 2, c);
        break;
      case 2:
        g.fillCircle(x, y, 4, c);
        for (int k = 0; k < 8; k++) { float a = k * PI / 4; g.drawLine(x + lroundf(sinf(a) * 6), y + lroundf(cosf(a) * 6), x + lroundf(sinf(a) * 9), y + lroundf(cosf(a) * 9), c); }
        break;
      case 3:
        g.fillCircle(x, y + 3, 5, c);
        g.fillTriangle(x - 5, y + 2, x + 5, y + 2, x, y - 8, c);
        break;
      case 4:
        for (int k = 0; k < 3; k++) { float a = k * TWO_PI / 3 + 0.4f; g.fillCircle(x + lroundf(sinf(a) * 5), y - lroundf(cosf(a) * 5), 3, c); }
        g.fillCircle(x, y, 2, c);
        break;
    }
  }
  void drawThermo(TFT_eSprite& g) {
    const Ac& a = remotes[cur].ac;
    uint16_t mc = modeColor(a.mode), tone = a.on ? mc : col::line;
    ui::header(g, remotes[cur].name, color);
    bool f = a.showF(settings.units);
    int temp = a.shown(settings.units);
    ui::ease(needle, (temp - Ac::low(f)) / (float)(Ac::high(f) - Ac::low(f)), 70);
    const int cx = 74, cy = 91;
    ui::gauge(g, cx, cy, 58, 10, needle, tone, String(temp), f ? "degrees F" : "degrees C");
    if (part == 0) {  // the knob moves the number
      glyph(g, LEFT, cx - 38, cy, col::text, col::bg);
      glyph(g, RIGHT, cx + 38, cy, col::text, col::bg);
    }
    // power
    uint32_t age = millis() - sentAt;
    uint16_t fill = a.on ? ui::blend(col::panel, mc, 90) : col::panel;
    g.fillRoundRect(148, 28, 166, 34, 8, fill);
    glyph(g, POWER, 167, 45, a.on ? mc : col::dim, fill);
    ui::text(g, a.on ? "On" : "Off", 184, 38, a.on ? col::text : col::dim, 2);
    String s = acWaiting ? "sending soon" : sentAt && age < 1500 ? "sent" : nextTimer(remotes[cur].name);
    if (!a.on && (!s.length() || s.startsWith("Off"))) s = "click to start";
    ui::text(g, s, 306, 37, acWaiting ? col::warn : s == "sent" ? col::good : a.on ? col::text : col::dim, 1, ui::R);
    auto box = [&](int y, int h, bool on) {
      g.fillRoundRect(148, y, 166, h, 8, col::panel);
      if (on) { g.drawRoundRect(148, y, 166, h, 8, col::text); g.drawRoundRect(149, y + 1, 164, h - 2, 7, col::text); }
    };
    box(66, 40, part == 1);
    for (int k = 0; k < 5; k++) {
      bool on = k == (int)a.mode;
      int x = 167 + k * 32;
      uint16_t c = modeColor((stdAc::opmode_t)k), bg = on ? ui::blend(col::panel, c, 90) : col::panel;
      if (on) g.fillRoundRect(x - 14, 70, 28, 21, 6, bg);
      modeGlyph(g, k, x, 80, on ? c : ui::blend(col::line, col::dim, 160), bg);
      ui::text(g, MODES[k], x + 1, 94, on ? col::text : ui::blend(col::line, col::dim, 130), 0, ui::C);
    }
    box(110, 38, part == 2);
    int fi = fanIndex(a.fan);
    ui::text(g, "Fan", 158, 121, col::dim, 1);
    for (int k = 0; k < 3; k++) g.fillRoundRect(188 + k * 13, 134 - k * 6, 9, 7 + k * 6, 2, fi > k ? tone == col::line ? col::dim : tone : fi ? col::panel2 : a.on ? ui::blend(col::panel2, tone, 90) : col::line);
    ui::text(g, FANS[fi], 306, 121, col::text, 1, ui::R);
    static const char* const parts[] = {"Temperature", "Mode", "Fan"};
    ui::footer(g, parts[part], a.on ? "Turn off" : "Turn on", "Menu", parts[(part + 1) % 3]);
  }

  static String clockAt(uint32_t ms) {  // the time of day that far from now
    if (!net::timeValid()) return "";
    time_t t = time(nullptr) + ms / 1000;
    struct tm m;
    localtime_r(&t, &m);
    char b[12];
    snprintf(b, sizeof b, "%d:%02d %s", m.tm_hour % 12 ? m.tm_hour % 12 : 12, m.tm_min, m.tm_hour < 12 ? "AM" : "PM");
    return b;
  }
  static String clockLeft(uint32_t ms) {
    uint32_t s = (ms + 999) / 1000;
    char b[16];
    if (s >= 3600) snprintf(b, sizeof b, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    else snprintf(b, sizeof b, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
    return b;
  }
  bool toggles(const String& remote, const String& button) {  // on and off are the same button there
    int i = findRemote(remote);
    if (i < 0 || remotes[i].kind == COOLER) return false;
    if (remotes[i].kind == LEARNED) return button == "Power";
    int b = findBtn(button);
    return b == POWER || ((b == B_ON || b == B_OFF) && !FAMS[remotes[i].fam].code[b]);
  }
  void drawTimers(TFT_eSprite& g) {
    auto& t = shown();
    ui::header(g, "Timers", color);
    int n = t.size(), all = n + (n < (int)MAX_TIMERS), sel = constrain(focus, 0, all - 1);
    if (!n) {
      ui::icon(g, Icon::Clock, 160, 58, 44, color, col::bg);
      ui::text(g, "No timer is running", 160, 88, col::text, 2, ui::C);
      ui::text(g, "For example: the TV goes off in 30 minutes.", 160, 112, col::dim, 1, ui::C);
      ui::text(g, "Leave its top edge pointed right at the TV.", 160, 129, col::dim, 1, ui::C);
      ui::footer(g, "", "New timer");
      return;
    }
    if (sel < n) {
      int32_t left = max<int32_t>(0, t[sel].at - millis());
      float v = constrain(left / (float)max<uint32_t>(1, t[sel].total), 0.0f, 1.0f);
      const int cx = 72, cy = 88, r = 56;
      g.drawArc(cx, cy, r, r - 9, 0, 360, col::panel2, col::bg);
      int a = 360 * v;
      if (a > 1) ring(g, cx, cy, r, 9, 180, (180 + a) % 360 ? (180 + a) % 360 : 360, left < 60000 && millis() / 400 % 2 ? col::warn : color, col::bg);
      ui::text(g, clockLeft(left), cx, cy - 12, col::text, left >= 3600000 ? 2 : 3, ui::C);
      ui::text(g, "left", cx, cy + 14, col::dim, 1, ui::C);
      ui::text(g, ui::fit(g, t[sel].remote, 170, 2), 142, 34, col::text, 2);
      ui::text(g, ui::fit(g, t[sel].button, 172, 3), 142, 54, color, 3);
      String at = clockAt(left);
      ui::text(g, at.length() ? "at " + at : String("Counts without a clock"), 142, 84, col::dim, 1);
      ui::text(g, "A restart clears it", 142, 101, col::dim, 1);
      ui::footer(g, all > 1 ? "Choose" : "", "+15 min", "Back", "Cancel it");
    } else {
      ui::icon(g, Icon::Plus, 160, 68, 40, color, col::bg);
      ui::text(g, "New timer", 160, 100, col::text, 2, ui::C);
      ui::footer(g, "Choose", "New timer");
    }
    for (int i = 0; i < all && all > 1; i++) {
      int x = sel < n ? 146 + i * 14 : 160 - (all - 1) * 7 + i * 14;
      if (i < n) g.fillCircle(x, 135, i == sel ? 5 : 3, i == sel ? color : col::line);
      else { g.fillRect(x - 4, 134, 9, 2, i == sel ? color : col::line); g.fillRect(x - 1, 131, 2, 9, i == sel ? color : col::line); }
    }
  }
  void tipDots(TFT_eSprite& g, int y, int n) { for (int i = 0; i < n; i++) g.fillCircle(313, y + i * 9, i == tip ? 3 : 2, i == tip ? color : col::line); }
  bool aimRoku() const { return aimFam >= 0 && isRoku(aimFam); }
  // The T-Kit from above, its narrow light, and the eye of the TV.
  void drawAim(TFT_eSprite& g) {
    const int cy = 71, from = 48, eye = 264;
    uint32_t age = millis() - sentAt;
    bool on = aimAt, flash = on && sentAt && age < 700, hit = flash && age > 230;
    ui::header(g, on ? remotes[cur].name : String("Aim helper"), color);
    for (int x = from; x < eye - 12; x++) {
      int d = x - from, h = 2 + d / 12, v = 70 - d / 5;
      if (flash) v += max(0, 190 - abs(d - (int)age) * 3);
      g.drawFastVLine(x, cy - h, 2 * h + 1, ui::blend(col::bg, color, v / 2));
      g.drawFastVLine(x, cy - h / 2, h | 1, ui::blend(col::bg, color, v));
    }
    g.fillRoundRect(12, 42, 34, 58, 7, col::panel2);
    g.fillRect(19, 49, 20, 27, TFT_BLACK);
    g.fillSmoothCircle(29, 87, 8, col::line, col::panel2);
    g.fillRoundRect(44, cy - 8, 4, 16, 1, flash && age < 200 ? col::text : color);
    ui::text(g, "top edge", 52, 91, col::dim, 0);
    // the TV
    g.fillRoundRect(eye - 46, 25, 92, 42, 4, col::panel2);
    g.fillRect(eye - 42, 29, 84, 34, ui::blend(TFT_BLACK, color, 25));
    ui::text(g, "volume", eye, 34, col::dim, 0, ui::C);
    ui::ease(aimBar, on && aimUp == (age > 230) ? 0.62f : 0.5f, 60);
    ui::bar(g, eye - 32, 48, 64, 7, aimBar, on ? color : col::line);
    g.fillRoundRect(eye - 12, 67, 24, 10, 3, col::panel2);
    if (hit) g.fillSmoothCircle(eye, cy, 9, ui::blend(col::bg, color, 150), col::bg);
    g.fillSmoothCircle(eye, cy, 3, hit ? col::text : col::bad, hit ? ui::blend(col::bg, color, 150) : col::panel2);
    ui::text(g, "sensor", eye, 82, col::dim, 0, ui::C);
    if (on) {
      ui::text(g, aimUp ? "Volume up" : "Volume down", 10, 103, color, 3);
      ui::text(g, String((60999 - min<uint32_t>(60000, millis() - aimAt)) / 1000) + " s left", 310, 109, col::dim, 1, ui::R);
      ui::text(g, "Step back until the TV stops reacting.", 10, 132, col::text, 1);
      ui::footer(g, "", "Stop");
      return;
    }
    static const char* const tips[] = {
      "Hold it level and point its top edge straight at the TV's sensor. Start, then step back until the TV stops reacting.",
      "The light is narrow, like a small flashlight. A little to the side, and the TV sees much less of it.",
      "You can see the light: look at the top edge through the front camera of a phone while it sends.",
      "Your Roku also listens over Wi-Fi. Smart home can control it from anywhere, with no aiming."};
    ui::paragraph(g, tips[tip], 10, 101, 292, 3, col::text);
    tipDots(g, 109, aimRoku() ? 4 : 3);
    ui::footer(g, "Tips", "Start", "Back", aimRoku() ? "Use Wi-Fi" : "");
  }
  void drawSide(TFT_eSprite& g) {
    static const char* const pins[] = {"44", "43", "3V3", "GND"};
    const uint16_t wire[] = {col::line, color, rgb(250, 190, 60), rgb(150, 160, 175)};
    bool on = sideOn();
    ui::header(g, "Extra light", color);
    // the plug, its four wires and the module
    g.fillRoundRect(10, 28, 104, 27, 3, rgb(222, 224, 226));
    for (int i = 0; i < 4; i++) {
      int x = 24 + i * 25;
      g.fillRect(x - 6, 34, 12, 14, rgb(70, 74, 82));
      g.fillRect(x - 1, 36, 3, 10, rgb(215, 180, 90));
      if (i) g.fillRect(x - 1, 55, 3, 41, wire[i]);
      g.fillRect(x - 11, 61, 23, 11, col::bg);
      ui::text(g, pins[i], x + 1, 63, i ? wire[i] : col::dim, 0, ui::C);
    }
    g.fillRoundRect(36, 92, 78, 22, 4, ui::blend(col::panel2, col::good, 60));
    g.fillRect(44, 99, 12, 9, TFT_BLACK);
    const int lx = 82, ly = 112;
    if (on) for (int k = 0; k < 3; k++) g.drawArc(lx, ly, 17 + k * 9, 15 + k * 9, 300, 60, ui::blend(col::bg, color, 230 - k * 60 + 25 * sinf(millis() / 200.0f - k)), col::bg);
    g.fillSmoothCircle(lx, ly, 6, on ? color : col::line, col::bg);
    ui::text(g, on ? "It is on" : "It is off", 130, 27, on ? color : col::text, 3);
    static const char* const tips[] = {
      "Buy an infrared sender module with its own transistor and a wide beam, for 3.3 volts. Both lights send together.",
      "Use the side socket farther from the knob. 43 is the signal, 3V3 is power, GND is minus. 44 stays empty.",
      "Never connect a bare light: the pin is too weak for it and could break. The module's transistor does the work."};
    ui::paragraph(g, tips[tip], 130, 55, 176, 5, col::dim);
    tipDots(g, 88, 3);
    ui::footer(g, "Tips", on ? "Turn off" : "Turn on");
  }
  void drawDial(TFT_eSprite& g) {
    ui::header(g, pickRemote, color);
    ui::ease(needle, sqrtf((minutes - 1) / 239.0f), 70);
    ui::gauge(g, 74, 91, 58, 10, needle, color, String(minutes), minutes == 1 ? "minute" : "minutes");
    ui::text(g, ui::fit(g, pickButton == "Off" ? "Turns off" : pickButton == "On" ? "Turns on" : "Sends " + pickButton, 166, 2), 148, 32, col::text, 2);
    String at = clockAt(minutes * 60000UL);
    ui::text(g, at.length() ? "at " + at : "in " + String(minutes) + " min", 148, 52, color, 3);
    String s = "Leave its top edge pointed right at it. The light is narrow.";
    if (toggles(pickRemote, pickButton)) s = pickButton == "Off" ? "One button does both: if it is off by then, it goes on." : pickButton == "On" ? "One button does both: if it is on by then, it goes off." : "This one button switches it on or off.";
    ui::paragraph(g, s, 148, 86, 166, 3, col::dim);
    ui::footer(g, "Minutes", "Start");
  }

  void draw(TFT_eSprite& g) override {
    if (entry.active()) { entry.draw(g, color); return; }
    auto rows = [&](const String& t, const char* click = "Open", const char* hold = "", const char* side = "Back") {
      ui::header(g, t, color);
      list.draw(g, color, ui::TOP, 125);  // the height it takes by itself is one pixel short of a fifth row
      ui::footer(g, "Choose", click, side, hold);
    };
    switch (page) {
      case MAIN: rows(title, "Open", act[list.sel] >= 100 ? "Options" : ""); break;
      case PAD: drawPad(g); break;
      case BRANDS: rows(cooling ? "Air conditioner" : "Which TV?"); break;
      case TRY: drawTry(g); break;
      case CAPS: drawCaps(g); break;
      case LEARN: drawLearn(g); break;
      case CHOICE:
        ui::header(g, "We know this one", color);
        ui::text(g, ui::fit(g, got.what, 300, 2), 10, 30, col::text, 2);
        ui::text(g, ui::fit(g, got.detail, 300), 10, 51, col::dim, 1);
        list.draw(g, color, 80, 52);
        ui::footer(g, "Choose", "OK");
        break;
      case NAMES: rows("What does it do?", "Take it"); break;
      case DEST: rows("Put it in", "OK"); break;
      case NEWNAME: rows("What is it for?", "Take it"); break;
      case THERMO: drawThermo(g); break;
      case WHAT: drawWhat(g); break;
      case TIMERS: drawTimers(g); break;
      case PICK: rows("Send what?", "Next"); break;
      case DIAL: drawDial(g); break;
      case REACH: rows("Reach further"); break;
      case AIM: drawAim(g); break;
      case SIDE: drawSide(g); break;
      case OPTS: rows(remotes[cur].name, "OK"); break;
      case KEYOPTS: rows(remotes[cur].keys[kcur].name, "OK"); break;
      case SURE: {
        String n = kcur < 0 ? remotes[cur].name : remotes[cur].keys[kcur].name;
        ui::header(g, "Delete?", col::bad);
        ui::message(g, n, kcur < 0 && remotes[cur].kind == LEARNED ? "All its buttons go too.\nThis cannot be undone." : "This cannot be undone.", col::bad);
        ui::footer(g, "", "Delete it", "Keep it");
        break;
      }
    }
  }

  // ------------------------------------------------------------ invented data for pictures
  static Raw fakePulses(uint32_t v) {
    Raw p = {9000, 4500};
    for (int i = 31; i >= 0; i--) { p.push_back(560); p.push_back(v >> i & 1 ? 1690 : 560); }
    p.push_back(560);
    return p;
  }
  void fakeGot(uint32_t v) {
    got = Got();
    got.key.type = NEC;
    got.key.bits = 32;
    got.key.value = v;
    got.pic = fakePulses(v);
    for (auto u : got.pic) got.total += u;
    got.count = 3;
    got.checks = 1;
    got.at = millis();
    describe(got);
  }
  void endDemo(bool toMain = true) {
    demo = acWaiting = fakeSide = aimUp = false;
    aimAt = 0;
    entry = ui::TextEntry();
    page = BRANDS;
    remotes.clear();
    shownTimers.clear();
    loaded = false;
    load();
    forget();
    if (toMain) { mainSel = 0; go(MAIN); }
  }
  bool startDemo(int n) {
    constexpr int PAGES = 31;
    if (n < 0 || n >= PAGES) return false;
    listen(false);
    if (dirty) write();
    if (!demo) aimStop();
    dirty = acWaiting = fakeSide = aimUp = false;
    aimAt = 0;
    demo = true;
    loaded = true;
    remotes.clear();
    auto add = [&](const char* name, Kind k) -> Remote& { Remote m; m.name = name; m.kind = k; remotes.push_back(std::move(m)); return remotes.back(); };
    add("Living room TV", TV).fam = famOf("rokutv");
    Remote& ac = add("Bedroom AC", COOLER);
    ac.ac.type = MIDEA;
    ac.ac.on = true;
    Remote& fan = add("Desk fan", LEARNED);
    for (auto s : {"Power", "Speed", "Swing", "Timer", "Light", "Volume up", "Mode"}) { Key k; k.name = s; k.type = NEC; k.bits = 32; k.value = 0x00FF30CF; fan.keys.push_back(k); }
    add("Office TV", TV).fam = famOf("samsung");
    fav = 0;
    shownTimers = {{"Living room TV", "Off", millis() + 1425000, 1800000}, {"Bedroom AC", "Off", millis() + 6300000, 7200000}};
    minutes = 30;
    entry = ui::TextEntry();
    page = BRANDS;
    mainSel = 0;
    dest = relearn = -1;
    cooling = false;
    sentAt = 0;
    forget();
    switch (n) {
      case 0: go(MAIN); break;
      case 1: open(0); break;
      case 2: open(0); mode = VOLUME; btnSent = VOL_UP; break;
      case 3: open(3); mode = UPDOWN; btnSent = DN; break;
      case 4: cooling = false; go(BRANDS); break;
      case 5: startTry(false, 7); break;
      case 6: startTry(false, 7); attempt = 1; tested = true; chip = 1; break;
      case 7: open(2); focus = 1; break;
      case 8: go(LEARN); break;
      case 9: go(LEARN); fakeGot(0x57E3F00F); break;
      case 10: go(LEARN); fakeGot(0x57E3F00F); go(CHOICE); break;
      case 11: go(LEARN); fakeGot(0x57E3F00F); go(NAMES); break;
      case 12: go(DEST); break;
      case 13: open(1); break;
      case 14: open(1); remotes[1].ac.on = false; remotes[1].ac.mode = stdAc::opmode_t::kHeat; remotes[1].ac.temp = 68; remotes[1].ac.fan = stdAc::fanspeed_t::kMedium; part = 1; break;
      case 15: go(WHAT); break;
      case 16: go(WHAT); fakeGot(0xE0E040BF); got.key.type = SAMSUNG; describe(got); look = 3; break;
      case 17: go(WHAT); openedAt = millis() - 20000; break;
      case 18: focus = 0; go(TIMERS); break;
      case 19: shownTimers.clear(); focus = 0; go(TIMERS); break;
      case 20: pickRemote = "Office TV"; pickButton = "On"; needle = NAN; go(DIAL); break;
      case 21: cur = 1; go(OPTS); break;
      case 22: cooling = true; go(BRANDS); break;
      case 23: startTry(true, 0); break;
      case 24: go(REACH); break;
      case 25: openAim(0, REACH); break;
      case 26: openAim(3, REACH); aimAt = millis() - 18000; aimSend(true); break;
      case 27: tip = 0; go(SIDE); break;
      case 28: tip = 1; fakeSide = true; go(SIDE); break;
      case 29: open(0); focus = 0; break;
      case 30: startTry(false, 7); test(); break;
    }
    if (n == 2 || n == 3) sentAt = millis();
    JsonDocument d;
    d["ok"] = true;
    d["pages"] = PAGES;
    cmd::reply(d);
    return true;
  }

  // ------------------------------------------------------------ commands
  const char* help() override {
    return "list | send <remote>/<button> | ac <remote> [on|off] [degrees] [auto|cool|heat|dry|fan] [fan:auto|low|medium|high] | brands | tv <code set> <button> | "
           "addtv <code set> [name] | addac <type> [name] | listen [seconds] | save <remote>/<button> | rename <remote>[/<button>] = <name> | delete <remote>[/<button>] | "
           "first <remote>|none | timer <minutes> <remote>/<button> | timers | cancel <n>|all | code <type> <hex> [bits] | "
           "check (flashes the light and measures it; the result is an event) | extra [on|off] (a second light on pin 43 of the side socket)";
  }
  void changed() { if (isOpen(this) && !demo) { entry = ui::TextEntry(); go(MAIN); } }  // the page may show something that is gone
  static void split(const String& s, char at, String& a, String& b) {
    int i = s.indexOf(at);
    a = i < 0 ? s : s.substring(0, i);
    b = i < 0 ? String() : s.substring(i + 1);
    a.trim();
    b.trim();
  }
  static void acInto(const Remote& m, JsonObject o) {
    o["on"] = m.ac.on; o["degrees"] = m.ac.shown(settings.units); o["unit"] = m.ac.showF(settings.units) ? "F" : "C";
    o["mode"] = MODES[constrain((int)m.ac.mode, 0, 4)]; o["fan"] = FANS[fanIndex(m.ac.fan)];
    o["type"] = typeName(m.ac.type);
  }
  bool command(const String& verb, const String& args) override {
    JsonDocument d;
    String a, b;
    if (verb == "demo") {
      if (!isOpen(this)) cmd::error("open ir first");
      else if (!startDemo(args.toInt())) cmd::error("no such page");
      return true;
    }
    if (verb == "brands") {
      d["ok"] = true;
      JsonObject t = d["tv"].to<JsonObject>(), c = d["ac"].to<JsonObject>();
      for (auto& x : TV_BRANDS) t[x.name] = x.tries;
      for (auto& x : AC_BRANDS) { String s; for (int i : x.tries) if (i) { if (s.length()) s += " "; s += typeName(i); } c[x.name] = s; }
      cmd::reply(d);
      return true;
    }
    if (verb == "timers") {
      d["ok"] = true;
      JsonArray l = d["timers"].to<JsonArray>();
      for (auto& t : timers) { JsonObject o = l.add<JsonObject>(); o["remote"] = t.remote; o["button"] = t.button; o["left_s"] = max<int32_t>(0, t.at - millis()) / 1000; }
      cmd::reply(d);
      return true;
    }
    if (verb == "cancel") {
      if (args == "all") timers.clear();
      else { int i = args.toInt() - 1; if (i < 0 || i >= (int)timers.size()) { cmd::error("no timer " + args + ". ir timers lists them, counted from 1"); return true; } timers.erase(timers.begin() + i); }
      cmd::ok();
      return true;
    }
    if (verb == "listen") {
      int s = args.length() ? constrain((int)args.toInt(), 1, 300) : 20;
      if (!isOpen(this) || demo) got = Got();
      listen(true);
      rxUntil = max<uint32_t>(1, millis() + s * 1000UL);
      d["ok"] = true; d["seconds"] = s; d["note"] = "each code comes as an event";
      cmd::reply(d);
      return true;
    }
    if (verb == "tv") {
      split(args, ' ', a, b);
      int f = famOf(a), k = findBtn(b);
      if (f < 0) cmd::error("no code set " + a + ". ir brands lists them for each brand");
      else if (k < 0 || !FAMS[f].code[k]) cmd::error("this set has no button " + b);
      else if (!ready()) cmd::error("still sending the last ones, try again in a second");
      else if (sendBtn(f, k)) cmd::ok(); else cmd::error("could not send");
      return true;
    }
    if (verb == "code") {
      split(args, ' ', a, b);
      String v, n;
      split(b, ' ', v, n);
      Key k;
      k.type = typeOf(a);
      if (k.type == UNKNOWN || !v.length()) { cmd::error("usage: ir code <type> <hex> [bits], for example ir code NEC 20DF40BF"); return true; }
      if (k.type != RCA && hasACState((decode_type_t)k.type)) bytesFrom(v.c_str(), k.state);
      else k.value = strtoull(v.c_str(), nullptr, 16);
      int bits = n.length() ? n.toInt() : k.type == RCA ? 24 : IRsend::defaultBits((decode_type_t)k.type);
      k.bits = bits;
      if (k.state.empty() && (bits < 1 || bits > 64)) cmd::error("bits go from 1 to 64");
      else if (!ready()) cmd::error("still sending the last ones, try again in a second");
      else if (send(k)) cmd::ok(); else cmd::error("could not send this type");
      return true;
    }

    if (verb == "check") {
      if (demo) endDemo();
      if (checkStep || aimAt || (tx && !tx->idle())) { cmd::error("the light is busy, try again in a second"); return true; }
      if (!tx) tx = new IrSender;
      checkStep = 1;
      checkAt = sentAt = millis();
      d["ok"] = true; d["note"] = "the result comes as an event in about half a second";
      cmd::reply(d);
      return true;
    }
    if (verb == "extra") {
      if (args.length() && args != "on" && args != "off") { cmd::error("usage: ir extra [on|off]"); return true; }
      if (demo) endDemo();
      if (args.length() && !setSide(args == "on")) { cmd::error("could not save: storage full?"); return true; }
      d["ok"] = true; d["extra_light"] = irlight::side; d["pin"] = PIN_EXT_TX;
      cmd::reply(d);
      return true;
    }

    // the rest works on the saved remotes
    static const char* const verbs[] = {"list", "send", "ac", "addtv", "addac", "save", "rename", "delete", "first", "timer"};
    if (std::none_of(std::begin(verbs), std::end(verbs), [&](const char* v) { return verb == v; })) return false;
    if (demo) endDemo();
    load();
    auto find = [&](const String& name) { int i = findRemote(name); if (i < 0) cmd::error("no remote called " + name + ". ir list shows them"); return i; };
    if (verb == "list") {
      d["ok"] = true;
      d["first"] = fav >= 0 ? remotes[fav].name : String();
      JsonArray l = d["remotes"].to<JsonArray>();
      for (auto& m : remotes) {
        JsonObject o = l.add<JsonObject>();
        o["name"] = m.name;
        o["kind"] = m.kind == TV ? "tv" : m.kind == COOLER ? "ac" : "learned";
        if (m.kind == TV) { o["set"] = FAMS[m.fam].id; for (int k = 0; k < BTNS; k++) if (FAMS[m.fam].code[k]) o["buttons"].add(BTN[k]); }
        else if (m.kind == COOLER) acInto(m, o);
        else for (auto& k : m.keys) o["buttons"].add(k.name);
      }
      cmd::reply(d);
    } else if (verb == "send") {
      split(args, '/', a, b);
      int i = find(a);
      if (i < 0) return true;
      String why = press(remotes[i], b);
      if (why.length()) cmd::error(why); else cmd::ok();
    } else if (verb == "ac") {
      int i = -1, cut = 0;  // the name may have spaces: take the longest one that fits
      for (size_t k = 0; k < remotes.size(); k++) {
        String n = remotes[k].name, s = args.substring(0, n.length());
        if (remotes[k].kind == COOLER && s.equalsIgnoreCase(n) && (int)n.length() > cut && (args.length() == n.length() || args[n.length()] == ' ')) { i = k; cut = n.length(); }
      }
      if (i < 0) { cmd::error("no air conditioner of that name. ir list shows them, ir addac adds one"); return true; }
      if (!ready()) { cmd::error("still sending the last ones, try again in a second"); return true; }
      Ac want = remotes[i].ac;
      bool fahrenheit = want.showF(settings.units);
      int low = Ac::low(fahrenheit), high = Ac::high(fahrenheit);
      bool was = want.on, named = false;
      String rest = args.substring(cut);
      rest.trim();
      rest.toLowerCase();
      for (String w; rest.length();) {
        split(rest, ' ', a, b);
        rest = b;
        w = a;
        bool known = false;
        if (w == "on" || w == "off") { want.on = w == "on"; known = named = true; }
        if (isdigit(w[0])) { int t = w.toInt(); if (t >= low && t <= high) { want.set(t, settings.units); known = true; } }
        for (int m = 0; m < 5; m++) { String n = MODES[m]; n.toLowerCase(); if (w == n) { want.mode = (stdAc::opmode_t)m; known = true; } }
        for (int f = 0; f < 4; f++) { String n = String("fan:") + FANS[f]; n.toLowerCase(); if (w == n) { want.fan = FAN_OF[f]; known = true; } }
        if (!known) { cmd::error("cannot use " + w + ". Degrees go from " + low + " to " + high + (fahrenheit ? " F" : " C")); return true; }
      }
      bool sent = cut < (int)args.length() && (want.on || named);
      if (cut < (int)args.length()) { remotes[i].ac = want; save(); if (isOpen(this) && page == MAIN) go(MAIN); }
      if (sent && !sendAc(remotes[i].ac, named ? told(remotes[i].ac, was) : was)) { cmd::error("could not send"); return true; }
      d["ok"] = true; d["name"] = remotes[i].name; d["sent"] = sent;
      acInto(remotes[i], d.as<JsonObject>());
      cmd::reply(d);
    } else if (verb == "addtv" || verb == "addac") {
      split(args, ' ', a, b);
      Remote m;
      if (verb == "addtv") {
        m.kind = TV;
        m.fam = famOf(a);
        if (m.fam < 0) { cmd::error("no code set " + a + ". ir brands lists them"); return true; }
        m.name = b.length() ? clean(b) : String(FAMS[m.fam].name);
      } else {
        m.kind = COOLER;
        m.ac.type = typeOf(a);
        if (!acBuilder(m.ac.type)) { cmd::error("no air conditioner type " + a + ". ir brands lists them"); return true; }
        m.name = b.length() ? clean(b) : acMaker(m.ac.type) + " AC";
      }
      int i = addRemote(std::move(m));
      if (i < 0) { cmd::error("24 remotes is the most. Delete one first"); return true; }
      d["ok"] = true; d["name"] = remotes[i].name;
      cmd::reply(d);
      changed();
    } else if (verb == "save") {
      split(args, '/', a, b);
      a = clean(a); b = clean(b);
      if (!got.count) { cmd::error("nothing received yet. Use ir listen, then press a button on the remote"); return true; }
      if (!a.length() || !b.length()) { cmd::error("usage: ir save <remote>/<button>"); return true; }
      int i = findRemote(a);
      if (i < 0) { Remote m; m.name = a; i = addRemote(std::move(m)); }
      if (i >= 0 && remotes[i].kind != LEARNED) { cmd::error(a + " is a built-in remote. Choose another name"); return true; }
      Key k = got.key;
      k.name = b;
      int n = i < 0 ? -1 : addKey(remotes[i], k);
      if (n < 0) { cmd::error("full: delete something first"); return true; }
      d["ok"] = true; d["remote"] = remotes[i].name; d["button"] = remotes[i].keys[n].name; d["what"] = got.what;
      cmd::reply(d);
      changed();
    } else if (verb == "rename") {
      String who, to;
      split(args, '=', who, to);
      split(who, '/', a, b);
      to = clean(to);
      if (!to.length()) { cmd::error("usage: ir rename <remote>[/<button>] = <new name>"); return true; }
      int i = find(a);
      if (i < 0) return true;
      if (b.length()) {
        int k = findKey(remotes[i], b);
        if (k < 0 || findKey(remotes[i], to) >= 0) { cmd::error(k < 0 ? "no button " + b : "there is already a button " + to); return true; }
        for (auto& t : timers) if (t.remote == remotes[i].name && t.button == remotes[i].keys[k].name) t.button = to;
        remotes[i].keys[k].name = to;
        save();
      } else rename(i, to);
      cmd::ok();
      changed();
    } else if (verb == "delete") {
      split(args, '/', a, b);
      int i = find(a);
      if (i < 0) return true;
      int k = b.length() ? findKey(remotes[i], b) : -1;
      if (b.length() && k < 0) { cmd::error("no button " + b + " on " + a); return true; }
      if (k >= 0) removeKey(i, k); else removeRemote(i);
      cmd::ok();
      changed();
    } else if (verb == "first") {
      int i = args == "none" ? -1 : find(args);
      if (i < 0 && args != "none") return true;
      fav = i;
      save();
      cmd::ok();
      changed();
    } else if (verb == "timer") {
      String mins, who;
      split(args, ' ', mins, who);
      split(who, '/', a, b);
      int m = mins.toInt();
      if (m < 1 || m > 1440 || !b.length()) { cmd::error("usage: ir timer <minutes 1 to 1440> <remote>/<button>"); return true; }
      if (timers.size() >= MAX_TIMERS) { cmd::error("six timers is the most. ir cancel removes one"); return true; }
      int i = find(a);
      if (i < 0) return true;
      const Remote& x = remotes[i];
      int k = x.kind == LEARNED ? findKey(x, b) : x.kind == TV ? findBtn(b) : b.equalsIgnoreCase("on") || b.equalsIgnoreCase("off") ? 0 : -1;
      bool onOff = b.equalsIgnoreCase("on") || b.equalsIgnoreCase("off");
      if (k < 0 || (x.kind == TV && !onOff && !FAMS[x.fam].code[k])) { cmd::error("no button " + b + " on " + x.name); return true; }
      String name = x.kind == LEARNED ? x.keys[k].name : x.kind == TV ? String(BTN[k]) : String(b.equalsIgnoreCase("on") ? "On" : "Off");
      setTimer(x.name, name, m);
      d["ok"] = true; d["remote"] = x.name; d["button"] = name; d["minutes"] = m; d["toggles"] = toggles(x.name, name);
      cmd::reply(d);
    }
    return true;
  }
};
}  // namespace
App* irApp() { static IrApp a; return &a; }
