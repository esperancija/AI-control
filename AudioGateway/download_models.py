from huggingface_hub import snapshot_download

snapshot_download("egnch/tiny-voca-ru", local_dir="models/tiny-voca", revision="406538817cc365e55b6571c12b81ca74e4cb878c",
                  allow_patterns=["*.json", "*.onnx", "*/*json", "*/*.onnx", "phonemizer/*"])
snapshot_download("mobiuslabsgmbh/faster-whisper-large-v3-turbo",
                  local_dir="models/whisper", revision="0a363e9161cbc7ed1431c9597a8ceaf0c4f78fcf",
                  allow_patterns=["config.json", "model.bin", "preprocessor_config.json",
                                  "tokenizer.json", "vocabulary.json", "vocabulary.txt"])

