#!/bin/bash
# Пошаговая демонстрация tsch для защиты проекта.
# Требует установленной службы (install.sh) и демо-пользователей (demo-users.sh).
# Между шагами — пауза: нажмите Enter.
set -u
EX=/opt/tsch/examples

pause() { echo; read -r -p $'\033[2m── Enter — следующий шаг ──\033[0m' _; clear; }
title() { echo -e "\033[1;34m### $*\033[0m\n"; }
show() { echo -e "\033[1;32m\$ $*\033[0m"; eval "$@"; echo "(код завершения: $?)"; }
last_run() { tsch runs --limit 1 --json | python3 -c 'import json,sys; print(json.load(sys.stdin)[0]["id"])'; }

clear
title "1. Кто я и какая у меня роль"
show tsch whoami
pause

title "2. Загрузка графа из JSON и просмотр"
show tsch import $EX/pipeline.json
show tsch list
pause

title "3. Проверка DAG: цикл обнаруживается до запуска"
show tsch validate
show tsch validate --file $EX/cycle.json
show tsch depend fetch --on report
pause

title "4. Запуск графа с ожиданием результата"
show tsch run --wait
pause

title "5. Мониторинг: история, подробности, вывод задачи, статистика"
RUN=$(last_run)
show tsch runs --limit 5
show tsch show "$RUN"
show tsch logs "$RUN" args_demo
show tsch stats
pause

title "6. Обработка сбоя: A падает, потомки пропускаются, независимая ветвь работает"
show tsch import $EX/failure.json
show tsch run --wait
pause

title "7. Разграничение прав по ролям"
show sudo -u ts_viewer tsch run
show sudo -u ts_editor tsch run
show sudo -u ts_operator tsch remove A
show sudo -u ts_nobody tsch status
show sudo -u ts_operator tsch run --wait --target C
show tsch audit --limit 8
pause

title "8. Сбой службы во время выполнения задачи"
show tsch import $EX/crash_demo.json
show tsch run
RUN=$(last_run)
echo "Ждём, пока стартует долгая задача long..."
for _ in $(seq 1 100); do tsch show "$RUN" | grep -q "long .*Running" && break; sleep 0.2; done
show tsch status
PID=$(systemctl show -p MainPID --value tsch)
show sudo kill -9 "$PID"
echo "Служба убита (PID $PID). Процессы задачи живы:"
show "ps -o pid,ppid,cmd -C bash | grep slow.sh || true"
sleep 3
show "systemctl status tsch --no-pager | head -5"
show "journalctl -u tsch --no-pager -n 6 | grep -E 'восстановлен|запуск службы' || true"
pause

title "9. Запуск доведён до конца после восстановления"
show tsch watch "$RUN"
show tsch show "$RUN"
pause

title "10. Cron-расписание"
show tsch import $EX/pipeline.json
show tsch schedule add every_min --cron "'* * * * *'" --target validate
show tsch schedule list
echo "Ждём срабатывания (до 60 с)..."
BEFORE=$(last_run)
for _ in $(seq 1 65); do [ "$(last_run)" != "$BEFORE" ] && break; sleep 1; done
show tsch runs --limit 3
show tsch schedule remove every_min
echo -e "\n\033[1mДемонстрация завершена.\033[0m"
