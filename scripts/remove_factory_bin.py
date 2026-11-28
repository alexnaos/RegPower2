"""
Post-build скрипт PlatformIO: удаляет firmware.factory.bin после сборки.

pioarduino (espressif32) после каждой сборки создаёт firmware.factory.bin —
комбинированный образ (bootloader + таблица разделов + boot_app0 + приложение),
предназначенный только для первичной заливки ПУСТОЙ платы esptool'ом целиком.

Для RegPowerMqtt этот файл опасен: веб-страница OTA (/api/ota) принимает любой
.bin, и factory.bin в ней выглядит подходящим. Но Update пишет файл в app-раздел
(0x10000), при этом первые 64 КБ файла занимает загрузчик — валидное приложение
в слот не попадает, загрузчик не может запустить новый app и откатывается на
прежнюю прошивку. Заливка выглядит успешной, а устройство продолжает работать
на старом коде (инцидент 05.09.2026).

Для OTA-обновления (веб и espota) и для USB-заливки используется только
firmware.bin — поэтому factory.bin сразу удаляется, чтобы его нельзя было
выбрать по ошибке. Скрипт не мешает периферийным задачам: USB-заливка через
`pio run -t upload` использует esptool с правильными сметами и factory.bin
не читает.
"""

Import("env")  # PlatformIO передаёт окружение сборки через SCons

import os


def remove_factory_bin(source, target, env):
    factory = env.subst("$BUILD_DIR/${PROGNAME}.factory.bin")
    if os.path.isfile(factory):
        try:
            os.remove(factory)
            print("[EXTRA] Removed %s (OTA uses %s only)"
                  % (os.path.basename(factory), os.path.basename(target[0].abspath)))
        except OSError as e:
            print("[EXTRA] Could not remove %s: %s" % (factory, e))


# Действие регистрируется после штатного post-action платформы (он создаёт
# factory.bin), поэтому выполняется последним — файл уже существует.
env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", remove_factory_bin)