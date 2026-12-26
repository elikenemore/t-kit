// NFC (PN532): says what a tag or card is and what is on it, writes stickers, remembers the last tags.
// Cards are never copied, and of a bank card only that it is one is shown, kept or sent.
#include <time.h>
#include "apps.h"

namespace {
typedef std::vector<uint8_t> Bytes;
// The numbers of the link prefixes are fixed by the NDEF standard. Only the first seven are used for writing.
const char* const PREFIX[] = {"", "http://www.", "https://www.", "http://", "https://", "tel:", "mailto:", "ftp://anonymous:anonymous@", "ftp://ftp.", "ftps://", "sftp://", "smb://", "nfs://", "ftp://"};

enum Kind : uint8_t { LINK, TEXT, WIFI, PHONE, MAIL, PERSON, PLACE, PROGRAM, OTHER, KINDS };
const char* const EVENT[KINDS] = {"Link", "Text", "Wi-Fi", "Phone", "Mail", "Contact", "Place", "App", "Data"};
const char* const WORD[KINDS] = {"Web address", "Text", "Wi-Fi card", "Phone number", "Mail address", "Contact", "Place on the map", "Android app", "Other data"};
const Icon ICON[KINDS] = {Icon::Laptop, Icon::Chat, Icon::Wifi, Icon::Phone, Icon::Chat, Icon::Tag, Icon::Car, Icon::Spark, Icon::Code};
struct Rec { Kind k; String text, extra; };  // extra: the Wi-Fi password, or the whole contact card

enum Pic : uint8_t { STICKER, CARD, PAY, LOCKED, MOBILE };
struct Tag {
  String uid, what, kind;  // "0A:1B..", "NFC sticker", "NTAG213"
  uint8_t pic = CARD;
  int cap = 0, used = 0;   // bytes for contents
  bool writable = false, bank = false, old = false;  // old: from the list of last tags
  uint32_t at = 0;         // seconds since 1970, 0 = the clock was not set
  std::vector<Rec> recs;
};
const struct { const char* name; int cap; } STICKERS[] = {{"NTAG213", 144}, {"NTAG215", 496}, {"NTAG216", 872}};
constexpr uint32_t AGAIN = 1500;  // a tag away for this long counts as new
constexpr size_t KEEP = 12;       // tags in the list

String hex(const uint8_t* p, int n) {
  String s;
  char b[4];
  for (int i = 0; i < n; i++) { snprintf(b, sizeof b, i ? ":%02X" : "%02X", p[i]); s += b; }
  return s;
}
String oneLine(String s) {
  for (size_t i = 0; i < s.length(); i++) if (s[i] == '\n' || s[i] == '\r' || s[i] == '\t') s[i] = ' ';
  return ui::ascii(s);
}
String manyLines(const String& s) {  // like ui::ascii, but line breaks stay
  String o;
  int from = 0, n = s.length();
  while (from <= n) {
    int nl = s.indexOf('\n', from);
    if (nl < 0) nl = n;
    String l = s.substring(from, nl);
    l.replace("\r", "");
    l.replace("\t", " ");
    if (from) o += '\n';
    o += ui::ascii(l);
    from = nl + 1;
  }
  return o;
}

// ---------------------------------------------------------------- what is written on a tag (NDEF)
// Text from a tag, but only as proper UTF-8: a browser hangs up over anything else.
String clean(const uint8_t* p, size_t n) {
  String o;
  for (size_t i = 0; i < n;) {
    uint8_t c = p[i], next = i + 1 < n ? p[i + 1] : 0;
    int len = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
    bool ok = len && i + len <= n && !(c == 0xE0 && next < 0xA0) && !(c == 0xED && next >= 0xA0) && !(c == 0xF0 && next < 0x90) && !(c == 0xF4 && next >= 0x90);
    for (int k = 1; ok && k < len; k++) ok = (p[i + k] & 0xC0) == 0x80;
    if (!ok) { o += '?'; i++; continue; }
    for (int k = 0; k < len; k++) if (c >= 32 || c == '\n' || c == '\r' || c == '\t') o += (char)p[i + k];
    i += len;
  }
  return o;
}
String clean16(const uint8_t* p, size_t n) {  // the same from two bytes a letter
  String o;
  bool swap = n > 1 && p[0] == 0xFF && p[1] == 0xFE;
  for (size_t i = 0; i + 1 < n; i += 2) {
    uint16_t c = swap ? p[i + 1] << 8 | p[i] : p[i] << 8 | p[i + 1];
    if (c == 0xFEFF || (c < 32 && c != '\n')) continue;
    if (c < 0x80) o += (char)c;
    else if (c < 0x800) { o += (char)(0xC0 | c >> 6); o += (char)(0x80 | (c & 63)); }
    else if (c >= 0xD800 && c < 0xE000) o += '?';
    else { o += (char)(0xE0 | c >> 12); o += (char)(0x80 | (c >> 6 & 63)); o += (char)(0x80 | (c & 63)); }
  }
  return o;
}
void addWifi(const uint8_t* p, size_t n, std::vector<Rec>& out) {
  Rec r{WIFI};
  size_t i = 0;
  while (i + 4 <= n) {
    uint16_t t = p[i] << 8 | p[i + 1], l = p[i + 2] << 8 | p[i + 3];
    i += 4;
    if (t == 0x100E) continue;  // the credential wraps the rest
    if (i + l > n) break;
    if (t == 0x1045) r.text = clean(p + i, l);
    if (t == 0x1027) r.extra = clean(p + i, l);
    i += l;
  }
  out.push_back(r);
}
// One line of a contact card, for example "TEL": looks for TEL:... and TEL;TYPE=CELL:...
String field(const String& card, const char* name) {
  int from = 0, n = card.length(), len = strlen(name);
  while (from < n) {
    int nl = card.indexOf('\n', from);
    if (nl < 0) nl = n;
    String l = card.substring(from, nl);
    from = nl + 1;
    int dot = l.indexOf('.'), colon = l.indexOf(':');
    if (dot > 0 && dot < colon) { l.remove(0, dot + 1); colon -= dot + 1; }  // "item1.TEL:"
    if (colon < len || !l.substring(0, len).equalsIgnoreCase(name) || (l[len] != ':' && l[len] != ';')) continue;
    String v = l.substring(colon + 1), o;
    for (size_t i = 0; i < v.length(); i++) {
      if (v[i] == '\r') continue;
      if (v[i] == '\\' && i + 1 < v.length()) { i++; o += v[i] == 'n' || v[i] == 'N' ? ' ' : v[i]; continue; }
      o += v[i] == ';' ? ' ' : v[i];
    }
    o.trim();
    if (o.length()) return o;
  }
  return "";
}
void addLink(const String& s, std::vector<Rec>& out) {
  if (s.startsWith("tel:")) out.push_back({PHONE, s.substring(4)});
  else if (s.startsWith("mailto:")) out.push_back({MAIL, s.substring(7)});
  else if (s.startsWith("geo:")) out.push_back({PLACE, s.substring(4)});
  else out.push_back({LINK, s});
}
void parse(const uint8_t* p, size_t n, std::vector<Rec>& out, int depth = 0) {
  size_t i = 0;
  while (i + 3 <= n && out.size() < 8) {
    uint8_t h = p[i++], tl = p[i++];
    uint32_t pl = p[i++];
    if (!(h & 0x10)) { if (i + 3 > n) return; pl = pl << 24 | p[i] << 16 | p[i + 1] << 8 | p[i + 2]; i += 3; }
    uint8_t il = 0;
    if (h & 0x08) { if (i >= n) return; il = p[i++]; }
    if (pl > n || i + tl + il + pl > n) return;
    String type = clean(p + i, tl);
    const uint8_t* d = p + i + tl + il;
    i += tl + il + pl;
    uint8_t tnf = h & 7;
    if (tnf == 0) continue;
    String low = type;
    low.toLowerCase();
    if (tnf == 1 && type == "U" && pl) {
      addLink(String(d[0] < sizeof PREFIX / sizeof *PREFIX ? PREFIX[d[0]] : "") + clean(d + 1, pl - 1), out);
    } else if (tnf == 3) {
      addLink(type, out);
    } else if (tnf == 1 && type == "T" && pl) {
      size_t skip = 1 + (d[0] & 0x3F);
      if (skip > pl) continue;
      out.push_back({TEXT, d[0] & 0x80 ? clean16(d + skip, pl - skip) : clean(d + skip, pl - skip)});
    } else if (tnf == 1 && type == "Sp" && depth < 2) {
      parse(d, pl, out, depth + 1);
    } else if (low == "application/vnd.wfa.wsc") {
      addWifi(d, pl, out);
    } else if (low == "text/vcard" || low == "text/x-vcard") {
      Rec r{PERSON, "", clean(d, pl)};
      r.text = field(r.extra, "FN");
      if (!r.text.length()) r.text = field(r.extra, "N");
      out.push_back(r);
    } else if (low == "text/plain") {
      out.push_back({TEXT, clean(d, pl)});
    } else if (tnf == 4 && low == "android.com:pkg") {
      out.push_back({PROGRAM, clean(d, pl)});
    } else {
      out.push_back({OTHER, type + ", " + String(pl) + " bytes"});
    }
    if (h & 0x40) break;
  }
}
// Finds the message in the memory of a tag. 0 = not in this part yet, else the bytes up to its end. at and len: where it is.
int locate(const Bytes& d, size_t* at = nullptr, size_t* len = nullptr) {
  size_t i = 0;
  while (i + 1 < d.size()) {
    if (d[i] == 0) { i++; continue; }
    if (d[i] == 0xFE) return i + 1;
    size_t l = d[i + 1], h = 2;
    if (l == 0xFF) { if (i + 3 >= d.size()) return 0; l = d[i + 2] << 8 | d[i + 3]; h = 4; }
    if (d[i] == 3) {
      if (at) *at = i + h;
      if (len) *len = l;
      return i + h + l;
    }
    i += h + l;
  }
  return 0;
}

// ---------------------------------------------------------------- messages to write
void put(Bytes& b, const String& s) { for (char c : s) b.push_back(c); }
Bytes record(uint8_t tnf, const String& type, const Bytes& body) {
  Bytes m;
  bool small = body.size() < 256;
  m.push_back(0xC0 | (small ? 0x10 : 0) | tnf);
  m.push_back(type.length());
  if (!small) { m.push_back(0); m.push_back(0); m.push_back(body.size() >> 8); }
  m.push_back(body.size() & 0xFF);
  put(m, type);
  m.insert(m.end(), body.begin(), body.end());
  return m;
}
Bytes linkMsg(const String& url) {
  int best = 0;
  for (int i = 1; i < 7; i++) if (url.startsWith(PREFIX[i]) && strlen(PREFIX[i]) > strlen(PREFIX[best])) best = i;
  Bytes b{(uint8_t)best};
  put(b, url.substring(strlen(PREFIX[best])));
  return record(1, "U", b);
}
Bytes wifiMsg(const String& ssid, const String& pass) {
  Bytes c, s, k, o;
  auto attr = [](Bytes& o, uint16_t t, const Bytes& v) {
    o.push_back(t >> 8); o.push_back(t); o.push_back(v.size() >> 8); o.push_back(v.size());
    o.insert(o.end(), v.begin(), v.end());
  };
  put(s, ssid);
  put(k, pass);
  attr(c, 0x1026, {1});
  attr(c, 0x1045, s);
  attr(c, 0x1003, pass.length() ? Bytes{0, 0x20} : Bytes{0, 1});  // WPA2 personal or open
  attr(c, 0x100F, pass.length() ? Bytes{0, 8} : Bytes{0, 1});     // AES or none
  attr(c, 0x1027, k);
  attr(c, 0x1020, {255, 255, 255, 255, 255, 255});
  attr(o, 0x100E, c);
  return record(2, "application/vnd.wfa.wsc", o);
}
String contactCard(const String& name, const String& phone, const String& mail) {
  auto safe = [](const String& s) {
    String o;
    for (char c : s) { if (c == ';' || c == ',' || c == '\\') o += '\\'; if ((uint8_t)c >= 32) o += c; }
    return o;
  };
  String v = "BEGIN:VCARD\r\nVERSION:3.0\r\nN:" + safe(name) + "\r\nFN:" + safe(name) + "\r\n";
  if (phone.length()) v += "TEL:" + safe(phone) + "\r\n";
  if (mail.length()) v += "EMAIL:" + safe(mail) + "\r\n";
  return v + "END:VCARD\r\n";
}
Bytes message(const Rec& r) {
  if (r.k == LINK) return linkMsg(r.text);
  if (r.k == PHONE) return linkMsg("tel:" + r.text);
  if (r.k == WIFI) return wifiMsg(r.text, r.extra);
  if (r.k == PERSON) { Bytes b; put(b, r.extra); return record(2, "text/vcard", b); }
  if (r.k == TEXT) { Bytes b{2, 'e', 'n'}; put(b, r.text); return record(1, "T", b); }
  return {0xD0, 0, 0};  // an empty message
}
// The same as a square code for a phone camera
String forPhone(const Rec& r) {
  if (r.k == LINK) return r.text;
  if (r.k == PHONE) return "tel:" + r.text;
  if (r.k == MAIL) return "mailto:" + r.text;
  if (r.k == PLACE) return "geo:" + r.text;
  if (r.k == PERSON) return r.extra;
  if (r.k == WIFI) {
    auto safe = [](const String& s) { String o; for (char c : s) { if (strchr("\\;,:\"", c)) o += '\\'; o += c; } return o; };
    return String("WIFI:T:") + (r.extra.length() ? "WPA" : "nopass") + ";S:" + safe(r.text) + ";P:" + safe(r.extra) + ";;";
  }
  return "";
}

struct NfcApp : App {
  NfcApp() : App("nfc", "NFC", "Read tags, write stickers", Icon::Nfc, rgb(74, 222, 128)) {}
  enum Page { MENU, READ, DETAIL, LAST, PICK, PREVIEW, WRITE } page = MENU;
  ui::List menu, pick, last;
  ui::TextEntry entry;

  // the tag on screen
  Tag tag;
  bool have = false, demo = false;
  int row = 0, skip = 0, lines = 0;  // chosen record, first line shown of a long text
  uint32_t openedAt = 0;
  String hint;                       // "It moved too early ..."

  // ---------------------------------------------------------------- the chip
  bool up = false, armed = false;
  uint32_t armAt = 0, seenAt = 0;
  uint8_t uid[10], uidLen = 0;
  int status = -1;         // what the chip said last: 0 is fine, -1 is no proper answer
  Bytes* fake = nullptr;   // a tag made of memory for the self test, its page 0 first
  int fakeLeft = 0;        // it is taken away after so many answers

  static bool waitIrq(uint32_t ms) {
    uint32_t t = millis();
    while (digitalRead(PIN_NFC_IRQ) == HIGH) {
      if (millis() - t > ms) return false;
      delay(1);
    }
    return true;
  }
  bool send(const uint8_t* cmd, uint8_t n) {
    uint8_t b[48], sum = 0xD4;
    if (n + 8u > sizeof b) return false;
    b[0] = b[1] = 0; b[2] = 0xFF; b[3] = n + 1; b[4] = -(n + 1); b[5] = 0xD4;
    for (int i = 0; i < n; i++) sum += b[6 + i] = cmd[i];
    b[6 + n] = -sum;
    b[7 + n] = 0;
    Wire.beginTransmission(0x24);
    Wire.write(b, n + 8);
    if (Wire.endTransmission() || !waitIrq(30)) return false;
    static const uint8_t ACK[] = {1, 0, 0, 0xFF, 0, 0xFF, 0};
    uint8_t got[sizeof ACK] = {};
    if (Wire.requestFrom((uint8_t)0x24, (uint8_t)sizeof got) != sizeof got) return false;
    for (auto& x : got) x = Wire.read();
    return !memcmp(got, ACK, sizeof ACK);
  }
  // Reads the answer to cmd that is waiting. Returns its length or -1; what does not fit is dropped.
  int answer(uint8_t cmd, uint8_t* out, uint8_t max) {
    uint8_t r[56] = {}, len = min(max + 8, (int)sizeof r);  // ready, 00 00 FF, length, its checksum, D5, command + 1, data
    if (Wire.requestFrom((uint8_t)0x24, len) != len) return -1;
    for (int i = 0; i < len; i++) r[i] = Wire.read();
    if (!(r[0] & 1) || r[1] || r[2] || r[3] != 0xFF || r[4] < 2 || r[6] != 0xD5 || r[7] != cmd + 1) return -1;
    int n = min(r[4] - 2, len - 8);
    memcpy(out, r + 8, n);
    return n;
  }
  int talk(const uint8_t* cmd, uint8_t n, uint8_t* out, uint8_t max, uint32_t ms) {
    return send(cmd, n) && waitIrq(ms) ? answer(cmd[0], out, max) : -1;
  }
  bool start() {
    pinMode(PIN_NFC_IRQ, INPUT_PULLUP);
    pinMode(PIN_NFC_RST, OUTPUT);
    digitalWrite(PIN_NFC_RST, LOW);
    delay(2);
    digitalWrite(PIN_NFC_RST, HIGH);
    delay(10);
    armed = up = false;
    for (int go = 0; go < 3 && !up; go++) {
      const uint8_t sam[] = {0x14, 1, 20, 1}, fw[] = {0x02};
      uint8_t r[4];
      up = talk(sam, sizeof sam, r, sizeof r, 50) >= 0 && talk(fw, 1, r, 4, 50) == 4;
      if (up) snprintf(chip, sizeof chip, "%02X%02X%02X%02X", r[0], r[1], r[2], r[3]);
    }
    return up;
  }
  char chip[9] = "";
  void stop() { digitalWrite(PIN_NFC_RST, LOW); up = armed = false; }
  void rest() {  // field off while nobody holds a tag there: it draws about as much as the screen
    const uint8_t off[] = {0x32, 1, 0};
    uint8_t r[1];
    if (up) talk(off, sizeof off, r, 1, 20);
    armed = false;
  }
  // Starts looking for a tag and returns at once: the IRQ pin goes low when one is there.
  bool arm() { const uint8_t look[] = {0x4A, 1, 0}; return send(look, sizeof look); }
  // One command to the tag
  bool exchange(const uint8_t* cmd, uint8_t n, uint8_t* out = nullptr, uint8_t want = 0) {
    status = -1;
    if (fake) return pretend(cmd, out, want);
    uint8_t b[28] = {0x40, 1}, r[40];
    if (n + 2u > sizeof b || want + 1u > sizeof r) return false;
    memcpy(b + 2, cmd, n);
    int got = talk(b, n + 2, r, want + 1, 150);
    if (got < 1) return false;
    status = r[0] & 0x3F;
    if (status || got < want + 1) return false;
    if (want) memcpy(out, r + 1, want);
    return true;
  }
  bool pretend(const uint8_t* cmd, uint8_t* out, uint8_t want) {
    if (fakeLeft-- <= 0) { status = 1; return false; }
    size_t at = cmd[1] * 4u;
    if (at >= fake->size() || (cmd[0] == 0xA2 && ((*fake)[15] & 0x0F))) { status = 0x14; return false; }
    if (cmd[0] == 0xA2) for (int i = 0; i < 4; i++) (*fake)[at + i] = cmd[2 + i];
    for (int i = 0; i < want; i++) out[i] = (*fake)[(at + i) % fake->size()];
    status = 0;
    return true;
  }
  bool read16(int pageNo, uint8_t* out) { uint8_t c[2] = {0x30, (uint8_t)pageNo}; return exchange(c, 2, out, 16); }
  bool write4(int pageNo, const uint8_t* d) { uint8_t c[6] = {0xA2, (uint8_t)pageNo, d[0], d[1], d[2], d[3]}; return exchange(c, 6); }

  // ---------------------------------------------------------------- the work: one exchange with the tag a pass
  enum Step { IDLE, ABOUT, PAYS, READING, WRITING, CHECKING } step = IDLE;
  Bytes area, out;       // read from the tag, to write to it
  int goal = 0, at = 0;  // bytes
  uint8_t sak = 0;
  Rec job{TEXT};         // what to write
  Bytes jobMsg;
  bool jobEmpty = false, jobDone = false, jobOk = false;
  String jobResult;

  bool busyTag() const { return step != IDLE; }
  float progress() const {
    float f = goal ? min(1.0f, (float)at / goal) : 0;
    return page == WRITE ? (step == WRITING ? f * 0.75f : step == CHECKING ? 0.75f + f * 0.25f : 0) : f;
  }
  void begin() {
    area.clear();
    goal = at = 0;
    Tag t;
    t.uid = hex(uid, uidLen);
    time_t now = time(nullptr);
    t.at = net::timeValid() ? now : 0;
    tag = t;
    have = false;
    step = ABOUT;
  }
  void work() {
    uint8_t b[16];
    if (step == ABOUT) about();
    else if (step == PAYS) pays();
    else if (step == READING || step == CHECKING) {
      if (!read16(4 + at / 4, b)) { moved(); return; }
      area.insert(area.end(), b, b + 16);
      at += 16;
      if (step == READING) { int need = locate(area); if (need) goal = min(goal, need); }
      if (at < goal) return;
      if (step == READING) { contents(); done(true); return; }
      bool same = !memcmp(area.data(), out.data(), out.size());
      done(same, same ? "Written and checked." : "It did not read back right. Try again.");
    } else if (step == WRITING) {
      if (!write4(4 + at / 4, out.data() + at)) { moved(); return; }
      at += 4;
      if (at < goal) return;
      step = CHECKING;
      at = 0;
      area.clear();
    }
  }
  void moved() {  // 1 = no answer in time. Anything else means that the tag is there but said no
    done(false, status == 1 || status < 0 ? "It moved away too early.\nHold it still and try again." : "The tag refused. It may be locked\nor protected with a password.");
  }
  void about() {
    uint8_t b[16];
    if (sak == 0x00) {
      if (!read16(2, b)) { moved(); return; }  // lock bits in b[2] and b[3], then what the tag says about its size
      tag.what = "NFC sticker";
      tag.pic = STICKER;
      tag.kind = "Ultralight type";
      if (b[4] == 0xE1) {
        tag.cap = min(b[6] * 8, 1000);  // more would need another way of counting pages
        tag.writable = !(b[7] & 0x0F) && !(b[2] & 0xF0) && !b[3];
        tag.kind = b[6] == 0x12 ? "NTAG213" : b[6] == 0x3E ? "NTAG215" : b[6] == 0x6D ? "NTAG216" : "Type 2";
      } else tag.what = "Paper ticket or plain tag";
    } else if (sak == 0x08 || sak == 0x88 || sak == 0x18 || sak == 0x09 || sak == 0x28 || sak == 0x38) {
      tag.what = "Door, hotel or bus card";
      tag.kind = sak == 0x09 ? "MIFARE Mini" : sak == 0x18 || sak == 0x38 ? "MIFARE Classic, 4 KB" : "MIFARE Classic, 1 KB";
      tag.pic = LOCKED;
    } else if (sak & 0x20) {
      tag.what = "Smart card";
      tag.kind = "Badge, travel card or ID";
      tag.pic = CARD;
      if (page != WRITE) { step = PAYS; return; }
    } else { tag.what = "Unknown kind"; tag.kind = "It answers, but in no way known here"; }
    if (page == WRITE) { prepare(); return; }
    if (!tag.cap) { done(true); return; }
    step = READING;
    goal = tag.cap;
  }
  // Every bank card answers when asked for its list of payment kinds. Only the first byte of that answer is looked at.
  void pays() {
    static const char NAME[] = "2PAY.SYS.DDF01";
    uint8_t c[20] = {0x00, 0xA4, 0x04, 0x00, 14}, first = 0;
    memcpy(c + 5, NAME, 14);
    bool yes = exchange(c, sizeof c, &first, 1) && first == 0x6F, random = uidLen == 4 && uid[0] == 0x08;
    if (random) {  // phones, passports and some new cards make up a number each time
      tag.what = yes ? "Phone or card that can pay" : "Phone, watch or ID card";
      tag.kind = "Shows a made-up number each time";
      tag.pic = MOBILE;
    } else if (yes) {
      tag.what = "Bank card";
      tag.kind = "";
      tag.pic = PAY;
    }
    if (yes) { tag.bank = true; tag.uid = ""; }
    done(true);
  }
  void contents() {
    size_t from = 0, len = 0;
    int end = locate(area, &from, &len);
    tag.used = end ? min(end, tag.cap) : 0;
    if (len && from + len <= area.size()) parse(area.data() + from, len, tag.recs);
    else if (len) tag.recs.push_back({OTHER, "Damaged, only a part is there"});
  }
  void prepare() {
    out = {3};
    if (jobMsg.size() < 255) out.push_back(jobMsg.size());
    else { out.push_back(255); out.push_back(jobMsg.size() >> 8); out.push_back(jobMsg.size()); }
    out.insert(out.end(), jobMsg.begin(), jobMsg.end());
    out.push_back(0xFE);
    while (out.size() % 4) out.push_back(0);
    if (!tag.cap) done(false, "This one can not be written. Use a\nsticker that says NTAG213, 215 or 216.");
    else if (!tag.writable) done(false, "This tag is locked for good.");
    else if ((int)out.size() > tag.cap) done(false, "Too long. It needs " + String(out.size()) + " bytes,\nand this tag holds " + String(tag.cap) + ".");
    else { step = WRITING; goal = out.size(); at = 0; }
  }
  void done(bool ok, const String& why = "") {
    step = IDLE;
    if (page == WRITE) { jobDone = true; jobOk = ok; jobResult = why; return; }
    have = ok;
    hint = ok ? "" : "It moved too early, keep it still";
    row = 0;
  }
  int needs() const { return ((int)jobMsg.size() + (jobMsg.size() < 255 ? 3 : 5) + 3) / 4 * 4; }  // with the wrapping

  // ---------------------------------------------------------------- the last tags
  std::vector<Tag> kept;
  bool changed = false;
  static void toJson(const Tag& t, JsonObject o) {
    o["at"] = t.at; o["uid"] = t.uid; o["what"] = t.what; o["kind"] = t.kind; o["pic"] = t.pic; o["size"] = t.cap; o["used"] = t.used; o["writable"] = t.writable;
    for (auto& r : t.recs) { JsonArray a = o["records"].add<JsonArray>(); a.add((int)r.k); a.add(r.text); if (r.extra.length()) a.add(r.extra); }
  }
  void loadKept() {
    kept.clear();
    JsonDocument d;
    if (!store::load("/nfc.json", d)) return;
    for (JsonObject o : d["tags"].as<JsonArray>()) {
      Tag t;
      t.at = o["at"] | 0u; t.uid = o["uid"] | ""; t.what = o["what"] | "Tag"; t.kind = o["kind"] | "";
      t.pic = o["pic"] | 0; t.cap = o["size"] | 0; t.used = o["used"] | 0; t.writable = o["writable"] | false; t.old = true;
      for (JsonArray a : o["records"].as<JsonArray>()) {
        int k = a[0] | (int)OTHER;
        t.recs.push_back({(Kind)constrain(k, 0, KINDS - 1), a[1] | "", a[2] | ""});
      }
      if (kept.size() < KEEP) kept.push_back(t);
    }
  }
  void saveKept() {
    JsonDocument d;
    JsonArray a = d["tags"].to<JsonArray>();
    for (auto& t : kept) toJson(t, a.add<JsonObject>());
    if (store::save("/nfc.json", d)) changed = false;
  }
  void remember(Tag t) {
    if (t.bank) return;
    t.old = true;
    while (t.recs.size() > 4) t.recs.pop_back();
    for (auto& r : t.recs) {
      if (r.text.length() > 240) {
        int end = 240;
        while (end && (r.text[end] & 0xC0) == 0x80) end--;  // not in the middle of a letter
        r.text = r.text.substring(0, end) + "..";
      }
      if (r.k == WIFI && r.extra.length()) r.extra = "*";  // passwords are not kept
      if (r.extra.length() > 500) r.extra = "";
    }
    for (size_t i = 0; i < kept.size(); i++) if (t.uid.length() && kept[i].uid == t.uid) kept.erase(kept.begin() + i--);
    kept.insert(kept.begin(), t);
    if (kept.size() > KEEP) kept.resize(KEEP);
    changed = true;
  }
  static String when(uint32_t at) {
    if (!at) return "";
    time_t t = at, now = time(nullptr);
    struct tm a, b;
    localtime_r(&t, &a);
    localtime_r(&now, &b);
    char s[20];
    if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) snprintf(s, sizeof s, "%d:%02d", a.tm_hour % 12 ? a.tm_hour % 12 : 12, a.tm_min);
    else strftime(s, sizeof s, "%b %d", &a);
    return s;
  }
  static Icon iconOf(const Tag& t) {
    return t.recs.size() ? ICON[t.recs[0].k] : t.pic == MOBILE ? Icon::Phone : t.pic == LOCKED ? Icon::Door : t.pic == CARD ? Icon::Key : Icon::Nfc;
  }
  void listKept() {
    int was = last.sel;
    last.clear();
    for (auto& t : kept) { last.add(t.recs.size() ? brief(t.recs[0]) : t.what, when(t.at)); last.setIcon(iconOf(t)); }
    last.sel = constrain(was, 0, max(0, (int)kept.size() - 1));
  }

  // ---------------------------------------------------------------- pages
  void go(Page p) {
    bool looks = p == READ || p == WRITE, looked = page == READ || page == WRITE;
    if (!looks && looked && !demo) rest();
    page = p;
    openedAt = millis();
    step = IDLE;
    armed = false;
    armAt = millis();
    hint = "";
    leds::off();
  }
  void readPage() { have = false; row = 0; uidLen = 0; go(READ); }
  void writePage() { jobDone = false; go(WRITE); }
  void ready(const Rec& r, bool empty = false) {
    job = r;
    jobEmpty = empty;
    jobMsg = empty ? message({OTHER}) : message(r);
  }
  void preview(const Rec& r, bool empty = false) { ready(r, empty); go(PREVIEW); }

  // typing: a contact asks three times, one after the other
  enum Ask { NOTHING, ASK_LINK, ASK_TEXT, ASK_PHONE, ASK_NAME, ASK_TEL, ASK_MAIL, ASKED } ask = NOTHING;
  String me[3];  // name, phone and mail for the contact card
  static String brief(const Rec& r) {  // a web address without the part that is always the same
    String s = oneLine(r.text);
    if (r.k == LINK) for (const char* p : {"https://", "http://", "www."}) if (s.startsWith(p) && s.length() > strlen(p)) s.remove(0, strlen(p));
    return s;
  }
  static String site(const Rec& r, String* rest = nullptr) {  // who a link really leads to: what stands before an @ is only decoration
    String s = oneLine(r.text);
    int from = s.indexOf("://"), to = 0;
    s.remove(0, from < 0 ? 0 : from + 3);
    while (to < (int)s.length() && !strchr("/?#\\", s[to])) to++;
    if (rest) *rest = s.substring(to);
    s.remove(to);
    s.remove(0, s.lastIndexOf('@') + 1);
    if (s.startsWith("www.")) s.remove(0, 4);
    return s;
  }
  // Typed with a knob, so "https//a.com" and "https:/a.com" are understood too
  static String fullLink(String s) {
    s.trim();
    String low = s;
    low.toLowerCase();
    for (const char* p : {"https", "http"}) {
      if (!low.startsWith(p)) continue;
      unsigned i = strlen(p), j = i;
      while (j < s.length() && strchr(":;/ ", s[j])) j++;
      if (j > i) return String(p) + "://" + s.substring(j);
    }
    int colon = s.indexOf(':'), dot = s.indexOf('.');
    return colon > 0 && (dot < 0 || dot > colon) ? s : "https://" + s;  // "tel:..." stays, "a.com:8080" is an address
  }
  void askNow() {
    Ask a = ask;
    ask = NOTHING;
    if (a == ASK_LINK) entry.open("Web address", job.k == LINK ? job.text : "", 200, [this](const String& s) { if (s.length()) preview({LINK, fullLink(s)}); });
    if (a == ASK_TEXT) entry.open("Text", job.k == TEXT ? job.text : "", 400, [this](const String& s) { if (s.length()) preview({TEXT, s}); });
    if (a == ASK_PHONE) entry.open("Phone number", job.k == PHONE ? job.text : "", 30, [this](const String& s) { if (s.length()) preview({PHONE, s}); });
    if (a == ASK_NAME) entry.open("Name (1 of 3)", me[0], 60, [this](const String& s) { me[0] = s; if (s.length()) ask = ASK_TEL; });
    if (a == ASK_TEL) entry.open("Phone (2 of 3), hold to skip", me[1], 30, [this](const String& s) { me[1] = s; ask = ASK_MAIL; });
    if (a == ASK_MAIL) entry.open("Mail (3 of 3), hold to skip", me[2], 80, [this](const String& s) { me[2] = s; ask = ASKED; });
    if (a == ASKED) {
      JsonDocument d;
      for (auto& s : me) d["me"].add(s);
      store::save("/nfcme.json", d);
      preview({PERSON, me[0], contactCard(me[0], me[1], me[2])});
    }
  }
  void compose(int i) {
    if (i == 0) {
      if (settings.user.length()) ui::toast("That is your personal login. Share it with the Extender", col::warn, 3500);
      else if (settings.ssid.length()) preview({WIFI, settings.ssid, settings.pass});
      else ui::toast("Join a network in the Wi-Fi app first", col::warn, 2500);
    }
    if (i >= 1 && i <= 4) ask = i == 1 ? ASK_LINK : i == 2 ? ASK_TEXT : i == 3 ? ASK_PHONE : ASK_NAME;
    if (i == 5) preview({OTHER, "Nothing"}, true);
  }
  void change() { compose(jobEmpty ? 5 : job.k == WIFI ? 0 : job.k == LINK ? 1 : job.k == TEXT ? 2 : job.k == PHONE ? 3 : 4); }

  void enter() override {
    page = MENU;
    have = demo = false;
    step = IDLE;
    ask = NOTHING;
    job = {TEXT};
    menu.clear();
    menu.add("Read a tag or card"); menu.setIcon(Icon::Nfc);
    menu.add("Write a sticker"); menu.setIcon(Icon::Plus);
    menu.add("Last tags"); menu.setIcon(Icon::Clock);
    pick.clear();
    pick.add("My Wi-Fi"); pick.setIcon(Icon::Wifi);
    pick.add("Web address"); pick.setIcon(Icon::Laptop);
    pick.add("Text"); pick.setIcon(Icon::Chat);
    pick.add("Phone number"); pick.setIcon(Icon::Phone);
    pick.add("Contact"); pick.setIcon(Icon::Tag);
    pick.add("Nothing", "empties the tag"); pick.setIcon(Icon::Nfc);
    loadKept();
    JsonDocument d;
    if (store::load("/nfcme.json", d)) for (int i = 0; i < 3; i++) me[i] = d["me"][i] | "";
    start();
  }
  void exit() override {
    stop();
    if (changed && !demo) saveKept();
    changed = false;
    std::vector<Tag>().swap(kept);
    Bytes().swap(area);
    Bytes().swap(out);
    Bytes().swap(jobMsg);
    tag = Tag();
    job = {TEXT};
    last.clear();
    entry = ui::TextEntry();
    for (auto& s : me) s = "";
  }
  bool keepAwake() override { return (page == READ && !have) || (page == WRITE && !jobDone); }

  void leaveDemo() {
    demo = have = false;
    job = {TEXT};
    loadKept();
    go(MENU);
  }

  void loop(const Input& in) override {
    if (entry.handle(in)) return;
    if (ask != NOTHING) { askNow(); return; }
    if (demo) { if (in.back || in.click) leaveDemo(); return; }
    if (in.back) {
      leds::off();
      if (page == MENU) goHome();
      else if (page == DETAIL) { page = READ; seenAt = millis(); }
      else if (page == READ && tag.old && have) { have = false; go(LAST); }
      else go(page == WRITE ? PREVIEW : page == PREVIEW ? PICK : MENU);
      return;
    }
    switch (page) {
      case MENU: {
        menu.setValue(2, kept.size() ? String(kept.size()) : String("none yet"));
        int c = menu.handle(in);
        if (c == 0) readPage();
        if (c == 1) go(PICK);
        if (c == 2) { listKept(); go(LAST); }
        return;
      }
      case PICK: {
        pick.setValue(0, settings.ssid.length() ? oneLine(settings.ssid) : String("none saved"));
        int c = pick.handle(in);
        if (c >= 0) compose(c);
        return;
      }
      case LAST: {
        int c = last.handle(in);
        if (in.hold && kept.size()) {
          kept.erase(kept.begin() + last.sel);
          changed = true;
          listKept();
          ui::toast("Taken off the list");
        } else if (c >= 0) { go(READ); tag = kept[c]; have = true; row = 0; }
        return;
      }
      case DETAIL:
        if (in.turn) skip = constrain(skip + in.turn, 0, max(0, lines - 6));
        return;
      case PREVIEW:
        if (in.click) writePage();
        if (in.hold) change();
        return;
      case READ:
        if (have && tag.recs.size()) {
          int was = row;
          row = constrain(row + in.turn, 0, (int)tag.recs.size() - 1);
          if (row != was) sfx::tick();
          if (in.click) { page = DETAIL; skip = lines = 0; return; }
        }
        if (have && tag.old) return;
        break;
      case WRITE:
        if (jobDone) { if (in.click) writePage(); return; }
        break;
    }
    if (!up) { if (in.click) start(); return; }
    look();
  }
  void look() {  // READ and WRITE: wait for a tag, then talk to it
    static uint32_t ringAt;
    if (millis() - ringAt > 30) {
      ringAt = millis();
      if (busyTag()) { for (int i = 0; i < LED_COUNT; i++) i <= progress() * 7.99f ? leds::set(i, 0, 200, 60) : leds::set(i, 0, 12, 4); leds::show(); }
      else if (!have) { int k = millis() / 110 % LED_COUNT; for (int i = 0; i < LED_COUNT; i++) { int d = (k - i + LED_COUNT) % LED_COUNT; leds::set(i, 0, d < 3 ? 90 >> d * 2 : 0, d < 3 ? 30 >> d * 2 : 0); } leds::show(); }
      else if (millis() - seenAt > AGAIN) leds::off();
    }
    if (busyTag()) {
      work();
      if (!busyTag()) finished();
      return;
    }
    if (!armed) {
      if ((int32_t)(millis() - armAt) < 0) return;
      armed = arm();
      if (!armed) { start(); armAt = millis() + 300; }
      return;
    }
    if (digitalRead(PIN_NFC_IRQ) == HIGH) return;
    armed = false;
    armAt = millis() + (have ? 500 : 50);
    uint8_t r[24];  // how many, number, two bytes, kind, length of the serial number, the number
    int n = answer(0x4A, r, sizeof r);
    if (n < 7 || r[0] != 1 || r[5] == 0 || r[5] > sizeof uid || n < 6 + r[5]) return;
    bool same = have && r[5] == uidLen && !memcmp(r + 6, uid, uidLen) && millis() - seenAt < AGAIN;
    seenAt = millis();
    if (same) return;
    sak = r[4];
    uidLen = r[5];
    memcpy(uid, r + 6, uidLen);
    begin();
  }
  void finished() {
    seenAt = millis();
    armAt = millis() + 500;
    noteActivity();
    if (page == READ) {
      have ? sfx::ok() : sfx::tick();
      if (!have) return;
      leds::fill565(color, 200);
      leds::show();
      remember(tag);
      report();
      return;
    }
    jobOk ? sfx::ok() : sfx::err();
    leds::fill565(jobOk ? col::good : col::bad, 200);
    leds::show();
    rest();
    JsonDocument d;
    d["event"] = "nfcwrite"; d["ok"] = jobOk; d["result"] = jobResult;
    cmd::event(d);
  }
  static void recordsTo(JsonDocument& o, const Tag& t) {
    auto one = [&](const char* type, const String& text) { JsonObject e = o["records"].add<JsonObject>(); e["type"] = type; e["text"] = text; };
    for (auto& r : t.recs) {
      one(EVENT[r.k], r.text);
      if (r.k == WIFI && r.extra.length()) one("Password", r.extra);
      if (r.k == PERSON) { String p = field(r.extra, "TEL"), m = field(r.extra, "EMAIL"); if (p.length()) one("Phone", p); if (m.length()) one("Mail", m); }
    }
    if (t.cap && t.recs.empty()) one("Empty", "Nothing written on it");
  }
  void report() {
    JsonDocument o;
    o["event"] = "nfc"; o["uid"] = tag.uid; o["kind"] = tag.kind.length() ? tag.kind : tag.what; o["what"] = tag.what;
    o["size"] = tag.cap ? String(tag.cap) + " bytes" + (tag.writable ? "" : ", locked") : String();
    if (tag.cap) o["used"] = tag.used;
    recordsTo(o, tag);
    cmd::event(o);
  }

  // ---------------------------------------------------------------- drawing
  // The device as it lies in the hand. The antenna for tags is in the end without the knob.
  void picture(TFT_eSprite& g, bool held) {
    const int cy = 73;
    auto mx = [](int x, int w = 1) { return settings.flip ? SCREEN_W - x - w : x; };
    // the tag slides to the device, waits there and goes away again
    uint32_t t = millis() % 3200;
    float k = held ? 1 : t < 900 ? t / 900.0f : t < 2500 ? 1 : 1 - (t - 2500) / 700.0f;
    k = k * k * (3 - 2 * k);
    int x = 6 + (int)(k * 58);
    uint16_t c = ui::blend(col::bg, color, 60 + (int)(k * 100));
    int left = mx(x, 58);
    g.fillRoundRect(left, cy - 19, 58, 38, 6, ui::blend(col::bg, color, 24 + (int)(k * 26)));
    g.drawRoundRect(left, cy - 19, 58, 38, 6, c);
    for (int i = 0; i < 3; i++) g.drawRoundRect(left + 6 + i * 4, cy - 13 + i * 4, 46 - i * 8, 26 - i * 8, 3, ui::blend(col::bg, color, 90));
    // the field
    for (int i = 0; i < 3; i++) {
      float f = fmodf(millis() / 1500.0f + i / 3.0f, 1);
      int r = 34 + (int)(f * 48);
      uint16_t rc = ui::blend(color, col::bg, held ? 90 : 60 + (int)(f * 190));
      if (settings.flip) g.drawArc(mx(160), cy, r, r - 2, 243, 297, rc, col::bg);
      else g.drawArc(160, cy, r, r - 2, 63, 117, rc, col::bg);
    }
    // the device
    for (int i = 0; i < 3; i++) g.fillRoundRect(mx(196 + i * 22, 5), settings.flip ? cy + 28 : cy - 40, 5, 12, 2, col::line);
    g.fillRoundRect(mx(130, 176), cy - 30, 176, 60, 30, col::panel2);
    g.drawRoundRect(mx(130, 176), cy - 30, 176, 60, 30, col::line);
    g.fillRoundRect(mx(166, 86), cy - 21, 86, 42, 4, col::bg);
    g.fillRect(mx(166, 86), cy - 21, 86, 5, ui::blend(col::bg, color, 150));
    ui::icon(g, Icon::Nfc, mx(209), cy + 3, 22, color, col::bg);
    g.fillCircle(mx(277), cy, 19, col::panel);
    g.drawCircle(mx(277), cy, 19, col::dim);
    g.fillCircle(mx(277), cy, 11, col::line);
  }
  void tagPic(TFT_eSprite& g, uint8_t pic, int x, int y) {  // 46 x 34
    uint16_t c = pic == PAY ? col::warn : pic == LOCKED ? rgb(120, 170, 255) : pic == MOBILE || pic == CARD ? rgb(196, 160, 255) : color, in = ui::blend(col::bg, c, 60);
    if (pic == STICKER) {
      g.fillCircle(x + 23, y + 17, 17, in);
      for (int r = 17; r > 5; r -= 4) g.drawCircle(x + 23, y + 17, r, c);
      g.fillCircle(x + 23, y + 17, 2, col::text);
    } else if (pic == MOBILE) {
      g.fillRoundRect(x + 12, y, 22, 35, 4, in);
      g.drawRoundRect(x + 12, y, 22, 35, 4, c);
      g.drawFastHLine(x + 19, y + 31, 8, c);
      ui::icon(g, Icon::Nfc, x + 23, y + 15, 14, c, in);
    } else {
      g.fillRoundRect(x, y + 1, 46, 32, 4, in);
      g.drawRoundRect(x, y + 1, 46, 32, 4, c);
      if (pic == PAY) { g.fillRect(x + 1, y + 7, 44, 6, c); g.fillRoundRect(x + 6, y + 18, 11, 8, 2, col::text); }
      else if (pic == LOCKED) ui::icon(g, Icon::Door, x + 23, y + 17, 20, c, in);
      else { g.fillRoundRect(x + 7, y + 11, 12, 10, 2, c); g.drawFastHLine(x + 25, y + 13, 14, c); g.drawFastHLine(x + 25, y + 18, 10, c); }
    }
  }
  static const char* note(const Tag& t) {
    if (t.bank) return "That is all this app will say about it. No card number is read, shown or kept.";
    if (t.pic == LOCKED) return "What is on it is locked with secret keys, so only its own readers can open it.";
    if (t.pic == MOBILE) return "Its number changes every time, so nobody can recognize it by that.";
    if (t.pic == CARD) return "It is there and it answers, but it tells its contents only to its own readers.";
    if (!t.cap) return "It was never prepared for contents, so there is nothing to read or write.";
    return t.writable ? "Nothing on it yet. You can fill it with 'Write a sticker'." : "Nothing on it, and it is locked for good.";
  }
  static String about(const Rec& r) {
    if (r.k == WIFI) return r.extra.length() ? "with its password" : "open, no password";
    return WORD[r.k];
  }
  void result(TFT_eSprite& g) {
    tagPic(g, tag.pic, 10, 30);
    ui::text(g, ui::fit(g, ui::ascii(tag.what), 246, 2), 66, 30, col::text, 2);
    String under = tag.kind;
    if (tag.old && tag.at) under = "Seen " + when(tag.at) + (under.length() ? ", " + under : "");
    if (tag.bank && under.isEmpty()) under = "No details, on purpose";
    ui::text(g, ui::fit(g, ui::ascii(under), 246), 66, 49, col::dim);
    int y = 74;
    if (tag.cap) {
      String s = String(tag.used) + " of " + tag.cap + " bytes used";
      if (!tag.writable) s = "Locked, " + s;
      int w = ui::textW(g, s);
      ui::text(g, s, SCREEN_W - 10, 69, tag.writable ? col::dim : col::warn, 1, ui::R);
      ui::bar(g, 10, 73, SCREEN_W - 32 - w, 9, max(0.02f, (float)tag.used / tag.cap), color);
      y = 90;
    } else if (tag.uid.length()) {
      ui::text(g, "Serial number " + tag.uid, 66, 67, col::dim);
      y = 90;
    }
    if (tag.recs.empty()) {
      g.fillRoundRect(8, y, SCREEN_W - 16, 146 - y, 5, col::panel);
      String s = note(tag);
      int n = ui::paragraph(g, s, 18, 200, 284, 0);  // only counts
      ui::paragraph(g, s, 18, y + (146 - y - n * 17) / 2, 284, 3, col::text);
      return;
    }
    int n = tag.recs.size(), from = constrain(row - 1, 0, max(0, n - 2)), w = SCREEN_W - 16 - (n > 2 ? 8 : 0);
    for (int i = from; i < min(n, from + 2); i++, y += 30) {
      const Rec& r = tag.recs[i];
      bool on = i == row;
      uint16_t b = on ? ui::blend(col::panel, color, 70) : col::panel;
      g.fillRoundRect(8, y, w, 28, 5, b);
      if (on) g.fillRoundRect(8, y, 4, 28, 2, color);
      ui::icon(g, ICON[r.k], 28, y + 14, 18, on ? color : col::dim, b);
      String side = about(r);
      int sw = ui::textW(g, side, 0);
      ui::text(g, side, 8 + w - 8, y + 11, col::dim, 0, ui::R);
      ui::text(g, ui::fit(g, r.text.length() ? brief(r) : String("(empty)"), w - 60 - sw), 46, y + 6);
    }
    if (n > 2) {
      g.fillRoundRect(SCREEN_W - 9, 90, 3, 58, 1, col::panel);
      g.fillRoundRect(SCREEN_W - 9, 90 + 58 * from / n, 3, 58 * 2 / n, 1, color);
    }
  }
  static void pair(TFT_eSprite& g, int y, const char* label, const String& value, uint16_t c = col::text) {
    ui::text(g, label, 12, y, col::dim, 0);
    ui::text(g, ui::fit(g, oneLine(value), 172), 12, y + 10, c);
  }
  void detail(TFT_eSprite& g) {
    if (row >= (int)tag.recs.size()) return;
    const Rec& r = tag.recs[row];
    String code = r.k == WIFI && r.extra == "*" ? String() : forPhone(r);
    if (code.length() && !ui::qr(g, code, 192, 27, 122)) {
      g.fillRoundRect(194, 28, 120, 120, 6, col::panel);
      ui::text(g, "Too long for", 254, 72, col::dim, 1, ui::C);
      ui::text(g, "a square code", 254, 90, col::dim, 1, ui::C);
    }
    if (r.k == WIFI) {
      pair(g, 32, "NETWORK", r.text);
      pair(g, 66, "PASSWORD", r.extra == "*" ? "not kept in this list" : r.extra.length() ? r.extra : "none, it is open", r.extra.length() > 1 ? col::text : col::dim);
      ui::text(g, "Scan it with a phone", 12, 112, col::dim);
      ui::text(g, "to join the network", 12, 129, col::dim);
    } else if (r.k == PERSON) {
      ui::text(g, ui::fit(g, oneLine(r.text), 174, 2), 12, 32, col::text, 2);
      int y = 56;
      const char* const F[][2] = {{"TEL", "PHONE"}, {"EMAIL", "MAIL"}, {"ORG", "WORKS AT"}, {"URL", "WEB"}};
      for (auto& f : F) { String v = field(r.extra, f[0]); if (v.length() && y < 125) { pair(g, y, f[1], v); y += 31; } }
    } else if (code.length()) {
      String rest, s = site(r, &rest);
      bool lead = r.k == LINK && s.length();
      if (!lead) rest = oneLine(r.text);
      if (lead) ui::text(g, ui::fit(g, s, 172, 2), 12, 32, col::text, 2);
      int y = lead ? 56 : 34, n = ui::paragraph(g, rest == "/" ? String() : rest, 12, y, 172, 4, lead ? col::dim : col::text, 0);
      if (n > 4) ui::text(g, "..", 184, y + 51, col::dim, 1, ui::R);
      ui::text(g, r.k == PHONE ? "Scan to call it" : r.k == MAIL ? "Scan to write a mail" : "Scan to open it", 12, 129, color);
    } else {
      lines = ui::paragraph(g, manyLines(r.text), 12, 36, 288, 6, col::text, skip);
      if (lines > 6) {
        g.fillRoundRect(SCREEN_W - 7, 30, 3, 116, 1, col::panel);
        g.fillRoundRect(SCREEN_W - 7, 30 + 116 * skip / lines, 3, 116 * 6 / lines, 1, color);
      }
    }
  }
  void drawPreview(TFT_eSprite& g) {
    g.fillRoundRect(8, 30, 158, 116, 6, col::panel);
    ui::icon(g, jobEmpty ? Icon::Nfc : ICON[job.k], 28, 48, 24, color, col::panel);
    ui::text(g, jobEmpty ? "Empty tag" : job.k == WIFI ? "Wi-Fi card" : WORD[job.k], 48, 40, col::dim);
    if (jobEmpty) ui::paragraph(g, "Takes off what is on the tag, so it can be used for something new.", 18, 66, 140, 4);
    else if (job.k == WIFI) {
      ui::text(g, ui::fit(g, oneLine(job.text), 140), 18, 66);
      ui::paragraph(g, job.extra.length() ? "Holds the password: who taps it can join." : "An open network, no password.", 18, 86, 140, 3, col::dim);
    } else if (job.k == PERSON) {
      ui::text(g, ui::fit(g, oneLine(job.text), 140), 18, 66);
      int y = 85;
      for (const char* f : {"TEL", "EMAIL"}) { String v = field(job.extra, f); if (v.length()) { ui::text(g, ui::fit(g, oneLine(v), 140), 18, y, col::dim); y += 18; } }
    } else ui::paragraph(g, brief(job), 18, 66, 140, 4);
    ui::text(g, "Needs " + String(needs()) + " bytes", 178, 30);
    for (int i = 0; i < 3; i++) {
      int y = 56 + i * 31;
      float f = (float)needs() / STICKERS[i].cap;
      ui::text(g, STICKERS[i].name, 178, y, col::dim);
      ui::text(g, f > 1 ? "too small" : String(max(1, (int)(f * 100))) + "% full", SCREEN_W - 10, y, f > 1 ? col::bad : col::text, 1, ui::R);
      ui::bar(g, 178, y + 18, 132, 7, f, f > 1 ? col::bad : color);
    }
  }
  void drawDone(TFT_eSprite& g) {
    uint16_t c = jobOk ? col::good : col::bad;
    g.fillCircle(160, 60, 27, ui::blend(col::bg, c, 60));
    g.drawCircle(160, 60, 27, c);
    for (int i = -1; i <= 2; i++) {
      if (jobOk) { g.drawLine(148, 60 + i, 157, 69 + i, c); g.drawLine(157, 69 + i, 173, 50 + i, c); }
      else { g.drawLine(150 + i, 50, 170 + i, 70, c); g.drawLine(170 + i, 50, 150 + i, 70, c); }
    }
    ui::text(g, jobOk ? "Done" : "Not written", 160, 94, c, 2, ui::C);
    int nl = jobResult.indexOf('\n');
    ui::text(g, nl < 0 ? jobResult : jobResult.substring(0, nl), 160, nl < 0 ? 120 : 114, col::dim, 1, ui::C);
    if (nl >= 0) ui::text(g, jobResult.substring(nl + 1), 160, 131, col::dim, 1, ui::C);
  }

  void draw(TFT_eSprite& g) override {
    if (entry.active()) { entry.draw(g, color); return; }
    const char* head = page == READ ? (have && tag.old ? "Seen before" : "Read a tag") : page == LAST ? "Last tags" : page == PICK || page == PREVIEW || page == WRITE ? "Write a sticker" : title;
    if (page == DETAIL && row < (int)tag.recs.size()) head = WORD[tag.recs[row].k];
    ui::header(g, head, color);
    if (!up && !demo && (page == READ || page == WRITE) && !(page == READ && have)) {
      ui::message(g, "The NFC chip does not answer", "Press the knob to try again.\nIf it stays like this, turn the device off and on.", col::bad);
      ui::footer(g, "", "Try again");
      return;
    }
    switch (page) {
      case MENU:
        menu.draw(g, color);
        ui::text(g, "Tags go against the end without the knob", SCREEN_W / 2, 126, col::dim, 1, ui::C);
        ui::footer(g, "Choose", "Open");
        return;
      case PICK: pick.draw(g, color); ui::footer(g, "Choose", "Pick"); return;
      case LAST:
        if (kept.empty()) {
          tagPic(g, STICKER, 137, 40);
          ui::text(g, "No tags yet", 160, 86, col::text, 2, ui::C);
          ui::text(g, "The last 12 you read are listed here.", 160, 110, col::dim, 1, ui::C);
          ui::footer(g, "", "");
        } else { last.draw(g, color); ui::footer(g, "Choose", "Open", "Back", "Take off"); }
        return;
      case PREVIEW: drawPreview(g); ui::footer(g, "", "Write it", "Back", jobEmpty || job.k == WIFI ? "" : "Change"); return;
      case DETAIL: detail(g); ui::footer(g, lines > 6 ? "Scroll" : "", ""); return;
      case READ:
        if (have) { result(g); ui::footer(g, tag.recs.size() > 1 ? "Choose" : "", tag.recs.size() ? "Open" : ""); return; }
        break;
      case WRITE:
        if (jobDone) { drawDone(g); ui::footer(g, "", jobOk ? "Write another" : "Try again"); return; }
        break;
    }
    picture(g, busyTag());
    if (busyTag()) {
      ui::text(g, page == READ ? "Reading, keep it still" : step == CHECKING ? "Checking, keep it still" : "Writing, keep it still", 160, 111, col::text, 1, ui::C);
      ui::bar(g, 60, 134, 200, 9, progress(), color);
    } else {
      String sub = page == WRITE ? (jobEmpty ? String("This empties the tag") : "Replaces what is on it: " + brief(job)) : String("Its end without the knob, flat and close");
      uint16_t c = col::dim;
      if (page == READ && hint.length()) { sub = hint; c = col::warn; }
      else if (millis() - openedAt > 15000) sub = "Nothing? Many key fobs use another system";
      ui::text(g, page == WRITE ? "Hold the sticker to the device" : "Hold a tag or card to the device", 160, 111, col::text, 1, ui::C);
      ui::text(g, ui::fit(g, sub, 300), 160, 130, c, 1, ui::C);
    }
    ui::footer(g, "", "");
  }

  // ---------------------------------------------------------------- commands
  const char* help() override {
    return "read | write link <url>|text <words>|phone <number>|contact <name>;<phone>;<mail>|wifi|clear (then hold a sticker to it) | state | last | forget [n] | test | selftest";
  }
  bool command(const String& verb, const String& args) override {
    JsonDocument d;
    if (verb == "test") {
      bool was = up;
      if (!was) start();
      d["ok"] = up;
      if (up) { d["firmware"] = chip; uint8_t b[16]; if (step == IDLE) read16(3, b); d["exchange"] = status; armed = false; }
      if (!was) stop();
      cmd::reply(d);
      return true;
    }
    if (verb == "state") {
      static const char* const PAGE[] = {"menu", "read", "detail", "last", "pick", "preview", "write"};
      bool open = isOpen(this);
      d["ok"] = true; d["open"] = open; d["chip"] = up;
      if (open) {
        d["page"] = PAGE[page];
        d["doing"] = page == WRITE ? (jobDone ? (jobOk ? "written" : "failed") : busyTag() ? "writing" : "waiting for a tag") : page != READ ? "nothing" : busyTag() ? "reading" : have ? "showing a tag" : "waiting for a tag";
        if (page == WRITE) { d["bytes"] = jobMsg.size(); if (jobDone) d["result"] = jobResult; }
        if (page == READ && have) { d["what"] = tag.what; d["kind"] = tag.kind; d["uid"] = tag.uid; d["bytes"] = tag.cap; d["used"] = tag.used; recordsTo(d, tag); }
      }
      cmd::reply(d);
      return true;
    }
    if (verb == "read" || verb == "write") {
      if (!isOpen(this)) { cmd::error("open nfc first"); return true; }
      entry = ui::TextEntry();
      ask = NOTHING;
      if (demo) leaveDemo();
      if (verb == "read") { readPage(); cmd::ok(); return true; }
      int s = args.indexOf(' ');
      String what = s < 0 ? args : args.substring(0, s), rest = s < 0 ? "" : args.substring(s + 1);
      rest.trim();
      if (what == "link" && rest.length()) ready({LINK, fullLink(rest)});
      else if (what == "text" && rest.length()) ready({TEXT, rest});
      else if (what == "phone" && rest.length()) ready({PHONE, rest});
      else if (what == "contact" && rest.length()) {
        int a = rest.indexOf(';'), b = a < 0 ? -1 : rest.indexOf(';', a + 1);
        String name = a < 0 ? rest : rest.substring(0, a), tel = a < 0 ? "" : b < 0 ? rest.substring(a + 1) : rest.substring(a + 1, b), mail = b < 0 ? "" : rest.substring(b + 1);
        ready({PERSON, name, contactCard(name, tel, mail)});
      } else if (what == "wifi" && settings.user.length()) { cmd::error("that Wi-Fi has a personal login, which does not belong on a sticker: share it with the Extender"); return true; }
      else if (what == "wifi" && settings.ssid.length()) ready({WIFI, settings.ssid, settings.pass});
      else if (what == "wifi") { cmd::error("no home Wi-Fi is saved, join one first"); return true; }
      else if (what == "clear") ready({OTHER, "Nothing"}, true);
      else { cmd::error("write link <url>, text <words>, phone <number>, contact <name>;<phone>;<mail>, wifi or clear"); return true; }
      if (needs() > STICKERS[2].cap) { cmd::error("too long: it needs " + String(needs()) + " bytes and the largest sticker holds " + String(STICKERS[2].cap)); return true; }
      writePage();
      d["ok"] = true;
      d["bytes"] = jobMsg.size();
      d["next"] = "hold a sticker to the end of the device without the knob";
      cmd::reply(d);
      return true;
    }
    if (verb == "last" || verb == "forget") {
      if (demo) leaveDemo();
      bool open = isOpen(this);
      if (!open) loadKept();
      if (verb == "forget") {
        int n = args.toInt();
        if (args.length() && (n < 1 || n > (int)kept.size())) { cmd::error("forget <1 to " + String(kept.size()) + ">, or forget alone for all"); }
        else {
          if (args.length()) kept.erase(kept.begin() + n - 1); else kept.clear();
          saveKept();
          listKept();
          cmd::ok();
        }
      } else {
        d["ok"] = true;
        JsonArray a = d["tags"].to<JsonArray>();
        for (auto& t : kept) {
          JsonDocument o;
          o["at"] = t.at; o["what"] = t.what; o["kind"] = t.kind; o["uid"] = t.uid; o["bytes"] = t.cap; o["used"] = t.used;
          recordsTo(o, t);
          if (measureJson(d) + measureJson(o) > 5500) { d["more"] = true; break; }
          a.add(o);
        }
        cmd::reply(d);
      }
      if (!open) { std::vector<Tag>().swap(kept); last.clear(); }
      return true;
    }
    if (verb == "selftest") { selftest(d); cmd::reply(d); return true; }
    if (verb == "demo") {
      if (!isOpen(this)) { cmd::error("open nfc first"); return true; }
      int n = args.toInt();
      if (n < 1 || n > 15) { cmd::error("demo 1 to 15"); return true; }
      showDemo(n);
      d["ok"] = true;
      d["pages"] = 15;
      cmd::reply(d);
      return true;
    }
    return false;
  }

  // Writes every kind of message to a tag made of memory, reads it back and tries bad tags. No radio.
  void selftest(JsonDocument& d) {
    if (demo) leaveDemo();
    Page was = page;
    Tag keepTag = tag;
    bool hadTag = have;
    Bytes mem;
    fake = &mem;
    auto blank = [&](uint8_t size) { mem.assign(16 + size * 8 + 20, 0); mem[12] = 0xE1; mem[13] = 0x10; mem[14] = size; mem[16] = 3; mem[18] = 0xFE; };
    auto run = [&](Page p, int answers = 1000) {
      page = p;
      fakeLeft = answers;
      sak = 0;
      uidLen = 7;
      memset(uid, 4, 7);
      jobDone = false;
      begin();
      for (int i = 0; i < 1000 && step != IDLE; i++) work();
    };
    int good = 0, all = 0;
    auto check = [&](const char* name, bool ok) { all++; good += ok; if (!ok) d["failed"].add(name); };
    auto trip = [&](const char* name, uint8_t size, const Rec& r) {
      blank(size);
      ready(r);
      run(WRITE);
      bool wrote = jobOk;
      run(READ);
      check(name, wrote && have && tag.recs.size() == 1 && tag.recs[0].k == r.k && tag.recs[0].text == r.text && tag.recs[0].extra == r.extra && tag.used <= tag.cap);
    };
    String longText;
    for (int i = 0; i < 390; i++) longText += (char)('a' + i % 26);
    trip("link", 0x12, {LINK, "https://www.example.com/a?b=1"});
    trip("plain link", 0x12, {LINK, "https://example.com"});
    trip("text", 0x12, {TEXT, "hello there"});
    trip("long text", 0x3E, {TEXT, longText});
    trip("wifi", 0x12, {WIFI, "My Net", "secret123"});
    trip("open wifi", 0x12, {WIFI, "Guest", ""});
    trip("phone", 0x12, {PHONE, "+1 555 0100"});
    trip("contact", 0x12, {PERSON, "Sam; Lee", contactCard("Sam; Lee", "+1 555 0100", "sam@example.com")});
    check("contact fields", tag.recs.size() == 1 && field(tag.recs[0].extra, "TEL") == "+1 555 0100" && field(tag.recs[0].extra, "EMAIL") == "sam@example.com");
    ready({OTHER, "Nothing"}, true);
    run(WRITE);
    bool emptied = jobOk;
    run(READ);
    check("empty", emptied && have && tag.recs.empty());
    blank(0x12);
    ready({TEXT, longText});
    run(WRITE);
    check("too long", !jobOk && jobResult.startsWith("Too long") && mem[17] == 0);
    ready({TEXT, "hi"});
    mem[15] = 0x0F;
    run(WRITE);
    check("locked", !jobOk && mem[17] == 0);
    blank(0x3E);
    ready({TEXT, longText});
    run(WRITE, 20);
    check("taken away while writing", !jobOk && jobResult.startsWith("It moved"));
    run(READ, 3);
    check("taken away while reading", !have);
    const uint8_t odd[] = {'a', 0xC3, 0xA9, 0xFF, 0, 0xE2, 0x82}, wide[] = {0xFE, 0xFF, 0, 'a', 0, 0xE9, 0x20, 0xAC};
    check("letters", clean(odd, sizeof odd) == "a\xC3\xA9???" && clean16(wide, sizeof wide) == "a\xC3\xA9\xE2\x82\xAC");
    // tags full of noise: nothing may crash, and what is shown must fit the tag
    bool sane = true;
    uint32_t x = 12345;
    for (int round = 0; round < 150; round++) {
      blank(0x12);
      for (size_t i = 16; i < mem.size(); i++) { x = x * 1664525 + 1013904223; mem[i] = x >> 24; }
      mem[16] = 3; mem[17] = 20 + round % 120; mem[18] = round % 2 ? 0xD1 : 0x91; mem[19] = round % 3 ? 1 : 24; mem[20] = 5 + round % 90; mem[21] = "UTSx"[round % 4];
      if (round % 7 == 0) mem[17] = 255;
      run(READ);
      sane = sane && have && tag.used <= tag.cap;
      for (auto& r : tag.recs) sane = sane && r.text.length() < 200;
      if (round % 25 == 0) yield();
    }
    check("noise", sane);
    fake = nullptr;
    d["ok"] = good == all;
    d["passed"] = good;
    d["of"] = all;
    tag = keepTag;
    have = hadTag;
    jobDone = false;
    ready({TEXT, ""});
    go(was == WRITE || was == PREVIEW ? MENU : was);
  }

  void showDemo(int n) {
    if (!demo) { if (changed) saveKept(); changed = false; go(MENU); }  // the made-up tags must never reach the file
    demo = true;
    entry = ui::TextEntry();
    ask = NOTHING;
    jobDone = have = false;
    row = skip = lines = 0;
    step = IDLE;
    Tag s;
    s.uid = "04:A2:3B:52:C1:6E:80"; s.what = "NFC sticker"; s.kind = "NTAG213"; s.pic = STICKER; s.cap = 144; s.used = 31; s.writable = true;
    s.recs = {{LINK, "https://www.example.com/menu"}};
    Tag wifi = s, person = s, bank, door, phone, note = s;
    wifi.kind = "NTAG215"; wifi.cap = 496; wifi.used = 118;
    wifi.recs = {{WIFI, "Guest", "sunny-day-42"}, {TEXT, "Welcome! Tap to join our Wi-Fi."}, {LINK, "https://www.example.com"}};
    person.used = 121;
    person.recs = {{PERSON, "Sam Lee", contactCard("Sam Lee", "+1 555 0100", "sam@example.com")}};
    bank.what = "Bank card"; bank.pic = PAY; bank.bank = true;
    door.what = "Door, hotel or bus card"; door.kind = "MIFARE Classic, 1 KB"; door.pic = LOCKED; door.uid = "5A:10:C3:7F";
    phone.what = "Phone, watch or ID card"; phone.kind = "Shows a made-up number each time"; phone.pic = MOBILE; phone.uid = "08:1D:77:F2";
    note.recs = {{TEXT, "Shelf 3, box 12: winter clothes, two pairs of ski boots, the blue tent and the good sleeping bags. Packed in May."}};
    Rec link{LINK, "https://www.example.com/menu"};
    kept.clear();
    switch (n) {
      case 1: page = READ; openedAt = millis(); hint = ""; break;
      case 2: page = READ; step = READING; goal = 144; at = 80; break;
      case 3: page = READ; have = true; tag = s; break;
      case 4: page = READ; have = true; tag = wifi; row = 1; break;
      case 5: page = DETAIL; have = true; tag = s; break;
      case 6: page = DETAIL; have = true; tag = wifi; break;
      case 7: page = DETAIL; have = true; tag = person; break;
      case 8: page = DETAIL; have = true; tag = note; break;
      case 9: page = READ; have = true; tag = bank; break;
      case 10: page = READ; have = true; tag = door; break;
      case 11: {
        uint32_t now = net::timeValid() ? time(nullptr) : 0;
        int i = 0;
        for (Tag t : {s, wifi, person, door, phone, note}) { t.at = now ? now - i * 5000 : 0; t.old = true; kept.push_back(t); i++; }
        listKept();
        last.sel = 1;
        page = LAST;
        break;
      }
      case 12: ready(link); page = PREVIEW; break;
      case 13: ready(link); page = WRITE; openedAt = millis(); break;
      case 14: ready(link); page = WRITE; step = WRITING; goal = 100; at = 60; break;
      case 15: ready(link); page = WRITE; jobDone = jobOk = true; jobResult = "Written and checked."; break;
    }
  }
};
}  // namespace
App* nfcApp() { static NfcApp a; return &a; }
