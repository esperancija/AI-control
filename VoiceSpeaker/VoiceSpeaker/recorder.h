#pragma once

constexpr size_t CaptureBlockFrames=256;
struct CaptureStats {
  int count=0;
  uint32_t firstUs=0, captureUs=0, maxGapUs=0, overruns=0;
  unsigned errors=0;
};

TaskHandle_t recorderTask;
SemaphoreHandle_t recorderReady,recorderDone;
std::atomic<bool> recordingActive{false};
bool recordingStarted;
int16_t *captureTarget;
uint32_t captureRequestedUs;
CaptureStats captureStats;
volatile uint32_t captureOverruns;

bool IRAM_ATTR onCaptureOverrun(i2s_chan_handle_t, i2s_event_data_t *,void *) {
  captureOverruns=captureOverruns+1;
  return false;
}

void recordAudio(void *) {
  int16_t block[CaptureBlockFrames*2];
  for (;;) {
    ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
    const uint32_t requested=captureRequestedUs;
    auto *target=captureTarget;
    CaptureStats stats;
    captureOverruns=0;
    recordingStarted=i2s_channel_enable(rx)==ESP_OK;
    const uint32_t enabled=micros();
    recordingActive.store(recordingStarted);
    xSemaphoreGive(recorderReady);
    if (!recordingStarted) continue;
    uint32_t previous=enabled;
    while (recordingActive.load() && stats.count<MaxSamples) {
      size_t bytes=0;
      const auto error=i2s_channel_read(rx,block,sizeof(block),&bytes,24);
      if (error!=ESP_OK && error!=ESP_ERR_TIMEOUT) {
        ++stats.errors;
        break;
      }
      if (!bytes) {
        ++stats.errors;
        continue;
      }
      const uint32_t readAt=micros();
      if (!stats.count) stats.firstUs=readAt-requested;
      else stats.maxGapUs=max(stats.maxGapUs,readAt-previous);
      previous=readAt;
      const int count=min(int(bytes/(sizeof(int16_t)*2)),MaxSamples-stats.count);
      // The ES8311 puts its mono ADC on the left slot; the right slot is muted.
      for (int i=0;i<count;++i) target[stats.count++]=block[i*2];
    }
    const uint32_t ended=micros();
    i2s_channel_disable(rx);
    stats.captureUs=ended-enabled;
    stats.overruns=captureOverruns;
    captureStats=stats;
    recordingActive.store(false);
    xSemaphoreGive(recorderDone);
  }
}

bool initRecorder() {
  i2s_event_callbacks_t callbacks={};
  callbacks.on_recv_q_ovf=onCaptureOverrun;
  if (i2s_channel_register_event_callback(rx,&callbacks,nullptr)!=ESP_OK) return false;
  recorderReady=xSemaphoreCreateBinary();
  recorderDone=xSemaphoreCreateBinary();
  return recorderReady && recorderDone &&
         xTaskCreatePinnedToCore(recordAudio,"mic-rx",4096,nullptr,5,&recorderTask,1)==pdPASS;
}

bool beginRecording(int16_t *target,uint32_t requested) {
  captureTarget=target;
  captureRequestedUs=requested;
  xTaskNotifyGive(recorderTask);
  xSemaphoreTake(recorderReady,portMAX_DELAY);
  return recordingStarted;
}

CaptureStats endRecording() {
  recordingActive.store(false);
  xSemaphoreTake(recorderDone,portMAX_DELAY);
  return captureStats;
}
