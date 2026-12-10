#pragma once

constexpr int MusicPageSize=6;
struct MusicState {
  String title, tracks[MusicPageSize], error;
  int index=-1, position=0, duration=0, offset=0, total=0, volume=-1;
  bool paused=false;
};
MusicState currentMusic;
std::atomic<bool> musicBusy{false},musicReady{false};
String musicReply;
struct MusicRequest {
  const char *action=nullptr;
  int index=-1, offset=0;
};
MusicRequest activeMusicRequest;
constexpr int MusicQueueSize=6;
MusicRequest musicQueue[MusicQueueSize];
int musicQueueHead=0,musicQueueCount=0;
int musicFollowOffset=-1;
bool musicCommandInFlight=false;
String musicCommandError;
uint32_t musicPollAt;

void musicText(int x,int y,int width,const String &text,uint16_t ink,uint16_t paper) {
  uint8_t glyphs[60];
  const char *input=text.c_str();
  int length=0;
  while (*input && length<width/8) glyphs[length++]=glyphIndex(readCode(input));
  if (!length) return;
  const int right=x+length*8-1,bottom=y+12;
  uint16_t row[480];
  lcdSelect();
  lcdCmd(0x2a,{uint8_t(x>>8),uint8_t(x),uint8_t(right>>8),uint8_t(right)});
  lcdCmd(0x2b,{uint8_t(y>>8),uint8_t(y),uint8_t(bottom>>8),uint8_t(bottom)});
  lcdCmd(0x2c);
  digitalWrite(46,HIGH);
  for (int line=0;line<13;++line) {
    for (int px=0;px<length*8;++px)
      row[px]=transcriptGlyphs[glyphs[px/8]][line]&(0x80>>(px%8))?ink:paper;
    SPI.writeBytes(reinterpret_cast<uint8_t *>(row),length*16);
  }
  lcdRelease();
}

String fetchMusic(const MusicRequest &request) {
  NetworkClient client;
  HTTPClient http;
  http.begin(client,String("http://192.168.254.117:8091/music?offset=")+request.offset);
  http.setConnectTimeout(2000);
  http.setTimeout(15000);
  int status;
  if (request.action) {
    http.addHeader("Content-Type","application/json");
    status=http.POST(String("{\"action\":\"")+request.action+"\",\"index\":"+request.index+"}");
  } else {
    status=http.GET();
  }
  const int size=http.getSize();
  if (status<0) {
    return String("{\"error\":\"Music connection error ")+status+"\"}";
  }
  if (size<=0 || size>8192) return "{\"error\":\"Invalid music server response\"}";
  return http.getString();
}

void queryMusic(void *) {
  // FreeRTOS task deletion does not run C++ destructors.
  musicReply=fetchMusic(activeMusicRequest);
  musicReady.store(true);
  musicBusy.store(false);
  vTaskDelete(nullptr);
}

void startMusicRequest(MusicRequest request,bool fromTouch) {
  musicPollAt=millis();
  activeMusicRequest=request;
  musicCommandInFlight=fromTouch;
  musicBusy.store(true);
  if (xTaskCreatePinnedToCore(queryMusic,"music",8192,nullptr,2,nullptr,0)==pdPASS) return;
  musicReply="{\"error\":\"Player busy. Try again.\"}";
  musicReady.store(true);
  musicBusy.store(false);
}

void paintMusicStatus();

void queueMusic(const char *action,int index=-1,int offset=-1) {
  if (!action) musicFollowOffset=-1;
  if (musicQueueCount==MusicQueueSize) {
    musicCommandError="Too many commands. Try again.";
  } else {
    const int tail=(musicQueueHead+musicQueueCount)%MusicQueueSize;
    musicQueue[tail]={action,index,offset<0?currentMusic.offset:offset};
    ++musicQueueCount;
    musicCommandError="";
  }
  paintMusicStatus();
}

int musicNumber(const cJSON *root,const char *name,int fallback=0) {
  const cJSON *item=cJSON_GetObjectItemCaseSensitive(root,name);
  return cJSON_IsNumber(item)?item->valueint:fallback;
}

String musicClock(int seconds) {
  char buffer[20];
  snprintf(buffer,sizeof(buffer),"%02d:%02d",seconds/60,seconds%60);
  return buffer;
}

void paintMusicStatus() {
  const uint16_t strip=wireColor(31,39,47);
  const uint16_t mint=wireColor(137,231,207), gray=wireColor(213,223,233);
  rectangle(12,40,456,66,strip);
  label(21,51,musicClock(currentMusic.position),mint,strip,2);
  label(120,54,String("/ ")+musicClock(currentMusic.duration),gray,strip,1);
  label(345,54,currentMusic.index<0?"STOPPED":currentMusic.paused?"PAUSED":"PLAYING",mint,strip,1);
  String display=currentMusic.title.isEmpty()?"Select a track":currentMusic.title;
  if (!currentMusic.error.isEmpty()) display=currentMusic.error;
  if (musicQueueCount || musicCommandInFlight) display="Sending command...";
  if (!musicCommandError.isEmpty()) display=musicCommandError;
  musicText(21,77,432,display,gray,strip);
  rectangle(20,99,440,3,keyBg(false));
  if (currentMusic.duration>0) {
    const int progress=constrain(currentMusic.position*440/currentMusic.duration,0,440);
    if (progress) rectangle(20,99,progress,3,mint);
  }
}

constexpr uint16_t MusicPrevious[]={
  0x3008,0x3018,0x3038,0x3078,0x30F8,0x31F8,0x33F8,0x37F8,
  0x33F8,0x31F8,0x30F8,0x3078,0x3038,0x3018,0x3008
};
constexpr uint16_t MusicPlay[]={
  0x0800,0x0C00,0x0E00,0x0F00,0x0F80,0x0FC0,0x0FE0,0x0FF0,
  0x0FE0,0x0FC0,0x0F80,0x0F00,0x0E00,0x0C00,0x0800
};
constexpr uint16_t MusicPause[]={
  0,0,0x1C38,0x1C38,0x1C38,0x1C38,0x1C38,0x1C38,
  0x1C38,0x1C38,0x1C38,0x1C38,0x1C38,0,0
};
constexpr uint16_t MusicStop[]={
  0,0,0x1FF8,0x1FF8,0x1FF8,0x1FF8,0x1FF8,0x1FF8,
  0x1FF8,0x1FF8,0x1FF8,0x1FF8,0x1FF8,0,0
};
constexpr uint16_t MusicScan[]={
  0,0x01F8,0x0718,0x0C38,0x1868,0x10F8,0x1000,0x1008,
  0x0008,0x1F08,0x1618,0x1C30,0x18E0,0x1F80,0
};
constexpr uint16_t MusicArrow[]={
  0,0,0,0,0x0180,0x03C0,0x07E0,0x0FF0,0x1FF8,0x3FFC,0,0,0,0,0
};

void musicIconKey(int x,int y,int w,int h,const uint16_t (&icon)[15],
                  bool accent=false,bool mirror=false,bool flip=false,bool enabled=true) {
  const uint16_t face=accent?wireColor(39,73,71):wireColor(40,47,54);
  const uint16_t top=accent?wireColor(91,144,135):wireColor(91,103,116);
  const uint16_t edge=wireColor(8,12,17);
  const uint16_t ink=enabled?wireColor(218,234,232):wireColor(107,121,126);
  rectangle(x,y,w,h,edge);
  rectangle(x+1,y+1,w-2,h-2,face);
  rectangle(x+1,y+1,w-2,1,top);
  rectangle(x+1,y+2,1,h-3,top);

  x+=(w-16)/2;
  y+=(h-15)/2;
  const int right=x+15,bottom=y+14;
  uint16_t row[16];
  lcdSelect();
  lcdCmd(0x2a,{uint8_t(x>>8),uint8_t(x),uint8_t(right>>8),uint8_t(right)});
  lcdCmd(0x2b,{uint8_t(y>>8),uint8_t(y),uint8_t(bottom>>8),uint8_t(bottom)});
  lcdCmd(0x2c);
  digitalWrite(46,HIGH);
  for (int line=0;line<15;++line) {
    const uint16_t bits=icon[flip?14-line:line];
    for (int col=0;col<16;++col)
      row[col]=bits&(0x8000>>(mirror?15-col:col))?ink:face;
    SPI.writeBytes(reinterpret_cast<uint8_t *>(row),sizeof(row));
  }
  lcdRelease();
}

void paintMusicVolume() {
  const uint16_t base=wireColor(19,24,32), gray=wireColor(213,223,233);
  const String level=currentMusic.volume<0?"--":String(currentMusic.volume)+"%";
  rectangle(366,286,54,30,base);
  label(366+(54-int(level.length())*8)/2,297,level,gray,base,1);
}

void paintMusicWifi() {
  paintWifiBadge(333,7);
}

void paintMusic() {
  const uint16_t base=wireColor(19,24,32), strip=wireColor(31,39,47);
  const uint16_t mint=wireColor(137,231,207), gray=wireColor(213,223,233);
  rectangle(0,0,Width,Height,base);
  label(14,12,"NETWORK JUKEBOX",mint,base);
  key(409,5,60,31,"BACK",false,1);
  paintMusicWifi();
  paintMusicStatus();
  musicIconKey(12,113,80,34,MusicPrevious);
  musicIconKey(99,113,110,34,currentMusic.index>=0 && !currentMusic.paused?MusicPause:MusicPlay,true);
  musicIconKey(216,113,80,34,MusicStop);
  musicIconKey(303,113,80,34,MusicPrevious,false,true);
  musicIconKey(390,113,78,34,MusicScan);
  for (int row=0;row<MusicPageSize;++row) {
    if (currentMusic.tracks[row].isEmpty()) continue;
    const int y=154+row*21;
    const bool playing=currentMusic.index==currentMusic.offset+row;
    const uint16_t paper=playing?keyBg(true):strip;
    rectangle(12,y,456,20,paper);
    label(17,y+6,String(currentMusic.offset+row+1),mint,paper,1);
    musicText(64,y+3,392,currentMusic.tracks[row],gray,paper);
  }
  musicIconKey(12,286,70,30,MusicArrow,false,false,false,currentMusic.offset>0);
  musicIconKey(89,286,70,30,MusicArrow,false,false,true,currentMusic.offset+MusicPageSize<currentMusic.total);
  label(180,296,String(currentMusic.total)+" tracks",gray,base,1);
  key(320,286,44,30,"-",false,2);
  key(422,286,46,30,"+",false,2);
  paintMusicVolume();
}

void pollMusic() {
  if (musicReady.load()) {
    cJSON *root=cJSON_Parse(musicReply.c_str());
    const char *error=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root,"error"));
    const bool commandFinished=musicCommandInFlight;
    musicCommandInFlight=false;
    bool redrawList=false, redrawStatus=commandFinished, redrawVolume=false;
    if (!root || error) {
      const String message=error?error:"Invalid server response";
      if (commandFinished) musicCommandError=message;
      else {
        redrawStatus=currentMusic.error!=message;
        currentMusic.error=message;
      }
    }
    else {
      MusicState updated;
      updated.index=musicNumber(root,"index",-1);
      updated.offset=musicNumber(root,"offset");
      updated.total=musicNumber(root,"total");
      updated.volume=musicNumber(root,"volume",-1);
      redrawVolume=updated.volume!=currentMusic.volume;
      updated.position=musicNumber(root,"position");
      updated.duration=musicNumber(root,"duration");
      updated.paused=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root,"paused"));
      auto title=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root,"title"));
      updated.title=title?title:"";
      const auto *tracks=cJSON_GetObjectItemCaseSensitive(root,"tracks");
      for (int i=0;i<MusicPageSize;++i) {
        const auto track=cJSON_GetStringValue(cJSON_GetArrayItem(tracks,i));
        if (track) updated.tracks[i]=track;
      }
      redrawList=updated.index!=currentMusic.index || updated.offset!=currentMusic.offset ||
        updated.total!=currentMusic.total || updated.paused!=currentMusic.paused;
      for (int i=0;i<MusicPageSize;++i)
        redrawList|=updated.tracks[i]!=currentMusic.tracks[i];
      redrawStatus|=updated.position!=currentMusic.position || updated.duration!=currentMusic.duration ||
        updated.title!=currentMusic.title || !currentMusic.error.isEmpty();
      const char *action=activeMusicRequest.action;
      const bool trackButton=action && (!strcmp(action,"next") || !strcmp(action,"previous"));
      const bool viewingPlayingPage=currentMusic.index>=updated.offset &&
        currentMusic.index<updated.offset+MusicPageSize;
      const bool manualPage=commandFinished && !action;
      if (musicPage && updated.index>=0 && !manualPage && !musicQueueCount &&
          (trackButton || viewingPlayingPage)) {
        const int playingOffset=updated.index/MusicPageSize*MusicPageSize;
        if (playingOffset!=updated.offset) musicFollowOffset=playingOffset;
      }
      currentMusic=updated;
    }
    cJSON_Delete(root);
    musicReply="";
    musicReady.store(false);
    if (musicPage && redrawList) paintMusic();
    else if (musicPage) {
      if (redrawStatus) paintMusicStatus();
      if (redrawVolume) paintMusicVolume();
    }
  }
  if (WiFi.status()!=WL_CONNECTED || musicBusy.load() || musicReady.load()) return;
  if (musicQueueCount) {
    MusicRequest request=musicQueue[musicQueueHead];
    musicQueueHead=(musicQueueHead+1)%MusicQueueSize;
    --musicQueueCount;
    if (request.action && !strcmp(request.action,"play_button")) {
      request.action=currentMusic.index>=0?"toggle":"play";
      request.index=currentMusic.offset;
      if (currentMusic.total==0) {
        musicCommandError="Music library unavailable";
        if (musicPage) paintMusicStatus();
        return;
      }
    }
    startMusicRequest(request,true);
  } else if (musicPage && musicFollowOffset>=0) {
    const int offset=musicFollowOffset;
    musicFollowOffset=-1;
    startMusicRequest({nullptr,-1,offset},false);
  } else if (musicPage && millis()-musicPollAt>=1450) {
    startMusicRequest({nullptr,-1,currentMusic.offset},false);
  }
}

void showMusic() {
  musicPage=true;
  musicFollowOffset=-1;
  musicCommandError="";
  paintMusic();
  if (WiFi.status()==WL_CONNECTED && !musicBusy.load() && !musicReady.load() && !musicQueueCount)
    startMusicRequest({nullptr,-1,currentMusic.offset},false);
}

int musicScrollHeld=0;
uint32_t musicScrollSince=0,musicScrollLast=0;

int musicScrollDirection(int x,int y) {
  if (y<286 || y>=316) return 0;
  if (x>=12 && x<82) return -1;
  if (x>=89 && x<159) return 1;
  return 0;
}

void scrollMusic(int direction,int pages=1) {
  if (!direction || currentMusic.total==0) return;
  const int lastPage=(currentMusic.total-1)/MusicPageSize*MusicPageSize;
  const int next=constrain(currentMusic.offset+direction*pages*MusicPageSize,0,lastPage);
  if (next!=currentMusic.offset) queueMusic(nullptr,-1,next);
}

void trackMusicScroll(bool down,bool pressed,int x,int y,uint32_t now) {
  const int direction=down?musicScrollDirection(x,y):0;
  if (pressed) {
    musicScrollHeld=direction;
    musicScrollSince=musicScrollLast=now;
  } else if (direction!=musicScrollHeld) {
    musicScrollHeld=0;
  }
  if (!musicScrollHeld || pressed) return;
  const uint32_t held=now-musicScrollSince;
  if (held<450 || now-musicScrollLast<150 || musicQueueCount ||
      musicBusy.load() || musicReady.load()) return;
  const int pages=held<1200?1:held<2500?3:held<4000?12:48;
  musicScrollLast=now;
  scrollMusic(musicScrollHeld,pages);
}

void touchMusic(int x,int y) {
  if (x>=405 && y<39) { musicPage=false; showHome(); return; }
  if (y>=113 && y<147) {
    if (x<94) queueMusic("previous");
    else if (x<211) {
      queueMusic("play_button");
    } else if (x<300) queueMusic("stop");
    else if (x<388) queueMusic("next");
    else queueMusic("scan");
  } else if (y>=154 && y<154+MusicPageSize*21) {
    const int row=(y-154)/21;
    if (!currentMusic.tracks[row].isEmpty()) queueMusic("play",currentMusic.offset+row);
  } else if (y>=286 && y<316 && x>=320 && x<364) {
    queueMusic("volume_down");
  } else if (y>=286 && y<316 && x>=422 && x<468) {
    queueMusic("volume_up");
  } else {
    scrollMusic(musicScrollDirection(x,y));
  }
}
