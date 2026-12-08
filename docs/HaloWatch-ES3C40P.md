# HaloWatch 1.1 на ES3C40P

Порт расположен в соседнем каталоге HaloWatch, исходный коммит c925c5b. Проверено 8 декабря 2026 г. на COM4: ESP32-S3 rev. 0.2, 16 МиБ Quad Flash, 8 МиБ OPI PSRAM. Полный исходный дамп в backups/ES3C40P-original.bin, 16 777 216 байт. SHA-256: 19DE5CE77CE66D7DD2E13076A4362BD61DE5A5256BE75D8697FA711D4AB90393.

## Сборка

Из каталога HaloWatch. Версия Arduino-ESP32 — 3.3.11. При использовании установки проекта задайте ARDUINO_DIRECTORIES_DATA, ARDUINO_DIRECTORIES_DOWNLOADS и ARDUINO_DIRECTORIES_USER относительно соседнего каталога .toolchain.

    arduino-cli compile --libraries libraries --fqbn "esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,FlashMode=qio,USBMode=hwcdc,CDCOnBoot=cdc" --output-dir build/es3c40p HaloWatch
    python tools/halo_music.py HaloWatch

Для подготовки музыки нужен ffmpeg в PATH. Скрипт формирует четыре трека и образ build/music/HaloWatch.bin. Таблица HaloWatch/partitions.csv выделяет для музыки раздел ffat с адресом 0x910000.

## Прошивка

Загрузчик на 0x0 записывайте с заголовком DIO. Принудительный QIO в заголовке при записи через esptool вызвал перезапуски ROM по watchdog на данном экземпляре. Параметр FlashMode=qio при проверенной сборке Arduino сформировал bootloader.bin с заголовком DIO. Не заменяйте этот заголовок на QIO.

Команда для esptool 4.8.1. boot_app0.bin берётся из tools/partitions установленного Arduino-ESP32 3.3.11.

    esptool.exe --chip esp32s3 --port COM4 --baud 921600 write_flash --flash_mode dio --flash_size 16MB 0x0 build/es3c40p/HaloWatch.ino.bootloader.bin 0x8000 build/es3c40p/HaloWatch.ino.partitions.bin 0xe000 PATH_TO_BOOT_APP0.bin 0x10000 build/es3c40p/HaloWatch.ino.bin 0x910000 build/music/HaloWatch.bin

Все записанные блоки проверены esptool. Готовый образ оригинального HaloWatch для Waveshare к этой плате не подходит.

## Проверка и ограничения

- ST7796S работает через SPI 40 МГц. Рендер остаётся в логических координатах 466×466 и масштабируется до 320×320 в центре TFT 320×480 с полями по 80 пикселей. FT6336U преобразует касания обратно в логические координаты. Панель не предоставляет прошивке сигнал TE, поэтому используется программный ритм 30 тиков/с. При больших обновлениях реальная частота ниже.
- По COM4 подтверждены загрузка приложения, 8 МиБ PSRAM, отклик FT6336U на I²C, навигация командами и кадр RGB565 с совпавшей контрольной суммой. После открытия плеера и программного нажатия Play ES8311 инициализировался на 22 050 Гц. Журнал в HaloWatch-ES3C40P-COM4.log.
- Проверка по COM4 не заменяет визуальную оценку ЖК-панели, пальцевой тест ориентации тача и прослушивание динамика. Измерение батареи через GPIO9 проверено по журналу (~4,1 В). Процент приблизительный. Плата не измеряет VBUS сигналом GPIO, поэтому по умолчанию политика сна сохраняет работоспособность USB.
- На плате нет QMI8658 и кнопки PWR. Пробуждение от движения не включено. BOOT и программные команды сна и блокировки сохранены. microSD и микрофон не используются приложением HaloWatch.

Для проверки через USB CDC (115200) отправьте каждую команду с переводом строки. Последовательность для плеера — idle 0, wake, face off, open 2, tap 233 233, log. Повторный tap ставит на паузу. Команда shot возвращает кадр в RGB565. Команды face и idle 15 возвращают обычный режим.
