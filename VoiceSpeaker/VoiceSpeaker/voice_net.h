#pragma once
#include <HTTPClient.h>
#include <WiFi.h>
#include <cJSON.h>
#include <atomic>
#include <lwip/sockets.h>

constexpr char SpeechBase[] = "http://192.168.254.117:8090";
constexpr char ModelBase[] = "http://192.168.254.240:8081";
constexpr char ModelId[] = "IsValorum/Qwen4-35B-A3B-VAL-APEX-NanoPlus-V3-GGUF";
std::atomic<int> requestedState{-1};
std::atomic<bool> voiceBusy{false},replayAvailable{false};
String replayReply;
int16_t *replayPcm;
int replayBytes;

void clearReplay() {
  replayAvailable.store(false);
  replayReply="";
  free(replayPcm);
  replayPcm=nullptr;
  replayBytes=0;
}
std::atomic<int> voiceNotice{0};
std::atomic<bool> cancelRequested{false};
bool continueChat=true, useAgent=false;
String agentKey,agentSession;

String newAgentSession() {
  char result[36];
  snprintf(result,sizeof(result),"es3c40p-%08x%08x%08x",unsigned(esp_random()),unsigned(esp_random()),unsigned(esp_random()));
  return result;
}
constexpr unsigned HistoryLimit=6;
struct ChatTurn { String question,reply; };
ChatTurn history[HistoryLimit];
unsigned historyStart,historyCount;

void clearHistory() {
  for (auto &turn:history) { turn.question=""; turn.reply=""; }
  historyStart=historyCount=0;
}

void rememberTurn(const String &question,const String &reply) {
  const unsigned index=(historyStart+historyCount)%HistoryLimit;
  history[index]={question,reply};
  if (historyCount==HistoryLimit) historyStart=(historyStart+1)%HistoryLimit;
  else ++historyCount;
}

void appendMessage(cJSON *messages,const char *role,const char *content) {
  cJSON *message=cJSON_CreateObject();
  cJSON_AddItemToArray(messages,message);
  cJSON_AddStringToObject(message,"role",role);
  cJSON_AddStringToObject(message,"content",content);
}
SemaphoreHandle_t socketGuard;
int activeVoiceSocket=-1;

void cancelTransport() {
  cancelRequested.store(true);
  if (!socketGuard) return;
  xSemaphoreTake(socketGuard,portMAX_DELAY);
  if (activeVoiceSocket>=0) shutdown(activeVoiceSocket,SHUT_RDWR);
  xSemaphoreGive(socketGuard);
}

class VoiceClient final : public NetworkClient {
public:
  using NetworkClient::connect;

  int connect(const char *host,uint16_t port,int32_t timeout) override {
    if (cancelRequested.load()) return 0;
    return registerSocket(NetworkClient::connect(host,port,timeout));
  }

  int connect(IPAddress ip,uint16_t port,int32_t timeout) override {
    if (cancelRequested.load()) return 0;
    return registerSocket(NetworkClient::connect(ip,port,timeout));
  }

  void stop() override {
    if (socketGuard) {
      xSemaphoreTake(socketGuard,portMAX_DELAY);
      if (registered>=0 && registered==activeVoiceSocket) activeVoiceSocket=-1;
      registered=-1;
      xSemaphoreGive(socketGuard);
    }
    NetworkClient::stop();
  }

  ~VoiceClient() override { stop(); }

private:
  int registered=-1;

  int registerSocket(int ok) {
    if (!ok || !socketGuard) return ok;
    xSemaphoreTake(socketGuard,portMAX_DELAY);
    const bool cancelled=cancelRequested.load();
    if (!cancelled) activeVoiceSocket=registered=fd();
    xSemaphoreGive(socketGuard);
    if (cancelled) { stop(); return 0; }
    return ok;
  }
};
enum Timing { TotalTime, AsrTime, PrefillTime, AnswerTime, TtsTime, AudioTime, TimingCount };
std::atomic<int32_t> timings[TimingCount] = {-1,-1,-1,-1,-1,-1};
std::atomic<uint32_t> timingStart{0},asrStart{0},prefillStart{0};
std::atomic<bool> estimatedPrefill{false};

int32_t visibleTiming(int metric,uint32_t now) {
  const int32_t result=timings[metric].load();
  if (result>=0) return result;
  uint32_t start=0;
  if (metric==TotalTime) start=timingStart.load();
  else if (metric==AsrTime) start=asrStart.load();
  else if (metric==PrefillTime) start=prefillStart.load();
  return start ? max(int32_t(0),int32_t(now-start)) : -1;
}

void logTimings() {
  const uint32_t now=millis();
  Serial.printf("TIMINGS total=%ld asr=%ld prefill=%ld answer=%ld tts=%ld audio=%ld estimated=%d\n",
    long(visibleTiming(TotalTime,now)),long(visibleTiming(AsrTime,now)),long(visibleTiming(PrefillTime,now)),
    long(timings[AnswerTime].load()),long(timings[TtsTime].load()),long(timings[AudioTime].load()),
    estimatedPrefill.load());
}
SemaphoreHandle_t dialogueMutex;
std::atomic<bool> dialogueDirty{false};
String dialogueQuestion,dialogueAnswer;
bool dialogueReset;

void publishDialogue(const String &text,bool question) {
  if (!dialogueMutex) return;
  xSemaphoreTake(dialogueMutex,portMAX_DELAY);
  if (question) {
    dialogueQuestion=text;
    dialogueAnswer="";
    dialogueReset=true;
  } else {
    dialogueAnswer=text;
  }
  dialogueDirty.store(true);
  xSemaphoreGive(dialogueMutex);
}

void phase(State value) {
  if (value!=Idle && cancelRequested.load()) return;
  requestedState.store(value);
  Serial.printf("PHASE %d\n", int(value));
}

class HttpSink : public Stream {
public:
  using Print::write;
  size_t write(uint8_t value) override { return write(&value, 1); }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
};

class AnswerSink final : public HttpSink {
public:
  String text;
  bool done = false;
  bool bad = false;
  explicit AnswerSink(uint32_t start):modelStart(start){}

  size_t write(const uint8_t *data, size_t count) override {
    if (cancelRequested.load()) return 0;
    for (size_t i = 0; i < count; ++i) {
      if (data[i] == '\r') continue;
      if (data[i] == '\n') {
        event();
        line = "";
      } else if (line.length() < 12288) {
        line += char(data[i]);
      } else {
        bad = true;
        return 0;
      }
    }
    return count;
  }

private:
  String line;
  uint32_t lastPublish=0,modelStart,firstToken=0;
  bool serverAnswer=false;

  void event() {
    if (!line.startsWith("data:")) return;
    const char *json = line.c_str() + 5;
    while (*json == ' ') ++json;
    if (!strcmp(json,"[DONE]")) {
      done=true;
      if (firstToken && !serverAnswer) timings[AnswerTime].store(millis()-firstToken);
      publishDialogue(text,false);
      return;
    }
    cJSON *root = cJSON_Parse(json);
    if (!root) { bad = true; return; }
    const cJSON *choices = cJSON_GetObjectItemCaseSensitive(root, "choices");
    const cJSON *choice = cJSON_GetArrayItem(choices, 0);
    const cJSON *delta = cJSON_GetObjectItemCaseSensitive(choice, "delta");
    const char *content = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(delta, "content"));
    if (content && *content) {
      if (!firstToken) {
        firstToken=millis();
        estimatedPrefill.store(true);
        timings[PrefillTime].store(firstToken-modelStart);
        prefillStart.store(0);
        phase(Answer);
      }
      if (text.length() + strlen(content) <= 8192) text += content;
      else bad = true;
      if (millis()-lastPublish>=160) {
        lastPublish=millis();
        publishDialogue(text,false);
      }
    }
    const cJSON *stats=cJSON_GetObjectItemCaseSensitive(root,"timings");
    const cJSON *prompt=cJSON_GetObjectItemCaseSensitive(stats,"prompt_ms");
    const cJSON *generated=cJSON_GetObjectItemCaseSensitive(stats,"predicted_ms");
    if (cJSON_IsNumber(prompt) && prompt->valuedouble>=0 && prompt->valuedouble<INT32_MAX) {
      timings[PrefillTime].store(lround(prompt->valuedouble));
      estimatedPrefill.store(false);
    }
    if (cJSON_IsNumber(generated) && generated->valuedouble>=0 && generated->valuedouble<INT32_MAX) {
      timings[AnswerTime].store(lround(generated->valuedouble));
      serverAnswer=true;
    }
    if (cJSON_GetObjectItemCaseSensitive(root,"error")) bad=true;
    cJSON_Delete(root);
  }
};

void initHttp(HTTPClient &http, VoiceClient &client, const String &url, const char *type) {
  http.begin(client,url);
  http.setConnectTimeout(7000);
  http.setTimeout(60000);
  http.setReuse(false);
  http.addHeader("Content-Type", type);
}

String recognize(const int16_t *pcm,int count) {
  VoiceClient client;
  HTTPClient http;
  initHttp(http, client, String(SpeechBase) + "/asr", "application/octet-stream");
  const int status = http.POST(reinterpret_cast<uint8_t *>(const_cast<int16_t *>(pcm)), count * sizeof(*pcm));
  if (cancelRequested.load()) return {};
  if (status != 200) { Serial.printf("ERROR ASR HTTP %d\n", status); return {}; }
  cJSON *root = cJSON_Parse(http.getString().c_str());
  const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "text"));
  String result = text ? text : "";
  cJSON_Delete(root);
  result.trim();
  return result;
}

String askModel(const String &question) {
  VoiceClient client;
  HTTPClient http;
  const bool agent=useAgent;
  if (agent && agentKey.isEmpty()) {
    Serial.println("ERROR AGENT KEY");
    return {};
  }
  initHttp(http,client,agent ? String(SpeechBase)+"/agent" : String(ModelBase)+"/v1/chat/completions","application/json");
  http.addHeader("Accept","text/event-stream");
  cJSON *request=cJSON_CreateObject();
  if (!request) return {};
  if (agent) {
    if (continueChat && agentSession.isEmpty()) agentSession=newAgentSession();
    http.addHeader("Authorization",String("Bearer ")+agentKey);
    http.addHeader("X-Hermes-Session-Id",continueChat?agentSession:newAgentSession());
    cJSON_AddStringToObject(request,"question",question.c_str());
    Serial.println("BACKEND AGENT");
  } else {
    cJSON_AddStringToObject(request,"model",ModelId);
    cJSON_AddBoolToObject(request,"stream",true);
    cJSON_AddNumberToObject(request,"max_tokens",260);
    cJSON *opts=cJSON_AddObjectToObject(request,"chat_template_kwargs");
    cJSON_AddBoolToObject(opts,"enable_thinking",false);
    cJSON *messages=cJSON_AddArrayToObject(request,"messages");
    appendMessage(messages,"system","Отвечай по-русски кратко, до 80 слов. Ответ будет озвучен. Используй обычный текст без Markdown.");
    const unsigned contextTurns=continueChat?historyCount:0;
    for (unsigned i=0;i<contextTurns;++i) {
      const ChatTurn &turn=history[(historyStart+i)%HistoryLimit];
      appendMessage(messages,"user",turn.question.c_str());
      appendMessage(messages,"assistant",turn.reply.c_str());
    }
    appendMessage(messages,"user",question.c_str());
    Serial.println("BACKEND MODEL");
    Serial.printf("MODEL HISTORY %u\n",contextTurns);
  }
  char *json = cJSON_PrintUnformatted(request);
  cJSON_Delete(request);
  if (!json) return {};
  const uint32_t modelStart=millis();
  prefillStart.store(modelStart);
  phase(Prefill);
  const int status = http.POST(reinterpret_cast<uint8_t *>(json), strlen(json));
  cJSON_free(json);
  if (cancelRequested.load()) return {};
  if (status != 200) { Serial.printf("ERROR MODEL HTTP %d\n", status); return {}; }
  AnswerSink sink(modelStart);
  if (http.writeToStream(&sink) < 0 || !sink.done || sink.bad || cancelRequested.load()) {
    if (!cancelRequested.load()) Serial.println("ERROR MODEL STREAM");
    return {};
  }
  return sink.text;
}

bool playPcm(const int16_t *pcm,int count) {
  phase(Speak);
  bool ok=!cancelRequested.load();
  int16_t frames[512]={};
  if (ok) {
    digitalWrite(Amp,LOW);
    // Keep actual speech behind the amplifier start-up and the DMA queue.
    constexpr int leadFrames=Rate*180/1000;
    for (int offset=0;offset<leadFrames && ok && !cancelRequested.load();offset+=256) {
      const size_t bytes=min(256,leadFrames-offset)*sizeof(int16_t)*2;
      size_t written=0;
      ok=i2s_channel_write(tx,frames,bytes,&written,300)==ESP_OK && written==bytes;
    }
  }
  for (int start=0;start<count/2 && ok && !cancelRequested.load();start+=256) {
    const int n=min(256,count/2-start);
    for (int i=0;i<n;++i) frames[2*i]=frames[2*i+1]=pcm[start+i];
    size_t written=0;
    const esp_err_t error=i2s_channel_write(tx,frames,n*4,&written,300);
    if (error!=ESP_OK || written!=size_t(n*4)) {
      Serial.printf("ERROR I2S %s bytes=%u offset=%d\n",esp_err_to_name(error),unsigned(written),start);
      ok=false;
    }
  }
  ok=ok && !cancelRequested.load();
  if (ok) delay(155);
  ok=ok && !cancelRequested.load();
  digitalWrite(Amp,HIGH);
  if (ok) Serial.printf("DONE PCM %d\n",count);
  return ok;
}

bool synthesizeOnce(const String &text,uint32_t start,bool &retry,bool measure) {
  VoiceClient client;
  HTTPClient http;
  const char *headers[] = {"Content-Type"};
  initHttp(http, client, String(SpeechBase) + "/tts", "application/json");
  http.collectHeaders(headers, 1);
  cJSON *body = cJSON_CreateObject();
  cJSON_AddStringToObject(body, "text", text.c_str());
  char *json = cJSON_PrintUnformatted(body);
  cJSON_Delete(body);
  if (!json) return false;
  const int status = http.POST(reinterpret_cast<uint8_t *>(json), strlen(json));
  cJSON_free(json);
  if (cancelRequested.load()) return false;
  if (status != 200) { Serial.printf("ERROR TTS HTTP %d\n", status); return false; }
  const int count=http.getSize();
  if (count<=0 || count%2 || count>Rate*2*90 || http.header("Content-Type").startsWith("audio/wav")) return false;
  auto *pcm=static_cast<int16_t *>(heap_caps_malloc(count,MALLOC_CAP_SPIRAM));
  if (!pcm) return false;
  NetworkClient *stream=http.getStreamPtr();
  int received=0;
  uint32_t lastData=millis();
  while (stream && received<count && !cancelRequested.load() && millis()-lastData<12000) {
    const int available=stream->available();
    if (available>0) {
      const int read=stream->read(reinterpret_cast<uint8_t *>(pcm)+received,min(4096,min(available,count-received)));
      if (read>0) { received+=read; lastData=millis(); continue; }
    } else if (!stream->connected()) {
      break;
    }
    delay(1);
  }
  http.end();
  if (cancelRequested.load()) { free(pcm); return false; }
  if (received!=count) { retry=true; free(pcm); Serial.printf("ERROR PCM %d/%d\n",received,count); return false; }
  if (measure) {
    timings[TtsTime].store(millis()-start);
    timings[AudioTime].store(uint64_t(count)*1000/(Rate*2));
  }
  Serial.printf("PCM LOADED %d\n",count);
  free(replayPcm);
  replayPcm=pcm;
  replayBytes=count;
  return playPcm(pcm,count);
}

bool synthesize(const String &text,bool measure=true) {
  const uint32_t start=millis();
  bool retry=false;
  if (synthesizeOnce(text,start,retry,measure)) return true;
  if (!retry || cancelRequested.load()) return false;
  Serial.println("RETRY TTS");
  return synthesizeOnce(text,start,retry,measure);
}

void replayTask(void *) {
  const bool cached=replayPcm && replayBytes>0;
  Serial.println(cached?"REPLAY CACHE":"REPLAY TTS");
  const auto savedSleep=WiFi.getSleep();
  if (!cached) WiFi.setSleep(false);
  const bool ok=cached ? playPcm(replayPcm,replayBytes) : synthesize(replayReply,false);
  if (!cached) WiFi.setSleep(savedSleep);
  if (cancelRequested.load()) voiceNotice.store(3);
  else if (!ok) voiceNotice.store(2);
  phase(Idle);
  voiceBusy.store(false);
  vTaskDelete(nullptr);
}

void voiceTask(void *arg) {
  const auto savedSleep=WiFi.getSleep();
  WiFi.setSleep(false);
  const VoiceJob job=arg?*static_cast<VoiceJob *>(arg):VoiceJob{};
  for (auto &value:timings) value.store(-1);
  asrStart.store(0);
  prefillStart.store(0);
  estimatedPrefill.store(false);
  const uint32_t start=millis();
  timingStart.store(start);
  if (job.count) asrStart.store(start);
  const String question=cancelRequested.load() ? String() : job.count ? recognize(job.pcm,job.count) : String("Сколько будет два плюс два?");
  if (job.count) {
    timings[AsrTime].store(millis()-start);
    asrStart.store(0);
  }
  if (!cancelRequested.load() && !question.isEmpty()) {
    publishDialogue(question,true);
    const String reply=askModel(question);
    if (!cancelRequested.load()) {
      if (!reply.isEmpty()) {
        clearReplay();
        replayReply=reply;
        replayAvailable.store(true);
      }
      const bool played=!reply.isEmpty() && synthesize(reply);
      if (!cancelRequested.load()) {
        if (played && continueChat && !useAgent) rememberTurn(question,reply);
        if (!played) {
          voiceNotice.store(2);
          Serial.println("ERROR REPLY OR TTS");
        }
      }
    }
  } else if (!cancelRequested.load()) {
    voiceNotice.store(1);
    Serial.println("NO SPEECH");
  }
  if (cancelRequested.load()) {
    voiceNotice.store(3);
    Serial.println("CANCELLED REQUEST");
  }
  timings[TotalTime].store(millis()-start);
  timingStart.store(0);
  prefillStart.store(0);
  WiFi.setSleep(savedSleep);
  logTimings();
  phase(Idle);
  voiceBusy.store(false);
  vTaskDelete(nullptr);
}
