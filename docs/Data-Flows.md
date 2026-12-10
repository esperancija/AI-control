# Архитектура и передача данных ES3C40P

## Карта потоков

```mermaid
flowchart LR
    subgraph BOARD["ES3C40P · Wi-Fi 2,4 ГГц"]
        MIC["Встроенный микрофон и VAD"]
        FW["Прошивка · буфер PCM · HTTP/SSE"]
        UI["LCD и касания · плеер · метрики"]
        SP["ES8311 и встроенный динамик"]
        MIC -->|"I²S → PCM mono s16le 16 кГц"| FW
        UI -->|"касания и команды"| FW
        FW -->|"UTF-8 текст, тайминги, JSON-состояние"| UI
        FW -->|"PCM → I²S"| SP
    end

    subgraph AUDIO["Linux 192.168.254.117"]
        GW["AudioGateway :8090 · bot"]
        ASR["faster-whisper · русский"]
        TTS["tiny-voca-ru + FullStress"]
        HERMES["Hermes · 127.0.0.1:8642 · alex"]
        MUSIC["MusicGateway :8091 · alex"]
        MPV["mpv → PipeWire → BlueZ"]
        GW -->|"PCM → текст"| ASR
        GW -->|"текст → PCM"| TTS
        GW -->|"HTTP JSON question → messages, ключ, сессия"| HERMES
        HERMES -->|"SSE delta.content"| GW
        MUSIC -->|"Unix-сокет · JSON IPC"| MPV
        MPV -->|"позиция и состояние · JSON IPC"| MUSIC
    end

    subgraph BAZZEL["bazzel 192.168.254.240"]
        LLM["llama-server :8081 · Vulkan"]
        MON["ModelMonitor :8092 · starosta"]
        WATCH["seeMemory.sh · /proc, /sys, journalctl"]
        MON -->|"локальный GET /slots · JSON"| LLM
        WATCH -->|"кадры терминала · ANSI и UTF-8"| MON
    end

    NAS["NAS 192.168.254.83 · SMB audio"]
    BT["xinrui Audio"]
    HA["Вкладка HA на Jetson · клиент Music API"]

    FW -->|"POST /asr · raw PCM · ≤30 с"| GW
    GW -->|"ASR JSON text"| FW
    FW -->|"POST /tts · JSON text"| GW
    GW -->|"TTS raw PCM s16le 16 кГц mono"| FW
    FW -->|"Agent: POST /agent · JSON question + сессия"| GW
    GW -->|"Agent: SSE текст UTF-8"| FW
    FW -->|"Model: POST /v1/chat/completions · JSON messages"| LLM
    LLM -->|"Model: SSE фрагменты и timings"| FW
    HERMES <-->|"JSON запрос и SSE через :8081/v1"| LLM
    FW <-->|"GET /model-status и /model-occupancy · JSON"| MON
    FW -.->|"резервный GET /health · HTTP статус"| LLM
    FW <-->|"GET каталог, POST команды · JSON"| MUSIC
    HA <-->|"то же состояние, включая seek · JSON"| MUSIC
    NAS -->|"SMB/CIFS · музыкальные файлы"| MPV
    NAS -->|"SMB/CIFS · метаданные файлов и каталог"| MUSIC
    MPV -->|"Bluetooth Classic A2DP · аудиопоток"| BT
```

## От фразы до озвучки

```mermaid
sequenceDiagram
    actor User as Пользователь
    participant P as ESP32
    participant S as Речевой шлюз :8090
    participant H as Hermes :8642 loopback
    participant L as llama-server :8081

    User->>P: Касание микрофона и речь
    Note over P: Буфер PCM, локальный VAD, 2 с тишины, лимит 30 с
    P->>S: POST /asr, Content-Length и raw PCM s16le 16 кГц mono
    S-->>P: JSON text, UTF-8
    alt Режим Model
        P->>L: POST /v1/chat/completions, JSON messages и stream=true
        L-->>P: SSE delta.content и, если доступны, timings
    else Режим Agent
        P->>S: POST /agent, JSON question, ключ устройства и ID сессии
        S->>H: POST /v1/chat/completions, JSON и отдельный серверный ключ
        H->>L: OpenAI-совместимый запрос модели
        L-->>H: Ответ модели
        H-->>S: OpenAI-совместимый SSE
        S-->>P: SSE
    end
    Note over P: Рендер текста по мере получения, сбор финального ответа
    P->>S: POST /tts, JSON text
    S-->>P: application/octet-stream, raw PCM mono s16le 16 кГц
    P-->>User: Голос через встроенный динамик ES8311
```

[Вернуться в Wiki](../Wiki.md).
