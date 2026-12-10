#pragma once
#include "transcript_font.h"

constexpr int DialogueX=132, DialogueY=54, DialogueLine=17, DialogueRows=10;
constexpr int DialogueCols=(Width-DialogueX-12)/8;
String screenQuestion,screenAnswer;
int dialogueOffset,dialogueLines;

int glyphIndex(uint32_t code) {
  if (code>=32 && code<=126) return code-32;
  if (code==0x401) return 95;
  if (code>=0x410 && code<=0x44f) return 96+code-0x410;
  if (code==0x451) return 160;
  if (code>=0x2010 && code<=0x2015) return '-'-32;
  if (code==0x00ab || code==0x00bb || code==0x201c || code==0x201d) return '"'-32;
  if (code==0x00a0) return 0;
  return '?'-32;
}

uint32_t readCode(const char *&p) {
  const uint8_t lead=*p++;
  if (lead<0x80) return lead;
  const int count=(lead&0xe0)==0xc0 ? 1 : (lead&0xf0)==0xe0 ? 2 : (lead&0xf8)==0xf0 ? 3 : 0;
  if (!count) return '?';
  uint32_t code=lead & (0x7f>>(count+1));
  for (int i=0;i<count;++i) {
    if ((uint8_t(*p)&0xc0)!=0x80) return '?';
    code=(code<<6)|(uint8_t(*p++)&63);
  }
  return code;
}

void paintDialogueLine(int number,const uint8_t *glyphs,int count,uint16_t ink) {
  const int visible=number-dialogueOffset;
  if (visible<0 || visible>=DialogueRows || count<=0) return;
  const int x=DialogueX,y=DialogueY+visible*DialogueLine,r=x+count*8-1,b=y+12;
  const uint16_t background=wireColor(19,25,36);
  uint16_t row[DialogueCols*8];
  lcdSelect();
  lcdCmd(0x2a,{uint8_t(x>>8),uint8_t(x),uint8_t(r>>8),uint8_t(r)});
  lcdCmd(0x2b,{uint8_t(y>>8),uint8_t(y),uint8_t(b>>8),uint8_t(b)});
  lcdCmd(0x2c);
  digitalWrite(46,HIGH);
  for (int py=0;py<13;++py) {
    for (int px=0;px<count*8;++px)
      row[px]=transcriptGlyphs[glyphs[px/8]][py] & (0x80>>(px%8)) ? ink : background;
    SPI.writeBytes(reinterpret_cast<uint8_t *>(row),count*16);
  }
  lcdRelease();
}

void layoutParagraph(const String &text,uint16_t ink,int &line) {
  const char *p=text.c_str();
  while (*p) {
    uint8_t glyphs[DialogueCols];
    int count=0,lastSpace=-1;
    const char *afterSpace=nullptr;
    while (*p && *p!='\n' && count<DialogueCols) {
      if (*p==' ') { lastSpace=count; afterSpace=p+1; }
      glyphs[count++]=glyphIndex(readCode(p));
    }
    if (count==DialogueCols && *p && *p!='\n' && *p!=' ' && lastSpace>0) {
      count=lastSpace;
      p=afterSpace;
    } else if (*p=='\n') ++p;
    while (*p==' ') ++p;
    paintDialogueLine(line++,glyphs,count,ink);
  }
}

constexpr int ReplayX=Width-213, ReplayY=230, ReplayWidth=93, ReplayHeight=29;

void paintReplayButton() {
  key(ReplayX,ReplayY,ReplayWidth,ReplayHeight,"REPLAY",state==Idle && replayAvailable.load(),1);
}

void paintDialogue() {
  rectangle(DialogueX-8,DialogueY-5,Width-DialogueX,176,wireColor(19,25,36));
  int line=0;
  const uint16_t accent=wireColor(130,192,255);
  if (!screenQuestion.isEmpty()) {
    layoutParagraph("Запрос",accent,line);
    layoutParagraph(screenQuestion,fg(),line);
  }
  if (!screenAnswer.isEmpty()) {
    if (line) ++line;
    layoutParagraph("Ответ",accent,line);
    layoutParagraph(screenAnswer,fg(),line);
  }
  dialogueLines=line;
  paintReplayButton();
  key(Width-113,230,46,29,"UP",dialogueOffset>0,1);
  key(Width-61,230,49,29,"DOWN",dialogueOffset+DialogueRows<line,1);
}

void scrollDialogue(int direction) {
  const int next=constrain(dialogueOffset+direction*(DialogueRows-2),0,max(0,dialogueLines-DialogueRows));
  if (next!=dialogueOffset) { dialogueOffset=next; paintDialogue(); }
}

void paintGear() {
  constexpr int x=Width-49,y=6,w=39;
  const uint16_t light=fg(),dark=keyBg(false);
  uint16_t row[w];
  lcdSelect();
  lcdCmd(0x2a,{uint8_t(x>>8),uint8_t(x),uint8_t((x+w-1)>>8),uint8_t(x+w-1)});
  lcdCmd(0x2b,{0,y,0,y+w-1});
  lcdCmd(0x2c);
  digitalWrite(46,HIGH);
  for (int py=0;py<w;++py) {
    for (int px=0;px<w;++px) {
      const int dx=abs(px-w/2),dy=abs(py-w/2),r=dx*dx+dy*dy;
      const bool tooth=min(dx,dy)<=3 || abs(dx-dy)<=3;
      row[px]=r>=32 && (r<=145 || (tooth && r<=225)) ? light : dark;
    }
    SPI.writeBytes(reinterpret_cast<uint8_t *>(row),sizeof(row));
  }
  lcdRelease();
}

void paintTimings(bool force=false) {
  if (setupPage || audioPage || menuPage || chatPage || musicPage || modelPage) return;
  static String shown[TimingCount];
  const char *names[]={"TOTAL","ASR","PREFILL","ANSWER","TTS+PCM","AUDIO"};
  const uint32_t now=millis();
  const bool recordingNow=state==Listen;
  for (int i=0;i<TimingCount;++i) {
    const bool recordCell=recordingNow && i==AsrTime;
    const int32_t ms=recordingNow ? (recordCell ? int32_t(now-modeStart) : -1) : visibleTiming(i,now);
    String text=recordCell ? "REC" : names[i];
    if (!recordingNow && i==PrefillTime && estimatedPrefill.load()) text+="~";
    text += ms<0 ? "  --" : String("  ")+String(ms/1000.0f,1)+" s";
    if (!force && text==shown[i]) continue;
    shown[i]=text;
    const int x=9+(i%3)*158,y=270+(i/3)*23;
    const uint16_t panel=wireColor(19,25,36);
    rectangle(x-4,y-4,153,19,panel);
    label(x,y,text,fg(),panel,1);
  }
}

void pollDialogue() {
  if (!dialogueMutex || !dialogueDirty.load()) return;
  xSemaphoreTake(dialogueMutex,portMAX_DELAY);
  screenQuestion=dialogueQuestion;
  screenAnswer=dialogueAnswer;
  if (dialogueReset) dialogueOffset=0;
  dialogueReset=false;
  dialogueDirty.store(false);
  xSemaphoreGive(dialogueMutex);
  if (!setupPage && !audioPage && !menuPage && !chatPage && !musicPage && !modelPage) paintDialogue();
}
