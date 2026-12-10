#pragma once
#include <esp_vad.h>

class VoicePause {
public:
  static constexpr int FrameMs=20;
  static constexpr int FrameSamples=Rate*FrameMs/1000;
  static constexpr int PauseFrames=2000/FrameMs;

  explicit VoicePause(bool enabled): detector(enabled ? vad_create(VAD_MODE_3) : nullptr) {}

  VoicePause(const VoicePause &)=delete;
  VoicePause &operator=(const VoicePause &)=delete;

  ~VoicePause() {
    if (detector) vad_destroy(detector);
  }

  bool available() const { return detector!=nullptr; }
  int speechFrames() const { return voiced; }
  int lastSpeechMs() const { return lastSpeech*FrameMs; }

  bool push(const int16_t *input,int samples) {
    if (!detector) return false;
    while (samples) {
      const int count=min(samples,FrameSamples-pending);
      memcpy(frame+pending,input,count*sizeof(*input));
      pending+=count;
      input+=count;
      samples-=count;
      if (pending!=FrameSamples) continue;
      pending=0;
      ++processed;
      const bool speech=vad_process(detector,frame,Rate,FrameMs)==VAD_SPEECH;
      recent=((recent<<1)|unsigned(speech))&0x7f;
      if (speech && __builtin_popcount(recent)>=5) {
        ++voiced;
        lastSpeech=processed;
      }
      if (lastSpeech && processed-lastSpeech>=PauseFrames) return true;
    }
    return false;
  }

private:
  vad_handle_t detector;
  int16_t frame[FrameSamples];
  int pending=0,processed=0,voiced=0,lastSpeech=0;
  unsigned recent=0;
};
