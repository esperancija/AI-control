#pragma once
#include <Preferences.h>
#include "font8x8_basic.h"

Preferences wifiPrefs,chatPrefs;
bool chatPage;
bool menuPage, setupPage, editingPassword, connecting, saveOnConnect;
uint32_t connectingSince;
wl_status_t lastWifi = WL_IDLE_STATUS;
String ssid, password, wifiMessage;
int keyboardPage;
constexpr int KeyY=111, KeyHeight=38, KeyWidth=48;
constexpr char LetterKeys[] = "qwertyuiopasdfghjkl zxcvbnm   ";
constexpr char SymbolKeys[] = "1234567890!@#$%^&*()-_+=[]{}/.";
constexpr char ExtraKeys[] = "\\|;:'\",<>~\x60?                    ";

void rectangle(int x, int y, int w, int h, uint16_t color) {
  const int r=x+w-1, b=y+h-1;
  uint16_t row[Width];
  for (int i=0;i<w;++i) row[i]=color;
  lcdSelect();
  lcdCmd(0x2a,{uint8_t(x>>8),uint8_t(x),uint8_t(r>>8),uint8_t(r)});
  lcdCmd(0x2b,{uint8_t(y>>8),uint8_t(y),uint8_t(b>>8),uint8_t(b)});
  lcdCmd(0x2c);
  digitalWrite(46,HIGH);
  for (int i=0;i<h;++i) SPI.writeBytes(reinterpret_cast<uint8_t *>(row),w*2);
  lcdRelease();
}

void label(int x,int y,const String &text,uint16_t fg,uint16_t bg,int zoom=2) {
  const int n=min(int(text.length()),(Width-x)/(8*zoom));
  if (n<=0) return;
  const int w=n*8*zoom, r=x+w-1, b=y+8*zoom-1;
  uint16_t row[Width];
  lcdSelect();
  lcdCmd(0x2a,{uint8_t(x>>8),uint8_t(x),uint8_t(r>>8),uint8_t(r)});
  lcdCmd(0x2b,{uint8_t(y>>8),uint8_t(y),uint8_t(b>>8),uint8_t(b)});
  lcdCmd(0x2c);
  digitalWrite(46,HIGH);
  for (int py=0;py<8;++py) {
    for (int px=0;px<w;++px) {
      const auto ch=uint8_t(text[px/(8*zoom)]);
      row[px]=(font8x8_basic[ch<128?ch:'?'][py] & (1<<(px/zoom%8))) ? fg : bg;
    }
    for (int copy=0;copy<zoom;++copy) SPI.writeBytes(reinterpret_cast<uint8_t *>(row),w*2);
  }
  lcdRelease();
}

uint16_t bg() { return wireColor(12,16,24); }
uint16_t fg() { return wireColor(238,245,255); }
uint16_t keyBg(bool active) { return active?wireColor(31,83,133):wireColor(31,42,60); }

void key(int x,int y,int w,int h,const String &title,bool active=false,int zoom=2) {
  const uint16_t color=keyBg(active);
  rectangle(x,y,w,h,color);
  const int left=x+max(0,(w-int(title.length())*8*zoom)/2);
  label(left,y+(h-8*zoom)/2,title,fg(),color,zoom);
}

String ending(const String &value,int maxLength) {
  return value.length()<=size_t(maxLength) ? value : String("..")+value.substring(value.length()-maxLength+2);
}

char keyChar(int index) {
  if (keyboardPage==2) return SymbolKeys[index];
  if (keyboardPage==3) return ExtraKeys[index];
  if (index >= int(sizeof(LetterKeys))-1) return ' ';
  const char ch=LetterKeys[index];
  return keyboardPage==1 && ch>='a' && ch<='z' ? ch-'a'+'A' : ch;
}

void paintFields() {
  key(8,51,228,40,String("SSID ")+ending(ssid,22),!editingPassword,1);
  String masked;
  for (int i=0;i<min(size_t(17),password.length());++i) masked+='*';
  key(244,51,228,40,String("PASSWORD ")+masked,editingPassword,1);
}

void paintStatus() {
  rectangle(8,95,Width-16,13,bg());
  label(8,96,ending(wifiMessage,56),fg(),bg(),1);
}

void paintKeyboard() {
  for (int index=0;index<30;++index) {
    const char ch=keyChar(index);
    key((index%10)*KeyWidth+2,KeyY+(index/10)*KeyHeight,KeyWidth-4,KeyHeight-4,String(ch));
  }
  key(4,229,90,35,keyboardPage==1?"abc":"ABC");
  key(100,229,90,35,"123",keyboardPage==2);
  key(196,229,90,35,"#+",keyboardPage==3);
  key(292,229,90,35,"SP");
  key(388,229,88,35,"DEL");
}

void paintSettings() {
  rectangle(0,0,Width,Height,bg());
  label(12,17,"Wi-Fi 2.4 GHz",fg(),bg());
  key(Width-76,8,66,34,"BACK",false,1);
  paintFields();
  paintStatus();
  paintKeyboard();
  key(8,273,Width-16,39,"CONNECT",true);
}

#include "dialogue_ui.h"

String savedWifiSsid,savedWifiPassword;
uint32_t wifiRetrySince=0;
bool wifiRetryStarted=false;

enum class WifiBadge { Offline, Retrying, Online };

WifiBadge wifiBadge() {
  if (WiFi.status()==WL_CONNECTED && !connecting) return WifiBadge::Online;
  return connecting || wifiRetryStarted ? WifiBadge::Retrying : WifiBadge::Offline;
}

const char *wifiBadgeLabel(WifiBadge badge) {
  switch (badge) {
    case WifiBadge::Online: return "ONLINE";
    case WifiBadge::Retrying: return "RETRY";
    case WifiBadge::Offline: return "OFFLINE";
  }
  return "OFFLINE";
}

void paintWifiBadge(int x,int y) {
  const WifiBadge badge=wifiBadge();
  const uint16_t paper=wireColor(30,38,47);
  const uint16_t ink=badge==WifiBadge::Online ? wireColor(137,231,207) :
    badge==WifiBadge::Retrying ? wireColor(255,209,111) : wireColor(255,145,145);
  rectangle(x,y,64,28,paper);
  label(x+4,y+4,"WI-FI",wireColor(213,223,233),paper,1);
  label(x+4,y+16,wifiBadgeLabel(badge),ink,paper,1);
}

void paintMusicWifi();

constexpr int ModelShortcutX=327,ModelShortcutY=6,ModelShortcutW=48,ModelShortcutH=37;

void paintModelShortcut() {
  const uint16_t paper=keyBg(false), ink=wireColor(137,231,207);
  const int x=ModelShortcutX, y=ModelShortcutY;
  rectangle(x,y,ModelShortcutW,ModelShortcutH,paper);
  rectangle(x+11,y+9,2,20,ink);
  rectangle(x+11,y+27,27,2,ink);
  rectangle(x+16,y+20,5,5,ink);
  rectangle(x+23,y+15,5,10,ink);
  rectangle(x+30,y+10,5,15,ink);
}

void paintHomeStatus() {
  paintGear();
  paintModelShortcut();
  constexpr int stopX=Width-98;
  if (state!=Idle) {
    rectangle(stopX,6,39,39,wireColor(148,39,54));
    rectangle(stopX+13,19,13,13,fg());
  } else {
    rectangle(stopX,6,39,39,bg());
  }
  rectangle(12,13,310,25,bg());
  const char *names[]={"READY","LISTENING","PREFILL","ANSWER","PLAYING"};
  const int notice=voiceNotice.load();
  const char *status=names[state];
  if (state!=Idle && state!=Listen && !queuedCapture && cancelRequested.load() && voiceBusy.load()) status="STOPPING";
  else if (state==Idle && notice) status=notice==1?"NO SPEECH":notice==3?"CANCELLED":"VOICE ERROR";
  label(12,17,status,fg(),bg());
  paintWifiBadge(193,10);
  key(260,6,60,37,"Music",state==Idle,1);
  rectangle(10,193,106,38,bg());
  const ModelAvailability availability=modelMicStatus();
  if (availability==ModelAvailability::Offline)
    label(10,197,"MODEL OFFLINE",wireColor(255,145,145),bg(),1);
  else if (availability==ModelAvailability::Busy)
    label(22,197,"MODEL BUSY",wireColor(255,209,111),bg(),1);
  label(42,216,useAgent?"AGENT":"MODEL",wireColor(130,192,255),bg(),1);
}

void showHome() {
  musicPage=false;
  modelPage=false;
  setupPage=false;
  menuPage=false;
  chatPage=false;
  paint(true);
  paintHomeStatus();
  paintDialogue();
  paintTimings(true);
}

void showMenu() {
  setupPage=false;
  menuPage=true;
  chatPage=false;
  rectangle(0,0,Width,Height,bg());
  label(12,17,"SETTINGS",fg(),bg());
  key(Width-76,8,66,34,"BACK",false,1);
  key(28,70,Width-56,56,"Wi-Fi",WiFi.status()==WL_CONNECTED);
  key(28,138,Width-56,56,"Audio");
  key(28,206,Width-56,56,"Chat");
}

void saveChatMode(bool enabled) {
  continueChat=enabled;
  chatPrefs.putBool("continue",enabled);
}

void saveRequestType(bool agent) {
  useAgent=agent;
  chatPrefs.putBool("agent",agent);
}

void showChat() {
  menuPage=false;
  chatPage=true;
  rectangle(0,0,Width,Height,bg());
  label(12,17,"CHAT MODE",fg(),bg());
  key(Width-76,8,66,34,"BACK",false,1);
  key(28,67,Width-56,51,continueChat?"[X] Continue chat":"[ ] Continue chat",continueChat);
  key(28,127,Width-56,51,continueChat?"[ ] Separate requests":"[X] Separate requests",!continueChat);
  key(28,186,Width-56,45,"New chat");
  key(28,241,(Width-64)/2,45,"Model",!useAgent);
  key(Width/2+4,241,(Width-64)/2,45,"Agent",useAgent);
  const String detail=useAgent?(agentKey.isEmpty()?"Agent not paired":"Hermes Agent"):String("Saved turns: ")+historyCount;
  label(28,302,detail,fg(),bg(),1);
}

void resetChat() {
  clearHistory();
  clearReplay();
  agentSession="";
  publishDialogue("",true);
}

void chatTouch(int x,int y) {
  if (x>=Width-84 && y<49) { showMenu(); return; }
  if (voiceBusy.load() || state!=Idle || x<28 || x>=Width-28) return;
  if (y>=67 && y<118) saveChatMode(true);
  else if (y>=127 && y<178) saveChatMode(false);
  else if (y>=186 && y<231) resetChat();
  else if (y>=241 && y<286) saveRequestType(x>=Width/2);
  else return;
  showChat();
}

void openSettings() {
  menuPage=false;
  chatPage=false;
  setupPage=true;
  paintSettings();
}

void connectWifi(bool save) {
  if (ssid.isEmpty()) { wifiMessage="Enter SSID"; paintStatus(); return; }
  if (password.length() && password.length()<8) { wifiMessage="Password needs 8 characters"; paintStatus(); return; }
  WiFi.disconnect(false,false,1000);
  WiFi.begin(ssid.c_str(),password.c_str());
  saveOnConnect=save;
  connecting=true;
  connectingSince=millis();
  wifiMessage="Connecting...";
  if (setupPage) paintStatus();
}

void pollWifi() {
  const uint32_t now=millis();
  const wl_status_t status=WiFi.status();
  if (status==WL_CONNECTED) {
    wifiRetrySince=now;
    wifiRetryStarted=false;
    if (connecting || status!=lastWifi) {
      const bool manualConnection=connecting;
      connecting=false;
      if (manualConnection && saveOnConnect) {
        savedWifiSsid=ssid;
        savedWifiPassword=password;
        wifiPrefs.putString("ssid",savedWifiSsid);
        wifiPrefs.putString("pass",savedWifiPassword);
      }
      wifiMessage=WiFi.localIP().toString();
      Serial.printf("WIFI CONNECTED %s\n",wifiMessage.c_str());
      if (manualConnection && setupPage) showHome();
      else if (setupPage) paintStatus();
    }
  } else if (connecting) {
    if (now-connectingSince>=22000) {
      connecting=false;
      WiFi.disconnect(false);
      wifiRetrySince=now;
      wifiRetryStarted=false;
      wifiMessage="Connection failed. Try again.";
      if (setupPage) paintStatus();
      Serial.println("ERROR WIFI");
    }
  } else if (!savedWifiSsid.isEmpty() && now-wifiRetrySince>=(wifiRetryStarted?25000u:3000u)) {
    wifiRetrySince=now;
    wifiRetryStarted=true;
    WiFi.disconnect(false);
    WiFi.begin(savedWifiSsid.c_str(),savedWifiPassword.c_str());
    Serial.println("WIFI AUTO RETRY");
  }
  static WifiBadge previousBadge=WifiBadge::Offline;
  const WifiBadge badge=wifiBadge();
  if (badge!=previousBadge) {
    if (modelPage) paintWifiBadge(333,7);
    else if (musicPage) paintMusicWifi();
    else if (!setupPage && !audioPage && !menuPage && !chatPage) paintHomeStatus();
    previousBadge=badge;
  }
  lastWifi=status;
}

void settingsTouch(int x,int y) {
  if (y<49 && x>=Width-84) { showMenu(); return; }
  if (connecting) return;
  if (y>=51 && y<91) {
    editingPassword=x>=Width/2;
    paintFields();
    return;
  }
  if (y>=273) { connectWifi(true); return; }
  String &value=editingPassword?password:ssid;
  char ch=0;
  if (y>=KeyY && y<KeyY+3*KeyHeight) ch=keyChar((y-KeyY)/KeyHeight*10+x/KeyWidth);
  if (y>=229 && y<264) {
    const int button=x/96;
    if (button<3) {
      keyboardPage=button==0?(keyboardPage==1?0:1):button+1;
      paintKeyboard();
      return;
    }
    if (button==3) ch=' ';
    if (button==4 && !value.isEmpty()) value.remove(value.length()-1);
  }
  if (ch && value.length()<size_t(editingPassword?64:32)) value+=ch;
  if (ch || (y>=229 && y<264 && x>=384)) paintFields();
}

void initWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);
  chatPrefs.begin("voice-chat",false);
  continueChat=chatPrefs.getBool("continue",true);
  useAgent=chatPrefs.getBool("agent",false);
  agentKey=chatPrefs.getString("agent_key","");
  wifiPrefs.begin("voice-wifi",false);
  savedWifiSsid=ssid=wifiPrefs.getString("ssid","");
  savedWifiPassword=password=wifiPrefs.getString("pass","");
  if (savedWifiSsid.isEmpty()) openSettings();
  else {
    showHome();
    wifiRetrySince=millis();
    wifiRetryStarted=true;
    WiFi.begin(savedWifiSsid.c_str(),savedWifiPassword.c_str());
  }
}
