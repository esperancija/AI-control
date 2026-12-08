# Речевой шлюз ES3C40P

Шлюз установлен на 192.168.254.117 под пользователем bot в ~/audio-gateway. Приложение использует пользовательскую службу es3c40p-audio.service. Для bot включён linger, поэтому служба запускается после перезагрузки без входа пользователя. Служба привязана к LAN-адресу 192.168.254.117 и TCP-порту 8090. Данные речи обрабатываются на этом сервере. Сетевой доступ к стороннему TTS в работе не требуется.

## Контракт

| Метод | Путь | Запрос | Ответ |
| --- | --- | --- | --- |
| GET | /health | Пустое тело | JSON с моделями, частотой и форматом |
| POST | /asr | PCM signed 16-bit little-endian, моно, 16000 Гц, до 30 с | JSON с полем text. Для тишины строка пустая |
| POST | /tts | application/json, строка text от 1 до 1200 символов | application/octet-stream, PCM signed 16-bit little-endian, моно, 16000 Гц |

Ответы содержат Content-Length. Для запросов требуется Content-Length. Модель речи использует faster-whisper large-v3-turbo, CPU INT8, язык ru и beam 5. Шлюз выравнивает громкость по коротким окнам и распознаёт всю запись без отсечения VAD, чтобы сохранить тихие слова в начале. tiny-voca-ru используется через ONNX, голос F, с локальной моделью контекстных ударений FullStress. Выход TTS преобразуется из нативных 24 кГц в 16 кГц. Запись звука в файл на сервере не ведётся.

## Повторное развёртывание

Копировать файлы каталога в ~/audio-gateway на целевой Ubuntu-машине с Python 3.12. Затем выполнить от имени пользователя службы:

    cd ~/audio-gateway
    python3 -m venv .venv
    .venv/bin/python -m pip install -r requirements.txt
    HF_HUB_DISABLE_XET=1 .venv/bin/python download_models.py
    install -Dm644 es3c40p-audio.service ~/.config/systemd/user/es3c40p-audio.service
    loginctl enable-linger "$USER"
    systemctl --user daemon-reload
    systemctl --user enable --now es3c40p-audio.service

Для другого LAN-адреса изменить переменные AUDIO_BIND и AUDIO_PORT через systemctl --user edit es3c40p-audio.service. Запуск после скачивания весов использует HF_HUB_OFFLINE=1.

    systemctl --user status es3c40p-audio.service
    journalctl --user -u es3c40p-audio.service -f
    curl -fsS http://192.168.254.117:8090/health

smoke_test.py запускает проверку синтеза, распознавания, тишины и потокового ответа LLM, без установки сторонних модулей на компьютере проверки. tiny-voca-ru того же семейства, что у voice.lmchat.ru. Публичный сайт указывает свой checkpoint polish-120k, равенство весов и субъективного качества не установлено.

## Hermes Agent

POST /agent принимает {"question":"..."} и возвращает OpenAI-совместимый SSE. Нужны заголовки Authorization: Bearer с отдельным ключом колонки и X-Hermes-Session-Id с форматом es3c40p- и 24 шестнадцатеричными символами. Шлюз отправляет запрос на http://127.0.0.1:8642/v1/chat/completions модели hermes-agent. Передаётся только распознанный текст. Для маршрута используется локальная адресация, текущие /asr и /tts сохранены.

Для службы используются HERMES_API_KEY и HERMES_DEVICE_KEY из закрытого файла ~/audio-gateway/.hermes.env (права 600), подключённого через systemd drop-in. После смены ключа Hermes обновите HERMES_API_KEY в этом файле и перезапустите es3c40p-audio. Файл с ключами не входит в исходники.
