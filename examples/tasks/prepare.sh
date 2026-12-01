#!/bin/bash
# Демонстрационная задача: «загрузка» исходных данных.
# Пишет 100 чисел в data.txt в рабочем каталоге задачи.
set -e
echo "prepare: run=$TSCH_RUN_ID task=$TSCH_TASK_ID, каталог $(pwd)"
sleep "${1:-2}"
seq 1 100 > data.txt
echo "prepare: создан data.txt ($(wc -l < data.txt) строк)"
