#pragma once

constexpr int ModelRows=23;
String modelLines[ModelRows],modelReply;
std::atomic<bool> modelBusy{false},modelReady{false};
uint32_t modelPollAt=0;
int modelColumn=0;
bool modelQueryDashboard=false;
ModelAvailability modelAvailabilityReply=ModelAvailability::Offline;

String fetchModelStatus(bool dashboard) {
  NetworkClient client;
  HTTPClient http;
  http.begin(client,dashboard?"http://192.168.254.240:8092/model-status":
                              "http://192.168.254.240:8092/model-occupancy");
  http.setConnectTimeout(1500);
  http.setTimeout(3000);
  if (http.GET()!=200 || http.getSize()<1 || http.getSize()>8192) return "";
  return http.getString();
}

bool modelHealthReady() {
  NetworkClient client;
  HTTPClient http;
  http.begin(client,"http://192.168.254.240:8081/health");
  http.setConnectTimeout(1500);
  http.setTimeout(1500);
  return http.GET()==200;
}

ModelAvailability fetchModelAvailability() {
  const String body=fetchModelStatus(false);
  cJSON *root=cJSON_Parse(body.c_str());
  const auto status=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root,"model"));
  const bool busy=status && !strcmp(status,"busy");
  const bool ready=status && !strcmp(status,"ready");
  cJSON_Delete(root);
  if (busy) return ModelAvailability::Busy;
  return ready || modelHealthReady() ? ModelAvailability::Ready : ModelAvailability::Offline;
}

void queryModelStatus(void *) {
  if (modelQueryDashboard) modelReply=fetchModelStatus(true);
  else modelAvailabilityReply=fetchModelAvailability();
  modelReady.store(true);
  modelBusy.store(false);
  vTaskDelete(nullptr);
}

void paintModelLine(int i) {
  const int y=43+i*11;
  rectangle(4,y,472,10,bg());
  const String line=modelLines[i].substring(modelColumn);
  label(4,y,line,i==0 || i==17?wireColor(137,231,207):fg(),bg(),1);
}

void showModelStatus() {
  menuPage=false;
  modelPage=true;
  modelPollAt=millis()-1000;
  modelColumn=0;
  for (auto &row:modelLines) row="";
  modelLines[0]="Loading model status...";
  rectangle(0,0,Width,Height,bg());
  label(8,10,"MODEL STATUS",fg(),bg());
  paintWifiBadge(333,7);
  key(409,5,60,31,"BACK",false,1);
  key(8,296,54,22,"<<",false,1);
  key(67,296,54,22,">>",false,1);
  paintModelLine(0);
}

void touchModelStatus(int x,int y) {
  if (x>=405 && y<39) { showHome(); return; }
  if (y<296 || x<8 || x>=121) return;
  const int next=constrain(modelColumn+(x<65?-20:20),0,40);
  if (next==modelColumn) return;
  modelColumn=next;
  for (int i=0;i<ModelRows;++i) paintModelLine(i);
}

void updateModelAvailability(ModelAvailability availability) {
  const ModelAvailability previous=modelMicStatus();
  remoteModelAvailability=availability;
  if (previous!=modelMicStatus() && !setupPage && !audioPage && !menuPage &&
      !chatPage && !musicPage && !modelPage) {
    paint(false);
    paintHomeStatus();
  }
}

void pollModelStatus() {
  const bool connected=WiFi.status()==WL_CONNECTED;
  if (modelReady.load()) {
    if (!modelQueryDashboard) {
      updateModelAvailability(connected?modelAvailabilityReply:ModelAvailability::Offline);
    } else if (modelPage) {
      cJSON *root=cJSON_Parse(modelReply.c_str());
      const cJSON *rows=cJSON_GetObjectItemCaseSensitive(root,"rows");
      for (int i=0;i<ModelRows;++i) {
        const auto text=cJSON_GetStringValue(cJSON_GetArrayItem(rows,i));
        String line=text?text:i==0?(root?"Waiting for first sample...":"Model monitor unavailable"):"";
        line.replace("\xc2\xb0","");
        if (line==modelLines[i]) continue;
        modelLines[i]=line;
        paintModelLine(i);
      }
      cJSON_Delete(root);
    }
    modelReply="";
    modelReady.store(false);
  }
  const bool watchHome=!setupPage && !audioPage && !menuPage && !chatPage && !musicPage &&
    !useAgent && state==Idle;
  if (!connected) {
    updateModelAvailability(ModelAvailability::Offline);
    return;
  }
  if ((!watchHome && !modelPage) || modelBusy.load() || modelReady.load() ||
      millis()-modelPollAt<1000) return;
  modelQueryDashboard=modelPage;
  modelPollAt=millis();
  modelBusy.store(true);
  if (xTaskCreatePinnedToCore(queryModelStatus,"model-status",8192,nullptr,2,nullptr,0)!=pdPASS)
    modelBusy.store(false);
}
