#!/bin/bash
# Задача, которая падает на первой попытке и успешна на второй (демонстрация retries).
if [ "${TSCH_ATTEMPT:-1}" -lt 2 ]; then
    echo "flaky: попытка $TSCH_ATTEMPT — неудача" >&2
    exit 3
fi
echo "flaky: попытка $TSCH_ATTEMPT — успех"
