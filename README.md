# tsch — планировщик задач с зависимостями

Служба Linux и консольный клиент на **C++17**. tsch запускает задачи (внешние программы)
в порядке графа зависимостей (**DAG**) — вручную или по **cron**-расписанию, разграничивает
права по **ролям**, ведёт **мониторинг** выполнения и **не теряет итоги задач при падении службы**.

> Итоговый проект по дисциплине «Технологии индустриального программирования», РТУ МИРЭА.
> Тема № 4 «Планировщик задач с зависимостями (Task Scheduler)».
> Выполнил: Портареску Артемий Иванович, группа ЭФБО-03-25. Преподаватель: Афонин С. А.

## Документация

| Документ | Содержание |
|---|---|
| [**SRS_tsch.pdf**](docs/SRS_tsch.pdf) ([docx](docs/SRS_tsch.docx)) | Техническое задание: требования по Вигерсу (BR/UR/FR/NFR), User Stories, Story Map, 6 UML-диаграмм, план приёмки и трассировка |
| [**DEPLOY.md**](docs/DEPLOY.md) ([pdf](docs/DEPLOY.pdf)) | Развёртывание: от ВМ Hyper-V до сценария демонстрации |
| [**EXPLANATION.md**](docs/EXPLANATION.md) ([pdf](docs/EXPLANATION.pdf)) | Как всё устроено: архитектура, алгоритмы, восстановление, вопросы к защите |
| [docs/uml/](docs/uml) | Исходники диаграмм PlantUML и PNG |

## Возможности

- **Граф задач (DAG):** добавление, изменение и удаление задач и зависимостей командами или импортом JSON; проверка циклов при каждом изменении с выводом пути цикла (`A -> B -> C -> A`).
- **Выполнение:** весь граф или цель с её предшественниками (`--target`); параллельно до `max_parallel` задач; тайм-ауты, повторы, отмена; запуск через `execv` без командной оболочки.
- **Сбой задачи:** зависимые задачи пропускаются (`Skipped`), независимые ветви продолжают работу.
- **Расписание:** cron-выражения из 5 полей и макросы `@hourly`, `@daily`, `@weekly`, `@monthly`, `@yearly`.
- **Роли:** `viewer`, `operator`, `editor`, `admin`; пользователь определяется ядром Linux (`SO_PEERCRED`); журнал аудита всех изменений и отказов.
- **Мониторинг:** `status`, `watch` (обновление в реальном времени), `runs`, `show`, `logs`, `stats`.
- **Восстановление:** задачи переживают `kill -9` службы; после автоперезапуска systemd служба забирает итоги или подхватывает выполняющиеся процессы.

## Архитектура

![Диаграмма развёртывания](docs/uml/06_deployment.png)

Один исполняемый файл работает в трёх режимах:

| Режим | Команда | Роль |
|---|---|---|
| Клиент | `tsch <команда>` | отправляет запрос службе через Unix-сокет `/run/tsch/tsch.sock` |
| Служба | `tsch daemon` (systemd) | хранит граф, роли, историю в SQLite; проверяет права; запускает задачи |
| Надзиратель | `tsch __shim` | ведёт одну задачу: `execv`, тайм-аут, вывод в журнал, итог в файл `.exit` |

Надзиратель работает в отдельной сессии, а в юните стоит `KillMode=process`, поэтому падение службы
не прерывает задачи. Каждый шаг пишется в SQLite (WAL), итог задачи — атомарно в файл. После
перезапуска служба сверяет PID и время старта процесса из `/proc` и либо применяет итог, либо
подхватывает живой процесс, либо помечает задачу как потерянную.

## Быстрый старт (Ubuntu 22.04 / 24.04)

```bash
git clone https://github.com/Portaresku-AI/Industrial_programming_technologies tsch && cd tsch
chmod +x scripts/*.sh tests/*.sh examples/tasks/*.sh   # нужно, если проект скачан архивом ZIP
sudo timedatectl set-timezone Europe/Moscow   # cron считается по местному времени
sudo ./scripts/install.sh                      # зависимости, сборка, тесты, служба systemd
newgrp tsch                                    # или перезайти в систему

tsch import /opt/tsch/examples/pipeline.json   # пример графа
tsch validate
tsch run --wait
tsch watch                                     # мониторинг (Ctrl+C — выход)
```

Демонстрационные пользователи для ролей и пошаговый показ:
```bash
sudo ./scripts/demo-users.sh     # ts_viewer, ts_editor, ts_operator, ts_nobody
./scripts/demo.sh                # 10 шагов, пауза — Enter
```

## Команды по ролям

| Роль | Команды |
|---|---|
| **viewer** (все роли) | `status`, `watch`, `runs`, `show`, `logs`, `stats`, `list`, `validate`, `export`, `schedule list`, `whoami` |
| **editor** | + `add`, `edit`, `remove`, `depend`, `undepend`, `import`, `schedule add`, `schedule remove` |
| **operator** | + `run`, `cancel`, `schedule enable`, `schedule disable` |
| **admin** | всё + `user list/add/remove`, `audit` |

`root` и учётная запись службы `tsch` всегда имеют роль `admin`. Конфигуратор не может запускать задачи,
а оператор — менять граф (разделение обязанностей). Полный синтаксис: `tsch help`.

Пример цепочки:
```bash
tsch add prepare --exe /opt/tsch/examples/tasks/prepare.sh
tsch add check   --exe /opt/tsch/examples/tasks/check.sh  --after prepare
tsch add report  --exe /opt/tsch/examples/tasks/report.sh --after check -- "итоговый отчёт.txt"
tsch schedule add nightly --cron "0 3 * * *" --target report
```

Коды завершения: `0` успех, `1` в запуске есть Failed/Skipped/Cancelled, `2` ошибка команды или
конфигурации, `3` внутренняя ошибка, `4` доступ запрещён, `5` служба недоступна.

## Тестирование

```bash
cmake -S . -B build && cmake --build build -j
(cd build && ctest --output-on-failure)   # модульные тесты
./tests/integration.sh                     # интеграционные: служба во временном каталоге, без root
WITH_CRON=1 ./tests/integration.sh         # + проверка cron (~1 мин)
```

Результаты на Ubuntu 24.04.5 LTS (ВМ Hyper-V, GCC 13.3, systemd 255):

| Набор | Результат |
|---|---|
| Модульные тесты (граф, план запуска, cron, роли, JSON, БД) | 32 / 32 |
| Интеграционные проверки (порядок, ошибки, тайм-аут, повторы, отмена, `kill -9`, восстановление, cron) | 42 / 42 |
| Роли на установленной службе | отказы с кодом 4, записи в аудите |
| `kill -9` службы systemd во время задачи | перезапуск за 2,2 с, задача подхвачена, запуск завершён |

## Структура репозитория

```
src/core/       граф (DFS, алгоритм Кана), план запуска, cron, роли — без зависимостей от ОС
src/common/     собственный JSON, утилиты, журнал, настройки
src/storage/    SQLite: схема, транзакции
src/daemon/     служба: сокет и SO_PEERCRED, проверка прав, планировщик, процессы
src/shim/       процесс-надзиратель задачи
src/client/     консольный клиент
tests/          модульные тесты (свой мини-фреймворк) и integration.sh
packaging/      юнит systemd и tsch.conf
scripts/        install.sh, uninstall.sh, demo-users.sh, demo.sh
examples/       примеры графов (pipeline, failure, cycle, crash_demo) и задач
docs/           SRS, инструкция, пояснение, UML, инструменты сборки документации
```

## Зависимости

Только `build-essential`, `cmake` (≥ 3.16) и `libsqlite3-dev`. Алгоритмы графа, cron, JSON,
диспетчеризации и тестовый фреймворк реализованы самостоятельно.
