#pragma once
// Plays an internet radio stream (MP3 or AAC) through the speaker. Everything here is called from the main loop.
// Two tasks do the work: one reads the network into a big buffer, one decodes it and feeds the speaker.
#include "core.h"

namespace player {
enum State : uint8_t { OFF, CONNECTING, BUFFERING, PLAYING, RETRYING, NO_WIFI, FAILED };

struct Info {
  State state = OFF;
  String title;              // what the station says is on, "" if it says nothing. Plain ASCII
  String name;               // the station's own name for itself, may be ""
  String error;              // why it FAILED, or what went wrong before RETRYING
  const char* codec = "";    // "MP3", "AAC", "AAC+", "AAC+ v2"
  int kbps = 0, rate = 0, channels = 0;
  bool secure = false, ad = false;
  float ahead = 0;           // seconds of sound waiting in the buffer
  float ready01 = 0;         // 0..1 on the way to starting
  uint32_t bytes = 0;        // since play()
  uint32_t played = 0;       // seconds of sound since play()
  uint32_t dropouts = 0;     // times the sound stopped because the buffer was empty
  uint32_t starved = 0;      // times the speaker ran dry although there was data (too slow)
  uint32_t reconnects = 0;
  uint32_t startMs = 0;      // from play() to the first sound
  uint32_t worstMs = 0;      // longest pause between two writes to the speaker
  float load = 0;            // share of one processor core the decoder needs
  int stackNet = 0, stackDec = 0;  // smallest free stack seen, bytes
};

void play(const String& url);  // stops what is playing. Returns at once
void stop();                   // returns at once, the speaker is free a moment later
void end();                    // stop, wait until it is really over, and give everything back
void poll();                   // call every pass
void level(float v01);         // turns the music down below the volume setting, for a slow fade. 1 = normal
bool active();                 // play() was called and it has not failed or been stopped
State state();
Info info();
bool spectrum(float* out, int bands);  // 0..1 for each band, for the sound you hear right now. false = silence
String plain(const char* s);           // any text from outside to plain ASCII: e for é, & for &amp;
}  // namespace player
