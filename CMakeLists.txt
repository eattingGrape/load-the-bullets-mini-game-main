cmake_minimum_required(VERSION 3.16)
project(cowboy_showdown LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(nlohmann_json REQUIRED)

# Boost 1.90 起 Boost.System 是纯头文件，没有 libboost_system / 子组件配置，
# 因此只要求头文件目标 Boost::headers。
if(POLICY CMP0167)
  cmake_policy(SET CMP0167 NEW)
endif()
find_package(Boost 1.74 REQUIRED)

find_path(MYSQL_INCLUDE_DIR NAMES mysql.h PATH_SUFFIXES mysql mariadb)
find_library(MYSQL_CLIENT_LIB NAMES mysqlclient mariadb libmysql)
if(NOT MYSQL_INCLUDE_DIR OR NOT MYSQL_CLIENT_LIB)
  message(FATAL_ERROR
    "未找到 MySQL 客户端库。请安装 libmysqlclient-dev 或 libmariadb-dev。")
endif()

# 非网络逻辑（规则、存储、认证、工具），被服务器与各测试共用。
add_library(cowboy_core STATIC
  src/auth/AuthService.cpp
  src/config/Config.cpp
  src/db/DbService.cpp
  src/db/LeaderboardRepository.cpp
  src/db/UserRepository.cpp
  src/game/Bot.cpp
  src/game/Mode.cpp
  src/game/Rules.cpp
  src/protocol/Json.cpp
  src/protocol/Message.cpp
  src/util/Crypto.cpp
  src/util/Log.cpp
  src/util/Time.cpp
)
target_include_directories(cowboy_core
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${MYSQL_INCLUDE_DIR}
)
target_link_libraries(cowboy_core PUBLIC
  Boost::headers
  Threads::Threads
  OpenSSL::SSL
  OpenSSL::Crypto
  nlohmann_json::nlohmann_json
  ${MYSQL_CLIENT_LIB}
)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(cowboy_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(cowboy_server
  src/main.cpp
  src/app/Application.cpp
  src/game/Room.cpp
  src/game/RoomManager.cpp
  src/net/HttpServer.cpp
  src/net/WsServer.cpp
  src/net/WsSession.cpp
)
target_link_libraries(cowboy_server PRIVATE cowboy_core)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(cowboy_server PRIVATE -Wall -Wextra -Wpedantic)
endif()

enable_testing()

# T1：规则引擎单测（纯函数，不连库）。
add_executable(rules_test tests/rules_test.cpp)
target_link_libraries(rules_test PRIVATE cowboy_core)
add_test(NAME rules_test COMMAND rules_test)

# T2：认证校验与密码哈希单测（不连库）。
add_executable(auth_test tests/auth_test.cpp)
target_link_libraries(auth_test PRIVATE cowboy_core)
add_test(NAME auth_test COMMAND auth_test)

# T2：数据库集成测试（需要 MySQL；连不上时以 77 退出，ctest 视为 SKIP）。
add_executable(db_test tests/db_test.cpp)
target_link_libraries(db_test PRIVATE cowboy_core)
add_test(NAME db_test COMMAND db_test)
set_tests_properties(db_test PROPERTIES SKIP_RETURN_CODE 77)

# P1：协议模型与 JSON 校验单测。
add_executable(protocol_test tests/protocol_test.cpp)
target_link_libraries(protocol_test PRIVATE cowboy_core)
add_test(NAME protocol_test COMMAND protocol_test)

add_executable(bot_test tests/bot_test.cpp)
target_link_libraries(bot_test PRIVATE cowboy_core)
add_test(NAME bot_test COMMAND bot_test)

# P1：真实 WebSocket 帧、心跳、10 连接与优雅退出集成测试。
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_test(NAME ws_protocol_integration
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ws_protocol_integration.py
            $<TARGET_FILE:cowboy_server> ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(ws_protocol_integration PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 70)
  add_test(NAME ws_game_integration
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ws_game_integration.py
            $<TARGET_FILE:cowboy_server> ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(ws_game_integration PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 180)
  add_test(NAME ws_match_integration
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ws_match_integration.py
            $<TARGET_FILE:cowboy_server> ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(ws_match_integration PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 180)
  add_test(NAME ws_concurrency_integration
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/ws_concurrency_integration.py
            $<TARGET_FILE:cowboy_server> ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(ws_concurrency_integration PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 90)
  add_test(NAME http_security_integration
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/http_security_integration.py
            $<TARGET_FILE:cowboy_server> ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(http_security_integration PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 40)
endif()
