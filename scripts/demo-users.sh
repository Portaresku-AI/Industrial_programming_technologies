#!/bin/bash
# Создаёт демонстрационных пользователей ОС и назначает им роли tsch.
# Пользователи без пароля для входа: действовать от их имени — через sudo -u.
#   sudo -u ts_editor   tsch add ...    (конфигуратор)
#   sudo -u ts_operator tsch run        (оператор)
#   sudo -u ts_viewer   tsch status     (наблюдатель)
set -euo pipefail
if [ "$(id -u)" -ne 0 ]; then
    echo "Запустите с правами root: sudo $0" >&2
    exit 1
fi

declare -A ROLES=([ts_editor]=editor [ts_operator]=operator [ts_viewer]=viewer)
for u in ts_editor ts_operator ts_viewer; do
    if ! id "$u" >/dev/null 2>&1; then
        useradd --create-home --shell /bin/bash "$u"
        passwd -l "$u" >/dev/null  # вход по паролю отключён
    fi
    usermod -aG tsch "$u"
    tsch user add "$u" --role "${ROLES[$u]}"
done

# Пользователь без роли — для демонстрации отказа в доступе
if ! id ts_nobody >/dev/null 2>&1; then
    useradd --create-home --shell /bin/bash ts_nobody
    passwd -l ts_nobody >/dev/null
fi
usermod -aG tsch ts_nobody

echo
tsch user list
cat <<'EOF'

Проверка разграничения прав:
  sudo -u ts_viewer   tsch run              # отказ: viewer не может запускать
  sudo -u ts_editor   tsch run              # отказ: editor не может запускать
  sudo -u ts_operator tsch run --wait       # успех
  sudo -u ts_operator tsch remove report    # отказ: operator не может менять граф
  sudo -u ts_nobody   tsch status           # отказ: роль не назначена
  tsch audit                                # администратор видит все попытки
EOF
