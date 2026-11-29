cmake_minimum_required(VERSION 3.20)
project(proxy_cpp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

add_library(netcore
  src/socket.cpp
  src/http_request.cpp
  src/http_response.cpp
  src/cache_policy.cpp
  src/lru_cache.cpp
  src/thread_pool.cpp
  src/tunnel.cpp)
target_include_directories(netcore PUBLIC src)
target_compile_options(netcore PUBLIC -Wall -Wextra -Wpedantic)
target_link_libraries(netcore PUBLIC Threads::Threads)

add_executable(proxy src/main.cpp)
target_link_libraries(proxy PRIVATE netcore)

foreach(tool slow_server echo_server body_server)
  add_executable(${tool} tools/${tool}.cpp)
  target_link_libraries(${tool} PRIVATE netcore)
endforeach()

enable_testing()
foreach(t http_request http_response lru_cache thread_pool cache_policy tunnel socket)
  add_executable(test_${t} tests/test_${t}.cpp)
  target_link_libraries(test_${t} PRIVATE netcore)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()