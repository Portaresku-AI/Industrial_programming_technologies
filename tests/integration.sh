#!/bin/bash
# Интеграционные (приёмочные) тесты tsch без прав root.
# Служба запускается от текущего пользователя во временном каталоге.
#   ./tests/integration.sh [путь/к/tsch]   (по умолчанию build/tsch)
#   WITH_CRON=1 ./tests/integration.sh       — также проверить cron (ждёт до 70 с)
set -uo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$(realpath "${1:-$ROOT/build/tsch}")"
T="$(mktemp -d /tmp/tsch-it.XXXXXX)"
export TSCH_SOCKET="$T/tsch.sock"
export NO_COLOR=1
PASS=0
FAIL=0
DAEMON_PID=""

cleanup() {
    [ -n "$DAEMON_PID" ] && kill "$DAEMON_PID" 2>/dev/null
    pkill -f "__shim --dir $T" 2>/dev/null
    sleep 0.3
    rm -rf "$T"
}
trap cleanup EXIT

cat > "$T/tsch.conf" <<EOF
socket = $T/tsch.sock
database = $T/tsch.db
runs_dir = $T/runs
default_workdir = $T/work
max_parallel = 2
tick_ms = 100
kill_grace_sec = 2
EOF

# Примеры ссылаются на /opt/tsch — подставляем путь к репозиторию
mkdir -p "$T/examples"
for f in "$ROOT"/examples/*.json; do
    sed "s#/opt/tsch/examples/tasks#$ROOT/examples/tasks#g" "$f" > "$T/examples/$(basename "$f")"
done
chmod +x "$ROOT"/examples/tasks/*.sh

ts() { "$BIN" "$@"; }
pass() { echo "  [ OK ] $1"; PASS=$((PASS + 1)); }
fail() { echo "  [FAIL] $1"; FAIL=$((FAIL + 1)); }
check() { if eval "$2"; then pass "$1"; else fail "$1"; fi; }

start_daemon() {
    "$BIN" daemon --config "$T/tsch.conf" >>"$T/daemon.log" 2>&1 &
    DAEMON_PID=$!
    for _ in $(seq 1 50); do [ -S "$TSCH_SOCKET" ] && ts status >/dev/null 2>&1 && return 0; sleep 0.1; done
    echo "служба не запустилась"; cat "$T/daemon.log"; exit 1
}

# Статус запуска / задачи из JSON
run_status() { ts show "$1" --json | python3 -c 'import json,sys; print(json.load(sys.stdin)["status"])'; }
task_field() {
    ts show "$1" --json | python3 -c '
import json, sys
d = json.load(sys.stdin)
for t in d["tasks"]:
    if t["task"] == sys.argv[1]:
        v = t[sys.argv[2]]
        print("" if v is None else v)' "$2" "$3"
}
wait_run() {  # wait_run <id> <таймаут_с>
    for _ in $(seq 1 $(( $2 * 10 ))); do
        [ "$(run_status "$1")" != "Running" ] && return 0
        sleep 0.1
    done
    return 1
}
last_run_id() { ts runs --limit 1 --json | python3 -c 'import json,sys; print(json.load(sys.stdin)[0]["id"])'; }

echo "== tsch: интеграционные тесты (каталог $T)"
start_daemon

echo "-- Конфигурация через CLI (AT-11)"
ts add A --exe "$ROOT/examples/tasks/echo_args.sh" -- "A" >/dev/null
ts add B --exe "$ROOT/examples/tasks/echo_args.sh" --after A -- "B" >/dev/null
check "add с --after создаёт связь A -> B" '[ "$(ts export | python3 -c "import json,sys; print(json.load(sys.stdin)[\"tasks\"][1][\"dependsOn\"][0])")" = "A" ]'
ts add A --exe /bin/true >/dev/null 2>&1; RC=$?; check "повторный ID отклоняется с кодом 2" '[ $RC -eq 2 ]'
ts depend A --on B >/dev/null 2>&1; RC=$?; check "цикл A -> B -> A отклоняется с кодом 2" '[ $RC -eq 2 ]'
ts depend A --on A >/dev/null 2>&1; RC=$?; check "самозависимость отклоняется" '[ $RC -eq 2 ]'
ts depend B --on X >/dev/null 2>&1; RC=$?; check "неизвестный ID отклоняется" '[ $RC -eq 2 ]'
ts add C --exe relative/path >/dev/null 2>&1; RC=$?; check "относительный путь отклоняется" '[ $RC -eq 2 ]'
ts remove A >/dev/null 2>&1; RC=$?; check "удаление задачи, от которой зависят, запрещено" '[ $RC -eq 2 ]'
ts undepend B --on A >/dev/null && ts remove A >/dev/null && ts remove B >/dev/null
check "после undepend задачи удаляются; list пуст" '[ "$(ts list)" = "Задач нет" ]'
ts validate >/dev/null 2>&1; RC=$?; check "validate пустого графа — код 2" '[ $RC -eq 2 ]'

echo "-- Проверка файлов конфигурации (AT-03, AT-04)"
ts validate --file "$T/examples/cycle.json" >/dev/null 2>&1; RC=$?; check "локальная проверка находит цикл (код 2)" '[ $RC -eq 2 ]'
ts import "$T/examples/cycle.json" >/dev/null 2>&1; RC=$?; check "импорт графа с циклом отклоняется" '[ $RC -eq 2 ]'
echo '{"tasks": [{"id": "A"' > "$T/bad.json"
ts import "$T/bad.json" >/dev/null 2>&1; RC=$?; check "битый JSON отклоняется с кодом 2" '[ $RC -eq 2 ]'
ts validate --file "$T/examples/pipeline.json" >/dev/null; RC=$?; check "pipeline.json корректен" '[ $RC -eq 0 ]'

echo "-- Выполнение графа (AT-01, AT-02, AT-07, AT-09)"
ts import "$T/examples/pipeline.json" >/dev/null
ts run --wait >"$T/run1.out" 2>&1; RC=$?
RUN=$(last_run_id)
check "весь граф выполнен успешно, код 0" '[ $RC -eq 0 ] && [ "$(run_status $RUN)" = "Succeeded" ]'
check "fetch завершилась раньше старта validate (порядок DAG)" \
    '[ "$(task_field $RUN fetch finishedAt)" -le "$(task_field $RUN validate startedAt)" ]'
check "report стартовала после analyze и validate" \
    '[ "$(task_field $RUN analyze finishedAt)" -le "$(task_field $RUN report startedAt)" ]'
check "аргументы с пробелами, & и | переданы буквально (AT-07)" \
    'ts logs $RUN args_demo | grep -q "\[a&b|c\]" && ts logs $RUN args_demo | grep -q "\[\$HOME; echo взлом\]"'
check "flaky успешна со 2-й попытки (retries)" '[ "$(task_field $RUN flaky attempt)" = "2" ] && [ "$(task_field $RUN flaky status)" = "Succeeded" ]'
check "файл отчёта с пробелом в имени создан" '[ -f "$T/work/итоговый отчёт.txt" ]'

echo "-- Обработка сбоя (AT-05)"
ts import "$T/examples/failure.json" >/dev/null
ts run --wait >/dev/null 2>&1; RC=$?
RUN=$(last_run_id)
check "код 1 при Failed/Skipped" '[ $RC -eq 1 ]'
check "A Failed с кодом 7" '[ "$(task_field $RUN A status)" = "Failed" ] && [ "$(task_field $RUN A exitCode)" = "7" ]'
check "B и D Skipped (транзитивно)" '[ "$(task_field $RUN B status)" = "Skipped" ] && [ "$(task_field $RUN D status)" = "Skipped" ]'
check "независимая C выполнена" '[ "$(task_field $RUN C status)" = "Succeeded" ]'

echo "-- Несуществующая программа (AT-06), тайм-аут (AT-08), цель"
ts import "$T/examples/failure.json" >/dev/null
ts edit A --exe /nonexistent/program >/dev/null
ts run --wait --target B >/dev/null 2>&1
RUN=$(last_run_id)
check "запуск по цели включает только A и B" '[ "$(ts show $RUN --json | python3 -c "import json,sys; print(len(json.load(sys.stdin)[\"tasks\"]))")" = "2" ]'
check "ошибка запуска программы видна в причине" 'task_field $RUN A reason | grep -q "не удалось запустить"'
ts edit A --exe "$ROOT/examples/tasks/slow.sh" --timeout 1 -- 30 >/dev/null
ts run --wait --target A >/dev/null 2>&1
RUN=$(last_run_id)
check "тайм-аут останавливает задачу" 'task_field $RUN A reason | grep -q "превышено время"'

echo "-- Отмена запуска (AT-10)"
ts edit A --timeout 0 -- 30 >/dev/null
ts run >/dev/null
RUN=$(last_run_id)
sleep 1
ts cancel "$RUN" >/dev/null
wait_run "$RUN" 10
check "отменённый запуск имеет статус Cancelled" '[ "$(run_status $RUN)" = "Cancelled" ]'
check "B отменена до старта, A остановлена" '[ "$(task_field $RUN B status)" = "Cancelled" ] && [ "$(task_field $RUN A status)" = "Cancelled" ]'

echo "-- Сбой службы во время выполнения задачи (AT-12)"
ts import "$T/examples/crash_demo.json" >/dev/null
ts edit step1 -- 1 >/dev/null
ts edit long -- 4 >/dev/null
ts run >/dev/null
RUN=$(last_run_id)
for _ in $(seq 1 50); do [ "$(task_field $RUN long status)" = "Running" ] && break; sleep 0.1; done
SHIM_PID=$(task_field $RUN long pid)
kill -9 "$DAEMON_PID"; wait "$DAEMON_PID" 2>/dev/null; DAEMON_PID=""
check "после kill -9 службы процесс задачи продолжает работу" 'kill -0 $SHIM_PID 2>/dev/null'
start_daemon
check "служба подхватила выполняющуюся задачу" 'grep -q "подхвачено выполняющихся задач — 1" "$T/daemon.log"'
wait_run "$RUN" 20
check "запуск доведён до конца после восстановления" '[ "$(run_status $RUN)" = "Succeeded" ] && [ "$(task_field $RUN after status)" = "Succeeded" ]'
check "запуск помечен как восстановленный" '[ "$(ts show $RUN --json | python3 -c "import json,sys; print(json.load(sys.stdin)[\"recovered\"])")" = "1" ]'

echo "-- Задача завершилась, пока служба не работала (AT-13)"
ts run >/dev/null
RUN=$(last_run_id)
for _ in $(seq 1 50); do [ "$(task_field $RUN long status)" = "Running" ] && break; sleep 0.1; done
kill -TERM "$DAEMON_PID"; wait "$DAEMON_PID" 2>/dev/null; DAEMON_PID=""
sleep 5  # long (4 с) успевает завершиться без службы
start_daemon
check "итог задачи прочитан из файла результата" 'grep -q "завершились во время простоя — 1" "$T/daemon.log"'
wait_run "$RUN" 20
check "запуск завершён успешно" '[ "$(run_status $RUN)" = "Succeeded" ]'

echo "-- Потеря процесса (AT-14)"
ts run >/dev/null
RUN=$(last_run_id)
for _ in $(seq 1 50); do [ "$(task_field $RUN long status)" = "Running" ] && break; sleep 0.1; done
SHIM_PID=$(task_field $RUN long pid)
kill -9 "$DAEMON_PID"; wait "$DAEMON_PID" 2>/dev/null; DAEMON_PID=""
pkill -9 -P "$SHIM_PID" 2>/dev/null  # имитация перезагрузки ОС: убиваем программу задачи
kill -9 "$SHIM_PID" 2>/dev/null
sleep 0.5
start_daemon
wait_run "$RUN" 10
check "потерянная задача помечена Failed с пояснением" 'task_field $RUN long reason | grep -q "потерян"'
check "зависимая задача пропущена" '[ "$(task_field $RUN after status)" = "Skipped" ]'

echo "-- Мониторинг и аудит (AT-16, AT-17)"
check "status показывает версию службы" 'ts status | grep -q "Служба tsch"'
check "stats содержит статистику задач" 'ts stats | grep -q "long"'
check "журнал аудита фиксирует изменения" 'ts audit --limit 200 | grep -q "task.add"'
check "журнал аудита фиксирует восстановление" 'ts audit --limit 200 | grep -q "recover"'
check "whoami: владелец службы — admin" 'ts whoami | grep -q "admin"'

if [ "${WITH_CRON:-0}" = "1" ]; then
    echo "-- Cron-расписание (AT-18, ожидание до 70 с)"
    ts import "$T/examples/failure.json" >/dev/null
    ts schedule add every_min --cron "* * * * *" --target C >/dev/null
    BEFORE=$(last_run_id)
    for _ in $(seq 1 70); do [ "$(last_run_id)" != "$BEFORE" ] && break; sleep 1; done
    check "расписание создало запуск" '[ "$(last_run_id)" != "$BEFORE" ] && ts runs --limit 1 | grep -q "cron:every_min"'
    ts schedule remove every_min >/dev/null
fi

echo
echo "Итог: успешно $PASS, провалено $FAIL"
[ "$FAIL" -eq 0 ]
