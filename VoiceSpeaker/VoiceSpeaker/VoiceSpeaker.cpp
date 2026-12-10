#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <driver/i2s_std.h>
#include <esp_heap_caps.h>
#include <initializer_list>

constexpr int Width=480, Height=320, Rate=16000;
constexpr int MaxCaptureSeconds=30, MaxSamples=MaxCaptureSeconds*Rate;
constexpr uint32_t CaptureWatchdogMs=MaxCaptureSeconds*1000u+500;
constexpr int Amp = 1, Backlight = 45, Led = 42, Touch = 0x38, Codec = 0x18;
enum State { Idle, Listen, Prefill, Answer, Speak };
constexpr int MicX=62, MicY=133, MicRadius=47;
struct Color { uint8_t r, g, b; };
const Color colors[] = {{0,5,20}, {0,20,2}, {24,10,0}, {18,0,20}, {0,20,24}};
State state = Idle;
bool audioOk, touchOk, touching, audioPage, musicPage, modelPage;
i2s_chan_handle_t tx, rx;
int16_t *recording,*spareRecording;
struct VoiceJob { const int16_t *pcm; int count; };
VoiceJob voiceJob;
bool queuedCapture;
int samples;
uint32_t modeStart, lastTouch;
bool diagnosticCapture;
int16_t stereo[512];
char line[48];
size_t lineLen;
SPISettings settings(40000000, MSBFIRST, SPI_MODE0);

void lcdCmd(uint8_t code, std::initializer_list<uint8_t> data = {}) {
  digitalWrite(46, LOW);
  SPI.transfer(code);
  if (!data.size()) return;
  digitalWrite(46, HIGH);
  SPI.writeBytes(data.begin(), data.size());
}

void lcdSelect() {
  SPI.beginTransaction(settings);
  digitalWrite(10, LOW);
}

void lcdRelease() {
  digitalWrite(10, HIGH);
  SPI.endTransaction();
}

uint8_t readLcdRegister(uint8_t command) {
  SPI.beginTransaction(SPISettings(1000000,MSBFIRST,SPI_MODE0));
  digitalWrite(10,LOW);
  lcdCmd(command);
  digitalWrite(46,HIGH);
  SPI.transfer(0);  // Dummy byte before register data.
  const uint8_t value=SPI.transfer(0);
  lcdRelease();
  return value;
}

void initLcd() {
  pinMode(10, OUTPUT);
  digitalWrite(10, HIGH);
  pinMode(46, OUTPUT);
  pinMode(Backlight, OUTPUT);
  digitalWrite(Backlight, LOW);
  SPI.begin(12, 13, 11, 10);
  lcdSelect();
  lcdCmd(0x01);
  lcdRelease();
  delay(150);
  lcdSelect();
  lcdCmd(0x11);
  lcdRelease();
  delay(120);
  lcdSelect();
  lcdCmd(0xf0, {0xc3}); lcdCmd(0xf0, {0x96});
  lcdCmd(0x36, {0x28});  // BGR + MV: clockwise landscape.
  lcdCmd(0x3a, {0x05});  // RGB565 for the MCU interface.
  lcdCmd(0xb0, {0x80});
  lcdCmd(0xb6, {0, 2}); lcdCmd(0xb5, {2, 3, 0, 4}); lcdCmd(0xb1, {0x80, 0x10});
  lcdCmd(0xb4, {0}); lcdCmd(0xb7, {0xc6}); lcdCmd(0xc5, {0x1c}); lcdCmd(0xe4, {0x31});
  lcdCmd(0xe8, {0x40,0x8a,0,0,0x29,0x19,0xa5,0x33}); lcdCmd(0xc2, {0xa7});
  lcdCmd(0xe0, {0xf0,9,0x13,0x12,0x12,0x2b,0x3c,0x44,0x4b,0x1b,0x18,0x17,0x1d,0x21});
  lcdCmd(0xe1, {0xf0,9,0x13,0x0c,0x0d,0x27,0x3b,0x44,0x4d,0x0b,0x17,0x17,0x1d,0x21});
  lcdCmd(0x21); lcdCmd(0xf0, {0x3c}); lcdCmd(0xf0, {0x69});
  lcdCmd(0x13); lcdCmd(0x29);
  lcdRelease();
}

uint16_t wireColor(int r, int g, int b) {
  return __builtin_bswap16((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
}

bool micIcon(int x, int y) {
  const int cap = constrain(y, -31, 0);
  const bool body = x*x + (y-cap)*(y-cap) <= 16*16;
  const int d = x*x + y*y;
  const bool cradle = y >= 0 && d >= 24*24 && d <= 30*30;
  return body || cradle || (abs(x) <= 3 && y >= 27 && y <= 44)
      || (abs(x) <= 18 && abs(y-44) <= 3);
}

extern bool useAgent;
enum class ModelAvailability { Ready, Busy, Offline };
ModelAvailability remoteModelAvailability=ModelAvailability::Offline;

ModelAvailability modelMicStatus() {
  if (useAgent || state==Listen || state==Speak) return ModelAvailability::Ready;
  if (remoteModelAvailability==ModelAvailability::Offline) return ModelAvailability::Offline;
  return state==Prefill || state==Answer ? ModelAvailability::Busy : remoteModelAvailability;
}

bool modelBlocksMic() {
  return modelMicStatus()!=ModelAvailability::Ready;
}

void paint(bool full) {
  constexpr int X = MicX, Y = MicY;
  const Color c = colors[state];
  const uint16_t background = wireColor(12,16,24), ink = wireColor(238,245,255);
  const ModelAvailability availability=modelMicStatus();
  const bool blocked=availability!=ModelAvailability::Ready;
  const uint16_t button=availability==ModelAvailability::Offline?wireColor(106,33,45):
    blocked?wireColor(106,54,30):wireColor(12+7*c.r,20+6*c.g,34+6*c.b);
  const int top=full?0:Y-MicRadius, bottom=full?Height-1:Y+MicRadius;
  const int left=full?0:X-MicRadius, right=full?Width-1:X+MicRadius;
  uint16_t row[Width];
  lcdSelect();
  lcdCmd(0x2a, {uint8_t(left>>8),uint8_t(left),uint8_t(right>>8),uint8_t(right)});
  lcdCmd(0x2b, {uint8_t(top>>8),uint8_t(top),uint8_t(bottom>>8),uint8_t(bottom)});
  lcdCmd(0x2c);
  digitalWrite(46, HIGH);
  for (int y=top; y<=bottom; ++y) {
    for (int x=left; x<=right; ++x) {
      const int dx=x-X, dy=y-Y;
      const bool unavailable=abs(dx)<=17 && abs(dy)<=17 &&
        (abs(dx-dy)<=2 || abs(dx+dy)<=2);
      const bool icon=blocked?unavailable:
        state==Listen ? abs(dx)<=15 && abs(dy)<=15 : micIcon(dx*2,dy*2);
      row[x-left]=icon?ink:dx*dx+dy*dy<=MicRadius*MicRadius?button:background;
    }
    SPI.writeBytes(reinterpret_cast<uint8_t *>(row),(right-left+1)*2);
  }
  lcdRelease();
}

#include "voice_net.h"
#include "wifi_ui.h"
#include "music_ui.h"
#include "model_status_ui.h"

void updateLed(State value) {
  const Color c = colors[value];
  const int peak = max(c.r, max(c.g, c.b));
  neopixelWrite(Led, c.r * 255 / peak, c.g * 255 / peak, c.b * 255 / peak);
}

void setState(State value) {
  state = value;
  modeStart = millis();
  updateLed(value);
  if (!setupPage && !audioPage && !menuPage && !chatPage && !musicPage && !modelPage) { paint(false); paintHomeStatus(); paintReplayButton(); }
}

bool i2cRead(int address, uint8_t reg, uint8_t *data, size_t count) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission(false)) return false;
  if (Wire.requestFrom(uint8_t(address), count) != count) return false;
  for (size_t i=0; i<count; ++i) data[i] = Wire.read();
  return true;
}

#include "audio_ui.h"
#include "recorder.h"

bool initAudio() {
  i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  channel.auto_clear = true;
  channel.dma_desc_num=12;
  channel.dma_frame_num=CaptureBlockFrames;
  if (i2s_new_channel(&channel,&tx,&rx) != ESP_OK) return false;
  i2s_std_config_t config = {};
  config.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(Rate);
  config.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  config.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,I2S_SLOT_MODE_STEREO);
  config.gpio_cfg.mclk=GPIO_NUM_4; config.gpio_cfg.bclk=GPIO_NUM_5; config.gpio_cfg.ws=GPIO_NUM_7;
  config.gpio_cfg.din=GPIO_NUM_6; config.gpio_cfg.dout=GPIO_NUM_8;
  if (i2s_channel_init_std_mode(tx,&config) != ESP_OK || i2s_channel_init_std_mode(rx,&config) != ESP_OK
      || i2s_channel_enable(tx) != ESP_OK) return false;
  const uint8_t regs[][2] = {
    {0x00,0x1f},{0x00,0x00},{0x00,0x80},{0x01,0x3f},{0x02,0x00},{0x03,0x10},{0x04,0x10},
    {0x05,0x00},{0x06,0x03},{0x07,0x00},{0x08,0xff},{0x09,0x0c},{0x0a,0x0c},
    {0x0d,0x01},{0x0e,0x02},{0x12,0x00},{0x13,0x10},
    {0x14,0x1a},{0x17,0xc8},{0x1c,0x6a},
    {0x32,0x9a},{0x37,0x08},{0x44,0x10}
  };
  for (const auto &reg : regs) {
    Wire.beginTransmission(Codec);
    Wire.write(reg, 2);
    if (Wire.endTransmission()) return false;
    if (reg[0]==0 && reg[1]==0x1f) delay(20);
  }
  return true;
}

void startCapture(bool diagnostic=false,bool autoEnd=true) {
  if ((!diagnostic && modelBlocksMic()) || state==Listen || !audioOk || !recording || audioPage || musicPage || modelPage || queuedCapture) return;
  if (diagnostic && voiceBusy.load()) return;
  if (!diagnostic && WiFi.status() != WL_CONNECTED) { openSettings(); return; }
  const uint32_t requested=micros();
  const bool interrupt=voiceBusy.load();
  if (interrupt) {
    if (!spareRecording) return;
    if (recording==voiceJob.pcm) {
      auto *previous=recording;
      recording=spareRecording;
      spareRecording=previous;
    }
    cancelRequested.store(true);
    digitalWrite(Amp,HIGH);
  }
  diagnosticCapture=diagnostic;
  samples=0;
  voiceNotice.store(0);
  if (!beginRecording(recording,requested,autoEnd)) {
    if (interrupt) cancelTransport();
    Serial.println("ERROR RX");
    setState(Idle);
    return;
  }
  setState(Listen);
  Serial.println("LISTEN");
  if (interrupt) cancelTransport();
}

void submitCapture() {
  queuedCapture=false;
  voiceJob={recording,samples};
  voiceNotice.store(0);
  cancelRequested.store(false);
  voiceBusy.store(true);
  if (xTaskCreatePinnedToCore(voiceTask,"voice",12288,&voiceJob,2,nullptr,0)!=pdPASS) {
    voiceBusy.store(false);
    setState(Idle);
    Serial.println("ERROR TASK");
  }
}

void stopCapture() {
  const auto stats=endRecording();
  samples=stats.count;
  int peak=0;
  int64_t energy=0;
  for (int i=0;i<samples;++i) {
    const int sample=recording[i];
    peak=max(peak,abs(sample));
    energy+=int64_t(sample)*sample;
  }
  const double rms=samples?sqrt(double(energy)/samples):0.0;
  Serial.printf("MIC samples=%d peak=%d rms=%.1f first_us=%u capture_us=%u gap_us=%u overrun=%u errors=%u speech_frames=%d last_speech_ms=%d\n",
    samples,peak,rms,unsigned(stats.firstUs),unsigned(stats.captureUs),unsigned(stats.maxGapUs),
    unsigned(stats.overruns),stats.errors,stats.speechFrames,stats.lastSpeechMs);
  if (stats.pause) Serial.println("ENDPOINT PAUSE");
  else if (samples==MaxSamples) Serial.println("ENDPOINT LIMIT");
  if (diagnosticCapture || samples<Rate/5 || WiFi.status()!=WL_CONNECTED) { setState(Idle); return; }
  if (peak<12 || rms<2) { voiceNotice.store(1); setState(Idle); Serial.println("NO SPEECH"); return; }
  const int gain=max(1,min(16,19000/peak));
  for (int i=0;i<samples;++i) recording[i]*=gain;
  setState(Prefill);
  if (voiceBusy.load()) queuedCapture=true;
  else submitCapture();
}

void cancelVoice() {
  if (state==Listen) {
    endRecording();
    samples=0;
    voiceNotice.store(3);
    Serial.println("CANCELLED RECORDING");
    setState(Idle);
  } else if (queuedCapture) {
    queuedCapture=false;
    samples=0;
    voiceNotice.store(3);
    setState(Idle);
  } else if (voiceBusy.load()) {
    cancelTransport();
    digitalWrite(Amp,HIGH);
    if (!setupPage && !audioPage && !menuPage && !chatPage && !musicPage && !modelPage) paintHomeStatus();
  }
}

void startReplay() {
  if (state!=Idle || voiceBusy.load() || !audioOk || !replayAvailable.load()) return;
  if (!replayPcm && WiFi.status()!=WL_CONNECTED) return;
  voiceNotice.store(0);
  cancelRequested.store(false);
  voiceBusy.store(true);
  setState(Speak);
  if (xTaskCreatePinnedToCore(replayTask,"replay",12288,nullptr,2,nullptr,0)!=pdPASS) {
    voiceBusy.store(false);
    voiceNotice.store(2);
    setState(Idle);
  }
}

// USB diagnostics can feed a held arrow through the same touch dispatcher.
uint32_t musicTestSince=0;
int musicTestDuration=0,musicTestX=0;

void pollTouch() {
  const uint32_t now=millis();
  if (now-lastTouch < 30) return;
  lastTouch=now;
  bool down;
  int x=0,y=0;
  if (musicPage && musicTestDuration) {
    down=now-musicTestSince<uint32_t(musicTestDuration);
    x=musicTestX;
    y=300;
    if (!down) musicTestDuration=0;
  } else {
    uint8_t data[5];
    if (!i2cRead(Touch,2,data,sizeof(data))) return;
    const int nativeX=((data[1]&15)<<8)|data[2], nativeY=((data[3]&15)<<8)|data[4];
    down=(data[0]&15) && data[1]>>6!=1 && nativeX<Height && nativeY<Width;
    x=nativeY;
    y=Height-1-nativeX;
  }
  const bool pressed=down && !touching;
  trackMusicScroll(musicPage && down,musicPage && pressed,x,y,now);
  if (pressed) {
    if (modelPage) touchModelStatus(x,y);
    else if (musicPage) touchMusic(x,y);
    else if (audioPage) audioTouch(x,y);
    else if (setupPage) settingsTouch(x,y);
    else if (chatPage) chatTouch(x,y);
    else if (menuPage) {
      if (y<49 && x>=Width-84) showHome();
      else if (x>=28 && x<Width-28 && y>=70 && y<126 && state==Idle) openSettings();
      else if (x>=28 && x<Width-28 && y>=138 && y<194 && audioOk) showAudio();
      else if (x>=28 && x<Width-28 && y>=206 && y<262 && state==Idle && !voiceBusy.load()) showChat();
    }
    else if (state==Idle && !voiceBusy.load() && y<49 && x>=260 && x<320) showMusic();
    else if (state!=Listen && x>=ModelShortcutX && x<ModelShortcutX+ModelShortcutW &&
             y>=ModelShortcutY && y<ModelShortcutY+ModelShortcutH) showModelStatus();
    else if (state!=Idle && y<49 && x>=Width-103 && x<Width-55) cancelVoice();
    else if ((state==Idle || state==Speak) && y<49 && x>=Width-55) showMenu();
    else if (x>=ReplayX && x<ReplayX+ReplayWidth && y>=ReplayY && y<ReplayY+ReplayHeight) startReplay();
    else if (y>=228 && y<261 && x>=Width-118) scrollDialogue(x>=Width-62?1:-1);
    else if (abs(x-MicX)<=MicRadius && abs(y-MicY)<=MicRadius) {
      if (state==Listen) stopCapture();
      else startCapture();
    }
  }
  touching = down;
}

// USB-only diagnostic. Feed a known 16 kHz PCM stream to the same detector.
void testVoicePause(int frames) {
  if (state!=Idle || voiceBusy.load() || frames<1 || frames>1500) return;
  VoicePause endpoint(true);
  if (!endpoint.available()) { Serial.println("VAD UNAVAILABLE"); return; }
  int16_t block[VoicePause::FrameSamples];
  int stoppedAt=0;
  Serial.println("VAD READY");
  for (int i=1;i<=frames;++i) {
    if (Serial.readBytes(reinterpret_cast<char *>(block),sizeof(block))!=sizeof(block)) {
      Serial.println("VAD INCOMPLETE");
      return;
    }
    if (!stoppedAt && endpoint.push(block,VoicePause::FrameSamples)) stoppedAt=i*VoicePause::FrameMs;
    Serial.println("VAD FRAME");
  }
  Serial.printf("VAD RESULT stop_ms=%d last_speech_ms=%d speech_frames=%d\n",
    stoppedAt,endpoint.lastSpeechMs(),endpoint.speechFrames());
}

void command(const char *cmd) {
  if (!strcmp(cmd,"PING")) Serial.printf("READY audio=%d touch=%d psram=%u wifi=%d\n",audioOk,touchOk,ESP.getPsramSize(),WiFi.status()==WL_CONNECTED);
  else if (!strcmp(cmd,"WIFI STATUS")) Serial.printf("WIFI BADGE %s\n",wifiBadgeLabel(wifiBadge()));
  else if (!strcmp(cmd,"WIFI DROP") && WiFi.status()==WL_CONNECTED &&
           !connecting && !savedWifiSsid.isEmpty() && state==Idle && !voiceBusy.load()) {
    WiFi.disconnect(false);
    Serial.println("WIFI TEST DROP");
  }
  else if (!strcmp(cmd,"START") && !setupPage) startCapture();
  else if (!strcmp(cmd,"MIC")) startCapture(true,false);
  else if (!strcmp(cmd,"MIC AUTO")) startCapture(true,true);
  else if (!strncmp(cmd,"VADTEST ",8)) testVoicePause(atoi(cmd+8));
  else if (!strcmp(cmd,"MODEL OCCUPANCY")) Serial.printf("MODEL OCCUPANCY state=%s blocked=%d\n",
    modelMicStatus()==ModelAvailability::Offline?"OFFLINE":modelBlocksMic()?"BUSY":"READY",modelBlocksMic());
  else if (!strcmp(cmd,"MODEL SCREEN") && state==Idle && !voiceBusy.load() && !audioPage && !setupPage && !musicPage && !menuPage && !chatPage && !modelPage) showModelStatus();
  else if (!strcmp(cmd,"MODEL STATUS")) Serial.printf("MODEL STATUS %s | %s | %s | %s\n",modelLines[0].c_str(),modelLines[3].c_str(),modelLines[8].c_str(),modelLines[17].c_str());
  else if (!strcmp(cmd,"HOME") && modelPage) showHome();
  else if (!strcmp(cmd,"MUSIC") && state==Idle && !voiceBusy.load() && !audioPage && !setupPage && !menuPage && !chatPage && !modelPage) showMusic();
  else if (!strcmp(cmd,"MUSIC HEAP")) Serial.printf("MUSIC HEAP free=%u min=%u\n",ESP.getFreeHeap(),ESP.getMinFreeHeap());
  else if (!strncmp(cmd,"MUSIC HOLD ",11) && musicPage) {
    int x,duration;
    if (sscanf(cmd+11,"%d %d",&x,&duration)==2 && musicScrollDirection(x,300) &&
        duration>0 && duration<=8000 && !touching) {
      musicTestX=x;
      musicTestDuration=duration;
      musicTestSince=millis();
    }
  }
  else if (!strncmp(cmd,"MUSIC TAP ",10) && musicPage) {
    int x,y;
    if (sscanf(cmd+10,"%d %d",&x,&y)==2 && x>=0 && x<Width && y>=0 && y<Height) touchMusic(x,y);
  }
  else if (!strcmp(cmd,"MUSIC STATUS")) Serial.printf("MUSIC tracks=%d index=%d paused=%d offset=%d volume=%d pending=%d error=%s\n",
    currentMusic.total,currentMusic.index,currentMusic.paused,currentMusic.offset,currentMusic.volume,musicQueueCount+musicCommandInFlight,
    musicCommandError.isEmpty()?currentMusic.error.c_str():musicCommandError.c_str());
  else if (!strcmp(cmd,"HOME") && musicPage) showHome();
  else if (!strcmp(cmd,"AUDIO")) logAudioSettings();
  else if (!strcmp(cmd,"METER") && !setupPage && !audioPage && !musicPage && state==Idle) showAudio();
  else if (!strcmp(cmd,"HOME") && audioPage) closeAudio();
  else if (!strcmp(cmd,"CANCEL")) cancelVoice();
  else if (!strcmp(cmd,"REPLAY")) startReplay();
  else if (!strcmp(cmd,"BACKEND")) Serial.printf("BACKEND %s paired=%d\n",useAgent?"AGENT":"MODEL",!agentKey.isEmpty());
  else if ((!strcmp(cmd,"USE AGENT") || !strcmp(cmd,"USE MODEL")) && state==Idle && !voiceBusy.load()) {
    saveRequestType(!strcmp(cmd,"USE AGENT"));
    if (!setupPage && !audioPage && !menuPage && !chatPage && !musicPage && !modelPage) { paint(false); paintHomeStatus(); }
    Serial.printf("BACKEND %s\n",useAgent?"AGENT":"MODEL");
  }
  else if (!strncmp(cmd,"AGENTKEY ",9) && strlen(cmd+9)==32 && strspn(cmd+9,"0123456789abcdef")==32
           && state==Idle && !voiceBusy.load()) {
    agentKey=cmd+9;
    chatPrefs.putString("agent_key",agentKey);
    Serial.println("AGENT PAIRED");
  }
  else if (!strcmp(cmd,"CONTEXT") && !voiceBusy.load())
    Serial.printf("CONTEXT mode=%s turns=%u\n",continueChat?"chat":"single",historyCount);
  else if (!strcmp(cmd,"MODE CHAT") && state==Idle && !voiceBusy.load()) {
    saveChatMode(true);
    Serial.println("MODE CHAT");
  }
  else if (!strcmp(cmd,"MODE SINGLE") && state==Idle && !voiceBusy.load()) {
    saveChatMode(false);
    Serial.println("MODE SINGLE");
  }
  else if (!strcmp(cmd,"NEW CHAT") && state==Idle && !voiceBusy.load()) {
    resetChat();
    Serial.println("NEW CHAT");
  }
  else if (!strcmp(cmd,"LCD")) {
    const uint8_t orientation=readLcdRegister(0x0b), format=readLcdRegister(0x0c);
    Serial.printf("LCD %dx%d madctl=%02x colmod=%02x\n",Width,Height,orientation,format);
  }
  else if (!strcmp(cmd,"TIMINGS")) {
    if (state==Listen) Serial.printf("REC %u ms\n",unsigned(millis()-modeStart));
    logTimings();
  }
  else if (!strcmp(cmd,"UI")) Serial.printf("UI %dx%d question=%u answer=%u lines=%d\n",Width,Height,
      unsigned(screenQuestion.length()),unsigned(screenAnswer.length()),dialogueLines);
  else if (!strncmp(cmd,"VOL ",4) && audioOk) {
    setSpeakerLevel(atoi(cmd+4),true);
    if (audioPage) paintAudioValues();
    logAudioSettings();
  }
  else if (!strncmp(cmd,"GAIN ",5) && audioOk) {
    setMicGain(atoi(cmd+5),true);
    if (audioPage) paintAudioValues();
    logAudioSettings();
  }
  else if (!strcmp(cmd,"TEST") && state==Idle && WiFi.status()==WL_CONNECTED && !voiceBusy.exchange(true)) {
    voiceNotice.store(0);
    cancelRequested.store(false);
    setState(Prefill);
    if (xTaskCreatePinnedToCore(voiceTask,"voice",12288,nullptr,2,nullptr,0)!=pdPASS) {
      voiceBusy.store(false);
      setState(Idle);
    }
  }
  else if (!strcmp(cmd,"STOP") && state==Listen) stopCapture();
  else if (!strcmp(cmd,"NET")) Serial.printf("NET connected=%d ip=%s uptime_ms=%u reset=%d\n",WiFi.status()==WL_CONNECTED,WiFi.localIP().toString().c_str(),unsigned(millis()),int(esp_reset_reason()));
}

void setup() {
  Serial.begin(115200);
  Serial.setTimeout(300);
  dialogueMutex=xSemaphoreCreateMutex();
  socketGuard=xSemaphoreCreateMutex();
  pinMode(Amp,OUTPUT);
  digitalWrite(Amp,HIGH);
  Wire.begin(16,15,400000);
  pinMode(18,OUTPUT);
  digitalWrite(18,LOW);
  delay(10);
  digitalWrite(18,HIGH);
  delay(60);
  uint8_t data;
  touchOk=i2cRead(Touch,2,&data,1);
  recording=static_cast<int16_t *>(heap_caps_malloc(MaxSamples*sizeof(int16_t),MALLOC_CAP_SPIRAM));
  spareRecording=static_cast<int16_t *>(heap_caps_malloc(MaxSamples*sizeof(int16_t),MALLOC_CAP_SPIRAM));
  audioOk=initAudio() && initRecorder();
  initAudioSettings();
  initLcd();
  updateLed(Idle);
  initWifi();
  digitalWrite(Backlight,HIGH);
  command("PING");
}

void loop() {
  pollWifi();
  pollDialogue();
  pollMusic();
  pollModelStatus();
  static uint32_t timingPaintAt=0;
  if (millis()-timingPaintAt>=180) {
    timingPaintAt=millis();
    paintTimings();
  }
  const int change=requestedState.exchange(-1);
  if (change>=0 && state!=Listen && !queuedCapture) setState(State(change));
  if (queuedCapture && !voiceBusy.load()) submitCapture();
  while (Serial.available()) {
    const int c=Serial.read();
    if (c=='\n') { line[lineLen]=0; command(line); lineLen=0; }
    else if (c>=32 && c<127 && lineLen<sizeof(line)-1) line[lineLen++]=c;
  }
  pollTouch();
  pollMeter();
  if (state==Listen && (!recordingActive.load() || millis()-modeStart>=CaptureWatchdogMs)) stopCapture();
  delay(1);
}
