#!/bin/bash
# Удаление tsch. По умолчанию данные (/var/lib/tsch) сохраняются;
# с ключом --purge удаляются также данные, настройки и демо-пользователи.
set -euo pipefail
if [ "$(id -u)" -ne 0 ]; then
    echo "Запустите с правами root: sudo $0 [--purge]" >&2
    exit 1
fi
systemctl disable --now tsch 2>/dev/null || true
rm -f /etc/systemd/system/tsch.service /usr/local/bin/tsch
systemctl daemon-reload
rm -rf /opt/tsch
if [ "${1:-}" = "--purge" ]; then
    rm -rf /var/lib/tsch /etc/tsch /run/tsch
    for u in ts_editor ts_operator ts_viewer ts_nobody; do
        id "$u" >/dev/null 2>&1 && userdel -r "$u" 2>/dev/null || true
    done
    id tsch >/dev/null 2>&1 && userdel tsch || true
    getent group tsch >/dev/null && groupdel tsch || true
    echo "tsch удалён полностью."
else
    echo "tsch удалён. Данные сохранены в /var/lib/tsch (удалить: sudo $0 --purge)."
fi
