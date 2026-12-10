# Развёртывание сервисов ES3C40P

Имена пользователей, адреса и пути ниже соответствуют рабочей установке. При переносе меняйте настройки сервера и URL в прошивке вместе. На рабочем ПК со средствами сборки фоновые службы не требуются. Карту соединений и форматы данных см. в [диаграмме](Data-Flows.md).

## 1. llama-server на bazzel

Исходники закреплены в подмодуле upstream/llama.cpp. На проверенной машине служба llama-server.service запускается от пользователя starosta. Используется сборка Vulkan b12977, commit 1579b0254, с моделью Qwen4-35B-A3B-VAL-APEX-NanoPlus-V3. Рабочий бинарник расположен в /var/lib/llama-gui/llama-builds/b12977/ubuntu-vulkan-x64/bin/llama-server. Веса GGUF и конфигурация выбранного профиля зависят от машины и хранятся отдельно.

Для своей установки подготовьте Vulkan-сборку с GGUF-файлами обоих шардов. Задайте порт 8081, LAN-привязку, чат-шаблон Jinja и доступ к /slots. Параметры, подтверждённые в работающем процессе — контекст 133000, parallel 1, кэш K/V q4_0 и n-cpu-moe 3. Прошивка отправляет идентификатор IsValorum/Qwen4-35B-A3B-VAL-APEX-NanoPlus-V3-GGUF. При смене модели проверьте алиас API, константу ModelId в voice_net.h и имя модели в Hermes.

```sh
systemctl --user status llama-server.service
curl -fsS http://127.0.0.1:8081/health
curl -fsS http://127.0.0.1:8081/slots
```

## 2. Hermes и речевой шлюз на .117

Hermes закреплён в upstream/hermes-agent. На .117 установлен под alex и запускается пользовательской службой hermes-gateway.service командой hermes gateway run. Рабочий каталог — /home/alex/.hermes. В установке API Server включён на 127.0.0.1:8642 и защищён отдельным ключом. Параметры API_SERVER_HOST, API_SERVER_PORT и API_SERVER_KEY задаются в окружении Hermes. Провайдер в конфигурации Hermes направлен на http://192.168.254.240:8081/v1 и использует идентификатор модели из предыдущего раздела. Установка, включение платформы API Server и настройка провайдера описаны в документации закреплённой ревизии Hermes.

Установите AudioGateway от bot по [его инструкции](../AudioGateway/README.md). Для режима Agent добавьте пользовательский systemd drop-in из [agent.conf.example](../AudioGateway/agent.conf.example). Создайте на сервере ~/audio-gateway/.hermes.env с правами 600 и двумя значениями HERMES_API_KEY и HERMES_DEVICE_KEY. Первое совпадает с ключом сервера Hermes, второе — отдельный ключ устройства, вводимый через AGENTKEY на USB. После правок выполните systemctl --user daemon-reload и перезапустите es3c40p-audio.service.

```sh
systemctl --user status es3c40p-audio.service
curl -fsS http://192.168.254.117:8090/health
```

## 3. NAS, Bluetooth и MusicGateway на .117

На Linux-сервере нужны Python 3, mpv, cifs-utils, BlueZ, PipeWire/WirePlumber и pactl. MusicGateway работает как alex, поскольку этот пользователь владеет звуковой сессией PipeWire. Используется Bluetooth Sink xinrui Audio с адресом 00:13:EF:D2:CB:2C. При замене колонки задайте её MAC в ADDRESS в player.py. Выберите и подключите устройство в BlueZ и проверьте, что pactl list short sinks под пользователем службы показывает соответствующий bluez_output.

Создайте на сервере закрытый файл /home/bot/music-gateway/.smb с двумя строками username и password в формате credentials mount.cifs, с правами 600. Скопируйте [шаблон mount-unit](../MusicGateway/music-nas.mount) в /etc/systemd/system под именем mnt-es3c40p\x2dmusic.mount. Затем включите монтирование. Unit задаёт чтение, uid/gid владельца алексовой звуковой сессии 1000 и запрещает исполнение файлов из NAS.

```sh
sudo systemctl daemon-reload
sudo systemctl enable --now 'mnt-es3c40p-music.mount'
findmnt /mnt/es3c40p-music
```

Установите player.py в /home/alex/music-gateway и es3c40p-music.service в ~/.config/systemd/user пользователя alex. Затем от alex в его пользовательской сессии выполните следующие команды.

```sh
systemctl --user daemon-reload
systemctl --user enable --now es3c40p-music.service
curl -fsS 'http://192.168.254.117:8091/music?offset=0'
```

Порт и адрес можно переопределить через MUSIC_PORT и MUSIC_BIND. Подключение CIFS проверяется при запуске. При временной недоступности NAS systemd повторяет запуск. При работающей службе запрос scan перечитывает каталог.

## 4. Монитор модели на bazzel

Рабочий монитор использует Python 3 и Bash. Скопируйте [seeMemory.sh](../ModelMonitor/seeMemory.sh) в /home/starosta/seeMemory.sh. Скопируйте model_monitor.py в ~/.local/share/es3c40p-monitor и es3c40p-monitor.service в ~/.config/systemd/user для starosta. Службе нужен доступ к пользовательскому журналу llama-server.service. Для изменения списка клиентов укажите MONITOR_CLIENTS через пользовательский systemd drop-in, в виде списка IP через запятую. При другом адресе bazzel измените привязку в model_monitor.py и адреса в model_status_ui.h.

```sh
systemctl --user daemon-reload
systemctl --user enable --now es3c40p-monitor.service
curl -fsS http://192.168.254.240:8092/model-occupancy
curl -fsS http://192.168.254.240:8092/model-status
```

Первый вызов /model-status запускает сбор метрик. Повторите вызов после первого кадра. На нынешней машине у starosta и bot включён linger. MusicGateway пользуется звуковой сессией alex.

## Проверка с платы

Подключите ESP32 к Wi-Fi 2,4 ГГц. Проверьте голос от ASR до TTS в обоих режимах, страницу каталога Music и звук на xinrui Audio. Откройте иконку графика и убедитесь, что меняется время кадра. Через USB на 115200 можно проверить PING, BACKEND, MUSIC STATUS, MODEL STATUS и MODEL OCCUPANCY. При смене DHCP-адреса ESP32 обновите MONITOR_CLIENTS либо закрепите адрес платы на роутере.

[Вернуться в Wiki](../Wiki.md).
