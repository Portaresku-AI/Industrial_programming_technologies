#!/bin/bash
# Установка tsch в Ubuntu 22.04 / 24.04.
# Запуск из корня проекта:  sudo ./scripts/install.sh
set -euo pipefail

if [ "$(id -u)" -ne 0 ]; then
    echo "Запустите с правами root: sudo $0" >&2
    exit 1
fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ADMIN_USER="${SUDO_USER:-}"

step() { echo -e "\n\033[1;34m==> $*\033[0m"; }

step "1/7 Проверка зависимостей"
MISSING=()
for pkg in build-essential cmake libsqlite3-dev; do
    dpkg -s "$pkg" >/dev/null 2>&1 || MISSING+=("$pkg")
done
if [ ${#MISSING[@]} -gt 0 ]; then
    echo "Устанавливаю: ${MISSING[*]}"
    apt-get update -qq
    apt-get install -y "${MISSING[@]}"
fi

step "2/7 Сборка и модульные тесты"
BUILD="$ROOT/build"
cmake -S "$ROOT" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD" -j"$(nproc)"
(cd "$BUILD" && ctest --output-on-failure)

step "3/7 Системная учётная запись и группа tsch"
if ! getent group tsch >/dev/null; then groupadd --system tsch; fi
if ! id tsch >/dev/null 2>&1; then
    useradd --system --gid tsch --home-dir /var/lib/tsch --no-create-home --shell /usr/sbin/nologin tsch
fi

step "4/7 Установка файлов"
STOPPED=0
if systemctl is-active --quiet tsch; then systemctl stop tsch; STOPPED=1; fi
install -m 0755 "$BUILD/tsch" /usr/local/bin/tsch
install -d -m 0755 /etc/tsch
if [ ! -f /etc/tsch/tsch.conf ]; then
    install -m 0644 "$ROOT/packaging/tsch.conf" /etc/tsch/tsch.conf
else
    echo "/etc/tsch/tsch.conf уже существует — оставляю без изменений"
fi
install -m 0644 "$ROOT/packaging/tsch.service" /etc/systemd/system/tsch.service
install -d -m 0755 /opt/tsch/examples/tasks
install -m 0755 "$ROOT"/examples/tasks/*.sh /opt/tsch/examples/tasks/
install -m 0644 "$ROOT"/examples/*.json /opt/tsch/examples/

step "5/7 Запуск службы"
systemctl daemon-reload
systemctl enable tsch >/dev/null 2>&1
if [ "$STOPPED" -eq 1 ]; then systemctl start tsch; else systemctl restart tsch; fi
for _ in $(seq 1 25); do
    [ -S /run/tsch/tsch.sock ] && break
    sleep 0.2
done
systemctl --no-pager --lines=0 status tsch || true

step "6/7 Права администратора для $ADMIN_USER"
if [ -n "$ADMIN_USER" ] && [ "$ADMIN_USER" != "root" ]; then
    usermod -aG tsch "$ADMIN_USER"
    tsch user add "$ADMIN_USER" --role admin
    echo "Пользователь $ADMIN_USER добавлен в группу tsch и получил роль admin."
    echo "ВАЖНО: перезайдите в систему (или выполните 'newgrp tsch'), чтобы членство в группе вступило в силу."
fi

step "7/7 Готово"
cat <<EOF
Служба:          systemctl status tsch      | журнал: journalctl -u tsch -f
Настройки:       /etc/tsch/tsch.conf
Данные:          /var/lib/tsch (БД tsch.db, журналы задач runs/)
Примеры:         /opt/tsch/examples
Быстрый старт:   tsch import /opt/tsch/examples/pipeline.json && tsch run --wait
Демо-роли:       sudo ./scripts/demo-users.sh
EOF
