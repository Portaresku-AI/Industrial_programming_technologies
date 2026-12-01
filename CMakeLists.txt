cmake_minimum_required(VERSION 3.16)
project(tsch VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra -Wpedantic)

find_package(SQLite3 REQUIRED)

# Ядро: чистая логика без ОС и БД (граф, план запуска, cron, роли, JSON)
add_library(tsch_core STATIC
  src/common/json.cpp
  src/common/util.cpp
  src/core/task_graph.cpp
  src/core/run_plan.cpp
  src/core/cron.cpp
  src/core/roles.cpp
)
target_include_directories(tsch_core PUBLIC src)

# Системная часть: хранилище, служба, процессы, клиент
add_library(tsch_sys STATIC
  src/common/daemon_config.cpp
  src/common/log.cpp
  src/storage/database.cpp
  src/daemon/process_runner.cpp
  src/daemon/scheduler.cpp
  src/daemon/request_handler.cpp
  src/daemon/server.cpp
  src/daemon/daemon_main.cpp
  src/shim/shim.cpp
  src/client/cli.cpp
)
target_link_libraries(tsch_sys PUBLIC tsch_core SQLite::SQLite3)

add_executable(tsch src/main.cpp)
target_link_libraries(tsch PRIVATE tsch_sys)

# Модульные тесты ядра
enable_testing()
add_executable(tsch_tests
  tests/test_main.cpp
  tests/test_json.cpp
  tests/test_graph.cpp
  tests/test_run_plan.cpp
  tests/test_cron.cpp
  tests/test_roles.cpp
  tests/test_database.cpp
)
target_link_libraries(tsch_tests PRIVATE tsch_sys)
add_test(NAME unit COMMAND tsch_tests)

install(TARGETS tsch RUNTIME DESTINATION bin)
