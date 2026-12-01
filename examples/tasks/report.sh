#!/bin/bash
# Демонстрационная задача: формирование отчёта. Первый аргумент — имя файла отчёта.
OUT="${1:-report.txt}"
SUM=$(awk '{s += $1} END {print s}' data.txt)
{
    echo "Отчёт сформирован: $(date '+%F %T')"
    echo "Запуск: $TSCH_RUN_ID"
    echo "Сумма чисел: $SUM"
} > "$OUT"
echo "report: отчёт записан в \"$OUT\" (сумма = $SUM)"
