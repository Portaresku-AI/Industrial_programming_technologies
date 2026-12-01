#!/bin/bash
# Демонстрационная задача: проверка данных. Код 1, если data.txt отсутствует или пуст.
echo "check: проверяю data.txt"
sleep "${1:-1}"
if [ ! -s data.txt ]; then
    echo "check: ОШИБКА — data.txt отсутствует или пуст" >&2
    exit 1
fi
echo "check: в файле $(wc -l < data.txt) строк — данные корректны"
