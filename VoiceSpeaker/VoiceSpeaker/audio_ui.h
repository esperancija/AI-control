#pragma once

Preferences audioPrefs;
bool meterRunning;
int speakerLevel=80, micGain=18;
float meterDb=-90;
uint32_t meterAt;
int meterPeak;

bool writeCodec(uint8_t reg,uint8_t value) {
  Wire.beginTransmission(Codec);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission()==0;
}

bool setSpeakerLevel(int level,bool save) {
  level=constrain(level,0,100);
  // 80% is unity; 100% is +8 dB, compared with -18.5 dB in the original build.
  const uint8_t reg=level==0 ? 0 : 127+(level*80)/100;
  if (!writeCodec(0x32,reg)) return false;
  speakerLevel=level;
  if (save) audioPrefs.putUChar("speaker",level);
  return true;
}

bool setMicGain(int db,bool save) {
  db=constrain(db,-12,32);
  if (!writeCodec(0x17,191+db*2)) return false;
  micGain=db;
  if (save) audioPrefs.putChar("mic",db);
  return true;
}

void initAudioSettings() {
  audioPrefs.begin("voice-audio",false);
  if (!audioOk) return;
  setSpeakerLevel(audioPrefs.getUChar("speaker",80),false);
  setMicGain(audioPrefs.getChar("mic",18),false);
}

void paintAudioValues() {
  key(16,77,64,43,"-");
  key(250,77,64,43,"+");
  key(90,77,150,43,String(speakerLevel)+" %",true);
  key(16,162,64,43,"-");
  key(250,162,64,43,"+");
  key(90,162,150,43,String(micGain)+" dB",true);
}

void paintMeter() {
  rectangle(16,244,288,23,keyBg(false));
  const int width=constrain(int((meterDb+60)*4.8f),0,288);
  if (width) rectangle(16,244,width,23,meterDb>=-2?wireColor(248,70,85):wireColor(29,214,158));
  rectangle(16,274,288,25,bg());
  const String value=meterDb<=-89 ? String("< -89 dBFS") : String(meterDb,1)+" dBFS";
  label(16,278,value,fg(),bg());
}

void showAudio() {
  menuPage=false;
  audioPage=true;
  meterDb=-90;
  meterPeak=0;
  meterAt=millis();
  rectangle(0,0,Width,Height,bg());
  label(16,17,"AUDIO",fg(),bg());
  key(Width-76,8,66,34,"BACK",false,1);
  label(16,52,"SPEAKER VOLUME",fg(),bg());
  label(16,137,"MIC SENSITIVITY",fg(),bg());
  label(16,220,"MIC LIVE PEAK",fg(),bg());
  paintAudioValues();
  paintMeter();
}

void closeAudio() {
  if (meterRunning) i2s_channel_disable(rx);
  meterRunning=false;
  audioPage=false;
  showMenu();
}

void audioTouch(int x,int y) {
  if (x>=Width-84 && y<49) { closeAudio(); return; }
  const int direction=x<83?-1:x>=237?1:0;
  if (!direction) return;
  if (y>=77 && y<=120) setSpeakerLevel(speakerLevel+direction*5,true);
  else if (y>=162 && y<=205) setMicGain(micGain+direction*2,true);
  else return;
  paintAudioValues();
}

void pollMeter() {
  if (!audioPage || state!=Idle || voiceBusy.load() || !audioOk) return;
  if (!meterRunning) {
    meterRunning=i2s_channel_enable(rx)==ESP_OK;
    if (!meterRunning) return;
  }
  size_t count=0;
  i2s_channel_read(rx,stereo,sizeof(stereo),&count,12);
  for (size_t i=0;i<count/sizeof(*stereo);++i) meterPeak=max(meterPeak,abs(int(stereo[i])));
  if (millis()-meterAt<100) return;
  meterAt=millis();
  const float peakDb=meterPeak?20.0f*log10f(float(meterPeak)/32768.0f):-90.0f;
  meterDb=max(peakDb,meterDb-5.0f);
  meterPeak=0;
  paintMeter();
}

void logAudioSettings() {
  uint8_t dac=0,adc=0;
  const bool ok=i2cRead(Codec,0x32,&dac,1) && i2cRead(Codec,0x17,&adc,1);
  Serial.printf("AUDIO volume=%d mic_db=%d regs_ok=%d dac=%02x adc=%02x meter=%.1f\n",
      speakerLevel,micGain,ok,dac,adc,meterDb);
}
